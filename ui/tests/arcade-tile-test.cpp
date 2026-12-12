// The arcade systems in one tile on the home row (systems.conf's group = arcade, library.h): the row the engine sees,
// the group's own row (A on the tile, B back), the games inside it started, played and starred as from their own
// tiles, Favorites, Recently played and Search pointing at the right systems, a game started by its path, Shown
// systems' Hidden, a group with one system or none, and Settings' With the systems (arcade_tile = off).
//   arcade-tile-test [dir]     (tests/run.sh runs it)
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

static int fails = 0;
static void check(bool ok, const std::string& what)
{
	if (!ok) { fprintf(stderr, "FAIL %s\n", what.c_str()); fails++; }
}

static void writeFile(const std::string& path, const std::string& content)
{
	fs::create_directories(fs::path(path).parent_path());
	std::ofstream(path) << content;
}

// the row's systems as the engine sees them: "nds arcade* gba storeapps" (* a group's tile; the collections left out)
static std::string row(banana::Library& lib)
{
	std::string r;
	for (int i = 0; i < lib.systemCount(); i++)
		if (!lib.shelf(i).favorites || lib.isGroupTile(i)) r += (r.empty() ? "" : " ") + lib.shelf(i).def.id + (lib.isGroupTile(i) ? "*" : "");
	return r;
}

static int place(banana::Library& lib, const std::string& id, bool tile = false)
{
	for (int i = 0; i < lib.systemCount(); i++)
		if (lib.shelf(i).def.id == id && lib.isGroupTile(i) == tile) return i;
	return -1;
}

// a shelf anywhere (the row's or kept after it), not a collection
static int shelfOf(banana::Library& lib, const std::string& id)
{
	for (int i = 0; i < lib.shelfCount(); i++)
		if (lib.shelf(i).def.id == id && !lib.shelf(i).favorites) return i;
	return -1;
}

int main(int argc, char** argv)
{
	std::string root = std::string(argc > 1 ? argv[1] : "/tmp") + "/arcade-tile-test-" + std::to_string((long)getpid());
	std::string roms = root + "/roms", data = root + "/data";
	fs::create_directories(data);
	writeFile(root + "/systems.conf",
		"[nds]\nname = Nintendo DS\nmaker = Nintendo\next = nds\n\n"
		"[arcade]\nname = Arcade\nmaker = FinalBurn Neo\next = zip\ngroup = arcade\n\n"
		"[neogeo]\nname = Neo Geo\nmaker = SNK\next = zip\ngroup = arcade\n\n"
		"[cps1]\nname = CPS-1\nmaker = Capcom\next = zip\ngroup = arcade\n\n"
		"[cps2]\nname = CPS-2\nmaker = Capcom\next = zip\ngroup = arcade\n\n"
		"[gba]\nname = Game Boy Advance\nmaker = Nintendo\next = gba\n");
	writeFile(roms + "/nds/Peel.nds", "x");
	writeFile(roms + "/arcade/sf2.zip", "x");
	writeFile(roms + "/neogeo/mslug.zip", "x");
	writeFile(roms + "/cps1/ffight.zip", "x");
	writeFile(roms + "/gba/Banana.gba", "x");
	setenv("BANANA_RUN", (root + "/run").c_str(), 1);
	const std::string settings = data + "/settings.conf";

	{
		banana::Library lib(root + "/systems.conf", roms, data, root + "/assets");
		lib.scan();
		// the home row: one Arcade tile where Arcade was (CPS-2 has no games: not on the row, not in the tile)
		check(row(lib) == "nds arcade* gba storeapps", "the home row is \"" + row(lib) + "\", not \"nds arcade* gba storeapps\"");
		const int tile = place(lib, "arcade", true);
		check(tile == 1, "the Arcade tile isn't where Arcade was");
		if (tile < 0) { fs::remove_all(root); return 1; }
		rnds::SysInfo si = lib.system(tile);
		check(si.name == "Arcade" && si.id == "arcade", "the tile is \"" + si.name + "\" (" + si.id + "), not Arcade (arcade)");
		check(si.games == 3, "the tile counts " + std::to_string(si.games) + " games, not the three of its systems");
		check(si.maker == "FinalBurn Neo, SNK, Capcom", "the tile's maker line is \"" + si.maker + "\"");
		check(shelfOf(lib, "neogeo") >= lib.systemCount(), "Neo Geo is on the home row beside its tile");

		// X on the tile: nothing starts from the tile itself, the menu is asked to resume inside the group
		check(lib.resumeGame(tile) < 0 && lib.takeGroupResume() == tile && lib.takeGroupResume() < 0, "X on the tile isn't handed to the menu once");

		// A: the group's row, its systems in systems.conf's order, the cursor on the first
		int at = lib.enterGroup(tile);
		check(row(lib) == "arcade neogeo cps1" && at == 0 && lib.openGroup() == "arcade", "the group's row is \"" + row(lib) + "\" (cursor " + std::to_string(at) + ")");
		check(lib.enterGroup(0) < 0, "a system in the group's row opened as a group");
		// a game in Neo Geo, as from Neo Geo's own tile: its system, its key, its play kept under it
		const int neo = place(lib, "neogeo");
		lib.openLibrary(neo);
		check(lib.systemOf(0).id == "neogeo" && lib.gameKey(0) == "neogeo/mslug.zip", "a Neo Geo game inside the group isn't Neo Geo's: " + lib.gameKey(0));
		lib.recordPlay(0, 120);
		lib.toggleGameFav(0);
		// B: the home row on the tile; A again comes back to Neo Geo, where the group was left
		at = lib.leaveGroup(neo);
		check(lib.openGroup().empty() && at == place(lib, "arcade", true), "B didn't come back to the home row on the tile");
		check(lib.enterGroup(at) == place(lib, "neogeo"), "the group didn't open on Neo Geo, where it was left");
		lib.leaveGroup(-1);

		// Recently played and Favorites (now first and second on the row... wherever they are): their game is Neo Geo's
		lib.arrange();
		int collections = 0;
		for (int i = 0; i < lib.systemCount(); i++)
		{
			const banana::Shelf& s = lib.shelf(i);
			if (!s.favorites || s.group.size()) continue;
			collections++;
			lib.openLibrary(i);
			check(lib.gameCount() == 1 && lib.systemOf(0).id == "neogeo" && lib.gameKey(0) == "neogeo/mslug.zip",
				s.def.id + "'s game isn't Neo Geo's mslug: " + (lib.gameCount() ? lib.systemOf(0).id + " " + lib.gameKey(0) : "none"));
		}
		check(collections == 2, "Recently played and Favorites aren't both on the home row (" + std::to_string(collections) + ")");
		// the tile's last game is that one: X resumes it inside the group, on Neo Geo
		const int t2 = place(lib, "arcade", true);
		si = lib.system(t2);
		check(si.hasResume && si.resumeTitle == lib.shelf(shelfOf(lib, "neogeo")).games[0].title, "the tile's chip isn't its last game");
		check(lib.enterGroup(t2, true) == place(lib, "neogeo"), "X on the tile didn't open the group on Neo Geo, the last game's");
		lib.leaveGroup(-1);

		// a game started by its path (resume after a power-off, the launch file): its group's row, on its system
		int cps1 = shelfOf(lib, "cps1");
		check(cps1 >= lib.systemCount(), "CPS-1 is on the home row");
		int shown = lib.reveal(cps1);
		check(lib.openGroup() == "arcade" && shown == place(lib, "cps1") && lib.takeRowMoved() && !lib.takeRowMoved(),
			"a CPS-1 game by its path didn't open the group's row on CPS-1 (" + row(lib) + ")");
		check(lib.homePlace(shown) == t2, "last-system inside the group isn't the tile's place");
		// and the other way: a DS game from inside the group, the home row again
		shown = lib.reveal(shelfOf(lib, "nds"));
		check(lib.openGroup().empty() && shown == place(lib, "nds"), "a DS game by its path from inside the group didn't go back to the home row");

		// Search, from inside the group: its results on the home row, first, and the arcade game is Arcade's
		lib.enterGroup(place(lib, "arcade", true));
		lib.setSearch("sf2");
		check(lib.openGroup().empty() && lib.searchShelf() == 0, "a search inside the group didn't go to the home row");
		lib.openLibrary(0);
		check(lib.gameCount() == 1 && lib.systemOf(0).id == "arcade", "the search's sf2 isn't Arcade's");
		lib.setSearch("");
		// a new read of the card inside the group keeps it open
		lib.enterGroup(place(lib, "arcade", true));
		lib.scan();
		check(lib.openGroup() == "arcade" && row(lib) == "arcade neogeo cps1", "a new read of the card closed the group: " + row(lib));
	}

	// Shown systems: Hidden counts for nothing. Arcade and CPS-1 hidden leave Neo Geo alone: its own tile, no group
	writeFile(settings, "shelf.neogeo = hide\n");
	{
		banana::Library lib(root + "/systems.conf", roms, data, root + "/assets");
		lib.scan();
		check(row(lib).find("arcade*") != std::string::npos && lib.system(place(lib, "arcade", true)).games == 2, "with Neo Geo hidden, the tile isn't Arcade and CPS-1's: " + row(lib));
	}
	writeFile(settings, "shelf.arcade = hide\nshelf.cps1 = hide\n");
	{
		banana::Library lib(root + "/systems.conf", roms, data, root + "/assets");
		lib.scan();
		check(row(lib).find("neogeo") != std::string::npos && row(lib).find('*') == std::string::npos, "one arcade system on the row isn't its own tile: " + row(lib));
	}
	writeFile(settings, "shelf.arcade = hide\nshelf.cps1 = hide\nshelf.neogeo = hide\n");
	{
		banana::Library lib(root + "/systems.conf", roms, data, root + "/assets");
		lib.scan();
		check(row(lib).find("arcade") == std::string::npos && row(lib).find("neogeo") == std::string::npos, "no arcade system on the row still has a tile: " + row(lib));
	}
	// Look & sound > Arcade systems > With the systems: a tile each, as before
	writeFile(settings, "arcade_tile = off\n");
	{
		banana::Library lib(root + "/systems.conf", roms, data, root + "/assets");
		lib.scan();
		check(row(lib) == "nds arcade neogeo cps1 gba storeapps", "With the systems: the row is \"" + row(lib) + "\"");
		check(lib.enterGroup(1) < 0 && lib.openGroup().empty(), "With the systems: Arcade opened as a group");
	}
	fs::remove_all(root);
	if (!fails) fprintf(stderr, "arcade-tile-test: all passed\n");
	return fails ? 1 : 0;
}
