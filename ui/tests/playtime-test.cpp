// Settings > System > Apps in play time (#348): which entries are apps, left out of the play time when it is off
#include "playtime.h"
#include <cstdio>
using banana::playtimeApp;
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
	if (!fails) fprintf(stderr, "playtime-test: all passed\n");
	return fails ? 1 : 0;
}
