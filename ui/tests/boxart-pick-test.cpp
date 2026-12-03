// which box art each screen shows (boxart_pick.h): a game's choice over its system's over all games', unknown values as
// the scrape's pick, and the games' file written and read back
#include "boxart_pick.h"
#include <cstdio>
#include <cstdlib>
#include <string>
using banana::boxart::Prefs;
static int fails;
static void expect(const std::string& got, const std::string& want, const char* what)
{
	if (got != want) { fprintf(stderr, "FAIL %s: \"%s\", not \"%s\"\n", what, got.c_str(), want.c_str()); fails++; }
}
static void write(const std::string& path, const char* text) { FILE* f = fopen(path.c_str(), "w"); fputs(text, f); fclose(f); }
int main(int argc, char** argv)
{
	std::string dir = argc > 1 ? argv[1] : "/tmp";
	std::string etc = dir + "/boxart-etc.conf", card = dir + "/boxart-card.conf", games = dir + "/boxart-pick.tsv";
	unlink(games.c_str());

	Prefs none;
	none.load({ dir + "/no-such.conf" }, dir + "/no-such.tsv");
	expect(none.pick("gba", "Game.gba", false), "auto", "nothing set: the scrape's pick (top)");
	expect(none.pick("gba", "Game.gba", true), "auto", "nothing set: the scrape's pick (bottom)");

	write(etc, "boxart_top = auto\nboxart_bottom = auto\n");
	write(card, "# a comment = igdb\nboxart_top = libretro\nboxart_bottom.nds = twilight\nboxart_top.gba = igdb\nboxart_top.snes = all\nboxart_bottom.gb = bogus\n");
	write(games, "nds/Hacks/Foo.nds\tigdb\tsystem\ngba/Bar.gba\tsystem\tlibretro\r\nsnes/Baz.sfc\tnonsense\t\nnds/Empty.nds\tigdb\t\n");
	Prefs p;
	p.load({ etc, card }, games);
	expect(p.pick("n64", "Mario.z64", false), "libretro", "all games' top, the card's line over the image's");
	expect(p.pick("n64", "Mario.z64", true), "auto", "all games' bottom from the image");
	expect(p.pick("nds", "Other.nds", true), "twilight", "a system's bottom over all games'");
	expect(p.pick("nds", "Other.nds", false), "libretro", "that system's top: as for all games");
	expect(p.pick("gba", "Other.gba", false), "igdb", "a system's top over all games'");
	expect(p.pick("snes", "Other.sfc", false), "libretro", "a system's \"all\": as for all games");
	expect(p.pick("gb", "Tetris.gb", true), "auto", "an unknown system value: the scrape's pick, never fetched");
	expect(p.pick("nds", "Hacks/Foo.nds", false), "igdb", "a game's top over its system's and all games'");
	expect(p.pick("nds", "Hacks/Foo.nds", true), "twilight", "that game's \"system\" bottom: as for its system");
	expect(p.pick("gba", "Bar.gba", false), "igdb", "a game's \"system\" top: its system's");
	expect(p.pick("gba", "Bar.gba", true), "libretro", "a game's bottom (CRLF line)");
	expect(p.pick("snes", "Baz.sfc", false), "auto", "a game's unknown value: the scrape's pick");
	expect(p.pick("snes", "Baz.sfc", true), "auto", "a game's empty bottom, its system none: all games' (auto)");
	expect(p.pick("nds", "Empty.nds", true), "twilight", "a game's empty bottom: as for its system");

	// written: one game changed, one added, one taken out (both "system"), the rest kept
	if (!banana::boxart::setGame(games, "gba/Bar.gba", "twilight", "")) { fprintf(stderr, "FAIL setGame couldn't write\n"); fails++; }
	banana::boxart::setGame(games, "psx/New.chd", "", "igdb");
	banana::boxart::setGame(games, "nds/Hacks/Foo.nds", "system", "system");
	Prefs q;
	q.load({ etc, card }, games);
	expect(q.pick("gba", "Bar.gba", false), "twilight", "setGame: the game's new top");
	expect(q.pick("gba", "Bar.gba", true), "auto", "setGame: \"\" bottom stored as system (all games' auto)");
	expect(q.pick("psx", "New.chd", true), "igdb", "setGame: a new game's line");
	expect(q.pick("nds", "Hacks/Foo.nds", false), "libretro", "setGame: both system takes the line out");
	expect(q.games.count("nds/Hacks/Foo.nds") ? "there" : "gone", "gone", "setGame: no line left for it");
	expect(q.pick("nds", "Empty.nds", false), "igdb", "setGame: other games' lines kept");
	if (!fails) fprintf(stderr, "boxart-pick-test: all passed\n");
	return fails ? 1 : 0;
}
