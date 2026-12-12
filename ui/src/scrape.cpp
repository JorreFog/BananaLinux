// banana-scrape: box art, title screens, genres and years for the games on the card, from libretro's free
// collections (no account): libretro-thumbnails (thumbnails.libretro.com: <System>/Named_Boxarts and Named_Titles,
// PNGs named after the No-Intro/Redump names; its directory listing went empty in Dec 2026, so the collection's
// GitHub repository supplies the index and the pictures then) and libretro-database's metadat (genre and releaseyear
// DATs). Written
// where the menu's library looks (library.cpp): <system folder>/media/box/<rom name>.jpg (the cover),
// media/label/<rom name>.jpg (the title screen, the cartridge label's art), media/marquee/<rom name>.png (the game's
// logo, from Named_Logos, for the layout themes' "marquee"; not for DS games, which have their own icon), and the genre and year as a game entry in
// the folder's gamelist.xml (added to one that is there; entries already in it are left alone).
//   banana-scrape [--force]     --force fetches again what is already there
// Progress in /run/banana/scrape.status, one line: "running <done> <total> <system name>|<game>", then
// "done <found> <total>" or "error <why>". A game whose name doesn't match any of the collection's is skipped.
// A game's own match (#28, the game page's Box art: a translation, a hack, another region's name):
//   banana-scrape --search <system> <words>          the collection's names that fit, best first: "NAME\t<name>" lines
//   banana-scrape --match <system> <rom> <name>      that name's cover and title screen for the game, kept in
//                                                    banana/boxart-match.tsv ("<system>/<file name without .ext>\t<name>"),
//                                                    which every scrape after looks in first
// Names are matched on letters and digits only, the bracketed tags left out, preferring the file's own region.
// A PBP has no game name in its file name (EBOOT.PBP, a serial): its PARAM.SFO's TITLE is matched instead (pbp.h).
// Box art from (boxart_source) picks the cover written to media/box. A screen given one source's cover (boxart_top,
// boxart_bottom, their .<system> lines, banana/boxart-pick.tsv: boxart_pick.h) gets that source's too, in
// media/box-<source>/<rom name>.jpg; only the games whose screens name a source are asked for it.
// IGDB (api.igdb.com, Twitch's): a Twitch developer app's Client ID and Secret in banana/accounts.conf (igdb_client_id,
// igdb_client_secret; BananaOS has none of its own), its token kept in banana/cache/igdb-token. Its cover, and a genre
// and year for the games libretro's DATs have none for. A game it doesn't know isn't asked about again
// (banana/cache/igdb-miss.txt) unless --force.
// For the PC test (tests/scrape-test.sh): BANANA_DATA (/data/banana), BANANA_RUN (/run/banana) and the servers'
// addresses BANANA_SCRAPE_LIBRETRO, _LIBRETRO_GH, _LIBRETRO_GH_API, _META, _IGDB, _IGDB_IMG and _TWITCH.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include "../third_party/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../third_party/stb_image_write.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <ctime>
#include "boxart_pick.h"
#include "json.h"
#include "pbp.h"

#include "artsystems.h"

#include "artsystems.h"

namespace
{
	// where things are (the handheld's, or the PC test's)
	std::string envOr(const char* k, const char* def) { const char* v = getenv(k); return v && *v ? v : def; }
	const std::string DATA = envOr("BANANA_DATA", "/data/banana"), RUN = envOr("BANANA_RUN", "/run/banana");
	const std::string LIBRETRO_URL = envOr("BANANA_SCRAPE_LIBRETRO", "https://thumbnails.libretro.com");
	// the collections' repositories, where an index is read when the site's directory listing is gone: the pictures
	// themselves, and GitHub's tree API for the names (the index kept in banana/cache for a week, #371)
	const std::string LIBRETRO_GH = envOr("BANANA_SCRAPE_LIBRETRO_GH", "https://raw.githubusercontent.com/libretro-thumbnails");
	const std::string LIBRETRO_GH_API = envOr("BANANA_SCRAPE_LIBRETRO_GH_API", "https://api.github.com/repos/libretro-thumbnails");
	const std::string META_URL = envOr("BANANA_SCRAPE_META", "https://raw.githubusercontent.com/libretro/libretro-database/master/metadat");
	const std::string IGDB_URL = envOr("BANANA_SCRAPE_IGDB", "https://api.igdb.com/v4");
	const std::string IGDB_IMG = envOr("BANANA_SCRAPE_IGDB_IMG", "https://images.igdb.com/igdb/image/upload");
	const std::string TWITCH_URL = envOr("BANANA_SCRAPE_TWITCH", "https://id.twitch.tv/oauth2/token");
	// ---- libcurl, dlopen()ed as banana-ui does it ------------------------------------------------------------------
	struct Curl
	{
		void* (*init)(void) = nullptr;
		int (*setopt)(void*, int, ...) = nullptr;
		int (*perform)(void*) = nullptr;
		int (*getinfo)(void*, int, ...) = nullptr;
		void (*cleanup)(void*) = nullptr;
		char* (*escape)(void*, const char*, int) = nullptr;
		void (*freep)(void*) = nullptr;
		void* (*slistAppend)(void*, const char*) = nullptr;
		void (*slistFree)(void*) = nullptr;
		bool load()
		{
			void* l = dlopen("libcurl.so.4", RTLD_NOW | RTLD_LOCAL);
			if (!l) return false;
			init = (void* (*)(void))dlsym(l, "curl_easy_init");
			setopt = (int (*)(void*, int, ...))dlsym(l, "curl_easy_setopt");
			perform = (int (*)(void*))dlsym(l, "curl_easy_perform");
			getinfo = (int (*)(void*, int, ...))dlsym(l, "curl_easy_getinfo");
			cleanup = (void (*)(void*))dlsym(l, "curl_easy_cleanup");
			escape = (char* (*)(void*, const char*, int))dlsym(l, "curl_easy_escape");
			freep = (void (*)(void*))dlsym(l, "curl_free");
			slistAppend = (void* (*)(void*, const char*))dlsym(l, "curl_slist_append");
			slistFree = (void (*)(void*))dlsym(l, "curl_slist_free_all");
			return init && setopt && perform && getinfo && cleanup && escape && freep && slistAppend && slistFree;
		}
	} cu;
	size_t onBody(char* p, size_t sz, size_t n, void* u) { ((std::string*)u)->append(p, sz * n); return sz * n; }
	// the body of a GET, "" unless it answered 200. One handle per thread, kept: its connection is reused (the
	// thumbnails' server is far and slow to greet; a new TLS connection for every picture took seconds each)
	// post: a POST with that body (IGDB's queries, Twitch's token), else a GET. *code: the HTTP status (0 no answer)
	std::string request(const std::string& url, const std::vector<std::string>& headers, const std::string* post, long* code)
	{
		thread_local void* h = nullptr;
		if (!h) h = cu.init();
		if (!h) return "";
		enum { WRITEDATA = 10001, URL = 10002, USERAGENT = 10018, WRITEFUNCTION = 20011, TIMEOUT = 13, NOSIGNAL = 99,
			FOLLOWLOCATION = 52, HTTPHEADER = 10023, RESPONSE_CODE = 0x200002, POSTFIELDS = 10015, POSTFIELDSIZE = 60, HTTPGET = 80 };
		std::string body;
		long status = 0;
		cu.setopt(h, URL, url.c_str());
		if (post) { cu.setopt(h, POSTFIELDSIZE, (long)post->size()); cu.setopt(h, POSTFIELDS, post->c_str()); }
		else cu.setopt(h, HTTPGET, 1L);	// (the kept handle's last POST undone)
		cu.setopt(h, USERAGENT, "BananaOS banana-scrape (+https://github.com/Bananalinux/BananaLinux)");
		cu.setopt(h, NOSIGNAL, 1L);
		cu.setopt(h, TIMEOUT, 60L);
		cu.setopt(h, FOLLOWLOCATION, 1L);
		cu.setopt(h, WRITEFUNCTION, onBody);
		cu.setopt(h, WRITEDATA, &body);
		void* hl = nullptr;
		for (auto& x : headers) hl = cu.slistAppend(hl, x.c_str());
		cu.setopt(h, HTTPHEADER, hl);	// (none: nullptr, the handle's headers cleared for the next GET)
		bool ok = cu.perform(h) == 0;
		if (hl) cu.slistFree(hl);
		if (ok) cu.getinfo(h, RESPONSE_CODE, &status);
		if (!ok) { cu.cleanup(h); h = nullptr; }	// (a fresh one next time)
		if (code) *code = ok ? status : 0;
		return ok && status == 200 ? body : "";
	}
	std::string get(const std::string& url, const std::vector<std::string>& headers = {}) { return request(url, headers, nullptr, nullptr); }
	std::string esc(const std::string& s)
	{
		void* h = cu.init();
		char* e = cu.escape(h, s.c_str(), (int)s.size());
		std::string r = e ? e : s;
		if (e) cu.freep(e);
		cu.cleanup(h);
		return r;
	}

	// ---- names ----------------------------------------------------------------------------------------------------
	std::string lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
	// letters and digits only, the (tags) and [tags] left out (and &: the thumbnails write it "_"): "Pokemon - HeartGold Version (USA)" and
	// "Pokemon HeartGold Version" are the same game
	std::string norm(const std::string& s)
	{
		std::string r;
		int depth = 0;
		for (size_t i = 0; i < s.size(); i++)
		{
			char c = s[i];
			if (c == '(' || c == '[') { depth++; continue; }
			if (c == ')' || c == ']') { if (depth) depth--; continue; }
			if (depth) continue;
			if (isalnum((unsigned char)c)) r += (char)tolower((unsigned char)c);	// (& is "_" in the thumbnails' names: left out)
		}
		return r;
	}
	// the same name with its words in any order and "the" left out: "The Legend of Zelda Ocarina of Time" and
	// "Legend of Zelda, The - Ocarina of Time", "007 GoldenEye" and "GoldenEye 007" (tried when norm() finds nothing)
	std::string words(const std::string& s)
	{
		std::vector<std::string> w;
		std::string cur;
		int depth = 0;
		for (size_t i = 0; i <= s.size(); i++)
		{
			char c = i < s.size() ? s[i] : ' ';
			if (c == '(' || c == '[') { depth++; continue; }
			if (c == ')' || c == ']') { if (depth) depth--; continue; }
			if (depth) continue;
			if (isalnum((unsigned char)c)) { cur += (char)tolower((unsigned char)c); continue; }
			if (c == '\'') continue;	// (Mario's, Marios)
			if (!cur.empty() && cur != "the") w.push_back(cur);
			cur.clear();
		}
		std::sort(w.begin(), w.end());
		std::string r;
		for (auto& x : w) r += x + " ";
		return r;
	}
	// how well a collection name fits the file's: its region when the file names one, else the usual preference
	int score(const std::string& cand, const std::string& file)
	{
		std::string c = lower(cand), f = lower(file);
		int s = 0;
		for (const char* r : { "usa", "europe", "japan", "world", "australia", "germany", "france", "spain", "italy" })
			if (f.find(r) != std::string::npos && c.find(r) != std::string::npos) s += 10;
		if (c.find("usa") != std::string::npos) s += 4;
		if (c.find("world") != std::string::npos) s += 4;
		if (c.find("europe") != std::string::npos) s += 2;
		for (const char* bad : { "beta", "proto", "demo", "kiosk", "sample", "virtual console", "switch online", "aftermarket", "unl)" })
			if (c.find(bad) != std::string::npos) s -= 20;
		if (c.find("(rev") != std::string::npos) s -= 1;
		return s;
	}
	// the PNG names in an Apache index page (href="...png", %-encoded)
	std::vector<std::string> indexNames(const std::string& html)
	{
		std::vector<std::string> out;
		size_t at = 0;
		while ((at = html.find("href=\"", at)) != std::string::npos)
		{
			at += 6;
			size_t e = html.find('"', at);
			if (e == std::string::npos) break;
			std::string h = html.substr(at, e - at);
			at = e;
			if (h.size() < 5 || lower(h.substr(h.size() - 4)) != ".png" || h.find('/') != std::string::npos) continue;
			std::string d;
			for (size_t i = 0; i < h.size(); i++)
			{
				if (h[i] == '%' && i + 2 < h.size()) { d += (char)strtol(h.substr(i + 1, 2).c_str(), nullptr, 16); i += 2; }
				else d += h[i];
			}
			d.resize(d.size() - 4);
			for (const char* ent : { "&amp;" }) { size_t p; while ((p = d.find(ent)) != std::string::npos) d.replace(p, 5, "&"); }
			out.push_back(d);
		}
		return out;
	}
	// ---- libretro's repositories, when thumbnails.libretro.com's directory listing is gone (#371) --------------------
	// "Nintendo - Game Boy Advance" is the repository "Nintendo_-_Game_Boy_Advance"
	std::string ghName(const std::string& name) { std::string r = name; for (auto& c : r) if (c == ' ') c = '_'; return r; }
	// a week-old index file read into out: true when it was there (empty is a real answer: no covers)
	bool readIdx(const std::string& path, std::vector<std::string>& out)
	{
		struct stat st;
		if (stat(path.c_str(), &st) != 0 || time(nullptr) - st.st_mtime >= 7 * 86400) return false;
		std::ifstream f(path);
		for (std::string ln; std::getline(f, ln);) if (!ln.empty()) out.push_back(ln);
		return true;
	}
	void writeIdx(const std::string& path, const std::vector<std::string>& names)
	{
		mkdir((DATA + "/cache").c_str(), 0755);
		std::string tmp = path + ".new";
		if (FILE* f = fopen(tmp.c_str(), "w"))
		{
			for (auto& n : names) fprintf(f, "%s\n", n.c_str());
			fflush(f); fsync(fileno(f)); fclose(f);
			rename(tmp.c_str(), path.c_str());
		}
	}
	std::string treeSha(const banana::JVal& root, const std::string& kind)
	{
		const banana::JVal* tree = root.get("tree");
		if (!tree || !tree->isArr()) return "";
		for (auto& e : tree->arr) if (e && e->str("path") == kind && e->str("type") == "tree") return e->str("sha");
		return "";
	}
	// one of a repository's picture folders (Named_Boxarts, Named_Titles) from GitHub's tree API, names without .png.
	// The root tree names the folder's tree, which is listed whole (a big system's is over the contents API's 1000).
	// Kept in banana/cache for a week (#371)
	bool ghTree(const std::string& repo, const std::string& kind, const std::string& sha, std::vector<std::string>& out)
	{
		std::string body = get(LIBRETRO_GH_API + "/" + repo + "/git/trees/" + sha);
		banana::JPtr d = body.empty() ? nullptr : banana::parseJson(body);
		if (!d || !d->isObj()) return false;
		const banana::JVal* tree = d->get("tree");
		if (!tree || !tree->isArr()) return false;
		for (auto& e : tree->arr)
		{
			if (!e) continue;
			std::string p = e->str("path");
			if (p.size() > 4 && lower(p.substr(p.size() - 4)) == ".png") out.push_back(p.substr(0, p.size() - 4));
		}
		writeIdx(DATA + "/cache/libretro-" + repo + "-" + kind + ".idx", out);
		return true;
	}
	// a system's cover and title names, and where its pictures are: the site's listing and pictures while it has them,
	// else its GitHub repository (its list and raw pictures). ok false: neither could be read
	// logos: the games' logos too (Named_Logos, a layout theme's "marquee")
	struct LibretroIndex { std::string picBase; std::vector<std::string> boxes, titles, logos; bool ok = false; };
	LibretroIndex libretroIndex(const std::string& name, bool logos = false)
	{
		LibretroIndex r;
		const std::string site = LIBRETRO_URL + "/" + esc(name) + "/";
		r.boxes = indexNames(get(site + "Named_Boxarts/"));
		r.titles = indexNames(get(site + "Named_Titles/"));
		if (!r.boxes.empty() || !r.titles.empty())
		{
			r.picBase = site;
			if (logos) r.logos = indexNames(get(site + "Named_Logos/"));
			r.ok = true;
			return r;
		}
		const std::string repo = ghName(name);
		r.picBase = LIBRETRO_GH + "/" + esc(repo) + "/master/";
		bool b = readIdx(DATA + "/cache/libretro-" + repo + "-Named_Boxarts.idx", r.boxes);
		bool t = readIdx(DATA + "/cache/libretro-" + repo + "-Named_Titles.idx", r.titles);
		bool l = !logos || readIdx(DATA + "/cache/libretro-" + repo + "-Named_Logos.idx", r.logos);
		if (!b || !t || !l)
		{
			std::string root = get(LIBRETRO_GH_API + "/" + repo + "/git/trees/master");
			banana::JPtr j = root.empty() ? nullptr : banana::parseJson(root);
			std::string bs = j && j->isObj() ? treeSha(*j, "Named_Boxarts") : "", ts = j && j->isObj() ? treeSha(*j, "Named_Titles") : "";
			std::string ls = j && j->isObj() && !l ? treeSha(*j, "Named_Logos") : "";
			if (!b && !bs.empty()) b = ghTree(repo, "Named_Boxarts", bs, r.boxes);
			if (!t && !ts.empty()) t = ghTree(repo, "Named_Titles", ts, r.titles);
			// (a collection with no logos: an empty list kept for the week too, not asked again every scrape)
			if (!l && j && j->isObj()) { if (ls.empty() || !ghTree(repo, "Named_Logos", ls, r.logos)) writeIdx(DATA + "/cache/libretro-" + repo + "-Named_Logos.idx", r.logos); }
		}
		r.ok = b || t;
		return r;
	}
	// a metadat DAT's games: name -> the field's value (genre "Role-Playing", releaseyear "2009"; maxusers' users 2,
	// unquoted)
	std::map<std::string, std::string> datField(const std::string& dat, const char* field)
	{
		std::map<std::string, std::string> out;
		std::istringstream in(dat);
		std::string ln, name, key = std::string(field) + " \"", bare = std::string(field) + " ";
		while (std::getline(in, ln))
		{
			size_t a = ln.find_first_not_of(" \t");
			if (a == std::string::npos) continue;
			// the game's name: "comment" in libretro-database's metadat, "name" in other DATs
			if (!ln.compare(a, 9, "comment \"")) { size_t e = ln.find('"', a + 9); if (e != std::string::npos) name = ln.substr(a + 9, e - a - 9); }
			else if (!ln.compare(a, 6, "name \"") && name.empty()) { size_t e = ln.find('"', a + 6); if (e != std::string::npos) name = ln.substr(a + 6, e - a - 6); }
			else if (!ln.compare(a, key.size(), key) && !name.empty())
			{
				size_t e = ln.find('"', a + key.size());
				if (e != std::string::npos) { std::string v = ln.substr(a + key.size(), e - a - key.size()); out.emplace(norm(name), v); out.emplace(words(name), v); }
			}
			else if (!ln.compare(a, bare.size(), bare) && !name.empty())
			{
				size_t b = a + bare.size(), e = ln.find_first_of(" \t\r)", b);
				std::string v = ln.substr(b, e == std::string::npos ? std::string::npos : e - b);
				if (!v.empty()) { out.emplace(norm(name), v); out.emplace(words(name), v); }
			}
			else if (ln[a] == ')') name.clear();
		}
		return out;
	}

	// ---- pictures: decoded, made no larger than max x max (area average), written as JPEG (png: as PNG, its
	// transparency kept: a game's logo, drawn over the theme's own colour) -------------------------------------------
	bool savePicture(const std::string& data, const std::string& path, int max, bool png = false)
	{
		int w, h, n;
		unsigned char* px = stbi_load_from_memory((const unsigned char*)data.data(), (int)data.size(), &w, &h, &n, 4);
		if (!px) return false;
		double k = std::min(1.0, std::min((double)max / w, (double)max / h));
		int ow = std::max(1, (int)(w * k + 0.5)), oh = std::max(1, (int)(h * k + 0.5));
		std::vector<unsigned char> out((size_t)ow * oh * 4);
		for (int y = 0; y < oh; y++)
		{
			int y0 = y * h / oh, y1 = std::max(y0 + 1, (y + 1) * h / oh);
			for (int x = 0; x < ow; x++)
			{
				int x0 = x * w / ow, x1 = std::max(x0 + 1, (x + 1) * w / ow);
				unsigned s[4] = { 0, 0, 0, 0 }, c = 0;
				for (int yy = y0; yy < y1; yy++)
					for (int xx = x0; xx < x1; xx++, c++)
						for (int i = 0; i < 4; i++) s[i] += px[((size_t)yy * w + xx) * 4 + i];
				for (int i = 0; i < 4; i++) out[((size_t)y * ow + x) * 4 + i] = (unsigned char)(s[i] / c);
			}
		}
		stbi_image_free(px);
		if (png)
		{
			std::string tmp = path + ".part";
			bool ok = stbi_write_png(tmp.c_str(), ow, oh, 4, out.data(), ow * 4) != 0;
			return ok && rename(tmp.c_str(), path.c_str()) == 0;
		}
		// JPEG (quality 90, over black where the picture had transparency): a PNG's compression took most of a second
		// a picture on these cores, and the JPEG is a third of the size on the card
		for (size_t i = 0; i < out.size(); i += 4) { unsigned a = out[i + 3]; for (int c = 0; c < 3; c++) out[i + c] = (unsigned char)(out[i + c] * a / 255); }
		std::vector<unsigned char> rgb((size_t)ow * oh * 3);
		for (size_t i = 0, j = 0; i < out.size(); i += 4, j += 3) { rgb[j] = out[i]; rgb[j + 1] = out[i + 1]; rgb[j + 2] = out[i + 2]; }
		std::string tmp = path + ".part";
		bool ok = stbi_write_jpg(tmp.c_str(), ow, oh, 3, rgb.data(), 90) != 0;
		return ok && rename(tmp.c_str(), path.c_str()) == 0;
	}

	// ---- the card ---------------------------------------------------------------------------------------------------
	struct System { std::string id, name, folder; std::vector<std::string> exts; };
	const std::map<std::string, std::string>& LIBRETRO = banana::artCollections();	// (artsystems.h)
	// the arcade systems: their games' files are the sets' short names (sf2.zip), the collection's pictures are named
	// after the games ("Street Fighter II_ The World Warrior (World 910522)"); FBNeo's DAT in libretro-database's
	// metadat (fbneo-split) gives one from the other, and the year
	const std::set<std::string> ARCADE = { "arcade", "neogeo", "cps1", "cps2", "cps3" };
	// a DAT's sets: short name -> the game's name and year ("sf2" -> "Street Fighter II: The World Warrior (World
	// 910522)", "1991"; the set's own, not another release's of the same name)
	struct Set { std::string name, year; };
	std::map<std::string, Set> setNames(const std::string& dat)
	{
		std::map<std::string, Set> out;
		std::istringstream in(dat);
		std::string ln, name, year;
		while (std::getline(in, ln))
		{
			size_t a = ln.find_first_not_of(" \t");
			if (a == std::string::npos) continue;
			if (!ln.compare(a, 6, "name \"")) { size_t e = ln.find('"', a + 6); if (e != std::string::npos) name = ln.substr(a + 6, e - a - 6); }
			else if (!ln.compare(a, 13, "releaseyear \"")) year = ln.substr(a + 13, 4);
			else if (!ln.compare(a, 11, "rom ( name ") && !name.empty())
			{
				size_t b = a + 11, e = ln.find(' ', b);
				std::string f = ln.substr(b, e == std::string::npos ? std::string::npos : e - b);
				out.emplace(f.substr(0, f.rfind('.')), Set{ name, year });
			}
			else if (ln[a] == ')') { name.clear(); year.clear(); }
		}
		return out;
	}
	// the logos libretro's thumbnails have none of (PSP, arcade): LaunchBox's games database's, by the list of its
	// names and logo files the image carries (tools/launchbox-logos.py makes it), one logo fetched a game
	const std::map<std::string, std::vector<std::string>> LAUNCHBOX = {
		{ "psp", { "Sony PSP", "Sony PSP Minis" } }, { "arcade", { "Arcade" } }, { "cps1", { "Arcade" } },
		{ "cps2", { "Arcade" } }, { "cps3", { "Arcade" } }, { "neogeo", { "SNK Neo Geo MVS", "SNK Neo Geo AES", "Arcade" } } };
	struct Logos { std::map<std::string, std::string> byNorm, byWords; };	// norm() / words() of a name -> its file
	Logos launchboxLogos(const std::string& sysId)
	{
		Logos x;
		auto p = LAUNCHBOX.find(sysId);
		if (p == LAUNCHBOX.end()) return x;
		std::ifstream f(getenv("BANANA_LAUNCHBOX") ? getenv("BANANA_LAUNCHBOX") : "/usr/share/banana/launchbox-logos.tsv");
		// (the platforms in their order: a Neo Geo game's own logo before the arcade's)
		std::map<std::string, std::vector<std::pair<std::string, std::string>>> rows;
		for (std::string ln; std::getline(f, ln);)
		{
			size_t a = ln.find('\t'), b = a == std::string::npos ? a : ln.find('\t', a + 1);
			if (b == std::string::npos) continue;
			rows[ln.substr(0, a)].push_back({ ln.substr(a + 1, b - a - 1), ln.substr(b + 1) });
		}
		for (auto& plat : p->second)
			for (auto& [name, file] : rows[plat]) { x.byNorm.emplace(norm(name), file); x.byWords.emplace(words(name), file); }
		return x;
	}
	// a game's logo there: the same name, the same words in another order, else one name the start of the other (at
	// least 8 letters, the closest in length); its URL, or ""
	std::string launchboxLogo(const Logos& x, const std::string& name)
	{
		std::string k = norm(name), file;
		if (auto a = x.byNorm.find(k); a != x.byNorm.end()) file = a->second;
		else if (auto w = x.byWords.find(words(name)); w != x.byWords.end()) file = w->second;
		else if (k.size() >= 8)
		{
			size_t bestD = 1000;
			for (auto it = x.byNorm.lower_bound(k.substr(0, 8)); it != x.byNorm.end() && it->first.compare(0, 8, k, 0, 8) == 0; ++it)
			{
				const std::string& c = it->first;
				size_t n = std::min(c.size(), k.size());
				if (c.compare(0, n, k, 0, n) != 0) continue;
				size_t d = c.size() > k.size() ? c.size() - k.size() : k.size() - c.size();
				if (d < bestD) { bestD = d; file = it->second; }
			}
		}
		return file.empty() ? "" : "https://images.launchbox-app.com/" + esc(file);
	}
	// a name as the collection's files write it (libretro's thumbnails put _ for &*/:`<>?\\|)
	std::string thumbName(std::string s)
	{
		for (auto& c : s) if (strchr("&*/:`<>?\\|", c)) c = '_';
		return s;
	}
	// a connection to the covers: the site's root, else one of the collections' repositories on GitHub's API (its
	// bare /repos/libretro-thumbnails is no API address and always answers 404, so a repository is asked, #371)
	bool reachable()
	{
		return !get(LIBRETRO_URL + "/").empty() || !get(LIBRETRO_GH_API + "/" + ghName(LIBRETRO.at("nds"))).empty();
	}
	std::vector<System> systems(const std::string& conf)
	{
		std::vector<System> out;
		std::ifstream f(conf);
		std::string ln;
		System* cur = nullptr;
		while (std::getline(f, ln))
		{
			if (ln.empty() || ln[0] == '#') continue;
			if (ln[0] == '[') { out.push_back(System()); cur = &out.back(); cur->id = ln.substr(1, ln.find(']') - 1); cur->folder = cur->id; continue; }
			size_t eq = ln.find('=');
			if (!cur || eq == std::string::npos) continue;
			std::string k = ln.substr(0, eq), v = ln.substr(eq + 1);
			k.erase(k.find_last_not_of(" \t") + 1);
			v.erase(0, v.find_first_not_of(" \t"));
			if (k == "name") cur->name = v;
			else if (k == "folder") cur->folder = v;
			else if (k == "ext") { std::istringstream e(v); std::string x; while (e >> x) cur->exts.push_back(lower(x)); }
		}
		return out;
	}
	void listRoms(const std::string& dir, const std::string& rel, const std::vector<std::string>& exts, std::vector<std::string>& out, int depth)
	{
		DIR* d = opendir(dir.c_str());
		if (!d) return;
		while (dirent* e = readdir(d))
		{
			std::string n = e->d_name;
			if (n.empty() || n[0] == '.' || n == "media") continue;
			std::string p = dir + "/" + n, r = rel.empty() ? n : rel + "/" + n;
			struct stat st;
			if (stat(p.c_str(), &st) != 0) continue;
			if (S_ISDIR(st.st_mode)) { if (depth < 2) listRoms(p, r, exts, out, depth + 1); continue; }
			std::string ln = lower(n);
			for (auto& x : exts)
				if (ln.size() > x.size() + 1 && ln.compare(ln.size() - x.size() - 1, std::string::npos, "." + x) == 0) { out.push_back(r); break; }
		}
		closedir(d);
	}
	std::string xmlEsc(const std::string& s)
	{
		std::string r;
		for (char c : s)
			switch (c) { case '&': r += "&amp;"; break; case '<': r += "&lt;"; break; case '>': r += "&gt;"; break; case '"': r += "&quot;"; break; default: r += c; }
		return r;
	}

	std::mutex mu;
	std::string statusLine;
	void status(const std::string& s)
	{
		std::lock_guard<std::mutex> l(mu);
		if (s == statusLine) return;
		statusLine = s;
		if (getenv("BANANA_SCRAPE_VERBOSE")) fprintf(stderr, "%s\n", s.c_str());
		std::string tmp = RUN + "/scrape.status.new";
		if (FILE* f = fopen(tmp.c_str(), "w")) { fprintf(f, "%s\n", s.c_str()); fclose(f); rename(tmp.c_str(), (RUN + "/scrape.status").c_str()); }
	}
	// ---- TwilightBoxart (KirovAir/TwilightBoxart, an open API for thin clients: a DS on Wi-Fi among them) ---------
	// GET <base>/v2/art.png?name=<file name>&header=<base64 of its first 512 bytes>: PNG bytes, or an empty 404 when it
	// doesn't know the game. Someone's own server, so asked politely: one request a second at most, whichever thread
	// asks, and a game it didn't know isn't asked about again (banana/cache/twilight-miss.txt) unless --force.
	// /v2 wants its X-Twilight-Key header (401 without it): settings.conf's boxart_twilight_key, its public client key by default.
	std::string b64(const std::string& in)
	{
		static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
		std::string r;
		for (size_t i = 0; i < in.size(); i += 3)
		{
			unsigned v = (unsigned char)in[i] << 16 | (i + 1 < in.size() ? (unsigned char)in[i + 1] << 8 : 0) | (i + 2 < in.size() ? (unsigned char)in[i + 2] : 0);
			r += T[v >> 18 & 63]; r += T[v >> 12 & 63];
			r += i + 1 < in.size() ? T[v >> 6 & 63] : '=';
			r += i + 2 < in.size() ? T[v & 63] : '=';
		}
		return r;
	}
	std::string twilightArt(const std::string& base, const std::string& key, const std::string& path)
	{
		static std::mutex m;
		static auto last = std::chrono::steady_clock::now() - std::chrono::seconds(1);
		std::string fname = path.substr(path.rfind('/') + 1), ext = lower(fname.substr(fname.rfind('.') + 1));
		std::string url = base + "/v2/art.png?w=256&h=192&name=" + esc(fname);	// (the largest its API documents)
		if (ext != "zip" && ext != "7z")	// (an archive's first bytes are the archive's, not the game's)
		{
			std::ifstream f(path, std::ios::binary);
			char hdr[512];
			f.read(hdr, sizeof hdr);
			if (f.gcount() > 0) url += "&header=" + esc(b64(std::string(hdr, (size_t)f.gcount())));
		}
		std::lock_guard<std::mutex> l(m);
		std::this_thread::sleep_until(last + std::chrono::seconds(1));
		last = std::chrono::steady_clock::now();
		// its key isn't a secret (its web client and repository carry it): it marks a client written against the API
		return get(url, { "X-Twilight-Key: " + key, "X-Twilight-Client: BananaOS/banana-scrape" });
	}

	// ---- IGDB (api.igdb.com/v4, Twitch's): a game's cover, genre and year ------------------------------------------
	// Its API takes a Twitch app's Client ID and an app token (client credentials) on every request, four requests a
	// second at most. One search a game: the system's platform, the file's name without its tags; the result whose name
	// matches as the libretro names do (norm, words, one the start of the other), else none.
	const std::map<std::string, int> IGDB_PLATFORM = {
		{ "nds", 20 }, { "gba", 24 }, { "gbc", 22 }, { "gb", 33 }, { "nes", 18 }, { "snes", 19 }, { "megadrive", 29 },
		{ "c64", 15 }, { "zxspectrum", 26 }, { "psx", 7 }, { "n64", 4 } };
	struct IgdbGame { bool asked = false; std::string cover, genre, year; };
	struct Igdb
	{
		std::string id, secret, token;
		std::mutex m;	// (the token, and the requests' pace)
		std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now() - std::chrono::seconds(1);
		bool broken = false;	// the login was refused: no more requests this scrape
		bool ready() const { return !id.empty() && !secret.empty() && !broken; }
		// a token: the card's while it lasts, else a new one from Twitch (kept with its end: "<token>\t<unix time>")
		bool login(bool fresh)
		{
			const std::string file = DATA + "/cache/igdb-token";
			if (!fresh)
			{
				std::ifstream f(file);
				std::string ln;
				if (std::getline(f, ln))
				{
					size_t t = ln.find('\t');
					if (t != std::string::npos && atoll(ln.c_str() + t + 1) > (long long)time(nullptr) + 60) { token = ln.substr(0, t); return true; }
				}
			}
			std::string body = "client_id=" + esc(id) + "&client_secret=" + esc(secret) + "&grant_type=client_credentials";
			long code = 0;
			std::string r = request(TWITCH_URL, { "Content-Type: application/x-www-form-urlencoded" }, &body, &code);
			banana::JPtr j = r.empty() ? nullptr : banana::parseJson(r);
			std::string tok = j ? j->str("access_token") : "";
			if (tok.empty())
			{
				if (code == 400 || code == 401 || code == 403) broken = true;	// (the ID or the secret is wrong: not asked again and again)
				if (getenv("BANANA_SCRAPE_VERBOSE")) fprintf(stderr, "igdb: no token (HTTP %ld)\n", code);
				return false;
			}
			token = tok;
			mkdir((DATA + "/cache").c_str(), 0755);
			std::string tmp = file + ".new";
			if (FILE* f = fopen(tmp.c_str(), "w"))
			{
				fprintf(f, "%s\t%lld\n", tok.c_str(), (long long)time(nullptr) + (long long)(j->num("expires_in", 3600)));
				fclose(f);
				chmod(tmp.c_str(), 0600);
				rename(tmp.c_str(), file.c_str());
			}
			return true;
		}
		// a query's answer (a JSON array as text), "" none; a refused token is asked for again once
		std::string query(const std::string& endpoint, const std::string& q)
		{
			std::lock_guard<std::mutex> l(m);
			if (!ready()) return "";
			if (token.empty() && !login(false)) return "";
			for (int attempt = 0; attempt < 2; attempt++)
			{
				std::this_thread::sleep_until(last + std::chrono::milliseconds(260));
				last = std::chrono::steady_clock::now();
				long code = 0;
				std::string r = request(IGDB_URL + "/" + endpoint, { "Client-ID: " + id, "Authorization: Bearer " + token, "Accept: application/json" }, &q, &code);
				if (code == 401 && attempt == 0) { if (!login(true)) return ""; continue; }
				if (code == 429) { std::this_thread::sleep_for(std::chrono::seconds(1)); continue; }
				return r;
			}
			return "";
		}
	};
	// a name as IGDB's search wants it: the file's without its (tags) and [tags], underscores as spaces, no quotes
	std::string igdbName(const std::string& stem)
	{
		std::string r;
		int depth = 0;
		for (char c : stem)
		{
			if (c == '(' || c == '[') { depth++; continue; }
			if (c == ')' || c == ']') { if (depth) depth--; continue; }
			if (depth || c == '"' || c == '\\') continue;
			r += c == '_' ? ' ' : c;
		}
		size_t a = r.find_first_not_of(" -"), b = r.find_last_not_of(" -");
		return a == std::string::npos ? "" : r.substr(a, b - a + 1);
	}
	// the game in IGDB's answer whose name is the file's (as the libretro names are matched); asked = an answer came
	IgdbGame igdbGame(Igdb& ig, const std::string& system, const std::string& stem)
	{
		IgdbGame out;
		auto pl = IGDB_PLATFORM.find(system);
		std::string name = igdbName(stem);
		if (pl == IGDB_PLATFORM.end() || name.empty() || !ig.ready()) return out;
		std::string q = "search \"" + name + "\"; fields name,alternative_names.name,cover.image_id,first_release_date,genres.name; "
			"where platforms = (" + std::to_string(pl->second) + "); limit 20;";
		std::string r = ig.query("games", q);
		banana::JPtr j = r.empty() ? nullptr : banana::parseJson(r);
		if (!j || !j->isArr()) return out;
		out.asked = true;
		const std::string k = norm(stem), kw = words(stem);
		auto fits = [&](const std::string& n)
		{
			std::string c = norm(n);
			if (c.empty()) return 0;
			if (c == k || words(n) == kw) return 2;
			size_t m = std::min(c.size(), k.size());
			return m >= 8 && c.compare(0, m, k, 0, m) == 0 ? 1 : 0;
		};
		const banana::JVal* best = nullptr;
		int bestFit = 0;
		for (auto& g : j->arr)
		{
			if (!g || !g->isObj()) continue;
			const banana::JVal* cov = g->get("cover");
			if (!cov || cov->str("image_id").empty()) continue;
			int f = fits(g->str("name"));
			if (const banana::JVal* alt = g->get("alternative_names"); alt && alt->isArr())
				for (auto& a : alt->arr) if (a && a->isObj()) f = std::max(f, fits(a->str("name")));
			if (f > bestFit) { bestFit = f; best = g.get(); }	// (IGDB's order kept between equals: its best first)
		}
		if (!best) return out;
		out.cover = IGDB_IMG + "/t_cover_big_2x/" + best->get("cover")->str("image_id") + ".jpg";
		if (const banana::JVal* gs = best->get("genres"); gs && gs->isArr() && !gs->arr.empty() && gs->arr[0]) out.genre = gs->arr[0]->str("name");
		double t = best->num("first_release_date", 0);
		if (t > 0) { time_t tt = (time_t)t; struct tm tmv; gmtime_r(&tt, &tmv); out.year = std::to_string(tmv.tm_year + 1900); }
		return out;
	}
}

int main(int argc, char** argv)
{
	bool force = argc > 1 && !strcmp(argv[1], "--force");
	// Settings > System > Box art from (settings.conf's boxart_source): libretro (libretro-thumbnails), both
	// (libretro, then TwilightBoxart for the covers it has none of) or twilight (TwilightBoxart first, libretro for the
	// rest); TwilightBoxart's server in boxart_twilight_url
	auto setting = [](const char* key, const std::string& def)
	{
		std::string r = def, ln;
		for (const std::string& path : { envOr("BANANA_ETC_SETTINGS", "/etc/banana/settings.conf"), DATA + "/settings.conf" })
		{
			std::ifstream f(path);
			while (std::getline(f, ln))
			{
				size_t eq = ln.find('=');
				if (ln.empty() || ln[0] == '#' || eq == std::string::npos) continue;
				std::string k = ln.substr(0, eq), v = ln.substr(eq + 1);
				k.erase(k.find_last_not_of(" \t") + 1);
				v.erase(0, v.find_first_not_of(" \t")); v.erase(v.find_last_not_of(" \t\r") + 1);
				if (k == key) r = v;
			}
		}
		return r;
	};
	std::string source = setting("boxart_source", "libretro"), twilight = setting("boxart_twilight_url", "https://boxart.kirovair.com");
	std::string twilightKey = setting("boxart_twilight_key", "tb2_9f4c1d7a3e8b5062");
	while (!twilight.empty() && twilight.back() == '/') twilight.pop_back();
	const bool twPrimary = source == "both" || source == "twilight";	// (else asked only for a screen that names it)
	// (the systems TwilightBoxart knows: Nintendo's handhelds and consoles, Sega's 8 and 16-bit)
	const std::set<std::string> TWILIGHT = { "nds", "gba", "gbc", "gb", "nes", "snes", "megadrive", "n64" };
	std::set<std::string> misses, igdbMisses;
	std::mutex missMu;
	const std::string MISSES = DATA + "/cache/twilight-miss.txt", IGDB_MISSES = DATA + "/cache/igdb-miss.txt";
	if (!force)
	{
		{ std::ifstream f(MISSES); for (std::string ln; std::getline(f, ln);) misses.insert(ln); }
		{ std::ifstream f(IGDB_MISSES); for (std::string ln; std::getline(f, ln);) igdbMisses.insert(ln); }
	}
	// each screen's source (boxart_pick.h): the covers fetched besides the scrape's own
	banana::boxart::Prefs prefs;
	prefs.load({ envOr("BANANA_ETC_SETTINGS", "/etc/banana/settings.conf"), DATA + "/settings.conf" }, DATA + "/boxart-pick.tsv");
	// IGDB's login: banana/accounts.conf (Settings > System > Box art > IGDB login)
	Igdb igdb;
	{
		std::ifstream f(DATA + "/accounts.conf");
		for (std::string ln; std::getline(f, ln);)
		{
			size_t eq = ln.find('=');
			if (ln.empty() || ln[0] == '#' || eq == std::string::npos) continue;
			std::string k = banana::boxart::trimmed(ln.substr(0, eq)), v = banana::boxart::trimmed(ln.substr(eq + 1));
			if (k == "igdb_client_id") igdb.id = v;
			if (k == "igdb_client_secret") igdb.secret = v;
		}
	}
	const char* roms = getenv("BANANA_ROMS") ? getenv("BANANA_ROMS") : "/data/roms";
	// the merged list banana-ui-session made (systems-merge: the card's systems.conf over the image's), never the card's
	// file alone
	std::string conf = getenv("BANANA_SYSTEMS") ? getenv("BANANA_SYSTEMS") :
		access((RUN + "/systems.conf").c_str(), R_OK) == 0 ? RUN + "/systems.conf" : "/etc/banana/systems.conf";
	const std::string MATCHES = DATA + "/boxart-match.tsv";
	if (argc >= 4 && (!strcmp(argv[1], "--search") || !strcmp(argv[1], "--match")))
	{
		bool match = !strcmp(argv[1], "--match");
		if (match && argc < 5) return 2;
		if (!cu.load()) { printf("ERROR libcurl is missing\n"); return 1; }
		std::string libretro, sysFolder;
		for (auto& sys : systems(conf))
			if (sys.id == argv[2])
			{
				auto lr = LIBRETRO.find(sys.id);
				if (lr != LIBRETRO.end()) libretro = lr->second;
				sysFolder = sys.folder;
			}
		if (libretro.empty()) { printf("ERROR libretro has no covers for this system\n"); return 1; }
		const std::string ghBase = LIBRETRO_GH + "/" + esc(ghName(libretro)) + "/master/";
		if (!match)
		{
			LibretroIndex li = libretroIndex(libretro);
			// (an unreadable list with no answer from either side is the connection: the game page says so, #371)
			if (!li.ok) { printf(reachable() ? "ERROR the cover list couldn't be read\n" : "ERROR no connection\n"); return 1; }
			// the words typed, each found in a name (as a whole word: a point, as the start of one: half), the names
			// with the most first, then as the scrape prefers them (the USA's, the world's, Europe's; demos and betas
			// last), then the shortest (fewer words besides)
			std::vector<std::string> want;
			{ std::istringstream in(words(argv[3])); std::string w; while (in >> w) want.push_back(w); }
			std::vector<std::pair<int, std::string>> hits;
			for (auto& n : li.boxes)
			{
				std::vector<std::string> have;
				{ std::istringstream in(words(n)); std::string w; while (in >> w) have.push_back(w); }
				int pts = 0;
				for (auto& w : want)
				{
					int best = 0;
					for (auto& h : have) best = std::max(best, h == w ? 2 : h.compare(0, w.size(), w) == 0 ? 1 : 0);
					pts += best;
				}
				// the letters typed, in a row, inside the name's ("fire red" in "FireRed Version"): as if every word fit
				std::string q = norm(argv[3]);
				if (q.size() >= 3 && norm(n).find(q) != std::string::npos) pts = std::max(pts, (int)want.size() * 2 + 1);
				if (pts == 0) continue;
				hits.push_back({ pts * 100000 + score(n, argv[3]) * 100 - (int)have.size(), n });
			}
			std::stable_sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
			for (size_t i = 0; i < hits.size() && i < 40; i++) printf("NAME\t%s\n", hits[i].second.c_str());
			return 0;
		}
		// the game's cover and title screen from that name, over what it had
		std::string rom = argv[3], name = argv[4];
		size_t sl = rom.rfind('/');
		std::string dir = sl == std::string::npos ? "." : rom.substr(0, sl), file = rom.substr(sl == std::string::npos ? 0 : sl + 1);
		// the art goes in the system's folder (on whichever card the game is), where the library and the full scrape
		// look, also for a game in a folder of its own (nds/Hacks/Foo.nds: nds/media/box/Foo.jpg)
		{
			std::vector<std::string> sysDirs;
			if (!sysFolder.empty() && sysFolder[0] == '/') sysDirs.push_back(sysFolder);
			else
			{
				sysDirs.push_back(std::string(roms) + "/" + sysFolder);
				std::ifstream f(getenv("BANANA_SD2") ? getenv("BANANA_SD2") : (RUN + "/sd2/roms").c_str());
				std::string ln;
				if (std::getline(f, ln))
				{
					ln.erase(0, ln.find_first_not_of(" \t\r\n")); ln.erase(ln.find_last_not_of(" \t\r\n") + 1);
					if (!ln.empty()) sysDirs.push_back(ln + "/" + sysFolder);
				}
			}
			for (auto& d : sysDirs) if (!d.empty() && rom.compare(0, d.size() + 1, d + "/") == 0) dir = d;
		}
		std::string stem = file.substr(0, file.rfind('.'));
		// the site's picture, else the collection's repository (the name picked is one of its own)
		std::string base = LIBRETRO_URL + "/" + esc(libretro) + "/";
		std::string box = get(base + "Named_Boxarts/" + esc(name) + ".png");
		if (box.empty()) box = get(ghBase + "Named_Boxarts/" + esc(name) + ".png");
		if (box.empty()) { printf("ERROR no cover by that name\n"); return 1; }
		mkdir((dir + "/media").c_str(), 0755);
		mkdir((dir + "/media/box").c_str(), 0755);
		if (!savePicture(box, dir + "/media/box/" + stem + ".jpg", 512)) { printf("ERROR the card can't be written\n"); return 1; }
		unlink((dir + "/media/box/" + stem + ".png").c_str());	// (an older PNG would win over it)
		// (and libretro's own copy, for a screen given libretro's cover: the name picked is libretro's)
		if (access((dir + "/media/box-libretro").c_str(), F_OK) == 0) savePicture(box, dir + "/media/box-libretro/" + stem + ".jpg", 512);
		std::string title = get(base + "Named_Titles/" + esc(name) + ".png");
		if (title.empty()) title = get(ghBase + "Named_Titles/" + esc(name) + ".png");
		if (!title.empty())
		{
			mkdir((dir + "/media/label").c_str(), 0755);
			if (savePicture(title, dir + "/media/label/" + stem + ".jpg", 320)) unlink((dir + "/media/label/" + stem + ".png").c_str());
		}
		std::string logo = std::string(argv[2]) == "nds" ? std::string() : get(base + "Named_Logos/" + esc(name) + ".png");
		if (logo.empty() && std::string(argv[2]) != "nds") logo = get(ghBase + "Named_Logos/" + esc(name) + ".png");
		if (logo.empty())	// (PSP, arcade: LaunchBox's)
			if (std::string u = launchboxLogo(launchboxLogos(argv[2]), name); !u.empty()) logo = get(u);
		if (!logo.empty())
		{
			mkdir((dir + "/media/marquee").c_str(), 0755);
			savePicture(logo, dir + "/media/marquee/" + stem + ".png", 320, true);
		}
		// remembered, so a scrape with --force keeps it (the game's line replaced)
		std::string key = std::string(argv[2]) + "/" + stem, out, ln;
		{
			std::ifstream f(MATCHES);
			while (std::getline(f, ln)) if (ln.compare(0, key.size() + 1, key + "\t") != 0 && !ln.empty()) out += ln + "\n";
		}
		out += key + "\t" + name + "\n";
		std::string tmp = MATCHES + ".new";
		if (FILE* f = fopen(tmp.c_str(), "w")) { fwrite(out.data(), 1, out.size(), f); fflush(f); fsync(fileno(f)); fclose(f); rename(tmp.c_str(), MATCHES.c_str()); }
		sync();
		printf("OK%s\n", title.empty() ? " cover" : " cover title");
		return 0;
	}
	// bananad doesn't put the handheld to sleep for idleness while a scrape runs (its pid in /run/banana/awake.pid; not
	// for --search and --match above, which are short and would take the file away from a scrape running beside them)
	if (FILE* f = fopen((RUN + "/awake.pid").c_str(), "w")) { fprintf(f, "%d\n", (int)getpid()); fclose(f); }
	struct Unlink { ~Unlink() { unlink((RUN + "/awake.pid").c_str()); } } awake;
	if (!cu.load()) { status("error libcurl is missing"); return 1; }
	// the site's root answers even with an empty listing; when even that fails, GitHub's API says whether there is a
	// connection at all (the collections' repositories serve the index and pictures then)
	if (!reachable()) { status("error no connection"); return 1; }
	bool indexFailed = false;
	std::map<std::string, std::string> matches;	// the games' own matches (--match): "<system>/<stem>" -> name
	{
		std::ifstream f(MATCHES);
		for (std::string ln; std::getline(f, ln);) { size_t t = ln.find('\t'); if (t != std::string::npos) matches[ln.substr(0, t)] = ln.substr(t + 1); }
	}

	struct Job { System sys; std::string dir, rel, stem, matchName, box, title, logo, name, year; std::set<std::string> want; bool igAsked = false; IgdbGame ig; };	// (name, year: an arcade set's)
	std::vector<Job> jobs;
	// the games' details, per system: norm name -> value (the field's own metadat folder; a system it has none for: none)
	static const std::vector<std::pair<const char*, const char*>> DETAILS = { { "genre", "genre" }, { "releaseyear", "releaseyear" },
		{ "developer", "developer" }, { "publisher", "publisher" }, { "maxusers", "users" }, { "esrb", "esrb_rating" } };
	std::map<std::string, std::map<std::string, std::string>> genres, years;	// per system: norm name -> value
	std::map<std::string, std::map<std::string, std::map<std::string, std::string>>> details;	// system -> folder -> name -> value
	int total = 0;
	// the card's roms folder, and the second card's while it's in (the RG DS Plus: the folder bananad's sd2 script
	// offers in /run/banana/sd2/roms, as the library reads it); its art goes on that card, beside its games
	std::vector<std::string> roots = { roms };
	{
		std::ifstream f(getenv("BANANA_SD2") ? getenv("BANANA_SD2") : (RUN + "/sd2/roms").c_str());
		std::string ln;
		if (std::getline(f, ln))
		{
			ln.erase(0, ln.find_first_not_of(" \t\r\n"));
			ln.erase(ln.find_last_not_of(" \t\r\n") + 1);
			if (!ln.empty() && ln != roms) roots.push_back(ln);
		}
	}
	for (auto& sys : systems(conf))
	{
		auto lr = LIBRETRO.find(sys.id);
		if (lr == LIBRETRO.end()) continue;
		if (setting(("art." + sys.id).c_str(), "on") == "off") continue;	// (Scrape artworks > Systems: Skip)
		struct Place { std::string dir; std::vector<std::string> rels; bool sd2; };	// a folder and the games in it
		std::vector<Place> places;
		int count = 0;
		for (size_t ri = 0; ri < roots.size(); ri++)
		{
			if (ri > 0 && sys.folder[0] == '/') continue;	// an absolute folder: one place
			std::string dir = sys.folder[0] == '/' ? sys.folder : roots[ri] + "/" + sys.folder;
			std::vector<std::string> rels;
			listRoms(dir, "", sys.exts, rels, 0);
			count += (int)rels.size();
			if (!rels.empty()) places.push_back({ dir, rels, ri > 0 });
		}
		if (places.empty()) continue;
		status("running 0 " + std::to_string(total + count) + " " + sys.name + "|the list of covers");
		// the collection's names, to match ours against (the site's listing, else its GitHub repository's index), and
		// the games' logos (a layout theme's "marquee"; a DS game shows its own icon instead)
		LibretroIndex li = libretroIndex(lr->second, sys.id != "nds");
		std::string base = li.picBase;
		std::vector<std::string> boxes = li.boxes, titles = li.titles, logos = li.logos;
		if (!li.ok) indexFailed = true;
		Logos lb = logos.empty() ? launchboxLogos(sys.id) : Logos();	// (PSP, arcade: none there)
		std::map<std::string, std::vector<std::string>> byBox, byTitle, byBoxW, byTitleW, byLogo, byLogoW;
		for (auto& n : boxes) { byBox[norm(n)].push_back(n); byBoxW[words(n)].push_back(n); }
		for (auto& n : titles) { byTitle[norm(n)].push_back(n); byTitleW[words(n)].push_back(n); }
		for (auto& n : logos) { byLogo[norm(n)].push_back(n); byLogoW[words(n)].push_back(n); }
		std::string meta = META_URL + "/";
		genres[sys.id] = datField(get(meta + "genre/" + esc(lr->second) + ".dat"), "genre");
		years[sys.id] = datField(get(meta + "releaseyear/" + esc(lr->second) + ".dat"), "releaseyear");
		for (auto& [folder, field] : DETAILS) details[sys.id][folder] = datField(get(meta + folder + "/" + esc(lr->second) + ".dat"), field);
		std::map<std::string, Set> sets;
		if (ARCADE.count(sys.id)) sets = setNames(get(meta + "fbneo-split/" + esc(lr->second) + ".dat"));
		auto best = [](const std::vector<std::string>& c, const std::string& stem)
		{
			if (std::find(c.begin(), c.end(), stem) != c.end()) return stem;	// the very name
			std::string b;
			int bs = -1000;
			for (auto& n : c) { int s = score(n, stem); if (s > bs) { bs = s; b = n; } }
			return b;
		};
		for (auto& [dir, rels, sd2] : places)
		for (auto& rel : rels)
		{
			Job j;
			j.sys = sys; j.dir = dir; j.rel = rel;
			std::string fname = rel.substr(rel.rfind('/') == std::string::npos ? 0 : rel.rfind('/') + 1);
			j.stem = fname.substr(0, fname.rfind('.'));
			// (a PBP has no game name in its file name, EBOOT.PBP: its PARAM.SFO's TITLE, the file's name when it has none)
			j.matchName = banana::pbp::scrapeName(dir + "/" + rel, j.stem);
			// (the menu's key for it: "<system>/<rel>", "@sd2/" before a second card's)
			for (bool bottom : { false, true })
			{
				std::string s = prefs.pick(sys.id, (sd2 ? "@sd2/" : "") + rel, bottom);
				if (s != "auto") j.want.insert(s);
			}
			auto mi = matches.find(sys.id + "/" + j.stem);
			if (mi != matches.end())
			{
				j.box = base + "Named_Boxarts/" + esc(mi->second) + ".png";
				j.title = base + "Named_Titles/" + esc(mi->second) + ".png";
				if (!logos.empty()) j.logo = base + "Named_Logos/" + esc(mi->second) + ".png";
				else if (!lb.byNorm.empty()) j.logo = launchboxLogo(lb, mi->second);
				jobs.push_back(j);
				continue;
			}
			auto si = sets.find(j.stem);
			if (si != sets.end()) { j.name = si->second.name; j.year = si->second.year; }
			std::string key = j.name.empty() ? j.matchName : thumbName(j.name);
			std::string k = norm(key), kw = words(key);
			// the same name; the same words in another order; then, as a last try, one name the start of the other
			// ("Aero the Acro-Bat" and "Aero the Acro-Bat - Rascal Rival Revenge", "Rayman 3 - Hoodlum Havoc" and
			// "Rayman 3"), at least 8 letters, the closest in length
			auto find = [&](std::map<std::string, std::vector<std::string>>& by, std::map<std::string, std::vector<std::string>>& byW) -> const std::vector<std::string>*
			{
				auto a = by.find(k);
				if (a != by.end()) return &a->second;
				auto w = byW.find(kw);
				if (w != byW.end()) return &w->second;
				if (k.size() < 8) return nullptr;
				const std::vector<std::string>* bestV = nullptr;
				size_t bestD = 1000;
				for (auto it = by.lower_bound(k.substr(0, 8)); it != by.end() && it->first.compare(0, 8, k, 0, 8) == 0; ++it)
				{
					const std::string& c = it->first;
					bool pre = c.size() >= 8 && (c.compare(0, std::min(c.size(), k.size()), k, 0, std::min(c.size(), k.size())) == 0);
					if (!pre) continue;
					size_t d = c.size() > k.size() ? c.size() - k.size() : k.size() - c.size();
					if (d < bestD) { bestD = d; bestV = &it->second; }
				}
				return bestV;
			};
			if (auto v = find(byBox, byBoxW)) j.box = base + "Named_Boxarts/" + esc(best(*v, key)) + ".png";
			if (auto v = find(byTitle, byTitleW)) j.title = base + "Named_Titles/" + esc(best(*v, key)) + ".png";
			if (auto v = find(byLogo, byLogoW)) j.logo = base + "Named_Logos/" + esc(best(*v, key)) + ".png";
			else if (!lb.byNorm.empty()) j.logo = launchboxLogo(lb, key);
			jobs.push_back(j);
		}
		total += count;
	}

	// the pictures, eight at a time (the time goes to waiting for the server, not the CPU)
	std::atomic<int> next{0}, done{0}, found{0};
	auto worker = [&]
	{
		for (int i; (i = next++) < (int)jobs.size();)
		{
			Job& j = jobs[i];
			std::string boxPath = j.dir + "/media/box/" + j.stem + ".jpg", labelPath = j.dir + "/media/label/" + j.stem + ".jpg";
			// (art from before, as PNG, counts as there)
			std::string boxPng = j.dir + "/media/box/" + j.stem + ".png", labelPng = j.dir + "/media/label/" + j.stem + ".png";
			bool got = false;
			const std::string missKey = j.sys.id + "/" + j.rel;
			// a source's cover for the game ("" none): each asked at most once a game (a miss remembered)
			const bool twOk = !twilight.empty() && TWILIGHT.count(j.sys.id), igOk = igdb.ready() && IGDB_PLATFORM.count(j.sys.id);
			auto askTwilight = [&]() -> std::string
			{
				if (!twOk) return "";
				{ std::lock_guard<std::mutex> l(missMu); if (misses.count(missKey)) return ""; }
				std::string d = twilightArt(twilight, twilightKey, j.dir + "/" + j.rel);
				if (d.empty()) { std::lock_guard<std::mutex> l(missMu); misses.insert(missKey); }
				return d;
			};
			auto askIgdb = [&]() -> std::string
			{
				if (!igOk) return "";
				if (!j.igAsked)
				{
					j.igAsked = true;
					{ std::lock_guard<std::mutex> l(missMu); if (igdbMisses.count(missKey)) return ""; }
					j.ig = igdbGame(igdb, j.sys.id, j.matchName);
					if (j.ig.asked && j.ig.cover.empty()) { std::lock_guard<std::mutex> l(missMu); igdbMisses.insert(missKey); }
				}
				return j.ig.cover.empty() ? "" : get(j.ig.cover);
			};
			auto ask = [&](const std::string& src) { return src == "libretro" ? (j.box.empty() ? "" : get(j.box)) : src == "twilight" ? askTwilight() : askIgdb(); };
			// the scrape's own pick (media/box): Box art from's order
			std::vector<std::string> order = source == "twilight" ? std::vector<std::string>{ "twilight", "libretro" }
				: source == "both" ? std::vector<std::string>{ "libretro", "twilight" }
				: source == "igdb" ? std::vector<std::string>{ "igdb", "libretro" } : std::vector<std::string>{ "libretro" };
			std::string d, from;
			if (!j.box.empty() || (twPrimary && twOk) || (source == "igdb" && igOk))
			{
				if (!force && (access(boxPath.c_str(), F_OK) == 0 || access(boxPng.c_str(), F_OK) == 0)) got = true;
				else
				{
					mkdir((j.dir + "/media").c_str(), 0755);
					mkdir((j.dir + "/media/box").c_str(), 0755);
					for (auto& src : order) if ((d = ask(src)), !d.empty()) { from = src; break; }
					got = !d.empty() && savePicture(d, boxPath, 512);
				}
			}
			// the sources a screen names for this game, each in its own folder (the one just fetched not asked again)
			for (auto& src : j.want)
			{
				std::string p = j.dir + "/" + "media/" + banana::boxart::mediaKind(src) + "/" + j.stem + ".jpg";
				if (!force && access(p.c_str(), F_OK) == 0) continue;
				std::string dd = src == from ? d : ask(src);
				if (dd.empty()) continue;
				mkdir((j.dir + "/media").c_str(), 0755);
				mkdir((j.dir + "/media/" + banana::boxart::mediaKind(src)).c_str(), 0755);
				savePicture(dd, p, 512);
			}
			if (!j.title.empty() && (force || (access(labelPath.c_str(), F_OK) != 0 && access(labelPng.c_str(), F_OK) != 0)))
			{
				mkdir((j.dir + "/media").c_str(), 0755);
				mkdir((j.dir + "/media/label").c_str(), 0755);
				std::string d = get(j.title);
				if (!d.empty()) savePicture(d, labelPath, 320);
			}
			std::string logoPath = j.dir + "/media/marquee/" + j.stem + ".png";
			if (!j.logo.empty() && (force || access(logoPath.c_str(), F_OK) != 0))
			{
				mkdir((j.dir + "/media").c_str(), 0755);
				mkdir((j.dir + "/media/marquee").c_str(), 0755);
				std::string d = get(j.logo);
				if (!d.empty()) savePicture(d, logoPath, 320, true);
			}
			if (got) found++;
			int n = ++done;
			status("running " + std::to_string(n) + " " + std::to_string(total) + " " + j.sys.name + "|" + j.stem);
		}
	};
	std::vector<std::thread> pool;
	for (int t = 0; t < 8; t++) pool.emplace_back(worker);
	for (auto& t : pool) t.join();
	if (!misses.empty() || !igdbMisses.empty())
	{
		mkdir((DATA + "/cache").c_str(), 0755);
		{ std::ofstream f(MISSES); for (auto& m : misses) f << m << "\n"; }
		{ std::ofstream f(IGDB_MISSES); for (auto& m : igdbMisses) f << m << "\n"; }
	}

	// the games' details into each folder's gamelist.xml: a new entry for a game it hasn't, and in a game's entry the
	// details it lacks (an entry from before: genre and year only, then). What an entry has is never changed: the
	// user's own, another tool's, a game page's
	std::map<std::string, std::vector<const Job*>> byDir;
	for (auto& j : jobs) byDir[j.dir].push_back(&j);
	for (auto& kv : byDir)
	{
		std::string path = kv.first + "/gamelist.xml", x;
		{ std::ifstream f(path); std::stringstream ss; ss << f.rdbuf(); x = ss.str(); }
		const std::string orig = x;
		std::string add;
		for (const Job* j : kv.second)
		{
			const std::string& key = j->name.empty() ? j->stem : j->name;
			std::string k = norm(key), kw = words(key), g, y;
			auto& G = genres[j->sys.id];
			auto& Y = years[j->sys.id];
			auto gi = G.find(k); if (gi == G.end()) gi = G.find(kw); if (gi != G.end()) g = gi->second;
			auto yi = Y.find(k); if (yi == Y.end()) yi = Y.find(kw); if (yi != Y.end()) y = yi->second;
			if (!j->year.empty()) y = j->year;
			auto& D = details[j->sys.id];
			auto look = [&](const char* folder)
			{
				auto& m = D[folder];
				auto i = m.find(k); if (i == m.end()) i = m.find(kw);
				return i == m.end() ? std::string() : i->second;
			};
			if (g.empty()) g = look("genre");
			if (g.empty()) g = j->ig.genre;	// (IGDB's, for a game it was asked about, where libretro's DATs have none)
			if (y.empty()) y = look("releaseyear");
			if (y.empty()) y = j->ig.year;
			// the tags this game's entry gets, each with its value ("" none)
			std::vector<std::pair<std::string, std::string>> tags = {
				{ "genre", g }, { "releasedate", y.size() == 4 ? y + "0101T000000" : "" },
				{ "developer", look("developer") }, { "publisher", look("publisher") },
				{ "players", look("maxusers") }, { "esrb", look("esrb") } };
			size_t at = x.find("<path>./" + xmlEsc(j->rel) + "</path>");
			if (at == std::string::npos) at = x.find("<path>" + xmlEsc(j->rel) + "</path>");
			if (at != std::string::npos)
			{
				// its entry: the details it lacks, before its </game>
				size_t open = x.rfind("<game", at), close = x.find("</game>", at);
				if (open == std::string::npos || close == std::string::npos) continue;
				std::string entry = x.substr(open, close - open), more;
				for (auto& [t, v] : tags)
					if (!v.empty() && entry.find("<" + t + ">") == std::string::npos) more += "\t\t<" + t + ">" + xmlEsc(v) + "</" + t + ">\n";
				if (!more.empty()) x.insert(close, more.substr(1) + "\t");
				continue;
			}
			// an arcade game's name, its (tags) left out: "Street Fighter II: The World Warrior", not "sf2"
			std::string name = j->name.substr(0, j->name.find(" ("));
			bool any = !name.empty();
			for (auto& tv : tags) any |= !tv.second.empty();
			if (!any) continue;
			add += "\t<game>\n\t\t<path>./" + xmlEsc(j->rel) + "</path>\n";
			if (!name.empty()) add += "\t\t<name>" + xmlEsc(name) + "</name>\n";
			for (auto& [t, v] : tags) if (!v.empty()) add += "\t\t<" + t + ">" + xmlEsc(v) + "</" + t + ">\n";
			add += "\t</game>\n";
		}
		if (add.empty() && x == orig) continue;
		size_t end = x.rfind("</gameList>");
		// a list that is there but has no end we know (another tool's, cut short, unreadable): left as it is, not
		// replaced by one with only these games (the user's own entries would be lost)
		if (end == std::string::npos && (!x.empty() || access(path.c_str(), F_OK) == 0)) continue;
		if (end == std::string::npos) x = "<?xml version=\"1.0\"?>\n<gameList>\n" + add + "</gameList>\n";
		else x.insert(end, add);
		std::string tmp = path + ".new";
		if (FILE* f = fopen(tmp.c_str(), "w"))
		{
			bool ok = fwrite(x.data(), 1, x.size(), f) == x.size();
			ok &= fflush(f) == 0 && fsync(fileno(f)) == 0;
			ok &= fclose(f) == 0;
			if (!ok || rename(tmp.c_str(), path.c_str()) != 0) unlink(tmp.c_str());
		}
	}
	sync();
	if (found.load() == 0 && indexFailed) status("error the cover list couldn't be read");
	else status("done " + std::to_string(found.load()) + " " + std::to_string(total));
	return 0;
}
