// Settings > System > Apps in play time (#348): which entries are apps, left out of the play time when it is off
#include "playtime.h"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
using banana::playtimeApp;
using banana::readPlayStats;
static int fails;
static void expect(bool got, bool want, const char* what) { if (got != want) { fprintf(stderr, "FAIL %s: %d, not %d\n", what, got, want); fails++; } }
int main()
{
	// the apps the request names: Banana Player and PortMaster (Store apps), the Store, Activity
	expect(playtimeApp("storeapps", "Banana Player.sh"), true, "a Store app (the Apps shelf): Banana Player");
	expect(playtimeApp("ports", "PortMaster.sh"), true, "PortMaster's own entry in ports");
	expect(playtimeApp("ports", "portmaster.SH"), true, "...in any case");
	expect(playtimeApp("rocknixdsstore", "Store.app"), true, "the Store");
	expect(playtimeApp("activity", "Activity.app"), true, "Activity");
	expect(playtimeApp("rocknixdsbank", "Poketool.app"), true, "Poketool");
	// games stay: native ports (the request: "including native game ports"), Döda Kvarter (a game), the emulators'
	expect(playtimeApp("ports", "Celeste.sh"), false, "a port is a game");
	expect(playtimeApp("ports", "PortMaster/PortMaster.sh"), false, "only the entry in the ports folder itself");
	expect(playtimeApp("dodakvarter", "Doda Kvarter.app"), false, "Döda Kvarter is a game");
	expect(playtimeApp("nds", "Peel Quest.nds"), false, "a DS game");
	expect(playtimeApp("gba", "storeapps"), false, "a game named like a system");
	// #442: playstats.tsv read whole. No file yet (a new card): read, empty. A file: its text. A file that is there and
	// can't be read (a directory stands in for an I/O error): not read, so the menu keeps its play times and doesn't
	// write the file over with only the next game's
	char dir[] = "/tmp/playtime-test-XXXXXX";
	if (!mkdtemp(dir)) { fprintf(stderr, "FAIL no temporary folder\n"); return 1; }
	std::string d = dir, text = "x";
	expect(readPlayStats(d + "/playstats.tsv", text), true, "no playstats.tsv yet is read");
	expect(text.empty(), true, "...as no play times");
	FILE* f = fopen((d + "/playstats.tsv").c_str(), "w");
	fputs("nds/Peel Quest.nds\t12\t3600\t1700000000\n", f);
	fclose(f);
	expect(readPlayStats(d + "/playstats.tsv", text), true, "playstats.tsv is read");
	expect(text == "nds/Peel Quest.nds\t12\t3600\t1700000000\n", true, "...whole");
	mkdir((d + "/unreadable.tsv").c_str(), 0755);
	text = "x";
	expect(readPlayStats(d + "/unreadable.tsv", text), false, "a playstats.tsv that can't be read isn't taken as empty");
	expect(text.empty(), true, "...and gives no text");
	unlink((d + "/playstats.tsv").c_str());
	rmdir((d + "/unreadable.tsv").c_str());
	rmdir(dir);
	if (!fails) fprintf(stderr, "playtime-test: all passed\n");
	return fails ? 1 : 0;
}
