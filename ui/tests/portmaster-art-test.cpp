#include "library.h"
#include "theme.h"
#include "../rnds/RndsRaster.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace banana { std::string themedIcon(const std::string&, const std::string& def) { return def; } }
namespace rnds { Bitmap romIcon(const std::string&) { return Bitmap(); } }
extern "C" int stbi_write_png(char const*, int, int, int, const void*, int) { return 0; }
namespace fs = std::filesystem;

static void writeFile(const std::string& path, const std::string& content)
{
	fs::create_directories(fs::path(path).parent_path());
	std::ofstream(path) << content;
}

int main()
{
	std::string root = "/tmp/portmaster-art-test-" + std::to_string((long)getpid());
	std::string roms = root + "/roms", data = root + "/data", dir = roms + "/ports";
	fs::create_directories(data);
	writeFile(root + "/systems.conf", "[ports]\nname = Ports\nfolder = ports\next = sh\n");
	for (const char* n : { "Own", "Partial", "Custom" }) {
		std::string s = n;
		writeFile(dir + "/" + s + ".sh", "script");
		writeFile(dir + "/" + s + "/cover.png", "cover");
		writeFile(dir + "/" + s + "/gameinfo.xml", "<gameList><game><path>./" + s + ".sh</path><name>Port " + s + "</name><genre>Puzzle</genre><image>./" + s + "/cover.png</image></game></gameList>");
	}
	writeFile(dir + "/custom.png", "custom");
	writeFile(dir + "/gamelist.xml", "<gameList><game><path>./Partial.sh</path><name>My Partial</name></game><game><path>./Custom.sh</path><name>My Custom</name><image>./custom.png</image></game></gameList>");
	setenv("BANANA_RUN", (root + "/run").c_str(), 1);
	banana::Library lib(root + "/systems.conf", roms, data, root + "/assets");
	lib.scan();
	int fails = 0, seen = 0;
	for (int i = 0; i < lib.systemCount(); ++i) {
		const auto& shelf = lib.shelf(i);
		if (shelf.def.id != "ports") continue;
		for (const auto& game : shelf.games) {
			std::string image, title;
			if (game.rel == "Own.sh") { image = dir + "/Own/cover.png"; title = "Port Own"; }
			else if (game.rel == "Partial.sh") { image = dir + "/Partial/cover.png"; title = "My Partial"; }
			else if (game.rel == "Custom.sh") { image = dir + "/custom.png"; title = "My Custom"; }
			else continue;
			++seen;
			if (game.box != image || game.title != title || game.genre != "Puzzle") {
				fprintf(stderr, "FAIL %s: box='%s', title='%s', genre='%s'\n", game.rel.c_str(), game.box.c_str(), game.title.c_str(), game.genre.c_str());
				++fails;
			}
		}
	}
	if (seen != 3) { fprintf(stderr, "FAIL expected three ports, saw %d\n", seen); ++fails; }
	fs::remove_all(root);
	if (!fails) fprintf(stderr, "portmaster-art-test: all passed\n");
	return fails ? 1 : 0;
}
