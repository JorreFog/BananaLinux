#pragma once
// banana-ui: the line a Game Boy Advance game starts with (#322). GBA DS (kyannon/gba-ds, a Store app) can take over
// the Game Boy Advance list: it rewrites the card's banana/systems.conf so [gba] runs its banana-play.sh, keeping the
// list's own line as a comment ("# gba-ds: run = ..."). The menu decides how the two screens are shared from the line
// before the game starts (a run-retroarch line gets one panel, the other is the game panel with the companions), and
// GBA DS's line asks for both: a Pokémon game GBA DS doesn't support then ran in RetroArch with no game panel, and the
// bottom screen stayed black. So the line is picked game by game:
//   - the game page's choice (banana/gba-per-game.conf, "<ROM file name> = banana|gbads"), when there is one;
//   - else, with GBA DS's line on the list, a game a companion on the game panel is for (the Pokémon companion, the
//     game companion) gets the list's own line, so the companion is there as without GBA DS;
//   - else the list's line, as before.
// Header-only, no I/O: main.cpp reads the files, tests/gbarun-test.cpp tries the choices.
#include <istream>
#include <string>

namespace banana
{
	namespace gbarun
	{
		// the list's own line when GBA DS's has no comment to say it (GBA DS's banana-play.sh falls back to the same)
		inline const char* DEFAULT_RUN = "/usr/libexec/banana/run-retroarch gpsp %ROM%";
		inline const char* MARK = "# gba-ds: run = ";

		inline std::string trim(const std::string& s)
		{
			size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
			return a == std::string::npos ? "" : s.substr(a, b - a + 1);
		}

		// GBA DS's line: it names its banana-play.sh
		inline bool isGbads(const std::string& run) { return run.find("/banana-play.sh") != std::string::npos; }

		// the folder of the banana-play.sh GBA DS's line names ("" when it names none)
		inline std::string gbadsDir(const std::string& run)
		{
			size_t p = run.find("/banana-play.sh");
			if (p == std::string::npos) return "";
			size_t a = run.find_last_of("'\" \t", p);
			a = a == std::string::npos ? 0 : a + 1;
			return run.substr(a, p - a);
		}

		// the list's own line GBA DS keeps as a comment in the card's systems.conf ("" when there is none, or it is
		// GBA DS's own)
		inline std::string markedRun(std::istream& conf)
		{
			std::string ln, r;
			const std::string mark = MARK;
			while (std::getline(conf, ln))
			{
				std::string t = trim(ln);
				if (t.compare(0, mark.size(), mark) == 0) { r = trim(t.substr(mark.size())); break; }
			}
			return isGbads(r) ? "" : r;
		}

		// a section's key in a systems list ("" when it has none): the image's [gba] run, for a card with no comment
		inline std::string sectionValue(std::istream& conf, const std::string& section, const std::string& key)
		{
			std::string ln, cur, r;
			while (std::getline(conf, ln))
			{
				std::string t = trim(ln);
				if (t.empty() || t[0] == '#') continue;
				if (t[0] == '[') { cur = t.back() == ']' ? trim(t.substr(1, t.size() - 2)) : ""; continue; }
				size_t eq = t.find('=');
				if (cur == section && eq != std::string::npos && trim(t.substr(0, eq)) == key) r = trim(t.substr(eq + 1));
			}
			return r;
		}

		// GBA DS's own start for a game (what its banana-play.sh does for a game it supports): its launch.sh, with all
		// the clock (it runs the game twice, the second copy for the map)
		inline std::string gbadsRun(const std::string& dir)
		{
			return "banana-perf performance >/dev/null 2>&1; exec bash '" + dir + "/launch.sh' %ROM%";
		}

		// the line for one game.
		//   listRun   the Game Boy Advance list's run line (/run/banana/systems.conf)
		//   choice    the game page's: "" (as the list), "banana" (Banana's own emulator), "gbads"
		//   companion a companion on the game panel is for this game (and switched on)
		//   ownRun    the list's own line (markedRun, else the image's, else DEFAULT_RUN)
		//   dir       GBA DS's folder ("" when it isn't there): the one its line names, else where it is installed
		inline std::string pick(const std::string& listRun, const std::string& choice, bool companion,
			const std::string& ownRun, const std::string& dir)
		{
			const std::string own = ownRun.empty() || isGbads(ownRun) ? DEFAULT_RUN : ownRun;
			if (choice == "gbads" && !dir.empty()) return gbadsRun(dir);
			if (choice == "banana") return isGbads(listRun) ? own : listRun;
			if (companion && isGbads(listRun)) return own;
			return listRun;
		}
	}
}
