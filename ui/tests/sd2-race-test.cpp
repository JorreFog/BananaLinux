// the second SD card racing the menu's first library scan (PR #294, #65):
// - scan() before BANANA_RUN/sd2/roms exists -> sd2RootAppeared() false
// - BANANA_RUN/sd2/roms appears pointing to a second card's ROMs -> sd2RootAppeared() true, changedRuns sees it
// - scan() again -> both roots scanned, second card's ROM appears, sd2RootAppeared() false again
// - BANANA_RUN/sd2/roms pointing to romRoot or empty -> sd2RootAppeared() stays false
#include "library.h"
#include "theme.h"
#include "../rnds/RndsRaster.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace banana
{
	std::string themedIcon(const std::string&, const std::string& def) { return def; }
}

namespace rnds
{
	Bitmap romIcon(const std::string&) { return Bitmap(); }
}

extern "C" int stbi_write_png(char const*, int, int, int, const void*, int) { return 0; }

namespace fs = std::filesystem;

static int fails;
static void check(bool ok, const char* what)
{
	if (!ok) { fprintf(stderr, "FAIL sd2-race-test: %s\n", what); fails++; }
}

static void writeFile(const std::string& p, const std::string& text)
{
	fs::create_directories(fs::path(p).parent_path());
	std::ofstream f(p);
	f << text;
}

int main(int argc, char** argv)
{
	std::string base = argc > 1 ? argv[1] : "/tmp";
	std::string root = base + "/sd2-race-test-" + std::to_string((long)getpid());
	fs::remove_all(root);
	std::string roms1 = root + "/sd1/roms";
	std::string roms2 = root + "/sd2/roms";
	std::string data = root + "/data";
	std::string run = root + "/run";
	std::string assets = root + "/assets";
	std::string conf = root + "/systems.conf";

	fs::create_directories(roms1 + "/gba");
	fs::create_directories(roms2 + "/gba");
	fs::create_directories(data);
	fs::create_directories(run + "/sd2");
	fs::create_directories(assets);

	writeFile(conf, "[gba]\nname = Game Boy Advance\nfolder = gba\next = gba\nchanged = gba-changed\n");
	writeFile(roms1 + "/gba/First.gba", "1");
	writeFile(roms2 + "/gba/Second.gba", "2");

	setenv("BANANA_RUN", run.c_str(), 1);

	banana::Library lib(conf, roms1, data, assets);

	// 1. Before sd2/roms exists: first scan reads only SD1; sd2RootAppeared() is false
	lib.scan();
	check(lib.roots().size() == 1 && lib.roots()[0] == roms1, "before sd2: only sd1 in roots()");
	check(!lib.sd2RootAppeared(), "before sd2: sd2RootAppeared() is false");
	check(lib.systemCount() == 2 && lib.shelf(0).def.id == "gba" && lib.shelf(0).games.size() == 1, "before sd2: 1 game on gba shelf");

	// 2. Empty or identical sd2/roms does not trigger sd2RootAppeared()
	writeFile(run + "/sd2/roms", "   \n");
	check(!lib.sd2RootAppeared(), "whitespace-only sd2/roms: sd2RootAppeared() is false");
	writeFile(run + "/sd2/roms", roms1 + "\n");
	check(!lib.sd2RootAppeared(), "sd2/roms == romRoot: sd2RootAppeared() is false");

	// 3. sd2/roms appears after initial scan (boot race): sd2RootAppeared() is true, changedRuns picks it up
	writeFile(run + "/sd2/roms", roms2 + "\n");
	check(lib.sd2RootAppeared(), "after sd2 mounted mid-boot: sd2RootAppeared() is true");
	auto cmds = lib.changedRuns({ "/run/banana/sd2" });
	check(cmds.size() == 1 && cmds[0] == "gba-changed", "changedRuns({/run/banana/sd2}) finds gba-changed");

	// 4. Rescanning incorporates SD2 and clears sd2RootAppeared()
	lib.scan();
	check(!lib.sd2RootAppeared(), "after rescan: sd2RootAppeared() is false");
	check(lib.roots().size() == 2 && lib.roots()[1] == roms2, "after rescan: both roots present");
	check(lib.systemCount() == 2 && lib.shelf(0).def.id == "gba" && lib.shelf(0).games.size() == 2, "after rescan: both sd1 and sd2 games scanned");

	// 5. Card removed -> sd2RootAppeared() stays false
	fs::remove(run + "/sd2/roms");
	check(!lib.sd2RootAppeared(), "after sd2 removed: sd2RootAppeared() is false");

	fs::remove_all(root);
	if (!fails) fprintf(stderr, "sd2-race-test: all passed\n");
	return fails ? 1 : 0;
}
