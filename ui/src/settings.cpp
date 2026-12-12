#include "settings_storage.h"
#include <ctime>
#include "settings.h"
#include "boxart_pick.h"
#include "artsystems.h"
#include "settings_draw.h"
#include "settings_curl.h"
#include "recorder.h"
#include "gamesync.h"
#include "lang.h"
#include "settings_defaults.h"
#include "theme.h"
#include "vkbd.h"
#include "glass.h"
#include "json.h"
#include "get_list.h"
#include "sync_core.h"
#include "gba/host.h"
#include "nds/pages.h"
#include <fcntl.h>
#include <sys/file.h>
#include <algorithm>
#include <thread>
#include <cctype>
#include <arpa/inet.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <net/if.h>
#include <signal.h>
#include <sstream>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

using rnds::Color;

namespace banana
{
	// ---- key = value files ------------------------------------------------------------------------------------------
	static std::string trim(const std::string& s)
	{
		size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
		return a == std::string::npos ? "" : s.substr(a, b - a + 1);
	}

	// While a ConfMemo is alive (Settings::open's reading of every row, nothing written meanwhile), each file is read
	// once: RetroArch's ~1500-line retroarch.cfg was read twice a row, ~2.3 ms a row on the RG DS
	static thread_local std::map<std::string, std::map<std::string, std::string>>* confMemo = nullptr;	// (this thread's only)
	// (its files on the heap, not in the memo itself: what confMemo points at is never a local's address, which GCC's
	// dangling-pointer check takes for a leak wherever the memo is made in a small function)
	struct ConfMemo
	{
		std::unique_ptr<std::map<std::string, std::map<std::string, std::string>>> files;
		ConfMemo() { if (!confMemo) { files = std::make_unique<std::map<std::string, std::map<std::string, std::string>>>(); confMemo = files.get(); } }
		~ConfMemo() { if (files && confMemo == files.get()) confMemo = nullptr; }
		ConfMemo(const ConfMemo&) = delete;
		ConfMemo& operator=(const ConfMemo&) = delete;
	};

	std::string getConfValue(const std::string& path, const std::string& key, const std::string& def)
	{
		std::string ln, r = def;
		if (confMemo)
		{
			auto it = confMemo->find(path);
			if (it == confMemo->end())
			{
				std::map<std::string, std::string> kv;	// (the last line for a key wins, as below)
				std::ifstream f(path);
				while (std::getline(f, ln))
				{
					if (ln.empty() || ln[0] == '#') continue;
					size_t eq = ln.find('=');
					if (eq != std::string::npos) kv[trim(ln.substr(0, eq))] = trim(ln.substr(eq + 1));
				}
				it = confMemo->emplace(path, std::move(kv)).first;
			}
			auto v = it->second.find(key);
			if (v != it->second.end()) r = v->second;
		}
		else
		{
			std::ifstream f(path);
			while (std::getline(f, ln))
			{
				if (ln.empty() || ln[0] == '#') continue;
				size_t eq = ln.find('=');
				if (eq != std::string::npos && trim(ln.substr(0, eq)) == key) r = trim(ln.substr(eq + 1));
			}
		}
		// shell files quote their values
		if (r.size() >= 2 && (r[0] == '"' || r[0] == '\'') && r.back() == r[0]) r = r.substr(1, r.size() - 2);
		return r;
	}

	void setConfValue(const std::string& path, const std::string& key, const std::string& value, const char* sep)
	{
		std::ifstream f(path);
		// a file that is there but can't be read (a card error): left alone, not replaced by one with only this key
		if (!f && access(path.c_str(), F_OK) == 0) return;
		std::string ln, out;
		bool done = false;
		while (std::getline(f, ln))
		{
			size_t eq = ln.find('=');
			bool mine = !ln.empty() && ln[0] != '#' && eq != std::string::npos && trim(ln.substr(0, eq)) == key;
			if (mine && done) continue;	// a second line for the key would win over ours: drop it
			out += mine ? key + sep + value : ln;
			out += "\n";
			done |= mine;
		}
		if (!done) out += key + sep + value + "\n";
		std::string tmp = path + ".new";
		FILE* w = fopen(tmp.c_str(), "w");
		if (!w) return;
		// (a full card: the short copy is dropped and the old file kept, RetroArch's whole retroarch.cfg among them)
		bool ok = fwrite(out.data(), 1, out.size(), w) == out.size();
		ok &= fflush(w) == 0 && fsync(fileno(w)) == 0;
		ok &= fclose(w) == 0;
		if (!ok || rename(tmp.c_str(), path.c_str()) != 0) unlink(tmp.c_str());
	}

	// the key's lines taken out of a key = value file (a system's own value set back to Same as all): written beside
	// and renamed over, only when it had one; an unreadable file left alone
	static void dropConfValue(const std::string& path, const std::string& key)
	{
		std::ifstream f(path);
		if (!f) return;
		std::string ln, out;
		bool had = false;
		while (std::getline(f, ln))
		{
			size_t eq = ln.find('=');
			if (!ln.empty() && ln[0] != '#' && eq != std::string::npos && trim(ln.substr(0, eq)) == key) { had = true; continue; }
			out += ln + "\n";
		}
		if (!had) return;
		std::string tmp = path + ".new";
		FILE* w = fopen(tmp.c_str(), "w");
		if (!w) return;
		bool ok = fwrite(out.data(), 1, out.size(), w) == out.size();
		ok &= fflush(w) == 0 && fsync(fileno(w)) == 0;
		ok &= fclose(w) == 0;
		if (!ok || rename(tmp.c_str(), path.c_str()) != 0) unlink(tmp.c_str());
	}

	static std::string readLine(const std::string& path)
	{
		std::ifstream f(path);
		std::string s;
		std::getline(f, s);
		return trim(s);
	}

	// a list file of the Home server's (banana/homesync-get.txt, -get-failed.txt, -local.txt): a line each, "#" a comment,
	// trailing spaces and CRs not part of it (a file edited on a computer)
	static std::vector<std::string> readListFile(const std::string& path) { return bsync::readListLines(path); }
	static bool writeListFile(const std::string& path, const std::string& header, const std::vector<std::string>& lines) { return bsync::writeListLines(path, header, lines); }

	// the handheld (/etc/banana/board: rgds, rgds-plus); BANANA_BOARD stands in for it in the host tests
	static std::string board_()
	{
		if (const char* b = getenv("BANANA_BOARD")) return b;
		return readLine("/etc/banana/board");
	}

	// a program in the background, not waited for (Wi-Fi coming up takes seconds)
	static void spawn(const char* path, const char* arg, const char* arg2 = nullptr)
	{
		pid_t p = fork();
		if (p == 0)
		{
			if (fork() == 0) { setsid(); execl(path, path, arg, arg2, (char*)nullptr); _exit(127); }
			_exit(0);
		}
		if (p > 0) waitpid(p, nullptr, 0);
	}

	// bananad re-reads its settings on SIGHUP
	static void poke(const char* comm)
	{
		DIR* d = opendir("/proc");
		if (!d) return;
		while (dirent* e = readdir(d))
		{
			if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
			if (readLine(std::string("/proc/") + e->d_name + "/comm") == comm) kill(atoi(e->d_name), SIGHUP);
		}
		closedir(d);
	}

	// ---- palette: ROCKNIXDS Pixel's (RndsUI.cpp darkPal / lightPal), the colours this screen uses (settings_draw.h) ---
	// Update's row: a download going on, a newer version the last check found, or how many update packages wait in
	// banana/updates on the card ("" for none); looked at once every 2 s at most (the list is drawn on every change)
	static std::string updatesWaiting(const std::string& updates, const std::string& run, const std::string& running)
	{
		static time_t at = 0;
		static std::string v;
		time_t now = time(nullptr);
		if (now - at < 2 && at) return v;
		at = now;
		{
			long long a = 0, t = 0;
			int pid = 0;
			std::ifstream(run + "/update-download.pid") >> pid;
			if (pid > 0 && kill(pid, 0) == 0 && sscanf(readLine(run + "/update-download").c_str(), "downloading %lld %lld", &a, &t) == 2 && t > 0)
				return v = "Downloading " + std::to_string((int)(a * 100 / t)) + "%";
			std::string state, last, current, latest;
			std::ifstream f(updates + "/.check");
			for (std::string ln; std::getline(f, ln);)
			{
				if (ln.compare(0, 6, "state=") == 0) state = ln.substr(6);
				else if (ln.compare(0, 11, "last_state=") == 0) last = ln.substr(11);
				else if (ln.compare(0, 8, "current=") == 0) current = ln.substr(8);
				else if (ln.compare(0, 7, "latest=") == 0) latest = ln.substr(7);
			}
			// (a check made by the version before an update isn't this one's)
			if ((state == "newer" || (state == "error" && last == "newer")) && !latest.empty() && (running.empty() || current == running))
				return v = latest + " available";
		}
		int n = 0;
		if (DIR* d = opendir(updates.c_str()))
		{
			while (dirent* e = readdir(d))
			{
				// what `update list` lists (the page's packages): banana/updates/*.update.tar and *.update, not hidden
				// files: a Mac copying to the card leaves "._<name>.update.tar" beside each file (QA: "2 packages" here, 1
				// on the page)
				size_t l = strlen(e->d_name);
				if (e->d_name[0] == '.') continue;
				if ((l > 11 && !strcmp(e->d_name + l - 11, ".update.tar")) || (l > 7 && !strcmp(e->d_name + l - 7, ".update"))) n++;
			}
			closedir(d);
		}
		v = n == 0 ? "" : n == 1 ? "1 package" : std::to_string(n) + " packages";
		return v;
	}

	// ---- the settings ------------------------------------------------------------------------------------------------
	// the texture cache's bytes at 1x, times the panel's area (x2.56 at 1.6x). Measured at 1x (1.6x): a page's frame
	// draws 2.9 MB of it (7.4; its screen and hero boxes are most of that) and the usual pages hold 4.3 MB (10.8) all
	// together, so only a list of any length gets there: a folder in Files, whose names, with each cut of them fit()
	// measured, all stayed (1 to 9 MB a name at 1x, 2 to 19 at 1.6x) until the RAM ran out
	static const size_t CACHE_1X = 8u << 20;

	Settings::Settings(rnds::Backend* b, const std::string& a, const std::string& d, float scale, const std::string& variant)
		: be(b), assets(a), data(d), s(scale), light(variant == "light")
	{
		budget = (size_t)(CACHE_1X * (double)s * s);
		R = rnds::Font::load(assets + "/fonts/PixelifySans-Regular.ttf");
		M = rnds::Font::load(assets + "/fonts/PixelifySans-Medium.ttf");
		const char* tool = getenv("BANANA_WIFI");	// the test's stand-in
		wifiTool = tool ? tool : "/usr/libexec/banana/wifi";
		wifiConf = data + "/wifi.conf";
		const char* btt = getenv("BANANA_BLUETOOTH");	// (the test's stand-in)
		btTool = btt ? btt : "/usr/libexec/banana/bluetooth";
		const char* up = getenv("BANANA_UPDATE");	// (the test: the repo's script, pointed at a test feed)
		updateTool = up ? up : "/usr/libexec/banana/update";
		const char* run = getenv("BANANA_RUN");
		runDir = run ? run : "/run/banana";
		const char* bl = getenv("BANANA_BACKLIGHT");	// (the test's stand-in for /sys/class/backlight)
		backlightDir = bl ? bl : "/sys/class/backlight";
		const char* vt = getenv("BANANA_VOLUME");	// (the test's stand-in for the volume script)
		volumeTool = vt ? vt : "/usr/libexec/banana/volume";
		updatesDir = data + "/updates";
		build();
	}

	void Settings::setVariant(const std::string& value)
	{
		// the Theme setting's value (theme.cpp): its palette, a user theme's colours, files and accent set (or cleared)
		std::string v = applyTheme(value, getConfValue(data + "/settings.conf", "accent", "yellow"));
		bool l = v == "light";
		light = l;
		// the boxes, texts and icons drawn again only for another look (theme, accent, a theme file changed): every
		// Start press comes here, and drawing them all anew made each Settings open ~80 ms slower on the RG DS
		std::string look = v + "|" + value + "|" + std::to_string(rnds::accentTextMode);
		{
			const rnds::Accent& a = rnds::accent;
			for (uint32_t c : { a.base, a.light, a.dark, a.band, a.low }) look += "|" + std::to_string(c);
			for (auto& e : rnds::themeColors) look += "|" + e.first + "=" + std::to_string(e.second);
			const rnds::ThemeFiles& f = rnds::themeFiles;
			look += "|" + f.fontRegular + "|" + f.fontMedium + "|" + f.wallTop + "|" + f.wallBottom + "|" + f.logo + (f.dither ? "|d" : "|-") + (f.switches ? "|s" : "|-");
			look += "|g" + std::to_string(glassLook.blur) + "," + std::to_string(glassLook.pane) + "," + std::to_string(glassLook.edge) + "," + glassLook.frostTop + "," + glassLook.frostBottom;
			struct stat st;
			std::string tp = themePath(value);
			if (!tp.empty() && stat(tp.c_str(), &st) == 0) look += "|" + std::to_string((long long)st.st_mtim.tv_sec) + "." + std::to_string(st.st_mtim.tv_nsec);
		}
		// (and now and then anyway: texts that came and went, a clock's minutes, a scan's networks, would pile up)
		if (look != drawnLook || cache.size() > 1000)	// (also for a new accent: the boxes are drawn again)
		{
			// a Glass theme new here (the boot, or just picked): its frosted pictures made now, beside the menu
			if (look != drawnLook && glassLook.blur > 0)
				glassPrewarm((int)std::lround(X(640)), (int)std::lround(X(480)), (int)std::lround(X(glassLook.blur)));
			cache.clear(); cacheBytes = 0; drawnLook = look;
		}
		// the Carts and Glass themes write in Inter (a clean typeface), the others in the theme's Pixelify Sans. A theme
		// with panels ("settings.glass") and fonts of its own (Plaza's Nunito) writes in those
		bool clean = (v == "carts" || glassLook.blur > 0) && !fontDir.empty() &&
			!(glassLook.blur > 0 && !rnds::themeFiles.fontRegular.empty() && !rnds::themeFiles.fontMedium.empty());
		std::string fonts = clean ? "carts" : rnds::themeFiles.fontRegular + "|" + rnds::themeFiles.fontMedium;
		if (clean != cleanFonts || !R || fonts != fontsLoaded)
		{
			cleanFonts = clean;
			fontsLoaded = fonts;
			// a user theme's fonts (rnds::themeFiles) on its Pixel palettes; one that doesn't load: the theme's
			const std::string& ownR = rnds::themeFiles.fontRegular, &ownM = rnds::themeFiles.fontMedium;
			R = rnds::Font::load(clean ? fontDir + "/Inter-Regular.ttf" : !ownR.empty() ? ownR : assets + "/fonts/PixelifySans-Regular.ttf");
			M = rnds::Font::load(clean ? fontDir + "/Inter-Medium.ttf" : !ownM.empty() ? ownM : assets + "/fonts/PixelifySans-Medium.ttf");
			if (!R || !M)
			{
				R = rnds::Font::load(assets + "/fonts/PixelifySans-Regular.ttf");
				M = rnds::Font::load(assets + "/fonts/PixelifySans-Medium.ttf");
				cleanFonts = false;
			}
		}
	}

	// time zones as POSIX TZ rules (glibc reads them from TZ with no zoneinfo files): the offset and the summer time
	// rules as they stand, one entry per rule with the places that follow it (from tzdata 2026e's footers: tail -1 of
	// the zoneinfo file; Casablanca is left out, its Ramadan changes are no POSIX rule)
	static const struct { const char* name; const char* tz; } ZONES[] = {
		{ "UTC", "UTC0" },
		{ "Reykjavik, Accra, Dakar", "GMT0" },
		{ "London, Dublin, Lisbon", "GMT0BST,M3.5.0/1,M10.5.0" },
		{ "Lagos, Algiers, Kinshasa", "WAT-1" },
		{ "Amsterdam, Berlin, Paris, Rome", "CET-1CEST,M3.5.0,M10.5.0/3" },
		{ "Johannesburg, Harare", "SAST-2" },
		{ "Athens, Helsinki, Kyiv", "EET-2EEST,M3.5.0/3,M10.5.0/4" },
		{ "Cairo", "EET-2EEST,M4.5.5/0,M10.5.4/24" },
		{ "Istanbul, Riyadh, Nairobi", "<+03>-3" },
		{ "Moscow", "MSK-3" },
		{ "Tehran", "<+0330>-3:30" },
		{ "Dubai, Baku", "<+04>-4" },
		{ "Kabul", "<+0430>-4:30" },
		{ "Karachi, Tashkent, Almaty", "PKT-5" },
		{ "India, Sri Lanka", "IST-5:30" },
		{ "Kathmandu", "<+0545>-5:45" },
		{ "Dhaka", "<+06>-6" },
		{ "Yangon", "<+0630>-6:30" },
		{ "Bangkok, Jakarta, Hanoi", "<+07>-7" },
		{ "Beijing, Singapore, Perth", "CST-8" },
		{ "Tokyo, Seoul", "JST-9" },
		{ "Darwin", "ACST-9:30" },
		{ "Adelaide", "ACST-9:30ACDT,M10.1.0,M4.1.0/3" },
		{ "Brisbane, Guam", "AEST-10" },
		{ "Sydney, Melbourne", "AEST-10AEDT,M10.1.0,M4.1.0/3" },
		{ "Noumea, Solomon Islands", "<+11>-11" },
		{ "Fiji", "<+12>-12" },
		{ "Auckland", "NZST-12NZDT,M9.5.0,M4.1.0/3" },
		{ "Tonga, Samoa", "<+13>-13" },
		{ "Pago Pago", "SST11" },
		{ "Honolulu", "HST10" },
		{ "Anchorage", "AKST9AKDT,M3.2.0,M11.1.0" },
		{ "Los Angeles, Tijuana", "PST8PDT,M3.2.0,M11.1.0" },
		{ "Phoenix, Vancouver, Yukon", "MST7" },
		{ "Denver", "MST7MDT,M3.2.0,M11.1.0" },
		{ "Mexico City, Calgary", "CST6" },
		{ "Chicago", "CST6CDT,M3.2.0,M11.1.0" },
		{ "Bogota, Lima, Panama, Winnipeg", "<-05>5" },
		{ "Havana", "CST5CDT,M3.2.0/0,M11.1.0/1" },
		{ "New York, Toronto", "EST5EDT,M3.2.0,M11.1.0" },
		{ "Caracas, La Paz, Manaus", "<-04>4" },
		{ "Puerto Rico, Santo Domingo", "AST4" },
		{ "Halifax", "AST4ADT,M3.2.0,M11.1.0" },
		{ "Santiago", "<-04>4<-03>,M9.1.6/24,M4.1.6/24" },
		{ "St. John's", "NST3:30NDT,M3.2.0,M11.1.0" },
		{ "Buenos Aires, Sao Paulo", "<-03>3" },
		{ "Fernando de Noronha", "<-02>2" },
		{ "Azores", "<-01>1<+00>,M3.5.0/0,M10.5.0/1" },
		{ "Cape Verde", "<-01>1" },
	};

	// on the RG DS Plus a shader's GPU pass heats the chip enough to slow the CPU in a long session (Golden Sun: Dark
	// Dawn at 2x: none 0.0% missed refreshes in 6 min, the LCD grid 0.6-1%, measured 2026-10-18)
	// two texts joined, each translated on its own: the joined text has no line of its own in a translation, so a help
	// with a note added for one handheld (the RG DS Plus's shader note) stayed English (i18n report, 2026-10-25)
	static std::string joinTr(const std::string& a, const std::string& b) { return lang::tr(a) + " " + lang::tr(b); }
	static const char* PLUS_SHADER_NOTE = "On the Plus a shader also heats the chip: a heavy 3D game can drop frames after a few minutes. Give such a game None on its own page (X in the library).";

	// Settings > Nintendo DS > Shader's choices: Banana's shaders, then the card's own (banana/shaders/<name>.frag,
	// SuperDrastic's shader format: README.txt there). Made again each time Settings loads the row (load()), so a shader
	// copied over file sharing while the menu runs is listed without a restart
	static void shaderChoices(const std::string& data, std::vector<std::string>& shaderNames, std::vector<std::string>& shaderValues)
	{
		shaderNames = { "None (smooth)", "Sharp pixels (integer)", "Crisp", "Crisp + DS colours", "LCD grid", "LCD grid + colours", "FSR", "LCD (DS colours)", "LCD 1x", "LCD 3x", "Fast LCD",
			  "DS colours", "Retro", "Bevel", "Sharp bilinear", "Sharp + scanlines", "Fast CRT", "FXAA", "Integer fill", "LCD grid 2x",
			  "Dot (MiZai)", "Dot (MiZai, RG DS+)", "Retro tiles", "DraStic LCD", "DraStic LCD + colours", "DraStic Quilez",
			  "DraStic sharp", "DraStic sharp + colours", "DraStic fast LCD", "DraStic fast LCD + colours" };
		shaderValues = { "none", "ds-integer", "ds-crisp", "ds-crisp-color", "ds-grid", "ds-grid-color", "ds-fsr", "lcd1x-nds", "lcd1x", "lcd3x", "zfast-lcd",
			  "nds-color", "retro-v2", "bevel", "sharp-bilinear", "sharp-bilinear-scanlines", "zfast-crt", "fxaa", "ds-integer-fill", "ds-grid-2x",
			  "nnddss-dot-mizai", "nnddss-dot-mizai-rgds", "nnddss-retro-tiles", "drastic-lcd1x", "drastic-lcd1x-nds-color", "drastic-quilez",
			  "drastic-sharp-bilinear", "drastic-sharp-bilinear-nds-color", "drastic-zfast-lcd", "drastic-zfast-lcd-nds-color" };
		if (DIR* d = opendir((data + "/shaders").c_str()))
		{
			std::vector<std::string> own;
			while (dirent* e = readdir(d))
			{
				std::string n = e->d_name;
				if (n.size() > 5 && n[0] != '.' && n.compare(n.size() - 5, 5, ".frag") == 0)
				{
					// only names of letters, digits and . _ + - (the README says so): the name goes into the launchers'
					// settings files, and one with a space, a ";" or a "$" broke them (or ran what it held, before kv-env)
					std::string base = n.substr(0, n.size() - 5);
					if (base.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._+-") == std::string::npos)
						own.push_back(base);
				}
			}
			closedir(d);
			std::sort(own.begin(), own.end());
			for (auto& n : own)
				if (std::find(shaderValues.begin(), shaderValues.end(), n) == shaderValues.end()) { shaderNames.push_back(n + " (card)"); shaderValues.push_back(n); }
		}
	}

	// the panels' backlights (N2): backlight1 lights the top panel, backlight0 the bottom one (both handhelds' device
	// trees); a level file holds "<top> <bottom>" in thousandths, or one number for both (before 0.4.2)
	// Settings > Other systems > each RetroArch system's emulator: the cores that can run it, the image's first (the
	// default), shown when installed: in the image (/usr/lib/libretro) or downloaded with RetroArch's Core Downloader
	// (/data/retroarch/cores, libretro_directory). run-retroarch looks in the same two places.
	// Picture size's choices (Other systems > Picture & sound, and each system's page): ra_scale
	static const std::vector<std::string> SCALE_HINTS = { "As RetroArch has it.", "The game's shape, as large as fits.",
		"Sharp, even pixels at a whole-number size, with a black margin.", "The whole screen. Some games look stretched." };
	static const struct RaSystem { const char* id; const char* label; std::vector<std::pair<const char*, const char*>> cores; } RA_SYSTEMS[] = {
		{ "gba", "Game Boy Advance", { { "gpsp", "gpSP" }, { "mgba", "mGBA" }, { "bananagba", "BananaGBA" }, { "vba_next", "VBA Next" }, { "vbam", "VBA-M" }, { "meteor", "Meteor" } } },
		{ "gbc", "Game Boy Color", { { "gambatte", "Gambatte" }, { "mgba", "mGBA" }, { "gearboy", "Gearboy" }, { "tgbdual", "TGB Dual" } } },
		{ "gb", "Game Boy", { { "gambatte", "Gambatte" }, { "mgba", "mGBA" }, { "gearboy", "Gearboy" }, { "tgbdual", "TGB Dual" } } },
		{ "arduboy", "Arduboy", { { "ardens", "Ardens" }, { "arduous", "Arduous" } } },
		{ "nes", "NES", { { "fceumm", "FCEUmm" }, { "banananes", "BananaNES" }, { "nestopia", "Nestopia UE" }, { "mesen", "Mesen" }, { "quicknes", "QuickNES" } } },
		{ "snes", "Super Nintendo", { { "snes9x", "Snes9x" }, { "bananasnes", "BananaSNES" }, { "snes9x2010", "Snes9x 2010" }, { "snes9x2005_plus", "Snes9x 2005 Plus" },
			{ "snes9x2005", "Snes9x 2005" }, { "snes9x2002", "Snes9x 2002" }, { "bsnes", "bsnes" }, { "bsnes_mercury_performance", "bsnes-mercury" }, { "mesen-s", "Mesen-S" } } },
		{ "megadrive", "Mega Drive", { { "picodrive", "PicoDrive" }, { "genesis_plus_gx", "Genesis Plus GX" }, { "clownmdemu", "clownmdemu" }, { "blastem", "BlastEm" } } },
		{ "fds", "Famicom Disk System", { { "fceumm", "FCEUmm" }, { "nestopia", "Nestopia UE" }, { "mesen", "Mesen" } } },
		{ "mastersystem", "Master System", { { "picodrive", "PicoDrive" }, { "genesis_plus_gx", "Genesis Plus GX" }, { "gearsystem", "Gearsystem" }, { "smsplus", "SMS Plus GX" } } },
		{ "gamegear", "Game Gear", { { "picodrive", "PicoDrive" }, { "genesis_plus_gx", "Genesis Plus GX" }, { "gearsystem", "Gearsystem" }, { "smsplus", "SMS Plus GX" } } },
		{ "sg-1000", "SG-1000", { { "picodrive", "PicoDrive" }, { "genesis_plus_gx", "Genesis Plus GX" }, { "gearsystem", "Gearsystem" } } },
		{ "megacd", "Mega CD", { { "picodrive", "PicoDrive" }, { "genesis_plus_gx", "Genesis Plus GX" } } },
		{ "sega32x", "32X", { { "picodrive", "PicoDrive" } } },
		{ "ngp", "Neo Geo Pocket", { { "race", "RACE" }, { "mednafen_ngp", "Beetle NeoPop" } } },
		{ "ngpc", "Neo Geo Pocket Color", { { "race", "RACE" }, { "mednafen_ngp", "Beetle NeoPop" } } },
		{ "wonderswan", "WonderSwan", { { "mednafen_wswan", "Beetle Cygne" } } },
		{ "wonderswancolor", "WonderSwan Color", { { "mednafen_wswan", "Beetle Cygne" } } },
		{ "atarilynx", "Lynx", { { "handy", "Handy" }, { "mednafen_lynx", "Beetle Lynx" }, { "holani", "Holani" } } },
		{ "virtualboy", "Virtual Boy", { { "mednafen_vb", "Beetle VB" } } },
		{ "pokemini", "Pokémon mini", { { "pokemini", "PokeMini" } } },
		{ "pcengine", "PC Engine", { { "mednafen_pce_fast", "Beetle PCE FAST" }, { "mednafen_pce", "Beetle PCE" }, { "mednafen_supergrafx", "Beetle SuperGrafx" }, { "geargrafx", "Geargrafx" } } },
		{ "pcenginecd", "PC Engine CD", { { "mednafen_pce_fast", "Beetle PCE FAST" }, { "mednafen_pce", "Beetle PCE" }, { "mednafen_supergrafx", "Beetle SuperGrafx" }, { "geargrafx", "Geargrafx" } } },
		{ "atari2600", "Atari 2600", { { "stella", "Stella" }, { "stella2014", "Stella 2014" } } },
		{ "atari7800", "Atari 7800", { { "prosystem", "ProSystem" }, { "a7800", "A7800" } } },
		{ "colecovision", "ColecoVision", { { "gearcoleco", "Gearcoleco" }, { "bluemsx", "blueMSX" } } },
		{ "intellivision", "Intellivision", { { "freeintv", "FreeIntv" } } },
		{ "vectrex", "Vectrex", { { "vecx", "vecx" } } },
		{ "odyssey2", "Odyssey 2", { { "o2em", "O2EM" } } },
		{ "tic-80", "TIC-80", { { "tic80", "TIC-80" } } },
		{ "c64", "Commodore 64", { { "vice_x64sc", "VICE x64sc" }, { "vice_x64", "VICE x64" } } },
		{ "zxspectrum", "ZX Spectrum", { { "fuse", "Fuse" } } },
		{ "atari800", "Atari 800", { { "atari800", "Atari800" } } },
		{ "atari5200", "Atari 5200", { { "atari800", "Atari800" }, { "a5200", "a5200" } } },
		{ "psx", "PlayStation", { { "pcsx_rearmed", "PCSX ReARMed" }, { "swanstation", "SwanStation" }, { "mednafen_psx", "Beetle PSX" } } },
		{ "n64", "Nintendo 64", { { "mupen64plus_next", "Mupen64Plus-Next" }, { "parallel_n64", "ParaLLEl N64" } } },
		{ "amstradcpc", "Amstrad CPC", { { "cap32", "Caprice32" }, { "crocods", "CrocoDS" } } },
		{ "arcade", "Arcade", { { "fbneo", "FinalBurn Neo" }, { "mame2003_plus", "MAME 2003-Plus" }, { "mame2010", "MAME 2010" }, { "fbalpha2012", "FB Alpha 2012" } } },
		{ "neogeo", "Neo Geo", { { "fbneo", "FinalBurn Neo" }, { "mame2003_plus", "MAME 2003-Plus" }, { "fbalpha2012", "FB Alpha 2012" } } },
		{ "cps1", "CPS-1", { { "fbneo", "FinalBurn Neo" }, { "mame2003_plus", "MAME 2003-Plus" }, { "fbalpha2012", "FB Alpha 2012" } } },
		{ "cps2", "CPS-2", { { "fbneo", "FinalBurn Neo" }, { "mame2003_plus", "MAME 2003-Plus" }, { "fbalpha2012", "FB Alpha 2012" } } },
		{ "cps3", "CPS-3", { { "fbneo", "FinalBurn Neo" }, { "fbalpha2012", "FB Alpha 2012" } } },
		{ "dos", "DOS", { { "dosbox_pure", "DOSBox Pure" }, { "dosbox_core", "DOSBox-core" }, { "dosbox_svn", "DOSBox SVN" } } },
	};
	// Per system configurations' rows: "Manufacturer - System", listed by manufacturer then system (arcade boards with no
	// one maker: the name alone)
	static std::string systemRowLabel(const std::string& id)
	{
		static const std::map<std::string, std::pair<const char*, const char*>> MAKER = {
			{ "amstradcpc", { "Amstrad", "CPC" } },
			{ "atari2600", { "Atari", "2600" } }, { "atari7800", { "Atari", "7800" } }, { "atarilynx", { "Atari", "Lynx" } },
			{ "wonderswan", { "Bandai", "WonderSwan" } }, { "wonderswancolor", { "Bandai", "WonderSwan Color" } },
			{ "cps1", { "Capcom", "CPS-1" } }, { "cps2", { "Capcom", "CPS-2" } }, { "cps3", { "Capcom", "CPS-3" } },
			{ "colecovision", { "Coleco", "ColecoVision" } }, { "vectrex", { "GCE", "Vectrex" } },
			{ "atari800", { "Atari", "800, XL and XE" } }, { "atari5200", { "Atari", "5200" } },
			{ "c64", { "Commodore", "64" } }, { "zxspectrum", { "Sinclair", "ZX Spectrum" } },
			{ "odyssey2", { "Magnavox", "Odyssey 2" } }, { "intellivision", { "Mattel", "Intellivision" } },
			{ "pcengine", { "NEC", "PC Engine" } }, { "pcenginecd", { "NEC", "PC Engine CD" } },
			{ "fds", { "Nintendo", "Famicom Disk System" } }, { "gameandwatch", { "Nintendo", "Game & Watch" } },
			{ "gb", { "Nintendo", "Game Boy" } }, { "gba", { "Nintendo", "Game Boy Advance" } }, { "gbc", { "Nintendo", "Game Boy Color" } },
			{ "nes", { "Nintendo", "NES" } }, { "n64", { "Nintendo", "Nintendo 64" } }, { "pokemini", { "Nintendo", "Pokémon mini" } },
			{ "snes", { "Nintendo", "Super Nintendo" } }, { "virtualboy", { "Nintendo", "Virtual Boy" } },
			{ "sega32x", { "Sega", "32X" } }, { "gamegear", { "Sega", "Game Gear" } }, { "mastersystem", { "Sega", "Master System" } },
			{ "megacd", { "Sega", "Mega CD" } }, { "megadrive", { "Sega", "Mega Drive" } }, { "sg-1000", { "Sega", "SG-1000" } },
			{ "neogeo", { "SNK", "Neo Geo" } }, { "ngp", { "SNK", "Neo Geo Pocket" } }, { "ngpc", { "SNK", "Neo Geo Pocket Color" } },
			{ "psx", { "Sony", "PlayStation" } }, { "psp", { "Sony", "PlayStation Portable" } },
			{ "dos", { "PC", "DOS" } },
		};
		auto it = MAKER.find(id);
		if (it == MAKER.end()) return "";
		return std::string(it->second.first) + " - " + it->second.second;
	}
	static bool coreInstalled(const std::string& core)
	{
		return access(("/usr/lib/libretro/" + core + "_libretro.so").c_str(), F_OK) == 0
			|| access(("/data/retroarch/cores/" + core + "_libretro.so").c_str(), F_OK) == 0;
	}
	static void coreChoices(const RaSystem& sys, std::vector<std::string>& names, std::vector<std::string>& values)
	{
		names.clear(); values.clear();
		for (const auto& c : sys.cores)
			if (coreInstalled(c.first)) { names.push_back(c.second); values.push_back(c.first); }
	}
	// which cores are installed, for every system: Settings builds its rows again when a download changed it
	static std::string coreSignature()
	{
		std::string sig;
		for (const auto& sys : RA_SYSTEMS)
			for (const auto& c : sys.cores) sig += coreInstalled(c.first) ? '1' : '0';
		return sig;
	}

	static const char* BACKLIGHT[2] = { "backlight1", "backlight0" };
	static int backlightPair(const std::string& path, int i)
	{
		int t = 0, b = 0;
		FILE* f = fopen(path.c_str(), "r");
		if (!f) return -1;
		int n = fscanf(f, "%d %d", &t, &b);
		fclose(f);
		if (n < 1) return -1;
		if (n == 1) b = t;
		int v = i == 0 ? t : b;
		return v > 0 && v <= 1000 ? v : -1;
	}

	static bool tileless(const std::string& section);
	// the systems a home server syncs, as the Home server systems page lists them (its homesync.<id> rows) and Get games
	// names them
	struct HomeSystem { const char* id; const char* name; };
	static const HomeSystem HOME_SYSTEMS[] = { { "nds", "Nintendo DS" }, { "gba", "Game Boy Advance" }, { "gbc", "Game Boy Color" }, { "gb", "Game Boy" },
		{ "nes", "NES" }, { "snes", "Super Nintendo" }, { "megadrive", "Mega Drive" }, { "c64", "Commodore 64" }, { "zxspectrum", "ZX Spectrum" }, { "psx", "PlayStation" }, { "n64", "Nintendo 64" }, { "gameandwatch", "Game & Watch" } };

	void Settings::build()
	{
		std::string menu = data + "/settings.conf", power = data + "/bananad.conf", sd = data + "/superdrastic.conf";
		std::string dcfg = "/data/drastic/config/drastic.cfg";
		auto add = [&](const char* section, const char* icon, const char* label, const char* help, const std::string& file,
			const char* key, std::vector<std::string> names, std::vector<std::string> values, Item::Kind kind = Item::CHOICE)
		{
			Item it;
			it.section = section; it.icon = icon; it.label = label; it.help = help; it.file = file; it.key = key;
			it.names = names; it.values = values; it.kind = kind;
			items.push_back(it);
		};
		// L2, R2, L3 and R3, a row each (keys <prefix>l2<suffix>...: nds_btn_l2, ra_btn_r3.snes), R3's help saying the RG DS
		// Plus has none. As INFO rows (a hotkeys page's) they show those keys' rows as they are now (mirror), key "hk"
		auto buttonRows = [&](const char* section, const char* icon, const std::string& help, const std::string& file, const std::string& prefix,
			const std::string& suffix, const std::vector<std::string>& names, const std::vector<std::string>& values, Item::Kind kind = Item::CHOICE)
		{
			for (const char* b : { "L2", "R2", "L3", "R3" })
			{
				const std::string key = prefix + (char)tolower(b[0]) + b[1] + suffix;
				const std::string h = help + (std::string(b) == "R3" ? " (The RG DS Plus has no R3.)" : "");
				add(section, icon, b, h.c_str(), file, kind == Item::INFO ? "hk" : key.c_str(), names, values, kind);
				if (kind == Item::INFO) items.back().mirror = key;
			}
		};
		// each row: what it is, in a sentence (help); then what the chosen option does, short and plain (hint)
		auto hint = [&](std::vector<std::string> h) { items.back().hints = h; };
		const char* D = "Look & sound";
		{
			// Banana's three, then the themes in banana/themes on the card and the image's examples (theme.h)
			std::vector<std::string> names = { "Dark", "Light", "Carts" }, values = { "dark", "light", "carts" };
			for (auto& t : userThemes()) { names.push_back(t.name); values.push_back(t.value); }
			add(D, "picture", "Theme", "How the menu looks. Your own themes go in banana/themes on the card.",
				menu, "theme", names, values);
		}
		add(D, "picture", "Theme options", "The theme's colours, its game pictures and its motion.", "", "theme_options", {}, {}, Item::PAGE);
		// the Theme options page (Look & sound > Theme options): what the theme chosen above does
		{
			const char* TO = "Theme options";
			add(TO, "picture", "Accent colour", "The colour of the selection, the logo and the boot animation's banana.", menu, "accent",
				{ "Yellow", "Orange", "Blue", "Red", "Green", "Purple", "Pink" }, { "yellow", "orange", "blue", "red", "green", "purple", "pink" });
			add(TO, "picture", "Text on accent", "The colour of the text on the selection.", menu, "accent_text",
				{ "Auto", "Dark", "Light" }, { "auto", "dark", "light" });
			hint({ "Dark or light, whichever reads better on the accent colour.", "Always dark text.", "Always light text." });
			add(TO, "picture", "Game pictures", "What the games show: the cartridges, Glass's cards, Plaza's tiles.", menu, "ds_cart_art",
				{ "Box art", "Game icon" }, { "box", "icon" });
			hint({ "The covers Scrape artworks fetched. A game without one shows its own icon.",
				"A DS game's own icon, as the DSi menu shows it. Other games show their logo, or their box art without one." });
			add(TO, "picture", "Motion", "The menu's gentle movement and shine.", menu, "motion", { "On", "Off" }, { "on", "off" });
			hint({ "The menu moves and shines.", "The menu holds still, and saves a little battery." });
			add(TO, "picture", "Reset theme options", "The accent, its text, the game pictures and motion as they first were. Press A twice.",
				"", "theme_reset", { "" }, { "" }, Item::ACTION);
		}
		add(D, "picture", "Screens", "Each screen's brightness, and its colours.", "", "screens_page", {}, {}, Item::PAGE);
		// the Screens page (Look & sound > Screens): each panel its own backlight (N2); F + volume steps both
		{
			const char* SC = "Screens";
			add(SC, "picture", "Top brightness", "How bright the top screen is. F + volume changes both screens, in games too.", "", "top",
				{ "10%", "20%", "30%", "40%", "50%", "60%", "70%", "80%", "90%", "100%" }, { "100", "200", "300", "400", "500", "600", "700", "800", "900", "1000" }, Item::BRIGHTNESS);
			add(SC, "picture", "Bottom brightness", "How bright the bottom screen is. F + volume changes both screens, in games too.", "", "bottom",
				{ "10%", "20%", "30%", "40%", "50%", "60%", "70%", "80%", "90%", "100%" }, { "100", "200", "300", "400", "500", "600", "700", "800", "900", "1000" }, Item::BRIGHTNESS);
			add(SC, "picture", "Screen colours", "", "", "colors", {}, {}, Item::PAGE);
		}
		add(D, "music", "Sound", "The volume, the menu's sounds and the speakers' EQ.", "", "sound_page", {}, {}, Item::PAGE);
		// the Sound page (Look & sound > Sound)
		{
			const char* SO = "Sound";
			add(SO, "music", "Volume", "The speakers or headphones. The volume keys change it anywhere.", "", "",
				{ "0%", "10%", "20%", "30%", "40%", "50%", "60%", "70%", "80%", "90%", "100%" }, { "0", "10", "20", "30", "40", "50", "60", "70", "80", "90", "100" }, Item::VOLUME);
			add(SO, "music", "Menu sounds", "The menu's clicks, and the cartridge sound when a game starts.", menu, "sounds",
				{ "Normal", "Quiet", "Off" }, { "on", "quiet", "off" });
			hint({ "The menu plays its sounds.", "The menu's sounds, softer than the games.", "The menu is silent. Games keep their sound." });
			add(SO, "music", "Speaker EQ", "Evens out the speakers. Headphones stay as they are.", "", "speaker_eq_page", {}, {}, Item::PAGE);
		}
		add(D, "picture", "Home row", "Which systems are on it, where the apps go, and whether it goes round.", "", "home_row", {}, {}, Item::PAGE);
		// the Home row page (Look & sound > Home row)
		{
			const char* HR = "Home row";
			add(HR, "picture", "Shown systems", "Which systems are on the home row. A opens the list.", "", "shelves", {}, {}, Item::PAGE);
			add(HR, "picture", "Arcade systems", "Where Arcade, Neo Geo and the CPS systems go on the home row.", menu, "arcade_tile",
				{ "In an Arcade tile", "With the systems" }, { "on", "off" });
			hint({ "With games in two or more of them, one Arcade tile holds them. A opens it, B goes back.", "Each has its own tile on the row, as before." });
			add(HR, "picture", "Apps", "Where Files, Bshare, PortMaster and the Store's apps go on the home row.", menu, "apps_tile",
				{ "In an Apps tile", "With the systems" }, { "on", "off" });
			hint({ "One Apps tile at the end of the row holds every app.", "Each app has its own tile on the row, among the systems." });
			add(HR, "picture", "Endless row", "Whether the home row goes round, the first system after the last.", menu, "home_endless",
				{ "On", "Off" }, { "on", "off" });
			hint({ "The row goes round: right on the last is the first again.", "The row has two ends, as a game list. Plaza's pages always do." });
		}
		add(D, "picture", "Clock", "How the time shows on the top screen.", menu, "clock", { "24-hour", "12-hour" }, { "24h", "12h" });
		hint({ "Like 14:30.", "Like 2:30 PM." });
		{
			// the date's formats, each shown with today's date
			time_t now = time(nullptr);
			struct tm t;
			localtime_r(&now, &t);
			std::vector<std::string> names, values;
			for (int i = 0; lang::DATE_FORMATS[i]; i++) { values.push_back(lang::DATE_FORMATS[i]); names.push_back(lang::date(lang::DATE_FORMATS[i], t)); }
			add(D, "picture", "Date", "How the date shows on the top screen, in the themes that show it.", menu, "date_format", names, values);
			hint({ "Month, then day.", "Day, then month.", "Day, then month, with dots.", "Year, month, day.", "The month's name, then the day.",
				"The day, then the month's name.", "The weekday, the month's name, the day.", "The weekday, the day, the month's name." });
		}
		add(D, "picture", "Battery", "How the battery shows on the top screen.", menu, "battery", { "Icon", "Icon and %" }, { "icon", "percent" });
		hint({ "Just the battery icon.", "The icon, and how full it is in percent." });
		add(D, "picture", "Boot animation", "The bananas and the cartridge as the handheld starts.", menu, "splash", { "On", "Off" }, { "on", "off" });
		hint({ "Plays as it starts, and backwards as it shuts down.", "Goes straight to the menu, and straight to black." });
		const char* P = "Sleep & power";
		add(P, "moon", "Sleep when idle", "Puts the handheld to sleep when you leave it alone. Your game pauses.", power, "autosleep_minutes",
			{ "Never", "5 minutes", "10 minutes", "15 minutes", "30 minutes" }, { "0", "5", "10", "15", "30" });
		add(P, "moon", "Dim when idle", "Lowers the screens when you leave the handheld alone.", power, "dim_minutes",
			{ "Never", "1 minute", "2 minutes", "5 minutes" }, { "0", "1", "2", "5" });
		add(P, "moon", "Closing the lid", "What happens when you close the lid.", power, "lid_sleep", { "Sleeps", "Does nothing" }, { "yes", "no" });
		items.back().hints = { "It sleeps. Open the lid to carry on where you were.", "The screens go dark, but the game keeps running." };
		add(P, "moon", "Power off after sleeping", "Asleep this long (not while charging), the game is saved where you are and the handheld turns itself off, so the battery keeps for weeks. Press power to start it again: it goes straight back into the game.",
			power, "poweroff_after_sleep_minutes", { "Never", "15 minutes", "30 minutes", "1 hour", "2 hours" }, { "0", "15", "30", "60", "120" });
		add(P, "moon", "Waking up", "How the handheld wakes from sleep.",
			power, "fast_resume", { "Fast", "Careful" }, { "yes", "no" });
		items.back().hints = { "Wakes up quickly.", "Wakes up a little slower, the safest way. Chosen by itself if waking ever goes wrong." };
		add(P, "moon", "LEDs", "Green when on, red when the battery is low, amber while charging.", power, "led_brightness",
			{ "Bright", "Dim", "Off" }, { "255", "40", "0" });
		items.back().hints = { "Full brightness.", "Softer lights.", "No lights." };
		// Nintendo DS: what both emulators share first (the emulator, the buttons, quick resume, the DS's language and
		// name), then Emulator configurations: a page for each emulator's own settings, in that emulator's files, both
		// whichever is chosen (to set one up before switching to it), as Other systems' Per system configurations. Both draw the DS's 3D with SuperDrastic's Gengis Engine, always (run-drastic, run-bananads).
		const char* N = "Nintendo DS";
		add(N, "nds", "Emulator", "Which emulator plays DS games. X on a game picks one for that game only.",
			menu, "nds_emulator", { "SuperDrastic", "BananaDS" }, { "superdrastic", "bananads" });
		items.back().hints = { "DraStic: the fastest. Its own settings are in Emulator configurations.", "Banana's own, built on melonDS: the most accurate. Its own settings are in Emulator configurations." };
		add(N, "nds", "Quick resume", "What quitting a game does.",
			menu, "quick_resume", { "Off", "On" }, { "off", "on" });
		items.back().hints = { "Quitting ends the game. Next time it starts from its title screen.", "Quitting keeps your place, even through a shutdown. Next time the game carries on from there." };
		// the DS's own language (its firmware's), in both emulators at once: a game that has several picks it (#22)
		add(N, "nds", "DS language", "The DS's language. Games with several languages start in it.",
			"", "ds_language", { "English", "Japanese", "French", "German", "Italian", "Spanish" }, { "1", "0", "2", "3", "4", "5" });
		// L2, R2, L3 and R3's jobs, the same in both emulators (the DS buttons page below; nds-buttons)
		add(N, "nds", "Buttons", "What L2, R2, L3 and R3 do in DS games, the same in both emulators.", "", "ds_buttons", {}, {}, Item::PAGE);
		// the DS's own name (its firmware's user name), in both emulators at once: what a game calls you (#30)
		add(N, "nds", "DS name", "What DS games call you. Up to 10 characters.",
			"", "ds_name", {}, {}, Item::PAGE);
		// each emulator's own page, the one in use marked
		add(N, "nds", "Emulator configurations", "Each DS emulator's own settings: picture, speed, sound and hotkeys.", "", "nds_emus", {}, {}, Item::PAGE);
		{
			const char* EC = "Emulator configurations";
			add(EC, "nds", "SuperDrastic", "DraStic's settings: picture, speed, sound and hotkeys.", "", "nds_emu_sd", {}, {}, Item::PAGE);
			add(EC, "nds", "BananaDS", "BananaDS's settings: picture, speed, sound and hotkeys.", "", "nds_emu_bds", {}, {}, Item::PAGE);
		}
		std::vector<std::string> shaderNames, shaderValues;
		shaderChoices(data, shaderNames, shaderValues);
		std::string shaderHelpS = "Sharp pixels: every DS pixel an exact square, no blur (4x4 on the RG DS Plus, 2x2 in a frame on the RG DS). Crisp: exact pixel-area scaling. Grid and LCD: the DS's screen grid. Colours: the DS's own, duller colours. CRT: a TV's scanlines. FSR: smooth edges, the heaviest. None: smooth scaling, no GPU work. Your own: .frag files in banana/shaders (letters, digits and . _ + - in the name).";
		if (board_() == "rgds-plus") shaderHelpS = joinTr(shaderHelpS, PLUS_SHADER_NOTE);
		const char* shaderHelp = shaderHelpS.c_str();
		// the BananaDS page (Nintendo DS > BananaDS): /data/bananads/bananads.conf
		{
			const char* BD = "BananaDS";
			const std::string bds = "/data/bananads/bananads.conf";
			add(BD, "nds", "Shader", shaderHelp, bds, "kms.shader", shaderNames, shaderValues);
			add(BD, "nds", "3D resolution", "How sharp DS games' 3D is drawn.",
				bds, "render.scale", { "1x", "2x", "3x (experimental)", "4x (experimental)" }, { "1", "2", "3", "4" });
			items.back().def = "2";	// (#250: smallest to largest, left to right; 2x stays the default, as run-bananads writes it)
			items.back().hints = { "The DS's own size: the lightest.", "Twice the DS's size: sharper 3D.", "Three times the DS's size. Experimental: a busy 3D scene can slow down.", "Four times, the Plus screens' own size: the sharpest. Experimental: a busy 3D scene can slow down." };
			add(BD, "nds", "Edge marking", "Outlines around 3D models, as in Zelda, Kirby and Pokémon battles.",
				bds, "render.edge_marking", { "On", "Off" }, { "on", "off" });
			items.back().hints = { "Outlines drawn, as on a DS.", "Outlines left out." };
			add(BD, "nds", "Fog", "The distance fog some games draw in 3D.", bds, "render.fog", { "On", "Off" }, { "on", "off" });
			items.back().hints = { "Fog drawn, as on a DS.", "Fog left out." };
			add(BD, "nds", "Frame pacing", "How DS frames line up with the screens.",
				bds, "kms.pace", { "Panels", "DS rate" }, { "display", "ds" });
			items.back().hints = { "A new frame every screen refresh: the smoothest. Games run 0.3% fast, the sound matched.", "The DS's own speed. A frame shows twice about every 6 seconds." };
			// experimental: BananaDS's kms.lowlat (its docs/SETTINGS.md): no queue, frames aimed at the vblank
			// (run-ahead left out in 0.5.0: it never fit a refresh on these handhelds, agent-qa LL2; run-bananads turns a card's into on)
			add(BD, "nds", "Low latency (experimental)", "How soon a press shows on the screens. Experimental.",
				bds, "kms.lowlat", { "Off", "On" }, { "off", "on" });
			items.back().hints = { "Frames queued as usual: the steadiest.", "No frame queue: a press shows about two refreshes sooner." };
			add(BD, "nds", "CPU clock", "How fast the processor runs in DS games.",
				bds, "cpugov", { "Saves battery", "Always full" }, { "on", "off" });
			items.back().hints = { "Finds the lowest speed each game runs at full speed, and remembers it.", "Always the top speed. Uses more battery." };
			add(BD, "nds", "Timing", "How closely the DS's two processors keep in step.",
				bds, "core.slice", { "Accurate", "Fast" }, { "64", "auto" });
			items.back().hints = { "As melonDS does it. Works with every game.", "About 10% faster, but it can break a game: Golden Sun: Dark Dawn loses its 3D world." };
			// BananaDS's core.arm9_mhz (2026-11-04, the owner): how fast the DS's own CPU runs, past a DS's and a DSi's: a game
			// that loses its own frames in busy places keeps them (Origin HeartGold's towns: 2.8% lost at 133 MHz, none at 1066)
			add(BD, "nds", "DS CPU speed", "How fast the DS's own CPU runs. DSi games keep their own.",
				bds, "core.arm9_mhz", { "67 MHz (DS)", "133 MHz (DSi)", "266 MHz", "533 MHz", "1066 MHz", "2133 MHz" }, { "67", "133", "266", "533", "1066", "2133" });
			items.back().hints = { "A DS's real speed.", "A DSi's speed.", "Faster than a DS: a game may behave differently.", "Faster than a DS: a game may behave differently.", "Stops a game's own slowdown in busy places (Origin HeartGold's towns). A game may behave differently.", "The fastest. A game may behave differently." };
			add(BD, "nds", "Microphone", "Whether games hear the real microphone.",
				bds, "mic.source", { "On", "Off" }, { "device", "none" });
			items.back().hints = { "Games hear the microphone: blow or speak when a game asks.", "Games hear nothing. The in-game menu's Blow still works." };
			add(BD, "nds", "Mic sensitivity", "How loud a sound must be to reach the game.",
				bds, "mic.threshold", { "Medium", "High", "Low", "Gate off" }, { "0.05", "0.02", "0.15", "0" });
			items.back().hints = { "Words and blows get through, the room's noise doesn't.", "Even quiet sounds get through.", "Only loud sounds get through.", "Everything the microphone hears, the speaker's sound too." };
			// the DS Pokémon companion (ui/src/nds, docs/superpowers/specs/2026-11-02-nds-pokemon-companion-design.md): the
			// owner's name for it, "(alpha)" until the owner drops it. BananaDS only: SuperDrastic has no memory export
			add(BD, "nds", "NDS Pokémon companion (alpha)", "A helper for DS Pokémon games on the touch screen. Early version, BananaDS only.",
				menu, "nds_companion", { "Off", "On" }, { "off", "on" });
			items.back().hints = { "No companion.", "A small icon in the touch screen's corner opens your battle, party, what to catch here, a guide and the Pokédex. The game keeps running." };
			add(BD, "nds", "Challenge mode", "For a Nuzlocke-style run. Needs the NDS Pokémon companion on.",
				menu, "nds_challenge", { "Off", "On" }, { "off", "on" });
			items.back().hints = { "The companion shows everything as usual.", "The companion keeps your first encounter on each route and the Pokémon you lost." };
			add(BD, "nds", "Hotkeys", "The buttons that do something in BananaDS's games.", "", "hotkeys_bds", {}, {}, Item::PAGE);
			add(BD, "nds", "Reset BananaDS", "Restores BananaDS's settings. Saves, states and game clocks stay. Press A twice.",
				"", "nds-reset-bananads", { "" }, { "" }, Item::ACTION);
		}
		// the SuperDrastic page (Nintendo DS > SuperDrastic): superdrastic.conf and DraStic's drastic.cfg
		{
			const char* SD = "SuperDrastic";
			add(SD, "nds", "Shader", shaderHelp, sd, "DSFLIP_SHADER", shaderNames, shaderValues);
			add(SD, "nds", "3D resolution", "How sharp DS games' 3D is drawn.", dcfg, "hires_3d", { "1x", "2x" }, { "0", "1" });
			items.back().def = "1";	// (#250: as BananaDS's row, 1x on the left; 2x stays the default, as DraStic's own drastic.cfg)
			items.back().hints = { "The DS's own size: the lightest.", "Twice the DS's size: sharper 3D, at full speed." };
			add(SD, "nds", "Threaded 3D", "How the DS's 3D is drawn alongside the game.",
				dcfg, "threaded_3d", { "On", "Off" }, { "1", "0" });
			items.back().hints = { "Drawn beside the game: the faster way.", "Drawn in step with the game. For a game whose 3D shows on the wrong screen or a frame late (the Dragon Quest games)." };
			add(SD, "nds", "CPU clock", "How fast the processor runs in DS games.",
				sd, "DSFLIP_CPUGOV", { "Saves battery", "Always full" }, { "1", "0" });
			items.back().hints = { "Finds the lowest speed each game runs at full speed, and remembers it.", "Always the top speed. Uses more battery." };
			add(SD, "nds", "Frame pacing", "How DS frames line up with the screens.",
				sd, "DSFLIP_PACE", { "Panels", "DS rate" }, { "panels", "ds" });
			items.back().hints = { "A new frame every screen refresh: the smoothest. Games run 0.3% fast, the sound matched.", "The DS's own speed. A frame shows twice about every 6 seconds." };
			// (Off first: SuperDrastic's own default, as in 0.4.2; its scale is not BananaDS's)
			add(SD, "nds", "Microphone", "Whether games hear the real microphone, and how loud a sound must be.",
				sd, "DSHOOK_MIC_THRESH", { "Off", "Medium", "High", "Low" }, { "0", "0.15", "0.03", "0.3" });
			items.back().hints = { "Games hear nothing. The in-game menu's Blow still works.", "Words and blows get through, the room's noise doesn't.", "Even quiet sounds get through.", "Only loud sounds get through." };
			// experimental: SuperDrastic's DSFLIP_LOWLAT (run-drastic): no queue, each frame at the next vblank, DraStic held
			add(SD, "nds", "Low latency (experimental)", "How soon a press shows on the screens. Experimental.",
				sd, "DSFLIP_LOWLAT", { "Off", "On" }, { "0", "1" });
			items.back().hints = { "Frames queued as usual: the steadiest.", "No frame queue: a press shows about a refresh and a half sooner. Heavy scenes can stutter a little." };
			add(SD, "nds", "Hotkeys", "The buttons that do something in SuperDrastic's games.", "", "hotkeys_sd", {}, {}, Item::PAGE);
			add(SD, "nds", "Reset buttons", "Puts DraStic's buttons back as printed, F opening its menu. Press A twice.",
				"", "nds-reset-buttons", { "" }, { "" }, Item::ACTION);
			add(SD, "nds", "Reset DraStic", "Restores DraStic's settings. Saves, states and cheats stay. Press A twice.",
				"", "nds-reset-drastic", { "" }, { "" }, Item::ACTION);
		}
		// Other systems (RetroArch and BananaFront): first what every system's games share (Second screen and Picture &
		// sound as pages), then Per system configurations: a page for each system (addSystemRows) with its emulator,
		// its own values over the shared ones and its buttons; Reset RetroArch last
		const char* O = "Other systems";
		add(O, "gamepad", "Screen", "Which screen other systems' games play on.",
			"/data/retroarch/retroarch.cfg", "video_monitor_index", { "Top", "Bottom" }, { "2", "1" });
		items.back().hints = { "Games play on the top screen.", "Games play on the bottom screen." };
		add(O, "gamepad", "RetroAchievements", "How strict achievements are.",
			"/data/retroarch/retroarch.cfg", "cheevos_hardcore_mode_enable", { "Softcore", "Hardcore" }, { "false", "true" });
		items.back().hints = { "Save states, rewind and cheats still work.", "Those are locked, and unlocks count as hardcore on retroachievements.org." };
		add(O, "gamepad", "Quick resume", "What quitting a game does.", "/data/retroarch/retroarch.cfg", "savestate_auto_save", { "Off", "On" }, { "false", "true" });
		items.back().hints = { "Quitting ends the game. Next time it starts from its title screen.", "Quitting keeps your place. Next time the game carries on from there (not in Hardcore)." };
		add(O, "gamepad", "Frontend", "What runs the systems other than the DS, N64 and PlayStation.",
			menu, "ra_frontend", { "Auto", "BananaFront", "RetroArch" }, { "auto", "bananafront", "retroarch" });
		items.back().hints = { "BananaFront for the systems tested on it, RetroArch for the rest.", "BananaOS's own: lighter on the battery and quicker to start, with RetroArch's saves and settings.", "Always RetroArch, with its own menu and Core Downloader." };
		add(O, "gamepad", "Second screen", "What the other screen shows while a game plays.", "", "ra_second", {}, {}, Item::PAGE);
		add(O, "picture", "Picture & sound", "Shader, screen border, VSync and audio latency for RetroArch games.", "", "ra_picture", {}, {}, Item::PAGE);
		{
			const char* SS = "Second screen";
			add(SS, "gamepad", "Second screen", "What the other screen shows while a game plays. A Commodore 64 or ZX Spectrum game also gets a touch keyboard there: put the game on the top screen.",
				menu, "retroarch_panel", { "Game panel", "Off" }, { "panel", "off" });
			items.back().hints = { "Achievements and tiles to save, load, open the menu, fast-forward and quit (by touch on the bottom screen).", "The other screen stays dark." };
			// (#75: a light menu, and a panel beside the game that doesn't light the room)
			add(SS, "picture", "Game panel theme", "The game panel's colours.",
				menu, "retroarch_panel_theme", { "As the menu", "Dark" }, { "theme", "dark" });
			items.back().hints = { "The menu's theme.", "Dark whatever the menu's theme is: less light beside the game." };
			add(SS, "picture", "Game panel when idle", "What the game panel does when you leave it alone.",
				menu, "bottom_idle_mode", { "Dims", "Turns off", "Stays on" }, { "dim", "off", "on" });
			items.back().hints = { "It dims. A touch or a button lights it again.", "It turns off. A touch or a button lights it again.", "It stays on." };
			add(SS, "picture", "Game panel idle time", "How long the game panel waits before it dims or turns off.",
				menu, "bottom_idle_seconds", { "After 10 s", "After 30 s", "After 1 minute" }, { "10", "30", "60" });
			add(SS, "gamepad", "Pokémon companion", "The GBA Pokémon games' pages on the second screen, as on the DS. Inspired by PokeDaisy by Lidor Itzhari.",
				menu, "pokemon_companion", { "Off", "On" }, { "off", "on" });
			items.back().hints = { "No companion.", "Battle, party, a guide, the map and more, in Ruby, Sapphire, Emerald, FireRed, LeafGreen and the ROM hacks Unbound, Gaia, Glazed, Heart & Soul, Lazarus, Seaglass and SoulGold. Needs Second screen on." };
			// (the DS companion's challenge mode for the GBA games: gba/host.h's Session, read at each game's start)
			add(SS, "gamepad", "Challenge mode", "For a Nuzlocke-style run: the companion keeps your first encounter in each area and the Pokémon you lost, as the DS one does (Here and Log pages). Needs the Pokémon companion on.",
				menu, "gba_challenge", { "Off", "On" }, { "off", "on" });
			items.back().hints = { "The companion shows everything as usual.", "It keeps your first encounter in each area and the Pokémon you lost (Here and Log pages). Needs the Pokémon companion on." };
			add(SS, "gamepad", "Game companion", "Info about other GBA games on the second screen. Inspired by PokeDaisy.",
				menu, "game_companion", { "Off", "On" }, { "off", "on" });
			items.back().hints = { "No companion.", "Status, the fight, the map, the bag and your progress. Needs Second screen on." };
		}
		{
			const char* PS = "Picture & sound";
			// (#273: Display appropriate, each system the look of its own screen - one look for all put an LCD's grid
			// over the console games or scanlines over the handheld ones. The system's "display" in systems.conf;
			// usr/libexec/banana/shader-look picks the look for both frontends)
			add(PS, "picture", "Shader", "A look for RetroArch's games.",
				menu, "ra_shader", { "Off", "LCD", "CRT", "Sharp pixels", "Display appropriate" }, { "off", "lcd", "crt", "sharp", "auto" });
			items.back().hints = { "The picture as it is.", "A handheld's LCD grid.", "A CRT's scanlines.", "Sharp pixels at any size.", "Each system as its own screen: an LCD's grid for the handhelds (Game Boy, GBA), a CRT's scanlines for the consoles (NES, Super Nintendo, Mega Drive, PlayStation...)." };
			add(PS, "picture", "Screen border", "What fills the space around a game's picture.",
				menu, "ra_border", { "Off", "On" }, { "off", "on" });
			items.back().hints = { "Black around the picture.", "A quiet border in the menu's colours, the picture at a sharp size." };
			add(PS, "picture", "Picture size", "How big other systems' games are drawn.",
				menu, "ra_scale", { "Default", "Fit", "Pixel perfect", "Full screen" }, { "default", "fit", "integer", "full" });
			items.back().hints = SCALE_HINTS;
			add(PS, "music", "Audio latency", "How soon the sound follows the game.",
				menu, "ra_audio_latency", { "Low (32 ms)", "Default (64 ms)", "Safe (128 ms)" }, { "32", "64", "128" });
			items.back().hints = { "The quickest. A busy game can crackle.", "The usual balance.", "The safest: no crackle, a little more delay." };
			add(PS, "picture", "VSync", "Whether frames wait for the screen's refresh.",
				menu, "ra_vsync", { "On", "Off" }, { "on", "off" });
			items.back().hints = { "Nothing tears.", "Games run as fast as they can. The screen can show a half-drawn frame." };
			// (#219: RetroArch's own key, which BananaFront follows too - its in-game switch is forgotten at the next
			// start, and nothing in the menu set it; Screen border has the picture's size to itself while it is on)
			add(PS, "picture", "Integer scaling", "Whether the picture is a whole multiple of the game's size.",
				"/data/retroarch/retroarch.cfg", "video_scale_integer", { "Off", "On" }, { "false", "true" });
			items.back().hints = { "The picture as large as the screen takes.", "Sharp pixels at a whole multiple, black around it." };
			// (#314: Gambatte's own core options, in its file as RetroArch's Core Options writes them and BananaFront reads
			// them - which has no menu for them. The file's keys and values: gambatte-libretro's libretro_core_options.h.
			// A value from RetroArch's menu that isn't a choice here (custom, always) is shown as it is and kept, load())
			const char* GO = "/data/retroarch/config/Gambatte/Gambatte.opt";
			add(PS, "picture", "Game Boy colours", "The colours Game Boy games are drawn in, in the Gambatte emulator.",
				GO, "gambatte_gb_colorization", { "Grey", "Green", "Game Boy Color's", "Super Game Boy's", "Auto" }, { "disabled", "internal", "GBC", "SGB", "auto" });
			items.back().hints = { "Four shades of grey.", "The first Game Boy's green screen (or the Internal Palette chosen in RetroArch's Core Options).", "The colours a Game Boy Color gives the game.", "The colours a Super Game Boy gives the game.", "The most colourful of the game's own palettes." };
			add(PS, "picture", "GBC colour correction", "Whether Game Boy Color games get the colours of its screen, in the Gambatte emulator.",
				GO, "gambatte_gbc_color_correction", { "On", "Off" }, { "GBC only", "disabled" });
			items.back().hints = { "Softer colours, as a Game Boy Color's screen showed them.", "The game's own colours: brighter and stronger." };
		}
		// each system's page (Other systems > Per system configurations > the system; its row: addSystemRows): its emulator, then its own screen, second
		// screen, shader and border, each "Same as all" at first (no line in settings.conf: the general
		// value, which the choice shows in brackets), then its buttons. Read by run-retroarch, run-bananafront and the
		// game's start in banana-ui (the screen and the second screen)
		{
			coreSig = coreSignature();
			const std::vector<std::string> btnNames = { "Game's own", "Fast-forward", "Save state", "Load state", "Menu", "Pause", "Screenshot", "Nothing" };
			const std::vector<std::string> btnValues = { "game", "ff", "save", "load", "menu", "pause", "screenshot", "none" };
			const char* btnHelp = "Alone, in this system's games. Game's own: the game's button. Fast-forward: on, and off again (as F + R2). Save and load state: the current slot (as F + R and F + L). Menu: RetroArch's (as F + X). With F held, the button is RetroArch's hotkey.";
			for (const auto& sys : RA_SYSTEMS)
			{
				const std::string sec = sys.label, id = sys.id;
				const char* S = sec.c_str();
				// its emulator among the cores installed for it (the image's, then those RetroArch's Core Downloader got)
				std::vector<std::string> names, values;
				coreChoices(sys, names, values);
				if (!names.empty())
				{
					const char* help = id == "gba"
						? "The emulator for GBA games. gpSP: the fastest. mGBA: the most accurate, and the one RetroAchievements accepts for hardcore. Cores downloaded with RetroArch's Core Downloader (its Online Updater) are listed here too."
						: "The emulator (RetroArch core) for this system's games: the first is BananaOS's own. Cores downloaded with RetroArch's Core Downloader (its Online Updater) are listed here too.";
					add(S, "gamepad", "Emulator", help, menu, ("core." + id).c_str(), names, values);
				}
				// a value of its own, or the general one (general: that row's key)
				auto own = [&](const char* icon, const char* label, const char* help, const char* key, const char* general,
					std::vector<std::string> names, std::vector<std::string> values, std::vector<std::string> hints)
				{
					names.insert(names.begin(), "Same as all"); values.insert(values.begin(), "");
					hints.insert(hints.begin(), "As set for all systems, in brackets.");
					add(S, icon, label, help, menu, (std::string(key) + "." + id).c_str(), names, values);
					items.back().hints = hints;
					items.back().inherit = general;
				};
				own("gamepad", "Screen", "Which screen this system's games play on.", "ra_screen", "video_monitor_index",
					{ "Top", "Bottom" }, { "top", "bottom" }, { "Its games play on the top screen.", "Its games play on the bottom screen." });
				own("gamepad", "Second screen", "What the other screen shows while this system's games play.", "retroarch_panel", "retroarch_panel",
					{ "Game panel", "Off" }, { "panel", "off" },
					{ "Achievements and tiles to save, load, open the menu, fast-forward and quit.", "The other screen stays dark." });
				own("picture", "Shader", "A look for this system's games.", "ra_shader", "ra_shader",
					{ "Off", "LCD", "CRT", "Sharp pixels", "Display appropriate" }, { "off", "lcd", "crt", "sharp", "auto" },
					{ "The picture as it is.", "A handheld's LCD grid.", "A CRT's scanlines.", "Sharp pixels at any size.", "The look of the screen this system was made for: an LCD's grid for a handheld, a CRT's scanlines for a console." });
				own("picture", "Screen border", "What fills the space around this system's picture.", "ra_border", "ra_border",
					{ "Off", "On" }, { "off", "on" },
					{ "Black around the picture.", "A quiet border in the menu's colours, the picture at a sharp size." });
				own("picture", "Picture size", "How big this system's games are drawn.", "ra_scale", "ra_scale",
					{ "Default", "Fit", "Pixel perfect", "Full screen" }, { "default", "fit", "integer", "full" }, SCALE_HINTS);
				// the emulator's own options (ra-coreopts writes them into its options file): no line, the emulator's own
				if (id == "gba" || id == "gbc")
				{
					add(S, "picture", "Colour correction", "Colours as the handheld's own screen showed them.",
						menu, ("ra_colour." + id).c_str(), { "Emulator's own", "On", "Off" }, { "", "on", "off" });
					items.back().hints = { "As the emulator has it.", "Softer colours, as on the real screen the games were made for.",
						"The colours as the game stores them: brighter and stronger." };
				}
				if (id == "gb")
				{
					add(S, "picture", "Game Boy palette", "The colours of Game Boy games.",
						menu, "ra_gb_palette.gb", { "Emulator's own", "Grey", "Green", "Pocket", "Game Boy Color", "Super Game Boy" },
						{ "", "grey", "green", "pocket", "gbc", "sgb" });
					items.back().hints = { "As the emulator has it.", "Shades of grey.", "The original Game Boy's green.",
						"The Game Boy Pocket's paler screen.", "The colours a Game Boy Color gave the game. Gambatte and mGBA only.",
						"The colours a Super Game Boy gave the game. Gambatte and mGBA only." };
				}
				// L2, R2, L3 and R3 alone, and A and B, X and Y swapped (ra_btn_l2.<system>... ra_swap_ab.<system>,
				// ra_swap_xy.<system>; run-retroarch). No line: the image's template (R2 fast-forwards in the 2D systems'
				// games), else the game's own
				if (id == "gba")
				{
					// (the Pokémon and game companions' switch: the second screen's menu or the companion, as the corner
					// button does; Back, beside F, by default)
					std::vector<std::string> n = btnNames, v = btnValues;
					n.insert(n.end() - 1, "Companion");
					v.insert(v.end() - 1, "companion");
					buttonRows(S, "gamepad", std::string(btnHelp) + " Companion: the second screen switches between its menu and the Pokémon or Game companion (F always shows the menu).",
						menu, "ra_btn_", "." + id, n, v);
					// the back button beside F: no RetroPad button of the game's, so Companion or nothing (banana-ui's)
					add(S, "gamepad", "Back", "The button beside F, in this system's games. Companion: the second screen switches between its menu and the Pokémon or Game companion, as the button in its top-right corner does (F always shows the menu).",
						menu, "ra_btn_back.gba", { "Companion", "Nothing" }, { "companion", "none" });
				}
				else
					buttonRows(S, "gamepad", btnHelp, menu, "ra_btn_", "." + id, btnNames, btnValues);
				// (two rows since #343, ra_swap_xy.<system> made from ra_swap_ab.<system> on a card from before)
				add(S, "gamepad", "Swap A and B", "On: A and B swap places in this system's games and in RetroArch's own menu while one runs: for hands used to the other layout. F + a button stays as printed.",
					menu, ("ra_swap_ab." + id).c_str(), { "Off", "On" }, { "off", "on" });
				add(S, "gamepad", "Swap X and Y", "On: X and Y swap places in this system's games and in RetroArch's own menu while one runs: for hands used to the other layout. F + a button stays as printed.",
					menu, ("ra_swap_xy." + id).c_str(), { "Off", "On" }, { "off", "on" });
			}
		}
		// the PSP's page: PPSSPP is its own program (run-psp), so the screen its games play on and what the other one
		// shows, as the others' Screen and Second screen rows (ra_screen.psp, retroarch_panel.psp; "Same as all": Other
		// systems' own rows)
		{
			const char* S = "PlayStation Portable";
			add(S, "gamepad", "Screen", "Which screen PSP games play on.", menu, "ra_screen.psp",
				{ "Same as all", "Top", "Bottom" }, { "", "top", "bottom" });
			items.back().hints = { "As set for all systems, in brackets.", "Its games play on the top screen.", "Its games play on the bottom screen." };
			items.back().inherit = "video_monitor_index";
			add(S, "gamepad", "Second screen", "What the other screen shows while PSP games play.", menu, "retroarch_panel.psp",
				{ "Same as all", "Game panel", "Off" }, { "", "panel", "off" });
			items.back().hints = { "As set for all systems, in brackets.", "Achievements and tiles to save, load, open PPSSPP's menu, fast-forward and quit.", "The other screen stays dark." };
			items.back().inherit = "retroarch_panel";
		}
		add(O, "gamepad", "Per system configurations", "Each system's own settings: its emulator, screen, look and buttons.",
			"", "ra_systems", {}, {}, Item::PAGE);
		// RetroArch itself, on its own menu (run-ra-menu: the Apps shelf's RetroArch entry)
		add(O, "gamepad", "Open RetroArch", "RetroArch's own menu: cores, playlists and its updater. F + Start comes back.",
			"", "ra_open", { "" }, { "" }, Item::ACTION);
		add(O, "gamepad", "Reset RetroArch", "Restores RetroArch's settings. Saves, states and your account stay. Press A twice.",
			"", "ra_reset", { "" }, { "" }, Item::ACTION);
		const char* W = "Network";
		add(W, "phone", "Wi-Fi", "The wireless network.", menu, "wifi", { "On", "Off" }, { "on", "off" });
		items.back().hints = { "Wi-Fi on. A on Networks joins one.", "Wi-Fi off. Saves battery." };
		add(W, "phone", "Network", "Networks nearby. A on one joins it.", "", "network", {}, {}, Item::PAGE);
		add(W, "phone", "Bluetooth", "Controllers, headphones and speakers.", "", "net_bt", {}, {}, Item::PAGE);
		add(W, "phone", "File sharing", "Share the card on your network: on or off, login, password and SSH.", "", "net_share", {}, {}, Item::PAGE);
		// the Bluetooth page (Network > Bluetooth)
		{
			const char* BT = "Bluetooth";
			add(BT, "phone", "Bluetooth", "Controllers, headphones and speakers.",
				menu, "bluetooth", { "Off", "On" }, { "off", "on" });
			items.back().hints = { "Off: the radio unpowered, saving battery.", "On. Bluetooth devices, below, pairs them." };
			add(BT, "phone", "Bluetooth devices", "The devices paired and around. A pairs, connects or disconnects one.", "", "bt_devices", {}, {}, Item::PAGE);
			add(BT, "phone", "Bluetooth audio", "How sound plays on Bluetooth headphones.",
				menu, "bt_audio", { "Low latency", "Best quality" }, { "latency", "quality" });
			items.back().hints = { "The sound as close to the picture as Bluetooth gets: for games.", "The best sound the headphones have, a little later and a little more battery." };
		}
		// the File sharing page (Network > File sharing), SSH with it
		{
			const char* FS = "File sharing";
			add(FS, "phone", "File sharing", "The card as a shared folder on your network, over Wi-Fi.", menu, "share", { "Off", "On" }, { "off", "on" });
			items.back().hints = { "Not shared.", "A computer opens it as \\\\<address>\\banana." };
			add(FS, "phone", "Sharing login", "Who can open the shared card.",
				menu, "share_login", { "Name and password", "Guest" }, { "password", "guest" });
			items.back().hints = { "The name and password below, for SMB and SFTP. Windows needs one.", "Anyone on the network, and no SFTP. Only on a network you trust." };
			add(FS, "phone", "Sharing name and password", "", "", "share_account", {}, {}, Item::PAGE);
			add(FS, "phone", "SSH", "A shell on the handheld from a computer, over Wi-Fi.", menu, "ssh", { "Off", "On" }, { "off", "on" });
			items.back().hints = { "Off.", "On: ssh root@<address>." };
		}
		add(W, "phone", "Home server", "Your saves synced, and your games, from your own RomM or Romhost server.",
			"", "homesync", {}, {}, Item::PAGE);
		const char* S = "System";
		{
			// the languages there are files for, each in its own name; the help names who translated them
			std::vector<std::string> names, codes;
			// (each sentence translated on its own: the joined help has no line in a language file, so it stayed English)
			std::string help = lang::tr("The language of the menu and the settings. Lines not yet translated stay in English.");
			for (auto& l : lang::available(assets + "/../lang"))
			{
				names.push_back(l.name); codes.push_back(l.code);
				if (!l.by.empty())
				{
					std::string t = lang::tr("{name} ({English name}): translated by {translator}.");
					for (auto [k, v] : { std::pair<std::string, std::string>{ "{name}", l.name }, { "{English name}", l.nameEn }, { "{translator}", l.by } })
						for (size_t at = t.find(k); at != std::string::npos; at = t.find(k, at + v.size())) t.replace(at, k.size(), v);
					help += " " + t;
				}
			}
			langHelp = help;
			if (names.size() > 1) add(S, "gear", "Language", langHelp.c_str(), menu, "language", names, codes);
		}
		{
			std::vector<std::string> names, tzs;
			for (auto& z : ZONES) { names.push_back(z.name); tzs.push_back(z.tz); }
			add(S, "gear", "Time zone", "Your time zone, for the clock and your games. Summer time is included.",
				menu, "timezone", names, tzs);
		}
		// (#348: the Store, Activity, Banana Player, PortMaster's own entry... left out of the play time: playtime.h)
		add(S, "gear", "Apps in play time", "Whether the time spent in apps (the Store, Activity, Banana Player, PortMaster and the other Store apps) counts as play time, in the menu and in Activity. Games and ports always count.",
			menu, "playtime_apps", { "Counted", "Not counted" }, { "on", "off" });
		items.back().hints = { "Apps count as play time, as games do.", "Only games count. Time already counted stays." };
		add(S, "gear", "Updates", "New versions of Banana: checking, installing, and going back.", "", "sys_updates", {}, {}, Item::PAGE);
		add(D, "picture", "Scrape artworks", "Covers, logos and title screens: fetch them, for the systems you pick.", "", "sys_boxart", {}, {}, Item::PAGE);
		// the account the first-time setup asks for, here too (#56: skipped there, logging in meant the whole setup again):
		// A types its name, then its password, and the site says at once whether they work (startRaCheck)
		add(S, "gear", "RetroAchievements account", "Your retroachievements.org account, for achievements in every emulator. Type its name, then its password: the login is checked at once.",
			"", "ra_account", {}, {}, Item::PAGE);
		// the Updates page (System > Updates)
		{
			const char* UP = "Updates";
			add(UP, "gear", "Update", "A new version from GitHub or the card. It starts on the next restart.", "", "update", {}, {}, Item::PAGE);
			add(UP, "gear", "Test versions", "Whether the update check counts test versions.",
				menu, "update_prerelease", { "Included", "Left out" }, { "on", "off" });
			items.back().hints = { "Test versions count. Every release so far is one.", "Only stable versions." };
			add(UP, "gear", "Update check", "When Banana looks for a new version. Nothing downloads without you.",
				menu, "update_daily", { "When asked", "Daily" }, { "off", "on" });
			items.back().hints = { "Only when you choose Check for updates.", "Also once a day, when Wi-Fi connects." };
			add(UP, "gear", "Previous version", "Restarts into the version from before the last update. Press A twice.", "", "switch", { "" }, { "" }, Item::ACTION);
		}
		// the Scrape artworks page (Look & sound > Scrape artworks); its Systems page's rows are addShelfRows()
		{
			const char* BA = "Scrape artworks";
			add(BA, "picture", "Fetch artworks", "Covers, logos, title screens, genres and years for the systems picked. Needs Wi-Fi.",
				"", "scrape", {}, {}, Item::PAGE);
			add(BA, "picture", "Systems", "Which systems' games get artworks.", "", "art_systems", {}, {}, Item::PAGE);
			add(BA, "picture", "Artworks from", "Where covers come from.",
				menu, "boxart_source", { "libretro", "libretro + Twilight", "Twilight first", "IGDB first" }, { "libretro", "both", "twilight", "igdb" });
			items.back().hints = { "libretro's collections.", "libretro, then TwilightBoxart for the covers it lacks.", "TwilightBoxart first, where it has them.",
				"IGDB first, then libretro. Needs the IGDB login below." };
			// each screen's cover: the one Artworks from picked, or one source's for every game (a system's own and a
			// game's own over it: the pages below, the game's page). The scrape fetches what they name
			add(BA, "picture", "Top screen", "The cover the top screen shows. Run Fetch artworks again after changing it.",
				menu, "boxart_top", { "As fetched", "libretro", "TwilightBoxart", "IGDB" }, { "auto", "libretro", "twilight", "igdb" });
			items.back().hints = { "The cover Artworks from picked.", "libretro's cover.", "TwilightBoxart's cover.", "IGDB's cover. Needs the IGDB login below." };
			add(BA, "picture", "Bottom screen", "The cover on the bottom screen's cartridges. Run Fetch artworks again after changing it.",
				menu, "boxart_bottom", { "As fetched", "libretro", "TwilightBoxart", "IGDB" }, { "auto", "libretro", "twilight", "igdb" });
			items.back().hints = { "The cover Artworks from picked, or the game's icon, as DS cartridges says.", "libretro's cover.", "TwilightBoxart's cover.", "IGDB's cover. Needs the IGDB login below." };
			add(BA, "picture", "Top screen per system", "A system's own cover for the top screen, over the one above.", "", "boxart_top_sys", {}, {}, Item::PAGE);
			add(BA, "picture", "Bottom screen per system", "A system's own cover for the bottom screen, over the one above.", "", "boxart_bottom_sys", {}, {}, Item::PAGE);
			add(BA, "picture", "IGDB login", "IGDB's covers, genres and years need a free Twitch developer app: its Client ID and Client Secret, from dev.twitch.tv/console/apps.",
				"", "igdb_account", {}, {}, Item::PAGE);
		}
		if (access("/run/banana/sd2/slot", F_OK) == 0)	// a second card slot (bananad's sd2 script): the RG DS Plus
		add(S, "gear", "Second SD card", "Games on the card in the second slot.", menu, "sd2_roms", { "Show its games", "Off" }, { "on", "off" });
		items.back().hints = { "Its games show with the others while it's in. exFAT or FAT32.", "Its games stay hidden." };
		add(S, "gear", "Parental controls", "Only the games you allow, and Settings locked by a PIN.", "", "sys_parental", {}, {}, Item::PAGE);
		// the Parental controls page (System > Parental controls; settings_parental.cpp)
		{
			const char* PC = "Parental controls";
			add(PC, "gear", "Parental controls", "Shows only the allowed games, and asks for the PIN before Settings open.",
				menu, "parental", { "Off", "On" }, { "off", "on" });
			items.back().hints = { "Every game shows, and Settings open freely.", "Only the allowed games. Volume and brightness still work." };
			add(PC, "gear", "PIN", "The PIN that unlocks Settings while the controls are on. A changes it.", "", "parental_pin", {}, {}, Item::PAGE);
			add(PC, "gear", "Allowed games", "The games shown while the controls are on. A opens the list.", "", "parental_games", {}, {}, Item::PAGE);
			add(PC, "gear", "Daily play time", "How long games can be played each day. Warnings come 10 minutes and 1 minute before the end; then the game is saved and closed until tomorrow.",
				menu, "parental_minutes", { "No limit", "30 min", "45 min", "1 h", "1 h 30", "2 h", "3 h" }, { "0", "30", "45", "60", "90", "120", "180" });
		}
		add(S, "gear", "First-time setup", "The first boot's setup again, a step at a time.", "", "setup", {}, {}, Item::PAGE);
			add(S, "gear", "Reset options", "Settings back to how they came. Games and saves stay.", "", "sys_reset", {}, {}, Item::PAGE);
			// the Reset options page (System > Reset options), as Android's
			{
				const char* RS = "Reset options";
				add(RS, "gear", "Reset system settings", "Puts the menu, display, sound, power and network settings back. Games and saves stay. Press A twice.",
					"", "reset_system", { "" }, { "" }, Item::ACTION);
				add(RS, "gear", "Reset emulator settings", "Puts every emulator setting back to its default. Your games and saves are untouched. Press A twice.",
					"", "reset_emulator", { "" }, { "" }, Item::ACTION);
			}
		add(S, "gear", "About", "The model, the versions, the storage, the battery and the network.", "", "about", {}, {}, Item::INFO);
		if (!readCredits().empty())
			add(S, "gear", "Credits", "The people behind this version of BananaOS.", "", "credits", {}, {}, Item::PAGE);
		add(S, "gear", "Hotkeys", "The buttons that do something everywhere, and in the menu.", "", "hotkeys", {}, {}, Item::PAGE);
		// (PR #94, swouapiy) last in System, and there only once unlocked: A seven times on About (settings.conf's
		// developer); groupEnd leaves it out until then
		add(S, "gear", "Developer options", "Tools for tracking down problems, such as a recording of what the handheld does.",
			"", "developer", {}, {}, Item::PAGE);
		// the Developer options list: opened from that row, not a tile
		add("Developer options", "gear", "Flight recorder", "Records what the handheld does, in banana/logs/sessions on the card.", power, "recorder",
			{ "Off", "On" }, { "off", "on" });
		items.back().hints = { "Not recording.", "Recording. Hold Select for 2 seconds to mark a moment." };
		add("Developer options", "gear", "Hide developer options", "Takes the Developer options row away again (A seven times on System > About brings it back). Press A twice.",
			"", "dev_hide", { "" }, { "" }, Item::ACTION);
		// the hotkey pages: System > Hotkeys (everywhere and the menu) and one for each emulator (from Nintendo DS and
		// Nintendo DS). What each does, from bananad, the menu, SuperDrastic's drastic.cfg and menu and BananaDS's menu.
		// Rows to read, key "hk": what each does, or for L2, R2, L3 and R3 their Buttons row's job as it is now
		// (buttonRows' mirror: nds_btn_*)
		{
			struct Row { const char* keys; const char* what; const char* help; };
			auto rows = [&](const char* section, const char* icon, std::initializer_list<Row> rs)
			{
				for (auto& r : rs) add(section, icon, r.keys, r.help, "", "hk", { r.what }, { "" }, Item::INFO);
			};
			rows("Hotkeys", "gear", {
				{ "Volume keys", "Volume", "Everywhere, in games too: the speakers, or the headphones while they are in." },
				{ "F + volume", "Brightness", "Everywhere, in games too: both screens' backlights together. Each screen's own: Settings > Look & sound." },
				{ "Power", "Sleep", "Everywhere: a press sleeps (a game is paused where it is), a press wakes. Closing the lid does the same." },
				{ "Hold power", "Shut down", "Everywhere: held for 2 seconds. A game running saves first." },
				{ "Back twice", "Quit", "In a port (PortMaster's games, and PortMaster itself) and in PICO-8: Back pressed twice quickly." },
				{ "Back", "Back to Splore", "In a PICO-8 game started from Splore: back to Splore's list." },
				{ "Menu: START", "Settings", "In the menu: Settings. Y there: Sleep, Restart and Shut down." },
				{ "Menu: SELECT", "Search", "In the menu: search every system's games by name." },
				{ "Menu: X", "Resume, options", "On the home row: the system's last game. On a game: its page (name, box art, emulator, delete)." },
				{ "Menu: L / R", "A page", "In a game list or a settings list: five at a time. Up and down too." },
			});
			const char* dsHelp = "In a DS game, in both emulators, as Nintendo DS > Buttons has it now; that page gives it another job.";
			rows("SuperDrastic hotkeys", "nds", {
				{ "F", "Its menu", "In SuperDrastic: save, load, quick settings (volume, brightness), quit." },
				{ "F + START", "Quit", "In SuperDrastic: back to the menu, the spot saved to resume from when Quick resume is on." },
				{ "F + SELECT", "Swap the screens", "In SuperDrastic: the DS's top screen on the bottom panel and its bottom screen on the top one (touch follows it: the RG DS's top touchscreen; on the RG DS Plus no touch while swapped), and back. Kept for each game." },
				{ "F + R", "Save state", "In SuperDrastic: DraStic's quick save state." },
				{ "F + L", "Load state", "In SuperDrastic: loads it back." },
			});
			buttonRows("SuperDrastic hotkeys", "nds", dsHelp, "", "nds_btn_", "", {}, {}, Item::INFO);
			rows("BananaDS hotkeys", "nds", {
				{ "F / HOME", "Its menu", "In BananaDS: save, load, quick settings, achievements, quit." },
				{ "F + START", "Quit", "In BananaDS: your spot saved, then back to the menu." },
				{ "F + SELECT", "Swap the screens", "In BananaDS: the DS's top screen on the bottom panel and its bottom screen on the top one (touch follows it: the RG DS's top touchscreen; on the RG DS Plus no touch while swapped), and back. Kept for each game." },
				{ "F + R", "Save state", "In BananaDS: to slot 1." },
				{ "F + L", "Load state", "In BananaDS: slot 1, loaded back." },
			});
			buttonRows("BananaDS hotkeys", "nds", dsHelp, "", "nds_btn_", "", {}, {}, Item::INFO);
		}
		// Power: Y on the groups (no tile of its own: the grid is the six above), straight from the home screen's START
		// the DS buttons page (Nintendo DS > Buttons): L2, R2, L3 and R3's jobs in banana/settings.conf (nds_btn_*, defaults
		// in settings_defaults.cpp), given to both emulators as they start (nds-buttons: BananaDS's input.<button>, DraStic's
		// controls and SuperDrastic's DSFLIP_SWAP_BUTTONS). The other buttons are the DS's own, as printed
		{
			const char* DB = "DS buttons";
			const std::vector<std::string> names = { "Swap screens", "Fast-forward", "Blow on the mic", "Save state", "Load state", "Menu",
				"DS A", "DS B", "DS X", "DS Y", "DS L", "DS R", "DS START", "DS SELECT", "Nothing" };
			const std::vector<std::string> values = { "swap", "ff", "blow", "save", "load", "menu", "a", "b", "x", "y", "l", "r", "start", "select", "none" };
			const char* help = "In a DS game, in both emulators. Swap screens: as F + SELECT. Fast-forward: on, and off again. Blow on the mic: the game hears a blow while it is held, the microphone on or off. Save and load state: as F + R and F + L. F + a button and HOME keep their own (the Hotkeys page).";
			buttonRows(DB, "nds", help, menu, "nds_btn_", "", names, values);
			// (one row for both pairs before #343; players asked for A and B swapped with X and Y as printed. A card
			// from before has nds_swap_xy made from nds_swap_ab at the start: normalizeSettings)
			add(DB, "nds", "Swap A and B", "Swaps A and B in both DS emulators, for hands used to the other layout.",
				menu, "nds_swap_ab", { "Off", "On" }, { "off", "on" });
			items.back().hints = { "A and B as printed.", "A presses B, B presses A." };
			add(DB, "nds", "Swap X and Y", "Swaps X and Y in both DS emulators, for hands used to the other layout.",
				menu, "nds_swap_xy", { "Off", "On" }, { "off", "on" });
			items.back().hints = { "X and Y as printed.", "X presses Y, Y presses X." };
			add(DB, "nds", "Reset buttons", "L2, R2, L3 and R3 back to Banana's, A, B, X and Y as printed. Press A twice.",
				"", "nds-reset-ds-buttons", { "" }, { "" }, Item::ACTION);
		}
		const char* PW = "Power";
		add(PW, "moon", "Sleep", "Sleeps like the power button does. Your game pauses. Press A twice.", "", "sleep", { "" }, { "" }, Item::ACTION);
		add(PW, "gear", "Restart", "Restarts the handheld. Press A twice.", "", "reboot", { "" }, { "" }, Item::ACTION);
		add(PW, "gear", "Shut down", "Turns the handheld off. Press A twice. (Or hold the power button.)", "", "poweroff", { "" }, { "" }, Item::ACTION);
		// the Home server page (Network > Home server): its rows for the kind of server paired, none hedged for the other
		// (RomM's states and the sync before a game; Romhost's Devices page in Homeport decides those). Not paired: the
		// Server row, A choosing RomM or Romhost, and Check certificate for a Romhost on https. A pairing or a Forget makes the rows again (hsRebuild)
		const char* HS = "Home server";
		hsPairedSig.clear();
		hsRowsFor = hsBackend();
		const bool romm = hsRowsFor == "romm";
		add(HS, "phone", "Server", "", "", "hs_server", {}, {}, Item::PAGE);
		const bool sd2Slot = access("/run/banana/sd2/slot", F_OK) == 0;	// a second card slot: the RG DS Plus
		if (romm)
		{
			// RomM: games come by Get games, a download each, and are the owner's from then on; the sync is the saves.
			// The most used first: syncing, getting games, when it syncs, then the saves' own pages and the rarer rows
			add(HS, "phone", "Sync now", "Syncs saves both ways and downloads the games waiting in Get games.",
				"", "hs_sync", {}, {}, Item::PAGE);
			add(HS, "phone", "Get games", "Downloads the server's games, one at a time. Once on the card a game is yours: nothing updates or removes it.",
				"", "hs_get", {}, {}, Item::PAGE);
			if (sd2Slot)
			{
				add(HS, "phone", "Games go to", "Where Get games puts a game.",
					menu, "homesync_roms_to", { "This card", "Second SD card" }, { "card", "sd2" });
				items.back().hints = { "This card's roms folder.", "The second card's roms folder. With the card out, a game waits for the next sync." };
			}
			add(HS, "phone", "Auto sync", "When syncing happens by itself.",
				menu, "homesync_auto", { "Off", "Leaving a game", "And on Wi-Fi" }, { "off", "quit", "both" });
			items.back().hints = { "Only when you choose Sync now.", "After you leave a game, and before one with Sync before playing on (B skips the wait).", "Also every save and the waiting games when Wi-Fi connects. Never while a game runs." };
			add(HS, "phone", "Sync before playing", "Whether a game's save is brought up to date before it starts.",
				menu, "homesync_launch", { "Off", "On" }, { "off", "on" });
			items.back().hints = { "The game starts at once.", "With Auto sync on. B plays at once." };
			add(HS, "phone", "Save states", "Whether save states sync too.",
				menu, "homesync_states", { "Off", "On" }, { "off", "on" });
			items.back().hints = { "Only the games' own saves.", "Save states too. One from RomM is kept in Manage saves, never loaded by itself. Quick-resume states never sync." };
			add(HS, "phone", "Manage saves", "Settle conflicts and held-back saves, or put back an older copy of any save the sync replaced.", "", "hs_saves", {}, {}, Item::PAGE);
			add(HS, "phone", "Systems", "Which systems' saves sync. For one game: X on it in the library, then Save sync.", "", "hs_systems", {}, {}, Item::PAGE);
			add(HS, "phone", "Device name", "This handheld's name in RomM, shown on the saves it sends.", "", "hs_name", {}, {}, Item::PAGE);
			// (a RomM before 5.4 has no slots to choose among)
			slotShown = hsSlot();
			if (hsSlotsKept())
				add(HS, "phone", "Save slot", "The RomM slot this handheld's saves sync with. Grout and RomM's own page use Autosave.", "", "hs_slot", {}, {}, Item::PAGE);
			// (Check certificate is on Server's RomM form only, where the address is: changed there it holds at once)
		}
		else if (!hsRowsFor.empty())
		{
			// Romhost: the card follows the server's list (every game of the systems, or the chosen ones); Homeport decides
			// the rest. The games' rows together, then the saves'
			add(HS, "phone", "Sync now", "Copies the server's games to the card and syncs saves both ways. Your own files stay.",
				"", "hs_sync", {}, {}, Item::PAGE);
			add(HS, "phone", "Games", "What comes from the server.",
				menu, "homesync_roms", { "Download", "Saves only" }, { "on", "off" });
			items.back().hints = { "Games and their saves.", "Only the saves." };
			if (sd2Slot)
			{
				add(HS, "phone", "Games go to", "Where downloaded games go.",
					menu, "homesync_roms_to", { "This card", "Second SD card" }, { "card", "sd2" });
				items.back().hints = { "This card's roms folder.", "The second card's roms folder, while it's in." };
			}
			add(HS, "phone", "Systems", "Which systems sync on this handheld. A skipped system's games stay as they are on the card.", "", "hs_systems", {}, {}, Item::PAGE);
			add(HS, "phone", "Games to sync", "Which of the server's games come to the card. Saves sync for every game on the card.",
				menu, "homesync_games", { "All", "Chosen" }, { "all", "chosen" });
			items.back().hints = { "Every game of the systems above: on a large server, maybe more than the card holds.", "Only the games ticked in Choose games. One unticked later stays until you delete it." };
			add(HS, "phone", "Choose games", "The server's games, a system at a time. A ticks one, X ticks them all.", "", "hs_pick", {}, {}, Item::PAGE);
			add(HS, "phone", "Auto sync", "When syncing happens by itself.",
				menu, "homesync_auto", { "Off", "Leaving a game", "And on Wi-Fi" }, { "off", "quit", "both" });
			items.back().hints = { "Only when you choose Sync now.", "After you leave a game.", "After a game, and when Wi-Fi connects. Never while a game runs." };
			add(HS, "phone", "Manage saves", "Settle conflicts and held-back saves, or put back an older copy of any save the sync replaced.", "", "hs_saves", {}, {}, Item::PAGE);
		}
		// (RomM's is on its address form; a Romhost served over https with a certificate of its own making needs it before
		// it can pair, so it is here unpaired too)
		if (!romm)
			add(HS, "phone", "Check certificate", "On: an https server's certificate is checked, as a browser does. Off: for a self-signed certificate. Keep it On on networks you don't trust.",
				menu, "homesync_tls", { "On", "Off" }, { "on", "off" });
		if (!hsRowsFor.empty())
		{
			add(HS, "phone", "Forget this server", "Unpairs the handheld. Games and saves stay on the card. Press A twice.", "", "hs_forget", { "" }, { "" }, Item::ACTION);
		}
		add(HS, "phone", "Save states", "Whether save states sync too.",
			menu, "homesync_states", { "Off", "On" }, { "off", "on" });
		items.back().hints = { "Only the games' own saves.", "Save states too (RomM). Quick-resume states never sync." };
		add(HS, "phone", "Auto sync", "When syncing happens by itself.",
			menu, "homesync_auto", { "Off", "Leaving a game", "And on Wi-Fi" }, { "off", "quit", "both" });
		items.back().hints = { "Only when you choose Sync now.", "After you leave a game.", "After a game, and when Wi-Fi connects." };
		add(HS, "phone", "Systems", "Which systems sync here. Skipped systems stay as they are.", "", "hs_systems", {}, {}, Item::PAGE);
		add(HS, "phone", "Games to sync", "Which of the server's games come to the card.",
			menu, "homesync_games", { "All", "Chosen" }, { "all", "chosen" });
		items.back().hints = { "Every game of the systems above.", "Only the games ticked in Choose games." };
		add(HS, "phone", "Choose games", "The server's games, a system at a time. A ticks one, X ticks them all.", "", "hs_pick", {}, {}, Item::PAGE);
		add(HS, "phone", "Check certificate", "Whether an https server's certificate is checked.",
			menu, "homesync_tls", { "On", "Off" }, { "on", "off" });
		items.back().hints = { "Checked, as a browser does.", "Not checked: for a server with its own certificate. Only on a network you trust." };
		add(HS, "phone", "Forget this server", "Unpairs the handheld. Games and saves stay on the card. Press A twice.", "", "hs_forget", { "" }, { "" }, Item::ACTION);
		{
			const char* HSS = "Home server systems";
			for (auto& s : HOME_SYSTEMS) add(HSS, "phone", s.name, romm ? "Sync: its games' saves sync with RomM. Skip: they stay on this handheld." : "Sync: its games and saves sync with the home server. Skip: they stay as they are on this handheld.", menu, (std::string("homesync.") + s.id).c_str(), { "Sync", "Skip" }, { "on", "off" });
		}
		addShelfRows();
		addSystemRows();
		// the sections in the order they first come, those with a tile first (the grid is the first groups) and each
		// section's rows together: a subpage's rows are added beside the row that opens it, wherever that is
		// The grid's tiles and each page's rows most used first (ORDER, by section and label); what ORDER doesn't name keeps
		// the order it was added in, after what it does name
		static const std::vector<std::pair<std::string, std::vector<std::string>>> ORDER = {
			{ "", { "Nintendo DS", "Other systems", "Look & sound", "Network", "Sleep & power", "System" } },	// the tiles
			// (what runs the games first, as in Other systems)
			{ "Nintendo DS", { "Emulator", "Buttons", "Quick resume", "DS language", "DS name", "Emulator configurations" } },
			{ "Emulator configurations", { "SuperDrastic", "BananaDS" } },
			{ "Other systems", { "Frontend", "Screen", "Second screen", "Picture & sound", "Quick resume", "RetroAchievements", "Per system configurations", "Open RetroArch", "Reset RetroArch" } },
			// (the menu's own look first, then the screens and the sound)
			{ "Look & sound", { "Theme", "Theme options", "Home row", "Scrape artworks", "Screens", "Sound", "Clock", "Date", "Battery", "Boot animation" } },
			{ "Home row", { "Shown systems", "Arcade systems", "Apps", "Endless row" } },
			{ "Theme options", { "Accent colour", "Text on accent", "Game pictures", "Motion", "Reset theme options" } },
			{ "Screens", { "Top brightness", "Bottom brightness", "Screen colours" } },
			{ "Sound", { "Volume", "Menu sounds", "Speaker EQ" } },
			{ "Network", { "Wi-Fi", "Bluetooth", "File sharing", "Home server", "Network" } },
			{ "Sleep & power", { "Sleep when idle", "Closing the lid", "Dim when idle", "Power off after sleeping", "Waking up", "LEDs" } },
			// (the two rows main gained since: the RetroAchievements account and Apps in play time)
			{ "System", { "Language", "Time zone", "Updates", "Second SD card", "Hotkeys", "First-time setup", "Reset options", "Parental controls", "RetroAchievements account", "Apps in play time", "About", "Credits", "Developer options" } },
			{ "SuperDrastic", { "Shader", "3D resolution", "CPU clock", "Frame pacing", "Threaded 3D", "Microphone", "Low latency (experimental)", "Hotkeys", "Reset buttons", "Reset DraStic" } },
			{ "BananaDS", { "Shader", "3D resolution", "CPU clock", "Frame pacing", "Timing", "DS CPU speed", "Microphone", "Mic sensitivity", "Edge marking", "Fog", "Low latency (experimental)", "Hotkeys", "Reset BananaDS" } },
			{ "Picture & sound", { "Shader", "Screen border", "Picture size", "VSync", "Audio latency", "Integer scaling", "Game Boy colours", "GBC colour correction" } },
		};
		auto place = [&](const std::string& section, const std::string& name)
		{
			for (auto& o : ORDER)
				if (o.first == section)
					for (size_t i = 0; i < o.second.size(); i++) if (o.second[i] == name) return (int)i;
			return 1000;
		};
		std::map<std::string, int> rank;
		groupIcon.clear();
		for (auto& it : items) groupIcon.emplace(it.section, it.icon);
		for (auto& it : items)
			if (!rank.count(it.section)) rank[it.section] = (tileless(it.section) ? 100000 : place("", it.section) * 1000) + (int)rank.size();
		std::stable_sort(items.begin(), items.end(), [&](const Item& a, const Item& b)
		{
			const int ra = rank[a.section], rb = rank[b.section];
			return ra != rb ? ra < rb : place(a.section, a.label) < place(b.section, b.label);
		});
	}

	void Settings::load(Item& it)
	{
		if (it.key == "ds_language")
		{
			std::string v = getConfValue("/data/bananads/bananads.conf", "firmware.language", "");
			if (v.empty()) v = getConfValue("/data/drastic/config/drastic.cfg", "firmware.language",
				getConfValue("/usr/share/drastic/config/drastic.cfg", "firmware.language", "1"));
			for (size_t i = 0; i < it.values.size(); i++) if (it.values[i] == v) it.at = (int)i;
			return;
		}
		if (it.key == "theme")
		{
			// the themes as they are on the card now: one copied over file sharing while the menu runs is listed the
			// next time Settings opens (the list was made once, when banana-ui started)
			it.names = { "Dark", "Light", "Carts" }; it.values = { "dark", "light", "carts" };
			for (auto& t : userThemes()) { it.names.push_back(t.name); it.values.push_back(t.value); }
		}
		if (it.key == "DSFLIP_SHADER" || it.key == "kms.shader")
			shaderChoices(data, it.names, it.values);
		if (it.key.rfind("core.", 0) == 0)
			for (const auto& sys : RA_SYSTEMS)
				if (it.key == std::string("core.") + sys.id) coreChoices(sys, it.names, it.values);	// the cores installed now	// the card's shaders as they are now (one copied in while the menu runs)
		if (it.key == "accent")
		{
			// a theme with its own accent: the row says so and has nothing to pick (it came back to life when the theme
			// changes: the Theme row loads it again)
			// a theme with its own shades of some ("accents"): those
			std::string theme = getConfValue(data + "/settings.conf", "theme", "dark");
			bool own = themeSetsAccent(theme);
			std::vector<AccentName> list = themeAccents(theme);
			if (list.empty()) list = ACCENT_NAMES;
			it.names.clear(); it.values.clear();
			for (auto& a : list) { it.names.push_back(a.name); it.values.push_back(a.value); }
			if (own) { it.names = { "From the theme" }; it.values = { getConfValue(it.file, "accent", "yellow") }; }
			it.help = own ? "This theme sets its own accent colour. Pick Dark, Light or a theme without one to choose it here."
				: "The colour of the selection, the logo and the boot animation's banana.";
		}
		if (it.kind == Item::BRIGHTNESS)
		{
			// this panel's level as set (bananad keeps "<top> <bottom>" in banana/backlight; the live one is lower while
			// the idle menu is dimmed, and the press that opened Settings undims it at the same moment), else its
			// backlight's now, in tenths
			// (the backlight's own level before the saved one: bananad keeps that a moment after a brightness key, and
			// the keys' change showed here only after it, #362)
			int i = it.key == "bottom" ? 1 : 0, pm = backlightPair(runDir + "/dim", i);	// (dimmed now: the level before)
			if (pm <= 0)
			{
				std::string b = backlightDir + "/" + BACKLIGHT[i];
				int max = atoi(readLine(b + "/max_brightness").c_str()), cur = atoi(readLine(b + "/brightness").c_str());
				if (max > 0 && cur > 0) pm = (cur * 1000 + max / 2) / max;
			}
			if (pm <= 0) pm = backlightPair(data + "/backlight", i);
			it.at = pm <= 0 ? 9 : std::min(9, std::max(0, (pm + 50) / 100 - 1));
			return;
		}
		if (it.kind == Item::VOLUME)
		{
			// the playing card's level, from the volume script (bananad writes which card plays), in the background: the
			// script took ~22 ms on the RG DS, a fifth of every Settings open; update() puts its answer on the row
			if (!volJob.running()) volJob.start(volumeTool + " get 2>/dev/null", sync);
			volPending = true;
			return;
		}
		if (it.kind != Item::CHOICE) return;
		// the schema's default (settings_defaults.cpp), else the row's first choice
		std::string def = settingDefault(it.key);
		if (def.empty()) def = it.def.empty() ? it.values[0] : it.def;
		// the system's defaults where the data partition has none yet
		if (it.file == data + "/bananad.conf") def = getConfValue("/etc/banana/bananad.conf", it.key, def);
		if (it.file == data + "/settings.conf") def = getConfValue("/etc/banana/settings.conf", it.key, def);
		if (it.key == "led_brightness") def = getConfValue("/etc/banana/bananad.conf", it.key, "128");
		if (it.file.find("retroarch.cfg") != std::string::npos) def = getConfValue("/etc/banana/retroarch.cfg", it.key, def);
		std::string v = getConfValue(it.file, it.key, def);
		it.at = -1;
		for (size_t i = 0; i < it.values.size(); i++)
			if (it.values[i] == v) it.at = (int)i;
		// a value the list doesn't have (set by hand, or a shader added later): shown as it is and kept, rather than
		// shown as the first choice and lost at the first press
		// (not the theme: a user theme whose file has gone shows Dark, which is what the menu draws then)
		// (not a DS shader that is nowhere: a card shader whose file has gone shows None, which is what the emulators draw then)
		bool goneShader = (it.key == "DSFLIP_SHADER" || it.key == "kms.shader") && access(("/usr/lib/superdrastic/shaders/" + v + ".frag").c_str(), F_OK) != 0;
		if (it.at < 0 && !v.empty() && it.key != "led_brightness" && it.key != "theme" && !goneShader) { it.names.push_back(v); it.values.push_back(v); it.at = (int)it.values.size() - 1; }
		if (it.at < 0) it.at = 0;
		// a system's own: "Same as all" says what that is now (the general row's value)
		if (!it.inherit.empty())
			if (const Item* g = itemByKey(it.inherit))
			{
				Item c = *g;
				load(c);
				// (made of translated parts: the whole line is in no language's file)
				if (c.at >= 0 && c.at < (int)c.names.size()) it.names[0] = lang::tr("Same as all") + " (" + lang::tr(c.names[c.at]) + ")";
			}
		// a value between the choices (the LEDs at 128): the nearest one
		if (it.key == "led_brightness")
		{
			int n = atoi(v.c_str());
			it.at = n == 0 ? 2 : (n < 100 ? 1 : 0);
		}
	}

	void Settings::refreshInfo()
	{
		{ const char* tv = getenv("BANANA_VERSION"); version = tv ? tv : readLine("/etc/banana/version"); }	// (the tests: as the update script)
		slot = readLine("/run/banana/slot");
		{ const char* tb = getenv("BANANA_BOARD"); board = tb ? tb : readLine("/etc/banana/board"); }
		std::string model;
		{
			std::ifstream f("/proc/device-tree/model");
			std::getline(f, model, '\0');
		}
		int battery = -1;
		bool charging = false;
		if (DIR* d = opendir("/sys/class/power_supply"))
		{
			while (dirent* e = readdir(d))
			{
				std::string b = std::string("/sys/class/power_supply/") + e->d_name;
				if (readLine(b + "/type") == "Battery") battery = atoi(readLine(b + "/capacity").c_str());
				else if (readLine(b + "/online") == "1") charging = true;	// (a charger: the rk817's gauge says Discharging)
			}
			closedir(d);
		}
		struct statvfs vf;
		char space[64] = "";
		if (statvfs("/data", &vf) == 0)
			snprintf(space, sizeof space, "%.1f GB free of %.1f GB", vf.f_bavail * (double)vf.f_frsize / 1e9, vf.f_blocks * (double)vf.f_frsize / 1e9);
		// Wi-Fi: the address, if there is one
		wifiInfo = "Off";
		ip.clear();
		std::string state = readLine("/sys/class/net/wlan0/operstate");
		if (!state.empty())
		{
			wifiInfo = state == "up" ? "Connected" : "Not connected";
			int fd = socket(AF_INET, SOCK_DGRAM, 0);
			ifreq ifr = {};
			strncpy(ifr.ifr_name, "wlan0", IFNAMSIZ - 1);
			if (fd >= 0 && ioctl(fd, SIOCGIFADDR, &ifr) == 0)
			{
				ip = inet_ntoa(((sockaddr_in*)&ifr.ifr_addr)->sin_addr);
				wifiInfo = "Connected: " + ip;
			}
			if (fd >= 0) ::close(fd);
		}
		std::ostringstream a;
		a << "Banana " << (version.empty() ? "dev" : version) << (slot.empty() ? "" : " (slot " + slot + ")") << " on the " << (model.empty() ? "handheld" : model) << ". ";
		if (battery >= 0) a << "Battery " << battery << "%. ";
		if (space[0]) a << "Card: " << space << ". ";
		// the kernel too (#70): its version as uname gives it
		utsname un;
		if (uname(&un) == 0) a << "Linux " << un.release << ".";
		// RetroArch's version: it comes with BananaOS's updates (its Online Updater doesn't update RetroArch itself)
		std::string ra = readLine("/usr/share/retroarch/version");
		if (!ra.empty()) a << " RetroArch " << ra << ", updated with BananaOS.";
		about = a.str();

		// System > About's facts, as a phone's About lists them: a line each, the label then its value
		// "12.3 of 59.4 GB free": a mounted card's space
		auto spaceOf = [](const char* at) -> std::string
		{
			struct statvfs v;
			if (statvfs(at, &v) != 0 || v.f_blocks == 0) return "";
			char b[64];
			snprintf(b, sizeof b, "%.1f of %.1f GB free", v.f_bavail * (double)v.f_frsize / 1e9, v.f_blocks * (double)v.f_frsize / 1e9);
			return b;
		};
		// the chip: the SoC from the device tree's compatible ("rockchip,rk3566"), the cores the kernel counts
		std::string chip;
		{
			std::ifstream f("/proc/device-tree/compatible");
			std::string c;
			while (std::getline(f, c, '\0'))
				if (c.compare(0, 11, "rockchip,rk") == 0)
				{
					std::string soc = c.substr(9);	// "rk3566" -> "RK3566"
					for (char& ch : soc) ch = (char)toupper((unsigned char)ch);
					chip = "Rockchip " + soc;
					break;
				}
			long n = sysconf(_SC_NPROCESSORS_CONF);
			if (n > 0) chip += (chip.empty() ? "" : ", ") + std::to_string(n) + " cores";
		}
		// the memory: in use (all but MemAvailable) of MemTotal
		std::string mem;
		{
			std::ifstream f("/proc/meminfo");
			std::string k;
			long v, total = 0, avail = 0;
			while (f >> k >> v) { if (k == "MemTotal:") total = v; else if (k == "MemAvailable:") avail = v; f.ignore(64, '\n'); }
			char b[64];
			if (total > 0) { snprintf(b, sizeof b, "%ld of %ld MB used", (total - avail) / 1024, total / 1024); mem = b; }
		}
		std::string uptime;
		{
			double up = 0;
			std::ifstream("/proc/uptime") >> up;
			long m = (long)(up / 60);
			uptime = m >= 1440 ? std::to_string(m / 1440) + " d " + std::to_string(m / 60 % 24) + " h"
				: m >= 60 ? std::to_string(m / 60) + " h " + std::to_string(m % 60) + " min" : std::to_string(m) + " min";
		}
		const std::string kernel = uname(&un) == 0 ? un.release : "", mac = readLine("/sys/class/net/wlan0/address");
		const std::string card = spaceOf("/data"), sd2 = banana::storage::mounted("/run/sd2") ? spaceOf("/run/sd2") : "";
		const std::string ssid = wstat.connected ? wstat.ssid : "";
		aboutFacts = {
			// the model as the box names it ("RG DS Plus": the device tree says "Anbernic RG DS Plus")
			{ "Device", model.empty() ? "Unknown" : model.compare(0, 9, "Anbernic ") == 0 ? model.substr(9) : model },
			{ "Version", version.empty() ? "dev" : version },
			{ "Kernel", kernel.empty() ? "Unknown" : kernel },
			{ "RetroArch", ra.empty() ? "Not installed" : ra },
			{ "Processor", chip.empty() ? "Unknown" : chip },
			{ "Memory", mem.empty() ? "Unknown" : mem },
			{ "Storage", card.empty() ? "Unknown" : card },
			{ "Second card", sd2.empty() ? "No card" : sd2 },
			{ "Battery", battery < 0 ? "Unknown" : std::to_string(battery) + "%" + (charging ? ", charging" : "") },
			{ "Wi-Fi", state.empty() ? "Off" : !ssid.empty() ? ssid : state == "up" ? "Connected" : "Not connected" },
			{ "IP address", ip.empty() ? "None" : ip },
			{ "Wi-Fi MAC address", mac.empty() ? "Unknown" : mac },
			{ "Bluetooth", btOn() ? "On" : "Off" },
			{ "Up time", uptime },
		};
	}

	void Settings::toRow(const std::string& key)
	{
		for (int i = 0; i < (int)items.size(); i++) if (items[i].key == key) sel = i;
		top = std::max(groupStart(groupOf(sel)), sel - ROWS + 1);
		armed = -1;
	}

	int Settings::groupOf(int item) const
	{
		for (int g = 0; g < (int)groups.size(); g++) if (items[item].section == groups[g]) return g;
		return 0;
	}
	int Settings::groupStart(int g) const
	{
		for (int i = 0; i < (int)items.size(); i++) if (items[i].section == groups[g]) return i;
		return 0;
	}
	int Settings::groupEnd(int g) const
	{
		int i = groupStart(g);
		while (i < (int)items.size() && items[i].section == groups[g]) i++;
		if (!devOn && i > 0 && items[i - 1].key == "developer") i--;	// (System's last row, until unlocked)
		return i;
	}
	std::string Settings::groupHint(int g, int names) const
	{
		// the first few settings' names, as the in-game menu's tiles say what is behind them
		std::string h;
		int n = 0;
		for (int i = groupStart(g); i < groupEnd(g) && n < names; i++, n++)
		{
			std::string l = lang::tr(items[i].label);	// (each name translated: the joined line has no translation)
			if (!lang::active()) for (auto& ch : l) ch = (char)std::tolower((unsigned char)ch);	// (English's style; "Wi-Fi" stays)
			h += (n ? ", " : "") + l;
		}
		return h;
	}

	void Settings::close()
	{
		mOpen = false;
		page = LIST;
		wizard = false;
		closeBshare();
		closeServers();	// (banana-fetch's session: its answers wake the loop through the worker's eventfd)
		if (achLoader) achLoader->stop();	// (the Achievements page's threads end after what they are doing)
		achLoader.reset();
		achTex.clear();
		rd.reset();	// (the reader's lines)
	}

	// the sd2 script again, under bananad's lock (Files: a roms folder made on the second card, offered to the library).
	// -o, as bananad's: a ksmbd.mountd the scan starts mustn't keep the lock, or every later scan waits forever (#65)
	void Settings::sd2Scan() { spawn("/bin/sh", "-c", "flock -o /run/banana/sd2.lock /usr/libexec/banana/sd2 scan </dev/null >/dev/null 2>&1"); }

	// every row's value read, each file once while the memo lives (RetroArch's retroarch.cfg is ~1500 lines)
	void Settings::loadAll()
	{
		ConfMemo memo;
		for (auto& it : items) load(it);
	}
	void Settings::open()
	{
		// a core downloaded (or deleted) in RetroArch since the rows were made: a system's emulator row comes or goes
		if (coreSignature() != coreSig) { items.clear(); groups.clear(); build(); sel = 0; top = 0; }
		if (groups.empty())
			for (auto& it : items)
				if (std::find(groups.begin(), groups.end(), it.section) == groups.end()) groups.push_back(it.section);
		inGroups = true;
		devOn = getConfValue(data + "/settings.conf", "developer", "off") == "on";
		aboutTaps = 0;
		if (!devOn && (items[sel].key == "developer" || items[sel].section == "Developer options")) sel = 0;
		gsel = std::min(groupOf(sel), gridCount() - 1);	// (Power has no tile: back on the first)
		loadAll();
		refreshInfo();
		armed = -1;
		page = LIST;
		message.clear();
		if (wifiOn() && !statusJob.running()) statusJob.start(wifiTool + " status", sync);	// the network's name on its row
		btEnabled = btOn();
		if (btEnabled && !btListJob.running()) btListJob.start(btTool + " devices", sync);	// what is connected, on its row
		mOpen = true;
	}

	void Settings::save(const Item& it)
	{
		const std::string& v = it.values[it.at];
		if (it.key == "ra_shader") unlink("/data/banana/.ra-shader");	// (apply this choice even if it matches the marker)
		if (it.key == "ds_language")
		{
			if (access("/data/drastic/config/drastic.cfg", F_OK) != 0)
			{
				if (system("mkdir -p /data/drastic/config && cp -n /usr/share/drastic/config/drastic.cfg /data/drastic/config/ 2>/dev/null") != 0) {}
			}
			setConfValue("/data/drastic/config/drastic.cfg", "firmware.language", v);
			if (system("mkdir -p /data/bananads") != 0) {}
			setConfValue("/data/bananads/bananads.conf", "firmware.language", v);
			return;
		}
		if (it.kind == Item::BRIGHTNESS)
		{
			int pm = atoi(v.c_str()), i = it.key == "bottom" ? 1 : 0;
			std::string b = backlightDir + "/" + BACKLIGHT[i];
			int max = atoi(readLine(b + "/max_brightness").c_str());
			if (max > 0) std::ofstream(b + "/brightness") << std::max(1, (max * pm + 500) / 1000) << "\n";
			// both panels' levels kept for bananad to restore at boot: this one changed, the other as it was
			int other = backlightPair(data + "/backlight", 1 - i);
			if (other <= 0)
			{
				std::string o = backlightDir + "/" + BACKLIGHT[1 - i];
				int omax = atoi(readLine(o + "/max_brightness").c_str());
				other = omax > 0 ? (atoi(readLine(o + "/brightness").c_str()) * 1000 + omax / 2) / omax : pm;
			}
			// (never a 0: the other panel switched off or idle-dimmed to black just now made bananad throw the whole
			// file away at the next boot, both panels back at the kernel's 50%)
			if (other <= 0 || other > 1000) other = pm;
			std::ofstream(data + "/backlight") << (i == 0 ? pm : other) << " " << (i == 0 ? other : pm) << "\n";
			return;
		}
		// a system's own value set back to Same as all: its line taken out (the launchers then read the general one)
		if (!it.inherit.empty() && v.empty()) { dropConfValue(it.file, it.key); return; }
		if (it.kind == Item::VOLUME)
		{
			if (system((volumeTool + " set " + std::to_string(atoi(v.c_str())) + " 2>/dev/null").c_str()) != 0) {}
			poke("bananad");	// it keeps the level across reboots
			return;
		}
		if (it.file.find("superdrastic.conf") != std::string::npos) setConfValue(it.file, it.key, v, "=");
		else if (it.file.find("retroarch.cfg") != std::string::npos)
		{
			// RetroArch's settings: from Banana's defaults the first time
			if (access(it.file.c_str(), F_OK) != 0)
			{
				if (system("mkdir -p /data/retroarch && cp -n /etc/banana/retroarch.cfg /data/retroarch/ 2>/dev/null") != 0) {}
			}
			setConfValue(it.file, it.key, "\"" + v + "\"");	// RetroArch quotes its values
		}
		else if (it.file.size() > 4 && it.file.compare(it.file.size() - 4, 4, ".opt") == 0)
		{
			// a RetroArch core's options (config/<core>/<core>.opt, quoted as RetroArch writes them): its folder is made
			// at the core's first game, or now
			if (system(("mkdir -p '" + it.file.substr(0, it.file.rfind('/')) + "'").c_str()) != 0) {}
			setConfValue(it.file, it.key, "\"" + v + "\"");
		}
		else if (it.file.find("drastic.cfg") != std::string::npos)
		{
			// DraStic's own settings live with DraStic on the data partition, made on its first run: make them now
			if (access(it.file.c_str(), F_OK) != 0)
			{
				if (system("mkdir -p /data/drastic/config && cp -n /usr/share/drastic/config/drastic.cfg /data/drastic/config/ 2>/dev/null") != 0) {}
			}
			setConfValue(it.file, it.key, v);
			// Settings' Threaded 3D chosen now: a game's own value left from a run cut short mustn't come back over it
			if (it.key == "threaded_3d") unlink("/data/drastic/config/.threaded_3d.settings");
		}
		else
		{
			if (it.file.compare(0, 15, "/data/bananads/") == 0 && system("mkdir -p /data/bananads") != 0) {}	// before BananaDS's first run
			setConfValue(it.file, it.key, v);
		}
		if (it.file == data + "/bananad.conf") poke("bananad");
		if (it.key == "timezone") { setenv("TZ", v.c_str(), 1); tzset(); poke("bananad"); }	// bananad's logs too
		if (it.key == "parental" || it.key == "parental_minutes") poke("bananad");	// (it counts the play time)
		if (it.key == "wifi") spawn("/usr/libexec/banana/wifi", v == "on" ? "up" : "down");
		if (it.key == "bluetooth")
		{
			btEnabled = v == "on";
			if (!btEnabled) { btDevs.clear(); btScanned = false; }
			spawn(btTool.c_str(), btEnabled ? "up" : "down");
		}
		if (it.key == "bt_audio") spawn(btTool.c_str(), "audio");	// (nothing while Bluetooth is off: read at its next up)
		if (it.key == "ssh") spawn("/usr/libexec/banana/ssh", v == "on" ? "up" : "down");
		if (it.key == "share") spawn("/usr/libexec/banana/share", v == "on" ? "up" : "down");
		if (it.key == "share_login") spawn("/usr/libexec/banana/share", "restart");	// (nothing when it is off)
		if (it.key == "sd2_roms") spawn("/usr/libexec/banana/sd2", "scan");
	}

	// the subpages: a section with no tile on the groups' grid, opened by A (or RIGHT) on a PAGE row of another
	// section (its key), B there going back to that row. A new subpage is a line here and its rows in build(). summary:
	// a row on the page whose value its row shows, the thing most worth knowing without opening it ("" none)
	struct Subpage { std::string key, section, summary; };
	static const std::vector<Subpage>& subpages()
	{
		static const std::vector<Subpage> all = []
		{
			std::vector<Subpage> v = {
				{ "shelves", "Shown systems" },
				{ "hotkeys", "Hotkeys" },
				{ "nds_emus", "Emulator configurations" },
				{ "nds_emu_sd", "SuperDrastic" },
				{ "nds_emu_bds", "BananaDS" },
				{ "hotkeys_sd", "SuperDrastic hotkeys" },
				{ "hotkeys_bds", "BananaDS hotkeys" },
					{ "ra_second", "Second screen", "retroarch_panel" },
				{ "ra_picture", "Picture & sound" },	// (a submenu: its shader's "Off" is not the page's state)
				{ "ra_systems", "Per system configurations" },
				{ "net_bt", "Bluetooth", "bluetooth" },
				{ "net_share", "File sharing", "share" },
				{ "sys_updates", "Updates" },
				{ "sys_boxart", "Scrape artworks" },
				{ "art_systems", "Artwork systems" },
				{ "sys_parental", "Parental controls", "parental" },
					{ "boxart_top_sys", "Top screen per system" },
					{ "boxart_bottom_sys", "Bottom screen per system" },
				{ "sys_reset", "Reset options" },
				{ "theme_options", "Theme options", "accent" },
				{ "screens_page", "Screens" },
				{ "sound_page", "Sound", "sounds" },
				{ "home_row", "Home row" },
				{ "ds_buttons", "DS buttons" },
				{ "homesync", "Home server" },
				{ "hs_systems", "Home server systems" },
				{ "developer", "Developer options" },	// (PR #94: System's last row, once unlocked)
			};
			// each system's page (Other systems > Per system configurations), its row showing its emulator
			for (const auto& sys : RA_SYSTEMS) v.push_back({ std::string("ra_sys.") + sys.id, sys.label, std::string("core.") + sys.id });
			v.push_back({ "ra_sys.psp", "PlayStation Portable", "ra_screen.psp" });	// (PPSSPP: its screen)
			return v;
		}();
		return all;
	}
	static const Subpage* subpageFrom(const std::string& key)
	{
		for (auto& s : subpages()) if (key == s.key) return &s;
		return nullptr;
	}
	static const Subpage* subpageOf(const std::string& section)
	{
		for (auto& s : subpages()) if (section == s.section) return &s;
		return nullptr;
	}

	Settings::Result Settings::change(int dir)
	{
		Item& it = items[sel];
		if (it.key == "about" && dir > 0 && !devOn)
		{
			// (PR #94) A seven times on About: the Developer options row (as a phone's build number); a count from the fourth
			if (++aboutTaps >= 7)
			{
				aboutTaps = 0;
				devOn = true;
				setConfValue(data + "/settings.conf", "developer", "on");
				toast("Developer options are on", "They're at the end of System now.", 0x6ad07a, 1, 5000);
			}
			else if (aboutTaps >= 4) toast(std::to_string(7 - aboutTaps) + " more", "for the developer options", 0x6ad07a, 1, 1500);
			return MOVED;
		}
		if (it.kind == Item::INFO) return NONE;
		if (it.kind == Item::PAGE)
		{
			if (dir <= 0) return NONE;
			if (it.key == "developer") { recordEvent("settings", "Developer options"); openSection("Developer options"); return MOVED; }
			if (it.key == "scrape") { startScrape(); return MOVED; }
			if (it.key == "colors") { openColors(); return MOVED; }
			if (it.key == "speaker_eq_page") { openEq(); return MOVED; }
			if (it.key == "share_account") { startEntry(ENTRY_SMB_USER, "File sharing", "Name", LIST, shareUser()); return MOVED; }
			if (it.key == "igdb_account") { startEntry(ENTRY_IGDB_ID, "IGDB login", "Twitch app's Client ID", LIST, account("igdb_client_id")); return MOVED; }
			if (it.key == "ds_name") { startEntry(ENTRY_DS_NAME, "The DS's name", "10 characters at most", LIST, dsName()); return MOVED; }
			if (it.key == "ra_account") { startEntry(ENTRY_RA_USER, "RetroAchievements", "Account name", LIST, account("ra_user")); return MOVED; }
			if (it.key == "bt_devices") { openBluetooth(); return MOVED; }
			if (const Subpage* s = subpageFrom(it.key)) { message.clear(); openSection(s->section); return MOVED; }
			if (it.key == "hs_server")
			{
				// (a pairing under way: its screen. Paired with RomM: its form on the paired address, for Check certificate
				// or Connect to pair again; B there chooses another server. Otherwise which kind of server)
				if (hsStep == 3) { if (hsKind == "romm") openHome(HS_PAIR); }
				else if (hsBackend() == "romm") { hsSetAddress(hsPairedUrl); openHome(HS_FORM); }
				else openHome(HS_CHOOSE);
				return MOVED;
			}
			if (it.key == "hs_sync") { if (syncing()) stopSync(); else startSync(); return MOVED; }
			if (it.key == "hs_pick") { openPickGames(false); return MOVED; }
			if (it.key == "hs_get") { openPickGames(true); return MOVED; }
			if (it.key == "hs_saves") { openSaves(); return MOVED; }
			if (it.key == "hs_name") { homeServer(); startEntry(ENTRY_HS_NAME, "Device name", "As RomM lists this handheld", LIST, hsPairedName); return MOVED; }
			if (it.key == "hs_slot") { startEntry(ENTRY_HS_SLOT, "Save slot", "Empty for Autosave", LIST, hsSlot() == "autosave" ? "" : hsSlot()); return MOVED; }
			if (it.key == "credits") { openCredits(); return MOVED; }
			if (it.key == "parental_pin") { pinThenOn = false; openPin(PIN_NEW); return MOVED; }
			if (it.key == "parental_games") { openKidGames(); return MOVED; }
			if (it.key == "update") openUpdates(); else if (it.key == "setup") openSetup(false, ""); else openNetworks();
			return MOVED;
		}
		if (it.kind == Item::ACTION)
		{
			if (dir <= 0) { armed = -1; return MOVED; }
			if (it.key == "dev_hide" && armed == sel)
			{
				armed = -1;
				devOn = false;
				setConfValue(data + "/settings.conf", "developer", "off");
				for (size_t i = 0; i < items.size(); i++) if (items[i].key == "about") sel = (int)i;
				top = std::max(groupStart(groupOf(sel)), sel - ROWS + 1);
				toast("Developer options hidden", "A seven times on System > About brings them back.", 0x6ad07a, 1, 4000);
				return MOVED;
			}
			if (it.key == "ra_open")
			{
				// (one press: it changes nothing) the menu starts RetroArch's entry as a game, the Settings closed first
				armed = -1;
				launchPath = RA_MENU_ENTRY;
				recordEvent("settings", "open RetroArch");
				close();
				return LAUNCH;
			}
			if (it.key == "sleep")
			{
				// (two presses, like Restart and Shut down: a touch on the empty part of the row must not sleep it)
				if (armed != sel) { armed = sel; return MOVED; }
				// bananad's sleep (the power button's): asked for with a file and SIGHUP, the settings closed first
				armed = -1;
				const char* req = getenv("BANANA_SLEEP_REQUEST");	// (the test's stand-in for /run/banana/sleep-now)
				std::ofstream(req ? req : "/run/banana/sleep-now") << "menu\n";
				poke("bananad");
				mOpen = false;
				return CLOSED;
			}
			if (armed != sel) { armed = sel; return MOVED; }
			if (it.key == "switch")
			{
				// the other slot made the default, then a restart; the script says why not when it can't
				armed = -1;
				FILE* p = popen("/usr/libexec/banana/update switch 2>&1", "r");
				std::string out;
				if (p) { char ln[256]; while (fgets(ln, sizeof ln, p)) out += ln; if (pclose(p) == 0) return REBOOT; }
				message = out.empty() ? "The other slot holds no system." : out;
				return MOVED;
			}
			if (it.key.compare(0, 10, "nds-reset-") == 0)
			{
				// nds-reset; then the list again, so the rows above show the settings as they are now
				armed = -1;
				FILE* p = popen(("/usr/libexec/banana/nds-reset " + it.key.substr(10) + " 2>&1").c_str(), "r");
				std::string out, key = it.key;
				int rc = -1;
				if (p) { char ln[256]; while (fgets(ln, sizeof ln, p)) out += ln; rc = pclose(p); }
				items.clear();
				build();
				for (auto& x : items) load(x);
				for (size_t i = 0; i < items.size(); i++) if (items[i].key == key) sel = (int)i;
				message = rc == 0 ? (key == "nds-reset-buttons" ? "DraStic's buttons are Banana's again." : key == "nds-reset-ds-buttons" ? "L2, R2, L3 and R3 are Banana's again." : "Back to Banana's settings.")
					: out.empty() ? "Couldn't reset: the card may be read-only." : out;
				return CHANGED;
			}
			if (it.key == "ra_reset")
			{
				armed = -1;
				FILE* p = popen("/usr/libexec/banana/ra-reset 2>&1", "r");
				std::string out;
				if (p) { char ln[256]; while (fgets(ln, sizeof ln, p)) out += ln; }
				bool ok = p && pclose(p) == 0;
				while (!out.empty() && out.back() == '\n') out.pop_back();
				message = ok ? "RetroArch is back to Banana's settings. The old ones are in " + out + " on the card." : out.empty() ? "RetroArch couldn't be reset." : out;
				for (auto& x : items) if (x.file.find("retroarch.cfg") != std::string::npos) load(x);
				return MOVED;
			}
			if (it.key == "hs_forget")
			{
				armed = -1;
				// (in the background: it waits for the state file's lock, which a sync writing its part back holds a moment.
				// The rows are made again when it ends, reading the pairing gone)
				if (forgetJob.running()) return NONE;
				forgetJob.start(syncCmd("forget") + " 2>&1 && echo forgotten", sync);
				message = "Forgetting the server...";
				return MOVED;
			}
			if (it.key == "reset_system" || it.key == "reset_emulator")
			{
				armed = -1;
				return resetApply(it.key == "reset_emulator");
			}
			if (it.key == "theme_reset")
			{
				// Theme options as they first were (the template's values); an accent the theme owns ("From the theme") stays
				armed = -1;
				for (const char* k : { "accent", "accent_text", "ds_cart_art", "motion" })
					for (auto& x : items)
						if (x.key == k && x.kind == Item::CHOICE)
						{
							auto at = std::find(x.values.begin(), x.values.end(), settingDefault(k));
							if (at != x.values.end() && at - x.values.begin() != x.at) { x.at = (int)(at - x.values.begin()); save(x); }
						}
				rnds::accentTextMode = rnds::accentTextModeOf(settingDefault("accent_text"));
				setVariant(getConfValue(data + "/settings.conf", "theme", "dark"));
				toast("Theme options reset", "The accent, its text, the game pictures and motion as they first were.", 0x6ad07a, 1, 4000);
				return THEME;
			}
			return it.key == "reboot" ? REBOOT : POWEROFF;
		}
		int n = (int)it.values.size();
		int at = it.at + dir;
		if (it.key == "language" && n > 1)
		{
			// a list of the languages (renderLangPick), not one step left or right; the one taken is asked first, in both
			// languages (a language picked by mistake can't be read to undo it)
			armed = -1;
			openLangPick(false);
			return MOVED;
		}
		if (it.kind == Item::VOLUME) volPending = false;	// (the level asked for wins over the script's late answer)
		if (it.kind == Item::BRIGHTNESS || it.kind == Item::VOLUME) at = std::min(n - 1, std::max(0, at));	// a slider stops at its ends
		else at = (at + n) % n;
		if (at == it.at) return NONE;
		if (it.key == "render.scale" && it.values[at] == "4" && (it.at < 0 || it.values[it.at] != "4"))
		{
			// to 4x: asked first (it runs hot), nothing saved until "Use 4x"
			hotAsk = 1; hotAt = at; hotYes = false;
			hotOld = it.at >= 0 ? it.names[it.at] : "2x";
			if (hotOld.find(' ') != std::string::npos) hotOld.resize(hotOld.find(' '));	// ("3x (experimental)")
			armed = -1;
			return MOVED;
		}
		if (it.key == "parental" && it.values[at] == "on" && !parental::hasPin(data))
		{
			// on, but no PIN yet: one chosen first (typed twice), then it turns on (settings_parental.cpp)
			pinThenOn = true;
			openPin(PIN_NEW);
			return MOVED;
		}
		it.at = at;
		save(it);
		if (it.key == "parental") return SHELVES;	// (the home row read again: only the allowed games, or all of them)
		if (it.key == "language") return LANGUAGE;	// (saved above; the menu starts again in it)
		if (it.key == "arcade_tile") return SHELVES;	// (the home row read again: the arcade systems in their tile, or not)
		if (it.key.compare(0, 6, "shelf.") == 0) return SHELVES;	// (the home row read again)
		if (it.key.compare(0, 10, "boxart_top") == 0 || it.key.compare(0, 13, "boxart_bottom") == 0) return SHELVES;	// (the covers again)
		if (it.key == "apps_tile") return SHELVES;	// (the apps in their tile, or on the row)
		if (it.key == "theme")
		{
			setVariant(it.values[at]);
			for (auto& x : items) if (x.key == "accent") load(x);	// "From the theme", or the colours again
			return THEME;
		}
		if (it.key == "accent") { setVariant(getConfValue(data + "/settings.conf", "theme", "dark")); return THEME; }	// (saved above)
		if (it.key == "accent_text") { rnds::accentTextMode = rnds::accentTextModeOf(it.values[at]); setVariant(getConfValue(data + "/settings.conf", "theme", "dark")); return THEME; }
		return CHANGED;
	}

	Settings::Result Settings::resetApply(bool emulator)
	{
		const std::string menu = data + "/settings.conf";
		std::string beforeTheme = getConfValue(menu, "theme", "dark");
		std::string beforeAccent = getConfValue(menu, "accent", "yellow");

		resetSettings(data, emulator ? ResetScope::Emulator : ResetScope::System);
		if (!emulator) speakereq::applySaved(data, eqShare());	// (its keys are back to theirs)

		if (!emulator)
		{
			// what the settings screen keeps outside settings.conf: bananad's sleep/LED rows (same defaults the rows
			// show when the card has no line), the backlights and the mixer's level
			static const struct { const char* key; const char* def; } BANANAD[] = {
				{ "autosleep_minutes", "10" }, { "dim_minutes", "2" }, { "lid_sleep", "yes" },
				{ "poweroff_after_sleep_minutes", "0" }, { "fast_resume", "yes" }, { "led_brightness", "128" } };
			for (const auto& b : BANANAD)
				setConfValue(data + "/bananad.conf", b.key, getConfValue("/etc/banana/bananad.conf", b.key, b.def));
			if (DIR* d = opendir("/sys/class/backlight"))
			{
				while (dirent* e = readdir(d))
				{
					if (e->d_name[0] == '.') continue;
					std::string b = backlightDir + "/" + e->d_name;
					int max = atoi(readLine(b + "/max_brightness").c_str());
					if (max > 0) std::ofstream(b + "/brightness") << max << "\n";
				}
				closedir(d);
			}
			std::ofstream(data + "/backlight") << "1000\n";
			if (system((volumeTool + " set 50 2>/dev/null").c_str()) != 0) {}
			// the side effects save() runs for keys that live outside settings.conf
			std::map<std::string, std::string> rs = readSettings(data);
			if (!rs["timezone"].empty()) { setenv("TZ", rs["timezone"].c_str(), 1); tzset(); }
			spawn("/usr/libexec/banana/wifi", rs["wifi"] == "off" ? "down" : "up");
			spawn("/usr/libexec/banana/ssh", rs["ssh"] == "on" ? "up" : "down");
			spawn("/usr/libexec/banana/share", rs["share"] == "on" ? "up" : "down");
			spawn("/usr/libexec/banana/sd2", "scan");
			poke("bananad");
		}

		// the rows again: a reset emulator or theme changes which rows exist and what they show
		items.clear();
		build();
		for (auto& x : items) load(x);
		const std::string action = emulator ? "reset_emulator" : "reset_system";
		sel = 0;
		for (size_t i = 0; i < items.size(); i++) if (items[i].key == action) { sel = (int)i; break; }
		top = std::max(0, std::min(sel, std::max(0, groupEnd(groupOf(sel)) - ROWS)));
		armed = -1;

		toast(emulator ? "Emulator settings reset" : "System settings reset",
			emulator ? "The core choices and RetroArch's options are back to their defaults."
			         : "The menu, display, sound and power settings are back to their defaults.",
			0x6ad07a, 1, 5000);	// the RetroAchievements success green, a tick, 5 s

		std::string afterTheme = getConfValue(menu, "theme", "dark");
		std::string afterAccent = getConfValue(menu, "accent", "yellow");
		bool themeChanged = !emulator && (afterTheme != beforeTheme || afterAccent != beforeAccent);
		if (themeChanged) setVariant(afterTheme);	// this screen's own palette now (the menu's is the THEME result)
		return themeChanged ? THEME : CHANGED;
	}

	Settings::Result Settings::press(Key k)
	{
		if (hotAsk) return pressHotAsk(k);
		if (langPick >= 0) return pressLangPick(k);
		if (page == NETWORKS) return pressNetworks(k);
		if (page == BLUETOOTH) return pressBluetooth(k);
		if (page == KEYBOARD) return pressKeyboard(k);
		if (page == GAME) return pressGame(k);
		if (page == ACHIEVEMENTS) return pressAch(k);
		if (page == ARTPICK) return pressArt(k);
		if (page == COLORS) return pressColors(k);
		if (page == SPEAKEREQ) return pressEq(k);
		if (page == UPDATES) return pressUpdates(k);
		if (page == SETUP) return pressSetup(k);
		if (page == THEMES) return pressThemes(k);
		if (page == CREDITS) return pressCredits(k);
		if (page == PICKGAMES) return pressPickGames(k);
		if (page == PIN) return pressPin(k);
		if (page == KIDGAMES) return pressKidGames(k);
		if (page == FILES) return pressFiles(k);
		if (page == SAVES) return pressSaves(k);
		if (page == TEXT) return pressText(k);
		if (langAsk >= 0) return pressLangAsk(k);
		if (page == BSHARE) return pressBshare(k);
		if (page == SERVERS) return pressServers(k);
		if (page == HOMESRV) return pressHome(k);
		if (inGroups) return pressGroups(k);
		int g = groupOf(sel), b = groupStart(g), e = groupEnd(g);
		switch (k)
		{
		case Key::UP: case Key::DOWN:
		{
			// round within the group's own list
			int n = e - b;
			sel = b + (sel - b + (k == Key::UP ? -1 : 1) + n) % n;
			armed = -1;
			if (sel < top) top = sel;
			if (sel >= top + ROWS) top = sel - ROWS + 1;
			if (items[sel].kind == Item::INFO) refreshInfo();
			return MOVED;
		}
		case Key::L: case Key::R:
		{
			// a page of the group's list at a time (the rows in view), stopping at its first and last rows (the groups
			// are B's grid; L/R went to the next group's list, one more thing the list didn't say)
			int to = std::min(e - 1, std::max(b, sel + (k == Key::R ? ROWS : -ROWS)));
			if (to == sel) return NONE;
			sel = to;
			armed = -1;
			if (sel < top) top = sel;
			if (sel >= top + ROWS) top = sel - ROWS + 1;
			if (items[sel].kind == Item::INFO) refreshInfo();
			return MOVED;
		}
		case Key::LEFT: return change(-1);
		// an action (Restart, Shut down, Reset...) by A alone: RIGHT repeats while held, and its repeat was the second press
		// (and Box art's and Sync now's rows: RIGHT on them started the downloads, a held RIGHT included)
		case Key::RIGHT: return items[sel].kind == Item::ACTION || items[sel].key == "scrape" || items[sel].key == "hs_sync" ? NONE : change(1);
		case Key::A: if (items[sel].key == "theme") { openThemes(); return MOVED; } return change(1);	// (the gallery)
		case Key::B:
			if (const Subpage* s = subpageOf(groups[g]))	// a subpage: back to the row that opened it
			{
				message.clear();
				for (size_t i = 0; i < items.size(); i++) if (items[i].key == s->key) sel = (int)i;
				top = std::max(groupStart(groupOf(sel)), sel - ROWS + 1);
				armed = -1;
				return MOVED;
			}
			inGroups = true; gsel = g < gridCount() ? g : 0; armed = -1; return MOVED;	// back to the groups
		case Key::START: mOpen = false; return CLOSED;
		default: return NONE;
		}
	}

	const Settings::Item* Settings::itemByKey(const std::string& key) const
	{
		for (auto& it : items) if (it.key == key) return &it;
		return nullptr;
	}
	std::vector<std::string> Settings::sectionPath(const std::string& section) const
	{
		std::vector<std::string> path = { section };
		for (int depth = 0; depth < 6; depth++)	// (a few levels at most; no loop however the table is written)
		{
			const Subpage* s = subpageOf(path.front());
			if (!s) break;
			const Item* row = itemByKey(s->key);
			if (!row) break;
			path.insert(path.begin(), row->section);
		}
		return path;
	}

	// the sections with no tile on the groups' grid (after the others): Power (Y there) and the subpages (subpages())
	static bool tileless(const std::string& section) { return section == "Power" || subpageOf(section); }
	int Settings::gridCount() const
	{
		int n = 0;
		for (auto& g : groups) if (!tileless(g)) n++;
		return std::max(1, std::min(6, n));
	}
	void Settings::openSection(const std::string& section)
	{
		if (!mOpen) open();
		for (int g = 0; g < (int)groups.size(); g++)
			if (groups[g] == section)
			{
				inGroups = false;
				sel = top = groupStart(g);
				armed = -1;
				page = LIST;
			}
	}
	void Settings::setSystems(const std::vector<std::pair<std::string, std::string>>& systems, const std::set<std::string>& withGames)
	{
		shelfSystems = systems;
		gameSystems = withGames;
		addShelfRows();
		addSystemRows();
		groups.clear();
		for (auto& it : items) if (std::find(groups.begin(), groups.end(), it.section) == groups.end()) groups.push_back(it.section);
		if (sel >= (int)items.size()) sel = 0;
	}
	void Settings::addSystemRows()
	{
		// Other systems > Per system configurations: a row for each system (A opens its page), "Manufacturer - System"
		// (systemRowLabel) in alphabetical order, manufacturer first
		items.erase(std::remove_if(items.begin(), items.end(), [](const Item& it) { return it.key.rfind("ra_sys.", 0) == 0; }),
			items.end());
		std::vector<Item> rows;
		for (const auto& sys : RA_SYSTEMS)
		{
			Item it;
			const std::string label = systemRowLabel(sys.id);
			it.section = "Per system configurations";
			it.icon = "gamepad"; it.label = label.empty() ? sys.label : label; it.key = std::string("ra_sys.") + sys.id; it.kind = Item::PAGE;
			it.help = "This system's own settings: its emulator, screen, look and buttons.";
			rows.push_back(it);
		}
		{
			// the PSP (PPSSPP, not RetroArch): its page has its screen only
			Item it;
			it.section = "Per system configurations";
			it.icon = "gamepad"; it.label = systemRowLabel("psp"); it.key = "ra_sys.psp"; it.kind = Item::PAGE;
			it.help = "The screens PSP games play on.";
			rows.push_back(it);
		}
		auto key = [](const std::string& l) { std::string k = l; for (auto& c : k) c = (char)std::tolower((unsigned char)c); return k; };
		std::stable_sort(rows.begin(), rows.end(), [&](const Item& a, const Item& b) { return key(a.label) < key(b.label); });
		items.insert(items.end(), rows.begin(), rows.end());
	}
	void Settings::addShelfRows()
	{
		// one row a system, after everything else (its own section, opened from Look & sound's Shown systems)
		items.erase(std::remove_if(items.begin(), items.end(), [](const Item& it) { return it.section == "Shown systems"; }), items.end());
		for (auto& sy : shelfSystems)
		{
			Item it;
			it.section = "Shown systems"; it.icon = "picture"; it.label = sy.second; it.file = data + "/settings.conf"; it.key = "shelf." + sy.first;
			it.help = "With games: on the home row while there is something in it to start. Hidden: never. Always: with nothing in it too (Ports: for PortMaster, which gets ports).";
			it.names = { "With games", "Hidden", "Always" }; it.values = { "auto", "hide", "show" };
			items.push_back(it);
			load(items.back());
		}
		// Scrape artworks > Systems: a row each system artworks can be fetched for (artsystems.h) with games on the card (or
		// set to Skip, to be set back), Fetch or Skip
		items.erase(std::remove_if(items.begin(), items.end(), [](const Item& it) { return it.section == "Artwork systems"; }), items.end());
		for (auto& sy : shelfSystems)
		{
			if (!banana::artCollections().count(sy.first)) continue;
			if (!gameSystems.empty() && !gameSystems.count(sy.first) && getConfValue(data + "/settings.conf", "art." + sy.first, "on") != "off") continue;
			Item it;
			it.section = "Artwork systems"; it.icon = "picture"; it.label = sy.second; it.file = data + "/settings.conf"; it.key = "art." + sy.first;
			it.help = "Whether Fetch artworks gets this system's covers, logos and title screens.";
			it.names = { "Fetch", "Skip" }; it.values = { "on", "off" };
			it.hints = { "Its games get artworks.", "Left as they are: what they have stays." };
			items.push_back(it);
			load(items.back());
		}
		// the per-system cover pages: a row a system the scrape fetches covers for (artsystems.h), each screen
		items.erase(std::remove_if(items.begin(), items.end(), [](const Item& it) { return it.section == "Top screen per system" || it.section == "Bottom screen per system"; }), items.end());
		for (int bottom = 0; bottom < 2; bottom++)
			for (auto& sy : shelfSystems)
			{
				if (!banana::artCollections().count(sy.first)) continue;
				Item it;
				it.section = bottom ? "Bottom screen per system" : "Top screen per system"; it.icon = "picture"; it.label = sy.second;
				it.file = data + "/settings.conf"; it.key = std::string(bottom ? "boxart_bottom." : "boxart_top.") + sy.first;
				it.help = bottom ? "The cover on this system's cartridges on the bottom screen. A game's own page can pick another. Run Fetch artworks again after changing it."
					: "The cover the top screen shows for this system's games. A game's own page can pick another. Run Fetch artworks again after changing it.";
				it.names = { "As for all games", "As fetched", "libretro", "TwilightBoxart", "IGDB" }; it.values = { "all", "auto", "libretro", "twilight", "igdb" };
				items.push_back(it);
				load(items.back());
			}
	}
	int Settings::powerGroup() const
	{
		for (int g = 0; g < (int)groups.size(); g++) if (groups[g] == "Power") return g;
		return -1;
	}
	void Settings::openPower()
	{
		if (!mOpen) open();
		int g = powerGroup();
		if (g < 0) return;
		inGroups = false;
		sel = top = groupStart(g);
		armed = -1;
		page = LIST;
	}

	Settings::Result Settings::pressGroups(Key k)
	{
		int n = gridCount();
		switch (k)
		{
		// a grid of three columns, as the in-game menu's main page
		case Key::LEFT: gsel = (gsel + n - 1) % n; return MOVED;
		case Key::RIGHT: gsel = (gsel + 1) % n; return MOVED;
		case Key::UP: case Key::DOWN: gsel = (gsel + (k == Key::UP ? n - 3 : 3)) % n; return MOVED;
		case Key::L: gsel = (gsel + n - 1) % n; return MOVED;
		case Key::R: gsel = (gsel + 1) % n; return MOVED;
		case Key::A:
			inGroups = false;
			sel = top = groupStart(gsel);
			armed = -1;
			if (items[sel].kind == Item::INFO) refreshInfo();
			return MOVED;
		case Key::Y: openPower(); return MOVED;	// Sleep, Restart, Shut down
		case Key::B: case Key::START: mOpen = false; return CLOSED;
		default: return NONE;
		}
	}

	Settings::Result Settings::touch(float x, float y, bool down)
	{
		float cx = x / s, cy = y / s;
		if (down) { downX = cx; downY = cy; downOnRow = true; return NONE; }
		if (!downOnRow) return NONE;
		downOnRow = false;
		if (hotAsk)
		{
			if (downY >= 418 && downY <= 466) return pressHotAsk(downX < 320 ? Key::B : Key::A);
			int t = askTouch(cx, cy, hotYes);
			return t < 0 ? NONE : t == 0 ? MOVED : pressHotAsk(Key::A);
		}
		if (langPick >= 0)
		{
			// the chips (B Back, A OK), and a row: one tap takes it
			if (downY >= 418 && downY <= 466) return pressLangPick(downX < 320 ? Key::B : Key::A);
			const int r = langTop + (int)((downY - LANG_Y) / LANG_PITCH);
			if (downY >= LANG_Y && r >= langTop && r < langTop + LANG_VIS && r < (int)langList.size() &&
				downY - LANG_Y - (r - langTop) * LANG_PITCH <= LANG_H)
			{
				langPick = r;
				return pressLangPick(Key::A);
			}
			return NONE;
		}
		if (page == NETWORKS) return touchNetworks(cx, cy);
		if (page == BLUETOOTH) return touchBluetooth(cx, cy);
		if (page == KEYBOARD) return touchKeyboard(cx, cy);
		if (page == GAME) return touchGame(cx, cy);
		if (page == ACHIEVEMENTS) return touchAch(cx, cy);
		if (page == ARTPICK) return touchArt(cx, cy);
		if (page == COLORS) return touchColors(cx, cy);
		if (page == SPEAKEREQ) return touchEq(cx, cy);
		if (page == THEMES) return touchThemes(cx, cy);
		if (page == CREDITS) { if (downY >= 418 && downY <= 466 && downX < 320) return pressCredits(Key::B); return NONE; }
		if (page == PICKGAMES) { if (downY >= 418 && downY <= 466 && downX < 320) return pressPickGames(Key::B); return NONE; }
		if (page == PIN) return touchPin(cx, cy);
		if (page == KIDGAMES) return touchKidGames(cx, cy);
		if (page == FILES) return touchFiles(cx, cy);
		if (page == SAVES) { if (downY >= 418 && downY <= 466 && downX < 320) return pressSaves(Key::B); return NONE; }
		if (page == HOMESRV) return touchHome(cx, cy);
		if (page == TEXT) return touchText(cx, cy);
		if (langAsk >= 0 && page == LIST)
		{
			// the two buttons (askButtons): No, Yes
			if (downY >= 418 && downY <= 466) return pressLangAsk(downX < 320 ? Key::B : Key::A);
			int t = askTouch(cx, cy, langYes);
			return t < 0 ? NONE : t == 0 ? MOVED : pressLangAsk(Key::A);
		}
		if (page == BSHARE) return touchBshare(cx, cy);
		if (page == SERVERS) return touchServers(cx, cy);
		if (page == SETUP)
		{
			// the chips (B Back, START Skip, A OK), and a choice: one tap does it (a value row: its left or right half)
			if (downY >= 418 && downY <= 466) return pressSetup(downX < 220 ? Key::B : downX < 420 ? Key::START : Key::A);
			auto ch = setupChoices();
			for (int r = 0; r < (int)ch.size(); r++)
			{
				float ry = SETUP_Y + r * SETUP_PITCH;
				if (downY < ry || downY > ry + SETUP_H) continue;
				wpick = r;
				if (ch[r].act == SA_LANG) return pressSetup(Key::A);	// (the list)
				if (ch[r].act == SA_TZ) return pressSetup(downX < 320 ? Key::LEFT : Key::RIGHT);
				return pressSetup(Key::A);
			}
			return NONE;
		}
		if (page == UPDATES)
		{
			if (downY >= 418 && downY <= 466) return pressUpdates(downX < 320 ? Key::B : Key::A);
			if (installView) return NONE;
			for (int r = 0; r < ROWS && utop + r < 2 + (int)pkgs.size(); r++)
			{
				float ry = 82 + r * 64;
				if (downY < ry || downY > ry + 56) continue;
				if (utop + r != usel) { usel = utop + r; armed = -1; return MOVED; }
				return pressUpdates(Key::A);
			}
			return NONE;
		}
		if (inGroups)
		{
			if (downY >= 418 && downY <= 466) return pressGroups(downX < 220 ? Key::B : downX < 420 ? Key::Y : Key::A);
			for (int g = 0; g < gridCount(); g++)
			{
				float x = 18 + (g % 3) * 204, y = 82 + (g / 3) * 166;
				if (downX < x || downX > x + 196 || downY < y || downY > y + 158) continue;
				if (g != gsel) { gsel = g; return MOVED; }
				return pressGroups(Key::A);
			}
			return NONE;
		}
		int gEnd = groupEnd(groupOf(sel));
		// the chips: B on the left (back to the groups), A on the right
		if (downY >= 418 && downY <= 466)
		{
			if (downX < 320) return press(Key::B);
			return change(1);
		}
		for (int r = 0; r < ROWS && top + r < gEnd; r++)
		{
			float ry = 82 + r * 64;
			if (downY < ry || downY > ry + 56) continue;
			int i = top + r;
			if (i != sel) { sel = i; armed = -1; return MOVED; }
			// the selected row: its value's left half steps back, the rest forward
			return change(downX < 400 && items[i].kind != Item::ACTION ? -1 : 1);
		}
		// a swipe up or down scrolls (within the group)
		if (std::fabs(cy - downY) > 40)
		{
			int gb = groupStart(groupOf(sel));
			top = std::max(gb, std::min(std::max(gb, gEnd - ROWS), top + (cy < downY ? ROWS : -ROWS)));
			sel = std::max(top, std::min(sel, top + ROWS - 1));
			return MOVED;
		}
		return NONE;
	}

	// ---- drawing ----------------------------------------------------------------------------------------------------
	// a bitmap's bytes as the backend keeps it (RndsUI's measure)
	static size_t bytesOf(const rnds::Bitmap& b) { return b.empty() ? 0 : (size_t)b.w * b.h * (b.alpha ? 1 : 4); }

	// a new entry, what it holds counted: its bitmap, its key and the map's node (all a line only measured holds)
	std::map<std::string, Settings::Cached>::iterator Settings::put(const std::string& key, Cached c, const rnds::Bitmap& b)
	{
		c.bytes = bytesOf(b) + key.size() + 128;
		cacheBytes += c.bytes;
		return cache.emplace(key, c).first;
	}

	// after a frame: the least recently used entries that this frame didn't draw or measure go, oldest first, while the
	// cache holds more than its budget (RndsUI's evict, without its groups). A texture drawn in the last frame stays
	// alive in the backend's list until it compares the next one (soft.h)
	void Settings::evict()
	{
		if (cacheBytes <= budget) return;
		typedef std::map<std::string, Cached>::iterator It;
		std::vector<It> lru;
		for (It it = cache.begin(); it != cache.end(); ++it)
			if (it->second.used < frame) lru.push_back(it);
		std::stable_sort(lru.begin(), lru.end(), [](const It& a, const It& b) { return a->second.used < b->second.used; });
		for (It it : lru)
		{
			if (cacheBytes <= budget) break;
			cacheBytes -= it->second.bytes;
			cache.erase(it);
		}
	}

	Settings::CacheStats Settings::cacheStats() const
	{
		CacheStats st;
		st.entries = cache.size(); st.bytes = cacheBytes; st.budget = budget;
		return st;
	}

	int Settings::switchOf(const Item& it) const
	{
		if (it.kind != Item::CHOICE || it.values.size() != 2) return -1;
		static const std::pair<const char*, const char*> PAIRS[] = { { "off", "on" }, { "no", "yes" }, { "false", "true" } };
		for (auto& pr : PAIRS)
		{
			if (it.values[0] == pr.first && it.values[1] == pr.second) return it.at == 1 ? 1 : 0;
			if (it.values[0] == pr.second && it.values[1] == pr.first) return it.at == 0 ? 1 : 0;
		}
		return -1;
	}

	// a rounded bar or a circle (h each side: radius h/2) in one colour
	void Settings::pill(float x, float y, float w, float h, const Color& c)
	{
		int dw = (int)std::lround(X(w)), dh = (int)std::lround(X(h));
		if (dw <= 0 || dh <= 0) return;
		std::string key = "pill:" + std::to_string(dw) + "x" + std::to_string(dh);
		auto it = cache.find(key);
		if (it == cache.end())
		{
			rnds::Bitmap m = rnds::paintMask(dw, dh, dh / 2.0f);
			Cached cc;
			cc.tex = be->upload(m, true);
			it = put(key, cc, m);
		}
		const Cached& cc = keep(it);
		be->draw(cc.tex, std::round(X(x)), std::round(X(y)), (float)cc.tex->w, (float)cc.tex->h, c);
	}

	// iOS's switch: green when on, grey when off, its white knob at that side (52 x 30)
	void Settings::drawSwitch(float x, float y, bool state, bool picked)
	{
		Color off = picked ? Color(0, 0, 0, 0.22f) : Color(0.47f, 0.47f, 0.5f, light ? 0.45f : 0.55f);
		pill(x, y, 52, 30, state ? Color::hex(0x34c759) : off);
		float kx = state ? x + 24 : x + 2;
		pill(kx, y + 3, 26, 26, Color(0, 0, 0, 0.18f));	// (its shadow)
		pill(kx, y + 2, 26, 26, Color(1, 1, 1, 1));
	}

	// iOS's slider: a thin track, filled to frac in the accent (the picked row's text colour on the accent), a knob
	void Settings::drawSlider(float x, float y, float w, float frac, bool picked)
	{
		SPal p = pal(light);
		frac = std::max(0.0f, std::min(1.0f, frac));
		pill(x, y - 3, w, 6, picked ? Color(0, 0, 0, 0.2f) : Color(0.47f, 0.47f, 0.5f, 0.5f));
		if (frac > 0) pill(x, y - 3, std::max(6.0f, w * frac), 6, picked ? p.onPick : p.pick);
		float kx = x + w * frac - 12;
		pill(kx, y - 11, 24, 24, Color(0, 0, 0, 0.18f));
		pill(kx, y - 12, 24, 24, Color(1, 1, 1, 1));
	}

	// a Glass theme's box (theme.h's glassLook): the screen its picture, a panel frosted glass (glass.h) with the
	// theme's tint and a hairline edge (the accent's when on), the picked row the accent. False: not one of those (the
	// pop-up cards, "osd", keep the theme's own look: they show over games too)
	bool Settings::glassBox(const std::string& kind, bool on, float x, float y, float w, float h)
	{
		bool screen = kind == "screen", pick = kind == "pick", key = kind == "kbd";
		float radius = kind == "hero" ? 18 : kind == "slot" ? 14 : kind == "bubble" ? 16 : kind == "face" ? 20 : 0;
		if (!screen && !pick && !key && radius <= 0) return false;
		radius *= glassLook.round;	// (Plaza's rounder corners)
		int sw = (int)std::lround(X(640)), sh = (int)std::lround(X(480));
		int dx = (int)std::lround(X(x)), dy = (int)std::lround(X(y)), dw = (int)std::lround(X(w)), dh = (int)std::lround(X(h));
		if (dw <= 0 || dh <= 0) return true;
		auto colour = [](uint32_t argb) { return Color::hex(argb & 0xffffff, ((argb >> 24) & 255) / 255.0f); };
		char kb[128];
		if (screen)
		{
			// the picture itself, filled to the screen (none: the theme's background colour)
			snprintf(kb, sizeof kb, "glass:wall%d:%dx%d", scr, sw, sh);
			auto it = cache.find(kb);
			if (it == cache.end())
			{
				auto wall = glassBackdrop(scr, sw, sh, 0);
				Cached c;
				if (wall) c.tex = be->upload(*wall, false);
				it = put(kb, c, wall ? *wall : rnds::Bitmap());
			}
			const Cached& c = keep(it);
			if (c.tex) be->draw(c.tex, 0, 0, (float)c.tex->w, (float)c.tex->h, Color(1, 1, 1, 1));
			else be->fill(0, 0, (float)sw, (float)sh, pal(light).screenBg);
			return true;
		}
		if (pick || key)
		{
			// the selection: the accent, flat, rounded as the rows are; a button's key: a chip in the text's colour (as
			// the menu's)
			snprintf(kb, sizeof kb, "glass:%s:%dx%d", key ? "kbd" : "pick", dw, dh);
			auto it = cache.find(kb);
			if (it == cache.end())
			{
				rnds::BoxStyle st;
				st.radius = X(key ? 10 : 14 * glassLook.round); st.bg = key ? pal(light).ink : pal(light).pick;
				rnds::PaintedBox pb = rnds::paintBox(st, dw, dh);
				Cached c;
				c.tex = be->upload(pb.bmp, true);
				c.ox = pb.originX; c.oy = pb.originY;
				it = put(kb, c, pb.bmp);
			}
			const Cached& c = keep(it);
			be->draw(c.tex, dx - c.ox, dy - c.oy, (float)c.tex->w, (float)c.tex->h, Color(1, 1, 1, 1));
			return true;
		}
		// a panel: its soft shadow (a theme's "settings.shadow": Plaza's), the blurred picture under it (by where it is),
		// then its tint and edge (by its size)
		if (glassLook.shadow >> 24)
		{
			snprintf(kb, sizeof kb, "glass:shadow:%dx%d:%g", dw, dh, (double)radius);
			auto sit = cache.find(kb);
			if (sit == cache.end())
			{
				int pad = 0;
				rnds::Bitmap b = softShadow(dw, dh, X(radius), X(10), pad);
				Cached c;
				if (!b.empty()) c.tex = be->upload(b, true);
				c.ox = c.oy = pad;
				sit = put(kb, c, b);
			}
			const Cached& sh = keep(sit);
			if (sh.tex) be->draw(sh.tex, dx - sh.ox, dy - sh.oy + std::round(X(3)), (float)sh.tex->w, (float)sh.tex->h, colour(glassLook.shadow));
		}
		int r = (int)std::lround(X(glassLook.blur));
		float rad[4] = { X(radius), X(radius), X(radius), X(radius) };
		snprintf(kb, sizeof kb, "glass:piece%d:%d,%d:%dx%d:%g", scr, dx, dy, dw, dh, (double)radius);
		auto it = cache.find(kb);
		if (it == cache.end())
		{
			auto bd = glassBackdrop(scr, sw, sh, r);
			rnds::Bitmap b = bd ? glassPiece(*bd, dx, dy, dw, dh, rad) : rnds::Bitmap();
			Cached c;
			if (!b.empty()) c.tex = be->upload(b, false);
			it = put(kb, c, b);
		}
		const Cached& piece = keep(it);
		if (piece.tex) be->draw(piece.tex, dx, dy, (float)piece.tex->w, (float)piece.tex->h, Color(1, 1, 1, 1));
		snprintf(kb, sizeof kb, "glass:tint:%s%d:%dx%d", kind.c_str(), on ? 1 : 0, dw, dh);
		it = cache.find(kb);
		if (it == cache.end())
		{
			rnds::BoxStyle st;
			st.radius = X(radius);
			st.bg = colour(glassLook.pane);
			st.border = on ? std::max(2.0f, std::round(2 * s)) : glassLook.shadow >> 24 ? 0.0f : std::max(1.0f, std::round(s));
			st.borderColor = on ? Color::hex(rnds::accent.base) : colour(glassLook.edge);
			rnds::PaintedBox pb = rnds::paintBox(st, dw, dh);
			Cached c;
			c.tex = be->upload(pb.bmp, true);
			c.ox = pb.originX; c.oy = pb.originY;
			it = put(kb, c, pb.bmp);
		}
		const Cached& tint = keep(it);
		be->draw(tint.tex, dx - tint.ox, dy - tint.oy, (float)tint.tex->w, (float)tint.tex->h, Color(1, 1, 1, 1));
		return true;
	}

	void Settings::box(const std::string& kind, bool on, float x, float y, float w, float h)
	{
		if (glassLook.blur > 0 && glassBox(kind, on, x, y, w, h)) return;
		SPal p = pal(light);
		int dw = (int)std::lround(X(w)), dh = (int)std::lround(X(h));
		std::string key = "box:" + kind + (on ? "1" : "0") + ":" + std::to_string(dw) + "x" + std::to_string(dh);
		auto it = cache.find(key);
		if (it == cache.end())
		{
			rnds::BoxStyle st;
			auto inset = [](float dx, float dy, float sp, Color c) { return rnds::Shadow{ dx, dy, sp, c, true }; };
			auto outer = [](float dx, float dy, Color c) { return rnds::Shadow{ dx, dy, 0, c, false }; };
			float b3 = s == 1 ? 3 : std::max(1.0f, std::floor(3 * s));
			if (kind == "screen")
			{
				st.radius = X(2); st.bg = p.screenBg; st.dither = true;
				st.shadows = { inset(0, 0, X(4), p.screenFrame), inset(0, X(8), 0, p.screenBand) };
			}
			else if (kind == "pick")	// a list's selected row ("slot" otherwise)
			{
				st.radius = X(14); st.border = b3; st.borderColor = p.pickEdge; st.bg = p.pick;
				st.bands = { rnds::Band{ 0, X(8), p.pickBand }, rnds::Band{ X(8), -1, p.pick } };
				st.shadows = { inset(0, -X(6), 0, p.pickLow), outer(X(3), X(3), p.shade45) };
			}
			else if (kind == "hero" || kind == "slot")
			{
				bool hero = kind == "hero";
				st.radius = X(hero ? 18 : 14); st.border = b3; st.borderColor = on ? p.slotOn : p.edge; st.bg = p.panelBody;
				st.bands = { rnds::Band{ 0, X(8), p.panelBand }, rnds::Band{ X(8), -1, p.panelBody } };
				st.shadows = { inset(0, -X(6), 0, p.panelLow), outer(X(hero ? 4 : 3), X(hero ? 4 : 3), p.shade45) };
			}
			else if (kind == "bubble")
			{
				st.radius = X(12); st.border = b3; st.borderColor = p.line; st.bg = p.bubbleBody;
				st.bands = { rnds::Band{ 0, X(10), p.bubbleBand }, rnds::Band{ X(10), -1, p.bubbleBody } };
				st.shadows = { inset(0, -X(6), 0, p.bubbleLow), outer(X(4), X(4), p.blackish) };
			}
			else if (kind == "face")
			{
				st.radius = X(10); st.border = b3; st.borderColor = p.edge; st.bg = p.panelBody;
				st.bands = { rnds::Band{ 0, X(8), p.bubbleBand }, rnds::Band{ X(8), -1, p.panelBody } };
				st.shadows = { inset(0, -X(4), 0, p.panelLow), outer(X(3), X(3), p.blackish) };
			}
			else if (kind == "osd")	// ROCKNIXDS's pop-up card (SuperDrastic's ui.c): a light border, dark and dotted inside
			{
				st.radius = X(10); st.border = std::max(2.0f, std::round(2 * s)); st.borderColor = Color::hex(0xf1ede2);
				st.bg = Color::hex(0x211f26); st.dither = true;
				p.ditherA = Color(1, 1, 1, 0.10f); p.ditherB = Color(1, 1, 1, 0.05f);
			}
			else if (kind == "kbd") { st.radius = X(4); st.bg = p.kbdBg; }
			// the play time left (timeLeftPill): a pill, the accent or red, the same in every look
			else if (kind == "timeleft" || kind == "timeleft-last")
			{
				st.radius = X(h / 2); st.bg = kind == "timeleft" ? p.pick : Color::hex(0xff453a);
				st.shadows = { outer(X(2), X(2), Color(0, 0, 0, 0.25f)) };
			}
			st.ditherScale = s; st.ditherA = p.ditherA; st.ditherB = p.ditherB;
			if (cleanFonts && kind.compare(0, 8, "timeleft") != 0)
			{
				// the Carts theme: flat panels, a hairline edge, no dither, bands or hard shadows
				rnds::BoxStyle c;
				float hair = std::max(1.0f, std::round(s));
				if (kind == "screen") { c.bg = Color::hex(0x111215); }
				else if (kind == "pick") { c.radius = X(12); c.bg = p.pick; }
				else if (kind == "kbd") { c.radius = X(6); c.bg = Color::hex(0xe6e7ea); }	// (a key: light, its letter dark)
				else
				{
					c.radius = X(kind == "hero" ? 16 : kind == "face" ? 10 : 12);
					c.bg = Color::hex(kind == "hero" ? 0x191a1f : 0x1f2126);
					c.border = hair;
					c.borderColor = on ? p.pick : Color(1, 1, 1, kind == "osd" ? 0.5f : 0.08f);
				}
				st = c;
			}
			rnds::PaintedBox pb = rnds::paintBox(st, dw, dh);
			Cached c;
			c.tex = be->upload(pb.bmp, true);
			c.ox = pb.originX; c.oy = pb.originY;
			it = put(key, c, pb.bmp);
		}
		const Cached& c = keep(it);
		be->draw(c.tex, std::round(X(x)) - c.ox, std::round(X(y)) - c.oy, (float)c.tex->w, (float)c.tex->h, Color(1, 1, 1, 1));
	}

	float Settings::text(const std::string& t, bool medium, float size, float x, float top, const Color& c, bool upper, float ls, bool measureOnly)
	{
		if (t.empty()) return 0;
		rnds::TextStyle st;
		st.font = medium ? M : R; st.size = size; st.letterSpacing = ls; st.upper = upper;
		if (!st.font) return 0;
		std::string key = "txt:" + t + (medium ? "|m" : "|r") + std::to_string(size) + (upper ? "u" : "") + std::to_string(ls) + (rawText ? "|raw" : "");
		auto it = cache.find(key);
		bool fresh = it == cache.end();
		if (fresh) it = put(key, Cached(), rnds::Bitmap());
		Cached& cc = keep(it);
		// (a line measured is laid out, no more: its bitmap is made the first time it is drawn)
		if (fresh || (!measureOnly && !cc.drawn))
		{
			rnds::TextLine l;
			{
				rnds::Verbatim vb(rawText);
				l = rnds::layoutLine(rnds::utf8to32(t), st);
			}
			cc.w = l.width;
			if (!measureOnly)
			{
				float asc = st.font->ascent(size), desc = st.font->descent(size), lh = asc + desc;
				rnds::TextBitmap tb = rnds::renderLine(l, st, s, asc + std::floor((lh - (asc + desc)) / 2));
				if (!tb.bmp.empty()) cc.tex = be->upload(tb.bmp, true);
				cc.ox = tb.padX; cc.oy = tb.padY;
				cc.drawn = true;
				cc.bytes += bytesOf(tb.bmp);
				cacheBytes += bytesOf(tb.bmp);
			}
		}
		if (!measureOnly && cc.tex)
			be->draw(cc.tex, std::floor(X(x)) - cc.ox, std::floor(X(top)) - cc.oy, (float)cc.tex->w, (float)cc.tex->h, c);
		return cc.w;
	}

	// UTF-32 back to UTF-8 (a laid out line, a cut: for the cache's keys and text())
	static std::string toUtf8(const std::u32string& u)
	{
		std::string o;
		for (char32_t ch : u)
		{
			if (ch < 0x80) o += (char)ch;
			else if (ch < 0x800) { o += (char)(0xc0 | (ch >> 6)); o += (char)(0x80 | (ch & 0x3f)); }
			else if (ch < 0x10000) { o += (char)(0xe0 | (ch >> 12)); o += (char)(0x80 | ((ch >> 6) & 0x3f)); o += (char)(0x80 | (ch & 0x3f)); }
			else { o += (char)(0xf0 | (ch >> 18)); o += (char)(0x80 | ((ch >> 12) & 0x3f)); o += (char)(0x80 | ((ch >> 6) & 0x3f)); o += (char)(0x80 | (ch & 0x3f)); }
		}
		return o;
	}

	void Settings::wrapped(const std::string& t, float size, float x, float top, float width, int maxLines, const Color& c)
	{
		rnds::TextStyle st;
		st.font = R; st.size = size;
		if (!R) return;
		std::vector<rnds::TextLine> lines = rnds::layoutWrap(rnds::utf8to32(t), st, (int)width, maxLines);
		float lh = std::round(size * 1.4f);
		for (size_t i = 0; i < lines.size(); i++) text(toUtf8(lines[i].text), false, size, x, top + i * lh, c);
	}

	// Logical icon box in device pixels: 32 px base for standard icons, 16 px base for Bshare's row icons,
	// independent of the asset PNG's native pixel grid (32x32 legacy fallbacks or 64x64 isometric pixel art).
	static int iconBaseSize(const std::string& name)
	{
		return name.rfind("bshare-", 0) == 0 ? 16 : 32;
	}

	// a theme's own picture for an icon (its "icons" by the icon's name, as the shelf's systems by id): smooth, fitted
	// in the pixel icon's box (its size at that scale: 32 px, Bshare's rows' 16), at x (or centred on it). False: the
	// theme has none
	bool Settings::pictureIcon(const std::string& name, float x, float y, int scale, bool centred)
	{
		auto f = rnds::themeFiles.icons.find(name);
		if (f == rnds::themeFiles.icons.end()) return false;
		int box = (int)std::lround(iconBaseSize(name) * scale * s);
		std::string key = "picon:" + name + ":" + std::to_string(box);
		auto it = cache.find(key);
		if (it == cache.end())
		{
			rnds::Bitmap b = rnds::decodeFile(f->second);
			Cached c;
			if (!b.empty() && !b.alpha && box > 0)
			{
				float k = (float)box / std::max(b.w, b.h);
				b = rnds::resize(b, std::max(1, (int)std::lround(b.w * k)), std::max(1, (int)std::lround(b.h * k)));
				c.tex = be->upload(b, false);
			}
			it = put(key, c, b);
		}
		const Cached& c = keep(it);
		if (!c.tex) return false;
		float dx = centred ? X(x) - c.tex->w / 2.0f : X(x) + (box - c.tex->w) / 2.0f;
		be->draw(c.tex, std::round(dx), std::round(X(y) + (box - c.tex->h) / 2.0f), (float)c.tex->w, (float)c.tex->h, Color(1, 1, 1, 1));
		return true;
	}

	// an icon centred on cx, fitted into its logical box so 64x64 and 32x32 assets render at the same on-screen size
	void Settings::iconCentred(const std::string& name, float cx, float y, int scale)
	{
		if (pictureIcon(name, cx, y, scale, true)) return;
		icon(name, -10000, -10000, scale);	// (loads it into the cache; off screen)
		auto it = cache.find("icon:" + name);
		if (it == cache.end() || !it->second.tex) return;
		float box = (float)std::max(1, (int)std::lround(iconBaseSize(name) * scale * s));
		float fit = box / std::max(it->second.tex->w, it->second.tex->h);
		float w = std::round(it->second.tex->w * fit), h = std::round(it->second.tex->h * fit);
		be->draw(it->second.tex, std::round(X(cx) - w / 2), std::round(X(y) + (box - h) / 2), w, h, Color(1, 1, 1, 1));
	}

	void Settings::icon(const std::string& name, float x, float y, int scale)
	{
		if (x > -10000 && pictureIcon(name, x, y, scale, false)) return;	// (-10000: iconCentred loading the pixel one)
		std::string key = "icon:" + name;
		auto it = cache.find(key);
		if (it == cache.end())
		{
			rnds::Bitmap b = rnds::decodeFile(assets + "/icons/" + name + ".png");
			Cached c;
			if (!b.empty()) c.tex = be->upload(b, false);
			it = put(key, c, b);
		}
		if (!keep(it).tex) return;
		float box = (float)std::max(1, (int)std::lround(iconBaseSize(name) * scale * s));
		float fit = box / std::max(it->second.tex->w, it->second.tex->h);
		float w = std::round(it->second.tex->w * fit), h = std::round(it->second.tex->h * fit);
		be->draw(it->second.tex, std::round(X(x) + (box - w) / 2), std::round(X(y) + (box - h) / 2), w, h, Color(1, 1, 1, 1));
	}

	// the engine's ◀ ▶: a stepped triangle on the look's pixel grid
	void Settings::arrow(bool right, float x, float y, const Color& c)
	{
		int u = std::max(1, (int)std::lround(s));
		int rows = std::max(3, (int)std::lround(13 * s / u)) | 1;
		std::string key = std::string("arrow:") + (right ? "r" : "l") + std::to_string(rows) + ":" + std::to_string(u);
		auto it = cache.find(key);
		if (it == cache.end())
		{
			rnds::Bitmap b;
			b.w = (rows / 2 + 1) * u; b.h = rows * u; b.alpha = true;
			b.px.assign((size_t)b.w * b.h, 0);
			int half = rows / 2;
			for (int r = 0; r < rows; r++)
			{
				int span = (half + 1 - std::abs(r - half)) * u, x0 = right ? 0 : b.w - span;
				for (int yy = r * u; yy < (r + 1) * u; yy++)
					std::fill(b.px.begin() + (size_t)yy * b.w + x0, b.px.begin() + (size_t)yy * b.w + x0 + span, (uint8_t)255);
			}
			Cached cc;
			cc.tex = be->upload(b, false);
			it = put(key, cc, b);
		}
		keep(it);
		be->draw(it->second.tex, std::round(X(x)), std::round(X(y)), (float)it->second.tex->w, (float)it->second.tex->h, c);
	}

	float Settings::faceWidth(const std::string& key, const std::string& label, float most)
	{
		// at most FACE_MAX wide (three fit in the bar; most: a bar with fewer): a longer label (a translation) scrolls in it (face)
		return std::min(most, 15 + 12 + text(key, true, 16, 0, 0, Color(), false, 0, true) + 8 + text(label, true, 19, 0, 0, Color(), false, 0, true) + 18);
	}

	// the menu's B / A chips (RndsUI's drawFace)
	void Settings::face(const std::string& key, const std::string& label, float x, float w)
	{
		SPal p = pal(light);
		box("face", false, x, 422, w, 40);
		float kw = 12 + text(key, true, 16, 0, 0, p.ink, false, 0, true);
		box("kbd", false, x + 15, 430.5f, kw, 23);
		// (a Glass theme's chip is the text's colour: its letter the screen's)
		text(key, true, 16, x + 21, 432.5f, glassLook.blur > 0 ? (light ? Color::hex(0xffffff) : Color::hex(0x1e1e24)) : p.kbdInk);
		textFit(label, true, 19, x + 15 + kw + 8, 431, w - (15 + kw + 8) - 18, p.ink, true);
	}

	// where each chip goes: the left ones from 18 on, 8 apart; the right ones from 622 back
	std::vector<float> Settings::chipXs(const std::vector<Chip>& cs, std::vector<float>& ws)
	{
		std::vector<float> xs(cs.size());
		ws.resize(cs.size());
		float left = 18, right = 622;
		for (size_t i = 0; i < cs.size(); i++)
		{
			ws[i] = faceWidth(cs[i].face, cs[i].label);
			if (cs[i].right) { right -= ws[i]; xs[i] = right; right -= 8; }
			else { xs[i] = left; left += ws[i] + 8; }
		}
		return xs;
	}

	void Settings::drawChips(const std::vector<Chip>& cs)
	{
		std::vector<float> ws, xs = chipXs(cs, ws);
		for (size_t i = 0; i < cs.size(); i++) face(cs[i].face, cs[i].label, xs[i], ws[i]);
	}

	Key Settings::chipAt(const std::vector<Chip>& cs, float x)
	{
		std::vector<float> ws, xs = chipXs(cs, ws);
		Key best = Key::NONE;
		float far = 1e9f;
		for (size_t i = 0; i < cs.size(); i++)
		{
			float d = x < xs[i] ? xs[i] - x : x > xs[i] + ws[i] ? x - xs[i] - ws[i] : 0;
			if (d < far) { far = d; best = cs[i].key; }
		}
		return best;
	}

	// a chosen entry's tick, on the look's pixel grid
	void Settings::tick(float x, float y, const Color& c)
	{
		auto r = [&](float rx, float ry, float rw, float rh) { be->fill(std::round(X(x + rx)), std::round(X(y + ry)), std::round(X(rw)), std::round(X(rh)), c); };
		r(0, 6, 3, 3);
		r(3, 9, 3, 3);
		r(6, 6, 3, 3);
		r(9, 3, 3, 3);
		r(12, 0, 3, 3);
	}

	void Settings::meter(float x, float y, float w, double fraction)
	{
		SPal p = pal(light);
		fraction = std::max(0.0, std::min(1.0, fraction));
		be->fill(X(x), X(y), X(w), X(14), p.line);
		if (fraction > 0) be->fill(X(x + 2), X(y + 2), X((w - 4) * (float)fraction), X(10), p.accent);
	}

	void Settings::notice(const std::string& title, const std::string& body, int percent)
	{
		// the battery's: the banner at the top as every notification's, its level in the square instead of a sign, red
		// at 10% and under
		Color red = light ? Color::hex(0xc8382d) : Color::hex(0xff5a4f);
		banner(title, body, 0, percent <= 10 ? 0xff5a4f : 0xffb340);
		auto it = cache.find("battery");
		if (it == cache.end())
		{
			rnds::Bitmap b = rnds::decodeFile(assets + "/battery@1x.png");
			Cached c;
			if (!b.empty()) c.tex = be->upload(b, false);
			it = put("battery", c, b);
		}
		keep(it);
		// the status bar's battery, twice its size on the same pixel grid, in the square's middle
		int k = std::max(1, (int)std::lround(2 * s));
		if (it->second.tex)
		{
			float w = (float)it->second.tex->w * k, h = (float)it->second.tex->h * k;
			float bx = std::round(X(16 + 24) - w / 2), by = std::round(X(12 + 24) - h / 2);
			be->draw(it->second.tex, bx, by, w, h, Color::hex(0x12181f));
			int lv = percent <= 0 ? 0 : std::max(1, (int)std::lround(16 * std::min(100, percent) / 100.0f));
			if (lv > 0) be->fill(bx + 3 * k, by + 3 * k, (float)lv * k, (float)8 * k, percent <= 10 ? red : Color::hex(0x12181f));
		}
	}

	void Settings::timeLeftPill(long minutes, float cx, float cy, float room)
	{
		SPal p = pal(light);
		std::string mm = (minutes % 60 < 10 ? "0" : "") + std::to_string(minutes % 60);
		std::string t = minutes < 60 ? std::to_string(minutes) + " min left" : std::to_string(minutes / 60) + " h " + mm + " left";
		float w = std::round(text(t, true, 15, 0, 0, p.ink, false, 0, true) + 22), h = 24;
		if (w > room)
		{
			t = minutes < 60 ? std::to_string(minutes) + " min" : std::to_string(minutes / 60) + " h " + mm;
			w = std::round(text(t, true, 15, 0, 0, p.ink, false, 0, true) + 22);
		}
		bool last = minutes <= 5;
		float x = std::round(cx - w / 2), y = std::round(cy - h / 2);
		box(last ? "timeleft-last" : "timeleft", false, x, y, w, h);
		text(t, true, 15, x + 11, y + 4, last ? Color(1, 1, 1, 1) : p.onPick);
	}

	void Settings::banner(const std::string& title, const std::string& body, int sign, uint32_t accent)
	{
		// the toasts' look (drawToast): the dark pill across the top, the accent's square with its sign, the title in
		// the accent and the line in light text; a second line when the text needs it
		static const char* const SIGN[4][9] = {
			{ ".........", ".........", ".........", ".........", ".........", ".........", ".........", ".........", "........." },
			{ ".........", "........#", ".......##", "......##.", "#....##..", "##..##...", ".####....", "..##.....", "........." },
			{ "##.....##", ".##...##.", "..##.##..", "...###...", "...###...", "..##.##..", ".##...##.", "##.....##", "........." },
			{ "...##....", "...##....", "...##....", "...##....", "...##....", "...##....", ".........", "...##....", "...##...." } };
		const Color lightText = Color::hex(0xf1ede2), acc = Color::hex(accent);
		bool two = !body.empty() && text(body, false, 18, 0, 0, lightText, false, 0, true) > 536;
		box("osd", false, 8, 4, 624, two ? 86 : 64);
		float bs = 48, tx = 16, ty = 12;
		be->fill(std::round(X(tx)), std::round(X(ty)), std::round(X(bs)), std::round(X(bs)), acc);
		int k = std::max(1, (int)std::lround(X(bs) / 14));
		float ox = std::round(X(tx + bs / 2)) - 9 * k / 2.0f, oy = std::round(X(ty + bs / 2)) - 9 * k / 2.0f;
		if (sign > 0 && sign < 4)
			for (int r = 0; r < 9; r++)
				for (int c = 0; c < 9; c++)
					if (SIGN[sign][r][c] == '#') be->fill(std::round(ox + c * k), std::round(oy + r * k), (float)k, (float)k, Color::hex(0x12181f));
		text(fit(title, true, 17, 540), true, 17, 78, 14, acc);
		if (two) wrapped(body, 18, 78, 37, 536, 2, lightText);
		else if (!body.empty()) text(fit(body, false, 18, 540), false, 18, 78, 38, lightText);
	}

	void Settings::level(const std::string& label, int percent)
	{
		// ROCKNIXDS's volume indicator (SuperDrastic's ui.c render_volume), in the same place: a pill at the top of the
		// top panel, a speaker (crossed out at 0) or a sun, the in-game menu's 10-segment bar and the percent
		static const char* const VOL[12] = { "............", ".....#......", "....##...#..", "...###....#.", "####.#..#..#", "#..#.#...#.#",
			"#..#.#...#.#", "####.#..#..#", "...###....#.", "....##...#..", ".....#......", "............" };
		static const char* const MUTE[12] = { "............", ".....#......", "....##......", "...###.#...#", "####.#..#.#.", "#..#.#...#..",
			"#..#.#...#..", "####.#..#.#.", "...###.#...#", "....##......", ".....#......", "............" };
		static const char* const SUN[12] = { ".....##.....", ".#...##...#.", "..#......#..", "....####....", "...######...", "##.######.##",
			"##.######.##", "...######...", "....####....", "..#......#..", ".#...##...#.", ".....##....." };
		percent = std::min(100, std::max(0, percent));
		bool sun = label == "Brightness";
		const Color light = Color::hex(0xf1ede2), bar = Color::hex(0xffe68a), off = Color::hex(0x3a3540), red = Color::hex(0xff8a96);
		const float w = 310, h = 42, x0 = (640 - w) / 2, y0 = 4, x1 = x0 + w, cy = y0 + h / 2;
		box("osd", false, x0, y0, w, h);
		if (glassLook.blur > 0)
		{
			// a Glass theme: its own icon (a speaker, crossed out at 0, or a sun), a smooth bar as its sliders', the percent
			const char* name = sun ? "level-brightness" : percent <= 0 ? "level-mute" : "level-volume";
			bool drawn = pictureIcon(name, x0 + 10, y0 + 5, 1, false);
			char pt[8];
			snprintf(pt, sizeof pt, "%d%%", percent);
			float ptw = text(pt, true, 19, 0, 0, light, false, 0, true);
			text(pt, true, 19, x1 - 16 - ptw, y0 + 11, light);
			float gx0 = x0 + (drawn ? 54 : 16), gx1 = x1 - 16 - text("100%", true, 19, 0, 0, light, false, 0, true) - 12;
			pill(gx0, cy - 3, gx1 - gx0, 6, Color(1, 1, 1, 0.22f));
			if (percent > 0) pill(gx0, cy - 3, std::max(6.0f, (gx1 - gx0) * percent / 100.0f), 6, Color(1, 1, 1, 1));
			return;
		}
		int k = std::max(2, (int)std::lround(2 * s));	// device px per icon pixel
		const char* const* ic = sun ? SUN : percent <= 0 ? MUTE : VOL;
		float ix = std::round(X(x0 + 14)), iy = std::round(X(cy)) - 6 * k;
		for (int r = 0; r < 12; r++)
			for (int c = 0; c < 12; c++)
				if (ic[r][c] == '#') be->fill(ix + c * k, iy + r * k, (float)k, (float)k, !sun && percent <= 0 ? red : light);
		char t[8];
		snprintf(t, sizeof t, "%d%%", percent);
		float tw = text(t, true, 19, 0, 0, bar, false, 0, true);
		text(t, true, 19, x1 - 14 - tw, y0 + 11, bar);
		float bx0 = x0 + 14 + 12.0f * k / s + 12, bx1 = x1 - 14 - text("100%", true, 19, 0, 0, bar, false, 0, true) - 10;
		float seg = (bx1 - bx0) / 10, gap = std::max(2.0f, std::round(3 * s)) / s;
		for (int i = 0; i < 10; i++)
		{
			float sx = std::round(X(bx0 + i * seg)), ex = std::round(X(bx0 + (i + 1) * seg - gap));
			be->fill(sx, std::round(X(cy - 8)), ex - sx, std::round(X(16)), i < (percent + 5) / 10 ? bar : off);
		}
	}

	// the groups: a grid of tiles in the in-game menu's look (its main page), the group's icon, name and what is in it;
	// the top panel says what the selected group holds
	static double steadyMs()
	{
		return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	// a label too long for its box: "..." at its end, or, while its row is the one picked, a marquee (rnds::marqueeOffset)
	// that runs from when it was first drawn picked. Returns the width drawn (the box's or less)
	float Settings::textFit(const std::string& t, bool medium, float size, float x, float top, float width, const Color& c, bool picked, bool right)
	{
		float w = text(t, medium, size, 0, 0, c, false, 0, true);
		if (w <= width) { text(t, medium, size, right ? x + width - w : x, top, c); return w; }
		if (!picked) { std::string f = fit(t, medium, size, width); float fw = text(f, medium, size, 0, 0, c, false, 0, true); text(f, medium, size, right ? x + width - fw : x, top, c); return fw; }
		double now = steadyMs();
		auto it = mqSince.find(t);
		if (it == mqSince.end() || it->second.second + 1 < mqFrame) it = mqSince.insert_or_assign(t, std::make_pair(now, mqFrame)).first;	// (picked anew: from the start)
		it->second.second = mqFrame;
		bool moving; double wake;
		float off = rnds::marqueeOffset(now - it->second.first, w - width, &moving, &wake);
		mqMoving = mqMoving || moving;
		if (wake >= 0 && (mqWake < 0 || wake < mqWake)) mqWake = wake;
		be->pushClip(std::round(X(x)), std::floor(X(top - size)), std::round(X(width)), std::ceil(X(size * 3)));
		text(t, medium, size, x - off, top, c);
		be->popClip();
		return width;
	}
	void Settings::marqueeFrame()
	{
		mqFrame++; mqMoving = false; mqWake = -1;
		if (mqSince.size() > 64) for (auto i = mqSince.begin(); i != mqSince.end();) i = i->second.second + 2 < mqFrame ? mqSince.erase(i) : std::next(i);
	}

	bool Settings::animating() const
	{
		if (mOpen && mqMoving) return true;	// a marquee scrolling
		if (!mOpen || page != LIST) return false;
		if (inGroups) return aCol != gsel % 3 || aRow != gsel / 3;
		return aPick != sel || aTop != top;
	}

	void Settings::advance()
	{
		double t = steadyMs();
		double dt = aMoving ? std::min(50.0, t - aLast) : 1000.0 / 60;	// (a first step from rest: one refresh)
		aLast = t;
		float k = 1 - (float)std::exp(-dt / 55.0);
		auto ease = [&](float& v, float to) { if (v < -0.5f) v = to; v += (to - v) * k; if (std::fabs(to - v) < 0.01f) v = to; };
		if (inGroups) { ease(aCol, (float)(gsel % 3)); ease(aRow, (float)(gsel / 3)); }
		else
		{
			int g = groupOf(sel);
			if (g != aGroup) { aGroup = g; aPick = (float)sel; aTop = (float)top; }	// another group: no slide across
			ease(aPick, (float)sel); ease(aTop, (float)top);
		}
		aMoving = animating();
	}

	void Settings::renderGroups()
	{
		SPal p = pal(light);
		int g0 = std::max(0, std::min(gsel, (int)groups.size() - 1));
		const Item& first = items[groupStart(g0)];

		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		box("hero", false, 18, 20, 604, 436);
		icon(groupIcon[first.section], 50, 56, 3);
		text("Settings", true, 17, 170, 62, p.muted, true, 1.4f);
		text(groups[g0], true, 30, 170, 88, p.ink);
		char n[32];
		snprintf(n, sizeof n, "%d settings", groupEnd(g0) - groupStart(g0));
		text(n, true, 22, 170, 130, p.accent);
		// what the group is for, in a line, as Android's settings list says it (its rows' names, all of them, read as a
		// wall of text: the user, 2026-10-28)
		static const std::pair<const char*, const char*> ABOUT[] = {
			{ "Look & sound", "Which systems show, the theme, games artworks, brightness, volume and sounds." },
			{ "Sleep & power", "When the handheld dims, sleeps and turns off, the lid and the LEDs." },
			{ "Nintendo DS", "The DS emulator, and how DS games look, sound and run." },
			{ "Other systems", "RetroArch's games: the game panel, achievements, shaders and sound." },
			{ "Network", "Wi-Fi, Bluetooth, file sharing and your home server." },
			{ "System", "Language, time zone, updates, the second card, hotkeys and resets." },
		};
		std::string about;
		for (auto& a : ABOUT) if (groups[g0] == a.first) about = a.second;
		if (about.empty())	// (a group without a line: its rows' names)
		{
			for (int i = groupStart(g0); i < groupEnd(g0); i++) about += (about.empty() ? "" : ", ") + lang::tr(items[i].label);
			about += ".";
		}
		wrapped(about, 20, 50, 196, 540, 7, p.muted);
		be->endScreen();

		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		box("bubble", false, 18, 14, 604, 54);
		text("Settings", true, 22, 38, 28, p.ink);
		const char* sub = "Choose a group";
		float sw = text(sub, true, 17, 0, 0, p.muted, false, 0, true);
		text(sub, true, 17, 602 - sw, 31, p.muted);
		advance();
		aGroup = -1;	// (the list starts still when a group opens)
		for (int g = 0; g < (int)groups.size() && g < 6; g++) box("slot", false, 18 + (g % 3) * 204, 82 + (g / 3) * 166, 196, 158);
		box("pick", true, 18 + aCol * 204, 82 + aRow * 166, 196, 158);
		for (int g = 0; g < (int)groups.size() && g < 6; g++)
		{
			bool on = std::fabs(g % 3 - aCol) < 0.5f && std::fabs(g / 3 - aRow) < 0.5f;
			float x = 18 + (g % 3) * 204, y = 82 + (g / 3) * 166;
			iconCentred(groupIcon[items[groupStart(g)].section], x + 98, y + 22, 2);
			// centred when it fits; else in the tile's width, "..." or scrolling on the picked tile
			auto centred = [&](const std::string& t, bool med, float size, float top, float w, const Color& c)
			{
				float tw = text(t, med, size, 0, 0, c, false, 0, true);
				if (tw <= w) text(t, med, size, x + 98 - tw / 2, top, c);
				else textFit(t, med, size, x + 98 - w / 2, top, w, c, on);
			};
			centred(groups[g], true, 19, y + 84, 180, on ? p.onPick : p.ink);
			// (two names when they fit, else the first alone: "sleep when idle, closing t..." read as cut off, bug hunt
			// 0.5.1.1 BUG-ui-1 / BUG-plus-1)
			std::string hint = groupHint(g);
			if (text(hint, false, 14, 0, 0, p.muted, false, 0, true) > 176) hint = groupHint(g, 1);
			centred(hint, false, 14, y + 114, 176, on ? p.onPickAccent : p.muted);
		}
		float bw = faceWidth("B", "Close");
		face("B", "Close", 18, bw);
		if (powerGroup() >= 0)
		{
			float yw = faceWidth("Y", "Power");
			face("Y", "Power", 320 - yw / 2, yw);	// Sleep, Restart, Shut down
		}
		float aw = faceWidth("A", "Open");
		face("A", "Open", 622 - aw, aw);
		be->endScreen();
	}

	// a row's help, as the top panel shows it (some are made from the state: the address, the share's login...)
	std::string Settings::helpOf(int i)
	{
		const Item& cur = items[i];
		std::string help = cur.help;
		if (cur.kind == Item::INFO && cur.key != "hk") help = about;	// (Hotkeys' rows have their own)
		if (cur.key == "wifi") help = "Wi-Fi: " + wifiInfo + ". Network, below, joins one; networks can also be written in banana/wifi.conf on a computer (see banana/README.txt).";
		if (cur.key == "ssh")
			help = "For working on Banana itself: ssh root@" + (ip.empty() ? std::string("<address>") : ip) +
				", with the public keys in banana/ssh/authorized_keys on the card (no passwords). Files: sftp and scp too, or File sharing.";
		if (cur.key == "hs_server")
		{
			std::string n = homeServer();
			// (an https server taken without the usual check said here, where the pairing is looked at, not only in the
			// log; each case a whole line, so a translation has the sentence entire: one put together from two is a line
			// no language has, and the whole help fell back to English)
			const bool https = !n.empty() && hsPairedUrl.compare(0, 8, "https://") == 0;
			const bool unchecked = https && getConfValue(data + "/settings.conf", "homesync_tls", "on") == "off";
			const bool trusted = https && !unchecked && hsTrusts(bsync::originOf(hsPairedUrl));
			if (n.empty()) help = "Not paired. A pairs this handheld with RomM or Romhost.";
			else if (hsBackend() == "romm")
				help = unchecked ? "Paired with " + n + " at " + hsPairedUrl + ". A opens its address and Check certificate. Connect there pairs again. Its certificate isn't checked (Check certificate is off)."
					: trusted ? "Paired with " + n + " at " + hsPairedUrl + ". A opens its address and Check certificate. Connect there pairs again. Its certificate is one you trusted on this handheld."
					: "Paired with " + n + " at " + hsPairedUrl + ". A opens its address and Check certificate. Connect there pairs again.";
			else
				// (Romhost's too: its own pairing never shows a certificate to trust, but one trusted on RomM's form for
				// the same address is what its requests are then checked against)
				help = unchecked ? "Paired with " + n + " (Romhost) at " + hsPairedUrl + ". A pairs again. Its certificate isn't checked (Check certificate is off)."
					: trusted ? "Paired with " + n + " (Romhost) at " + hsPairedUrl + ". A pairs again. Its certificate is one you trusted on this handheld."
					: "Paired with " + n + " (Romhost) at " + hsPairedUrl + ". A pairs again.";
		}
		if (cur.key == "hs_sync" && !syncLine.empty() && !syncing())
		{
			std::istringstream in(syncLine.substr(syncLine.find(' ') + 1));
			int g = 0, rm = 0, up = 0, dn = 0, cf = 0, er = 0;
			std::string state = syncLine.substr(0, syncLine.find(' '));
			if (state == "done")
			{
				in >> g >> rm >> up >> dn >> cf >> er;
				std::string why = syncLine.find('|') == std::string::npos ? "" : syncLine.substr(syncLine.find('|') + 1);
				// (Get games' own run, sync --games-only, says so first: the saves weren't looked at)
				const bool gamesOnly = why.compare(0, 10, "games only") == 0;
				if (gamesOnly) why = why.size() > 12 ? why.substr(12) : "";
				if (gamesOnly) help = "Last sync, Get games' downloads: " + std::to_string(g) + " files of games down. The saves weren't synced: Sync now syncs them" +
					(er ? ". " + std::to_string(er) + " didn't work: " + why + "." : ".");
				else help = "Last sync: " + std::to_string(g) + " files of games down, " + std::to_string(rm) + " removed; saves " + std::to_string(up) + " up, " + std::to_string(dn) + " down" +
					(cf ? "; " + std::to_string(cf) + (hsBackend() == "romhost" ? " in conflict (decide in Homeport)" : " in conflict (both are kept and the save is held: choose on Manage saves)") : "") +
					(er ? ". " + std::to_string(er) + " didn't work: " + why + "." : why.empty() ? "." : ". " + why + ".");
			}
			else if (syncLine.compare(0, 16, "error noconnect ") == 0) help = "The last sync couldn't reach the server: " + syncLine.substr(16) + ". Check Wi-Fi, then Sync now again.";
			else if (state == "error") help = "The last sync didn't work: " + syncLine.substr(6) + ".";
		}
		if ((cur.key == "hs_server" || cur.key == "hs_forget" || cur.key == "hs_name" || cur.key == "hs_slot") && !message.empty()) help = message;
		if ((cur.key == "switch" || cur.key == "ra_reset" || cur.key.compare(0, 10, "nds-reset-") == 0) && !message.empty()) help = message;
		if (cur.key == "colors")
		{
			ScreenColors c = ScreenColors::load(data + "/screen-colors.conf");
			help = std::string("The two screens rarely show the same white. The same test pattern on both, and red, green, blue, gamma, brightness and black "
				"for the top, the bottom or both; each screen keeps its own. A game that draws on both screens (the DS) shows only the top one corrected. Now: ") +
				(c.neutral() ? "no correction." : c.corrected(0) && c.corrected(1) ? "both screens corrected." : c.corrected(0) ? "the top screen corrected." : "the bottom screen corrected.");
		}
		if (cur.key == "speaker_eq_page")
		{
			// (drawn every frame: settings.conf and one access(), not the card's folder listed)
			const speakereq::State s = speakereq::load(data);
			const std::string now = !s.on ? "Off." : speakereq::profileName(s.profile, data, eqShare()) + (speakereq::adjusted(s) ? " (adjusted)." : ".");
			help = "Evens out the speakers: the peaks that make them shrill or boxy taken down, in every game and the menu (never the headphones). "
				"A profile measured for this handheld or one of your own (an Equalizer APO .txt, as AutoEq makes, in banana/speaker-eq on the card), and seven sliders to adjust it by ear. Now: " + now;
		}
		if (cur.key == "share_account")
			help = "What a computer asks for when it opens the share, over SMB or SFTP: name " + shareUser() + ", password " + sharePassword() + ". A changes them (they are kept in banana/accounts.conf, which the share never shows).";
		if (cur.key == "share")
		{
			std::string at = ip.empty() ? "<address>" : ip;
			help = "The card on the network: \\\\" + at + "\\banana in Windows' File Explorer, smb://" + at +
				"/banana on a Mac (Finder, Go, Connect to Server). " +
				(getConfValue(data + "/settings.conf", "share_login", "password") == "guest" ? std::string("Anyone on the network can open it with no password (Sharing login): leave it off on networks you don't trust.")
					: "Name " + shareUser() + ", password " + sharePassword() + " (Sharing name and password, below). The same login opens sftp://" + at + " in FileZilla or a phone's file manager.");
			if (ip.empty()) help += " (Not connected to Wi-Fi now.)";
		}
		return help;
	}

	// the help text on the top panel, under the header, in the hero box: as large as fits (20 px, then 18, then 16),
	// never cut. Returns false when it doesn't fit even at 16 (then cut with an ellipsis: ui/tests checks every row)
	bool Settings::helpFit(const std::string& t, float top, float bottom, float& size, int& lines) const
	{
		static const float SIZES[] = { 20, 18, 16 };
		rnds::TextStyle st;
		st.font = R;
		lines = 0;
		for (float z : SIZES)
		{
			st.size = z;
			size = z;
			lines = R ? (int)rnds::layoutWrap(rnds::utf8to32(t), st, (int)HELP_W, 0).size() : 0;
			if ((lines - 1) * std::round(z * 1.4f) + z * 1.3f <= bottom - top) return true;
		}
		return false;
	}
	void Settings::helpText(const std::string& t, float top, float bottom, const Color& c)
	{
		float z; int n;
		bool ok = helpFit(t, top, bottom, z, n);
		int maxLines = ok ? n : std::max(1, (int)((bottom - top - z * 1.3f) / std::round(z * 1.4f)) + 1);
		wrapped(t, z, HELP_X, top, HELP_W, maxLines, c);
	}

	std::string Settings::helpShown(const std::string& key)
	{
		if (!mOpen) open();
		for (int i = 0; i < (int)items.size(); i++) if (items[i].key == key) return lang::tr(helpOf(i));
		return "";
	}

	int Settings::helpCheck(const std::function<void(const std::string&)>& log)
	{
		if (!mOpen) open();
		int n = 0;
		auto one = [&](const std::string& where, const std::string& t)
		{
			float z; int lines;
			bool ok = helpFit(t, HELP_TOP, HELP_BOTTOM, z, lines);
			char b[64];
			snprintf(b, sizeof b, ": %s at %.0f px, %d lines", ok ? "fits" : "OVERFLOW", z, lines);
			log("helpcheck " + where + b);
			n++;
		};
		for (int i = 0; i < (int)items.size(); i++) one(items[i].section + " > " + items[i].label, helpOf(i));
		// a choice's hint under its row's sentence: each has the half below HINT_TOP, and the sentence the rest
		auto half = [&](const std::string& where, const std::string& t, float top, float bottom)
		{
			float z; int lines;
			bool ok = helpFit(t, top, bottom, z, lines);
			char b[64];
			snprintf(b, sizeof b, ": %s at %.0f px, %d lines", ok ? "fits" : "OVERFLOW", z, lines);
			log("helpcheck " + where + b);
			n++;
		};
		for (int i = 0; i < (int)items.size(); i++)
			if (!items[i].hints.empty())
			{
				half(items[i].section + " > " + items[i].label + " (with a hint)", helpOf(i), HELP_TOP, HINT_TOP - 12);
				for (size_t h = 0; h < items[i].hints.size(); h++)
					half(items[i].section + " > " + items[i].label + " > " + (h < items[i].names.size() ? items[i].names[h] : "?"), items[i].hints[h], HINT_TOP, HELP_BOTTOM);
			}
		// a game page's rows (Delete's with a long file name, as a card can have)
		std::string rom = pgRom;
		pgRom = "Mario & Luigi - Partners in Time (Europe) (En,Fr,De,Es,It) (Rev 1).nds";
		static const char* const PG[] = { "Emulator", "Shader", "Threaded 3D", "Microphone", "Name", "Sort title", "Box art", "Delete" };
		for (int r = PG_EMU; r <= PG_DELETE; r++) one(std::string("Game page > ") + PG[r], gameHelpOf(r));
		one("Game page > Achievements", gameHelpOf(PG_ACH));
		pgGuide = "/data/roms/nds/" + std::string(pgRom.substr(0, pgRom.rfind('.'))) + ".txt";
		one("Game page > Guide", gameHelpOf(PG_GUIDE));
		pgGuide.clear();
		one("Game page > Box art, top screen", gameHelpOf(PG_ART_TOP));
		one("Game page > Box art, bottom screen", gameHelpOf(PG_ART_BOTTOM));
		one("Game page > Emulator (Game Boy Advance, GBA DS on the card)", gameHelpOf(PG_GBA));
		pgRom = rom;
		return n;
	}

	void Settings::render()
	{
		frame++;
		renderPage();
		evict();
	}

	void Settings::renderPage()
	{
		marqueeFrame();
		if (hotAsk) { renderHotAsk(); return; }
		if (langPick >= 0) { renderLangPick(); return; }
		if (page == NETWORKS) { renderNetworks(); return; }
		if (page == BLUETOOTH) { renderBluetooth(); return; }
		if (page == KEYBOARD) { renderKeyboard(); return; }
		if (page == GAME) { renderGame(); return; }
		if (page == ACHIEVEMENTS) { renderAch(); return; }
		if (page == ARTPICK) { renderArt(); return; }
		if (page == COLORS) { renderColors(); return; }
		if (page == SPEAKEREQ) { renderEq(); return; }
		if (page == UPDATES) { renderUpdates(); return; }
		if (page == SETUP) { renderSetup(); return; }
		if (page == THEMES) { renderThemes(); return; }
		if (page == CREDITS) { renderCredits(); return; }
		if (page == PICKGAMES) { renderPickGames(); return; }
		if (page == PIN) { renderPin(); return; }
		if (page == KIDGAMES) { renderKidGames(); return; }
		if (page == FILES) { renderFiles(); return; }
		if (page == SAVES) { renderSaves(); return; }
		if (page == TEXT) { renderText(); return; }
		if (langAsk >= 0) { renderLangAsk(); return; }
		if (page == BSHARE) { renderBshare(); return; }
		if (page == SERVERS) { renderServers(); return; }
		if (page == HOMESRV) { renderHome(); return; }
		if (inGroups) { renderGroups(); return; }
		SPal p = pal(light);
		const Item& cur = items[sel];
		int gb = groupStart(groupOf(sel)), ge = groupEnd(groupOf(sel));

		// ---- top: what the selected setting is ----
		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		box("hero", false, 18, 20, 604, 436);
		// the header (icon, section, name, value) kept tight so the help under it has ten lines (user feedback 2026-10-25: the
		// Shader row's was cut at seven)
		icon(cur.icon, 50, HEAD_ICON_Y, 3);
		text(cur.section, true, 17, 170, HEAD_SECTION_Y, p.muted, true, 1.4f);
		textFit(cur.label, true, 30, 170, HEAD_LABEL_Y, 420, p.ink, true);
		std::string value = cur.kind == Item::CHOICE || cur.kind == Item::BRIGHTNESS || cur.kind == Item::VOLUME ? cur.names[cur.at] : "";
		if (!value.empty()) textFit(value, true, 22, 170, HEAD_VALUE_Y, 420, p.accent, true);
		std::string help = helpOf(sel);
		if (cur.key == "scrape" && scraping())
		{
			wrapped("Fetching covers and title screens. The menu shows them as they come, and it carries on if you leave this screen.", 20, HELP_X, HELP_TOP, HELP_W, 4, p.muted);
			scrapeBar(50, 330, 540);
		}
		else if (cur.key == "hs_sync" && syncing())
		{
			wrapped("Syncing with " + (homeServer().empty() ? std::string("the server") : homeServer()) + ". It carries on if you leave this screen; the library shows the new games when it's done.", 20, HELP_X, HELP_TOP, HELP_W, 4, p.muted);
			syncBar(50, 330, 540);
		}
		else if (cur.key == "about" && !aboutFacts.empty())
		{
			// About's facts at a glance, a line each: the label, then its value aligned beside it
			float lh = std::min(24.0f, (HELP_BOTTOM - HELP_TOP) / (float)aboutFacts.size());
			float y = HELP_TOP;
			for (const auto& f : aboutFacts)
			{
				text(f.first, false, 15, HELP_X, y, p.muted);
				textFit(f.second, true, 15, HELP_X + 190, y, HELP_W - 190, p.ink, false);
				y += lh;
			}
		}
		else if (cur.kind == Item::CHOICE && cur.at < (int)cur.hints.size() && !cur.hints[cur.at].empty())
		{
			// the row in a sentence, then what the chosen option does, brighter (it changes as the option does)
			helpText(help, HELP_TOP, HINT_TOP - 12, p.muted);
			helpText(cur.hints[cur.at], HINT_TOP, HELP_BOTTOM, p.ink);
		}
		else helpText(help, HELP_TOP, HELP_BOTTOM, p.muted);
		be->endScreen();

		// ---- bottom: the list ----
		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		box("bubble", false, 18, 14, 604, 54);
		// the count only when the group has more rows than the five in view (it is the only sign of the others)
		float titleW = 564;
		if (ge - gb > ROWS)
		{
			char count[32];
			snprintf(count, sizeof count, "%02d / %02d", sel - gb + 1, ge - gb);
			float cw = text(count, true, 17, 0, 0, p.muted, false, 0, true);
			text(count, true, 17, 602 - cw, 31, p.muted);
			titleW = 602 - cw - 24 - 38;
		}
		// the title: a subpage's place, the sections above it muted (Nintendo DS > SuperDrastic > ...), each translated on
		// its own; the outer ones left out ("...") when the whole doesn't fit beside the count
		{
			std::vector<std::string> path = sectionPath(cur.section);
			for (auto& s : path) s = lang::active() ? lang::tr(s) : s;
			const std::string own = path.back();
			path.pop_back();
			auto join = [&](size_t from) { std::string r = from > 0 ? "... > " : ""; for (size_t i = from; i < path.size(); i++) r += path[i] + " > "; return r; };
			rawText = true;
			size_t from = 0;
			std::string head = join(from);
			float ow = text(own, true, 22, 0, 0, p.ink, false, 0, true);
			while (from < path.size() && text(head, true, 22, 0, 0, p.muted, false, 0, true) + ow > titleW) head = join(++from);
			if (from == path.size()) head.clear();	// (none of them fits: the page's own name alone)
			float hw = text(head, true, 22, 38, 28, p.muted);
			textFit(own, true, 22, 38 + hw, 28, titleW - hw, p.ink, false);
			rawText = false;
		}
		// the rows, the highlight and the scroll where their easing has them; rows clipped to the list's band, so one
		// scrolling in slides from under the header or the buttons
		advance();
		be->pushClip(0, X(76), X(640), X(ROWS * 64 + 4));
		int r0 = std::max(gb, (int)std::floor(aTop)), r1 = std::min(ge, (int)std::ceil(aTop) + ROWS);
		for (int i = r0; i < r1; i++) box("slot", false, 18, 82 + (i - aTop) * 64, 604, 56);
		box("pick", true, 18, 82 + (aPick - aTop) * 64, 604, 56);
		for (int i = r0; i < r1; i++)
		{
			const Item& it = items[i];
			bool on = std::fabs(i - aPick) < 0.5f;
			float y = 82 + (i - aTop) * 64;
			std::string v;
			bool nameValue = false;	// (the value is a network's or the DS's name: as it is)
			if (it.kind == Item::CHOICE || it.kind == Item::BRIGHTNESS || it.kind == Item::VOLUME) v = it.names[it.at];
			else if (it.kind == Item::ACTION) v = armed == i ? "Press A again" : "";
			else if (it.kind == Item::INFO && !it.mirror.empty())	// (a hotkeys page's L2 to R3: its Buttons row's job now)
			{
				if (const Item* b = itemByKey(it.mirror); b && b->at < (int)b->names.size()) v = b->names[b->at];
			}
			else if (it.kind == Item::INFO) v = it.key == "hk" && !it.names.empty() ? it.names[0] : "";	// (Hotkeys: what it does)
			// a page's row: Network the network it is on; Update the packages waiting on the card; the others nothing
			else if (it.kind == Item::PAGE && it.key == "art_systems")	// how many systems get artworks
			{
				int on = 0, all = 0;
				for (const Item& s : items) if (s.section == "Artwork systems") { all++; if (s.at == 0) on++; }
				v = on == all ? "All" : std::to_string(on) + " of " + std::to_string(all);
			}
			else if (it.kind == Item::PAGE && it.key == "nds_emus")	// the DS emulator in use
			{
				const Item* e = itemByKey("nds_emulator");
				if (e && e->at < (int)e->names.size()) v = e->names[e->at];
			}
			else if (it.kind == Item::PAGE && (it.key == "nds_emu_sd" || it.key == "nds_emu_bds"))	// the one in use
			{
				const Item* e = itemByKey("nds_emulator");
				bool bds = e && e->at < (int)e->values.size() && e->values[e->at] == "bananads";
				if (bds == (it.key == "nds_emu_bds")) v = "In use";
			}
			else if (it.kind == Item::PAGE && it.key == "network") { AsNamed named(*this, wstat.connected); v = wstat.connected ? fit(wstat.ssid, true, 19, 300) : (wifiOn() ? "Choose" : ""); nameValue = wstat.connected; }
			else if (it.kind == Item::PAGE && it.key == "bt_devices") v = btRow();
			else if (it.kind == Item::PAGE && (it.key == "update" || it.key == "sys_updates")) v = updatesWaiting(updatesDir, runDir, version);	// (and on its page's row)
			else if (it.kind == Item::PAGE && it.key == "share_account") v = fit(shareUser(), true, 19, 300);
			else if (it.kind == Item::PAGE && it.key == "igdb_account") v = account("igdb_client_id").empty() || account("igdb_client_secret").empty() ? "Not set" : "Set";
			else if (it.kind == Item::PAGE && it.key == "ds_name") { v = dsName().empty() ? "Not set" : dsName(); nameValue = v != "Not set"; }
			else if (it.kind == Item::PAGE && it.key == "ra_account") { AsNamed named(*this, !account("ra_user").empty()); v = account("ra_user").empty() ? "Not set" : fit(account("ra_user"), true, 19, 300); nameValue = !account("ra_user").empty(); }
			else if (it.kind == Item::PAGE && it.key == "scrape") v = scrapeShort();
			else if (it.kind == Item::PAGE && it.key == "sys_boxart") v = artShort();
			else if (it.kind == Item::PAGE && it.key == "homesync" && !hsStep && !homeServer().empty() && !hsSettleShort().empty()) v = hsSettleShort();	// (saves to settle: said a level up too)
			else if (it.kind == Item::PAGE && (it.key == "homesync" || it.key == "hs_server")) v = hsStep ? "Pairing" : homeServer().empty() ? "Not paired" : fit(homeServer(), true, 19, 300);
			else if (it.kind == Item::PAGE && it.key == "hs_saves") v = hsSettleShort();
			else if (it.kind == Item::PAGE && it.key == "hs_name") { homeServer(); v = nameJob.running() ? "Renaming" : fit(hsPairedName, true, 19, 300); }
			else if (it.kind == Item::PAGE && it.key == "hs_sync") v = syncShort();
			else if (it.kind == Item::PAGE && it.key == "hs_slot") v = slotShown == "autosave" ? "Autosave" : fit(slotShown, true, 19, 300);
			else if (it.kind == Item::PAGE && it.key == "hs_get") v = getWaiting > 0 ? std::to_string(getWaiting) + " waiting" : "";
			else if (const Subpage* s = it.kind == Item::PAGE ? subpageFrom(it.key) : nullptr; s && !s->summary.empty())	// one of its rows' value
			{
				if (const Item* r = itemByKey(s->summary); r && r->kind == Item::CHOICE && r->at < (int)r->names.size()) v = r->names[r->at];
			}
			// a theme with "switches": a switch or a slider in place of the value and its arrows (left and right as before)
			if (rnds::themeFiles.switches)
			{
				int sw = switchOf(it);
				bool level = (it.kind == Item::BRIGHTNESS || it.kind == Item::VOLUME) && it.names.size() > 1;
				if (sw >= 0)
				{
					textFit(it.label, true, 20, 38, y + 16, 586 - 52 - 16 - 38, on ? p.onPick : p.muted, on);
					drawSwitch(586 - 52, y + 13, sw == 1, on);
					continue;
				}
				if (level)
				{
					Color vc = on ? p.onPick : p.muted;
					float vw = text(v, true, 19, 0, 0, vc, false, 0, true);
					text(v, true, 19, 586 - vw, y + 17, vc);
					float tw = 150, tx = 586 - 58 - 14 - tw;
					textFit(it.label, true, 20, 38, y + 16, tx - 16 - 38, on ? p.onPick : p.muted, on);
					drawSlider(tx, y + 28, tw, (float)it.at / (it.names.size() - 1), on);
					continue;
				}
			}
			// the name on the left and the value on the right, each in its own box: a long one (a translation) ends in
			// "..." or, on the picked row, scrolls; the value gets up to 260 px, the name the rest
			// (no arrows on Language: A opens its list, nothing steps left or right)
			const bool arrows = !v.empty() && !(it.kind == Item::ACTION || it.kind == Item::PAGE || it.kind == Item::INFO) && it.key != "language";
			const float vmax = 260, vright = arrows ? 566 : 586;
			float vw;
			{ AsNamed named(*this, nameValue); vw = v.empty() ? 0 : std::min(vmax, text(v, true, 19, 0, 0, p.ink, false, 0, true)); }
			float vleft = vright - vw - (arrows ? 2 + std::round(13 / 2.0f + 1) + 10 : 0);
			textFit(it.label, true, 20, 38, y + 16, (v.empty() ? 590 : vleft - 16) - 38, on ? p.onPick : p.muted, on);
			if (v.empty()) continue;
			Color vc = on ? (armed == i ? p.onPickAccent : p.onPick) : p.muted;
			{ AsNamed named(*this, nameValue); textFit(v, true, 19, vright - vw, y + 17, vw, vc, on); }
			if (!arrows) continue;
			arrow(true, 576, y + 21, vc);
			arrow(false, 556 - vw - 2 - std::round(13 / 2.0f + 1), y + 21, vc);
		}
		be->popClip();
		float bw = faceWidth("B", "Back");
		face("B", "Back", 18, bw);
		std::string act = cur.kind == Item::ACTION ? (armed == sel ? "Confirm" : cur.label) : cur.kind == Item::INFO ? "" : cur.key == "scrape" ? (scraping() ? "" : "Start") : cur.key == "hs_sync" ? (syncing() ? "Stop" : "Start") : cur.key == "hs_server" ? (hsStep == 3 && hsKind == "romm" ? "Open" : hsStep ? "" : homeServer().empty() ? "Set up" : "Pair again") : cur.kind == Item::PAGE ? "Open" : "Change";
		if (!act.empty())
		{
			// (only B beside it: as wide as the bar leaves, so an action's name - "Reset RetroArch" - fits whole instead
			// of scrolling, cut at both ends; bug hunt 0.5.1.1 BUG-ui-2)
			float aw = faceWidth("A", act, 622 - (18 + bw + 8));
			face("A", act, 622 - aw, aw);
		}
		be->endScreen();
	}

	// ---- Wi-Fi: the networks around, and a keyboard for the password ----------------------------------------------
	bool Settings::wifiOn() const
	{
		return getConfValue(data + "/settings.conf", "wifi", getConfValue("/etc/banana/settings.conf", "wifi", "on")) != "off";
	}

	void Settings::openNetworks()
	{
		page = NETWORKS;
		nsel = ntop = 0;
		message.clear();
		wifiEnabled = wifiOn();
		if (!wifiEnabled) { nets.clear(); return; }
		startScan();
		pollStatus();
	}

	void Settings::startScan()
	{
		if (scanJob.running()) return;
		scanning = true;
		scanJob.start(wifiTool + " scan", sync);
		nextScan = now + 15000;		// again while the page is open: the list follows the handheld around
	}

	void Settings::pollStatus()
	{
		if (!statusJob.running()) statusJob.start(wifiTool + " status", sync);
		nextStatus = now + 1500;
	}

	// selected: the network the cursor is on, when the list has just been replaced (a new scan's)
	void Settings::markNetworks(const std::string* selected)
	{
		std::string selName = selected ? *selected : nsel < (int)nets.size() ? nets[nsel].ssid : "";
		auto saved = wifi::savedNames(wifiConf);
		for (auto& n : nets)
		{
			n.saved = std::find(saved.begin(), saved.end(), n.ssid) != saved.end();
			n.current = wstat.connected && n.ssid == wstat.ssid;
		}
		std::stable_partition(nets.begin(), nets.end(), [](const wifi::Network& n) { return n.current; });	// the connected one first
		// the cursor stays on the network it was on
		for (int i = 0; i < (int)nets.size(); i++) if (nets[i].ssid == selName) nsel = i;
		nsel = std::max(0, std::min(nsel, (int)nets.size() - 1));
		if (nsel < ntop) ntop = nsel;
		if (nsel >= ntop + ROWS) ntop = nsel - ROWS + 1;
	}

	// the rows of the page in view that show the volume or a backlight: the hardware keys change those behind them (#362)
	bool Settings::levelsShowing() const
	{
		if (!mOpen || page != LIST || inGroups || sel < 0 || sel >= (int)items.size()) return false;
		for (const auto& it : items)
			if (it.section == items[sel].section && (it.kind == Item::VOLUME || it.kind == Item::BRIGHTNESS)) return true;
		return false;
	}

	std::string Settings::levelsLine() const
	{
		std::string r;
		for (const auto& it : items)
			if (it.kind == Item::VOLUME || it.kind == Item::BRIGHTNESS) r += (r.empty() ? "" : ", ") + it.label + " " + std::to_string(it.at);
		return r;
	}

	bool Settings::update(double t)
	{
		now = t;
		// (a sync waiting for Wi-Fi starts with Settings closed too, and so does the next run for Get games' picks: the
		// sync's line is followed whether or not Settings is open)
		bool waited = pollSyncWifi();
		waited |= pollSyncStatus(t, false);
		waited |= pollGetRestart();
		if (!mOpen) return false;
		bool levels = false;
		if (now >= nextLevels)
		{
			// the keys (bananad) move the volume and the backlights while this page is open: read them again each
			// second (two small files and one run of the volume script in the background, not every frame)
			nextLevels = now + 1000;
			if (levelsShowing())
			{
				for (auto& it : items)
					if (it.section == items[sel].section && (it.kind == Item::VOLUME || it.kind == Item::BRIGHTNESS))
					{
						int was = it.at;
						load(it);
						if (it.at != was) levels = true;
					}
			}
		}
		bool scrapeChanged = waited | pollScrape(t);
		scrapeChanged |= pollSync(t);
		scrapeChanged |= pollPickGames();
		// (the Device name row's rename: the new name read back, or why it wasn't, under the row)
		{
			std::string out;
			if (nameJob.take(out))
			{
				out = trim(out);
				hsPairedSig.clear();
				message = out == "ok" ? "" : "Not renamed: " + (out.compare(0, 6, "error ") == 0 ? out.substr(6) : out);
				fprintf(stderr, "home server: rename %s\n", out.c_str());
				scrapeChanged = true;
			}
		}
		// (Forget this server, done: the rows for no server)
		{
			std::string out;
			if (forgetJob.take(out))
			{
				hsStep = 0;
				hsRebuild();
				// (said as it went: the pairing still there, the card not written, isn't "Unpaired")
				const bool gone = out.find("forgotten") != std::string::npos;
				message = gone ? "Unpaired. The games and saves stay on the card. A on Server pairs it again."
					: "Couldn't unpair: the card didn't take the change. Try again.";
				fprintf(stderr, gone ? "home server: forgotten\n" : "home server: not forgotten\n");
				scrapeChanged = true;
			}
		}
		// (Get games' row: how many wait, looked at once a second while the Home server page is up, not at each draw,
		// nor on Settings' other pages)
		if (page == LIST && hsRowsFor == "romm" && sel >= 0 && sel < (int)items.size() && items[sel].section == "Home server" && t >= getWaitingAt)
		{
			getWaitingAt = t + 1000;
			int w = (int)readListFile(data + "/homesync-get.txt").size();
			if (w != getWaiting) { getWaiting = w; scrapeChanged = true; }
		}
		scrapeChanged |= pollSaves();
		bool changed0 = false;
		if (raCheck)
		{
			// (a reference of its own for the lock: the reset below can drop the last one, and the guard would unlock
			// freed memory)
			const auto check = raCheck;
			std::lock_guard<std::mutex> l(check->mu);
			if (raCheck->done)
			{
				const int kind = raCheck->kind;
				// (the setup's slide shows it itself: the pop-up would cover its header)
				if (!(wizard && page == SETUP))
					toast(kind == 1 ? "RetroAchievements" : "RetroAchievements login failed", raCheck->l2,
						kind == 1 ? 0x6ad07a : 0xff7a4a, kind == 1 ? 1 : 2, kind == 1 ? 5000 : 7000);
				else toastUntil = 0;
				message = kind == 1 || page == SETUP ? "" : raCheck->l2;
				raKind = kind; raLine = raCheck->l2;	// (the setup's RetroAchievements slide shows it)
				if (wizard && page == SETUP) wpick = 0;
				raCheck.reset();
				return true;
			}
		}
		if (page == THEMES && (thumbJob.running() || now < thumbPoll))
		{
			// a picture done since the last look: drawn now (the job's output is only its end)
			std::string out;
			thumbJob.take(out);
			if (thumbJob.running()) thumbPoll = now + 1000;
			return true;
		}
		// the setup's Wi-Fi slide: the network joined from it followed until it has an address, then tested
		if (page == SETUP && wizard)
		{
			if ((!joining.empty() || testAfterJoin) && now >= nextStatus) pollStatus();
			if (testAfterJoin && joining.empty() && wstat.connected && !wstat.ip.empty() && !testing) startTest();
			// connected already when the slide came (a saved network, the setup again): tested once by itself
			if (!slides.empty() && slides[wsel] == SL_WIFI && wstat.connected && tLink < 0 && !testing && !testAfterJoin && !autoTested)
			{
				autoTested = true;
				startTest();
				changed0 = true;
			}
			if (pollTest()) changed0 = true;
		}
		if (page == NETWORKS && wifiEnabled)
		{
			if (!joining.empty() && now >= nextStatus) pollStatus();
			if (joining.empty() && now >= nextScan) startScan();
		}
		bool changed = scrapeChanged || changed0 || levels;
		changed |= btUpdate();
		if (fm && updateFiles(t)) changed = true;	// (a job's progress, its end)
		if (bs && page == BSHARE && updateBshare(t)) changed = true;
		if (page == ACHIEVEMENTS && achLoader && achLoader->gen() != achSeen) changed = true;	// (the list, a badge)
		if (srv && updateServers(t)) changed = true;	// (also under the keyboard: a login answered; Files' row of the job)
		if (page == UPDATES && applying && now >= nextStatus2)
		{
			std::string before = ustatus;
			pollUpdate();
			changed |= ustatus != before;
		}
		if (page == UPDATES && downloading && now >= nextDl)
		{
			std::string before = dlLine;
			pollDownload();
			changed |= dlLine != before || !downloading;
		}
		changed |= checkDone();
		changed |= betaDone();
		std::string out;
		if (scanJob.take(out))
		{
			// (the cursor's network from the list as it was: taken after the new scan's list was in, it was whichever
			// network had that row now, and the next Y forgot, or A joined, another network than the one selected)
			std::string selName = nsel >= 0 && nsel < (int)nets.size() ? nets[nsel].ssid : "";
			nets = wifi::parseScan(out);
			scanning = false;
			scannedOnce = true;
			markNetworks(&selName);
			changed = true;
		}
		if (artJob.take(out))
		{
			// the search's names, or what the fetch said
			std::vector<std::string> names;
			std::istringstream in(out);
			std::string err;
			for (std::string ln; std::getline(in, ln);)
			{
				if (ln.compare(0, 5, "NAME\t") == 0) names.push_back(ln.substr(5));
				else if (ln.compare(0, 6, "ERROR ") == 0) err = ln.substr(6);
				else if (ln.compare(0, 2, "OK") == 0) err = "ok";
			}
			if (artMatching)
			{
				artMatching = false;
				if (err == "ok") { message.clear(); toast("Box art", artNames.empty() ? "" : artNames[asel], 0x6ad07a, 1, 4000); page = GAME; pgArtDone = true; }
				else message = err.empty() ? "The pictures didn't come: no connection?" : "Not fetched: " + err + ".";
			}
			else
			{
				artNames = names;
				message = !err.empty() ? (err == "no connection" ? "No connection: is Wi-Fi connected?" : err + ".") :
					names.empty() ? "Nothing in libretro's collection for \"" + artWords + "\". Fewer words, or another spelling (B, then A to type again)." : "";
			}
			changed = true;
		}
		if (volJob.take(out))
		{
			int pct = -1, v;
			if (sscanf(out.c_str(), "%d", &v) == 1) pct = v;
			if (volPending)
				for (auto& it : items)
					if (it.kind == Item::VOLUME) { it.at = pct < 0 ? 5 : std::min(10, std::max(0, (pct + 5) / 10)); changed = true; }
			volPending = false;
		}
		if (statusJob.take(out))
		{
			statusKnown = true;
			wifi::Status st = wifi::parseStatus(out);
			changed |= st.connected != wstat.connected || st.ssid != wstat.ssid || st.ip != wstat.ip;
			wstat = st;
			if (!joining.empty() && st.connected && st.ssid == joining && !st.ip.empty())
			{
				message = wizard && page == SETUP ? "" : "Connected to " + joining + " (" + st.ip + ").";
				joining.clear();
				changed = true;
			}
			markNetworks();
		}
		if (!joining.empty() && now - joinStart > 30000)
		{
			bool assoc = wstat.connected && wstat.ssid == joining;
			message = assoc ? "Joined " + joining + ", but it gave the handheld no address."
				: "Couldn't join " + joining + ". If the password was wrong, A on it types it again.";
			if (!assoc) failed = joining;	// the next A on it opens the keyboard, saved or not
			joining.clear();
			changed = true;
		}
		return changed;
	}

	int Settings::nextWake(double t) const
	{
		if (!mOpen) return -1;
		int w = pageWake(t);
		int lv = levelsShowing() ? std::max(0, (int)(nextLevels - t)) : -1;	// the volume and brightness rows read again
		if (lv >= 0 && (w < 0 || lv < w)) w = lv;
		if (mqWake >= 0 && (w < 0 || mqWake < w)) w = (int)std::ceil(mqWake);	// a marquee's next move
		// the account check's answer, and the pop-up going away
		int mine = raCheck ? 200 : toastUntil > t ? std::max(0, (int)(toastUntil - t) + 1) : -1;
		if (mine >= 0 && (w < 0 || mine < w)) w = mine;
		if (scraping() && (w < 0 || w > 500)) w = std::max(0, (int)(scrapeNext - t));	// the box art's progress
		int d = fm ? filesWake(t) : -1;	// a Files job's progress
		if (d >= 0 && (w < 0 || d < w)) w = d;
		int b = bshareWake(t);	// Bshare's request countdown, a send's progress
		if (b >= 0 && (w < 0 || b < w)) w = b;
		int v = serversWake(t);	// a server's answer, a download's progress
		if (v >= 0 && (w < 0 || v < w)) w = v;
		return w;
	}

	int Settings::pageWake(double t) const
	{
		// (Home server: a probe's or a pairing's answer, and the pairing screen's countdown)
		if (hsBusy() || (hsStep && hsJob.running())) return 100;
		if (hsStep == 3) return page == HOMESRV ? 250 : 500;
		if (scanJob.running() || statusJob.running() || artJob.running() || checkJob.running() || volJob.running() || betaJob.running()) return 100;
		if (btListJob.running() || btScanJob.running() || btActJob.running()) return 100;
		if (nameJob.running() || forgetJob.running() || hsStopGroup > 0) return 100;	// (a rename, a Forget, a pairing stopped and not gone yet)
		if (pickLoading || pickRefreshing) return 150;	// (Choose games: the server's list as it comes)
		if (syncWifiUntil > 0) return 250;	// (Sync now waiting for Wi-Fi to come back)
		// (a sync's progress, Get games' rows as games come, and the sync started again for a game asked for late)
		if (syncing() || (page == PICKGAMES && pickGet) || !pickAsked.empty()) return 1000;
		if (pickLoading) return 150;	// (Choose games: the server's list as it comes)
		if (page == ACHIEVEMENTS && achLoader && (achLoader->busy() || achLoader->fetchingBadges())) return 200;	// (the list, the badges as they come)
		if (page == THEMES && thumbJob.running()) return 250;	// (the pictures as they come)
		if (page == UPDATES && applying) return std::max(0, (int)(nextStatus2 - t));
		if (page == UPDATES && downloading) return std::max(0, (int)(nextDl - t));
		if (page == BLUETOOTH && btEnabled) return std::max(0, (int)(btNextList - t));
		if (testing) return 300;	// (the setup's Wi-Fi test: its lines as they come)
		if (page == SETUP && wizard && (!joining.empty() || testAfterJoin)) return std::max(0, (int)(nextStatus - t));
		if (page == SETUP && wizard && raCheck) return 250;	// (the dots going round)
		if (page != NETWORKS || !wifiEnabled) return -1;
		double due = joining.empty() ? nextScan : std::min(nextStatus, joinStart + 30001);
		return std::max(0, (int)(due - t));
	}

	void Settings::join(const wifi::Network& n, const std::string& password)
	{
		page = NETWORKS;
		// a saved network with no password typed: its block in wifi.conf as it is, moved first
		bool ok = n.secured && password.empty() ? wifi::prefer(wifiConf, n.ssid) : wifi::remember(wifiConf, n, password);
		if (!ok) { message = "Couldn't write banana/wifi.conf on the card."; return; }
		failed.clear();
		if (!wifiEnabled)
		{
			setConfValue(data + "/settings.conf", "wifi", "on");
			for (auto& it : items) if (it.key == "wifi") load(it);
			wifiEnabled = true;
		}
		spawn(wifiTool.c_str(), "restart");		// wpa_supplicant again, with the network first
		joining = n.ssid;
		joinStart = now;
		nextStatus = now + 2000;
		message = "Joining " + n.ssid + "...";
		markNetworks();
	}

	Settings::Result Settings::pressNetworks(Key k)
	{
		int n = (int)nets.size();
		switch (k)
		{
		case Key::UP: case Key::DOWN:
			if (!n) return NONE;
			nsel = (nsel + (k == Key::UP ? -1 : 1) + n) % n;
			if (nsel < ntop) ntop = nsel;
			if (nsel >= ntop + ROWS) ntop = nsel - ROWS + 1;
			return MOVED;
		// (A alone: RIGHT repeats while held, and held on Wi-Fi networks it opened this page and joined an open network)
		case Key::A:
		{
			if (!n || !joining.empty()) return NONE;
			const wifi::Network& net = nets[nsel];
			if (net.unsupported)
				message = net.ssid + " signs in a way the menu can't (a company network, or the old WEP): it can be written in banana/wifi.conf on a computer.";
			else if (net.current && wizard) { page = SETUP; message.clear(); startTest(); }	// (the setup: tested)
			else if (net.current)
				message = "Connected to " + net.ssid + (wstat.ip.empty() ? "." : " (" + wstat.ip + ").");
			else if (!net.secured && net.saved && wifi::savedWithPassword(wifiConf, net.ssid))
				// (only a network without a password by that name in reach: joining it would write an open network over
				// the saved password, and the handheld would join any network of that name from then on)
				message = net.ssid + " is saved with a password, and the one in reach has none: it may not be yours. Not joined; Y forgets the saved one first.";
			else if (!net.secured || (net.saved && net.ssid != failed))
			{
				join(net, "");	// open, or saved: no password to type
				if (wizard) { page = SETUP; message.clear(); }	// (the setup: back on its slide, which follows the join)
			}
			else
			{
				target = net;
				startEntry(ENTRY_WIFI, "Password for", net.ssid, NETWORKS);
			}
			return MOVED;
		}
		case Key::X:
			message.clear();
			if (!wifiEnabled)
			{
				setConfValue(data + "/settings.conf", "wifi", "on");
				for (auto& it : items) if (it.key == "wifi") load(it);
				wifiEnabled = true;
			}
			startScan();
			return MOVED;
		case Key::Y:
		{
			if (!n || !nets[nsel].saved) return NONE;
			std::string name = nets[nsel].ssid;
			if (wifi::forget(wifiConf, name))
			{
				message = name + " forgotten: its password is gone from banana/wifi.conf.";
				if (name == joining) joining.clear();
				spawn(wifiTool.c_str(), "restart");
				markNetworks();
			}
			return MOVED;
		}
		case Key::B: case Key::LEFT: page = wizard ? SETUP : LIST; message.clear(); return MOVED;
		case Key::START: if (wizard) { page = SETUP; return MOVED; } page = LIST; mOpen = false; return CLOSED;
		default: return NONE;
		}
	}

	// the keyboard: four rows of ten keys in three layers, and a row of wider keys
	static const char* KEYS[3][4] = {
		{ "1234567890", "qwertyuiop", "asdfghjkl;", "zxcvbnm,./" },
		{ "!@#$%^&*()", "QWERTYUIOP", "ASDFGHJKL:", "ZXCVBNM<>?" },
		{ "~`'\"-_=+\\|", "[]{}<>()!?", "@#$%^&*;:/", ",.?!@#&*-_" },
	};
	static const struct { const char* name; int c0, span; } FKEYS[] = {
		{ "Shift", 0, 2 }, { "#+=", 2, 2 }, { "Space", 4, 3 }, { "Del", 7, 1 }, { "Done", 8, 2 },
	};
	// a server's address (RomM's): the symbols' first two rows are keys that type a piece of an address, five a row,
	// each two keys wide (Grout's URL keyboard has the same: what takes longest to type on a handheld)
	static const char* URLKEYS[2][5] = {
		{ "https://", "http://", "romm.", ".com", ".net" },
		{ ".org", ".local", ".ts.net", ":", "/" },
	};
	// and under them the other characters an address can have, once each (the symbols' own last rows repeat a few, and
	// ":" and "/" are keys above)
	static const char* URLSYMS[2] = { "-_.~@#?&=%", "!$()*+,;[]" };
	static char keyChar(bool url, int layer, int row, int col) { return url && row >= 2 ? URLSYMS[row - 2][col] : KEYS[layer][row][col]; }
	static int fkeyAt(int col)
	{
		for (int i = 0; i < 5; i++) if (col >= FKEYS[i].c0 && col < FKEYS[i].c0 + FKEYS[i].span) return i;
		return 0;
	}
	// the bottom panel: the text being typed in a field at the top, the keys under it, the button chips at the bottom
	static const float KX = 18, KPITCH = 60.4f, KY = 80, KROW = 66, KH = 58;

	bool Settings::urlKeys() const { return entry == ENTRY_HS_URL && layer == 2; }

	Settings::Result Settings::keyboardKey(int row, int col)
	{
		if (row < 2 && urlKeys())
		{
			std::string k = URLKEYS[row][col / 2];
			// (https:// or http:// replaces one typed before it: the protocol is said once)
			if (k.back() == '/' && k.size() > 1)
			{
				size_t at = pw.find("://");
				if (at != std::string::npos) pw = pw.substr(at + 3);
				pw = k + pw;
			}
			else pw += k;
			if (pw.size() > entryMax) pw.resize(entryMax);
			message.clear();
			return MOVED;
		}
		if (row < 4)
		{
			if (pw.size() < entryMax) pw += keyChar(urlKeys(), layer, row, col);
			message.clear();
			return MOVED;
		}
		switch (fkeyAt(col))
		{
		case 0: layer = layer == 1 ? 0 : 1; break;
		case 1: layer = layer == 2 ? 0 : 2; break;
		case 2: if (pw.size() < entryMax) pw += ' '; break;
		case 3: popChar(pw); break;
		case 4: return finishEntry();
		}
		message.clear();
		return MOVED;
	}

	// the last character off a text, a whole UTF-8 sequence (a scraped title's é is two bytes: one alone left the rest
	// as invalid text in game-titles.tsv and the menu)
	void Settings::popChar(std::string& t)
	{
		while (!t.empty() && ((unsigned char)t.back() & 0xC0) == 0x80) t.pop_back();
		if (!t.empty()) t.pop_back();
	}

	Settings::Result Settings::pressKeyboard(Key k)
	{
		int d = k == Key::LEFT || k == Key::UP ? -1 : 1;
		switch (k)
		{
		case Key::LEFT: case Key::RIGHT:
			if (krow == 4) kcol = FKEYS[(fkeyAt(kcol) + d + 5) % 5].c0;
			else if (krow < 2 && urlKeys()) kcol = (kcol / 2 + d + 5) % 5 * 2;
			else kcol = (kcol + d + 10) % 10;
			return MOVED;
		case Key::UP: case Key::DOWN:
			krow = (krow + d + 5) % 5;
			return MOVED;
		case Key::A: return keyboardKey(krow, kcol);
		case Key::B:
			if (pw.empty() && entry == ENTRY_SEARCH) { close(); return CLOSED; }
			if (pw.empty()) { page = entryBack; message.clear(); return MOVED; }
			popChar(pw);
			return MOVED;
		case Key::X: layer = layer == 1 ? 0 : 1; return MOVED;
		case Key::L: layer = layer == 2 ? 0 : 2; return MOVED;	// the symbols
		case Key::Y: if (pw.size() < entryMax) pw += ' '; return MOVED;
		case Key::START: return keyboardKey(4, FKEYS[4].c0);
		case Key::SELECT:
			// Files' names and its servers' fields: back with nothing changed (B takes a character off, and Rename starts with
			// the whole name)
			if (entry != ENTRY_FOLDER && entry != ENTRY_RENAME && entry != ENTRY_SERVER) return NONE;
			pw.clear();
			page = entryBack;
			message.clear();
			return MOVED;
		default: return NONE;
		}
	}

	Settings::Result Settings::touchNetworks(float cx, float cy)
	{
		if (downY >= 418 && downY <= 466)
		{
			if (downX < 320) return pressNetworks(Key::B);
			return pressNetworks(Key::A);
		}
		for (int r = 0; r < ROWS && ntop + r < (int)nets.size(); r++)
		{
			float ry = 82 + r * 64;
			if (downY < ry || downY > ry + 56) continue;
			if (ntop + r != nsel) { nsel = ntop + r; return MOVED; }
			return pressNetworks(Key::A);
		}
		if (std::fabs(cy - downY) > 40 && !nets.empty())
		{
			int n = (int)nets.size();
			ntop = std::max(0, std::min(n - ROWS, ntop + (cy < downY ? ROWS : -ROWS)));
			nsel = std::max(ntop, std::min(nsel, ntop + ROWS - 1));
			return MOVED;
		}
		return NONE;
	}

	Settings::Result Settings::touchKeyboard(float cx, float cy)
	{
		(void)cx; (void)cy;
		if (downY >= 418 && downY <= 466) return pressKeyboard(chipAt(keyboardChips(), downX));
		int row = (int)std::floor((downY - KY) / KROW);
		if (row < 0 || row > 4 || downY - KY - row * KROW > KH) return NONE;
		int col = (int)std::floor((downX - KX) / KPITCH);
		if (col < 0 || col > 9) return NONE;
		krow = row;
		kcol = row == 4 ? FKEYS[fkeyAt(col)].c0 : row < 2 && urlKeys() ? col / 2 * 2 : col;
		return keyboardKey(row, col);
	}

	// ---- Wi-Fi: drawing --------------------------------------------------------------------------------------------
	std::string Settings::fit(const std::string& t, bool medium, float size, float width, bool upper, float ls)
	{
		if (text(t, medium, size, 0, 0, Color(), upper, ls, true) <= width) return t;
		// cut the text as it is shown: the translation's, not the English (a cut English line has no translation)
		// the longest start that fits with "..." after it, by halving (the width grows with the length), on the layout
		// alone: measured with text() a character at a time, each cut was a texture in the cache, dozens for a long name
		rnds::TextStyle st;
		st.font = medium ? M : R; st.size = size; st.upper = upper; st.letterSpacing = ls;
		if (!st.font) return "...";
		rnds::Verbatim vb(rawText);
		std::u32string u = rnds::utf8to32(lang::active() && !rawText ? lang::tr(t) : t);
		size_t fits = 0, over = u.size();	// (the first fits characters fit, the first over don't)
		while (over - fits > 1)
		{
			size_t mid = (fits + over) / 2;
			if (rnds::layoutLine(u.substr(0, mid) + U"...", st).width <= width) fits = mid;
			else over = mid;
		}
		return toUtf8(u.substr(0, fits)) + "...";
	}

	// the keyboard's field: the end of a long text (where the typing is), "..." and the longest end that fits, found as
	// fit() finds its start (a character dropped and measured at a time, a 255-character name in Files' Rename was
	// hundreds of layouts and cache entries every frame); the last character at least
	std::string Settings::fitEnd(const std::string& t, bool medium, float size, float width, bool upper, float ls)
	{
		if (text(t, medium, size, 0, 0, Color(), upper, ls, true) <= width) return t;
		rnds::Verbatim vb(rawText);
		rnds::TextStyle st;
		st.font = medium ? M : R; st.size = size; st.upper = upper; st.letterSpacing = ls;
		std::u32string u = rnds::utf8to32(t);
		if (!st.font || u.size() < 2) return t;
		size_t fits = 1, over = u.size();	// (the last fits characters fit, or the one; the last over don't)
		while (over - fits > 1)
		{
			size_t mid = (fits + over) / 2;
			if (rnds::layoutLine(U"..." + u.substr(u.size() - mid), st).width <= width) fits = mid;
			else over = mid;
		}
		return "..." + toUtf8(u.substr(u.size() - fits));
	}

	// signal: three steps, the lit ones in ink
	void Settings::bars(int n, float x, float y, const Color& on, const Color& off)
	{
		for (int i = 0; i < 3; i++)
		{
			float h = 8 + 6 * i, bx = x + i * 9;
			be->fill(std::round(X(bx)), std::round(X(y - h)), std::round(X(6)), std::round(X(h)), i < n ? on : off);
		}
	}

	// a padlock on a 2 px grid
	void Settings::lock(float x, float y, const Color& c)
	{
		auto r = [&](float rx, float ry, float rw, float rh) { be->fill(std::round(X(x + rx)), std::round(X(y + ry)), std::round(X(rw)), std::round(X(rh)), c); };
		r(3, 0, 6, 2);
		r(1, 2, 2, 6);
		r(9, 2, 2, 6);
		r(0, 8, 12, 10);
	}

	void Settings::renderNetworks()
	{
		SPal p = pal(light);
		const wifi::Network* cur = nsel < (int)nets.size() ? &nets[nsel] : nullptr;
		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		box("hero", false, 18, 20, 604, 436);
		icon("phone", 50, 56, 3);
		text("Network", true, 17, 170, 62, p.muted, true, 1.4f);
		text("Wi-Fi networks", true, 30, 170, 88, p.ink);
		std::string st = !wifiEnabled ? "Wi-Fi is off" : !joining.empty() ? "Joining " + joining
			: wstat.connected ? "Connected to " + wstat.ssid : "Not connected";
		text(fit(st, true, 22, 420), true, 22, 170, 130, p.accent);
		std::string help = message;
		if (help.empty())
			help = !wifiEnabled ? "Wi-Fi is switched off. X switches it on and searches."
				: "A joins the network chosen, with its password typed on the keyboard (or by touch). X searches again, Y forgets a saved network. Passwords are kept in banana/wifi.conf on the card.";
		wrapped(help, 20, 50, 196, 540, 7, p.muted);
		be->endScreen();

		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		box("bubble", false, 18, 14, 604, 54);
		text("Networks", true, 22, 38, 28, p.ink);
		std::string count = scanning && nets.empty() ? "Searching..." : std::to_string(nets.size()) + (nets.size() == 1 ? " network" : " networks");
		float cw = text(count, true, 17, 0, 0, p.muted, false, 0, true);
		text(count, true, 17, 602 - cw, 31, p.muted);
		Color dim(p.muted.r, p.muted.g, p.muted.b, 0.35f), dimOn(0.09f, 0.09f, 0.11f, 0.3f);
		for (int r = 0; r < ROWS && ntop + r < (int)nets.size(); r++)
		{
			const wifi::Network& n = nets[ntop + r];
			bool on = ntop + r == nsel;
			float y = 82 + r * 64;
			box(on ? "pick" : "slot", on, 18, y, 604, 56);
			Color c = on ? p.onPick : p.muted;
			float right = 572;
			bars(n.bars(), right, y + 40, c, on ? dimOn : dim);
			right -= 10;
			if (n.secured || n.unsupported) { right -= 12; lock(right, y + 19, c); right -= 12; }
			std::string tag = n.current ? "Connected" : n.ssid == joining ? "Joining" : n.saved ? "Saved" : "";
			if (!tag.empty())
			{
				float tw = text(tag, true, 17, 0, 0, c, false, 0, true);
				right -= tw;
				text(tag, true, 17, right, y + 18, n.current ? (on ? p.onPickAccent : p.accent) : c);
				right -= 14;
			}
			{ AsNamed named(*this); text(fit(n.ssid, true, 20, right - 38), true, 20, 38, y + 16, c); }
		}
		if (nets.empty() && wifiEnabled && !scanning && scannedOnce) text("No networks found. X searches again.", true, 20, 38, 98, p.muted);
		float bw = faceWidth("B", "Back");
		face("B", "Back", 18, bw);
		std::string act = !cur || cur->current || cur->unsupported || !joining.empty() ? "" : cur->secured && (!cur->saved || cur->ssid == failed) ? "Password" : "Join";
		if (!act.empty())
		{
			float aw = faceWidth("A", act);
			face("A", act, 622 - aw, aw);
		}
		be->endScreen();
	}

	// ---- Bluetooth: the devices, pairing and connecting (the bluetooth script) -------------------------------------
	bool Settings::btOn() const
	{
		return getConfValue(data + "/settings.conf", "bluetooth", getConfValue("/etc/banana/settings.conf", "bluetooth", "off")) == "on";
	}

	// switched on from the devices page (X): kept as the Bluetooth row's would be (the scan's command brings it up)
	void Settings::btSetOn(bool on)
	{
		setConfValue(data + "/settings.conf", "bluetooth", on ? "on" : "off");
		for (auto& it : items) if (it.key == "bluetooth") load(it);
		btEnabled = on;
	}

	std::string Settings::btRow() const
	{
		std::string names;
		for (auto& d : btDevs) if (d.connected) names += (names.empty() ? "" : ", ") + d.name;
		if (!names.empty()) return names;
		return btEnabled ? "Choose" : "";
	}

	void Settings::openBluetooth()
	{
		page = BLUETOOTH;
		bsel = btop = 0;
		message.clear();
		btEnabled = btOn();
		if (!btEnabled) { btDevs.clear(); return; }
		btScan();	// the paired ones and the ones around, as the Wi-Fi page searches at once
	}

	void Settings::btScan()
	{
		if (btScanJob.running()) return;
		btScanning = true;
		// (up first: switched on a moment ago, bluetoothd may not be running yet; up waits for it, or does nothing)
		btScanJob.start(btTool + " up >/dev/null 2>&1; " + btTool + " scan", sync);
		btNextList = now + 3000;
	}

	void Settings::btAct(const char* verb, const bt::Device& d)
	{
		if (btActJob.running()) return;
		btBusy = d.mac;
		btBusyName = d.name;
		btVerb = verb;
		const std::string v = verb;
		message = v == "pair" ? "Pairing with " + d.name + "..." : v == "connect" ? "Connecting to " + d.name + "..."
			: v == "disconnect" ? "Disconnecting " + d.name + "..." : "Forgetting " + d.name + "...";
		btActJob.start(btTool + " " + v + " " + d.mac, sync);	// (the address checked by the parser: no quoting needed)
	}

	bool Settings::btUpdate()
	{
		bool changed = false;
		std::string out;
		// the cursor stays on the device it was on
		auto take = [&](const std::string& o) {
			std::string selMac = bsel < (int)btDevs.size() ? btDevs[bsel].mac : "";
			btDevs = bt::parseDevices(o);
			for (int i = 0; i < (int)btDevs.size(); i++) if (btDevs[i].mac == selMac) bsel = i;
			bsel = std::max(0, std::min(bsel, (int)btDevs.size() - 1));
			if (bsel < btop) btop = bsel;
			if (bsel >= btop + ROWS) btop = bsel - ROWS + 1;
			btop = std::max(0, std::min(btop, std::max(0, (int)btDevs.size() - ROWS)));
			changed = true;
		};
		if (btScanJob.take(out))
		{
			std::string why;
			if (!bt::parseResult(out, why) && !why.empty()) message = "Bluetooth didn't come on: " + why + ".";
			else take(out);
			btScanning = false;
			btScanned = true;
			changed = true;
		}
		if (btListJob.take(out) && btEnabled) take(out);
		if (btActJob.take(out))
		{
			std::string why;
			bool ok = bt::parseResult(out, why);
			const std::string& n = btBusyName;
			const std::string tail = why.empty() ? "." : ": " + why + ".";
			if (btVerb == "pair")
				message = ok ? "Paired with " + n + "."
					: "Couldn't pair with " + n + tail + " Put it in pairing mode again (its manual says how), then A.";
			else if (btVerb == "connect")
				message = ok ? "Connected to " + n + "." : "Couldn't connect to " + n + tail + " Is it on and near the handheld?";
			else if (btVerb == "disconnect") message = ok ? n + " disconnected." : "Couldn't disconnect " + n + tail;
			else message = ok ? n + " forgotten: pair with it again to use it." : "Couldn't forget " + n + tail;
			btBusy.clear();
			if (!btListJob.running()) btListJob.start(btTool + " devices", sync);	// connected, paired, gone: the list again
			btNextList = now + 3000;
			changed = true;
		}
		// the page open: the list again every 3 s (a controller calling back, headphones switched off)
		if (page == BLUETOOTH && btEnabled && now >= btNextList && !btListJob.running() && !btScanJob.running() && !btActJob.running())
		{
			btListJob.start(btTool + " devices", sync);
			btNextList = now + 3000;
		}
		return changed;
	}

	Settings::Result Settings::pressBluetooth(Key k)
	{
		int n = (int)btDevs.size();
		switch (k)
		{
		case Key::UP: case Key::DOWN:
			if (!n) return NONE;
			bsel = (bsel + (k == Key::UP ? -1 : 1) + n) % n;
			if (bsel < btop) btop = bsel;
			if (bsel >= btop + ROWS) btop = bsel - ROWS + 1;
			return MOVED;
		case Key::A: case Key::RIGHT:
		{
			if (!n || !btBusy.empty() || !btEnabled) return NONE;
			const bt::Device& d = btDevs[bsel];
			btAct(!d.paired ? "pair" : d.connected ? "disconnect" : "connect", d);
			return MOVED;
		}
		case Key::X:
			message.clear();
			if (!btEnabled) btSetOn(true);
			btScan();
			return MOVED;
		case Key::Y:
			if (!n || !btBusy.empty() || !btDevs[bsel].paired) return NONE;
			btAct("forget", btDevs[bsel]);
			return MOVED;
		case Key::B: case Key::LEFT: page = LIST; message.clear(); return MOVED;
		case Key::START: page = LIST; mOpen = false; return CLOSED;
		default: return NONE;
		}
	}

	Settings::Result Settings::touchBluetooth(float cx, float cy)
	{
		if (downY >= 418 && downY <= 466) return pressBluetooth(downX < 320 ? Key::B : Key::A);
		for (int r = 0; r < ROWS && btop + r < (int)btDevs.size(); r++)
		{
			float ry = 82 + r * 64;
			if (downY < ry || downY > ry + 56) continue;
			if (btop + r != bsel) { bsel = btop + r; return MOVED; }
			return pressBluetooth(Key::A);
		}
		if (std::fabs(cy - downY) > 40 && !btDevs.empty())
		{
			int n = (int)btDevs.size();
			btop = std::max(0, std::min(n - ROWS, btop + (cy < downY ? ROWS : -ROWS)));
			bsel = std::max(btop, std::min(bsel, btop + ROWS - 1));
			return MOVED;
		}
		return NONE;
	}

	void Settings::renderBluetooth()
	{
		SPal p = pal(light);
		const bt::Device* cur = bsel < (int)btDevs.size() ? &btDevs[bsel] : nullptr;
		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		box("hero", false, 18, 20, 604, 436);
		icon("phone", 50, 56, 3);
		text("Network", true, 17, 170, 62, p.muted, true, 1.4f);
		text("Bluetooth devices", true, 30, 170, 88, p.ink);
		std::string connected;
		for (auto& d : btDevs) if (d.connected) { connected = d.name; break; }
		std::string st = !btEnabled ? "Bluetooth is off"
			: !btBusy.empty() ? (btVerb == "pair" ? "Pairing with " : btVerb == "connect" ? "Connecting to " : btVerb == "disconnect" ? "Disconnecting " : "Forgetting ") + btBusyName
			: !connected.empty() ? "Connected to " + connected : "Nothing connected";
		text(fit(st, true, 22, 420), true, 22, 170, 130, p.accent);
		std::string help = message;
		if (help.empty())
			help = !btEnabled ? "Bluetooth is switched off. X switches it on and searches."
				: "A pairs with the device chosen (put it in pairing mode first), connects a paired one, or disconnects it. X searches again, Y forgets a paired device. Headphones play the sound while they are connected; controllers work in the games.";
		wrapped(help, 20, 50, 196, 540, 7, p.muted);
		be->endScreen();

		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		box("bubble", false, 18, 14, 604, 54);
		text("Devices", true, 22, 38, 28, p.ink);
		std::string count = btScanning ? "Searching..." : std::to_string(btDevs.size()) + (btDevs.size() == 1 ? " device" : " devices");
		float cw = text(count, true, 17, 0, 0, p.muted, false, 0, true);
		text(count, true, 17, 602 - cw, 31, p.muted);
		for (int r = 0; r < ROWS && btop + r < (int)btDevs.size(); r++)
		{
			const bt::Device& d = btDevs[btop + r];
			bool on = btop + r == bsel;
			float y = 82 + r * 64;
			box(on ? "pick" : "slot", on, 18, y, 604, 56);
			Color c = on ? p.onPick : p.muted;
			float right = 586;
			std::string tag = d.mac == btBusy ? "..." : d.connected ? "Connected" : d.paired ? "Paired" : "";
			std::string kind = bt::kindName(d.kind);
			if (!kind.empty()) tag = tag.empty() ? kind : lang::tr(kind) + "  " + lang::tr(tag);	// (each translated: the joined line has none)
			if (!tag.empty())
			{
				float tw = text(tag, true, 17, 0, 0, c, false, 0, true);
				right -= tw;
				text(tag, true, 17, right, y + 18, d.connected ? (on ? p.onPickAccent : p.accent) : c);
				right -= 14;
			}
			{ AsNamed named(*this); text(fit(d.name, true, 20, right - 38), true, 20, 38, y + 16, c); }
		}
		if (btDevs.empty() && btEnabled && !btScanning && btScanned) text("No devices found. X searches again.", true, 20, 38, 98, p.muted);
		float bw = faceWidth("B", "Back");
		face("B", "Back", 18, bw);
		std::string act = !cur || !btBusy.empty() || !btEnabled ? "" : !cur->paired ? "Pair" : cur->connected ? "Disconnect" : "Connect";
		if (!act.empty())
		{
			float aw = faceWidth("A", act);
			face("A", act, 622 - aw, aw);
		}
		be->endScreen();
	}

	void Settings::renderKeyboard()
	{
		SPal p = pal(light);
		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		box("hero", false, 18, 20, 604, 436);
		icon(entry == ENTRY_SEARCH ? "search" : entry == ENTRY_FOLDER || entry == ENTRY_RENAME || entry == ENTRY_SERVER ? "files" : entry == ENTRY_BSHARE_PIN || entry == ENTRY_BSHARE_MYPIN ? "bshare" : "phone", 50, 56, 3);
		text(entryTitle, true, 17, 170, 62, p.muted, true, 1.4f);
		text(fit(entrySub, true, 30, 420), true, 30, 170, 88, p.ink);
		box("slot", true, 50, 150, 540, 56);
		// the end of the password when it is longer than the field
		float w = 0;
		if (!pw.empty())	// (what was typed, as it is)
		{
			AsNamed named(*this);
			std::string shown = fitEnd(pw, true, 22, 480);
			w = text(shown, true, 22, 0, 0, p.ink, false, 0, true);
			text(shown, true, 22, 70, 165, p.ink);
		}
		be->fill(std::round(X(72 + w)), std::round(X(166)), std::round(X(10)), std::round(X(24)), p.accent);	// the cursor
		std::string n = std::to_string(pw.size()) + (pw.size() == 1 ? " character" : " characters");
		if (entry == ENTRY_SEARCH && searchCount)
		{
			int m = pw.empty() ? -1 : searchCount(pw);
			n = m < 0 ? "Every system's games" : m == 0 ? "No games match" : std::to_string(m) + (m == 1 ? " game matches" : " games match");
		}
		text(n, true, 17, 50, 216, p.muted);
		std::string help = !message.empty() ? message
			: !entryHelp.empty() ? entryHelp
			: entry == ENTRY_SEARCH ? "A types the key, B deletes, X capitals, Y a space, START searches: the games found open as a shelf of their own, first on the shelf. Part of a name is enough; an empty search takes the shelf away."
			: entry == ENTRY_WIFI ? "A types the key, B deletes, X capitals, L symbols, Y a space, START joins. Or tap the keys. The password is kept in banana/wifi.conf on the card."
			: entry == ENTRY_HS_ADDR ? "Romhost's address: its name or IP, and :port when it isn't 8092. A types the key, B deletes, L symbols (the dot and colon), START when it is typed."
			: entry == ENTRY_HS_URL ? "As in a browser: romm.example.com, 192.168.1.20, or a full URL. L: symbols, and keys for https://, .com and the like. START when it is typed."
			: entry == ENTRY_HS_PORT ? "Only if RomM isn't on the usual port (443 for HTTPS, 80 for HTTP); empty for the usual. START when it is typed."
			: entry == ENTRY_HS_NAME ? "A types the key, B deletes, X capitals, L symbols, Y a space, START renames it in RomM."
			: entry == ENTRY_HS_SLOT ? "A slot of your own naming: letters, digits, spaces, - and _. Only devices set to the same slot share a game's save; Grout and RomM's page use Autosave. Empty for Autosave. START when it is typed."
			: entry == ENTRY_BETA_PASS ? "The beta testers' password for BananaOS's test builds. A types the key, B deletes, X capitals, L symbols, Y a space, START checks it with bananaos-cfw.dev. It is kept on the card for the updater only."
			: entry == ENTRY_HS_CODE && hsKind == "romm" ? "In RomM: Settings > Client API Tokens > Pair device shows a code like ABCD-1234, good for 60 seconds. A client token (rmm_...) works too. START when it is typed."
			: entry == ENTRY_HS_CODE ? "The code Homeport shows under ROMs > Pair a device. START when it is typed."
			: entry == ENTRY_DS_NAME ? "A types the key, B deletes, X capitals, L symbols, Y a space, START when it is typed. Kept in both emulators' settings (DraStic's drastic.cfg, BananaDS's bananads.conf)."
			: entry == ENTRY_GAME_NAME || entry == ENTRY_GAME_SORT ? "A types the key, B deletes, X capitals, L symbols, Y a space, START when it is typed. Kept in banana/game-titles.tsv on the card."
			: entry == ENTRY_ART_SEARCH ? "A types the key, B deletes, X capitals, L symbols, Y a space, START looks. A few words of the name are enough: the closest names come first."
			: entry == ENTRY_GET_SEARCH ? "A types the key, B deletes, X capitals, L symbols, Y a space, START searches the server's games: part of a title or a file name is enough. Nothing typed: every game again."
			: "A types the key, B deletes, X capitals, L symbols, Y a space, START when it is typed. Or tap the keys. Accounts are kept in banana/accounts.conf on the card.";
		wrapped(help, 20, 50, 252, 540, 6, message.empty() ? p.muted : p.accent);
		be->endScreen();

		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		// the text being typed, here too, so the keys and what they make are seen together
		box("slot", true, 18, 12, 604, 56);
		{
			// at the right: the length of a password; for a search the games it finds (a bare number there read as a
			// match count)
			std::string n = std::to_string(pw.size());
			if (entry == ENTRY_SEARCH && searchCount)
			{
				int m = pw.empty() ? -1 : searchCount(pw);
				n = m < 0 ? "" : m == 0 ? "No games" : std::to_string(m) + (m == 1 ? " game" : " games");
			}
			float nw = text(n, true, 17, 0, 0, p.muted, false, 0, true);
			const float room = std::min(500.f, 600 - nw - 16 - 40);	// the text stops short of it
			float tw = 0;
			// (empty: the hint after the cursor, which is drawn at 40..50 and hid its first letter: "0 characters at most")
			if (pw.empty()) text(entrySub.empty() ? "Type here" : entrySub, true, 22, 58, 28, p.muted);
			else
			{
				AsNamed named(*this);	// (what was typed, as it is)
				std::string t = fitEnd(pw, true, 24, room);
				tw = text(t, true, 24, 0, 0, p.ink, false, 0, true);
				text(t, true, 24, 38, 27, p.ink);
			}
			be->fill(std::round(X(40 + tw)), std::round(X(26)), std::round(X(10)), std::round(X(28)), p.accent);	// the cursor
			text(n, true, 17, 600 - nw, 31, p.muted);
		}
		// the keys: the selected one in the menu's yellow, the others light on dark
		for (int r = 0; r < 4; r++)
			for (int c = 0; c < 10; c++)
			{
				if (r < 2 && urlKeys())
				{
					// (an address's pieces: one key over two columns)
					if (c % 2) continue;
					float x = KX + c * KPITCH, y = KY + r * KROW, kw = 2 * KPITCH - 6;
					bool on = r == krow && c / 2 == kcol / 2;
					box(on ? "pick" : "slot", on, x, y, kw, KH);
					std::string k = URLKEYS[r][c / 2];
					rawText = true;
					float tw = text(k, true, 21, 0, 0, p.ink, false, 0, true);
					text(k, true, 21, x + std::round((kw - tw) / 2), y + 17, on ? p.onPick : p.ink);
					rawText = false;
					continue;
				}
				float x = KX + c * KPITCH, y = KY + r * KROW;
				bool on = r == krow && c == kcol;
				box(on ? "pick" : "slot", on, x, y, KPITCH - 6, KH);
				std::string k(1, keyChar(urlKeys(), layer, r, c));
				float tw = text(k, true, 28, 0, 0, p.ink, false, 0, true);
				text(k, true, 28, x + std::round((KPITCH - 6 - tw) / 2), y + 13, on ? p.onPick : p.ink);
			}
		int fsel = krow == 4 ? fkeyAt(kcol) : -1;
		for (int i = 0; i < 5; i++)
		{
			float x = KX + FKEYS[i].c0 * KPITCH, y = KY + 4 * KROW, kw = FKEYS[i].span * KPITCH - 6;
			bool on = i == fsel;
			box(on ? "pick" : "slot", on, x, y, kw, KH);
			std::string k = i == 1 && layer == 2 ? "abc" : i == 0 && layer == 1 ? "SHIFT" : FKEYS[i].name;
			if (i == 4) k = entry == ENTRY_WIFI ? "Join" : "Done";
			bool lit = (i == 0 && layer == 1) || (i == 1 && layer == 2);
			float tw = text(k, true, 21, 0, 0, p.ink, false, 0, true);
			text(k, true, 21, x + std::round((kw - tw) / 2), y + 17, on ? p.onPick : lit ? p.accent : p.ink);
		}
		drawChips(keyboardChips());
		be->endScreen();
	}

	// the buttons that work anywhere on the keyboard (a tap on one presses it)
	std::vector<Settings::Chip> Settings::keyboardChips()
	{
		std::vector<Chip> cs = { { Key::B, "B", pw.empty() ? "Back" : "Delete" }, { Key::X, "X", "Shift" } };
		// Files' names: SELECT leaves it as it was, in Y Space's place (five chips don't fit the 640 px row; Y still types
		// a space, as the Space key and the help say)
		if (entry == ENTRY_FOLDER || entry == ENTRY_RENAME) cs.push_back({ Key::SELECT, "SELECT", "Cancel" });
		// a server's address: L's keys that type a piece of an address, named where the buttons are, since only the help
		// said where they were, in Y Space's place (an address has no spaces)
		else if (entry == ENTRY_HS_URL) cs.push_back({ Key::L, "L", layer == 2 ? "abc" : ".com, https://" });
		else cs.push_back({ Key::Y, "Y", "Space" });
		cs.push_back({ Key::START, "START", entry == ENTRY_WIFI ? "Join" : "Done", true });
		return cs;
	}

	// ---- updates: the packages on the card, one applied by the update script ---------------------------------------
	void Settings::openUpdates()
	{
		page = UPDATES;
		usel = 0; utop = 0; armed = -1;
		message.clear();
		ustatus.clear();
		applying = false; updated = false; installView = false;
		{ const char* tv = getenv("BANANA_VERSION"); version = tv ? tv : readLine("/etc/banana/version"); }
		slot = readLine(runDir + "/slot");
		{ const char* tb = getenv("BANANA_BOARD"); board = tb ? tb : readLine("/etc/banana/board"); }
		listPkgs();
		readOnline();
		downloading = false;
		pollDownload();		// a download started before (it goes on while the page is closed)
	}

	// "0.5.0-beta.3" -> its numbers then the pre-release's (a release ranks after all of its pre-releases)
	static int versionCmp(const std::string& a, const std::string& b)
	{
		auto parts = [](const std::string& v, std::vector<long>& nums, std::vector<long>& pre, bool& isPre)
		{
			size_t dash = v.find('-');
			std::string main = v.substr(0, dash), tail = dash == std::string::npos ? "" : v.substr(dash + 1);
			isPre = dash != std::string::npos;
			for (size_t i = 0; i < main.size();)
			{
				size_t j = main.find('.', i); if (j == std::string::npos) j = main.size();
				nums.push_back(atol(main.substr(i, j - i).c_str())); i = j + 1;
			}
			for (size_t i = 0; i < tail.size(); i++)
				if (isdigit((unsigned char)tail[i])) { pre.push_back(atol(tail.c_str() + i)); while (i < tail.size() && isdigit((unsigned char)tail[i])) i++; }
		};
		std::vector<long> na, nb, pa, pb; bool prea, preb;
		parts(a, na, pa, prea); parts(b, nb, pb, preb);
		for (size_t i = 0; i < std::max(na.size(), nb.size()); i++)
		{
			long x = i < na.size() ? na[i] : 0, y = i < nb.size() ? nb[i] : 0;
			if (x != y) return x < y ? -1 : 1;
		}
		if (prea != preb) return prea ? -1 : 1;
		for (size_t i = 0; i < std::max(pa.size(), pb.size()); i++)
		{
			long x = i < pa.size() ? pa[i] : 0, y = i < pb.size() ? pb[i] : 0;
			if (x != y) return x < y ? -1 : 1;
		}
		return 0;
	}

	bool Settings::pkgOld(const Pkg& k) const
	{
		// (only this handheld's: a card shared with the other handheld keeps that one's packages)
		return !version.empty() && !k.version.empty() && !board.empty() && (k.board == board || k.board == "universal") &&
			versionCmp(k.version, version) <= 0;
	}

	int Settings::oldPkgs(long long* bytes) const
	{
		int n = 0; long long b = 0;
		struct stat st;
		for (const Pkg& k : pkgs)
			if (pkgOld(k)) { n++; if (stat(k.path.c_str(), &st) == 0) b += st.st_size; }
		if (bytes) *bytes = b;
		return n;
	}

	bool Settings::deletePkg(int i)
	{
		if (i < 0 || i >= (int)pkgs.size() || applying || downloading) return false;
		const std::string& p = pkgs[i].path;
		// only a package of banana/updates itself (the list comes from `update list`, but a path is checked anyway)
		const std::string dir = updatesDir + "/", ext = ".update.tar";
		if (p.compare(0, dir.size(), dir) != 0 || p.find('/', dir.size()) != std::string::npos || p.size() <= dir.size() + ext.size() ||
			p.compare(p.size() - ext.size(), ext.size(), ext) != 0)
			return false;
		bool ok = unlink(p.c_str()) == 0;
		::sync();
		return ok;
	}

	int Settings::deleteOldPkgs()
	{
		int n = 0;
		for (int i = 0; i < (int)pkgs.size(); i++)
			if (pkgOld(pkgs[i]) && deletePkg(i)) n++;
		return n;
	}

	void Settings::listPkgs()
	{
		pkgs.clear();
		if (FILE* p = popen(("'" + updateTool + "' list 2>/dev/null").c_str(), "r"))
		{
			char ln[1024];
			while (fgets(ln, sizeof ln, p))
			{
				std::string l = trim(ln);
				size_t t1 = l.find('\t'), t2 = t1 == std::string::npos ? t1 : l.find('\t', t1 + 1);
				if (t1 == std::string::npos || t2 == std::string::npos) continue;
				pkgs.push_back({ l.substr(0, t1), l.substr(t1 + 1, t2 - t1 - 1), l.substr(t2 + 1) });
			}
			pclose(p);
		}
	}

	void Settings::pollUpdate()
	{
		nextStatus2 = now + 500;
		ustatus = readLine(runDir + "/update-status");
		if (ustatus.compare(0, 4, "done") == 0) { applying = false; updated = true; }
		else if (ustatus.compare(0, 6, "failed") == 0) applying = false;
	}

	// ---- over the air (#69): the update script's check and download -------------------------------------------------
	void Settings::readOnline()
	{
		Online o;
		std::ifstream f(updatesDir + "/.check");
		for (std::string ln; std::getline(f, ln);)
		{
			size_t eq = ln.find('=');
			if (eq == std::string::npos) continue;
			std::string k = ln.substr(0, eq), v = ln.substr(eq + 1);
			if (k == "state") o.state = v;
			else if (k == "last_state") o.lastState = v;
			else if (k == "current") o.current = v;
			else if (k == "latest") o.latest = v;
			else if (k == "file") o.file = v;
			else if (k == "notes") o.notes = v;
			else if (k == "error") o.error = v;
			else if (k == "board") o.board = v;
			else if (k == "prerelease_setting") o.preSetting = v;
			else if (k == "channel") o.channel = v;
			else if (k == "prerelease") o.pre = v == "1";
			else if (k == "size") o.size = atoll(v.c_str());
			else if (k == "checked") o.checked = atoll(v.c_str());
		}
		// an answer for the version before an update, another handheld's card, or with Test versions set the other
		// way since: as if never asked
		std::string pre = getConfValue(data + "/settings.conf", "update_prerelease", "on");
		// (or from the other channel: GitHub's answer when the beta channel is on, or the other way)
		std::string chan = o.channel.empty() ? "github" : o.channel;
		if (!o.state.empty() && ((!version.empty() && o.current != version) || (!board.empty() && o.board != board) || o.preSetting != pre ||
			chan != (betaOn() ? "beta" : "github")))
			o = Online();
		online = o;
	}

	bool Settings::onlineNewer() const
	{
		return !online.latest.empty() && !online.file.empty() && (online.state == "newer" || (online.state == "error" && online.lastState == "newer"));
	}

	int Settings::onlinePkg() const
	{
		if (!onlineNewer()) return -1;
		for (size_t i = 0; i < pkgs.size(); i++)
		{
			const std::string& p = pkgs[i].path;
			if (p.size() >= online.file.size() && p.compare(p.size() - online.file.size(), std::string::npos, online.file) == 0 &&
				(p.size() == online.file.size() || p[p.size() - online.file.size() - 1] == '/'))
				return (int)i;
		}
		return -1;
	}

	long long Settings::partialBytes() const
	{
		struct stat st;
		if (online.file.empty() || stat((updatesDir + "/.partial/" + online.file).c_str(), &st) != 0) return 0;
		return st.st_size;
	}

	bool Settings::betaOn() const
	{
		// the password kept (.beta) and the channel not turned off since (.channel says "github" then: the password stays)
		return betaKept() && readLine(updatesDir + "/.channel") != "github";
	}
	bool Settings::betaKept() const
	{
		struct stat st;
		return stat((updatesDir + "/.beta").c_str(), &st) == 0 && st.st_size > 0;
	}
	// update beta-on / beta-off / beta-forget, its one line of answer
	std::string Settings::betaRun(const char* what)
	{
		std::string out;
		if (FILE* p = popen(("'" + updateTool + "' " + what + " 2>&1").c_str(), "r")) { char ln[256]; while (fgets(ln, sizeof ln, p)) out += ln; pclose(p); }
		return trim(out);
	}

	// the password check's answer: kept (the channel on, the next check asks the beta server) or refused
	bool Settings::betaDone()
	{
		std::string out;
		if (!betaJob.take(out)) return false;
		out = trim(out);
		if (out == "ok") message = "Beta channel on: Check for updates now asks bananaos-cfw.dev for test builds.";
		else if (out == "wrong password") message = "Wrong password: bananaos-cfw.dev refused it. The beta channel stays off.";
		else message = "The password couldn't be checked: " + (out.empty() ? std::string("no answer") : out) + ".";
		readOnline();		// (GitHub's answer doesn't count on the beta channel)
		usel = 1; armed = -1;
		return true;
	}

	Settings::Result Settings::pressBeta()
	{
		if (betaJob.running() || downloading || checkJob.running()) return NONE;
		if (!betaOn())
		{
			// the password kept from before (the channel only turned off): on again without asking (QA, 0.5.1)
			if (betaKept() && betaRun("beta-on") == "ok")
			{
				readOnline();
				message = "Beta channel on again, with the password kept.";
				armed = -1;
				return MOVED;
			}
			startEntry(ENTRY_BETA_PASS, "Beta channel password", "bananaos-cfw.dev", UPDATES);
			return MOVED;
		}
		if (armed != 3000) { armed = 3000; return MOVED; }		// A again turns it off
		armed = -1;
		betaRun("beta-off");
		readOnline();
		message = "Beta channel off: Check for updates asks GitHub again. The password is kept: A turns the channel on again.";
		return MOVED;
	}

	void Settings::startCheck()
	{
		message.clear();
		dlLine.clear();
		armed = -1;
		checkJob.start("'" + updateTool + "' check 2>&1", sync);
		if (sync) checkDone();	// (the headless test: its answer at once)
	}

	// the check's answer: the script kept it in .check (also when it failed: the error, and what it found before)
	bool Settings::checkDone()
	{
		std::string out;
		if (!checkJob.take(out)) return false;
		readOnline();
		if (online.state.empty()) message = trim(out).empty() ? "The check didn't answer." : trim(out);
		usel = 0; utop = 0;
		return true;
	}

	void Settings::startDownload()
	{
		message.clear();
		unlink((runDir + "/update-download").c_str());
		dlLine = "downloading " + std::to_string(partialBytes()) + " " + std::to_string(online.size);
		downloading = true;
		dlStarted = now;
		nextDl = now + 500;
		spawn(updateTool.c_str(), "download");
	}

	void Settings::pollDownload()
	{
		nextDl = now + 500;
		std::string ln = readLine(runDir + "/update-download");
		int pid = 0;
		std::ifstream(runDir + "/update-download.pid") >> pid;
		bool alive = pid > 0 && kill(pid, 0) == 0;
		bool going = ln.compare(0, 12, "downloading ") == 0 || ln == "verifying";
		if (!downloading)
		{
			// the page opened: one still running from before, or how the last one ended
			downloading = alive && going;
			dlLine = ln;
			return;
		}
		if (ln.empty() && now - dlStarted < 5000) return;	// just started: its first line isn't there yet
		dlLine = ln;
		if (ln.compare(0, 6, "ready ") == 0)
		{
			downloading = false;
			listPkgs();
			usel = 0; utop = 0; armed = -1;		// the online row: Install
		}
		else if (ln.compare(0, 7, "failed:") == 0 || ln.compare(0, 9, "cancelled") == 0) downloading = false;
		else if (!alive && now - dlStarted >= 5000)
		{
			downloading = false;	// gone without a word (killed, or it never started)
			dlLine = "failed: the download stopped";
		}
	}

	// the online row: its name, the tag on its right and what A does
	std::string Settings::onlineRow(std::string& tag, std::string& act) const
	{
		auto mb = [](long long b) { return std::to_string((b + 524288) / 1048576); };
		tag.clear(); act.clear();
		if (checkJob.running()) return "Checking for updates...";
		if (downloading)
		{
			if (dlLine == "verifying") return "Checking the download...";
			long long a = 0, t = online.size;
			sscanf(dlLine.c_str(), "downloading %lld %lld", &a, &t);
			int pc = t > 0 ? (int)std::min<long long>(100, a * 100 / t) : 0;
			tag = std::to_string(pc) + "% · " + mb(a) + " of " + mb(t) + " MB";
			act = "Cancel";
			return "Downloading Banana " + online.latest;
		}
		if (onlineNewer())
		{
			if (onlinePkg() >= 0)
			{
				tag = armed == 2000 ? "Press A again" : "Downloaded";
				act = armed == 2000 ? "Confirm" : "Install";
				return "Install Banana " + online.latest;
			}
			long long have = partialBytes();
			tag = have > 0 && online.size > 0 ? "Resume: " + mb(have) + " of " + mb(online.size) + " MB" : mb(online.size) + " MB";
			act = "Download";
			return "Download Banana " + online.latest;
		}
		act = "Check";
		if (online.state == "current") tag = "Up to date";
		else if (online.state == "none") tag = "None for this handheld";
		else if (online.state == "error") tag = "Failed";
		return "Check for updates";
	}

	Settings::Result Settings::pressOnline()
	{
		if (checkJob.running()) return NONE;
		if (downloading)
		{
			// A cancels: what came stays in .partial, and the next Download carries on from there
			if (FILE* p = popen(("'" + updateTool + "' cancel 2>&1").c_str(), "r")) { char ln[256]; while (fgets(ln, sizeof ln, p)) {} pclose(p); }
			nextDl = now;
			return MOVED;
		}
		if (onlineNewer())
		{
			int k = onlinePkg();
			if (k < 0) { startDownload(); return MOVED; }
			if (armed != 2000) { armed = 2000; return MOVED; }	// A again to go ahead
			armed = -1;
			startApply(k);
			return MOVED;
		}
		startCheck();
		return MOVED;
	}

	void Settings::startApply(int i)
	{
		unlink((runDir + "/update-status").c_str());
		ustatus = "starting";
		applying = true;
		updated = false;
		installView = true;
		installVersion = pkgs[i].version;
		nextStatus2 = now + 500;
		spawn(updateTool.c_str(), "apply", pkgs[i].path.c_str());
	}

	std::string Settings::updateState() const
	{
		std::string tag, act;
		std::string row = onlineRow(tag, act);
		return "row \"" + row + "\" tag \"" + tag + "\" act \"" + act + "\" state " + (online.state.empty() ? "-" : online.state) +
			" latest " + (online.latest.empty() ? "-" : online.latest) + " dl \"" + dlLine + "\" packages " + std::to_string(pkgs.size()) +
			" status \"" + ustatus + "\" message \"" + message + "\" beta " + (betaOn() ? "on" : "off");
	}

	// ---- Screen colours (#N3, #74) ---------------------------------------------------------------------------------
	// The two panels rarely show the same white: each has its own correction (colors.h: the display's one colour table
	// on one, banana-ui's own frames corrected on the other when both are). The page shows the same test pattern on
	// both, each screen through its own values as they are tried (in software: the table off meanwhile, as changing it
	// blanks the panel for a frame). The Screen row picks what the values change: the top, the bottom, or both, where a
	// step moves both screens' own values together (so the difference between them stays); A keeps them.
	namespace
	{
		struct ColRow { const char* label; float lo, hi, step; };
		const ColRow COL_ROWS[] = { { "Screen", 0, 0, 0 }, { "Red", 0.5f, 1, 0.01f }, { "Green", 0.5f, 1, 0.01f }, { "Blue", 0.5f, 1, 0.01f },
			{ "Gamma", 0.6f, 1.6f, 0.02f }, { "Brightness", 0.4f, 1, 0.01f }, { "Black", 0, 0.12f, 0.005f } };
		const int COL_N = 7;
		const char* const COL_PATTERNS[] = { "Grey steps", "Colour bars", "White", "Mid grey" };
		float& colField(ScreenColors::Cal& c, int row)
		{
			switch (row) { case 1: return c.red; case 2: return c.green; case 3: return c.blue; case 4: return c.gamma; case 5: return c.bright; default: return c.black; }
		}
		// a row's value as it is shown
		std::string colValue(int row, float v)
		{
			char b[32];
			if (row == 4) snprintf(b, sizeof b, "%.2f", v);
			else if (row == 6) snprintf(b, sizeof b, "%.1f%%", v * 100);
			else snprintf(b, sizeof b, "%d%%", (int)std::lround(v * 100));
			return b;
		}
	}

	void Settings::openColors()
	{
		colSaved = colEdit = ScreenColors::load(data + "/screen-colors.conf");
		colRow = 0; colPattern = 0;
		if (setColors) setColors(ScreenColors());	// the table off: the page draws the values itself
		message.clear();
		page = COLORS;
	}

	Settings::Result Settings::pressColors(Key k)
	{
		switch (k)
		{
		case Key::UP: colRow = (colRow + COL_N - 1) % COL_N; return MOVED;
		case Key::DOWN: colRow = (colRow + 1) % COL_N; return MOVED;
		case Key::LEFT: case Key::RIGHT:
		{
			int d = k == Key::LEFT ? -1 : 1;
			if (colRow == 0)
			{
				// what the values change: the top, the bottom, both. Only that: neither screen's values move (#74)
				colEdit.target = (colEdit.target + d + 3) % 3;
				message.clear();
			}
			else
			{
				const ColRow& r = COL_ROWS[colRow];
				auto step = [&](float v) { return std::max(r.lo, std::min(r.hi, std::round((v + d * r.step) / r.step) * r.step)); };
				if (colEdit.target == ScreenColors::BOTH)
				{
					// both screens a step, each from its own value; at the end of the range for one of them neither moves,
					// so the two keep the difference their own calibration made (#74)
					float& a = colField(colEdit.cal[0], colRow);
					float& b = colField(colEdit.cal[1], colRow);
					auto room = [&](float v) { float n = v + d * r.step; return n <= r.hi + 1e-4f && n >= r.lo - 1e-4f; };
					if (room(a) && room(b)) { a = step(a); b = step(b); }
				}
				else
				{
					float& v = colField(colEdit.cal[colEdit.target], colRow);
					v = step(v);
				}
			}
			return MOVED;
		}
		case Key::L: case Key::R: colPattern = (colPattern + (k == Key::L ? 3 : 1)) % 4; return MOVED;
		case Key::X:
			// no correction on the screen the values change (both: on both); the other screen's values stay as they are
			if (colEdit.target != ScreenColors::BOTTOM) colEdit.cal[0] = ScreenColors::Cal();
			if (colEdit.target != ScreenColors::TOP) colEdit.cal[1] = ScreenColors::Cal();
			message = colEdit.target == ScreenColors::BOTH ? "Back to no correction on both: A keeps that, B goes back to what was kept." :
				colEdit.target == ScreenColors::TOP ? "Back to no correction on the top: A keeps that, B goes back to what was kept." :
				"Back to no correction on the bottom: A keeps that, B goes back to what was kept.";
			return MOVED;
		case Key::A:
		{
			// kept: the file, and each screen corrected (the table on one, the other by the menu: colors.h)
			ScreenColors keep = colEdit;
			// the display first: a table it refuses isn't kept, and the page says why
			std::string e = setColors ? setColors(keep) : "";
			if (!e.empty())
			{
				if (setColors) setColors(ScreenColors());	// (off again under the page)
				message = "The display refused it: " + e + ". Nothing was kept.";
				return MOVED;
			}
			if (!keep.save(data + "/screen-colors.conf")) { message = "The card can't be written."; if (setColors) setColors(ScreenColors()); return MOVED; }
			colSaved = keep;
			page = LIST; message.clear();
			toast("Screen colours", keep.neutral() ? "No correction" : keep.corrected(0) && keep.corrected(1) ? "Both screens corrected" :
				keep.corrected(0) ? "The top screen corrected" : "The bottom screen corrected", 0x6ad07a, 1, 3000);
			return CHANGED;
		}
		case Key::B: case Key::START:
			if (setColors) setColors(colSaved);	// the table as it was kept
			page = LIST; message.clear();
			if (k == Key::START) { mOpen = false; return CLOSED; }
			return MOVED;
		default: return NONE;
		}
	}

	Settings::Result Settings::touchColors(float cx, float cy)
	{
		(void)cx;
		if (downY >= 422) return pressColors(downX < 320 ? Key::B : Key::A);
		for (int r = 0; r < COL_N; r++)
		{
			float ry = 206 + r * 30;
			if (downY < ry || downY > ry + 28) continue;
			if (r != colRow) { colRow = r; return MOVED; }
			return pressColors(downX < 320 ? Key::LEFT : Key::RIGHT);
		}
		(void)cy;
		return NONE;
	}

	// the pattern on a screen, from y0 for h (640 x 480 units), through the values tried on the screen they correct
	void Settings::colorsPattern(int screen, float y0, float h)
	{
		const ScreenColors::Cal& cal = colEdit.cal[screen];
		const bool through = !cal.neutral();	// (each screen through its own values, whatever the page changes: #74)
		auto fillc = [&](float x, float y, float w, float hh, uint32_t rgb)
		{
			uint32_t c = through ? cal.apply(0xff000000 | rgb) : (0xff000000 | rgb);
			be->fill(X(x), X(y), X(x + w) - X(x), X(y + hh) - X(y), Color::hex(c & 0xffffff));
		};
		switch (colPattern)
		{
		case 0:	// sixteen grey steps, black to white
			for (int i = 0; i < 16; i++) { uint32_t g = (uint32_t)std::lround(i * 255.0 / 15); fillc(i * 40.0f, y0, 40, h, g << 16 | g << 8 | g); }
			break;
		case 1:	// the colour bars, and below them their greys
		{
			static const uint32_t bars[8] = { 0xffffff, 0xffff00, 0x00ffff, 0x00ff00, 0xff00ff, 0xff0000, 0x0000ff, 0x000000 };
			for (int i = 0; i < 8; i++) fillc(i * 80.0f, y0, 80, h * 0.7f, bars[i]);
			for (int i = 0; i < 8; i++) { uint32_t g = (uint32_t)std::lround(i * 255.0 / 7); fillc(i * 80.0f, y0 + h * 0.7f, 80, h * 0.3f, g << 16 | g << 8 | g); }
			break;
		}
		case 2: fillc(0, y0, 640, h, 0xffffff); break;
		default: fillc(0, y0, 640, h, 0x808080); break;
		}
	}

	void Settings::renderColors()
	{
		SPal p = pal(light);
		// the top screen: the pattern, its name on a strip at the top
		beginScreen(0);
		colorsPattern(0, 0, 480);
		be->fill(0, 0, X(640), X(30), Color::hex(0x101014));
		text(std::string("Screen colours  ·  ") + COL_PATTERNS[colPattern] + "  ·  L / R: another pattern", true, 15, 12, 7, Color::hex(0xd0d0d0));
		be->fill(0, X(450), X(640), X(30), Color::hex(0x101014));
		std::string hint = !message.empty() ? message : colEdit.target == ScreenColors::BOTH ? "Both: a step moves each screen's own value. X: no correction on both." :
			"Make one screen look like the other. X: no correction on it.";
		text(fit(hint, true, 14, 616), true, 14, 12, 457, Color::hex(0xd0d0d0));
		be->endScreen();
		// the bottom screen: the same pattern above, the values below
		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		colorsPattern(1, 0, 196);
		be->fill(0, X(196), X(640), X(2), p.line);
		for (int r = 0; r < COL_N; r++)
		{
			bool on = r == colRow;
			float y = 206 + r * 30;
			if (on) box("pick", true, 18, y, 604, 28);
			Color c = on ? p.onPick : p.ink;
			text(COL_ROWS[r].label, true, 17, 38, y + 5, c);
			std::string v;
			if (r == 0) v = colEdit.target == ScreenColors::TOP ? "Top" : colEdit.target == ScreenColors::BOTTOM ? "Bottom" : "Both";
			else if (colEdit.target != ScreenColors::BOTH) v = colValue(r, colField(colEdit.cal[colEdit.target], r));
			else
			{
				// both: one value when the screens agree, else the top's and the bottom's
				std::string a = colValue(r, colField(colEdit.cal[0], r)), b = colValue(r, colField(colEdit.cal[1], r));
				v = a == b ? a : a + " / " + b;
			}
			float vw = text(v, true, 17, 0, 0, c, false, 0, true);
			arrow(true, 576, y + 9, c);
			text(v, true, 17, 566 - vw, y + 5, c);
			arrow(false, 556 - vw - 2 - std::round(13 / 2.0f + 1), y + 9, c);
		}
		float bw = faceWidth("B", "Cancel");
		face("B", "Cancel", 18, bw);
		float aw = faceWidth("A", "Keep");
		face("A", "Keep", 622 - aw, aw);
		be->endScreen();
	}

	// ---- Speaker EQ ------------------------------------------------------------------------------------------------
	// Look & sound > Speaker EQ: on or off, the profile, and seven sliders that adjust it. Each slider shows the
	// curve's level at its frequency, the profile's to begin with (Tuned's 1 kHz starts at -10 dB), and a step moves
	// the curve there by 1 dB: what is kept is the change (settings.conf's speaker_eq_bands, a peak filter an octave
	// wide at each slider's frequency, after the profile's own filters), so a profile's narrow cuts stay as they are.
	// Every change is written to the plugin's file at once (speakereq::apply), so it is heard in whatever plays (a game
	// paused under the menu, its sound going on); A keeps it, B puts back what was kept. The top screen draws the curve.
	namespace
	{
		const int EQ_ROWS = 2 + speakereq::BANDS;	// On, Profile, the sliders
		const float EQ_Y = 52, EQ_PITCH = 40, EQ_H = 36;
		// the curve's frequencies: 100 Hz to 20 kHz, evenly on a log scale, one every 2 units of the graph's width
		const float EQ_GX = 70, EQ_GW = 540, EQ_GY = 70, EQ_GH = 330, EQ_DB = 20;	// (a tuned cut and a slider's on top: -17 dB)
		const std::vector<double>& eqFreqs()
		{
			static std::vector<double> f;
			if (f.empty())
				for (int i = 0; i <= (int)(EQ_GW / 2); i++) f.push_back(100 * std::pow(200.0, i / (EQ_GW / 2)));
			return f;
		}
		float eqX(double hz) { return EQ_GX + (float)(std::log(hz / 100) / std::log(200.0)) * EQ_GW; }
		float eqY(double db) { return EQ_GY + EQ_GH / 2 - (float)(std::max(-(double)EQ_DB, std::min((double)EQ_DB, db)) / EQ_DB) * EQ_GH / 2; }
		std::string bandName(int hz) { return hz >= 1000 ? std::to_string(hz / 1000) + " kHz" : std::to_string(hz) + " Hz"; }
	}

	void Settings::eqLive(const speakereq::State& s)
	{
		const std::string own = speakereq::profileText(s, data, eqShare());	// (its file read once)
		eqText = speakereq::compose(s, own);
		if (!speakereq::apply(eqText)) message = "The speaker EQ can't be written now (" + speakereq::livePath() + ").";
		speakereq::curve(eqText, eqFreqs(), eqCurve);
		// the sliders: the curve with the EQ on (Off shows what On would play, dimmed), and the profile's own
		speakereq::State on = s, prof;
		on.on = true;
		prof = on;
		for (int& g : prof.gain) g = 0;
		const std::string shown = speakereq::compose(on, own), profText = speakereq::compose(prof, own);
		std::vector<double> bands(speakereq::BAND_HZ, speakereq::BAND_HZ + speakereq::BANDS), now, its;
		speakereq::curve(shown, bands, now);
		speakereq::curve(profText, bands, its);
		for (int i = 0; i < speakereq::BANDS; i++) { eqBand[i] = now[i]; eqBandProfile[i] = its[i]; }
		speakereq::curve(profText, eqFreqs(), eqProfCurve);
	}

	void Settings::openEq()
	{
		eqSaved = eqEdit = speakereq::load(data);
		eqChoices = speakereq::profiles(data, eqShare(), eqEdit.profile);
		eqRow = 0;
		message.clear();
		eqLive(eqEdit);	// (what was kept, in case the file was lost: a reboot is the menu's start, which writes it too)
		page = SPEAKEREQ;
	}

	Settings::Result Settings::pressEq(Key k)
	{
		switch (k)
		{
		case Key::UP: eqRow = (eqRow + EQ_ROWS - 1) % EQ_ROWS; return MOVED;
		case Key::DOWN: eqRow = (eqRow + 1) % EQ_ROWS; return MOVED;
		case Key::LEFT: case Key::RIGHT:
		{
			const int d = k == Key::LEFT ? -1 : 1;
			if (eqRow == 0) eqEdit.on = !eqEdit.on;
			else if (eqRow == 1)
			{
				const int n = (int)eqChoices.size();
				int i = -1, none = 0;
				for (int j = 0; j < n; j++)
				{
					if (eqChoices[j].value == eqEdit.profile) i = j;
					if (eqChoices[j].value == "none") none = j;
				}
				if (!n) return NONE;
				if (i < 0) i = none;	// (one not offered, Tuned on a board with none, is shown as None: a step goes on from there)
				eqEdit.profile = eqChoices[(i + d + n) % n].value;
				eqEdit.on = true;	// (a profile picked is one to hear)
				for (int& g : eqEdit.gain) g = 0;	// (and as it is: the sliders show its own curve; B brings the changes back)
			}
			else
			{
				int& g = eqEdit.gain[eqRow - 2];
				int v = std::max(-speakereq::BAND_MAX_DB, std::min(speakereq::BAND_MAX_DB, g + d));
				if (v == g) return NONE;
				g = v;
				eqEdit.on = true;
			}
			message.clear();
			eqLive(eqEdit);
			return MOVED;
		}
		case Key::X:
			for (int& g : eqEdit.gain) g = 0;
			message = "The sliders back to the profile as it is. A keeps that, B goes back to what was kept.";
			eqLive(eqEdit);
			return MOVED;
		case Key::A:
		{
			speakereq::save(data, eqEdit);
			eqSaved = eqEdit;
			message.clear();
			eqLive(eqEdit);
			if (!message.empty())	// (kept, but not heard: say so on the page rather than a toast that it's done)
			{
				message = "Kept, and heard from the next start: " + speakereq::livePath() + " can't be written now.";
				return CHANGED;
			}
			page = LIST;
			toast("Speaker EQ", eqEdit.on ? speakereq::profileName(eqEdit.profile, data, eqShare()) + (speakereq::adjusted(eqEdit) ? " (adjusted)" : "") : "Off",
				0x6ad07a, 1, 3000);
			return CHANGED;
		}
		case Key::B: case Key::START:
			eqEdit = eqSaved;
			eqLive(eqSaved);	// (what was kept, heard again)
			page = LIST; message.clear();
			if (k == Key::START) { mOpen = false; return CLOSED; }
			return MOVED;
		default: return NONE;
		}
	}

	Settings::Result Settings::touchEq(float cx, float cy)
	{
		(void)cx; (void)cy;
		if (downY >= 422) return pressEq(downX < 320 ? Key::B : Key::A);
		for (int r = 0; r < EQ_ROWS; r++)
		{
			float ry = EQ_Y + r * EQ_PITCH;
			if (downY < ry || downY > ry + EQ_H) continue;
			if (r != eqRow) { eqRow = r; return MOVED; }
			return pressEq(downX < 320 ? Key::LEFT : Key::RIGHT);
		}
		return NONE;
	}

	void Settings::renderEq()
	{
		SPal p = pal(light);
		std::string profileName = "None";
		for (auto& c : eqChoices) if (c.value == eqEdit.profile) profileName = c.name;

		// the top screen: the curve the speakers play through now, 100 Hz to 20 kHz, -20 to +20 dB
		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		text("Speaker EQ", true, 20, 24, 18, p.ink, true, 1.2f);
		std::string state = eqEdit.on ? profileName : "Off";
		float sw = text(state, true, 18, 0, 0, p.accent, false, 0, true);
		text(state, true, 18, 616 - sw, 20, p.accent);
		for (int db = -15; db <= 15; db += 5)
		{
			be->fill(X(EQ_GX), X(eqY(db)), X(EQ_GW), std::max(1.0f, X(db ? 1 : 2)), db ? p.line : p.muted);
			if (db % 10) continue;	// (a line every 5 dB, a number every 10)
			char l[8];
			snprintf(l, sizeof l, db > 0 ? "+%d" : "%d", db);
			float lw = text(l, false, 13, 0, 0, p.muted, false, 0, true);
			text(l, false, 13, EQ_GX - 10 - lw, eqY(db) - 8, p.muted);
		}
		for (int hz : { 100, 1000, 10000 })
		{
			be->fill(X(eqX(hz)), X(EQ_GY), std::max(1.0f, X(1)), X(EQ_GH), p.line);
			text(bandName(hz), false, 13, eqX(hz) + 4, EQ_GY + EQ_GH + 6, p.muted);
		}
		for (int i = 0; i < speakereq::BANDS; i++)	// (the sliders' places, under the graph)
			be->fill(X(eqX(speakereq::BAND_HZ[i]) - 1), X(EQ_GY + EQ_GH - 8), X(3), X(8), eqRow == i + 2 ? p.accent : p.muted);
		const auto& f = eqFreqs();
		bool changed = false;
		for (int g : eqEdit.gain) changed = changed || g;
		if (eqEdit.on && changed)	// (the profile as it is, under the curve the sliders made of it)
			for (size_t i = 0; i < f.size() && i < eqProfCurve.size(); i++)
				be->fill(X(EQ_GX + i * 2.0f), X(eqY(eqProfCurve[i]) - 1), std::max(1.0f, X(2)), std::max(1.0f, X(2)), p.muted);
		const Color& cc = eqEdit.on ? p.accent : p.muted;
		for (size_t i = 0; i < f.size(); i++)
		{
			float y = eqY(eqEdit.on && i < eqCurve.size() ? eqCurve[i] : 0);
			float y0 = i ? eqY(eqEdit.on && i - 1 < eqCurve.size() ? eqCurve[i - 1] : 0) : y;
			float top = std::min(y, y0) - 1.5f, bottom = std::max(y, y0) + 1.5f;
			be->fill(X(EQ_GX + i * 2.0f), X(top), std::max(1.0f, X(2.5f)), std::max(1.0f, X(bottom - top)), cc);
		}
		std::string hint = !message.empty() ? message : eqEdit.on ? "Heard at once in what's playing, on the speakers only. X: back to the profile as it is."
			: "Off: the speakers play the sound as it is.";
		text(fit(hint, true, 14, 592), true, 14, 24, 446, p.muted);
		be->endScreen();

		// the bottom screen: the rows, the sliders as bars from their 0 dB
		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		for (int r = 0; r < EQ_ROWS; r++)
		{
			bool on = r == eqRow;
			float y = EQ_Y + r * EQ_PITCH;
			if (on) box("pick", true, 18, y, 604, EQ_H);
			Color c = on ? p.onPick : p.ink;
			std::string v;
			if (r == 0) { text("Speaker EQ", true, 17, 38, y + 9, c); v = eqEdit.on ? "On" : "Off"; }
			else if (r == 1) { text("Profile", true, 17, 38, y + 9, c); v = profileName; }
			else
			{
				const int b = r - 2;
				text(bandName(speakereq::BAND_HZ[b]), true, 17, 38, y + 9, c);
				// the bar: the curve's level at this frequency, from 0 dB (-20 to +20 dB, as the graph)
				const float mid = 330, half = 110;
				auto at = [&](double db) { return mid + half * (float)(std::max(-(double)EQ_DB, std::min((double)EQ_DB, db)) / EQ_DB); };
				const int lvl = (int)std::lround(eqBand[b]);
				be->fill(X(mid - half), X(y + EQ_H / 2 - 1), X(2 * half), std::max(1.0f, X(2)), on ? p.onPick : p.line);
				be->fill(X(mid - 1), X(y + 8), X(2), X(EQ_H - 16), on ? p.onPick : p.muted);
				if (lvl) be->fill(X(std::min(mid, at(eqBand[b]))), X(y + EQ_H / 2 - 5), X(std::fabs(at(eqBand[b]) - mid)), X(10), on ? p.onPick : (eqEdit.on ? p.accent : p.muted));
				if (eqEdit.gain[b])	// (where the profile itself is: a tick on the track)
					be->fill(X(at(eqBandProfile[b]) - 1.5f), X(y + 6), X(3), X(EQ_H - 12), on ? p.onPick : p.muted);
				v = (lvl > 0 ? "+" : "") + std::to_string(lvl) + " dB";
			}
			v = fit(v, true, 17, r == 1 ? 330 : 100);
			float vw = text(v, true, 17, 0, 0, c, false, 0, true);
			arrow(true, 576, y + 13, c);
			text(v, true, 17, 566 - vw, y + 9, c);
			arrow(false, 556 - vw - 2 - std::round(13 / 2.0f + 1), y + 13, c);
		}
		float bw = faceWidth("B", "Cancel");
		face("B", "Cancel", 18, bw);
		float aw = faceWidth("A", "Keep");
		face("A", "Keep", 622 - aw, aw);
		be->endScreen();
	}

	// ---- the game page's Box art (#28): libretro's names for the words typed, one picked ---------------------------
	std::string Settings::scrapeTool() const
	{
		const char* prog = getenv("BANANA_SCRAPE");	// (another build of it, for testing)
		return prog && *prog ? prog : "/usr/bin/banana-scrape";
	}

	Settings::Result Settings::pressArt(Key k)
	{
		int n = (int)artNames.size();
		bool busy = artJob.running();
		switch (k)
		{
		case Key::UP: case Key::DOWN:
			if (!n || busy) return NONE;
			asel = (asel + (k == Key::UP ? -1 : 1) + n) % n;
			if (asel < atop) atop = asel;
			if (asel >= atop + ROWS) atop = asel - ROWS + 1;
			return MOVED;
		case Key::A:
		{
			if (!n || busy) return NONE;
			// its cover and title screen for this game, over what it had (banana-scrape keeps the match for the
			// scrapes after)
			auto q = gamesync::shellQuote;
			std::string sys = gameKey.substr(0, gameKey.find('/'));
			artMatching = true;
			message = "Fetching the cover and the title screen...";
			artJob.start(q(scrapeTool()) + " --match " + q(sys) + " " + q(pgPath) + " " + q(artNames[asel]) + " 2>/dev/null", sync);
			return MOVED;
		}
		case Key::B: case Key::LEFT:
			// not while banana-scrape runs: a search typed again would wait for this one to end (the job's thread is
			// joined), with the whole menu still until it does
			if (busy) return NONE;
			page = GAME; message.clear();
			return MOVED;
		case Key::START:
			if (busy) return NONE;
			page = LIST; mOpen = false;
			return pgArtDone || pgArtPicked ? TITLES : CLOSED;	// (a cover fetched: the library again)
		default: return NONE;
		}
	}

	Settings::Result Settings::touchArt(float cx, float cy)
	{
		(void)cx; (void)cy;
		if (downY >= 418 && downY <= 466) return pressArt(downX < 320 ? Key::B : Key::A);
		for (int r = 0; r < ROWS && atop + r < (int)artNames.size(); r++)
		{
			float ry = 82 + r * 64;
			if (downY < ry || downY > ry + 56) continue;
			if (atop + r != asel) { asel = atop + r; return MOVED; }
			return pressArt(Key::A);
		}
		return NONE;
	}

	void Settings::renderArt()
	{
		SPal p = pal(light);
		bool busy = artJob.running();
		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		box("hero", false, 18, 20, 604, 436);
		icon("picture", 50, 56, 3);
		text("Box art for", true, 17, 170, 62, p.muted, true, 1.4f);
		{ AsNamed named(*this); text(fit(pgTitle, true, 30, 420), true, 30, 170, 88, p.ink); }
		text(fit(artNames.empty() ? "\"" + artWords + "\"" : artNames[asel], true, 22, 420), true, 22, 170, 130, p.accent);
		std::string help = !message.empty() ? message + (busy && !artMatching ? " (B works once it has answered.)" : "")
			: "libretro's names for the words typed, the closest first. A fetches that game's cover and title screen for this one "
			  "(over what it had), and every scrape after keeps them. B types other words.";
		wrapped(help, 20, 50, 196, 540, 7, p.muted);
		be->endScreen();

		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		box("bubble", false, 18, 14, 604, 54);
		text("Box art", true, 22, 38, 28, p.ink);
		std::string count = busy && !artMatching ? "Looking..." : std::to_string(artNames.size()) + (artNames.size() == 1 ? " name" : " names");
		float cw = text(count, true, 17, 0, 0, p.muted, false, 0, true);
		text(count, true, 17, 602 - cw, 31, p.muted);
		for (int r = 0; r < ROWS && atop + r < (int)artNames.size(); r++)
		{
			int i = atop + r;
			bool on = i == asel;
			float y = 82 + r * 64;
			box(on ? "pick" : "slot", on, 18, y, 604, 56);
			text(fit(artNames[i], true, 18, 560), true, 18, 38, y + 18, on ? p.onPick : p.muted);
		}
		float bw = faceWidth("B", "Back");
		if (!(busy && artMatching)) face("B", "Back", 18, bw);
		const char* act = busy ? "" : artNames.empty() ? "" : "Use";
		if (*act)
		{
			float aw = faceWidth("A", act);
			face("A", act, 622 - aw, aw);
		}
		be->endScreen();
	}

	Settings::Result Settings::pressUpdates(Key k)
	{
		int n = 2 + (int)pkgs.size();	// the online row, the beta channel, then the packages on the card
		if (installView)
		{
			// the install's screen: nothing to do while it writes; then A restarts (written) and B goes back to the list
			if (applying) return NONE;
			if (updated && (k == Key::A || k == Key::START)) return REBOOT;
			if (k == Key::A || k == Key::B) { installView = false; armed = -1; return MOVED; }
			return NONE;
		}
		switch (k)
		{
		case Key::UP: case Key::DOWN:
			if (applying) return NONE;
			usel = (usel + (k == Key::UP ? -1 : 1) + n) % n;
			armed = -1;
			if (usel < utop) utop = usel;
			if (usel >= utop + ROWS) utop = usel - ROWS + 1;
			return MOVED;
		case Key::RIGHT:
			return NONE;	// (A only: right is how Settings opens this page, and it armed, then started, an install)
		case Key::A:
		{
			if (updated) return REBOOT;			// "Restart": the new version runs from the next boot
			if (applying) return NONE;
			if (usel == 0) return pressOnline();
			if (usel == 1) return pressBeta();
			int i = usel - 2;
			if (armed != 1000 + i) { armed = 1000 + i; return MOVED; }	// A again to go ahead
			armed = -1;
			startApply(i);
			return MOVED;
		}
		case Key::X:
			if (usel == 1 && betaKept() && !betaJob.running() && !downloading && !checkJob.running())
			{
				// X, X: the kept beta password forgotten (the channel off; A asks for it again)
				if (armed != 3001) { armed = 3001; return MOVED; }
				armed = -1;
				betaRun("beta-forget");
				readOnline();
				message = "Beta password forgotten: A asks for it again.";
				return MOVED;
			}
			if (usel >= 2)
			{
				// on a package: every package not newer than this version removed from the card, after X again
				if (applying || downloading || oldPkgs(nullptr) == 0) return NONE;
				if (armed != 5000) { armed = 5000; return MOVED; }
				armed = -1;
				int n = deleteOldPkgs();
				listPkgs();
				message = n == 1 ? "1 old package removed from banana/updates." : std::to_string(n) + " old packages removed from banana/updates.";
				usel = std::min(usel, 1 + (int)pkgs.size()); utop = std::min(utop, std::max(0, usel - ROWS + 1));
				return MOVED;
			}
			// asks GitHub again (a version found, or a download that failed: is there a newer one?)
			if (applying || downloading || checkJob.running() || usel != 0) return NONE;
			startCheck();
			return MOVED;
		case Key::Y:
		{
			// on a package: that package deleted from the card, after Y again
			if (usel < 2 || applying || downloading) return NONE;
			int i = usel - 2;
			if (armed != 4000 + i) { armed = 4000 + i; return MOVED; }
			armed = -1;
			std::string v = pkgs[i].version;
			message = deletePkg(i) ? "Banana " + v + "'s package deleted from banana/updates." : "Banana " + v + "'s package couldn't be deleted.";
			listPkgs();
			usel = std::min(usel, 1 + (int)pkgs.size()); utop = std::min(utop, std::max(0, usel - ROWS + 1));
			return MOVED;
		}
		case Key::B: case Key::LEFT:
			if (applying) return NONE;			// not while a slot is being written (a download goes on)
			page = LIST; armed = -1; message.clear();
			return MOVED;
		case Key::START:
			if (applying) return NONE;
			page = LIST; mOpen = false; return CLOSED;
		default: return NONE;
		}
	}

	void Settings::renderUpdates()
	{
		if (installView) { renderInstall(); return; }
		SPal p = pal(light);
		const std::string& bd = board.empty() ? online.board : board;	// (/etc/banana/board, or the check's)
		const std::string handheld = bd == "rgds-plus" ? "RG DS Plus" : bd == "rgds" ? "RG DS" : "handheld";
		auto mb = [](long long b) { return std::to_string((b + 524288) / 1048576); };
		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		box("hero", false, 18, 20, 604, 436);
		icon("gear", 50, 56, 3);
		text("System", true, 17, 170, 62, p.muted, true, 1.4f);
		text("Update", true, 30, 170, 88, p.ink);
		std::string st = applying ? "Writing the update: " + ustatus : updated ? "Written: restart to run it" : ustatus.compare(0, 6, "failed") == 0 ? "Failed" : "Running " + (version.empty() ? std::string("dev") : version) + (slot.empty() ? "" : ", slot " + slot);
		text(fit(st, true, 22, 420), true, 22, 170, 130, p.accent);
		// what the last check found
		std::string found;
		if (!applying && !updated)
		{
			if (onlineNewer()) found = online.pre ? "Newest for the " + handheld + ": " + online.latest + " (a test version)" : "Newest for the " + handheld + ": " + online.latest;
			else if (online.state == "current") found = "Up to date: " + online.latest + " is the newest for the " + handheld;
			else if (online.state == "none") found = "No release for the " + handheld + " yet";
			else if (online.state == "error") found = "The check failed";
		}
		if (!found.empty()) text(fit(found, false, 20, 540), false, 20, 50, 176, p.ink);
		std::string help, notes;
		bool failedDl = !downloading && dlLine.compare(0, 8, "failed: ") == 0;
		if (applying) help = "The new version is being written to the other slot and checked; this one isn't touched. Don't turn the handheld off. It takes a minute or two.";
		else if (updated) help = "The new version is in the other slot and will run from the next restart. A restarts now. If it ever fails to start, Previous version brings this one back.";
		else if (ustatus.compare(0, 6, "failed") == 0) help = "The update wasn't applied: " + (ustatus.size() > 8 ? ustatus.substr(8) : std::string("no reason given")) + ". This version is untouched.";
		else if (usel == 0)
		{
			if (checkJob.running()) help = betaOn() ? "Asking the beta server (bananaos-cfw.dev) which test build is the newest for this handheld..." : "Asking GitHub which version is the newest for this handheld...";
			else if (downloading && dlLine == "verifying") help = "Checking the download against the release's SHA-256...";
			else if (downloading) help = "Downloading to banana/updates on the card. B goes back and the download carries on (this page shows how far it is); A cancels it, and the next Download carries on from where it stopped.";
			else if (failedDl) help = "The download failed: " + dlLine.substr(8) + ".";
			else if (!message.empty()) help = message;
			else if (online.state == "error") help = "The check failed: " + online.error + ".";
			else if (onlineNewer() && onlinePkg() >= 0) help = "Downloaded and checked against the release's SHA-256. A, then A again, writes it to the other slot; this version stays as it is until the restart.";
			else if (onlineNewer())
			{
				help = "A downloads it (" + mb(online.size) + " MB) to banana/updates on the card and checks it; nothing is installed until you choose Install. X checks again.";
				notes = online.notes;
			}
			else if (online.state == "current") help = "This handheld has the newest version. A checks again.";
			else if (online.state == "none" && betaOn()) help = "The beta server has no test build for this handheld.";
			else if (online.state == "none") help = "GitHub has no release for this handheld. With Settings > System > Updates > Test versions left out, only stable versions count, and there are none yet.";
			else if (betaOn()) help = "A asks the beta server (bananaos-cfw.dev, Wi-Fi needed) whether a newer test build is out for this handheld. Nothing is downloaded until you choose Download.";
			else help = "A asks GitHub (Wi-Fi needed) whether a newer version is out for this handheld. Nothing is downloaded until you choose Download.";
		}
		else if (usel == 1)
		{
			if (betaJob.running()) help = "Checking the password with bananaos-cfw.dev...";
			else if (!message.empty()) help = message;
			else if (betaOn()) help = "Two channels: GitHub's releases, or the beta testers' builds on bananaos-cfw.dev. On: the beta builds. A, then A again, turns it off (GitHub again); the password is kept for turning it back on. X twice forgets the password.";
			else if (betaKept()) help = "Two channels: GitHub's releases (now), or the beta testers' builds on bananaos-cfw.dev. A turns the beta channel on again with the password kept on the card; X twice forgets the password.";
			else help = "Two channels: GitHub's releases (now), or the beta testers' builds on bananaos-cfw.dev. A asks for the beta password (once: it is checked with the site, then kept on the card for the updater only).";
		}
		else if (pkgs.empty()) help = "No update packages found. Put a banana-" + (board.empty() ? std::string("<board>") : board) + "-<version>.update.tar from a release in banana/updates on the card (File sharing can copy it over Wi-Fi), then come back here.";
		else
		{
			long long ob = 0;
			int on = oldPkgs(&ob);
			if (armed >= 4000 && armed < 5000) help = "Y again deletes this package from banana/updates on the card (the installed versions aren't touched). Any other button keeps it.";
			else if (armed == 5000) help = "X again removes " + (on == 1 ? std::string("1 package") : std::to_string(on) + " packages") + " (" + mb(ob) + " MB) not newer than the version running now from banana/updates. Any other button keeps them.";
			else if (!message.empty()) help = message;
			else help = "A on a package writes it to the other slot and checks it; the running version stays until the restart. Y deletes the package from the card" +
				(on > 0 ? "; X removes every package not newer than this version (" + (on == 1 ? std::string("1 package, ") : std::to_string(on) + " packages, ") + mb(ob) + " MB)." : ".");
		}
		float hy = found.empty() ? 196 : 214;
		wrapped(help, 20, 50, hy, 540, notes.empty() ? 7 : 4, p.muted);
		if (!notes.empty()) wrapped(notes, 18, 50, hy + 4 * 28 + 6, 540, 4, p.ink);
		be->endScreen();

		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		box("bubble", false, 18, 14, 604, 54);
		text("Update packages", true, 22, 38, 28, p.ink);
		std::string count = std::to_string(pkgs.size()) + (pkgs.size() == 1 ? " package" : " packages");
		float cw = text(count, true, 17, 0, 0, p.muted, false, 0, true);
		text(count, true, 17, 602 - cw, 31, p.muted);
		std::string otag, oact;
		std::string orow = onlineRow(otag, oact);
		for (int r = 0; r < ROWS && utop + r < 2 + (int)pkgs.size(); r++)
		{
			int i = utop + r;
			bool on = i == usel;
			float y = 82 + r * 64;
			box(on ? "pick" : "slot", on, 18, y, 604, 56);
			Color c = on ? p.onPick : p.muted;
			std::string name, tag;
			bool hot;
			if (i == 0) { name = orow; tag = otag; hot = armed == 2000 || downloading; }
			else if (i == 1)
			{
				name = "Beta channel";
				hot = armed == 3000 || betaJob.running();
				tag = betaJob.running() ? "Checking..." : armed == 3000 ? "Press A again" : armed == 3001 ? "Press X again: forget" : betaOn() ? "On" : betaKept() ? "Off (password kept)" : "Off";
			}
			else
			{
				const Pkg& k = pkgs[i - 2];
				name = "Banana " + k.version;
				hot = armed == 1000 + i - 2 || armed == 4000 + i - 2 || (armed == 5000 && pkgOld(k));
				tag = armed == 1000 + i - 2 ? "Press A again" : armed == 4000 + i - 2 ? "Press Y again: delete" : armed == 5000 && pkgOld(k) ? "Press X again: remove" : (k.board == board || board.empty() || k.board == "universal" ? (k.board == "universal" ? std::string("for both handhelds") : "for the " + k.board) : "not for this handheld");
			}
			float tw = tag.empty() ? 0 : text(tag, true, 17, 0, 0, c, false, 0, true);
			text(fit(name, true, 20, 560 - tw - 24), true, 20, 38, y + 16, c);
			if (!tag.empty()) text(tag, true, 17, 586 - tw, y + 18, hot ? (on ? p.onPickAccent : p.accent) : c);
		}
		if (pkgs.empty() && utop == 0) text("Nothing in banana/updates on the card.", true, 20, 38, 226, p.muted);
		float bw = faceWidth("B", "Back");
		if (!applying) face("B", "Back", 18, bw);
		std::string act = updated ? "Restart" : applying ? "" : usel == 0 ? oact
			: usel == 1 ? (betaJob.running() ? "" : !betaOn() ? "Turn on" : armed == 3000 ? "Confirm" : "Turn off")
			: armed == 1000 + usel - 2 ? "Confirm" : "Update";
		if (!act.empty())
		{
			float aw = faceWidth("A", act);
			face("A", act, 622 - aw, aw);
		}
		if (!applying && !updated && !downloading && usel >= 2 && usel - 2 < (int)pkgs.size())
		{
			// Y: delete this package (X, removing every old one, is in the help on the top panel)
			const std::string ya = armed == 4000 + usel - 2 ? "Delete!" : "Delete";
			float yw = faceWidth("Y", ya);
			face("Y", ya, 320 - yw / 2, yw);
		}
		be->endScreen();
	}

	// ---- the credits ------------------------------------------------------------------------------------------------
	std::vector<Settings::Credit> Settings::readCredits()
	{
		const char* env = getenv("BANANA_CREDITS");
		std::ifstream f(env && *env ? env : "/etc/banana/credits.txt");
		std::vector<Credit> r;
		std::string ln, section;
		while (std::getline(f, ln))
		{
			ln = trim(ln);
			if (ln.empty() || ln[0] == '#') continue;
			if (ln[0] == '[' && ln.back() == ']') { section = trim(ln.substr(1, ln.size() - 2)); continue; }
			size_t eq = ln.find('=');
			std::string name = trim(eq == std::string::npos ? ln : ln.substr(0, eq)), title = eq == std::string::npos ? "" : trim(ln.substr(eq + 1));
			if (!name.empty()) r.push_back({ section, name, title });
		}
		return r;
	}

	void Settings::openCredits()
	{
		credits = readCredits();
		crLines.clear();
		std::vector<std::string> secs;
		for (size_t i = 0; i < credits.size(); i++)
		{
			if (secs.empty() || credits[i].section != secs.back())
			{
				secs.push_back(credits[i].section);
				if (!credits[i].section.empty()) crLines.push_back(-1 - (int)i);	// (the heading: its first entry's index)
			}
			crLines.push_back((int)i);
		}
		crSel = 0; crTop = 0;
		if (!cjkLoaded && !lang::active())
		{
			// names in any script: the CJK pixel font (only when no language has it already: replacing the fallback
			// font deadlocks, see change())
			cjkLoaded = true;
			if (auto f = rnds::Font::load(assets + "/fonts/fusion-pixel-12px-proportional-zh_hans.ttf")) rnds::setFallbackFont(f, 12, s);
		}
		page = CREDITS;
	}

	Settings::Result Settings::pressCredits(Key k)
	{
		const int n = (int)credits.size(), VIS = 8;
		if (k == Key::B) { page = LIST; return MOVED; }
		if (k == Key::START) { page = LIST; mOpen = false; return CLOSED; }
		if (!n) return NONE;
		int to = crSel;
		if (k == Key::UP) to = std::max(0, crSel - 1);
		else if (k == Key::DOWN) to = std::min(n - 1, crSel + 1);
		else if (k == Key::L || k == Key::LEFT) to = std::max(0, crSel - (VIS - 1));
		else if (k == Key::R || k == Key::RIGHT) to = std::min(n - 1, crSel + (VIS - 1));
		else return NONE;
		if (to == crSel) return NONE;
		crSel = to;
		// the selected entry's line in view, with its section's heading when it's the section's first
		int line = 0;
		for (size_t i = 0; i < crLines.size(); i++) if (crLines[i] == crSel) line = (int)i;
		int first = line > 0 && crLines[line - 1] == -1 - crSel ? line - 1 : line;
		if (first < crTop) crTop = first;
		if (line >= crTop + VIS) crTop = line - VIS + 1;
		return MOVED;
	}

	void Settings::renderCredits()
	{
		SPal p = pal(light);
		const int VIS = 8;
		const std::string ver = readLine("/etc/banana/version");
		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		box("hero", false, 18, 20, 604, 436);
		icon("gear", 50, 56, 3);
		text("Credits", true, 17, 170, 62, p.muted, true, 1.4f);
		text(fit("BananaOS " + (ver.empty() ? std::string("dev") : ver), true, 30, 420), true, 30, 170, 88, p.ink);
		text("Thank you", true, 22, 170, 130, p.accent);
		if (!credits.empty())
		{
			const Credit& c = credits[crSel];
			if (!c.section.empty()) text(fit(c.section, true, 18, 540), true, 18, 50, 210, p.muted, true, 1.2f);
			text(fit(c.name, true, 30, 540), true, 30, 50, 240, p.ink);
			wrapped(c.title, 22, 50, 290, 540, 4, p.muted);
		}
		be->endScreen();

		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		for (int r = 0; r < VIS && crTop + r < (int)crLines.size(); r++)
		{
			int v = crLines[crTop + r];
			float y = 80 + r * 41;
			if (v < 0)
			{
				// a section's heading: in the accent colour, nothing to pick
				text(fit(credits[-1 - v].section, true, 17, 560), true, 17, 30, y + 12, p.accent, true, 1.2f);
				continue;
			}
			bool on = v == crSel;
			box(on ? "pick" : "slot", on, 18, y, 604, 37);
			Color c = on ? p.onPick : p.ink;
			float tw = credits[v].title.empty() ? 0 : std::min(300.f, text(credits[v].title, false, 17, 0, 0, c, false, 0, true));
			text(fit(credits[v].name, true, 18, 560 - tw - 24), true, 18, 34, y + 9, c);
			if (tw > 0) textFit(credits[v].title, false, 17, 606 - tw, y + 10, tw, on ? p.onPick : p.muted, on);
		}
		box("bubble", false, 18, 14, 604, 54);
		text("Credits", true, 22, 38, 28, p.ink);
		std::string count = std::to_string(credits.empty() ? 0 : crSel + 1) + " / " + std::to_string(credits.size());
		float cw = text(count, true, 17, 0, 0, p.muted, false, 0, true);
		text(count, true, 17, 602 - cw, 31, p.muted);
		float bw = faceWidth("B", "Back");
		face("B", "Back", 18, bw);
		be->endScreen();
	}

	// ---- Home server > Choose games ---------------------------------------------------------------------------------
	void Settings::stopSync()
	{
		if (syncWifiUntil > 0)
		{
			syncWifiUntil = 0;
			std::ofstream(runDir + "/sync.status") << "error stopped\n";
			syncNext = 0;
			message = "Stopped before it started.";
			return;
		}
		// banana-sync's pid (it writes it while a sync runs); it writes "error stopped" itself as it ends
		int pid = atoi(readLine(runDir + "/sync.pid").c_str());
		std::string comm = pid > 0 ? readLine("/proc/" + std::to_string(pid) + "/comm") : "";
		if (pid > 0 && comm == "banana-sync" && kill(pid, SIGTERM) == 0) message = "Stopping the sync. What came already stays on the card; Sync now carries on from there.";
		// (the one this menu started, before it has written sync.pid: through its group, as a pairing is)
		// (it says nothing as it goes, being stopped before it could: the menu says so)
		// (nothing running to stop, the row still saying running: it says stopped all the same, rather than Stop doing
		// nothing)
		else
		{
			if (syncGroup > 0 && groupAlive(syncGroup)) kill(-syncGroup, SIGTERM);
			syncGroup = 0;
			std::ofstream(runDir + "/sync.status") << "error stopped\n";
			syncNext = 0;
			message = "Stopped.";
		}
	}

	void Settings::openPickGames(bool get)
	{
		if (homeServer().empty()) { message = "Not paired yet: Server, above, pairs the handheld."; return; }
		page = PICKGAMES;
		pickGet = get; pickPoll = 0; pickQuery.clear();
		// (the games picked on an earlier visit still watched for: the next run for one picked late still starts)
		pickWasSync |= syncing();
		pickLevel = 0; pickSysSel = 0; pickSel = 0; pickTop = 0; pickDirty = false;
		pickGames.clear(); pickSys.clear(); pickError.clear();
		pickCacheMtime = -1;
		// (Get games: the list kept on the card at once, Wi-Fi or not; X asks the server again. A refresh still
		// running from the last visit carries on, its rows replacing these when it ends)
		if (get && (loadPickCache() || pickRefreshing)) return;
		pickRefreshing = false;
		if (!wifiOn()) { pickError = "Wi-Fi is off: switch it on in Network first."; return; }
		pickLoading = true;
		// (the page left and opened again while its list is still being asked for: that asking is the one waited on.
		// Started again, the new one would first wait for the old to end, the menu standing still meanwhile)
		if (pickJob.running()) return;
		pickJob.start(syncCmd("games") + " 2>/dev/null", sync);
	}

	// Get games' list as banana-sync keeps it on the card, and the file's time (-1: none)
	std::string Settings::pickCachePath() const { return data + "/homesync-server-games.tsv"; }
	static long long mtimeOf(const std::string& path)
	{
		struct stat st;
		return stat(path.c_str(), &st) == 0 ? (long long)st.st_mtime : -1;
	}

	// Get games' list as banana-sync last kept it: only the paired server's (the first line names it). False when there
	// is none to show
	bool Settings::loadPickCache()
	{
		pickCacheMtime = mtimeOf(pickCachePath());
		if (pickCacheMtime < 0) return false;
		std::ifstream f(pickCachePath());
		std::string head;
		std::getline(f, head);
		homeServer();	// (hsPairedUrl read afresh)
		const std::string want = "# " + hsPairedUrl + "\t";
		if (hsPairedUrl.empty() || head.compare(0, want.size(), want) != 0) return false;
		std::stringstream rest;
		rest << f.rdbuf();
		if (!takePickRows(rest.str()).empty() || pickGames.empty()) return false;
		pickListedAt = atof(head.substr(want.size()).c_str());
		pickError.clear();
		pickPoll = 0;	// (what waits, what came and what failed, worked out at the next look, not as they were written)
		fprintf(stderr, "get games: the server's list of %zu games, as kept on the card\n", pickGames.size());
		return true;
	}

	static std::string pickSysName(const std::string& f)
	{
		for (auto& s : HOME_SYSTEMS) if (f == s.id) return s.name;
		return f;
	}

	std::string Settings::takePickRows(const std::string& text)
	{
		// (the cursor on the same system and game after a refresh, wherever they are in the new list)
		std::string atSys = pickSysSel >= 0 && pickSysSel < (int)pickSys.size() ? pickSys[pickSysSel] : "", atKey;
		if (pickLevel == 1) { auto v = pickList(); if (pickSel < (int)v.size()) atKey = pickGames[v[pickSel]].key; }
		std::vector<PickGame> games;
		std::istringstream in(text);
		std::string ln;
		while (std::getline(in, ln))
		{
			if (ln.compare(0, 6, "error ") == 0) return ln.substr(6) == "unpaired" ? "The server doesn't know this handheld any more: pair it again." : "The server's list can't be read: " + ln.substr(6) + ".";
			std::vector<std::string> f;
			size_t a = 0;
			for (size_t b; (b = ln.find('\t', a)) != std::string::npos; a = b + 1) f.push_back(ln.substr(a, b - a));
			f.push_back(ln.substr(a));
			if (f.size() < 6) continue;
			PickGame g; g.sys = f[0]; g.key = f[1]; g.title = f[2]; g.bytes = atoll(f[3].c_str()); g.on = f[4] == "1"; g.there = f[5] == "1";
			games.push_back(g);
		}
		if (pickGet)
		{
			// (Get games: which are on the card looked at now, by each game's first file as after a download, not taken
			// from the list kept at the last sync: a game deleted since can be asked for again. A folder listed once on
			// each card, not a look per game)
			std::map<std::string, std::set<std::string>> dirs;
			auto present = [&](const std::string& path)
			{
				size_t sl = path.rfind('/');
				std::string d = path.substr(0, sl);
				auto it = dirs.find(d);
				if (it == dirs.end())
				{
					it = dirs.emplace(d, std::set<std::string>()).first;
					if (DIR* dp = opendir(d.c_str())) { while (dirent* e = readdir(dp)) it->second.insert(e->d_name); closedir(dp); }
				}
				return it->second.count(path.substr(sl + 1)) > 0;
			};
			std::string sd2 = readLine(runDir + "/sd2/roms");
			for (auto& g : games) g.there = present(romRoot + "/" + g.key) || (!sd2.empty() && present(sd2 + "/" + g.key));
		}
		// (what failed stays said until the next look)
		std::map<std::string, std::string> failed;
		for (auto& g : pickGames) if (!g.failed.empty()) failed[g.key] = g.failed;
		pickGames = games;
		for (auto& g : pickGames) if (failed.count(g.key)) g.failed = failed[g.key];
		pickSys.clear();
		for (auto& g : pickGames) if (std::find(pickSys.begin(), pickSys.end(), g.sys) == pickSys.end()) pickSys.push_back(g.sys);
		std::sort(pickSys.begin(), pickSys.end(), [](const std::string& a, const std::string& b) { return pickSysName(a) < pickSysName(b); });
		if (pickSysSel >= 0)
		{
			auto it = std::find(pickSys.begin(), pickSys.end(), atSys);
			pickSysSel = it == pickSys.end() ? std::min(pickSysSel, std::max(0, (int)pickSys.size() - 1)) : (int)(it - pickSys.begin());
		}
		if (pickLevel == 1)
		{
			auto v = pickList();
			int at = -1;
			for (size_t i = 0; i < v.size(); i++) if (pickGames[v[i]].key == atKey) at = (int)i;
			pickSel = at >= 0 ? at : std::min(pickSel, std::max(0, (int)v.size() - 1));
			const int VIS = 8;
			if (pickSel < pickTop || pickSel >= pickTop + VIS) pickTop = std::max(0, pickSel - VIS / 2);
		}
		return "";
	}

	bool Settings::pollPickGames()
	{
		std::string out;
		// Get games: the download list looked at again each second; a game gone from it came (its download failed: still
		// on it, for the next sync)
		if (page == PICKGAMES && pickGet && !pickLoading && now >= pickPoll)
		{
			pickPoll = now + 1000;
			auto q = readGetList();
			std::map<std::string, std::string> why;
			for (auto& l : readListFile(data + "/homesync-get-failed.txt")) { size_t t = l.find('\t'); if (t != std::string::npos) why[l.substr(0, t)] = l.substr(t + 1); }
			bool changed = false;
			for (auto& g : pickGames)
			{
				bool on = q.count(g.key) > 0;
				// (off the list: it came, or a file of the owner's is at its path, or the server no longer has it)
				if (g.on && !on) { g.there = gameOnCard(g.key); changed = true; }
				if (g.on != on) { g.on = on; changed = true; }
				std::string w = on && why.count(g.key) ? why[g.key] : "";
				if (g.failed != w) { g.failed = w; changed = true; }
			}
			if (changed) return true;
		}
		// (Get games: the kept list read again when a sync rewrote it)
		if (page == PICKGAMES && pickGet && !pickLoading && !pickRefreshing && now >= pickCacheAt)
		{
			pickCacheAt = now + 1000;
			long long m = mtimeOf(pickCachePath());
			if (m >= 0 && m != pickCacheMtime && loadPickCache()) return true;
		}
		if ((!pickLoading && !pickRefreshing) || !pickJob.take(out)) return false;
		if (pickRefreshing)
		{
			// a refresh (X): the kept list stays up if it didn't work, with why
			pickRefreshing = false;
			std::vector<PickGame> keep = pickGames;
			std::vector<std::string> keepSys = pickSys;
			std::string why = takePickRows(out);
			if (why.empty() && pickGames.empty()) why = "The server listed no games.";
			if (!why.empty()) { pickGames = keep; pickSys = keepSys; message = "Couldn't refresh. " + why; fprintf(stderr, "get games: refresh failed\n"); return true; }
			pickListedAt = (double)time(nullptr);
			pickCacheMtime = mtimeOf(pickCachePath());
			pickPoll = 0;
			message.clear();
			fprintf(stderr, "get games: refreshed, %zu games\n", pickGames.size());
			return true;
		}
		pickLoading = false;
		pickError = takePickRows(out);
		if (pickError.empty() && !pickGames.empty())
		{
			pickListedAt = (double)time(nullptr);
			pickCacheMtime = mtimeOf(pickCachePath());
		}
		if (pickError.empty() && pickGames.empty()) pickError = "The server has no games for this handheld's systems.";
		return true;
	}

	// a sync that ended without having read the download list since a game was asked for on Get games' last visit (asked
	// as it was finishing): started again, once for each such game, on whichever page of Settings is up. Every sync
	// takes a game it tried off the list or says why it didn't come, so a game with neither is one no sync has tried
	bool Settings::pollGetRestart()
	{
		if (pickAsked.empty() || now < getRestartAt) return false;
		getRestartAt = now + 1000;
		// (picked for a server this handheld no longer pairs with, Forget or a pairing since: nothing to start for them)
		homeServer();
		if (hsPairedUrl != pickServer) { pickAsked.clear(); pickRestarted.clear(); pickWasSync = false; return false; }
		const bool sy = syncing();
		// (no sync running and none since the last look: none ended that could have missed them, and none will be
		// started here, so nothing is left to watch for. A sync running: looked at once it ends)
		if (!pickWasSync && !sy) { pickAsked.clear(); return false; }
		if (sy) { pickWasSync = true; return false; }
		auto q = readGetList();
		std::set<std::string> failed;
		for (auto& l : readListFile(data + "/homesync-get-failed.txt")) failed.insert(l.substr(0, l.find('\t')));
		bool again = false;
		for (auto& k : pickAsked)
			if (q.count(k) && !failed.count(k) && pickRestarted.insert(k).second) again = true;
		// (and each game done with: come or taken back (off the list), failed (A tries it again), or started again once
		// already. Settings stops waking for them when none is left)
		for (auto it = pickAsked.begin(); it != pickAsked.end();)
			if (!q.count(*it) || failed.count(*it) || (pickRestarted.count(*it) && !again)) it = pickAsked.erase(it); else ++it;
		pickWasSync = again && startSync(true);
		return again;
	}

	// Get games' download list, under the lock banana-sync takes it under (get.lock in the run folder): a sync takes each
	// game off as it comes while the page adds them
	std::set<std::string> Settings::readGetList() const
	{
		auto v = readListFile(data + "/homesync-get.txt");
		return std::set<std::string>(v.begin(), v.end());
	}
	bool Settings::editGetList(const std::string& key, bool add)
	{
		std::set<std::string> drop;
		if (!add) drop.insert(key);
		return bsync::editGetList(data, runDir, add ? std::vector<std::string>{ key } : std::vector<std::string>{}, drop, &getWaiting);
	}
	// a game's file on either card (the second's roms folder as the sd2 script names it), by its roms-relative path
	bool Settings::gameOnCard(const std::string& rel) const
	{
		if (access((romRoot + "/" + rel).c_str(), F_OK) == 0) return true;
		std::string sd2 = readLine(runDir + "/sd2/roms");
		return !sd2.empty() && access((sd2 + "/" + rel).c_str(), F_OK) == 0;
	}

	std::vector<int> Settings::pickList() const
	{
		std::vector<int> v;
		if (pickSysSel < -1 || pickSysSel >= (int)pickSys.size()) return v;
		auto low = [](std::string t) { for (char& ch : t) ch = (char)tolower((unsigned char)ch); return t; };
		const std::string q = low(pickQuery);
		for (size_t i = 0; i < pickGames.size(); i++)
		{
			const PickGame& g = pickGames[i];
			if (pickSysSel >= 0 && g.sys != pickSys[pickSysSel]) continue;
			if (!q.empty() && low(g.title).find(q) == std::string::npos && low(g.key).find(q) == std::string::npos) continue;
			v.push_back((int)i);
		}
		return v;
	}

	void Settings::savePickGames()
	{
		if (!pickDirty || pickGet) return;
		std::string tmp = data + "/homesync-games.txt.new";
		{
			std::ofstream f(tmp);
			f << "# Home server > Choose games: the games to sync (Games to sync: Chosen), their first file on the server\n";
			for (auto& g : pickGames) if (g.on) f << g.key << "\n";
		}
		rename(tmp.c_str(), (data + "/homesync-games.txt").c_str());
		::sync();
		pickDirty = false;
	}

	Settings::Result Settings::pressPickGames(Key k)
	{
		const int VIS = 8;
		if (k == Key::X && pickGet)
		{
			// Get games: the server asked for its games again, the kept list up meanwhile (or, with none to show, asked
			// afresh)
			if (pickLoading || pickRefreshing) return NONE;
			if (pickGames.empty()) { openPickGames(true); return MOVED; }
			if (!wifiOn()) { message = "Wi-Fi is off: switch it on in Network first."; return MOVED; }
			pickRefreshing = true;
			message.clear();
			pickJob.start(syncCmd("games") + " 2>/dev/null", sync);
			fprintf(stderr, "get games: refreshing\n");
			return MOVED;
		}
		if (k == Key::START) { savePickGames(); page = LIST; mOpen = false; return CLOSED; }
		if (k == Key::B && pickGet)
		{
			// (a search taken away first; one of every system's, back to the systems)
			if (!pickQuery.empty())
			{
				pickQuery.clear(); pickSel = 0; pickTop = 0;
				if (pickSysSel < 0) { pickSysSel = 0; pickLevel = 0; }
				return MOVED;
			}
			if (pickLevel == 1) { pickLevel = 0; return MOVED; }
			page = LIST;
			int on = 0; for (auto& g : pickGames) on += g.on;
			if (on) message = std::to_string(on) + (on == 1 ? " game waits" : " games wait") + " to download: Sync now brings them, and every sync until they're in.";
			return MOVED;
		}
		if (k == Key::B)
		{
			if (pickLevel == 1) { pickLevel = 0; return MOVED; }
			savePickGames();
			if (pickDirty) return MOVED;
			page = LIST;
			int on = 0; for (auto& g : pickGames) on += g.on;
			if (!pickGames.empty()) message = std::to_string(on) + (on == 1 ? " game" : " games") + " chosen. With Games to sync on Chosen, Sync now brings only those.";
			return MOVED;
		}
		if (pickLoading || pickGames.empty()) return NONE;
		int n = pickLevel == 0 ? (int)pickSys.size() : (int)pickList().size();
		if (n == 0 && (k == Key::UP || k == Key::DOWN || k == Key::L || k == Key::R || k == Key::LEFT || k == Key::RIGHT)) return NONE;	// (a search that found nothing)
		int& sel = pickLevel == 0 ? pickSysSel : pickSel;
		int to = sel;
		if (k == Key::UP) to = std::max(0, sel - 1);
		else if (k == Key::DOWN) to = std::min(n - 1, sel + 1);
		else if (k == Key::L || k == Key::LEFT) to = std::max(0, sel - (VIS - 1));
		else if (k == Key::R || k == Key::RIGHT) to = std::min(n - 1, sel + (VIS - 1));
		else if (k == Key::A && pickGet && pickLevel == 1)
		{
			// a game to download: on the list, and a sync started (one running takes it before it ends, or the next); A
			// again while it waits takes it back. One whose download failed: A tries it again now
			auto v = pickList();
			if (pickSel >= (int)v.size()) return NONE;
			PickGame& g = pickGames[v[pickSel]];
			if (g.there && !g.on) { pickError.clear(); message = "On the card already."; return MOVED; }
			const bool want = !g.on || !g.failed.empty();
			if (!editGetList(g.key, want)) { message = "The download list can't be written: the card may be read-only."; return MOVED; }
			g.on = want;
			g.failed.clear();	// (asked for again: waiting, not the last try's failure)
			if (g.on) { pickAsked.insert(g.key); pickServer = hsPairedUrl; } else { pickAsked.erase(g.key); pickRestarted.erase(g.key); }
			message.clear();
			// (a quick one may be over before the status is read; one running already is watched to its end too, as it may
			// have read the list before this game was on it)
			if (g.on && (syncing() || startSync(true))) pickWasSync = true;
			pickPoll = now + 1000;
			return MOVED;
		}
		else if (k == Key::Y && pickGet)
		{
			// a search: from the systems, of every system's games; in one, of its own
			startEntry(ENTRY_GET_SEARCH, "Get games", pickLevel == 0 || pickSysSel < 0 ? "Search every system" : "Search this system", PICKGAMES, pickQuery);
			return MOVED;
		}
		else if (k == Key::A)
		{
			if (pickLevel == 0) { pickLevel = 1; pickSel = 0; pickTop = 0; message.clear(); return MOVED; }
			auto v = pickList();
			if (pickSel < (int)v.size()) { pickGames[v[pickSel]].on = !pickGames[v[pickSel]].on; pickDirty = true; }
			return MOVED;
		}
		else if (k == Key::X)
		{
			// all of the system's games ticked, or (all ticked already) none
			if (pickLevel == 0) { pickSel = 0; pickTop = 0; }
			int keep = pickLevel; pickLevel = 1;
			auto v = pickList();
			pickLevel = keep;
			bool all = true;
			for (int i : v) all = all && pickGames[i].on;
			for (int i : v) pickGames[i].on = !all;
			pickDirty = pickDirty || !v.empty();
			return MOVED;
		}
		else return NONE;
		if (to == sel) return NONE;
		sel = to;
		if (pickLevel == 1) { if (sel < pickTop) pickTop = sel; if (sel >= pickTop + VIS) pickTop = sel - VIS + 1; }
		return MOVED;
	}

	void Settings::renderPickGames()
	{
		SPal p = pal(light);
		const int VIS = 8;
		// (a game under a megabyte, as most of the Game Boy's are, in KB rather than a row of "0 MB")
		auto size = [](long long b) { char t[32]; if (b >= (1LL << 30)) snprintf(t, sizeof t, "%.1f GB", b / 1073741824.0); else if (b > 0 && b < (1LL << 20)) snprintf(t, sizeof t, "%lld KB", (b + 512) >> 10); else snprintf(t, sizeof t, "%lld MB", (b + 524288) >> 20); return std::string(t); };
		auto sysName = pickSysName;
		long long chosenBytes = 0; int chosenN = 0;
		for (auto& g : pickGames) if (g.on) { chosenBytes += g.bytes; chosenN++; }
		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		box("hero", false, 18, 20, 604, 436);
		icon("phone", 50, 56, 3);
		text("Home server", true, 17, 170, 62, p.muted, true, 1.4f);
		text(pickGet ? "Get games" : "Choose games", true, 30, 170, 88, p.ink);
		if (!pickGet || chosenN > 0)	// (Get games: said once a game waits)
			text(fit(std::to_string(chosenN) + (chosenN == 1 ? " game " : " games ") + (pickGet ? "waiting, " : "chosen, ") + size(chosenBytes), true, 22, 420), true, 22, 170, 130, p.accent);
		std::string help = pickLoading ? "Asking the server for its games..." : !pickError.empty() ? pickError
			: pickGet && !message.empty() ? message
			: pickGet ? (pickLevel == 0 ? "A opens a system. Y searches every system. X gets the server's list again."
				: !pickQuery.empty() ? "A downloads a game, or cancels one waiting. L and R jump a page. B clears the search."
				: "A downloads a game, or cancels one waiting. Y searches this system. L and R jump a page.")
			: pickLevel == 0 ? "A opens a system. X ticks all of its games, or unticks them when all are ticked. B saves and goes back."
			: "A ticks or unticks a game. X: all of this system's, or none. L and R jump a page. Games already on the card say so. B goes back to the systems.";
		// (while a sync runs, its bar in the help's place, the chips saying what A and X do; a message or an error still
		// shown above it)
		const bool bar = pickGet && syncing();
		const bool said = !pickLoading && (!pickError.empty() || (pickGet && !message.empty()));
		if (!bar || said) wrapped(help, 20, 50, 196, 540, bar ? 2 : 6, p.muted);
		if (bar) syncBar(50, said ? 262 : 214, 540);	// (the sync bringing them, as the Sync row shows it)
		if (pickLevel == 1 && !pickGames.empty())
		{
			auto v = pickList();
			if (pickSel < (int)v.size())
			{
				const PickGame& g = pickGames[v[pickSel]];
				text(fit(g.title, true, 24, 540), true, 24, 50, 340, p.ink);
				std::string st = pickGet ? (!g.failed.empty() ? " · didn't come" : g.on ? " · waiting to download" : g.there ? " · on the card" : "") : std::string(g.there ? " · on the card" : "") + (g.on ? " · chosen" : "");
				text(fit((pickSysSel < 0 ? sysName(g.sys) + " · " : std::string()) + size(g.bytes) + st, false, 20, 540), false, 20, 50, 378, p.muted);
				// (why, as the sync said it: the next sync tries again, A takes it off the list)
				if (pickGet && !g.failed.empty()) text(fit(g.failed + ". The next sync tries again.", false, 18, 540), false, 18, 50, 408, Color::hex(0xff8a96));
			}
		}
		be->endScreen();

		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		box("bubble", false, 18, 14, 604, 54);
		std::string head = pickLevel == 0 ? std::string("Systems") : pickSysSel < 0 ? std::string("Every system") : sysName(pickSys[pickSysSel]);
		if (pickLevel == 1 && !pickQuery.empty()) head += ": \"" + pickQuery + "\"";
		text(fit(head, true, 22, 420), true, 22, 38, 28, p.ink);
		if (pickLoading) text("Loading...", true, 20, 38, 226, p.muted);
		else if (pickLevel == 0)
		{
			// (Get games: how old the list is, kept on the card; X asks again)
			if (pickGet && (pickRefreshing || pickListedAt > 0))
			{
				long long age = std::max(0LL, (long long)time(nullptr) - (long long)pickListedAt);
				std::string when = pickRefreshing ? "Refreshing..." : age < 60 ? "Listed just now"
					: age < 3600 ? "Listed " + std::to_string(age / 60) + " min ago"
					: age < 86400 * 2 ? "Listed " + std::to_string(age / 3600) + " h ago" : "Listed " + std::to_string(age / 86400) + " days ago";
				float ww = text(when, true, 17, 0, 0, p.muted, false, 0, true);
				text(when, true, 17, 602 - ww, 31, p.muted);
			}
			int top = std::max(0, std::min(pickSysSel - VIS + 1, (int)pickSys.size() - VIS));
			top = std::max(0, std::min(top, pickSysSel));
			for (int r = 0; r < VIS && top + r < (int)pickSys.size(); r++)
			{
				int i = top + r; bool on = i == pickSysSel;
				int all = 0, ch = 0, in = 0; long long b = 0;
				for (auto& g : pickGames) if (g.sys == pickSys[i]) { all++; in += g.there; if (g.on) { ch++; b += g.bytes; } }
				float y = 80 + r * 41;
				box(on ? "pick" : "slot", on, 18, y, 604, 37);
				Color c = on ? p.onPick : p.ink;
				std::string tag = pickGet ? std::to_string(all) + (all == 1 ? " game" : " games") + (in ? ", " + std::to_string(in) + " on card" : std::string()) + (ch ? ", " + std::to_string(ch) + " waiting" : std::string())
					: std::to_string(ch) + " of " + std::to_string(all) + (ch ? ", " + size(b) : std::string());
				float tw = text(tag, true, 17, 0, 0, c, false, 0, true);
				text(fit(sysName(pickSys[i]), true, 18, 560 - tw - 24), true, 18, 34, y + 9, c);
				text(tag, true, 17, 606 - tw, y + 10, on ? p.onPick : p.muted);
			}
		}
		else
		{
			auto v = pickList();
			// (nothing to show: a search finding nothing)
			if (v.empty() && !pickGames.empty())
				wrapped(!pickQuery.empty() ? "No games match \"" + pickQuery + "\"." : "No games here.", 20, 38, 100, 564, 3, p.muted);
			for (int r = 0; r < VIS && pickTop + r < (int)v.size(); r++)
			{
				const PickGame& g = pickGames[v[pickTop + r]];
				bool on = pickTop + r == pickSel;
				float y = 80 + r * 41;
				box(on ? "pick" : "slot", on, 18, y, 604, 37);
				Color c = on ? p.onPick : p.ink;
				std::string tag = pickGet ? (!g.failed.empty() ? "Failed" : g.on ? "Waiting" : g.there ? "On card" : size(g.bytes))
					: g.on ? (g.there ? "Sync · on card" : "Sync") : (g.there ? "On card" : "");
				float tw = tag.empty() ? 0 : text(tag, true, 17, 0, 0, c, false, 0, true);
				if (pickGet && !g.failed.empty() && tw > 0)
				{
					text(fit(g.title, true, 18, 560 - tw - 24), true, 18, 34, y + 9, c);
					text(tag, true, 17, 606 - tw, y + 10, on ? p.onPick : Color::hex(0xff8a96));
					continue;
				}
				if (pickGet) text(fit(g.title, true, 18, 560 - tw - 24), true, 18, 34, y + 9, g.there && !g.on && !on ? p.muted : g.on && !on ? p.accent : c);
				else
				{
					text(g.on ? "[x]" : "[ ]", true, 18, 34, y + 9, g.on ? (on ? p.onPickAccent : p.accent) : c);
					text(fit(g.title, true, 18, 520 - tw - 24), true, 18, 74, y + 9, c);
				}
				if (tw > 0) text(tag, true, 17, 606 - tw, y + 10, on ? p.onPick : p.muted);
			}
			std::string count = std::to_string(v.empty() ? 0 : pickSel + 1) + " / " + std::to_string(v.size());
			float cw = text(count, true, 17, 0, 0, p.muted, false, 0, true);
			text(count, true, 17, 602 - cw, 31, p.muted);
		}
		float bw = faceWidth("B", "Back");
		face("B", "Back", 18, bw);
		// (Get games with nothing to show, the server's list not read: X asks again)
		if (pickGet && !pickLoading && pickGames.empty()) { float xw = faceWidth("X", "Refresh"); face("X", "Refresh", 18 + bw + 12, xw); }
		if (!pickLoading && !pickGames.empty())
		{
			std::string xa = "All / none", aa = pickLevel == 0 ? "Open" : "Tick";
			if (pickGet)
			{
				auto v = pickList();
				const PickGame* g = pickLevel == 1 && pickSel < (int)v.size() ? &pickGames[v[pickSel]] : nullptr;
				xa = pickRefreshing ? "Refreshing" : "Refresh";
				aa = pickLevel == 0 ? "Open" : !g ? "" : g->on && !g->failed.empty() ? "Try again" : g->on ? "Cancel" : g->there ? "" : "Get";
			}

			float xw = faceWidth("X", xa), aw = faceWidth("A", aa);
			if (pickGet)
			{
				// (B, Y search and X in a row from the left, A on the right)
				float yx = 18 + faceWidth("B", "Back") + 12, yw = faceWidth("Y", "Search");
				face("Y", "Search", yx, yw);
				face("X", xa, yx + yw + 12, xw);
			}
			else face("X", xa, 320 - xw / 2, xw);
			if (!aa.empty()) face("A", aa, 622 - aw, aw);
		}
		be->endScreen();
	}

	// ---- Home server > Saves -----------------------------------------------------------------------------------------
	static std::string saveName(const std::string& path)
	{
		size_t s = path.rfind('/');
		std::string n = s == std::string::npos ? path : path.substr(s + 1);
		size_t d = n.rfind('.');
		return d == std::string::npos || d == 0 ? n : n.substr(0, d);
	}
	void Settings::savesRun(const std::string& args, bool act)
	{
		savesBusy = true; savesAct = act;
		savesJob.start(syncCmd(args) + " 2>/dev/null", sync);
	}
	void Settings::openSaves()
	{
		page = SAVES;
		if (savesBusy) return;	// (a choice still running, left and come back to: its result comes here. A new job would wait for it, the menu frozen)
		savesLevel = 0; savesGame = 0; savesSel = 0; savesTop = 0;
		saveGames.clear(); savesMsg.clear();
		savesRun("saves", false);
	}
	bool Settings::pollSaves()
	{
		std::string out;
		if (!savesBusy || !savesJob.take(out)) return false;
		savesBusy = false;
		if (savesAct)
		{
			// (a choice's one line, the last; then the list again, which shows what came of it)
			size_t e = out.find_last_not_of('\n'), b = e == std::string::npos ? 0 : out.rfind('\n', e);
			std::string last = e == std::string::npos ? "" : out.substr(b == std::string::npos ? 0 : b + 1, e - (b == std::string::npos ? 0 : b + 1) + 1);
			// (banana-sync's reason goes to the log; the list read again shows where the save stands)
			if (last != "ok") fprintf(stderr, "saves: %s\n", last.empty() ? "no answer" : last.c_str());
			savesMsg = last == "ok" ? "Done." : "Not done.";
			savesRun("saves", false);
			return true;
		}
		auto q = gamesync::shellQuote;
		std::vector<SaveGame> games;
		auto game = [&](const std::string& rel) -> SaveGame&
		{
			for (auto& g : games) if (g.rel == rel) return g;
			games.push_back({ rel, "", "", {} });
			return games.back();
		};
		auto bytes = [](const std::string& s) { long long b = atoll(s.c_str()); char t[32]; if (b < 0) return std::string("gone"); if (b < 1024) { /* (a translation is the format only while it is one number's: anything else, and the English) */ std::string f = lang::tr("%lld bytes"); size_t at = f.find("%lld"); if (at == std::string::npos || f.find('%') != at || f.find('%', at + 1) != std::string::npos) f = "%lld bytes"; snprintf(t, sizeof t, f.c_str(), b); } else if (b < (1LL << 20)) snprintf(t, sizeof t, "%lld KB", (b + 512) >> 10); else snprintf(t, sizeof t, "%.1f MB", b / 1048576.0); return std::string(t); };
		std::istringstream in(out);
		std::string ln;
		while (std::getline(in, ln))
		{
			std::vector<std::string> f = gamesync::splitTabs(ln);
			if ((f[0] == "conflict" || f[0] == "held") && f.size() >= 14)
			{
				SaveGame& g = game(f[2]);
				const std::string& can = f[11], &kind = f[13];
				std::string rom = f[12].empty() ? "" : " --rom " + q(f[12]);
				// (a choice to make outranks being held: a game's two notes share a line here)
				if (can == "none" && f[0] == "held" && !g.tag.empty()) continue;
				g.tag = can == "none" && f[0] == "held" ? "Held back" : "Conflict";
				// (a fixed line by kind; banana-sync's own reason is in its log)
				if (can == "both")
				{
					// (each piece named, so a translation can place each one; ", from <device>" translated on its own, since the value a
					// placeholder captures never is)
					// (both times in this handheld's time zone: the card's save by its file's time, the server's from its UTC stamp)
					const std::string& device = f[8];
					auto stamp = [](time_t t) { struct tm tm; char b[32]; localtime_r(&t, &tm); strftime(b, sizeof b, ", %Y-%m-%d %H:%M", &tm); return std::string(b); };
					struct stat st;
					struct tm sv = {};
					std::string here = bytes(f[5]) + (::stat((data.substr(0, data.rfind('/')) + "/" + f[2]).c_str(), &st) == 0 ? stamp(st.st_mtime) : ""),
						server = bytes(f[7]), from = device.empty() ? "" : lang::tr(", from " + device),
						when = f[9].size() >= 19 && strptime(f[9].c_str(), "%Y-%m-%dT%H:%M:%S", &sv) ? stamp(timegm(&sv)) : "";
					g.detail = "This handheld: " + here + ". The server: " + server + from + when + ". The one not chosen stays in the vault.";
				}
				else if (kind == "both") g.detail = "Changed here and on the server. The next sync that reaches the server fetches its copy to choose from.";
				else if (kind == "gone") g.detail = "Missing or blank here since the last sync. Nothing is put back by itself.";
				else if (kind == "ds") g.detail = "DraStic's and BananaDS's saves differ. Starting the game brings them together.";
				else if (kind == "unread") g.detail = "DraStic's save here can't be read. The game isn't synced until it can.";
				else g.detail = "The server's save is in a format or size this handheld can't use. It stays on the server.";
				std::vector<SaveAct> acts;
				if (can == "both") acts.push_back({ "Keep this handheld's", "resolve " + q(f[1]) + " card" + rom });
				if (can == "both" || can == "server") acts.push_back({ "Use the server's", "resolve " + q(f[1]) + " server" + rom });
				g.acts.insert(g.acts.begin(), acts.begin(), acts.end());
			}
			else if (f[0] == "kept" && f.size() >= 4)
			{
				std::string name = f[2].substr(f[2].rfind('/') + 1), when = name.size() > 15 && name[8] == 'T' ? name.substr(0, 4) + "-" + name.substr(4, 2) + "-" + name.substr(6, 2) + " " + name.substr(9, 2) + ":" + name.substr(11, 2) : lang::tr("Last good");
				game(f[1]).acts.push_back({ "Restore " + when + " (" + bytes(f[3]) + ")", "restore " + q(f[2]) });
			}
		}
		saveGames = games;
		fprintf(stderr, "saves: the list read, %zu games\n", saveGames.size());	// (what a test of the page waits for)
		// (the game open stays the one open: positions move as a game settles, and the next A must not land on another's.
		// Settled and gone from the list, back to the list)
		int at = -1;
		for (size_t i = 0; i < saveGames.size(); i++) if (saveGames[i].rel == savesOpen) at = (int)i;
		if (savesLevel == 1 && at < 0) savesLevel = 0;
		if (at >= 0 && savesLevel == 1) savesGame = at;
		savesGame = std::min(savesGame, std::max(0, (int)saveGames.size() - 1));
		savesSel = saveGames.empty() ? 0 : std::max(0, std::min(savesSel, (int)saveGames[savesGame].acts.size() - 1));
		savesTop = std::min(savesTop, savesSel);
		return true;
	}
	Settings::Result Settings::pressSaves(Key k)
	{
		const int VIS = 8;
		if (k == Key::START) { page = LIST; mOpen = false; return CLOSED; }
		if (k == Key::B)
		{
			if (savesLevel == 1) { savesLevel = 0; savesMsg.clear(); return MOVED; }
			page = LIST;
			return MOVED;
		}
		if (savesBusy || saveGames.empty()) return NONE;
		int n = savesLevel == 0 ? (int)saveGames.size() : (int)saveGames[savesGame].acts.size();
		if (n == 0) return NONE;	// (a game held with nothing to choose and no kept copy)
		int& sel = savesLevel == 0 ? savesGame : savesSel;
		int to = sel;
		if (k == Key::UP) to = std::max(0, sel - 1);
		else if (k == Key::DOWN) to = std::min(n - 1, sel + 1);
		else if (k == Key::L || k == Key::LEFT) to = std::max(0, sel - (VIS - 1));
		else if (k == Key::R || k == Key::RIGHT) to = std::min(n - 1, sel + (VIS - 1));
		else if (k == Key::A)
		{
			if (savesLevel == 0) { savesLevel = 1; savesOpen = saveGames[savesGame].rel; savesSel = 0; savesTop = 0; savesMsg.clear(); return MOVED; }
			if (sel < n) { savesMsg = "Working..."; savesRun(saveGames[savesGame].acts[sel].args, true); }
			return MOVED;
		}
		else return NONE;
		if (to == sel) return NONE;
		sel = to;
		int& top = savesTop;
		if (sel < top) top = sel;
		if (sel >= top + VIS) top = sel - VIS + 1;
		return MOVED;
	}
	void Settings::renderSaves()
	{
		SPal p = pal(light);
		const int VIS = 8;
		bool one = savesLevel == 1 && savesGame < (int)saveGames.size();
		be->beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		box("hero", false, 18, 20, 604, 436);
		icon("phone", 50, 56, 3);
		text("Home server", true, 17, 170, 62, p.muted, true, 1.4f);
		text("Saves", true, 30, 170, 88, p.ink);
		std::string help = !savesMsg.empty() ? savesMsg : savesBusy ? "Reading the card..." : saveGames.empty() ? "Nothing here: no conflicts, nothing held, and no kept copies."
			: one ? (saveGames[savesGame].detail.empty() ? std::string("A puts a kept copy back, and the save it replaces is kept too. The next sync sends it.") : saveGames[savesGame].detail)
			: "A opens a game. A conflict stays as it is until you settle it: nothing is lost meanwhile.";
		wrapped(help, 20, 50, 196, 540, 6, p.muted);
		be->endScreen();

		be->beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		box("bubble", false, 18, 14, 604, 54);
		text(fit(one ? saveName(saveGames[savesGame].rel) : std::string("Games"), true, 22, 560), true, 22, 38, 28, p.ink);
		int n = saveGames.empty() ? 0 : one ? (int)saveGames[savesGame].acts.size() : (int)saveGames.size();
		int sel = one ? savesSel : savesGame;
		int top = std::max(0, std::min(sel, std::min(savesTop, n - 1)));
		if (sel >= top + VIS) top = sel - VIS + 1;
		for (int r = 0; r < VIS && top + r < n; r++)
		{
			bool on = top + r == sel;
			float y = 80 + r * 41;
			box(on ? "pick" : "slot", on, 18, y, 604, 37);
			Color c = on ? p.onPick : p.ink;
			std::string label = one ? saveGames[savesGame].acts[top + r].label : saveName(saveGames[top + r].rel), tag = one ? "" : saveGames[top + r].tag;
			float tw = tag.empty() ? 0 : text(tag, true, 17, 0, 0, c, false, 0, true);
			text(fit(label, true, 18, 560 - tw - 24), true, 18, 34, y + 9, c);
			if (tw > 0) text(tag, true, 17, 606 - tw, y + 10, on ? p.onPick : p.muted);
		}
		float bw = faceWidth("B", "Back");
		face("B", "Back", 18, bw);
		if (n > 0 && !savesBusy)
		{
			std::string aa = one ? "Choose" : "Open";
			float aw = faceWidth("A", aa);
			face("A", aa, 622 - aw, aw);
		}
		be->endScreen();
	}

	// ---- the theme gallery ----------------------------------------------------------------------------------------
	std::string Settings::thumbFile(const std::string& value, bool bottom) const
	{
		std::string own = bottom ? "" : themePreview(value);
		if (!own.empty()) return own;
		// named by the theme and what it is now: its file's size and time, and banana-ui's version (Dark, Light and
		// Carts change with it)
		std::string id = value;
		for (auto& c : id) if (!isalnum((unsigned char)c) && c != '-' && c != '_') c = '_';
		std::string what = value + "|" + readLine("/etc/banana/version");
		struct stat st;
		std::string tp = themePath(value);
		if (!tp.empty() && stat(tp.c_str(), &st) == 0) what += "|" + std::to_string((long long)st.st_size) + "|" + std::to_string((long long)st.st_mtime);
		uint32_t h = 2166136261u;
		for (unsigned char c : what) h = (h ^ c) * 16777619u;
		char hx[16];
		snprintf(hx, sizeof hx, "%08x", h);
		return data + "/themes/.thumbs/" + id + "-" + hx + (bottom ? "-bot.png" : "-top.png");
	}

	rnds::TexPtr Settings::thumb(const std::string& value, bool bottom)
	{
		std::string f = thumbFile(value, bottom);
		struct stat st;
		if (stat(f.c_str(), &st) != 0) return nullptr;
		std::string key = f + "|" + std::to_string((long long)st.st_mtime);
		auto it = thumbTex.find(key);
		if (it != thumbTex.end()) return it->second;
		rnds::Bitmap b = rnds::decodeFile(f);
		rnds::TexPtr t = b.empty() ? nullptr : be->upload(b, true);
		if (thumbTex.size() > 64) thumbTex.clear();
		thumbTex[key] = t;
		return t;
	}

	// the pictures not made yet, one theme after the other in the background: banana-ui itself, headless, on the
	// card's games with that theme set (in a settings.conf of its own), its home screen after the start
	void Settings::startThumbs()
	{
		if (thumbJob.running()) return;
		auto q = gamesync::shellQuote;
		char exe[4096];
		ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
		if (n <= 0) return;
		exe[n] = 0;
		std::string cmd;
		const std::string dir = data + "/themes/.thumbs";
		for (auto& v : thValues)
		{
			std::string top = thumbFile(v, false), bot = thumbFile(v, true);
			if (access(top.c_str(), F_OK) == 0 && access(bot.c_str(), F_OK) == 0) continue;
			bool ownTop = top.compare(0, dir.size() + 1, dir + "/") != 0;	// the theme's own picture: never written over
			std::string id = bot.substr(dir.size() + 1, bot.size() - dir.size() - 1 - 17);	// (less "-<8 hex>-bot.png")
			cmd += "mkdir -p \"$D/x\" && printf 'theme = %s\\n' " + q(v) + " > \"$D/x/settings.conf\" && timeout 40 " + q(exe) +
				" --headless \"$D/x/\" --size 640x480 " + thumbArgs + " --data \"$D/x\" --script 'home 0; wait 1500; shot s' >/dev/null 2>&1 && " +
				"mkdir -p " + q(dir) + " && rm -f " + q(dir + "/" + id) + "-????????-???.png; " +
				(ownTop ? std::string() : "mv \"$D/x/s-top.png\" " + q(top) + "; ") + "mv \"$D/x/s-bot.png\" " + q(bot) + "; rm -rf \"$D/x\"; ";
		}
		if (cmd.empty()) return;
		thumbJob.start("D=$(mktemp -d) && { " + cmd + "rm -rf \"$D\"; }", sync);
		thumbPoll = now + 1000;
	}

	void Settings::openThemes()
	{
		for (auto& it : items)
			if (it.key == "theme") { load(it); thNames = it.names; thValues = it.values; thSel = std::max(0, it.at); }
		thTop = std::max(0, thSel / 3 - 1) * 3;
		page = THEMES;
		message.clear();
		startThumbs();
	}

	Settings::Result Settings::pressThemes(Key k)
	{
		int n = (int)thValues.size();
		if (!n) { page = LIST; return MOVED; }
		switch (k)
		{
		case Key::LEFT: case Key::RIGHT: thSel = (thSel + (k == Key::LEFT ? n - 1 : 1)) % n; break;
		case Key::UP: if (thSel >= 3) thSel -= 3; else return NONE; break;
		case Key::DOWN: if (thSel + 3 < n) thSel += 3; else if (thSel / 3 < (n - 1) / 3) thSel = n - 1; else return NONE; break;
		case Key::A:
			for (auto& it : items)
				if (it.key == "theme")
				{
					if (it.at == thSel) return NONE;
					it.at = thSel;
					save(it);
					setVariant(it.values[thSel]);
					for (auto& x : items) if (x.key == "accent") load(x);
					return THEME;
				}
			return NONE;
		case Key::B: page = LIST; return MOVED;
		case Key::START: page = LIST; mOpen = false; return CLOSED;
		default: return NONE;
		}
		if (thSel < thTop) thTop = thSel / 3 * 3;
		if (thSel >= thTop + 6) thTop = (thSel / 3 - 1) * 3;
		return MOVED;
	}

	Settings::Result Settings::touchThemes(float cx, float cy)
	{
		if (downY >= 418 && downY <= 466) return pressThemes(downX < 320 ? Key::B : Key::A);
		for (int i = thTop; i < thTop + 6 && i < (int)thValues.size(); i++)
		{
			float x = 18 + (i % 3) * 204, y = 82 + ((i - thTop) / 3) * 166;
			if (cx < x || cx > x + 196 || cy < y || cy > y + 158) continue;
			if (i != thSel) { thSel = i; return MOVED; }
			return pressThemes(Key::A);
		}
		return NONE;
	}

	void Settings::renderThemes()
	{
		SPal p = pal(light);
		int cur = -1;
		for (auto& it : items) if (it.key == "theme") cur = it.at;
		const std::string& v = thValues.empty() ? std::string() : thValues[thSel];
		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		box("hero", false, 18, 20, 604, 436);
		icon("picture", 50, 56, 3);
		text("Theme", true, 17, 170, 62, p.muted, true, 1.4f);
		if (!thNames.empty()) text(fit(thNames[thSel], true, 30, 420), true, 30, 170, 88, p.ink);
		text(thSel == cur ? "In use" : "A uses it", true, 20, 170, 130, p.accent);
		// its two screens side by side, as its home looks
		for (int b = 0; b < 2; b++)
		{
			float x = 44 + b * 284, y = 196, w = 268, h = 201;
			be->fill(std::round(X(x - 2)), std::round(X(y - 2)), std::round(X(w + 4)), std::round(X(h + 4)), p.line);
			if (rnds::TexPtr t = v.empty() ? nullptr : thumb(v, b == 1)) be->draw(t, std::round(X(x)), std::round(X(y)), std::round(X(w)), std::round(X(h)), Color(1, 1, 1, 1));
			else text(thumbJob.running() ? "Drawing..." : "No picture", false, 18, x + 70, y + 90, p.muted);
		}
		be->endScreen();

		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		for (int i = thTop; i < thTop + 6 && i < (int)thValues.size(); i++)
		{
			bool on = i == thSel;
			float x = 18 + (i % 3) * 204, y = 82 + ((i - thTop) / 3) * 166;
			box(on ? "pick" : "slot", on, x, y, 196, 158);
			float tx = x + 18, ty = y + 10, tw = 160, th = 120;
			be->fill(std::round(X(tx - 1)), std::round(X(ty - 1)), std::round(X(tw + 2)), std::round(X(th + 2)), p.line);
			if (rnds::TexPtr t = thumb(thValues[i], false)) be->draw(t, std::round(X(tx)), std::round(X(ty)), std::round(X(tw)), std::round(X(th)), Color(1, 1, 1, 1));
			text(fit(thNames[i], true, 16, 176), true, 16, x + 10, y + 134, on ? p.onPick : i == cur ? p.accent : p.muted);
		}
		box("bubble", false, 18, 14, 604, 54);
		text("Themes", true, 22, 38, 28, p.ink);
		std::string count = std::to_string(thSel + 1) + " / " + std::to_string(thValues.size());
		float cw = text(count, true, 17, 0, 0, p.muted, false, 0, true);
		text(count, true, 17, 602 - cw, 31, p.muted);
		float bw = faceWidth("B", "Back");
		face("B", "Back", 18, bw);
		if (thSel != cur) { float aw = faceWidth("A", "Use"); face("A", "Use", 622 - aw, aw); }
		be->endScreen();
	}

	// ---- the language list ---------------------------------------------------------------------------------------
	void Settings::loadCjkFont()
	{
		if (cjkLoaded || lang::active()) return;
		// the CJK pixel font, which the menu reads only for a language that needs it (main.cpp: with another language
		// than English it is read already, and setFallbackFont must not replace it: its old font's destructor waits on
		// the lock setFallbackFont holds): the list and the question show each language's own words
		cjkLoaded = true;
		if (auto f = rnds::Font::load(assets + "/fonts/fusion-pixel-12px-proportional-zh_hans.ttf")) rnds::setFallbackFont(f, 12, s);
	}

	void Settings::openLangPick(bool setup)
	{
		const Item* it = nullptr;
		for (auto& x : items) if (x.key == "language") it = &x;
		if (!it || it->values.empty()) return;
		// the Item's own order (lang::available's: English, then by code) with each file's translators
		langList.clear();
		const auto all = lang::available(assets + "/../lang");
		for (const auto& code : it->values)
		{
			lang::Info in{ code, code, code, "" };
			for (const auto& a : all) if (a.code == code) in = a;
			langList.push_back(in);
		}
		const int cur = setup ? langAt : it->at;
		langPick = std::max(0, std::min((int)langList.size() - 1, cur));
		langTop = std::max(0, std::min(langPick - LANG_VIS / 2, (int)langList.size() - LANG_VIS));
		langPickSetup = setup;
		loadCjkFont();
	}

	Settings::Result Settings::pressLangPick(Key k)
	{
		Item* it = nullptr;
		for (auto& x : items) if (x.key == "language") it = &x;
		const int n = (int)langList.size();
		if (!it || n == 0) { langPick = -1; return MOVED; }
		switch (k)
		{
		case Key::UP: case Key::DOWN: case Key::L: case Key::R:
		{
			// (no wrap: the ends stay put, as a list's do)
			int step = k == Key::UP ? -1 : k == Key::DOWN ? 1 : k == Key::L ? -LANG_VIS : LANG_VIS;
			int to = std::max(0, std::min(n - 1, langPick + step));
			if (to == langPick) return NONE;
			langPick = to;
			if (langPick < langTop) langTop = langPick;
			if (langPick >= langTop + LANG_VIS) langTop = langPick - LANG_VIS + 1;
			return MOVED;
		}
		case Key::A:
		{
			const int took = langPick;
			langPick = -1;
			if (langPickSetup) { langAt = took; return MOVED; }	// (the setup's slide: saved with its Next)
			if (took == it->at) return MOVED;
			langAsk = took;		// asked first (renderLangAsk), in both languages
			langYes = false;
			return MOVED;
		}
		case Key::B: case Key::LEFT: langPick = -1; return MOVED;
		case Key::START:
			langPick = -1;
			if (langPickSetup) return MOVED;
			mOpen = false;
			return CLOSED;
		default: return NONE;
		}
	}

	// the top panel: the picked language in its own words, in English, and who translated it; the bottom: the list
	void Settings::renderLangPick()
	{
		SPal p = pal(light);
		const Item* it = nullptr;
		for (auto& x : items) if (x.key == "language") it = &x;
		if (!it || langPick >= (int)langList.size()) { langPick = -1; return; }
		const int cur = langPickSetup ? langAt : it->at;
		const lang::Info& L = langList[langPick];
		auto raw = [&](const std::string& t, bool medium, float size, float x, float top, const Color& c, bool measure = false)
		{
			rawText = true;
			float w = text(t, medium, size, x, top, c, false, 0, measure);
			rawText = false;
			return w;
		};

		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		box("hero", false, 18, 20, 604, 436);
		icon("gear", 50, 56, 3);
		text("Language", true, 17, 170, 62, p.muted, true, 1.4f);
		raw(fit(L.name, true, 30, 420), true, 30, 170, 88, p.ink);
		if (L.nameEn != L.name) raw(L.nameEn, true, 22, 170, 130, p.accent);
		if (!L.by.empty()) raw(lang::tr("translated by") + " " + L.by, false, 20, 50, 210, p.ink);
		wrapped("The language of the menu and the settings. Lines not yet translated stay in English.", 20, 50, 250, 540, 4, p.muted);
		be->endScreen();

		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		for (int r = 0; r < LANG_VIS && langTop + r < (int)langList.size(); r++)
		{
			const int v = langTop + r;
			const float y = LANG_Y + r * LANG_PITCH;
			const bool on = v == langPick;
			box(on ? "pick" : "slot", on, 18, y, 604, LANG_H);
			const Color c = on ? p.onPick : v == cur ? p.accent : p.ink;
			const lang::Info& x = langList[v];
			const float ew = x.nameEn == x.name ? 0 : std::min(260.f, raw(x.nameEn, false, 18, 0, 0, c, true));
			raw(fit(x.name, true, 22, 540 - ew), true, 22, 38, y + 14, c);
			if (ew > 0) raw(x.nameEn, false, 18, 602 - ew, y + 17, on ? p.onPick : p.muted);
		}
		box("bubble", false, 18, 14, 604, 54);
		text("Language", true, 22, 38, 28, p.ink);
		std::string count = std::to_string(langPick + 1) + " / " + std::to_string(langList.size());
		float cw = text(count, true, 17, 0, 0, p.muted, false, 0, true);
		text(count, true, 17, 602 - cw, 31, p.muted);
		float bw = faceWidth("B", "Back");
		face("B", "Back", 18, bw);
		float aw = faceWidth("A", "OK");
		face("A", "OK", 622 - aw, aw);
		be->endScreen();
	}

	// ---- the language switch, asked first ------------------------------------------------------------------------
	Settings::Result Settings::pressLangAsk(Key k)
	{
		Item* it = nullptr;
		for (auto& x : items) if (x.key == "language") it = &x;
		if (!it || langAsk >= (int)it->values.size()) { langAsk = -1; return MOVED; }
		switch (k)
		{
		case Key::UP: case Key::DOWN: case Key::LEFT: case Key::RIGHT: case Key::L: case Key::R:
			langYes = !langYes;
			return MOVED;
		case Key::A:
			if (!langYes) { langAsk = -1; return MOVED; }
			it->at = langAsk;
			langAsk = -1;
			save(*it);
			return LANGUAGE;	// (the menu starts again in it)
		case Key::B: langAsk = -1; return MOVED;
		case Key::START: langAsk = -1; mOpen = false; return CLOSED;
		default: return NONE;
		}
	}

	// the question on the top panel and No / Yes on the bottom, each line in the language now and, under it, in the
	// one picked (drawn as it is: its own words from its file, not through the menu's language)
	void Settings::renderLangAsk()
	{
		SPal p = pal(light);
		const Item* it = nullptr;
		for (auto& x : items) if (x.key == "language") it = &x;
		if (!it) return;
		const std::string dir = assets + "/../lang", to = it->values[langAsk], toName = it->names[langAsk];
		const std::string fromName = it->names[std::max(0, std::min((int)it->names.size() - 1, it->at))];
		auto here = [&](const std::string& t) { return lang::tr(t); };
		auto there = [&](const std::string& t) { return lang::trIn(dir, to, t); };
		auto raw = [&](const std::string& t, bool medium, float size, float x, float top, const Color& c, bool measure = false)
		{
			rawText = true;
			float w = text(t, medium, size, x, top, c, false, 0, measure);
			rawText = false;
			return w;
		};
		auto centred = [&](const std::string& t, bool medium, float size, float top, const Color& c)
		{
			float w = raw(t, medium, size, 0, 0, c, true);
			raw(t, medium, size, std::round(320 - w / 2), top, c);
		};
		const std::string Q = "Change the menu's language?", N = "No, keep it", Y = "Yes, change it";

		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		box("hero", false, 18, 20, 604, 436);
		centred(here(Q), true, 26, 120, p.ink);
		centred(there(Q), true, 26, 168, p.ink);
		centred(fromName + "  >  " + toName, true, 24, 250, p.accent);
		centred(here("The menu starts again in the new language."), false, 18, 330, p.muted);
		centred(there("The menu starts again in the new language."), false, 18, 360, p.muted);
		be->endScreen();

		askButtons(toName, here(N), there(N), here(Y), there(Y), langYes);
	}

	void Settings::askButtons(const std::string& title, const std::string& no1, const std::string& no2, const std::string& yes1,
		const std::string& yes2, bool yes)
	{
		SPal p = pal(light);
		auto centred = [&](const std::string& t, bool medium, float size, float top, const Color& c)
		{
			rawText = true;
			float w = text(t, medium, size, 0, 0, c, false, 0, true);
			text(t, medium, size, std::round(320 - w / 2), top, c);
			rawText = false;
		};
		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		centred(title, true, 22, 92, p.muted);
		for (int b = 0; b < 2; b++)
		{
			bool on = yes == (b == 1);
			float y = 150 + b * 96;
			box(on ? "pick" : "slot", on, 60, y, 520, 80);
			const std::string& t1 = b ? yes1 : no1;
			const std::string& t2 = b ? yes2 : no2;
			Color c = on ? p.onPick : p.ink;
			if (t2.empty()) centred(t1, true, 22, y + 28, c);
			else { centred(t1, true, 22, y + 12, c); centred(t2, true, 22, y + 44, c); }
		}
		float bw = faceWidth("B", "Back");
		face("B", "Back", 18, bw);
		float aw = faceWidth("A", "OK");
		face("A", "OK", 622 - aw, aw);
		be->endScreen();
	}

	int Settings::askTouch(float cx, float cy, bool& yes)
	{
		for (int b = 0; b < 2; b++)
		{
			float y = 150 + b * 96;
			if (cy < y || cy > y + 80 || cx < 60 || cx > 580) continue;
			if (yes != (b == 1)) { yes = b == 1; return 0; }
			return 1;
		}
		return -1;
	}

	// ---- 4x asked first --------------------------------------------------------------------------------------------
	Settings::Result Settings::pressHotAsk(Key k)
	{
		switch (k)
		{
		case Key::UP: case Key::DOWN: case Key::LEFT: case Key::RIGHT: case Key::L: case Key::R:
			hotYes = !hotYes;
			return MOVED;
		case Key::A:
		{
			int which = hotAsk;
			hotAsk = 0;
			if (!hotYes) return MOVED;	// (the value as it was: nothing saved)
			if (which == 2) { pgRes = hotAt; saveGameRows(); return MOVED; }
			for (auto& it : items)
				if (it.key == "render.scale" && hotAt < (int)it.values.size()) { it.at = hotAt; save(it); return CHANGED; }
			return MOVED;
		}
		case Key::B: hotAsk = 0; return MOVED;
		case Key::START: hotAsk = 0; return MOVED;	// (Start closes Settings everywhere else; here it only takes the question back)
		default: return NONE;
		}
	}

	void Settings::renderHotAsk()
	{
		SPal p = pal(light);
		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		box("hero", false, 18, 20, 604, 436);
		icon("nds", 50, 56, 3);
		text(hotAsk == 2 ? "This game's 3D resolution" : "3D resolution", true, 17, 170, 62, p.muted, true, 1.4f);
		text("4x runs hot", true, 30, 170, 88, p.ink);
		wrapped("4x runs the handheld hot and drains the battery much faster. When it gets too hot it slows down to cool off, "
			"and games can lag. If that happens, switch back to 2x, then restart and let the handheld cool down.", 22, 50, 176, 540, 8, p.ink);
		be->endScreen();
		char keep[96];
		snprintf(keep, sizeof keep, lang::tr("Keep %s").c_str(), hotOld.c_str());
		askButtons(lang::tr("Use 4x?"), keep, "", lang::tr("Use 4x"), "", hotYes);
	}


	// the install on a screen of its own, on the bottom panel where the package was picked (the list and its buttons
	// gone): what it is doing, a bar, and only what can be pressed when it is over; the top panel says the same in short
	void Settings::renderInstall()
	{
		SPal p = pal(light);
		const bool failed = !applying && !updated && ustatus.compare(0, 6, "failed") == 0;
		// the update script's steps: checking (unpacked and hashed), writing N%, verifying, done <version>
		int pct = 0;
		std::string step;
		if (updated) { pct = 100; step = "Written to the other slot"; }
		else if (failed) step = "The update wasn't installed";
		else if (ustatus.compare(0, 8, "writing ") == 0) { pct = 8 + atoi(ustatus.c_str() + 8) * 84 / 100; step = "Writing the new version"; }
		else if (ustatus == "verifying") { pct = 94; step = "Checking what was written"; }
		else { pct = 3; step = "Unpacking and checking the package"; }
		const std::string title = updated ? "Update ready" : failed ? "Update failed" : "Installing update";
		const std::string ver = "Banana " + (installVersion.empty() ? std::string("update") : installVersion);
		auto centred = [&](const std::string& t, bool medium, float size, float top, const Color& c)
		{
			float w = text(t, medium, size, 0, 0, c, false, 0, true);
			text(t, medium, size, std::round(320 - w / 2), top, c);
		};

		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		centred(title, true, 30, 196, p.ink);
		centred(applying ? "Don't turn the handheld off" : ver, true, 20, 244, p.muted);
		be->endScreen();

		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		centred(ver, true, 30, 92, p.ink);
		centred(step, true, 22, 142, failed ? p.accent : p.muted);
		if (!failed)
		{
			// the bar: its track, then the part done in the accent colour
			float x = 60, y = 200, w = 520, h = 24;
			be->fill(std::round(X(x)), std::round(X(y)), std::round(X(w)), std::round(X(h)), p.line);
			if (pct > 0) be->fill(std::round(X(x)), std::round(X(y)), std::round(X(w * pct / 100.0f)), std::round(X(h)), p.accent);
			centred(std::to_string(pct) + "%", true, 22, 238, p.ink);
		}
		std::string note = applying ? "Don't turn the handheld off. Your games, saves and settings stay; the running version isn't touched until the restart. It takes a minute or two."
			: updated ? "A restarts into the new version now. If it ever fails to start, Settings > System > Updates > Previous version brings this one back."
			: (ustatus.size() > 8 ? ustatus.substr(8) : std::string("no reason given")) + ". This version is untouched.";
		wrapped(note, 20, 60, failed ? 200 : 300, 520, 4, failed ? p.ink : p.muted);
		if (!applying)
		{
			float bw = faceWidth("B", "Back");
			face("B", "Back", 18, bw);
			if (updated)
			{
				float aw = faceWidth("A", "Restart");
				face("A", "Restart", 622 - aw, aw);
			}
		}
		be->endScreen();
	}

	// ---- the game page: a DS game's own emulator and shader ------------------------------------------------------
	static const char* GAME_EMUS[] = { "", "superdrastic", "bananads" };
	static const char* GAME_EMU_NAMES[] = { "", "SuperDrastic", "BananaDS" };
	// a Game Boy Advance game's own emulator (banana/gba-per-game.conf, read by banana-ui as it starts the game: gbarun.h,
	// #322): the list's line, Banana's own (RetroArch, the game panel and its companions), or GBA DS (kyannon/gba-ds)
	static const char* GBA_EMUS[] = { "", "banana", "gbads" };
	static const char* GBA_EMU_NAMES[] = { "", "BananaOS's (game panel)", "GBA DS" };
	// GBA DS on the card (the Store's, or unzipped into roms/ports by hand): the row is there only then
	static bool gbadsOnCard()
	{
		return access("/data/store/apps/gbads/launch.sh", F_OK) == 0 || access("/data/roms/ports/gba-ds/launch.sh", F_OK) == 0;
	}

	// a game's own choice in banana/<file> ("<rom file name> = <value>" a line, the name as on the card without its
	// folder; the last line for a game counts): nds-per-game.conf its emulator (run-nds), nds-per-game-shader.conf its
	// shader (run-drastic, run-bananads, through nds-game-shader)
	std::string Settings::perGame(const std::string& file, const std::string& rom)
	{
		std::ifstream f(data + "/" + file);
		std::string ln, r;
		while (std::getline(f, ln))
		{
			size_t eq = ln.rfind(" = ");	// (the last one: a name may have " = " in it)
			if (ln.empty() || ln[0] == '#' || eq == std::string::npos) continue;
			if (ln.substr(0, eq) == rom) r = trim(ln.substr(eq + 3));
		}
		return r;
	}

	void Settings::setPerGame(const std::string& file, const std::string& rom, const std::string& value)
	{
		std::string path = data + "/" + file, out, ln;
		{
			std::ifstream f(path);
			// a file that is there but can't be read (a card error): left alone
			if (!f && access(path.c_str(), F_OK) == 0) return;
			while (std::getline(f, ln))
			{
				size_t eq = ln.rfind(" = ");
				if (!ln.empty() && ln[0] != '#' && eq != std::string::npos && ln.substr(0, eq) == rom) continue;
				out += ln + "\n";
			}
		}
		if (!value.empty()) out += rom + " = " + value + "\n";
		// the last game back to "As in Settings": no file rather than an empty one (the launchers and the tests look for
		// the file; a card with nothing chosen per game has none)
		if (out.find_first_not_of(" \t\r\n") == std::string::npos)
		{
			unlink(path.c_str());
			return;
		}
		std::string tmp = path + ".new";
		FILE* f = fopen(tmp.c_str(), "w");
		if (!f) return;
		bool ok = fwrite(out.data(), 1, out.size(), f) == out.size();
		ok = fflush(f) == 0 && fsync(fileno(f)) == 0 && ok;
		fclose(f);
		if (ok) rename(tmp.c_str(), path.c_str());
		else unlink(tmp.c_str());
	}

	// a DS game's own Threaded 3D (SuperDrastic: DraStic's drastic.cfg for its runs) and microphone (both emulators'
	// threshold), #27: index 0 "As in Settings", then these values (nds-per-game-3d.conf, nds-per-game-mic.conf)
	static const char* const GAME_3D_VALUES[] = { "", "1", "0" };
	static const char* const GAME_3D_NAMES[] = { "", "On", "Off" };
	// a DS game's own BananaDS 3D resolution (render.scale; nds-per-game-res.conf, run-bananads)
	static const char* const GAME_RES_VALUES[] = { "", "1", "2", "3", "4" };
	static const char* const GAME_RES_NAMES[] = { "", "1x", "2x", "3x (experimental)", "4x (experimental)" };
	// a DS game's own BananaDS timing (core.slice; nds-per-game-timing.conf, run-bananads: accurate 64, fast auto), so
	// a game that takes Fast (Origin HeartGold at 2x on the RG DS Plus) can have it while the one it breaks (Golden Sun:
	// Dark Dawn) stays Accurate
	static const char* const GAME_TIMING_VALUES[] = { "", "accurate", "fast", "dsi" };
	static const char* const GAME_TIMING_NAMES[] = { "", "Accurate", "Fast", "Fast, DSi CPU" };
	// a DS game's own BananaDS DS CPU speed (core.arm9_mhz; nds-per-game-cpu.conf, run-bananads): over Settings' and its timing's
	static const char* const GAME_CPU_VALUES[] = { "", "67", "133", "266", "533", "1066", "2133" };
	// a game's own cover for a screen (Box art, top / bottom screen: boxart_pick.h), "As for <system>" first
	static const char* const GAME_ART_VALUES[] = { "system", "auto", "libretro", "twilight", "igdb" };
	static const char* const GAME_ART_NAMES[] = { "", "As fetched", "libretro", "TwilightBoxart", "IGDB" };
	static const char* const GAME_CPU_NAMES[] = { "", "67 MHz (DS)", "133 MHz (DSi)", "266 MHz", "533 MHz", "1066 MHz", "2133 MHz" };
	// (a level, which each launcher turns into its emulator's own threshold: BananaDS low 0.15, medium 0.05, high 0.02
	// as Settings' Microphone; SuperDrastic low 0.3, medium 0.15, high 0.03, its own scale)
	static const char* const GAME_MIC_VALUES[] = { "", "low", "medium", "high", "off" };
	static const char* const GAME_MIC_NAMES[] = { "", "Low", "Medium", "High", "Off" };
	static const float MIC_BANANADS[] = { 0, 0.15f, 0.05f, 0.02f, 0 }, MIC_SUPERDRASTIC[] = { 0, 0.3f, 0.15f, 0.03f, 0 };

	// ---- Delete game ----
	// a path (in lower case) with a folder of that name on its way ("bios", ".."). Its folders, not its letters: a
	// game called "Wait... What.gba" or "Biosphere.gba" had no Delete row
	static bool hasFolder(const std::string& low, const char* name)
	{
		for (size_t a = 0; a < low.size();)
		{
			size_t b = low.find('/', a);
			if (b == std::string::npos) break;		// (the last part is the file's own name)
			std::string part = low.substr(a, b - a);
			if (part == name) return true;
			a = b + 1;
		}
		return false;
	}
	// a file the game page may delete: a regular file in a roms folder (either card), never in a BIOS folder, and
	// not PortMaster's own entry
	static bool deletableRom(const std::string& path)
	{
		struct stat st;
		if (path.empty() || stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
		std::string low = path;
		for (auto& c : low) c = (char)tolower((unsigned char)c);
		if (low.find("/roms/") == std::string::npos || hasFolder(low, "bios") || hasFolder(low, "..")) return false;
		return path.substr(path.rfind('/') + 1) != "PortMaster.sh";
	}
	static std::string baseOf(const std::string& name) { size_t d = name.rfind('.'); return d == std::string::npos || d == 0 ? name : name.substr(0, d); }

	// the names of the games in the other systems' folders of a roms folder (each system's folder and one folder down,
	// as the library reads them): what tells whether a save in a folder every system shares is this game's alone
	static void otherSystemsGames(const std::string& roms, const std::string& mine, std::set<std::string>& names)
	{
		std::vector<std::string> folders;
		if (DIR* r = opendir(roms.c_str()))
		{
			while (dirent* e = readdir(r)) if (e->d_name[0] != '.' && strcasecmp(e->d_name, mine.c_str()) != 0) folders.push_back(roms + "/" + e->d_name);
			closedir(r);
		}
		for (size_t i = 0, top = folders.size(); i < folders.size(); i++)
		{
			DIR* d = opendir(folders[i].c_str());
			if (!d) continue;
			while (dirent* e = readdir(d))
			{
				if (e->d_name[0] == '.') continue;
				struct stat st;
				std::string p = folders[i] + "/" + e->d_name;
				if (stat(p.c_str(), &st) != 0) continue;
				if (S_ISREG(st.st_mode)) names.insert(baseOf(e->d_name));
				else if (S_ISDIR(st.st_mode) && i < top) folders.push_back(p);
			}
			closedir(d);
		}
	}

	// the ROM, and with all its saves, states and art: in the saves and states folders (RetroArch's, the DS
	// emulators' and DraStic's), beside the game, in its folder's media/* and artwork/ (Game & Watch: its MAME artwork
	// zip), and its own folder of saves where an emulator keeps one (MAME's saves/<system>/<game>/, the Game & Watch
	// high scores); a file belongs to the game when its
	// name is the game's name and a dot ("Peel Quest.sav", "Peel Quest.state1", "Peel Quest.resume.dss"), and not to
	// another game in the same folder whose name goes on from there ("Peel Quest.v2.nds"'s files stay).
	// The folders every system shares (saves/ and states/ themselves: every RetroArch system's but the GBA's) are only
	// looked in when no other system has a game of that name, on either card: deleting the GBA's "Donkey Kong Country"
	// took the Super Nintendo game's save with it. DraStic's folders are a DS game's alone (nds): deleting another
	// system's game of a DS game's name took the DS game's newest save.
	static std::vector<std::string> deleteGameFiles(const std::string& data, const std::string& rom, bool all, bool nds)
	{
		std::vector<std::string> gone;
		if (!deletableRom(rom)) return gone;
		std::string dir = rom.substr(0, rom.rfind('/')), file = rom.substr(rom.rfind('/') + 1), base = baseOf(file);
		std::string sys = dir.substr(dir.rfind('/') + 1), root = data + "/..";
		if (unlink(rom.c_str()) != 0) return gone;
		gone.push_back(rom);
		if (!all) return gone;
		std::vector<std::string> others;	// the other games' names in the folder
		if (DIR* d = opendir(dir.c_str()))
		{
			while (dirent* e = readdir(d)) { std::string b = baseOf(e->d_name); if (e->d_name[0] != '.' && b != base && b.compare(0, base.size() + 1, base + ".") == 0) others.push_back(b); }
			closedir(d);
		}
		// the other systems' games: this card's roms folder (the game's own), the data card's and the second card's
		std::set<std::string> elsewhere;
		{
			std::string low = rom;
			for (auto& c : low) c = (char)tolower((unsigned char)c);
			size_t at = low.find("/roms/");		// (there: deletableRom)
			std::string roms = rom.substr(0, at + 5), mine = rom.substr(at + 6, rom.find('/', at + 6) - at - 6);
			for (const std::string& r : { roms, root + "/roms", std::string("/run/sd2/roms") }) otherSystemsGames(r, mine, elsewhere);
		}
		for (auto& n : elsewhere) if (n != base && n.compare(0, base.size() + 1, base + ".") == 0) others.push_back(n);
		std::vector<std::string> dirs = { root + "/saves/" + sys, root + "/states/" + sys, dir, dir + "/artwork" };
		if (!elsewhere.count(base)) { dirs.push_back(root + "/saves"); dirs.push_back(root + "/states"); }
		if (nds) { dirs.push_back(root + "/drastic/backup"); dirs.push_back(root + "/drastic/savestates"); }
		// a folder of saves named after the game (MAME's NVRAM): its files, then the folder
		for (const std::string& sd : { root + "/saves/" + sys + "/" + base, root + "/states/" + sys + "/" + base })
		{
			DIR* d = opendir(sd.c_str());
			if (!d)
			{
				continue;
			}
			std::vector<std::string> files;
			while (dirent* e = readdir(d))
			{
				if (e->d_name[0] != '.')
				{
					files.push_back(sd + "/" + e->d_name);
				}
			}
			closedir(d);
			for (auto& f : files)
			{
				struct stat st;
				if (stat(f.c_str(), &st) == 0 && S_ISREG(st.st_mode) && unlink(f.c_str()) == 0)
				{
					gone.push_back(f);
				}
			}
			rmdir(sd.c_str());
		}
		if (DIR* d = opendir((dir + "/media").c_str()))
		{
			while (dirent* e = readdir(d)) if (e->d_name[0] != '.') dirs.push_back(dir + "/media/" + e->d_name);
			closedir(d);
		}
		for (const std::string& dd : dirs)
		{
			DIR* d = opendir(dd.c_str());
			if (!d) continue;
			std::vector<std::string> mine;
			while (dirent* e = readdir(d))
			{
				std::string n = e->d_name;
				if (n.compare(0, base.size() + 1, base + ".") != 0) continue;
				bool other = false;
				for (auto& o : others) if (n.compare(0, o.size() + 1, o + ".") == 0) other = true;
				std::string low = (dd + "/" + n);
				for (auto& c : low) c = (char)tolower((unsigned char)c);
				if (!other && !hasFolder(low, "bios")) mine.push_back(dd + "/" + n);
			}
			closedir(d);
			for (auto& m : mine)
			{
				struct stat st;
				if (stat(m.c_str(), &st) == 0 && S_ISREG(st.st_mode) && unlink(m.c_str()) == 0) gone.push_back(m);
			}
		}
		return gone;
	}

	std::string Settings::gameEmulator(const std::string& rom) { return perGame("nds-per-game.conf", rom); }
	void Settings::setGameEmulator(const std::string& rom, const std::string& emu) { setPerGame("nds-per-game.conf", rom, emu); }

	void Settings::openGame(const std::string& title, const std::string& romName, bool nds, const std::string& key,
		const std::string& name, const std::string& sort, const std::string& path, const std::string& scraped, const std::string& system,
		const std::string& folder)
	{
		open();
		pgScraped = scraped.empty() ? (name.empty() ? title : "") : scraped;
		pgTitle = title; pgRom = romName; pgNds = nds; pgPath = path; pgArtDone = false; artWords.clear();
		pgSystem = system;
		gameKey = key; gameName = name; gameSort = sort;
		pgRows.clear();
		if (nds) pgRows = { PG_EMU, PG_SHADER, PG_RES, PG_3D, PG_MIC, PG_TIMING, PG_CPU };
		pg3d = pgMic = pgRes = pgTiming = pgCpu = 0;
		{
			std::string v = perGame("nds-per-game-3d.conf", romName), m = perGame("nds-per-game-mic.conf", romName);
			std::string r = perGame("nds-per-game-res.conf", romName), t = perGame("nds-per-game-timing.conf", romName);
			for (int i = 1; i < 4; i++) if (t == GAME_TIMING_VALUES[i]) pgTiming = i;
			const std::string c = perGame("nds-per-game-cpu.conf", romName);
			for (int i = 1; i < 7; i++) if (c == GAME_CPU_VALUES[i]) pgCpu = i;
			for (int i = 1; i < 3; i++) if (v == GAME_3D_VALUES[i]) pg3d = i;
			for (int i = 1; i < 5; i++) if (r == GAME_RES_VALUES[i]) pgRes = i;
			for (int i = 1; i < 5; i++) if (m == GAME_MIC_VALUES[i]) pgMic = i;
		}
		// Achievements (a game of the library): any other game's first row; a DS game's after its own rows (before Delete,
		// below). Its value from the card's cache (the list last seen here or in the game panel), read once now, not at
		// each frame
		if (!path.empty())
		{
			if (!nds) pgRows.insert(pgRows.begin(), PG_ACH);
			pgAchValue = lang::tr("Show the list");
			std::string h; uint32_t id = 0; ach::List l;
			if (!ach::consoleFor(system)) pgAchValue = lang::tr("None for this system");
			else if (ach::readId(achCacheDir(), ach::romKey(path), h, id) && id && ach::readList(achCacheDir(), id, l) && !l.items.empty())
				pgAchValue = std::to_string(l.unlocked()) + " / " + std::to_string(l.items.size());
		}
		// another system's game: its system page's rows, for this game only (a row its page hasn't, it hasn't either)
		pgRa.clear();
		pgRaKey = system + "/" + romName;
		if (!nds && !system.empty() && itemByKey("ra_screen." + system))
		{
			struct Spec { const char* label; const char* head; const char* help; const char* file; std::string key; };
			const Spec specs[] = {
				{ "Emulator", "This game's emulator", "The emulator for this game.", "core", "core." + system },
				{ "Screen", "This game's screen", "Which screen this game plays on.", "screen", "ra_screen." + system },
				{ "Second screen", "This game's second screen", "What the other screen shows while this game plays.", "panel", "retroarch_panel." + system },
				{ "Shader", "This game's shader", "A look for this game.", "shader", "ra_shader." + system },
				{ "Screen border", "This game's screen border", "What fills the space around this game's picture.", "border", "ra_border." + system },
				{ "Picture size", "This game's picture size", "How big this game is drawn.", "scale", "ra_scale." + system },
				{ "Colour correction", "This game's colours", "Colours as the handheld's own screen showed them.", "colour", "ra_colour." + system },
				{ "Game Boy palette", "This game's palette", "The colours of this Game Boy game.", "gb_palette", "ra_gb_palette." + system },
			};
			for (const Spec& sp : specs)
			{
				const Item* si = itemByKey(sp.key);
				if (!si) continue;
				PgRa r;
				r.label = sp.label; r.head = sp.head; r.file = std::string("ra-per-game-") + sp.file + ".conf";
				r.help = joinTr(sp.help, "Same as system: as on its page in Other systems > Per system configurations.");
				// what the system has now: its own choice, else (Same as all) the general one
				Item c = *si;
				load(c);
				std::string now = c.at >= 0 && c.at < (int)c.names.size() ? c.names[c.at] : "";
				if (c.at >= 0 && c.at < (int)c.values.size() && c.values[c.at].empty() && !c.inherit.empty())
					if (const Item* g = itemByKey(c.inherit)) { Item gc = *g; load(gc); if (gc.at >= 0 && gc.at < (int)gc.names.size()) now = gc.names[gc.at]; }
				// (made of translated parts, as "Same as all" is)
				r.names = { lang::tr("Same as system") + (now.empty() ? "" : " (" + lang::tr(now) + ")") }; r.values = { "" };
				for (size_t i = 0; i < si->values.size() && i < si->names.size(); i++)
					if (!si->values[i].empty()) { r.names.push_back(si->names[i]); r.values.push_back(si->values[i]); }
				const std::string cur = perGame(r.file, pgRaKey);
				for (size_t i = 1; i < r.values.size(); i++) if (r.values[i] == cur) r.at = (int)i;
				if (!cur.empty() && r.at == 0) { r.names.push_back(cur); r.values.push_back(cur); r.at = (int)r.values.size() - 1; }
				pgRows.push_back((PgRow)(PG_RA + (int)pgRa.size()));
				pgRa.push_back(r);
			}
		}
		// the game's guide (#203): a walkthrough or a manual beside the game, as <the game's file name>.txt or .md
		// (Peel Quest.nds, Peel Quest.txt), first when there is one: what the page is opened for then
		pgGuide.clear();
		if (!path.empty() && path.find('/') != std::string::npos)
		{
			std::string dir = path.substr(0, path.rfind('/')), base = baseOf(path.substr(path.rfind('/') + 1));
			struct stat st;
			for (const char* ext : { ".txt", ".md" })
				if (pgGuide.empty() && stat((dir + "/" + base + ext).c_str(), &st) == 0 && S_ISREG(st.st_mode)) pgGuide = dir + "/" + base + ext;
		}
		if (!pgGuide.empty()) pgRows.insert(pgRows.begin(), PG_GUIDE);
		if (!key.empty()) { pgRows.push_back(PG_NAME); pgRows.push_back(PG_SORT); }
		pgArtTop = pgArtBottom = 0;
		pgArtPicked = false;
		if (!key.empty() && !path.empty())
		{
			// each screen's cover for this game (its line in banana/boxart-pick.tsv), and what its system's would be
			boxart::Prefs bp;
			bp.load({ data + "/settings.conf" }, data + "/boxart-pick.tsv");
			const std::string sys = key.substr(0, key.find('/'));
			for (int i = 1; i < 5; i++)
			{
				if (bp.gameChoice(key, false) == GAME_ART_VALUES[i]) pgArtTop = i;
				if (bp.gameChoice(key, true) == GAME_ART_VALUES[i]) pgArtBottom = i;
			}
			auto name = [](const std::string& v) { for (int i = 1; i < 5; i++) if (v == GAME_ART_VALUES[i]) return std::string(GAME_ART_NAMES[i]); return std::string(GAME_ART_NAMES[1]); };
			auto of = [&](bool bottom) { std::string v = bp.systemChoice(sys, bottom); return name(v.empty() ? bp.allChoice(bottom) : v); };
			pgArtTopOf = of(false); pgArtBottomOf = of(true);
			pgRows.push_back(PG_ART_TOP); pgRows.push_back(PG_ART_BOTTOM);
		}
		if (!key.empty() && !path.empty()) pgRows.push_back(PG_ART);	// (after the screens' rows: "find it by name")
		// (Save sync: only paired with RomM, for a game in a system folder of the card's; Romhost's own rules decide there)
		pgLocalKey = !folder.empty() && folder[0] != '/' && hsBackend() == "romm" ? folder + "/" + romName : "";
		pgLocal = false;
		if (!pgLocalKey.empty())
		{
			pgRows.push_back(PG_SYNC);
			auto l = readListFile(data + "/homesync-local.txt");
			pgLocal = std::find(l.begin(), l.end(), pgLocalKey) != l.end();
		}
		if (nds && !path.empty()) pgRows.push_back(PG_ACH);
		pgGba = 0;
		if (system == "gba" && gbadsOnCard())
		{
			pgRows.insert(pgRows.begin(), PG_GBA);
			const std::string g = gbaEmulator(romName);
			for (int i = 1; i < 3; i++) if (g == GBA_EMUS[i]) pgGba = i;
		}
		pgDelAll = pgDelArmed = pgChanged = false;
		if (deletableRom(path)) pgRows.push_back(PG_DELETE);	// (last: never the row the page opens on)
		std::string cur = gameEmulator(romName);
		pgEmu = 0;
		for (int i = 1; i < 3; i++) if (cur == GAME_EMUS[i]) pgEmu = i;
		// the shaders as Settings lists them (the card's included, as they are now), after "As in Settings"
		std::vector<std::string> names, values;
		shaderChoices(data, names, values);
		pgShaderNames = { "" }; pgShaderValues = { "" };
		pgShaderNames.insert(pgShaderNames.end(), names.begin(), names.end());
		pgShaderValues.insert(pgShaderValues.end(), values.begin(), values.end());
		std::string sh = perGame("nds-per-game-shader.conf", romName);
		pgShader = 0;
		for (size_t i = 1; i < pgShaderValues.size(); i++) if (pgShaderValues[i] == sh) pgShader = (int)i;
		if (!sh.empty() && pgShader == 0)	// a card shader that has gone: shown (and kept) as it is
		{
			pgShaderNames.push_back(sh + " (not on the card)"); pgShaderValues.push_back(sh);
			pgShader = (int)pgShaderValues.size() - 1;
		}
		pgRow = pgTop = 0;
		message.clear();
		page = GAME;
	}

	// a game's saves kept on this handheld or synced again: its line in banana/homesync-local.txt added or taken out
	bool Settings::setSaveLocal(const std::string& key, bool local)
	{
		std::string path = data + "/homesync-local.txt";
		auto lines = readListFile(path);
		lines.erase(std::remove(lines.begin(), lines.end(), key), lines.end());
		if (local) lines.push_back(key);
		return writeListFile(path, "Home server: the games whose saves stay on this handheld (the game page's Save sync)", lines);
	}

	// the DS rows' values into their per-game files (only a row that changed is written: setPerGame keeps the rest)
	void Settings::saveGameRows()
	{
		if (!pgNds) return;
		pgChanged = true;
		if (gameEmulator(pgRom) != GAME_EMUS[pgEmu]) setGameEmulator(pgRom, GAME_EMUS[pgEmu]);
		auto put = [&](const char* file, const std::string& v) { if (perGame(file, pgRom) != v) setPerGame(file, pgRom, v); };
		put("nds-per-game-shader.conf", pgShaderValues[pgShader]);
		put("nds-per-game-3d.conf", GAME_3D_VALUES[pg3d]);
		put("nds-per-game-res.conf", GAME_RES_VALUES[pgRes]);
		put("nds-per-game-mic.conf", GAME_MIC_VALUES[pgMic]);
		put("nds-per-game-timing.conf", GAME_TIMING_VALUES[pgTiming]);
		put("nds-per-game-cpu.conf", GAME_CPU_VALUES[pgCpu]);
	}

	Settings::Result Settings::pressGame(Key k)
	{
		int n = (int)pgRows.size();
		if (!n) { if (k == Key::B || k == Key::A) { close(); return CLOSED; } return NONE; }
		PgRow row = pgRows[std::min(pgRow, n - 1)];
		switch (k)
		{
		case Key::UP: case Key::DOWN:
			pgDelArmed = false;
			pgRow = (pgRow + (k == Key::UP ? n - 1 : 1)) % n;
			if (pgRow < pgTop) pgTop = pgRow;
			if (pgRow >= pgTop + ROWS) pgTop = pgRow - ROWS + 1;
			return MOVED;
		case Key::LEFT: case Key::RIGHT:
		{
			int d = k == Key::LEFT ? -1 : 1;
			if (row >= PG_RA && row - PG_RA < (int)pgRa.size())
			{
				// kept at once, in the game's line of its row's file
				PgRa& r = pgRa[row - PG_RA];
				const int nv = (int)r.values.size();
				r.at = (r.at + d + nv) % nv;
				setPerGame(r.file, pgRaKey, r.values[r.at]);
				pgChanged = true;
				return MOVED;
			}
			if (row == PG_EMU) pgEmu = (pgEmu + d + 3) % 3;
			else if (row == PG_GBA)
			{
				pgGba = (pgGba + d + 3) % 3;
				pgChanged = true;
				setPerGame("gba-per-game.conf", pgRom, GBA_EMUS[pgGba]);	// (kept at once, as the DS rows)
				return MOVED;
			}
			else if (row == PG_3D) pg3d = (pg3d + d + 3) % 3;
			else if (row == PG_RES)
			{
				int to = (pgRes + d + 5) % 5;
				if (std::string(GAME_RES_VALUES[to]) == "4" && std::string(GAME_RES_VALUES[pgRes]) != "4")
				{
					// to 4x: asked first (it runs hot), before anything is saved; "Keep" leaves the value as it was
					hotAsk = 2; hotAt = to; hotYes = false;
					if (pgRes > 0) hotOld = GAME_RES_NAMES[pgRes];
					else { std::string g = getConfValue("/data/bananads/bananads.conf", "render.scale", "1"); hotOld = g + "x"; }	// (as in Settings, as the page shows it)
					if (hotOld.find(' ') != std::string::npos) hotOld.resize(hotOld.find(' '));
					return MOVED;
				}
				pgRes = to;
			}
			else if (row == PG_MIC) pgMic = (pgMic + d + 5) % 5;
			else if (row == PG_TIMING) pgTiming = (pgTiming + d + 4) % 4;
			else if (row == PG_CPU) pgCpu = (pgCpu + d + 7) % 7;
			else if (row == PG_DELETE) { pgDelAll = !pgDelAll; pgDelArmed = false; }
			else if (row == PG_SYNC)
			{
				message.clear();
				if (setSaveLocal(pgLocalKey, !pgLocal)) pgLocal = !pgLocal;
				else message = "Save sync can't be changed: the card may be read-only.";
				return MOVED;
			}
			else if (row == PG_ART_TOP || row == PG_ART_BOTTOM)
			{
				int& at = row == PG_ART_TOP ? pgArtTop : pgArtBottom;
				at = (at + d + 5) % 5;
				// kept at once, as the other rows; the library is read again when the page closes
				if (!boxart::setGame(data + "/boxart-pick.tsv", gameKey, GAME_ART_VALUES[pgArtTop], GAME_ART_VALUES[pgArtBottom]))
					message = "The card couldn't be written.";
				pgArtPicked = true;
				return MOVED;
			}
			else if (row == PG_SHADER)
			{
				int ns = (int)pgShaderValues.size();
				pgShader = (pgShader + d + ns) % ns;
			}
			else return NONE;
			// kept at once, as every other row in Settings is (QA: the values were kept only by A "Done"; B, the way
			// out of every other page, dropped them without a word)
			if (row != PG_DELETE) saveGameRows();
			return MOVED;
		}
		case Key::A: case Key::START:
			// on the name or the sort title: the keyboard (kept as soon as it's typed); else Done
			if (k == Key::A && row == PG_ART)
			{
				if (!wifiOn()) { message = "Wi-Fi is off: switch it on in Settings > Network first."; return MOVED; }
				startEntry(ENTRY_ART_SEARCH, "Box art: the game's name in libretro's collection", pgTitle, GAME, artWords.empty() ? pgTitle : artWords);
				return MOVED;
			}
			if (k == Key::A && row == PG_DELETE)
			{
				// two steps: the first A asks, the second deletes (any other key in between takes the question back)
				if (!pgDelArmed) { pgDelArmed = true; return MOVED; }
				pgDelArmed = false;
				deletedFiles = deleteGameFiles(data, pgPath, pgDelAll, pgNds);
				if (deletedFiles.empty()) { message = "The game couldn't be deleted: the card may be read-only."; return MOVED; }
				close();
				return DELETED;
			}
			if (k == Key::START && row == PG_DELETE) return NONE;	// (START is Done, never a delete)
			if (k == Key::A && row == PG_ACH) { openAch(); return MOVED; }
			if (k == Key::A && row == PG_GUIDE)
			{
				// (one that isn't text after all, or gone since: why, on this page)
				std::string why = openText(pgGuide, GAME);
				if (!why.empty()) message = why;
				return MOVED;
			}
			if (k == Key::A && (row == PG_NAME || row == PG_SORT))
			{
				bool nm = row == PG_NAME;
				startEntry(nm ? ENTRY_GAME_NAME : ENTRY_GAME_SORT, nm ? "This game's name" : "This game's sort title", pgTitle, GAME,
					nm ? (gameName.empty() ? pgTitle : gameName) : gameSort);
				return MOVED;
			}
			close();
			return pgArtDone || pgArtPicked ? TITLES : CHANGED;	// (a new cover: the library again)
		case Key::B: if (pgDelArmed) { pgDelArmed = false; return MOVED; } close(); return pgArtDone || pgArtPicked ? TITLES : pgChanged ? CHANGED : CLOSED;
		default: return NONE;
		}
	}

	Settings::Result Settings::touchGame(float cx, float cy)
	{
		(void)cx; (void)cy;
		if (downY >= 418 && downY <= 466) return pressGame(downX < 320 ? Key::B : Key::A);
		for (int r = pgTop; r < (int)pgRows.size() && r < pgTop + ROWS; r++)
		{
			float ry = 82 + (r - pgTop) * 64;
			if (downY < ry || downY > ry + 56) continue;
			if (r != pgRow) { pgRow = r; return MOVED; }
			if (pgRows[r] == PG_NAME || pgRows[r] == PG_SORT || pgRows[r] == PG_ART || pgRows[r] == PG_DELETE || pgRows[r] == PG_ACH || pgRows[r] == PG_GUIDE) return pressGame(Key::A);	// a tap again: the keyboard (Delete: its two steps; Achievements, Guide: its page)
			return pressGame(downX < 320 ? Key::LEFT : Key::RIGHT);	// the value's left or right half steps it
		}
		return NONE;
	}

	static const char* GAME_SHADER_HELP = "The picture's shader for this game only, in either emulator; the others follow the Shader on the emulator's page in Settings > Nintendo DS. None scales smoothly and costs no GPU work.";
	// a game page row's help (renderGame's top panel)
	std::string Settings::gameHelpOf(int row)
	{
		const bool plus = board_() == "rgds-plus";
		if (row >= PG_RA && row - PG_RA < (int)pgRa.size()) return pgRa[row - PG_RA].help;
		return row == PG_GBA
				? "GBA DS: kyannon's emulator, its map or HUD on the bottom screen for the games it supports. BananaOS's: RetroArch "
				  "on one screen and the game panel on the other, with the Pokémon and game companions. As the list: the Game Boy "
				  "Advance list's own way; with GBA DS switched on there, a game a companion is for still gets BananaOS's."
				: row == PG_EMU
				? "SuperDrastic: DraStic onto both panels, the fastest. BananaDS: Banana's own emulator (melonDS's core), the most "
				  "accurate. The choice is for this game only; the others follow Settings > Nintendo DS > Emulator."
				: row == PG_SHADER ? (plus ? joinTr(GAME_SHADER_HELP, PLUS_SHADER_NOTE) : std::string(GAME_SHADER_HELP))
				: row == PG_3D ? "SuperDrastic (DraStic) only. On draws the DS's 3D beside the game, the faster way; Off draws it in step with "
				  "the game, for a game whose 3D shows on the wrong screen or a frame late (the Dragon Quest games). The others follow "
				  "Settings > Nintendo DS > SuperDrastic > Threaded 3D."
				: row == PG_RES ? "The size the DS's 3D is drawn at for this game, in either emulator: 1x the DS's own, 2x twice, 3x and 4x (experimental) three "
				  "and four times, the sharpest and the heaviest (a busy 3D scene can drop below full speed). SuperDrastic draws 3x and 4x at 2x, its most. "
				  "The others follow each emulator's 3D resolution (Settings > Nintendo DS > BananaDS or SuperDrastic)."
				: row == PG_MIC ? "How loud a word or a blow must be to reach this game, in either emulator: High hears a quiet voice, Low "
				  "only a loud one, Off none. For a game that needs the microphone (Nintendogs) or one it bothers."
				: row == PG_CPU ? "BananaDS only. How fast the DS's own CPU runs for this game, over Settings' and its Timing's. Faster stops a game's own slowdown in busy places (Origin HeartGold's towns). Above 67 MHz isn't a DS's speed: if this game hangs or goes wrong, set it back."
				: row == PG_TIMING ? "BananaDS only. Fast lets the DS's two CPUs run longer between meeting for this game (up to about 10% faster in "
				  "HeartGold and hacks of it like Origin HeartGold), Accurate is melonDS's own. Fast can break a game (Golden Sun: Dark Dawn "
				  "loses its 3D world): if this one goes wrong, set it back. Fast, DSi CPU also runs the game's main CPU at the DSi's "
				  "133 MHz: a game that slows down by itself on a DS (Origin HeartGold's busy towns) keeps its speed, for more of "
				  "the handheld's power. The others follow Settings > Nintendo DS > BananaDS > Timing."
				: row == PG_NAME ? "The name the menu shows for this game. A types it; an empty one goes back to the scraped name. Kept in "
				  "banana/game-titles.tsv, which scraping the box art again leaves alone."
				: row == PG_SORT ? "The library's order goes by this instead of the name: Dragon Quest 04, 05 and 09 keep IV, V and IX in their order. "
				  "A types it; an empty one sorts by the name again."
				: row == PG_SYNC && !message.empty() ? message
				: row == PG_SYNC ? "On: this game's saves sync with RomM. Off: they stay on this handheld only, for a playthrough of its own here; the server's are left as they are."
				: row == PG_DELETE ? (!message.empty() ? message : std::string("Removes this game's file from the card: ") + pgRom + ". Left and right choose whether its saves, save "
				  "states and box art go too, or stay (they come back if you copy the game again). Nothing else is touched: no other "
				  "game, no BIOS. A asks first; A again deletes.")
				: row == PG_GUIDE ? (!message.empty() ? message : "A text file beside the game with its name: " + pgGuide.substr(pgGuide.rfind('/') + 1) +
				  ". A reads it on both panels: L and R turn its pages, B comes back here, and it opens where you left it while the menu runs.")
				: row == PG_ACH ? lang::tr("Every achievement of this game on RetroAchievements: which are unlocked (when, and softcore or hardcore) and which "
				  "are still locked, with their points and what each asks for. A shows the list. It is read from the site with the account in "
				  "Settings > System > First-time setup, and kept on the card for when there is no connection.")
				: row == PG_ART_TOP || row == PG_ART_BOTTOM ? (!message.empty() ? message : std::string(row == PG_ART_TOP
					? "Which cover the top screen shows for this game: the one Box art fetched, or libretro's, TwilightBoxart's or IGDB's. "
					: "Which cover this game's cartridge shows on the bottom screen: the one Box art fetched, or libretro's, TwilightBoxart's or IGDB's. ")
					+ "System follows Settings > System > Box art (the system's own, else all games'). Run Box art again to fetch a cover it doesn't have yet.")
				: !message.empty() ? message
				: "For a game the box art scrape got wrong or didn't find (a translation, a hack, another name): A types its name as "
				  "libretro's collection has it, then you pick the right one from what it finds. Wi-Fi needed.";
	}

	void Settings::renderGame()
	{
		SPal p = pal(light);
		const std::string menu = data + "/settings.conf";
		std::string global = getConfValue(menu, "nds_emulator", getConfValue("/etc/banana/settings.conf", "nds_emulator", "superdrastic"));
		if (global != "bananads") global = "superdrastic";
		// the emulator this game runs in, and Settings' shader for that emulator (each keeps its own)
		const std::string emu = pgEmu ? GAME_EMUS[pgEmu] : global;
		std::string gsh = emu == "bananads" ? getConfValue("/data/bananads/bananads.conf", "kms.shader", "") : "";
		if (gsh.empty()) gsh = getConfValue(data + "/superdrastic.conf", "DSFLIP_SHADER", "none");
		std::string gshName = gsh;
		for (size_t i = 1; i < pgShaderValues.size(); i++) if (pgShaderValues[i] == gsh) gshName = pgShaderNames[i];
		const std::string gbaValue = pgGba ? std::string(GBA_EMU_NAMES[pgGba]) : std::string("As the list");
		const std::string emuValue = pgEmu ? std::string(GAME_EMU_NAMES[pgEmu]) : std::string("As in Settings (") + (global == "bananads" ? "BananaDS" : "SuperDrastic") + ")";
		const std::string shValue = pgShader ? pgShaderNames[pgShader] : "As in Settings: " + gshName;	// (names have brackets of their own)
		// Settings' Threaded 3D (DraStic's drastic.cfg) and the microphone of the emulator this game runs in
		const std::string g3d = getConfValue("/data/drastic/config/drastic.cfg", "threaded_3d", getConfValue("/usr/share/drastic/config/drastic.cfg", "threaded_3d", "0"));
		const std::string gmic = emu == "bananads" ? getConfValue("/data/bananads/bananads.conf", "mic.threshold", "0.05")
			: getConfValue(data + "/superdrastic.conf", "DSHOOK_MIC_THRESH", "0");
		std::string gmicName = gmic;
		const float* scale = emu == "bananads" ? MIC_BANANADS : MIC_SUPERDRASTIC;	// (Settings' value in that emulator's scale)
		for (int i = 1; i < 5; i++) if (std::fabs(atof(gmic.c_str()) - scale[i]) < 0.001) gmicName = GAME_MIC_NAMES[i];
		// BananaDS: Settings' Microphone Off is mic.source = none (its threshold 0 is the gate off, every sound through)
		if (emu == "bananads" && getConfValue("/data/bananads/bananads.conf", "mic.source", "device") == "none") gmicName = "Off";
		else if (emu == "bananads" && atof(gmic.c_str()) == 0) gmicName = "Gate off";
		const std::string v3d = pg3d ? std::string(GAME_3D_NAMES[pg3d]) : "As in Settings (" + std::string(g3d == "1" ? "On" : "Off") + ")";
		std::string gres = getConfValue("/data/bananads/bananads.conf", "render.scale", "1");
		const std::string gresName = gres == "4" ? "4x (experimental)" : gres == "3" ? "3x (experimental)" : gres == "2" ? "2x" : "1x";
		const std::string vres = pgRes ? std::string(GAME_RES_NAMES[pgRes]) : "As in Settings (" + gresName + ")";
		const std::string vmic = pgMic ? std::string(GAME_MIC_NAMES[pgMic]) : "As in Settings (" + gmicName + ")";
		const std::string gslice = getConfValue("/data/bananads/bananads.conf", "core.slice", "64");
		const std::string gcpu = getConfValue("/data/bananads/bananads.conf", "core.arm9_mhz", "67");
		const std::string vcpu = pgCpu ? std::string(GAME_CPU_NAMES[pgCpu]) : "As in Settings (" + gcpu + " MHz)";
		const std::string vtiming = pgTiming ? std::string(GAME_TIMING_NAMES[pgTiming]) : "As in Settings (" + std::string(gslice == "64" ? "Accurate" : "Fast") + ")";

		const int n = (int)pgRows.size();
		const PgRow row = n ? pgRows[std::min(pgRow, n - 1)] : PG_NAME;
		const std::string nameValue = gameName.empty() ? "As scraped" : gameName, sortValue = gameSort.empty() ? "By its name" : gameSort;
		auto label = [&](PgRow r) -> std::string { if (r >= PG_RA && r - PG_RA < (int)pgRa.size()) return pgRa[r - PG_RA].label; return r == PG_EMU || r == PG_GBA ? "Emulator" : r == PG_SHADER ? "Shader" : r == PG_3D ? "Threaded 3D" : r == PG_RES ? "3D resolution" : r == PG_MIC ? "Microphone" : r == PG_TIMING ? "Timing" : r == PG_CPU ? "DS CPU speed"
			: r == PG_NAME ? "Name" : r == PG_SORT ? "Sort title" : r == PG_DELETE ? "Delete game..." : r == PG_SYNC ? "Save sync" : r == PG_ACH ? "Achievements" : r == PG_GUIDE ? "Guide"
			: r == PG_ART_TOP ? "Box art, top screen" : r == PG_ART_BOTTOM ? "Box art, bottom screen" : "Box art"; };
		auto artValue = [&](int at, const std::string& of) { return at ? lang::tr(GAME_ART_NAMES[at]) : lang::tr("System") + ": " + lang::tr(of); };
		auto value = [&](PgRow r) -> std::string { if (r >= PG_RA && r - PG_RA < (int)pgRa.size()) return pgRa[r - PG_RA].names[pgRa[r - PG_RA].at]; return r == PG_GBA ? gbaValue : r == PG_EMU ? emuValue : r == PG_SHADER ? shValue : r == PG_3D ? v3d : r == PG_RES ? vres : r == PG_MIC ? vmic : r == PG_TIMING ? vtiming : r == PG_CPU ? vcpu
			: r == PG_NAME ? nameValue : r == PG_SORT ? sortValue : r == PG_SYNC ? std::string(pgLocal ? "Off: saves stay here" : "On") : r == PG_ACH ? pgAchValue : r == PG_GUIDE ? pgGuide.substr(pgGuide.rfind('/') + 1)
			: r == PG_ART_TOP ? artValue(pgArtTop, pgArtTopOf) : r == PG_ART_BOTTOM ? artValue(pgArtBottom, pgArtBottomOf)
			: r == PG_DELETE ? std::string(pgDelArmed ? (pgDelAll ? "A again: the game, saves and art" : "A again: the game (saves kept)") : pgDelAll ? "With its saves, states and art" : "Keep its saves and art")
			: std::string(pgArtDone ? "Fetched" : "Find it by name"); };

		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		box("hero", false, 18, 20, 604, 436);
		icon(pgNds ? "nds" : "gamepad", 50, HEAD_ICON_Y, 3);
		text(row >= PG_RA && row - PG_RA < (int)pgRa.size() ? pgRa[row - PG_RA].head : row == PG_EMU || row == PG_GBA ? "This game's emulator" : row == PG_SHADER ? "This game's shader" : row == PG_3D ? "This game's 3D" : row == PG_RES ? "This game's 3D resolution" : row == PG_MIC ? "This game's microphone" : row == PG_TIMING ? "This game's timing" : row == PG_CPU ? "This game's DS CPU speed" : row == PG_NAME ? "This game's name" : row == PG_SORT ? "This game's sort title" : row == PG_DELETE ? "Delete this game" : row == PG_SYNC ? "This game's saves" : row == PG_ACH ? "This game's achievements" : row == PG_GUIDE ? "This game's guide" : row == PG_ART_TOP ? "This game's top screen cover" : row == PG_ART_BOTTOM ? "This game's bottom screen cover" : "This game's box art",
			true, 17, 170, HEAD_SECTION_Y, p.muted, true, 1.4f);
		{ AsNamed named(*this); textFit(pgTitle, true, 30, 170, HEAD_LABEL_Y, 420, p.ink, true); }
		textFit(value(row), true, 22, 170, HEAD_VALUE_Y, 420, row == PG_DELETE && pgDelArmed ? Color::hex(0xff8a96) : p.accent, true);
		float helpTop = HELP_TOP;
		if (!pgPath.empty())
		{
			std::string file = lang::tr("ROM file") + "  " + baseOf(pgRom);
			AsNamed named(*this);
			textFit(file, false, 17, HELP_X, HELP_TOP, HELP_W, p.muted, true);
			helpTop += 30;
		}
		helpText(gameHelpOf(row), helpTop, HELP_BOTTOM, p.muted);
		be->endScreen();

		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		box("bubble", false, 18, 14, 604, 54);
		text("This game", true, 22, 38, 28, p.ink);
		for (int r = pgTop; r < n && r < pgTop + ROWS; r++)
		{
			bool on = r == pgRow;
			float y = 82 + (r - pgTop) * 64;
			box(on ? "pick" : "slot", on, 18, y, 604, 56);
			Color c = on ? p.onPick : p.muted;
			float lw = text(label(pgRows[r]), true, 20, 38, y + 16, c);
			bool typed = pgRows[r] == PG_NAME || pgRows[r] == PG_SORT || pgRows[r] == PG_ART || pgRows[r] == PG_ACH || pgRows[r] == PG_GUIDE || (pgRows[r] == PG_DELETE && pgDelArmed);
			// (the value no wider than the room the label leaves: a long one, "System: TwilightBoxart", ran into a long label)
			const float room = (typed ? 586.0f : 556.0f - std::round(13 / 2.0f + 1) - 2) - (38 + lw + 16);
			std::string v = fit(value(pgRows[r]), true, 19, std::max(60.0f, std::min(typed ? 400.0f : 380.0f, room)));
			float vw = text(v, true, 19, 0, 0, p.ink, false, 0, true);
			if (typed) { text(v, true, 19, 586 - vw, y + 17, c); continue; }
			arrow(true, 576, y + 21, c);
			text(v, true, 19, 566 - vw, y + 17, c);
			arrow(false, 556 - vw - 2 - std::round(13 / 2.0f + 1), y + 21, c);
		}
		float bw = faceWidth("B", "Back");
		face("B", "Back", 18, bw);
		const char* act = row == PG_NAME || row == PG_SORT ? "Type" : row == PG_ART ? "Find" : row == PG_ACH ? "Show" : row == PG_GUIDE ? "Read" : row == PG_DELETE ? (pgDelArmed ? "Delete" : "Delete...") : "Done";
		float aw = faceWidth("A", act);
		face("A", act, 622 - aw, aw);
		be->endScreen();
	}

	// ---- the keyboard's purposes, and the accounts file -------------------------------------------------------
	void Settings::startEntry(Entry e, const std::string& title, const std::string& sub, Page back, const std::string& start)
	{
		entry = e; entryTitle = title; entrySub = sub; entryBack = back;
		entryHelp.clear();
		// (a name on the card: 255 characters on exFAT and FAT32, up to 3 bytes each; files::nameProblem says what it takes)
		// (a server's address, a start folder, a password: up to 255)
		entryMax = e == ENTRY_FOLDER || e == ENTRY_RENAME ? 765 : e == ENTRY_SERVER || e == ENTRY_HS_URL ? 255 : e == ENTRY_HS_PORT ? 5 : 63;
		pw = start;
		layer = 0; krow = 1; kcol = 0;
		message.clear();
		page = KEYBOARD;
	}

	void Settings::openSearch(const std::string& start)
	{
		open();
		startEntry(ENTRY_SEARCH, "Search games", "Type a name", LIST, start);
	}

	std::string Settings::account(const char* key)
	{
		return getConfValue(data + "/accounts.conf", key, "");
	}

	// the file sharing login (the share script's defaults where accounts.conf has none)
	std::string Settings::shareUser()
	{
		std::string u = account("smb_user");
		return u.empty() ? "banana" : u;
	}
	// the DS's name (#30): BananaDS's firmware.nickname, else DraStic's firmware.username when it isn't its default;
	// "" for none
	// where the emulators keep their settings (/data; BANANA_DS_ROOT: the tests' and a scratch setup's own)
	static std::string dsRoot()
	{
		const char* r = getenv("BANANA_DS_ROOT");
		return r && *r ? r : "/data";
	}
	std::string Settings::dsName()
	{
		std::string n = getConfValue(dsRoot() + "/bananads/bananads.conf", "firmware.nickname", "");
		if (n.empty()) n = getConfValue(dsRoot() + "/drastic/config/drastic.cfg", "firmware.username", "");
		return n == getConfValue("/usr/share/drastic/config/drastic.cfg", "firmware.username", "Dr DraStic") ? "" : n;
	}
	void Settings::setDsName(const std::string& name)
	{
		// DraStic's own settings made first (as save() does); empty: its default name back, and BananaDS's line gone
		if (access((dsRoot() + "/drastic/config/drastic.cfg").c_str(), F_OK) != 0)
		{
			if (system(("mkdir -p '" + dsRoot() + "/drastic/config' && cp -n /usr/share/drastic/config/drastic.cfg '" + dsRoot() + "/drastic/config/' 2>/dev/null").c_str()) != 0) {}
		}
		setConfValue(dsRoot() + "/drastic/config/drastic.cfg", "firmware.username",
			name.empty() ? getConfValue("/usr/share/drastic/config/drastic.cfg", "firmware.username", "Dr DraStic") : name);
		if (system(("mkdir -p '" + dsRoot() + "/bananads'").c_str()) != 0) {}
		const std::string bc = dsRoot() + "/bananads/bananads.conf";
		if (!name.empty()) setConfValue(bc, "firmware.nickname", name);
		else if (!getConfValue(bc, "firmware.nickname", "").empty())
		{
			std::ifstream f(bc);
			std::string ln, out;
			while (std::getline(f, ln)) if (trim(ln.substr(0, ln.find('='))) != "firmware.nickname") out += ln + "\n";
			f.close();
			// (on the card whole before the rename: a full card or a power cut must not leave BananaDS's settings empty)
			FILE* w = fopen((bc + ".new").c_str(), "w");
			bool ok = w && fwrite(out.data(), 1, out.size(), w) == out.size() && fflush(w) == 0 && fsync(fileno(w)) == 0;
			if (w) ok = fclose(w) == 0 && ok;
			if (!ok || rename((bc + ".new").c_str(), bc.c_str()) != 0) unlink((bc + ".new").c_str());
		}
	}

	std::string Settings::sharePassword()
	{
		std::string p = account("smb_password");
		return p.empty() ? "linux" : p;
	}

	Settings::Result Settings::finishEntry()
	{
		switch (entry)
		{
		case ENTRY_WIFI:
			if (!wifi::passwordOk(pw))
			{
				message = "A Wi-Fi password has 8 to 63 characters; this one has " + std::to_string(pw.size()) + ".";
				return MOVED;
			}
			join(target, pw);
			pw.clear();
			if (wizard) { page = SETUP; message.clear(); }
			return CHANGED;
		case ENTRY_RA_USER:
			if (pw.empty()) { message = "The account's name, as on retroachievements.org."; return MOVED; }
			setConfValue(data + "/accounts.conf", "ra_user", pw, "=");
			startEntry(ENTRY_RA_PASS, "RetroAchievements password for", pw, entryBack);
			return CHANGED;
		case ENTRY_RA_PASS:
			setConfValue(data + "/accounts.conf", "ra_password", pw, "=");
			startRaCheck(account("ra_user"), pw);	// says at once whether the login works
			pw.clear();
			page = entryBack;
			message.clear();
			return CHANGED;
		case ENTRY_SS_USER:
			if (pw.empty()) { message = "The account's name, as on screenscraper.fr."; return MOVED; }
			setConfValue(data + "/accounts.conf", "ss_user", pw, "=");
			startEntry(ENTRY_SS_PASS, "ScreenScraper password for", pw, entryBack);
			return CHANGED;
		case ENTRY_SS_PASS:
			setConfValue(data + "/accounts.conf", "ss_password", pw, "=");
			pw.clear();
			page = entryBack;
			message.clear();
			return CHANGED;
		case ENTRY_IGDB_ID:
			// (empty: the login taken away, both lines)
			setConfValue(data + "/accounts.conf", "igdb_client_id", pw, "=");
			if (pw.empty()) { setConfValue(data + "/accounts.conf", "igdb_client_secret", "", "="); page = entryBack; message.clear(); return CHANGED; }
			startEntry(ENTRY_IGDB_SECRET, "IGDB login", "Twitch app's Client Secret", entryBack, "");
			return CHANGED;
		case ENTRY_IGDB_SECRET:
			setConfValue(data + "/accounts.conf", "igdb_client_secret", pw, "=");
			unlink((data + "/cache/igdb-token").c_str());	// (the old login's token: asked for again)
			pw.clear();
			page = entryBack;
			message.clear();
			return CHANGED;
		case ENTRY_SMB_USER:
		{
			bool ok = !pw.empty() && pw.size() <= 32;
			for (unsigned char c : pw) if (!isalnum(c) && c != '.' && c != '_' && c != '-') ok = false;
			if (!ok) { message = "A name of letters, digits, dots, dashes or underscores, at most 32."; return MOVED; }
			smbNewUser = pw;	// (written with the password: a B out of that step leaves both as they were)
			startEntry(ENTRY_SMB_PASS, "File sharing password for", pw, entryBack, sharePassword());
			return MOVED;
		}
		case ENTRY_SMB_PASS:
			pw = trim(pw);	// (as the share and this screen read it back: spaces at either end aren't kept)
			if (pw.empty()) { message = "The password can't be empty: Sharing login > Guest is for a share with none."; return MOVED; }
			if (!smbNewUser.empty()) setConfValue(data + "/accounts.conf", "smb_user", smbNewUser, "=");
			setConfValue(data + "/accounts.conf", "smb_password", pw, "=");
			smbNewUser.clear();
			spawn("/usr/libexec/banana/share", "restart");	// the new login now, if it is on
			pw.clear();
			page = entryBack;
			message.clear();
			return CHANGED;
		case ENTRY_HS_ADDR:
		{
			// what answers there: Romhost (then its pairing code) or RomM (then its device code)
			std::string a = trim(pw);
			pw.clear();
			page = entryBack;
			if (a.empty()) { message.clear(); return MOVED; }
			hsStep = 2;
			message = "Asking " + a + "...";
			hsJob.start(syncCmd("probe " + gamesync::shellQuote(a)) + " 2>/dev/null", sync);
			return MOVED;
		}
		case ENTRY_HS_URL:
		{
			std::string a = trim(pw);
			pw.clear();
			page = entryBack;
			if (!a.empty()) hsSetAddress(a);
			return MOVED;
		}
		case ENTRY_HS_PORT:
		{
			std::string a = trim(pw);
			if (!a.empty() && (a.find_first_not_of("0123456789") != std::string::npos || atoi(a.c_str()) < 1 || atoi(a.c_str()) > 65535))
			{
				message = "A port is a number from 1 to 65535, or nothing for the usual one.";
				return MOVED;
			}
			pw.clear();
			page = entryBack;
			hsPort = a.empty() || atoi(a.c_str()) == (hsHttps ? 443 : 80) ? "" : std::to_string(atoi(a.c_str()));
			hsMsg.clear(); hsCause.clear();
			return MOVED;
		}
		case ENTRY_HS_NAME:
		{
			std::string v = trim(pw);
			if (v.empty()) { message = "The name can't be empty."; return MOVED; }
			pw.clear();
			page = entryBack;
			if (v == hsPairedName) { message.clear(); return MOVED; }
			// (a rename still on its way to the server: this one waits its turn rather than the menu waiting on that one)
			if (nameJob.running()) { message = "The last name is still being set. Try again in a moment."; return MOVED; }
			message.clear();
			nameJob.start(syncCmd("rename " + gamesync::shellQuote(v)) + " 2>/dev/null", sync);
			return MOVED;
		}
		case ENTRY_HS_SLOT:
		{
			// (empty, or autosave typed: Autosave. The next sync follows it: a save waiting goes to the new slot, and what
			// was held with the old one is let go, its copy kept in the vault)
			std::string v = trim(pw);
			const std::string f = data + "/settings.conf";
			std::string low = v;
			for (char& ch : low) ch = (char)tolower((unsigned char)ch);
			if (!v.empty() && low != "autosave" && !bsync::slotNameOk(v)) { message = "A slot's name is letters, digits, spaces, - and _, up to 64."; return MOVED; }
			pw.clear();
			page = entryBack;
			const std::string was = hsSlot();
			if (v.empty() || low == "autosave") { setConfValue(f, "homesync_slot", "autosave"); setConfValue(f, "homesync_slot_name", ""); }
			else { setConfValue(f, "homesync_slot", "custom"); setConfValue(f, "homesync_slot_name", v); }
			const std::string now = slotShown = hsSlot();
			message = now == was ? "" : now == "autosave" ? "Saves sync with Autosave from the next sync, as Grout's and RomM's page's do."
				: "Saves sync with " + now + " from the next sync. Only devices set to the same slot share them.";
			if (now != was) fprintf(stderr, "home server: save slot %s\n", now.c_str());
			return MOVED;
		}
		case ENTRY_BETA_PASS:
		{
			if (pw.empty()) { message = "Type the beta password, then START."; return MOVED; }
			// to the script on its stdin, from a file only root reads in /run (memory, gone at the restart)
			std::string f = runDir + "/update-beta.pw";
			int fd = ::open(f.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
			bool ok = fd >= 0 && write(fd, (pw + "\n").data(), pw.size() + 1) == (ssize_t)(pw.size() + 1);
			if (fd >= 0) ::close(fd);
			pw.clear();
			page = entryBack;
			if (!ok) { unlink(f.c_str()); message = "The password couldn't be passed on (" + runDir + " can't be written)."; return MOVED; }
			message = "Checking the password with bananaos-cfw.dev...";
			armed = -1;
			betaJob.start("'" + updateTool + "' beta-login < '" + f + "' 2>&1; rm -f '" + f + "'", sync);
			if (sync) betaDone();
			return MOVED;
		}
		case ENTRY_HS_CODE:
		{
			std::string code = trim(pw);
			pw.clear();
			page = entryBack;
			if (hsKind == "romm")
			{
				// (paired meanwhile from the QR code: nothing more to do. No code: back to the pairing still running, its
				// QR code; one that ended meanwhile says so already. A code: the device flow stopped and the code paired
				// once it has gone)
				if (hsDone) return MOVED;
				if (code.empty()) { if (hsStep == 3) hsMsg = "No code typed: the QR code is still the way to pair."; return MOVED; }
				if (hsStep == 3) hsCancelPair();
				hsStartPair(code);
				return MOVED;
			}
			if (code.empty()) { hsStep = 0; message.clear(); return MOVED; }
			auto q = gamesync::shellQuote;
			hsWasPaired = !homeServer().empty();
			hsStep = 3;
			message = "Pairing with " + hsName + "...";
			std::ofstream(runDir + "/sync.status") << "pairing\n";
			hsRun("pair " + q(hsUrl) + " " + q(code));
			return MOVED;
		}
		case ENTRY_DS_NAME:
		{
			std::string v = trim(pw);
			if (v.size() > 10) { message = "The DS takes 10 characters at most; this one has " + std::to_string(v.size()) + "."; return MOVED; }
			setDsName(v);
			pw.clear();
			page = entryBack;
			message.clear();
			return CHANGED;
		}
		case ENTRY_ART_SEARCH:
		{
			// the collection's names for these words, looked for in the background (the list page waits for them)
			artWords = trim(pw);
			pw.clear();
			if (artWords.empty()) { page = GAME; return MOVED; }
			auto q = gamesync::shellQuote;
			std::string sys = gameKey.substr(0, gameKey.find('/'));
			artNames.clear(); asel = atop = 0; artMatching = false;
			message = "Looking in libretro's collection...";
			artJob.start(q(scrapeTool()) + " --search " + q(sys) + " " + q(artWords) + " 2>/dev/null", sync);
			page = ARTPICK;
			return MOVED;
		}
		case ENTRY_GAME_NAME: case ENTRY_GAME_SORT:
		{
			// the same as the scraped name: none of its own (spaces at either end don't count, as in the library)
			std::string v = trim(pw);
			// (the scraped name typed again, or cleared: none of its own, and the page shows the scraped one)
			if (entry == ENTRY_GAME_NAME && !pgScraped.empty() && v == trim(pgScraped)) v.clear();
			(entry == ENTRY_GAME_NAME ? gameName : gameSort) = v;
			if (entry == ENTRY_GAME_NAME) pgTitle = v.empty() && !pgScraped.empty() ? pgScraped : v.empty() ? pgTitle : v;
			pw.clear();
			page = GAME;
			message.clear();
			return TITLES;
		}
		case ENTRY_GET_SEARCH:
			// (Get games' search: from the systems, a list of every system's games that hold it)
			pickQuery = trim(pw);
			pw.clear();
			page = PICKGAMES;
			if (!pickQuery.empty() && pickLevel == 0) { pickSysSel = -1; pickLevel = 1; }
			if (pickQuery.empty() && pickSysSel < 0) { pickSysSel = 0; pickLevel = 0; }
			pickSel = pickTop = 0;
			if (!pickQuery.empty()) fprintf(stderr, "get games: \"%s\" finds %zu\n", pickQuery.c_str(), pickList().size());
			return MOVED;
		case ENTRY_SEARCH:
			searchText = pw;
			pw.clear();
			close();
			return SEARCH;
		case ENTRY_FOLDER: case ENTRY_RENAME:
			return finishFilesEntry();
		case ENTRY_BSHARE_PIN:
		case ENTRY_BSHARE_MYPIN:
			return finishBshareEntry();
		case ENTRY_SERVER:
			return finishServersEntry();
		}
		return NONE;
	}

	// ---- the RetroAchievements account check --------------------------------------------------------------------
	// The server's own login (dorequest.php r=login2, what rcheevos sends) with the name and password just typed: a
	// pop-up says whether they work before the first game does. libcurl as settings_curl.h has it.

	void Settings::startRaCheck(const std::string& user, const std::string& pass, const std::string& token)
	{
		if (const char* e = getenv("BANANA_RA_CHECK"); e && !strcmp(e, "0")) return;	// (the headless test: no server)
		auto c = std::make_shared<RaCheck>();
		raCheck = c;
		if (!wizard) toast("RetroAchievements", "Checking the account " + user + "...", 0x6ab0ff, 0, 30000);	// (the setup: on its slide)
		std::thread([c, user, pass, token]
		{
			int kind = 3;
			std::string l2 = "No answer from the site: no connection, or it is down";
			Curl cu;
			if (cu.load())
				if (void* h = cu.init())
				{
					enum { WRITEDATA = 10001, URL = 10002, POSTFIELDS = 10015, USERAGENT = 10018, WRITEFUNCTION = 20011, TIMEOUT = 13,
						NOSIGNAL = 99, RESPONSE_CODE = 0x200002 };
					char* eu = cu.escape(h, user.c_str(), (int)user.size());
					char* ep = cu.escape(h, pass.c_str(), (int)pass.size());
					// (no password kept, only RetroArch's login token: the token, as rcheevos logs in with it)
					char* et = pass.empty() && !token.empty() ? cu.escape(h, token.c_str(), (int)token.size()) : nullptr;
					std::string post = std::string("r=login2&u=") + (eu ? eu : "") + (et ? std::string("&t=") + et : "&p=" + std::string(ep ? ep : ""));
					if (et) cu.freep(et);
					if (eu) cu.freep(eu);
					if (ep) cu.freep(ep);
					std::string body;
					long status = 0;
					const char* url = getenv("BANANA_RA_URL");	// (the tests' stand-in for the site)
					cu.setopt(h, URL, url && *url ? url : "https://retroachievements.org/dorequest.php");
					cu.setopt(h, POSTFIELDS, post.c_str());
					cu.setopt(h, USERAGENT, "BananaOS");
					cu.setopt(h, NOSIGNAL, 1L);
					cu.setopt(h, TIMEOUT, 20L);
					cu.setopt(h, WRITEFUNCTION, onBody);
					cu.setopt(h, WRITEDATA, &body);
					if (cu.perform(h) == 0)
					{
						cu.getinfo(h, RESPONSE_CODE, &status);
						if (jsonField(body, "Success") == "true")
						{
							kind = 1;
							std::string name = jsonField(body, "User"), score = jsonField(body, "Score");
							l2 = "Logged in as " + (name.empty() ? user : name) + (score.empty() || score == "0" ? "" : " \xc2\xb7 " + score + " points");
						}
						else
						{
							kind = 2;
							std::string err = jsonField(body, "Error");
							bool wrong = status == 401 || err.find("nvalid") != std::string::npos || err.find("assword") != std::string::npos;
							l2 = wrong ? "Wrong account name or password" : !err.empty() ? err : "The server said no (" + std::to_string(status) + ")";
						}
					}
					cu.cleanup(h);
				}
			std::lock_guard<std::mutex> l(c->mu);
			c->kind = kind;
			c->l2 = l2;
			c->done = true;
		}).detach();
	}

	void Settings::toast(const std::string& l1, const std::string& l2, uint32_t accent, int icon, double ms)
	{
		toast1 = l1; toast2 = l2; toastAccent = accent; toastIcon = icon;
		toastUntil = now + ms;
	}

	// ROCKNIXDS's pop-up card (SuperDrastic's ui.c render_popup): across the top of the top panel, a tile in the accent
	// colour with its pixel sign, the first line in the accent colour and the second in light text
	void Settings::popup(const std::string& l1, const std::string& l2)
	{
		std::string s1 = toast1, s2 = toast2;
		uint32_t a = toastAccent;
		int ic = toastIcon;
		toast1 = l1; toast2 = l2; toastAccent = rnds::accent.base; toastIcon = 0;
		drawPopup();
		toast1 = s1; toast2 = s2; toastAccent = a; toastIcon = ic;
	}

	void Settings::drawToast(double t)
	{
		if (!mOpen || toastUntil <= t) return;
		drawPopup();
	}

	void Settings::drawPopup()
	{
		static const char* const SIGN[3][9] = {
			{ "...###...", "..#####..", "..##.##..", "....##...", "...##....", "...##....", ".........", "...##....", "...##...." },
			{ ".........", "........#", ".......##", "......##.", "#....##..", "##..##...", ".####....", "..##.....", "........." },
			{ "##.....##", ".##...##.", "..##.##..", "...###...", "...###...", "..##.##..", ".##...##.", "##.....##", "........." } };
		const Color light = Color::hex(0xf1ede2), acc = Color::hex(toastAccent);
		box("osd", false, 8, 4, 624, 64);
		float bs = 48, tx = 16, ty = 12;
		be->fill(std::round(X(tx)), std::round(X(ty)), std::round(X(bs)), std::round(X(bs)), acc);
		int k = std::max(1, (int)std::lround(X(bs) / 14));
		float ox = std::round(X(tx + bs / 2)) - 9 * k / 2.0f, oy = std::round(X(ty + bs / 2)) - 9 * k / 2.0f;
		for (int r = 0; r < 9; r++)
			for (int c = 0; c < 9; c++)
				if (SIGN[toastIcon][r][c] == '#') be->fill(std::round(ox + c * k), std::round(oy + r * k), (float)k, (float)k, Color::hex(0x12181f));
		text(fit(toast1, true, 17, 540), true, 17, 78, 14, acc);
		text(fit(toast2, false, 20, 540), false, 20, 78, 37, light);
	}

	// ---- the first-time setup ----------------------------------------------------------------------------------
	// A slide per step (the owner, 2026-10-27: "one thing at a time"): Language (when the card has more than English:
	// first, so every slide after it is in the language picked; a change restarts the menu, which comes back on the
	// next slide), Wi-Fi (a network picked and joined on the Networks page, then a real test: connected, the
	// internet, the clock), Time zone, DS name, RetroAchievements (the login checked with the site), Box art (the
	// fetch started; it goes on in the background) and a summary. Each can be skipped (a Skip choice, or START).
	// banana/setup-step keeps the slide reached, so a restart (a language change, a power cut, a reboot) comes back to
	// it; setup-done is written at the end, as before.
	const char* Settings::slideKey(Slide sl)
	{
		static const char* k[] = { "language", "wifi", "timezone", "name", "retroachievements", "boxart", "done" };
		return k[sl];
	}

	// banana/setup-done says which setup the card went through: "setup 2" this one (0.5.0's slides). An older card's
	// ("done", from 0.4.x) or none runs it once more: the owner, 2026-10-27: everyone gets 0.5.0's setup once, an update
	// too, each slide starting from what the card has
	bool Settings::setupNeeded(const std::string& dataDir)
	{
		std::ifstream f(dataDir + "/setup-done");
		std::string ln;
		std::getline(f, ln);
		return trim(ln) != SETUP_MARK;
	}

	std::string Settings::setupStep(const std::string& dataDir, bool* boot)
	{
		std::ifstream f(dataDir + "/setup-step");
		std::string slide, mode;
		f >> slide >> mode;
		if (boot) *boot = mode != "settings";
		return slide;
	}

	void Settings::openSetup(bool boot, const std::string& at)
	{
		for (auto& it : items) load(it);
		refreshInfo();
		wizard = true;
		wizardBoot = boot;
		setupEnded = false;
		armed = -1;
		message.clear();
		page = SETUP;
		slides.clear();
		for (auto& it : items) if (it.key == "language") { slides.push_back(SL_LANG); langAt = it.at; }
		for (Slide sl : { SL_WIFI, SL_TZ, SL_NAME, SL_RA, SL_ART, SL_DONE }) slides.push_back(sl);
		wskipped.assign(slides.size(), false);
		tLink = tNet = tTime = -1;
		testing = testAfterJoin = autoTested = raAuto = false;
		statusKnown = !wifiOn();	// (off: nothing to wait for)
		raKind = 0; raLine.clear();
		int start = 0;
		for (int i = 0; i < (int)slides.size(); i++) if (at == slideKey(slides[i])) start = i;
		if (wifiOn() && !statusJob.running()) statusJob.start(wifiTool + " status", sync);
		setupGo(start);
	}

	void Settings::setupGo(int slide)
	{
		wsel = std::max(0, std::min((int)slides.size() - 1, slide));
		wpick = 0;
		message.clear();
		// (the boot's setup only, and each slide as it is reached: a restart finds the setup again there)
		if (wizardBoot || slides[wsel] == SL_LANG)
			std::ofstream(data + "/setup-step") << slideKey(slides[wsel]) << " " << (wizardBoot ? "boot" : "settings") << "\n";
		// Wi-Fi already connected (a saved network, or the setup again): tested at once
		if (slides[wsel] == SL_WIFI && wstat.connected && tLink < 0 && !testing) { autoTested = true; startTest(); }
		// an account from before: its login checked with the site straight away (the password is never shown)
		if (slides[wsel] == SL_RA && !raAuto && raKind == 0 && !raCheck && !account("ra_user").empty() &&
			(!account("ra_password").empty() || !account("ra_retroarch_token").empty()))
		{
			raAuto = true;
			startRaCheck(account("ra_user"), account("ra_password"), account("ra_retroarch_token"));
			if (!raCheck) { raKind = 4; raLine = "Saved (not checked here)"; }
		}
	}

	// the time on the clock now, in the time zone in effect (save() sets TZ when the zone changes)
	static std::string clockNow()
	{
		time_t t = time(nullptr);
		struct tm lt;
		localtime_r(&t, &lt);
		char b[8];
		snprintf(b, sizeof b, "%02d:%02d", lt.tm_hour, lt.tm_min);
		return b;
	}

	void Settings::setupDone()
	{
		std::ofstream(data + "/setup-done") << SETUP_MARK << "\n";
		unlink((data + "/setup-step").c_str());
		wizard = false;
		page = LIST;
		if (wizardBoot) { mOpen = false; setupEnded = true; return; }
		// from Settings: back on its row in System's list
		for (int i = 0; i < (int)items.size(); i++) if (items[i].key == "setup") { sel = i; inGroups = false; }
		top = std::max(0, sel - ROWS + 1);
		top = std::max(groupStart(groupOf(sel)), top);
	}

	// the Wi-Fi test: wifi test's lines into a file as they come (link, internet, time), read every 300 ms
	void Settings::startTest()
	{
		if (testJob.running()) return;
		tLink = tNet = tTime = -1;
		tIp.clear();
		tSsid = wstat.ssid;
		testing = true;
		testAfterJoin = false;
		std::string out = runDir + "/wifi-test";
		unlink(out.c_str());
		testJob.start("'" + wifiTool + "' test > '" + out + "' 2>/dev/null", sync);
		testPoll = 0;
		if (sync) pollTest();
	}

	bool Settings::pollTest()
	{
		if (!testing || now < testPoll) return false;
		testPoll = now + 300;
		int a = tLink, b = tNet, c = tTime;
		std::ifstream f(runDir + "/wifi-test");
		for (std::string ln; std::getline(f, ln);)
		{
			std::istringstream in(ln);
			std::string what, res;
			in >> what >> res;
			int v = res == "ok" ? 1 : 0;
			if (what == "link") { tLink = v; in >> tIp; }
			else if (what == "internet") tNet = v;
			else if (what == "time") tTime = v;
		}
		std::string out;
		bool ended = testJob.take(out) || !testJob.running();
		if (ended)
		{
			testing = false;
			// a step it never got to failed with the one before it
			if (tLink < 0) tLink = 0;
			if (tNet < 0) tNet = 0;
			if (tTime < 0) tTime = 0;
			wpick = 0;	// the first choice: Next when it all worked, Test again when not
			if (tTime == 1) for (auto& it : items) if (it.key == "timezone") load(it);
		}
		return ended || a != tLink || b != tNet || c != tTime;
	}

	std::vector<Settings::Choice> Settings::setupChoices()
	{
		std::vector<Choice> r;
		Item* tz = nullptr; Item* lg = nullptr;
		for (auto& it : items) { if (it.key == "timezone") tz = &it; if (it.key == "language") lg = &it; }
		switch (slides[wsel])
		{
		case SL_LANG:
			// (Next first: A through the setup keeps what the card has; left and right change the value from either row)
			r.push_back({ "Next", "", SA_NEXT });
			if (lg) r.push_back({ "Language", lg->names[std::max(0, std::min((int)lg->names.size() - 1, langAt))], SA_LANG });
			break;
		case SL_WIFI:
			// connected (a network from before, or one just joined): A keeps it and goes on, the test or not
			if (testing && wstat.connected) { r.push_back({ "Next", "", SA_NEXT }); r.push_back({ "Choose another network", "", SA_NETWORKS }); break; }
			if (testing) { r.push_back({ "Testing the connection", "", SA_WAIT }); r.push_back({ "Skip for now", "", SA_SKIP }); break; }
			if (!statusKnown && joining.empty()) { r.push_back({ "Looking at the connection", "", SA_WAIT }); r.push_back({ "Choose a network", "", SA_NETWORKS }); r.push_back({ "Skip for now", "", SA_SKIP }); break; }
			if (!joining.empty()) { r.push_back({ "Choose another network", "", SA_NETWORKS }); r.push_back({ "Skip for now", "", SA_SKIP }); break; }
			if (tLink == 1 && tNet == 1)
			{
				r.push_back({ "Next", "", SA_NEXT });
				r.push_back({ "Test again", "", SA_TEST });
				r.push_back({ "Choose another network", "", SA_NETWORKS });
				break;
			}
			if (wstat.connected)
			{
				r.push_back({ tLink < 0 ? "Test the connection" : "Test again", "", SA_TEST });
				r.push_back({ "Choose another network", "", SA_NETWORKS });
				r.push_back({ "Skip for now", "", SA_SKIP });
				break;
			}
			r.push_back({ "Choose a network", "", SA_NETWORKS });
			r.push_back({ "Skip for now", "", SA_SKIP });
			break;
		case SL_TZ:
			r.push_back({ "Next", "", SA_NEXT });
			if (tz) r.push_back({ "Time zone", lang::tr(tz->names[tz->at]) + " (" + clockNow() + ")", SA_TZ });
			break;
		case SL_NAME:
			if (!dsName().empty()) { r.push_back({ "Next", "", SA_NEXT }); r.push_back({ "Change the name", dsName(), SA_NAME }); }
			else { r.push_back({ "Type a name", "", SA_NAME }); r.push_back({ "Skip for now", "", SA_SKIP }); }
			break;
		case SL_RA:
		{
			std::string user = account("ra_user");
			const bool saved = !user.empty() && (!account("ra_password").empty() || !account("ra_retroarch_token").empty());
			// an account from before (an update, the setup again): checked as the slide comes, kept with A
			if (raCheck && saved) { r.push_back({ "Next", "", SA_NEXT }); r.push_back({ "Log in with another account", "", SA_RA }); break; }
			if (raCheck) { r.push_back({ "Checking the login", "", SA_WAIT }); r.push_back({ "Skip for now", "", SA_SKIP }); break; }
			if (raKind == 1 || raKind == 4) { r.push_back({ "Next", "", SA_NEXT }); r.push_back({ "Log in with another account", "", SA_RA }); break; }
			if (raKind == 2) { r.push_back({ "Try again", "", SA_RA }); r.push_back({ "Skip for now", "", SA_SKIP }); break; }
			if (raKind == 3 && saved) { r.push_back({ "Keep it and go on", "", SA_NEXT }); r.push_back({ "Check again", "", SA_RACHECK }); r.push_back({ "Log in with another account", "", SA_RA }); break; }
			if (raKind == 3) { r.push_back({ "Check again", "", SA_RACHECK }); r.push_back({ "Log in with another account", "", SA_RA }); r.push_back({ "Skip for now", "", SA_SKIP }); break; }
			if (saved)
			{
				r.push_back({ "Next", "", SA_NEXT });
				r.push_back({ "Check the login", user, SA_RACHECK });
				r.push_back({ "Log in with another account", "", SA_RA });
				break;
			}
			r.push_back({ "Log in", "", SA_RA });
			r.push_back({ "Skip for now", "", SA_SKIP });
			break;
		}
		case SL_ART:
			if (scraping()) { r.push_back({ "Next", "", SA_NEXT }); break; }
			if (scrapeLine.empty() && artCount && artCount().first > 0)
			{
				// fetched before (an update, the setup again): kept; new games' art on a press
				r.push_back({ "Next", "", SA_NEXT });
				r.push_back({ "Fetch art for new games", "", SA_ART });
				break;
			}
			if (scrapeLine.compare(0, 4, "done") == 0) { r.push_back({ "Next", "", SA_NEXT }); r.push_back({ "Fetch again", "", SA_ART }); break; }
			r.push_back({ scrapeLine.compare(0, 5, "error") == 0 ? "Try again" : "Start fetching box art", "", SA_ART });
			r.push_back({ "Skip for now", "", SA_SKIP });
			break;
		case SL_DONE:
			r.push_back({ "Finish", "", SA_FINISH });
			break;
		}
		return r;
	}

	std::string Settings::setupState()
	{
		if (!wizard || page != SETUP) return std::string("closed page=") + std::to_string((int)page) + " open=" + (mOpen ? "1" : "0");
		std::string r = std::string("slide=") + slideKey(slides[wsel]) + " pick=" + std::to_string(wpick) + " choices=";
		auto ch = setupChoices();
		for (size_t i = 0; i < ch.size(); i++) r += (i ? "|" : "") + ch[i].label;
		r += " link=" + std::to_string(tLink) + " net=" + std::to_string(tNet) + " time=" + std::to_string(tTime) + " ra=" + std::to_string(raKind);
		r += " values=";
		for (size_t i = 0; i < ch.size(); i++) r += (i ? "|" : "") + ch[i].value;
		return r;
	}

	Settings::Result Settings::setupAct(SetupAct a)
	{
		Item* tz = nullptr; Item* lg = nullptr;
		for (auto& it : items) { if (it.key == "timezone") tz = &it; if (it.key == "language") lg = &it; }
		const Slide sl = slides[wsel];
		switch (a)
		{
		case SA_WAIT: return NONE;
		case SA_SKIP: case SA_NEXT:
			if (sl == SL_LANG && lg && langAt != lg->at)
			{
				// the language picked: saved, and the menu starts again in it on the next slide
				lg->at = langAt;
				save(*lg);
				std::ofstream(data + "/setup-step") << slideKey(slides[wsel + 1]) << " " << (wizardBoot ? "boot" : "settings") << "\n";
				return LANGUAGE;
			}
			wskipped[wsel] = a == SA_SKIP;
			if (sl == SL_DONE) return setupAct(SA_FINISH);
			setupGo(wsel + 1);
			return MOVED;
		case SA_FINISH: setupDone(); return wizardBoot ? CLOSED : CHANGED;
		case SA_LANG:
			if (lg) openLangPick(true);
			return MOVED;
		case SA_TZ:
			if (tz) { tz->at = (tz->at + 1) % (int)tz->values.size(); save(*tz); }
			return CHANGED;
		case SA_NETWORKS:
			if (!wifiOn())
			{
				setConfValue(data + "/settings.conf", "wifi", "on");
				for (auto& it : items) if (it.key == "wifi") load(it);
				spawn(wifiTool.c_str(), "up");
			}
			tLink = tNet = tTime = -1;
			testAfterJoin = true;	// the network joined there is tested as soon as it has an address
			openNetworks();
			return MOVED;
		case SA_TEST: startTest(); return MOVED;
		case SA_NAME: startEntry(ENTRY_DS_NAME, "The DS's name", "10 characters at most", SETUP, dsName()); return MOVED;
		case SA_RA:
			raKind = 0; raLine.clear();
			startEntry(ENTRY_RA_USER, "RetroAchievements", "Account name", SETUP, account("ra_user"));
			return MOVED;
		case SA_RACHECK:
			raKind = 0; raLine.clear();
			startRaCheck(account("ra_user"), account("ra_password"), account("ra_retroarch_token"));
			if (!raCheck) { raKind = 4; raLine = "Saved (not checked here)"; }	// (the test's BANANA_RA_CHECK=0)
			return MOVED;
		case SA_ART: startScrape(); return MOVED;
		}
		return NONE;
	}

	Settings::Result Settings::pressSetup(Key k)
	{
		auto ch = setupChoices();
		int n = (int)ch.size();
		wpick = std::max(0, std::min(n - 1, wpick));
		Item* tz = nullptr; Item* lg = nullptr;
		for (auto& it : items) { if (it.key == "timezone") tz = &it; if (it.key == "language") lg = &it; }
		switch (k)
		{
		case Key::UP: case Key::DOWN:
			if (n < 2) return NONE;
			wpick = (wpick + (k == Key::UP ? -1 : 1) + n) % n;
			return MOVED;
		case Key::LEFT: case Key::RIGHT: case Key::L: case Key::R:
		{
			// the value rows: the time zone and the language, either way
			int d = k == Key::LEFT || k == Key::L ? -1 : 1;
			for (int i = 0; i < n; i++) if (ch[i].act == SA_TZ || ch[i].act == SA_LANG) wpick = i;	// (onto the value's row)
			if (n && ch[wpick].act == SA_TZ && tz)
			{
				int m = (int)tz->values.size();
				tz->at = (tz->at + d + m) % m;
				save(*tz);
				return CHANGED;
			}
			if (n && ch[wpick].act == SA_LANG && lg)
			{
				(void)d;
				openLangPick(true);	// (the list, as A does)
				return MOVED;
			}
			return NONE;
		}
		case Key::A: return n ? setupAct(ch[wpick].act) : NONE;
		case Key::START:
			// past this slide (Skip, or Next when it is done; Finish on the last)
			if (slides[wsel] == SL_DONE) return setupAct(SA_FINISH);
			for (auto& c : ch) if (c.act == SA_NEXT || c.act == SA_SKIP) return setupAct(c.act);
			return setupAct(SA_SKIP);
		case Key::B:
			if (wsel > 0) { setupGo(wsel - 1); return MOVED; }
			if (!wizardBoot) { wizard = false; page = LIST; unlink((data + "/setup-step").c_str()); return MOVED; }	// out, back to Settings
			return NONE;
		default: return NONE;
		}
	}

	// a 9x9 sign (the pop-up's): 0 "i", 1 a tick, 2 a cross; at x, y (CSS px), k device px a pixel
	static const char* const SETUP_SIGN[3][9] = {
		{ "...###...", "..#####..", "..##.##..", "....##...", "...##....", "...##....", ".........", "...##....", "...##...." },
		{ ".........", "........#", ".......##", "......##.", "#....##..", "##..##...", ".####....", "..##.....", "........." },
		{ "##.....##", ".##...##.", "..##.##..", "...###...", "...###...", "..##.##..", ".##...##.", "##.....##", "........." } };

	void Settings::renderSetup()
	{
		SPal p = pal(light);
		const Slide sl = slides[wsel];
		Item* tz = nullptr;
		for (auto& it : items) if (it.key == "timezone") tz = &it;
		const std::string ra = account("ra_user");
		const int nSteps = (int)slides.size();
		auto sign = [&](int which, float x, float y, const Color& c)
		{
			int k = std::max(1, (int)std::lround(2 * s));
			float ox = std::round(X(x)), oy = std::round(X(y));
			for (int r = 0; r < 9; r++)
				for (int cc = 0; cc < 9; cc++)
					if (SETUP_SIGN[which][r][cc] == '#') be->fill(ox + cc * k, oy + r * k, (float)k, (float)k, c);
		};
		const Color good = Color::hex(0x6ad07a), bad = Color::hex(0xff7a4a);
		// a line of the result: a sign (tick, cross, or three dots going round while it runs) and its words
		auto check = [&](int state, const std::string& t, float y)
		{
			if (state == 1) sign(1, 50, y + 3, good);
			else if (state == 0) sign(2, 50, y + 3, bad);
			else if (state == -2) sign(0, 50, y + 3, p.muted);
			else
			{
				int lit = (int)(now / 250) % 3;
				for (int i = 0; i < 3; i++) be->fill(std::round(X(50 + i * 7)), std::round(X(y + 9)), std::round(X(4)), std::round(X(4)), i == lit ? p.ink : p.muted);
			}
			text(fit(t, false, 20, 500), false, 20, 80, y, state == 0 ? p.ink : state == 1 ? p.ink : p.muted);
		};

		static const char* icons[] = { "book", "phone", "recent", "nds", "gamepad", "picture", "fav" };
		static const char* titles[] = { "Language", "Wi-Fi", "Time zone", "DS name", "RetroAchievements", "Box art", "All set" };
		std::string status, help;
		switch (sl)
		{
		case SL_LANG:
			help = "The menu's language, and the settings' and the emulators' menus. The rest of the setup is in the language picked.";
			break;
		case SL_WIFI:
			status = testing && wstat.connected ? "Connected to " + wstat.ssid : testing ? "Testing " + tSsid + "..." : !joining.empty() ? "Joining " + joining + "..." :
				!statusKnown ? "Looking at the connection..." :
				wstat.connected ? "Connected to " + wstat.ssid : wifiOn() ? "Not connected" : "Off";
			help = "Your home network: achievements, the clock, box art and updates need it. Pick it from the networks around, type its password, and the connection is tested.";
			break;
		case SL_TZ:
			status = tz ? clockNow() : "";
			help = "For the clock on the top screen and the games' own clocks. Left and right change it" +
				std::string(tTime == 1 ? "; the time itself came from the internet." : ".");
			break;
		case SL_NAME:
			status = dsName().empty() ? "Not set" : dsName();
			help = "Your name on the DS, as a real one asks for it the first time: Mario Kart's records, Pictochat, a game's save. 10 characters at most. Leave it and the emulators use their own.";
			break;
		case SL_RA:
			status = raCheck ? "Checking " + ra + "..." : raKind == 1 ? "Logged in as " + ra : raKind == 2 ? "Not logged in" : raKind == 3 ? "No answer" : ra.empty() ? "Not logged in" : ra;
			help = "Your retroachievements.org account: DraStic and RetroArch unlock achievements with it. The login is checked with the site. No account? Skip this: it can be added later.";
			break;
		case SL_ART:
			status = scrapeShort();
			if (scrapeLine.empty() && artCount)
			{
				auto [have, all] = artCount();
				if (have > 0) status = std::to_string(have) + " of " + std::to_string(all) + " games have art";
			}
			help = scraping() ? "Fetching covers and title screens. It carries on in the background while you finish the setup; the menu shows the art as it comes."
				: "Covers, title screens, genres and years for the games on the card, from libretro's free collections: no account needed. Settings > Look & sound > Scrape artworks runs it again for new games.";
			break;
		case SL_DONE:
			help = "Everything here is in Settings too (START in the menu), and this setup is under System > First-time setup.";
			break;
		}

		// ---- top panel: the step, its title and state, what it is for, the result ----
		beginScreen(0);
		box("screen", false, 0, 0, 640, 480);
		box("hero", false, 18, 20, 604, 436);
		icon(icons[sl], 50, 52, 3);
		std::string stepLine = lang::tr("First-time setup") + "  \xc2\xb7  " + lang::tr("Step {n} of {m}");
		for (auto [k, v] : { std::pair<std::string, std::string>{ "{n}", std::to_string(wsel + 1) }, { "{m}", std::to_string(nSteps) } })
			if (size_t at = stepLine.find(k); at != std::string::npos) stepLine.replace(at, k.size(), v);
		rawText = true;	// (translated piece by piece above)
		text(stepLine, true, 17, 170, 58, p.muted, true, 1.4f);
		rawText = false;
		text(titles[sl], true, 30, 170, 84, p.ink);
		if (!status.empty()) text(fit(status, true, 22, 420), true, 22, 170, 126, p.accent);
		float y = 186;
		if (sl == SL_DONE)
		{
			// the summary: each step's outcome
			auto row = [&](const std::string& label, const std::string& value, int st)
			{
				sign(st == 1 ? 1 : st == 0 ? 2 : 0, 50, y + 3, st == 1 ? good : st == 0 ? bad : p.muted);
				float lw = text(label, true, 19, 80, y, p.ink);
				text(fit(value, false, 19, 540 - lw - 16), false, 19, 80 + lw + 14, y, p.muted);
				y += 34;
			};
			auto skipped = [&](Slide x) { for (int i = 0; i < nSteps; i++) if (slides[i] == x) return (bool)wskipped[i]; return false; };
			row("Wi-Fi", wstat.connected ? wstat.ssid + (tNet == 0 ? " (no internet)" : "") : skipped(SL_WIFI) ? "Skipped" : "Not connected", wstat.connected && tNet != 0 ? 1 : -1);
			row("Time zone", tz ? tz->names[tz->at] : "", 1);
			row("DS name", dsName().empty() ? "Not set" : dsName(), dsName().empty() ? -1 : 1);
			row("RetroAchievements", raKind == 1 ? ra : raKind == 2 ? "Login failed" : !ra.empty() ? ra : skipped(SL_RA) ? "Skipped" : "Not logged in",
				raKind == 1 ? 1 : raKind == 2 ? 0 : -1);
			auto art = artCount ? artCount() : std::pair<int, int>(0, 0);
			bool artBefore = scrapeLine.empty() && art.first > 0;	// (fetched before: an update, the setup again)
			row("Scrape artworks", scraping() ? "Fetching in the background" : scrapeLine.compare(0, 4, "done") == 0 ? scrapeShort() :
				artBefore ? std::to_string(art.first) + " of " + std::to_string(art.second) + " games have art" : skipped(SL_ART) ? "Skipped" : "Not fetched",
				scraping() || scrapeLine.compare(0, 4, "done") == 0 || artBefore ? 1 : -1);
			wrapped(help, 18, 50, y + 10, 540, 2, p.muted);
		}
		else
		{
			wrapped(message.empty() ? help : message, 20, 50, y, 540, 4, p.muted);
			y = 312;
			if (sl == SL_WIFI && (testing || tLink >= 0))
			{
				check(tLink, tLink == 1 ? "Connected, address " + tIp : tLink == 0 ? "No connection: no address from the network" : "Connected", y);
				if (tLink != 0) check(testing && tNet < 0 ? -1 : tNet, tNet == 0 ? "No internet: the network doesn't reach it" : "Internet", y + 36);
				if (tLink != 0 && tNet != 0) check(testing && tTime < 0 ? -1 : tTime, tTime == 1 ? "Clock set from the internet" : tTime == 0 ? "The clock couldn't be set (time server)" : "Clock", y + 72);
			}
			else if (sl == SL_WIFI && !joining.empty())
				check(-1, "Joining " + joining, y);
			else if (sl == SL_RA && (raCheck || raKind))
				check(raCheck ? -1 : raKind == 1 ? 1 : raKind == 4 ? -2 : 0, raCheck ? "Asking retroachievements.org..." : raLine, y);
			else if (sl == SL_ART && scraping())
				scrapeBar(50, y + 6, 540);
			else if (sl == SL_LANG)
			{
				// who translated each language (the translators' credit, as on the Language row)
				float ly = 300;
				for (auto& l : lang::available(assets + "/../lang"))
				{
					if (l.by.empty()) continue;
					rawText = true;
					float w = text(l.name, true, 19, 50, ly, p.ink);
					rawText = false;
					text(fit(lang::tr("translated by") + " " + l.by, false, 19, 520 - w), false, 19, 50 + w + 10, ly, p.muted);
					ly += 32;
					if (ly > 400) break;
				}
			}
		}
		be->endScreen();

		// ---- bottom panel: the step's progress, the choices, B and A ----
		beginScreen(1);
		box("screen", false, 0, 0, 640, 480);
		box("bubble", false, 18, 14, 604, 54);
		text(titles[sl], true, 22, 38, 28, p.ink);
		// the progress: a square a step, the one now wider, in the accent; done ones light, the rest dim
		{
			float dw = 12, gap = 8, wide = 28, w = (nSteps - 1) * (dw + gap) + wide;
			float x = 602 - w;
			for (int i = 0; i < nSteps; i++)
			{
				float ww = i == wsel ? wide : dw;
				be->fill(std::round(X(x)), std::round(X(35)), std::round(X(ww)), std::round(X(12)), i == wsel ? p.accent : i < wsel ? p.ink : p.line);
				x += ww + gap;
			}
		}
		auto ch = setupChoices();
		wpick = std::max(0, std::min((int)ch.size() - 1, wpick));
		for (int r = 0; r < (int)ch.size(); r++)
		{
			bool on = r == wpick;
			float ry = SETUP_Y + r * SETUP_PITCH;
			box(on ? "pick" : "slot", on, 18, ry, 604, SETUP_H);
			Color c = ch[r].act == SA_WAIT ? (on ? p.onPick : p.muted) : on ? p.onPick : p.ink;
			bool valueRow = ch[r].act == SA_TZ;	// (the arrows: the language opens a list instead)
			float lw = text(ch[r].label, true, 20, 40, ry + 17, c);
			if (ch[r].value.empty()) continue;
			float room = 560 - lw - 30 - (valueRow ? 44 : 0);
			if (ch[r].act == SA_LANG) rawText = true;	// (each language in its own words)
			std::string v = fit(ch[r].value, true, 19, room);
			float vw = text(v, true, 19, 0, 0, c, false, 0, true);
			if (valueRow)
			{
				arrow(true, 578, ry + 22, c);
				text(v, true, 19, 568 - vw, ry + 18, c);
				arrow(false, 558 - vw - 2 - std::round(13 / 2.0f + 1), ry + 22, c);
			}
			else text(v, true, 19, 588 - vw, ry + 18, on ? p.onPick : p.muted);
			rawText = false;
		}
		// what is waiting: the Wi-Fi test or the login, said under the choices too
		if (wsel > 0 || !wizardBoot)
		{
			float bw = faceWidth("B", "Back");
			face("B", "Back", 18, bw);
		}
		if (sl != SL_DONE)
		{
			float sw = faceWidth("START", "Skip");
			face("START", "Skip", 320 - sw / 2, sw);
		}
		float aw = faceWidth("A", "OK");
		face("A", "OK", 622 - aw, aw);
		be->endScreen();
	}

	// a title card on black: the host's arrival ("Welcome to", over the BANANAOS word it draws itself) and the Welcome
	// at the end of the setup
	void Settings::renderCard(const std::string& l1, const std::string& l2, float y, float size)
	{
		SPal p = pal(light);
		beginScreen(0);
		be->fill(0, 0, X(640), X(480), Color::hex(0x000000));
		float w = text(l1, true, size, 0, 0, p.ink, false, 0, true);
		text(l1, true, size, std::round(320 - w / 2), y, Color::hex(0xf1ede2));
		if (!l2.empty())
		{
			float w2 = text(l2, false, 20, 0, 0, p.muted, false, 0, true);
			text(l2, false, 20, std::round(320 - w2 / 2), y + size * 1.6f, Color::hex(0xa39d8e));
		}
		be->endScreen();
		beginScreen(1);
		be->fill(0, 0, X(640), X(480), Color::hex(0x000000));
		be->endScreen();
	}

	// ---- box art: banana-scrape --------------------------------------------------------------------------------
	bool Settings::pollScrape(double t)
	{
		if (t < scrapeNext) return false;
		scrapeNext = t + 500;
		// (the run folder: /run/banana, or the tests' BANANA_RUN, where banana-scrape writes it too)
		const std::string status = runDir + "/scrape.status";
		std::string ln = readLine(status);
		// a run that is gone (banana-scrape crashed, was killed, or never started): "running" with no word for 90 s
		// and no scraper alive (its pid in awake.pid) is over, so the row can be started again (it said Running until
		// a restart)
		struct stat st;
		if (ln.compare(0, 8, "running ") == 0 && stat(status.c_str(), &st) == 0 && time(nullptr) - st.st_mtime > 90)
		{
			int pid = 0;
			std::ifstream(runDir + "/awake.pid") >> pid;
			if (pid <= 0 || kill(pid, 0) != 0)
			{
				ln = "error stopped";
				std::ofstream(status) << ln << "\n";
			}
		}
		if (ln == scrapeLine) return false;
		bool was = scraping();
		scrapeLine = ln;
		if (was && ln.compare(0, 5, "done ") == 0) libChanged = true;	// the art is there: the library again
		return true;
	}

	void Settings::startScrape()
	{
		if (scraping()) return;
		if (!wifiOn()) { message = "Wi-Fi is off: switch it on in Network first."; return; }
		std::ofstream(runDir + "/scrape.status") << "running 0 0 |starting\n";
		// the line just written, not empty: scraping() is true at once, so a second start is refused and followArt
		// (Settings closed) polls it - an empty line would leave an auto-started fetch unfollowed (#289)
		scrapeLine = "running 0 0 |starting";
		scrapeNext = 0;
		const char* prog = getenv("BANANA_SCRAPE");	// (another build of it, for testing)
		spawn(prog && *prog ? prog : "/usr/bin/banana-scrape", nullptr);
	}

	bool Settings::artForNewGames()
	{
		if (scraping() || !wifiOn()) return false;
		startScrape();
		return true;
	}

	// Look & sound's Scrape artworks row: the games with a cover (never "Not yet"), else what a fetch is doing
	std::string Settings::artShort() const
	{
		if (scraping() || scrapeLine.compare(0, 5, "error") == 0) return scrapeShort();
		if (artCount)
		{
			auto [have, all] = artCount();
			if (all > 0) return have > 0 ? std::to_string(have) + " of " + std::to_string(all) + " games" : "None yet";
		}
		std::string v = scrapeShort();
		return v == "Not yet" ? "" : v;
	}

	std::string Settings::scrapeShort() const
	{
		std::istringstream in(scrapeLine);
		std::string state;
		in >> state;
		if (state == "running") { int a = 0, b = 0; in >> a >> b; return b ? std::to_string(a) + " / " + std::to_string(b) : "Starting"; }
		if (state == "done") { int a = 0, b = 0; in >> a >> b; return std::to_string(a) + " of " + std::to_string(b) + " found"; }
		if (state == "error") return scrapeLine.find("connection") != std::string::npos ? "No connection" : "Didn't work";
		return "Not yet";
	}

	void Settings::scrapeBar(float x, float y, float w)
	{
		SPal p = pal(light);
		std::istringstream in(scrapeLine);
		std::string state, rest;
		int a = 0, b = 0;
		in >> state >> a >> b;
		std::getline(in, rest);
		rest = trim(rest);
		std::string sys = rest.substr(0, rest.find('|')), game = rest.find('|') == std::string::npos ? "" : rest.substr(rest.find('|') + 1);
		be->fill(X(x), X(y), X(w), X(14), p.line);
		if (b > 0) be->fill(X(x + 2), X(y + 2), X((w - 4) * a / b), X(10), p.accent);
		text(fit(sys.empty() ? "Starting" : sys, true, 17, w), true, 17, x, y + 26, p.ink);
		text(fit(game, false, 16, w), false, 16, x, y + 52, p.muted);
	}

	// ---- home server sync: banana-sync ------------------------------------------------------------------------------
	std::string Settings::syncTool() const
	{
		return gamesync::syncTool();
	}
	std::string Settings::syncCmd(const std::string& args) const
	{
		size_t s = data.rfind('/');
		std::string root = s == std::string::npos || s == 0 ? "/" : data.substr(0, s);
		auto q = gamesync::shellQuote;
		// (and the menu's run folder, where it reads the status and the pid: /run/banana, or the tests' BANANA_RUN)
		return q(syncTool()) + " --root " + q(root) + " --conf " + q(data + "/romsync.json") + " --settings " + q(data + "/settings.conf") +
			" --run " + q(runDir) + " --status " + q(runDir + "/sync.status") + " " + args;
	}
	pid_t Settings::hsRun(const std::string& args)
	{
		// the card's root is the folder above banana/ (/data); the pairing and the settings are banana/'s
		// (the run's own session, so its process group's id is the pid handed back through the pipe: a pairing stopped
		// before banana-sync has written sync.pid is stopped through that group)
		std::string cmd = syncCmd(args) + " >/dev/null 2>&1";
		int fd[2];
		if (pipe2(fd, O_CLOEXEC) != 0) fd[0] = fd[1] = -1;
		pid_t p = fork();
		if (p == 0)
		{
			pid_t g = fork();
			if (g == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)nullptr); _exit(127); }
			if (fd[1] >= 0 && write(fd[1], &g, sizeof g) != (ssize_t)sizeof g) {}
			_exit(0);
		}
		if (fd[1] >= 0) ::close(fd[1]);
		pid_t g = 0;
		if (p > 0 && fd[0] >= 0 && read(fd[0], &g, sizeof g) != (ssize_t)sizeof g) g = 0;
		if (fd[0] >= 0) ::close(fd[0]);
		if (p > 0) waitpid(p, nullptr, 0);
		return g > 0 ? g : 0;
	}
	std::string Settings::homeServer() const
	{
		// (read again only when it has changed: rows ask for it every frame and the menu's poll twice a second, and the
		// file holds every save's and file's state, hundreds of KB on a large library. Each write of it is a new file
		// renamed over the old one, so its inode alone changes with every write; its size and time too, for one put
		// there by hand)
		struct stat st;
		const std::string f = data + "/romsync.json";
		const std::string sig = ::stat(f.c_str(), &st) != 0 ? "none" : std::to_string((long long)st.st_ino) + ":" + std::to_string((long long)st.st_size) + ":" +
			std::to_string((long long)st.st_mtim.tv_sec) + "." + std::to_string((long long)st.st_mtim.tv_nsec);
		if (sig == hsPairedSig) return hsPaired;
		hsPairedSig = sig;
		JPtr j = readJsonFile(f);
		bool paired = j && j->isObj() && !j->str("token").empty();
		hsPaired = !paired ? "" : j->str("serverName").empty() ? j->str("server") : j->str("serverName");
		hsPairedKind = paired ? j->str("backend", "romhost") : "";	// (none named is Romhost, as banana-sync reads it)
		hsPairedUrl = paired ? j->str("server") : "";
		hsPairedName = paired ? j->str("name") : "";
		// (what Manage saves has to settle, counted for its row and the Home server row above it)
		auto count = [&](const char* k) { const JVal* o = paired ? j->get(k) : nullptr; return o && o->isObj() ? (int)o->obj.size() : 0; };
		hsConflicts = count("conflicts");
		hsHeld = count("held");
		return hsPaired;
	}
	std::string Settings::hsSettleShort() const
	{
		homeServer();
		std::string s = hsConflicts ? std::to_string(hsConflicts) + (hsConflicts == 1 ? " conflict" : " conflicts") : "";
		if (hsHeld) s += (s.empty() ? "" : ", ") + std::to_string(hsHeld) + " held";
		return s;
	}
	std::string Settings::hsBackend() const
	{
		homeServer();
		return hsPairedKind;
	}
	// a pairing turns Auto sync on (Leaving a game) when it is off: saves going to the server without a press is what the
	// pairing is for. The Paired screen says so, and Auto sync turns it off again
	bool Settings::hsTurnAutoOn()
	{
		// (a first pairing's alone: a handheld paired already when this pairing began has these as its owner left them,
		// off among them, and pairing it again, or with another server, leaves them so)
		if (hsWasPaired) return false;
		const std::string f = data + "/settings.conf";
		if (getConfValue(f, "homesync_auto", "off") != "off") return false;
		setConfValue(f, "homesync_auto", "quit");
		fprintf(stderr, "home server: Auto sync on (Leaving a game)\n");
		return true;
	}
	// and Sync before playing, for a RomM that keeps save slots (5.4 and newer, as the pairing found it): the save from
	// another handheld comes before the game rather than a conflict after it. A RomM before 5.4 has no sync before a
	// game to turn on
	bool Settings::hsTurnLaunchOn()
	{
		if (hsWasPaired) return false;
		JPtr j = readJsonFile(data + "/romsync.json");
		const std::string ver = j && j->isObj() ? j->str("serverVersion") : "";
		if (ver.empty() || !bsync::versionAtLeast(ver, 5, 4, 0)) return false;
		const std::string f = data + "/settings.conf";
		if (getConfValue(f, "homesync_launch", "off") != "off") return false;
		setConfValue(f, "homesync_launch", "on");
		fprintf(stderr, "home server: Sync before playing on\n");
		return true;
	}
	bool Settings::hsSlotsKept()
	{
		JPtr j = readJsonFile(data + "/romsync.json");
		const std::string ver = j && j->isObj() ? j->str("serverVersion") : "";
		return !ver.empty() && bsync::versionAtLeast(ver, 5, 4, 0);
	}
	std::string Settings::hsSlot()
	{
		const std::string f = data + "/settings.conf";
		return bsync::slotOf(getConfValue(f, "homesync_slot", "autosave"), getConfValue(f, "homesync_slot_name", ""));
	}
	void Settings::hsRebuild()
	{
		std::string key = sel < (int)items.size() ? items[sel].key : "";
		std::string section = sel < (int)items.size() ? items[sel].section : "";
		items.clear();
		build();
		loadAll();
		// (the same row, else the Server row when it was this page's, else the first)
		sel = 0;
		for (size_t i = 0; i < items.size(); i++) if (items[i].key == key) { sel = (int)i; break; }
		if (items[sel].key != key && section == "Home server")
			for (size_t i = 0; i < items.size(); i++) if (items[i].key == "hs_server") { sel = (int)i; break; }
		top = std::max(groupStart(groupOf(sel)), std::min(sel, std::max(0, groupEnd(groupOf(sel)) - ROWS)));
		armed = -1;
	}
	void Settings::startPairing()
	{
		if (hsStep == 3) return;	// (waiting for RomM's approval or the server's answer)
		if (hsJob.running()) return;	// (still looking, or asking an address: that answer first)
		if (!wifiOn()) { message = "Wi-Fi is off: switch it on in Network first."; return; }
		// Romhost answers a broadcast; nothing (or RomM, which doesn't): its address is typed
		hsStep = 1;
		message = "Looking for a home server on the network...";
		hsJob.start("'" + syncTool() + "' discover 2>/dev/null", sync);
	}
	bool Settings::startSync(bool gamesOnly)
	{
		if (syncing() || syncWifiUntil > 0) return false;
		syncGamesOnly = gamesOnly;
		if (homeServer().empty()) { message = "Not paired yet: Server, above, pairs the handheld."; return false; }
		if (!wifiOn()) { message = "Wi-Fi is off: switch it on in Network first."; return false; }
		// (Wi-Fi coming back, as it is for a few seconds after a wake: waited for, up to 20 s as the sync before a game
		// does, rather than a sync that can't find the server's name. On the device that read "Error (curl 6)")
		gamesync::WifiFacts f = wifiFacts ? wifiFacts() : gamesync::readWifi(runDir);
		if (gamesync::wifiStage(f) == gamesync::Wifi::ComingUp)
		{
			syncWifiUntil = now + 20000;
			std::ofstream(runDir + "/sync.status") << "running 0 0 Waiting for Wi-Fi|\n";
			syncLine.clear();
			syncNext = 0;
			fprintf(stderr, "home server: the sync waits for Wi-Fi\n");
			return true;
		}
		runSync();
		return true;
	}
	void Settings::runSync()
	{
		std::ofstream(runDir + "/sync.status") << "running 0 0 |\n";
		syncLine.clear();
		syncNext = 0;
		// (Get games' own run brings the games asked for and leaves the saves to the syncs that are for them; its group
		// kept, for a run that ends before saying anything and for Stop before it has written sync.pid)
		syncGroup = hsRun(syncGamesOnly ? "sync --games-only" : "sync");
	}
	// the sync waiting for Wi-Fi: started once it has an address, or at the 20 s (a sync that can't reach the server then
	// says so)
	bool Settings::pollSyncWifi()
	{
		if (syncWifiUntil <= 0) return false;
		gamesync::WifiFacts f = wifiFacts ? wifiFacts() : gamesync::readWifi(runDir);
		if (gamesync::wifiStage(f) != gamesync::Wifi::Online && now < syncWifiUntil) return false;
		syncWifiUntil = 0;
		fprintf(stderr, "home server: the sync starts\n");
		runSync();
		return true;
	}
	// a Romhost on https whose certificate isn't trusted, found by its address or refusing the pairing: what to do about it
	static const char* const TLS_ROMHOST = "The server's certificate isn't trusted. For a certificate of your own making, turn off Check certificate below (or put your CA's certificate on the card as homesync_ca), then pair again.";
	bool Settings::pollSync(double t)
	{
		bool changed = hsPollStopped();
		std::string out;
		if (hsJob.take(out))
		{
			changed = true;
			// (Romhost looked for, or its address asked, and RomM's pages opened meanwhile: the answer is for a question
			// no longer on screen, and would put Romhost's keyboard over RomM's form)
			if ((hsStep == 1 || hsStep == 2) && page == HOMESRV) { hsStep = 0; out.clear(); message.clear(); }
			else if (hsStep == 1)
			{
				// discover: "ROMHOST\t<url>\t<name>" lines; the first one, else the address typed
				std::istringstream in(out);
				std::string ln;
				hsUrl.clear();
				while (std::getline(in, ln))
					if (ln.compare(0, 8, "ROMHOST\t") == 0) { size_t a = 8, b = ln.find('\t', a); hsUrl = ln.substr(a, b - a); hsName = b == std::string::npos ? hsUrl : ln.substr(b + 1); break; }
				if (!hsUrl.empty())
				{
					hsKind = "romhost";
					message.clear();
					startEntry(ENTRY_HS_CODE, "Pairing code for", hsName, LIST);
				}
				else
				{
					hsStep = 0;
					message.clear();
					startEntry(ENTRY_HS_ADDR, "No Romhost answered. Its address", "Romhost", LIST);
				}
			}
			else if (hsStep == 4) hsProbed(out);
			else if (hsStep == 5) hsCertRead(out);
			else if (hsStep == 6) hsCertTrusted(out);
			else if (hsStep == 2)
			{
				// probe: "romhost <url> <name>", "romm <url> RomM <version>", "none"
				std::istringstream in(out);
				std::string kind, url, name;
				in >> kind >> url;
				if (kind == "romm")
				{
					// RomM's address typed where Romhost's was asked for: its pairing screen, as RomM's own form opens it
					// ("romm <url> RomM <version> [old]")
					std::string r, ver, old;
					in >> r >> ver >> old;
					hsRommFound(url, ver, old == "old");
					message.clear();
					hsStartPair("");
				}
				else if (kind == "romhost")
				{
					std::getline(in, name);
					name = trim(name);
					hsKind = kind; hsUrl = url; hsName = name; message.clear(); startEntry(ENTRY_HS_CODE, "Pairing code for", name, LIST);
				}
				else if (url == "tls") { hsStep = 0; message = TLS_ROMHOST; }	// ("none tls": an https server whose certificate isn't trusted)
				else { hsStep = 0; message = "No Romhost answers there. Check the address (and :port, when it isn't 8092) and that the handheld is on the same network as Homeport. For RomM, choose RomM instead: A on Server."; }
			}
		}
		// (the pairing screen's countdown, a second at a time)
		if (page == HOMESRV && hsStep == 3 && !hsCode.empty() && (int)((hsExpires - t) / 1000) != hsShownSec) { hsShownSec = (int)((hsExpires - t) / 1000); changed = true; }
		pollSyncStatus(t, changed);
		// paired or unpaired since the rows were made (here, or banana-sync run by hand): the rows for that
		if ((t >= hsRowsAt || changed) && hsStep != 3)
		{
			hsRowsAt = t + 500;
			if (hsBackend() != hsRowsFor) { hsRebuild(); changed = true; }
		}
		// (RomM's pairing with every process of it gone and its line still the menu's "pairing" or the code: it ended
		// without a word, killed or never run, and would otherwise be waited on for good, a later Cancel signalling
		// whatever has its group's number by then. Said once it has been so for a second and a half, the line read again
		// meanwhile, so a pairing that ended saying "paired" a moment ago isn't taken for one)
		if (hsStep == 3 && hsKind == "romm" && hsPairGroup > 0 && !syncLineFresh && (syncLine == "pairing" || syncLine.compare(0, 5, "pair ") == 0) && !groupAlive(hsPairGroup))
		{
			if (hsGoneAt == 0) hsGoneAt = t;
			else if (t - hsGoneAt >= 1500) { hsGoneAt = 0; hsPairLine("error gone"); return true; }
		}
		else hsGoneAt = 0;
		if (!syncLineFresh) return changed;
		syncLineFresh = false;
		const std::string ln = syncLine;
		if (hsStep == 3 && hsKind == "romm") hsPairLine(ln);
		else if (hsStep == 3)
		{
			if (ln.compare(0, 5, "pair ") == 0)
			{
				std::istringstream in(ln.substr(5));
				std::string code, url;
				in >> code >> url;
				message = "On " + hsName + ", open " + url + " (signed in) and approve this handheld (code " + code + "). Waiting...";
			}
			else if (ln.compare(0, 7, "paired ") == 0)
			{
				hsStep = 0;
				message = hsTurnAutoOn() ? "Paired with " + ln.substr(7) + ". Saves now sync as you leave a game (Auto sync). Sync now, below, gets the games and saves."
					: "Paired with " + ln.substr(7) + ". Sync now, below, gets the games and saves.";
				hsRebuild();
			}
			else if (ln.compare(0, 6, "error ") == 0)
			{
				hsStep = 0;
				message = ln.find("certificate isn't trusted") != std::string::npos ? TLS_ROMHOST : "Pairing didn't work: " + ln.substr(6) + ".";
			}
		}
		return true;
	}
	// sync.status, twice a second: a run gone (crashed, killed) or ended without a word given up on, the line kept for the
	// rows, the pairing screen's part left to pollSync (Settings open). Also with Settings closed, for the next run Get
	// games' picks may need and the library's new games
	bool Settings::pollSyncStatus(double t, bool force)
	{
		if (t < syncNext && !force) return false;
		syncNext = t + 500;
		std::string ln = readLine(runDir + "/sync.status");
		// a run that is gone (crashed, killed): "running" with no word for 120 s and no sync alive (sync.lock unheld) is over
		struct stat st;
		if (ln.compare(0, 8, "running ") == 0 && stat((runDir + "/sync.status").c_str(), &st) == 0 && time(nullptr) - st.st_mtime > 120)
		{
			int fd = ::open((runDir + "/sync.lock").c_str(), O_RDWR | O_CLOEXEC);
			if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0) { ln = "error stopped"; std::ofstream(runDir + "/sync.status") << ln << "\n"; flock(fd, LOCK_UN); }
			if (fd >= 0) ::close(fd);
		}
		// the sync this menu started gone without a word of its own, the menu's "running 0 0 |" still standing: over now,
		// not after the 120 s above (on the device a Get games run started as the last one let go of sync.lock ended at
		// once, and the row said Starting for two minutes with nothing running and Stop unable to stop it)
		if (syncGroup > 0)
		{
			if (ln != "running 0 0 |") syncGroup = 0;
			else if (!groupAlive(syncGroup))
			{
				syncGroup = 0;
				ln = "error the sync ended before it started";
				std::ofstream(runDir + "/sync.status") << ln << "\n";
				fprintf(stderr, "home server: the sync ended before it started\n");
			}
		}
		if (ln == syncLine) return false;
		bool was = syncing();
		syncLine = ln;
		syncLineFresh = true;
		if (was && ln.compare(0, 5, "done ") == 0) libChanged = true;	// new games: the library again
		return true;
	}
	std::string Settings::syncShort() const
	{
		std::istringstream in(syncLine);
		std::string state;
		in >> state;
		if (state == "running")
		{
			// (while games come down the two numbers are MB, the bar moving with the bytes; for saves they count saves)
			int a = 0, b = 0;
			std::string what;
			in >> a >> b >> what;
			return !b ? "Syncing" : std::to_string(a) + " / " + std::to_string(b) + (what == "Downloading" ? " MB" : "");
		}
		if (state == "done") { int g, rm, up, dn, cf, er = 0; in >> g >> rm >> up >> dn >> cf >> er; return er ? "Didn't all work" : cf ? "Done, conflicts" : "Done"; }
		if (state == "error") return syncLine.compare(0, 16, "error noconnect ") == 0 ? "No connection" : syncLine.find("unpaired") != std::string::npos ? "Pair again" : "Didn't work";
		return "Not yet";
	}
	void Settings::syncBar(float x, float y, float w)
	{
		SPal p = pal(light);
		std::istringstream in(syncLine);
		std::string state, rest;
		int a = 0, b = 0;
		in >> state >> a >> b;
		std::getline(in, rest);
		rest = trim(rest);
		std::string what = rest.substr(0, rest.find('|')), item = rest.find('|') == std::string::npos ? "" : rest.substr(rest.find('|') + 1);
		be->fill(X(x), X(y), X(w), X(14), p.line);
		if (b > 0) be->fill(X(x + 2), X(y + 2), X((w - 4) * std::min(a, b) / b), X(10), p.accent);
		text(fit(what.empty() ? "Starting" : what, true, 17, w), true, 17, x, y + 26, p.ink);
		text(fit(item, false, 16, w), false, 16, x, y + 52, p.muted);
	}
}
