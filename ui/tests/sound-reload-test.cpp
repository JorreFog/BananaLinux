// Exercise theme changes through Sound and ALSA's file/null plugins, without an audio device.
#include "../src/sound.h"
#include "../rnds/RndsUI.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <thread>
#include <sys/stat.h>
#include <unistd.h>

namespace rnds { ThemeFiles themeFiles; }

static void wav(const std::string& path, int16_t value)
{
	std::ofstream f(path, std::ios::binary);
	auto word = [&](unsigned n, int bytes) { while (bytes--) { f.put((char)n); n >>= 8; } };
	f.write("RIFF", 4); word(36 + 9600, 4); f.write("WAVEfmt ", 8); word(16, 4);
	word(1, 2); word(1, 2); word(48000, 4); word(96000, 4); word(2, 2); word(16, 2);
	f.write("data", 4); word(9600, 4);
	for (int i = 0; i < 4800; ++i) word((uint16_t)value, 2);
}

int main()
{
	char name[] = "/tmp/banana-sound-XXXXXX";
	char* dir = mkdtemp(name);
	if (!dir) return 1;
	std::string root = dir, fifo = root + "/output", config = root + "/alsa.conf";
	wav(root + "/select.wav", 3000);
	wav(root + "/first.wav", 6000);
	wav(root + "/second.wav", 9000);
	if (mkfifo(fifo.c_str(), 0600) != 0) return 1;
	int fd = open(fifo.c_str(), O_RDONLY | O_NONBLOCK);
	if (fd < 0) return 1;
	{ std::ofstream f(config); f << "pcm.!default { type file slave.pcm { type null } file \"" << fifo << "\" format \"raw\" }\n"; }
	setenv("ALSA_CONFIG_PATH", config.c_str(), 1);
	std::atomic<bool> done{false}, first{false}, second{false}, fallback{false};
	std::thread reader([&] {
		unsigned char b[4096];
		while (!done) {
			ssize_t n = read(fd, b, sizeof b);
			for (ssize_t i = 0; i + 1 < n; i += 2) {
				int v = b[i] | (b[i + 1] << 8);
				if (v == 6000) first = true;
				if (v == 9000) second = true;
				if (v == 3000) fallback = true;
			}
			if (n <= 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	});
	auto heard = [](std::atomic<bool>& flag) {
		for (int i = 0; i < 2000 && !flag; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
		return flag.load();
	};
	int result = 0;
	{
		rnds::themeFiles.sounds["select"] = root + "/first.wav";
		banana::Sound sound(root);
		sound.play("select");
		if (!heard(first)) { fprintf(stderr, "FAIL first theme sound\n"); result = 1; }
		rnds::themeFiles.sounds["select"] = root + "/second.wav";
		sound.reload(root);
		sound.play("select");
		if (!heard(second)) { fprintf(stderr, "FAIL reloaded theme sound\n"); result = 1; }
		rnds::themeFiles.sounds["select"] = root + "/missing.wav";
		sound.reload(root);
		sound.play("select");
		if (!heard(fallback)) { fprintf(stderr, "FAIL fallback theme sound\n"); result = 1; }
	}
	done = true;
	reader.join();
	close(fd);
	unlink(fifo.c_str()); unlink(config.c_str());
	unlink((root + "/select.wav").c_str()); unlink((root + "/first.wav").c_str()); unlink((root + "/second.wav").c_str());
	rmdir(root.c_str());
	if (!result) fprintf(stderr, "sound-reload-test: all passed\n");
	return result;
}
