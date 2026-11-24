#pragma once
// Which box art a game shows on each screen (Settings > System > Box art, and the game page): the scrape's own pick
// (media/box, as Box art from chose) or one source's cover, kept beside it in media/box-<source>/<rom name>.jpg.
// Three levels, the closest winning:
//   a game      banana/boxart-pick.tsv   "<system>/<rel>\t<top>\t<bottom>" ("" or "system": as for its system)
//   a system    settings.conf            boxart_top.<system>, boxart_bottom.<system> ("all" or none: as for all games)
//   all games   settings.conf            boxart_top, boxart_bottom ("auto" or none: the scrape's pick)
// Header-only: banana-ui (library.cpp, settings.cpp) and banana-scrape (which covers to fetch) read it the same way.
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

namespace banana
{
	namespace boxart
	{
		// the sources a screen can be given, in the rows' order ("auto" first: the scrape's pick)
		inline const char* const* sources() { static const char* const S[] = { "libretro", "twilight", "igdb", nullptr }; return S; }
		inline bool isSource(const std::string& v) { for (const char* const* s = sources(); *s; s++) if (v == *s) return true; return false; }
		// a source's folder beside media/box ("" for the scrape's pick)
		inline std::string mediaKind(const std::string& source) { return isSource(source) ? "box-" + source : "box"; }

		inline std::string trimmed(const std::string& s)
		{
			size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
			return a == std::string::npos ? "" : s.substr(a, b - a + 1);
		}

		struct Prefs
		{
			std::map<std::string, std::string> conf;	// boxart_top, boxart_bottom and their .<system> lines
			std::map<std::string, std::pair<std::string, std::string>> games;	// "<system>/<rel>" -> top, bottom

			// settings.conf's lines (each file over the one before: the image's, then the card's) and the games' file
			void load(const std::vector<std::string>& confs, const std::string& gamesFile)
			{
				conf.clear(); games.clear();
				for (auto& path : confs)
				{
					std::ifstream f(path);
					std::string ln;
					while (std::getline(f, ln))
					{
						size_t eq = ln.find('=');
						if (ln.empty() || ln[0] == '#' || eq == std::string::npos) continue;
						std::string k = trimmed(ln.substr(0, eq)), v = trimmed(ln.substr(eq + 1));
						if (k.compare(0, 10, "boxart_top") == 0 || k.compare(0, 13, "boxart_bottom") == 0) conf[k] = v;
					}
				}
				std::ifstream g(gamesFile);
				std::string ln;
				while (std::getline(g, ln))
				{
					if (!ln.empty() && ln.back() == '\r') ln.pop_back();
					size_t t1 = ln.find('\t');
					if (ln.empty() || ln[0] == '#' || t1 == std::string::npos) continue;
					size_t t2 = ln.find('\t', t1 + 1);
					std::string top = ln.substr(t1 + 1, t2 == std::string::npos ? std::string::npos : t2 - t1 - 1);
					std::string bottom = t2 == std::string::npos ? "" : ln.substr(t2 + 1);
					games[ln.substr(0, t1)] = { trimmed(top), trimmed(bottom) };
				}
			}

			// a game's own choice for a screen ("" when it has none: as for its system)
			std::string gameChoice(const std::string& key, bool bottom) const
			{
				auto it = games.find(key);
				if (it == games.end()) return "";
				const std::string& v = bottom ? it->second.second : it->second.first;
				return v == "system" ? "" : v;
			}
			// a system's own choice ("" when it has none: as for all games)
			std::string systemChoice(const std::string& system, bool bottom) const
			{
				auto it = conf.find(std::string(bottom ? "boxart_bottom." : "boxart_top.") + system);
				return it == conf.end() || it->second == "all" ? "" : it->second;
			}
			std::string allChoice(bool bottom) const
			{
				auto it = conf.find(bottom ? "boxart_bottom" : "boxart_top");
				return it == conf.end() ? "auto" : it->second;
			}
			// what the screen shows for the game: a source ("libretro", "twilight", "igdb") or "auto" (the scrape's pick).
			// An unknown value anywhere (a newer menu's, a typo) counts as auto, never as a source to fetch
			std::string pick(const std::string& system, const std::string& rel, bool bottom) const
			{
				std::string v = gameChoice(system + "/" + rel, bottom);
				if (v.empty()) v = systemChoice(system, bottom);
				if (v.empty()) v = allChoice(bottom);
				return isSource(v) ? v : "auto";
			}
		};

		// the games' file with one game's line changed (both "" or "system": the line taken out); written beside and
		// renamed over. False when the card can't be written
		inline bool setGame(const std::string& gamesFile, const std::string& key, const std::string& top, const std::string& bottom)
		{
			std::string out, ln;
			{
				std::ifstream f(gamesFile);
				while (std::getline(f, ln))
					if (!ln.empty() && ln.compare(0, key.size() + 1, key + "\t") != 0) out += ln + "\n";
			}
			auto none = [](const std::string& v) { return v.empty() || v == "system"; };
			if (!none(top) || !none(bottom))
				out += key + "\t" + (top.empty() ? "system" : top) + "\t" + (bottom.empty() ? "system" : bottom) + "\n";
			std::string tmp = gamesFile + ".new";
			FILE* f = fopen(tmp.c_str(), "w");
			if (!f) return false;
			bool ok = fwrite(out.data(), 1, out.size(), f) == out.size();
			ok &= fflush(f) == 0 && fsync(fileno(f)) == 0;
			ok &= fclose(f) == 0;
			if (!ok || rename(tmp.c_str(), gamesFile.c_str()) != 0) { unlink(tmp.c_str()); return false; }
			return true;
		}
	}
}
