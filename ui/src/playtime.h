#pragma once
// Settings > System > Apps in play time (#348): the entries that are apps, not games, so their time can be left out of
// playstats.tsv (the menu's play time, and Activity's, which reads it). Apps: the Store, Activity, Poketool, Bshare,
// Files, everything on the Apps shelf (the Store's apps: Banana Player, eReaderDS, GBA DS...) and PortMaster's own
// entry in the ports folder. Games stay games: the ports PortMaster installs, Döda Kvarter, every emulator's.
#include <string>

namespace banana
{
	inline bool playtimeApp(const std::string& system, const std::string& rel)
	{
		static const char* const APPS[] = { "rocknixdsstore", "activity", "storeapps", "rocknixdsbank", "bshare", "files" };
		for (const char* a : APPS) if (system == a) return true;
		if (system != "ports") return false;
		std::string r;
		for (char c : rel) r += (char)(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
		return r == "portmaster.sh";
	}
}
