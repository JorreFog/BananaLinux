#pragma once
// Settings > System > Apps in play time (#348): the entries that are apps, not games, so their time can be left out of
// playstats.tsv (the menu's play time, and Activity's, which reads it). Apps: the Store, Activity, Poketool, Bshare,
// Files, everything on the Apps shelf (the Store's apps: Banana Player, eReaderDS, GBA DS...) and PortMaster's own
// entry in the ports folder. Games stay games: the ports PortMaster installs, Döda Kvarter, every emulator's.
#include <cerrno>
#include <cstdio>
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

	// playstats.tsv's text, read whole (#442). True with an empty text when there is no file yet (a new card); false when
	// the file is there and couldn't be read (an I/O error, the card gone for a moment): the caller then keeps the play
	// times it has and doesn't write the file over, which before left only the last game's time in it
	inline bool readPlayStats(const std::string& path, std::string& text)
	{
		text.clear();
		FILE* f = fopen(path.c_str(), "r");
		if (!f) return errno == ENOENT;
		char buf[8192];
		size_t n;
		while ((n = fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
		bool ok = !ferror(f);
		int err = errno;
		fclose(f);
		if (!ok) { text.clear(); errno = err; }
		return ok;
	}
}
