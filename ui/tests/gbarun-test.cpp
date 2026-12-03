// the line a Game Boy Advance game starts with when GBA DS can take over the list (gbarun.h, #322)
#include "gbarun.h"
#include <cstdio>
#include <sstream>
using namespace banana::gbarun;
static int fails;
static void expect(const std::string& got, const std::string& want, const char* what)
{
	if (got != want) { fprintf(stderr, "FAIL %s:\n  got  '%s'\n  want '%s'\n", what, got.c_str(), want.c_str()); fails++; }
}
int main()
{
	// GBA DS's line as its esinteg.c writes it (v1.4.10 on), and the comment it keeps
	const std::string D = "/data/store/apps/gbads";
	const std::string GB = "if [ -f '" + D + "/banana-play.sh' ]; then bash '" + D + "/banana-play.sh' %ROM%; else /usr/libexec/banana/run''-retroarch gpsp %ROM%; fi";
	const std::string OWN = "/usr/libexec/banana/run-retroarch gpsp %ROM%";
	const std::string CARD = "[nds]\nperf = superdrastic\n\n[gba]\n# gba-ds: run = /usr/libexec/banana/run-retroarch mgba %ROM%\nrun = " + GB + "\n";
	{
		std::istringstream c(CARD);
		expect(markedRun(c), "/usr/libexec/banana/run-retroarch mgba %ROM%", "the comment's line");
		std::istringstream n("[gba]\nrun = " + GB + "\n");
		expect(markedRun(n), "", "no comment: none");
		std::istringstream img("[nds]\nrun = /usr/libexec/banana/run-nds %ROM%\n\n[gba]\nname = Game Boy Advance\nrun = " + OWN + "\nperf = balanced\n[gbc]\nrun = x\n");
		expect(sectionValue(img, "gba", "run"), OWN, "the image's [gba] run");
		std::istringstream c2(CARD);
		expect(sectionValue(c2, "gba", "run"), GB, "comments are not keys");
	}
	expect(isGbads(GB) ? "y" : "n", "y", "GBA DS's line is told");
	expect(isGbads(OWN) ? "y" : "n", "n", "Banana's line is not GBA DS's");
	expect(gbadsDir(GB), D, "GBA DS's folder from its line");
	expect(gbadsDir("bash /data/roms/ports/gba-ds/banana-play.sh %ROM%"), "/data/roms/ports/gba-ds", "...unquoted too");
	expect(gbadsDir(OWN), "", "no folder in Banana's line");

	// #322: a Pokémon game (a companion's) with GBA DS's line on the list: the list's own line, so the game panel and
	// the companion are there
	expect(pick(GB, "", true, OWN, D), OWN, "companion game, GBA DS's list: Banana's own line");
	expect(pick(GB, "", true, "", D), DEFAULT_RUN, "...no comment: the default");
	expect(pick(GB, "", true, GB, D), DEFAULT_RUN, "...a comment that is GBA DS's own: the default");
	// every other game: GBA DS's line, as before (its banana-play.sh decides)
	expect(pick(GB, "", false, OWN, D), GB, "no companion: GBA DS's line");
	// without GBA DS on the list nothing changes
	expect(pick(OWN, "", true, OWN, ""), OWN, "Banana's list, companion game: as before");
	expect(pick(OWN, "", false, OWN, D), OWN, "Banana's list, other game: as before");
	// the game page's choice wins
	expect(pick(GB, "gbads", true, OWN, D), gbadsRun(D), "GBA DS chosen for a companion game: GBA DS");
	expect(pick(OWN, "gbads", false, OWN, D), gbadsRun(D), "GBA DS chosen, Banana's list: GBA DS");
	expect(pick(OWN, "gbads", false, OWN, ""), OWN, "GBA DS chosen but not installed: the list's line");
	expect(pick(GB, "banana", false, OWN, D), OWN, "Banana chosen on GBA DS's list: Banana's line");
	expect(pick(OWN, "banana", true, OWN, D), OWN, "Banana chosen on Banana's list: the list's line");
	expect(gbadsRun(D), "banana-perf performance >/dev/null 2>&1; exec bash '" + D + "/launch.sh' %ROM%", "GBA DS's start");
	expect(gbadsRun(D).find("run-retroarch") == std::string::npos ? "y" : "n", "y", "GBA DS's start never reads as a one-panel line");
	if (!fails) fprintf(stderr, "gbarun-test: all passed\n");
	return fails ? 1 : 0;
}
