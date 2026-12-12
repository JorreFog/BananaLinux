#include "layout.h"
#include "library.h"
#include "pool.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <time.h>
#include <mutex>
#include <type_traits>
#include <unordered_map>
#include <string_view>

namespace banana
{
	namespace
	{
		double monoMs()
		{
			timespec ts;
			clock_gettime(CLOCK_MONOTONIC, &ts);
			return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
		}
		std::string hex(const rnds::Color& c)
		{
			char b[16];
			snprintf(b, sizeof b, "#%02x%02x%02x", (int)std::lround(c.r * 255), (int)std::lround(c.g * 255), (int)std::lround(c.b * 255));
			return b;
		}
		std::string hex(uint32_t rgb) { char b[16]; snprintf(b, sizeof b, "#%06x", rgb & 0xffffff); return b; }
		// std::lround of a float, inline (its library call was a good part of making a box): for x >= 0, x + 0.5 is
		// exact in a double and the integer part is the rounding half away from zero, as lround's
		inline long roundHalfUp(float x) { return x >= 0 ? (long)((double)x + 0.5) : std::lround(x); }

		rnds::Color colorFrom(uint32_t argb, float opacity)
		{
			return rnds::Color(((argb >> 16) & 255) / 255.0f, ((argb >> 8) & 255) / 255.0f, (argb & 255) / 255.0f, ((argb >> 24) & 255) / 255.0f * opacity);
		}
	}

	bool isLayoutTheme(const std::string& path)
	{
		if (path.empty()) return false;
		JPtr j = readJsonFile(path);
		return j && j->get("screens") && j->get("screens")->isObj();
	}

	// ---- the compiled theme ------------------------------------------------------------------------------------------
	// hook's names by number
	static constexpr const char* const hookNames[] = { "time", "view", "W", "H", "clock", "date", "battery", "charging", "batteryMode", "online", "motion", "brand", "accent", "accent.base", "accent.light", "accent.dark", "accent.band", "accent.low", "accent.ink", "accent.inkSub", "cursor", "scroll", "count", "moved", "entered", "dir", "systems.count", "systemCount", "games.count", "gameCount", "launch.t", "launch.progress", "empty", "empty.title", "empty.hint", "glint", "zoom", "zoom.steps", "zoomed", "letter", "page", "pages" };
	static int hookIndex(const std::string& v)
	{
		static const std::unordered_map<std::string, int> ids = [] { std::unordered_map<std::string, int> m; for (int i = 0; i < (int)(sizeof hookNames / sizeof hookNames[0]); i++) m.emplace(hookNames[i], i); return m; }();
		auto it = ids.find(v);
		return it == ids.end() ? -1 : it->second;
	}
	static constexpr int hookConst(const char* v)
	{
		for (int i = 0; i < (int)(sizeof hookNames / sizeof hookNames[0]); i++)
		{
			const char *a = hookNames[i], *b = v;
			while (*a && *a == *b) { a++; b++; }
			if (*a == *b) return i;
		}
		return -1;
	}
#define HOOK(name) (std::integral_constant<int, hookConst(name)>::value)
	// sysField's names by number
	static constexpr const char* const sysFieldNames[] = { "id", "name", "maker", "color", "accent", "icon", "games", "played", "time", "fav", "app", "apps", "hasResume", "resumeTitle", "resumeEyebrow", "resumeBox", "resumeCart", "resumeLabel", "resumeArt", "index" };
	static int sysFieldIndex(const std::string& v)
	{
		static const std::unordered_map<std::string, int> ids = [] { std::unordered_map<std::string, int> m; for (int i = 0; i < (int)(sizeof sysFieldNames / sizeof sysFieldNames[0]); i++) m.emplace(sysFieldNames[i], i); return m; }();
		auto it = ids.find(v);
		return it == ids.end() ? -1 : it->second;
	}
	static constexpr int sysFieldConst(const char* v)
	{
		for (int i = 0; i < (int)(sizeof sysFieldNames / sizeof sysFieldNames[0]); i++)
		{
			const char *a = sysFieldNames[i], *b = v;
			while (*a && *a == *b) { a++; b++; }
			if (*a == *b) return i;
		}
		return -1;
	}
#define SYSF(name) (std::integral_constant<int, sysFieldConst(name)>::value)
	// gameField's names by number
	static constexpr const char* const gameFieldNames[] = { "title", "sub", "plays", "last", "time", "box", "cart", "label", "marquee", "art", "rom", "romIcon", "icon", "achA", "achievements", "achB", "achievementsTotal", "achLabel", "achProgress", "fav", "index", "system", "systemName", "systemId", "color", "tool", "genre", "year", "developer", "publisher", "players", "esrb" };
	static int gameFieldIndex(const std::string& v)
	{
		static const std::unordered_map<std::string, int> ids = [] { std::unordered_map<std::string, int> m; for (int i = 0; i < (int)(sizeof gameFieldNames / sizeof gameFieldNames[0]); i++) m.emplace(gameFieldNames[i], i); return m; }();
		auto it = ids.find(v);
		return it == ids.end() ? -1 : it->second;
	}
	static constexpr int gameFieldConst(const char* v)
	{
		for (int i = 0; i < (int)(sizeof gameFieldNames / sizeof gameFieldNames[0]); i++)
		{
			const char *a = gameFieldNames[i], *b = v;
			while (*a && *a == *b) { a++; b++; }
			if (*a == *b) return i;
		}
		return -1;
	}
#define GAMEF(name) (std::integral_constant<int, gameFieldConst(name)>::value)

	typedef std::map<std::string, Prop, std::less<>> PropMap;	// (found by a string_view: no string made to look one up)

	// property names by number: an element's properties are found by the number of the name, an index into a table
	// made when the element is compiled, not looked up by the name each time (dozens for each element, each frame)
	static int keyId(std::string_view name)
	{
		static std::mutex lock;
		static std::unordered_map<std::string, int> ids;
		std::lock_guard<std::mutex> l(lock);
		auto it = ids.find(std::string(name));
		if (it != ids.end()) return it->second;
		int id = (int)ids.size();
		ids.emplace(std::string(name), id);
		return id;
	}
	struct Key
	{
		int id;
		std::string_view name;
		Key(int i, std::string_view n) : id(i), name(n) {}
		Key(const char* n) : id(keyId(n)), name(n) {}
		Key(const std::string& n) : id(keyId(n)), name(n) {}
	};
	// a name written in the code: its number worked out once, where it's written
#define K(lit) (Key([] { static const int i = keyId(lit); return i; }(), lit))
	// a property map's entries by name number (made when its element is compiled)
	struct PropIndex
	{
		std::vector<const Prop*> byId;
		void build(const PropMap& m) { byId.clear(); for (auto& e : m) { int id = keyId(e.first); if ((int)byId.size() <= id) byId.resize(id + 1, nullptr); byId[id] = &e.second; } }
		const Prop* get(int id) const { return id < (int)byId.size() ? byId[id] : nullptr; }
	};

	struct LayoutMenu::Node
	{
		std::string type;					// rect, text, image, group, list
		PropMap props;	// flattened: "shadow.blur", "gradient.stops.0", "radius.2"
		std::vector<std::shared_ptr<Node>> children;
		std::shared_ptr<Node> item;			// a list's template
		struct State { Prop when; PropMap props; PropIndex idx; };
		std::vector<State> states;			// overrides while their condition holds (the last one wins)
		std::vector<std::pair<std::string, Prop>> with;	// a component's parameters, set in its children's scope
		std::map<std::string, double, std::less<>> smooth;	// property -> time constant (ms): the value eases towards its target
		bool bounce = false;	// "ease": "bounce": smooth's numbers are durations, each move overshooting a little and settling (RndsUI's)
		int serial = 0;
		PropIndex idx;	// (props and the states' made once they're complete: index()
		void index() { idx.build(props); for (auto& st : states) st.idx.build(st.props); }
	};
	typedef std::shared_ptr<LayoutMenu::Node> NodePtr;

	struct LayoutMenu::Impl
	{
		LayoutMenu* m;
		float s;						// device px per layout px (a screen is 480 high)
		float W = 640, H = 480;			// the screens in layout px
		std::string path, dir;
		JPtr doc;
		std::map<std::string, JPtr> components;
		std::vector<std::pair<std::string, Prop>> vars;
		std::map<std::string, std::vector<NodePtr>> screens;	// "home.top", "library.bottom", "all.top", ...
		std::map<std::string, std::map<std::string, std::string>> input;	// view -> button -> action
		std::map<std::string, std::vector<std::pair<std::string, std::string>>> hintSets;
		bool extraHints = true;
		double launchMs = 900, settleMs = 600, scrollMs = 70, fps = 30;
		bool scrollBounce = false;	// behavior.scrollEase "bounce": scrollMs the move's length, past the target and back (RndsUI's)
		float scrollFrom = 0, scrollTo = 0; double scrollT0 = -1e9;
		std::vector<std::pair<std::string, double>> cues;
		bool wrap = false, debug = false;
		// the theme's wrap, but not on the home row when Settings' Endless row is off
		bool wraps() const { return wrap && (m->mView != rnds::UI::HOME || rnds::endlessHome); }
		int serials = 0;
		// behavior.zoom: { "steps": 3, "start": 1 }: the "zoom" hook 0..steps-1 (a grid's columns, the theme's), changed by
		// the zoomIn / zoomOut buttons and kept per view (home, each system: Library's zoom.txt)
		int zoomSteps = 0, zoomStart = 0;
		double zoomedAt = -1e9;
		mutable std::map<std::string, int> zoomSeen;
		std::string tapKey;	// a tapped button the host handles (x, start, select): takeTapKey

		// fonts by name: the theme's, then the built-in ones
		std::map<std::string, std::string> fontFiles;
		std::map<std::string, std::shared_ptr<rnds::Font>> fonts;
		std::string defaultFont = "pixel";

		// data
		std::vector<rnds::SysInfo> systems;
		std::vector<rnds::GameInfo> games;
		std::string clock, date;
		double now = 0, last = 0, start = -1;
		double movedAt = -1e9, enteredAt = -1e9;
		int moveDir = 1;
		float scroll = 0;				// the cursor's eased position
		double launchAt = -1;
		int launchGame = -1;
		size_t cuesDone = 0;
		mutable bool usedTime = false;	// the last frame read "time": it moves by itself
		// "glint": a shine across a picture, as Banana's own themes' covers: 560 ms every 5 s from the last move, its
		// progress 0..1 meanwhile, else -1. Read: the menu wakes for the sweeps only (not a redraw all the time as "time")
		static constexpr double GLINT_PERIOD = 5000, GLINT_SWEEP = 560;
		mutable bool usedGlint = false;
		double glintPhase() const { return std::fmod(std::max(0.0, now - std::max(movedAt, enteredAt)), GLINT_PERIOD); }
		std::map<int, rnds::TexPtr> glints;	// the band, by height (device px)
		double lastFrame = 0;

		// per element state: eased values and lists' first visible rows
		struct Smoothed { double v = 0, target = 0; bool set = false; double at = 0, from = 0, t0 = 0; };
		std::map<std::string, Smoothed> smoothed;
		bool smoothMoving = false;

		// what a tap can hit (device px), from the last frame
		struct Hit { int screen; float x0, y0, x1, y1; std::string source; int index; std::string action; };
		std::vector<Hit> hits;

		// the systems' and games' lists of the last frame (device px): what a finger can drag. A "line" is an item, or a
		// grid's row; alongX / alongY: which ways it drags (a free list: either, as the theme places its items itself)
		struct DragList
		{
			int screen = 0; float x0 = 0, y0 = 0, x1 = 0, y1 = 0, stepX = 1, stepY = 1, first = 0;
			int cols = 1, visible = 1, lines = 0; bool alongX = false, alongY = false, edge = false, loop = false; std::string key;
		};
		std::vector<DragList> dragLists;
		DragList drag;					// the one under the finger since it went down (key "": none)
		bool dragging = false;			// the finger has moved far enough: the list follows it
		bool dragX = false;				// ...across rather than up and down
		float dragFrom = 0;				// where it stood then, in lines

		// textures
		struct TextTex { rnds::TexPtr tex; int padX = 0, padY = 0; float w = 0; uint64_t used = 0; };
		std::map<std::string, TextTex> texts;
		struct ShapeTex { rnds::TexPtr tex; uint64_t used = 0; size_t bytes = 0; };
		std::map<std::string, ShapeTex> shapes;
		// a box's parameters as they are (bytes) -> its key in shapes (made with printf: the key is worked out once
		// for parameters seen before)
		std::unordered_map<std::string, std::string> shapeKeys, textKeys;	// (texts: the same for its lines)
		size_t shapeBytes = 0;
		uint64_t useTick = 0;	// the caches' clock: the least recently drawn go first when one is full
		// a full cache dropped its least recently used quarter, not everything: a theme animating a size made new
		// boxes and texts every frame, and when the cache filled, every one on the screens (full-screen gradients too)
		// was made again in the same frame (~100 ms on a PC, most of a second on the handheld: Noir's stalls)
		template <class M> static void evictOldest(M& m, size_t keep, size_t* bytes = nullptr)
		{
			std::vector<std::pair<uint64_t, typename M::iterator>> v;
			for (auto it = m.begin(); it != m.end(); ++it) v.push_back({ it->second.used, it });
			std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
			size_t drop = m.size() > keep ? m.size() - keep : 0;
			for (size_t i = 0; i < drop; i++)
			{
				if (bytes) *bytes -= std::min(*bytes, cacheBytes(v[i].second->second));
				m.erase(v[i].second);
			}
		}
		static size_t cacheBytes(const ShapeTex& t) { return t.bytes; }
		static size_t cacheBytes(const TextTex&) { return 0; }
		struct ImgTex { rnds::TexPtr tex; float ox = 0, oy = 0, w = 0, h = 0; uint64_t used = 0; };	// placed in the box (device px)
		static size_t cacheBytes(const ImgTex&) { return 0; }
		std::map<std::string, ImgTex> images;	// by key (src, fit, size ...)
		std::map<std::string, std::string> latest;	// src -> its last key made (drawn scaled while another size is made)
		struct Job { std::string key, src, fit, crop; int w, h; float radius; };
		std::deque<Job> jobs;
		std::set<std::string> pending, pendingSrc, failed;
		std::vector<std::pair<std::string, ImgTex>> done;

		void err(const std::string& e)
		{
			if (std::find(m->mErrors.begin(), m->mErrors.end(), e) != m->mErrors.end()) return;
			m->mErrors.push_back(e);
			fprintf(stderr, "banana-ui: theme: %s\n", e.c_str());
		}

		// ---- loading ---------------------------------------------------------------------------------------------
		void flatten(const std::string& prefix, const JVal& v, PropMap& out, const std::string& where)
		{
			switch (v.kind)
			{
			case JVal::OBJ: for (auto& e : v.obj) flatten(prefix + "." + e.first, *e.second, out, where); break;
			case JVal::ARR: for (size_t k = 0; k < v.arr.size(); k++) flatten(prefix + "." + std::to_string(k), *v.arr[k], out, where); break;
			case JVal::STR:
			{
				Prop p = Prop::parse(v.s);
				if (!p.error.empty()) err(where + "." + prefix + ": " + p.error);
				out[prefix] = p;
				break;
			}
			case JVal::NUM: out[prefix] = Prop::number(v.n); break;
			case JVal::BOOL: out[prefix] = Prop::number(v.b ? 1 : 0); break;
			default: break;
			}
		}

		// a component's root with the instance's members over it
		JPtr expand(const JVal& v, int depth, const std::string& where)
		{
			const JVal* use = v.get("use");
			if (!use || !use->isStr()) return nullptr;
			auto it = components.find(use->s);
			if (it == components.end()) { err(where + ": no component \"" + use->s + "\""); return nullptr; }
			if (depth > 16) { err(where + ": components used inside themselves"); return nullptr; }
			auto merged = std::make_shared<JVal>(*it->second);
			for (auto& e : v.obj)
			{
				if (e.first == "use") continue;
				bool found = false;
				for (auto& me : merged->obj) if (me.first == e.first) { me.second = e.second; found = true; }
				if (!found) merged->obj.push_back(e);
			}
			// the component may itself be another one's instance
			const JVal* inner = it->second->get("use");
			if (inner && inner->isStr())
			{
				auto again = std::make_shared<JVal>(*merged);
				for (auto& me : again->obj) if (me.first == "use") me.second = std::make_shared<JVal>(*inner);
				JPtr r = expand(*again, depth + 1, where);
				if (r) return r;
			}
			auto& o = merged->obj;
			o.erase(std::remove_if(o.begin(), o.end(), [](const std::pair<std::string, JPtr>& e) { return e.first == "use"; }), o.end());
			return merged;
		}

		NodePtr compile(const JVal& v0, const std::string& where, int depth = 0)
		{
			if (depth > 48) { err(where + ": nested too deep"); return nullptr; }
			JPtr hold;
			const JVal* vp = &v0;
			if (v0.isObj() && v0.get("use")) { hold = expand(v0, depth, where); if (!hold) return nullptr; vp = hold.get(); }
			const JVal& v = *vp;
			if (v.isArr())	// a list of elements: a group of them
			{
				auto g = std::make_shared<Node>();
				g->type = "group";
				g->serial = ++serials;
				for (size_t k = 0; k < v.arr.size(); k++)
					if (NodePtr c = compile(*v.arr[k], where + "[" + std::to_string(k) + "]", depth + 1)) g->children.push_back(c);
				g->index();
				return g;
			}
			if (!v.isObj()) { err(where + ": an element is an object"); return nullptr; }
			auto n = std::make_shared<Node>();
			n->serial = ++serials;
			n->type = v.str("type", v.get("children") ? "group" : v.get("text") ? "text" : v.get("src") ? "image" : v.get("source") ? "list" : "rect");
			static const std::set<std::string> types = { "rect", "text", "image", "group", "list" };
			if (!types.count(n->type)) { err(where + ": unknown type \"" + n->type + "\""); return nullptr; }
			std::string here = where + (v.get("id") ? "#" + v.str("id") : "") + "(" + n->type + ")";
			for (auto& e : v.obj)
			{
				const std::string& k = e.first;
				if (k == "type" || k == "id" || k == "comment" || k == "//") continue;
				if (k == "children")
				{
					const JVal& c = *e.second;
					if (c.isArr()) { for (size_t i = 0; i < c.arr.size(); i++) if (NodePtr ch = compile(*c.arr[i], here + "[" + std::to_string(i) + "]", depth + 1)) n->children.push_back(ch); }
					else if (NodePtr ch = compile(c, here + ".children", depth + 1)) n->children.push_back(ch);
					continue;
				}
				if (k == "item") { n->item = compile(*e.second, here + ".item", depth + 1); continue; }
				if (k == "states")
				{
					if (!e.second->isArr()) { err(here + ".states: a list of { \"when\": ..., properties }"); continue; }
					for (auto& st : e.second->arr)
					{
						if (!st->isObj()) continue;
						Node::State S;
						S.when = Prop::parse(st->str("when", "0"));
						for (auto& se : st->obj) if (se.first != "when") flatten(se.first, *se.second, S.props, here + ".states");
						n->states.push_back(S);
					}
					continue;
				}
				if (k == "with" || k == "props")
				{
					if (!e.second->isObj()) continue;
					for (auto& pe : e.second->obj)
					{
						PropMap one;
						flatten(pe.first, *pe.second, one, here + ".with");
						for (auto& o : one) n->with.emplace_back(o.first, o.second);
					}
					continue;
				}
				if (k == "ease") { n->bounce = e.second->isStr() && e.second->s == "bounce"; continue; }
				if (k == "smooth")
				{
					if (e.second->isObj()) for (auto& se : e.second->obj) n->smooth[se.first] = se.second->isNum() ? se.second->n : 150;
					else if (e.second->isNum()) for (const char* p : { "x", "y", "w", "h", "opacity", "scale" }) n->smooth[p] = e.second->n;
					continue;
				}
				flatten(k, *e.second, n->props, here);
			}
			n->index();
			return n;
		}

		std::vector<NodePtr> compileScreen(const JVal* v, const std::string& where)
		{
			std::vector<NodePtr> r;
			if (!v) return r;
			if (v->isArr()) { for (size_t k = 0; k < v->arr.size(); k++) if (NodePtr n = compile(*v->arr[k], where + "[" + std::to_string(k) + "]")) r.push_back(n); }
			else if (NodePtr n = compile(*v, where)) r.push_back(n);
			return r;
		}

		std::string file(const std::string& name) const
		{
			if (name.empty() || name[0] == '/') return name;
			return dir + "/" + name;
		}

		void load(const std::string& pixelFonts, const std::string& interFonts)
		{
			fontFiles["pixel"] = pixelFonts + "/PixelifySans-Regular.ttf";
			fontFiles["pixel-medium"] = pixelFonts + "/PixelifySans-Medium.ttf";
			fontFiles["inter"] = interFonts + "/Inter-Regular.ttf";
			fontFiles["inter-medium"] = interFonts + "/Inter-Medium.ttf";
			fontFiles["inter-semibold"] = interFonts + "/Inter-SemiBold.ttf";
			fontFiles["inter-bold"] = interFonts + "/Inter-Bold.ttf";
			std::string why;
			doc = readJsonFile(path, &why);
			if (!doc) { err(why); return; }
			if (const JVal* f = doc->get("fonts"))
				for (auto& e : f->obj) if (e.second->isStr()) fontFiles[e.first] = file(e.second->s);
			if (fontFiles.count("regular")) defaultFont = "regular";
			defaultFont = doc->str("font", defaultFont);
			if (const JVal* c = doc->get("components")) for (auto& e : c->obj) components[e.first] = e.second;
			if (const JVal* vv = doc->get("vars"))
				for (auto& e : vv->obj)
				{
					PropMap one;
					flatten(e.first, *e.second, one, "vars");
					for (auto& o : one) vars.emplace_back(o.first, o.second);
				}
			// the accent and the palette are the Settings screen's (theme.cpp): their colours are hooks here too
			if (const JVal* b = doc->get("behavior"))
			{
				launchMs = b->num("launchMs", launchMs);
				settleMs = b->num("settleMs", settleMs);
				scrollMs = b->num("scrollMs", scrollMs);
				if (const JVal* e = b->get("scrollEase")) scrollBounce = e->isStr() && e->s == "bounce";
				fps = std::max(1.0, std::min(60.0, b->num("fps", fps)));
				wrap = b->flag("wrap", wrap);
				if (const JVal* z = b->get("zoom"))
				{
					zoomSteps = std::max(0, std::min(9, (int)(z->isNum() ? z->n : z->num("steps", 3))));
					zoomStart = std::max(0, std::min(std::max(0, zoomSteps - 1), (int)(z->isObj() ? z->num("start", zoomSteps / 2) : zoomSteps / 2)));
				}
				extraHints = b->flag("extraHints", extraHints);
				if (const JVal* c = b->get("cues")) for (auto& e : c->obj) if (e.second->isNum()) cues.emplace_back(e.first, e.second->n);
				std::sort(cues.begin(), cues.end(), [](const std::pair<std::string, double>& a, const std::pair<std::string, double>& b) { return a.second < b.second; });
			}
			else cues.emplace_back("insert", 560);
			debug = doc->flag("debug");
			const JVal* sc = doc->get("screens");
			for (auto& e : sc->obj)
			{
				if (!e.second->isObj()) { err("screens." + e.first + ": { \"top\": ..., \"bottom\": ... }"); continue; }
				for (const char* side : { "top", "bottom" })
					screens[e.first + "." + side] = compileScreen(e.second->get(side), "screens." + e.first + "." + side);
			}
			// the buttons: Carts' by default
			input["home"] = { { "left", "prev" }, { "up", "prev" }, { "l", "prev" }, { "right", "next" }, { "down", "next" }, { "r", "next" },
				{ "a", "open" }, { "x", "resume" }, { "y", "fav" } };
			input["library"] = { { "left", "prev" }, { "right", "next" }, { "up", "prev:10" }, { "down", "next:10" }, { "l", "prevSystem" },
				{ "r", "nextSystem" }, { "a", "open" }, { "b", "back" }, { "y", "fav" } };
			if (const JVal* in = doc->get("input"))
				for (auto& v : in->obj)
					if (v.second->isObj()) for (auto& b : v.second->obj) input[v.first][b.first] = b.second->isStr() ? b.second->s : "none";
			hintSets["home"] = { { "A", "Open" }, { "Y", "Favorite" } };
			hintSets["library"] = { { "A", "Play" }, { "B", "Back" }, { "Y", "Favorite" } };
			if (const JVal* h = doc->get("hints"))
				for (auto& v : h->obj)
				{
					if (!v.second->isArr()) continue;
					auto& set = hintSets[v.first];
					set.clear();
					for (auto& p : v.second->arr)
					{
						if (p->isArr() && p->arr.size() >= 2) set.emplace_back(p->arr[0]->s, p->arr[1]->s);
						else if (p->isObj()) set.emplace_back(p->str("key"), p->str("label"));
					}
				}
		}

		// ---- the data --------------------------------------------------------------------------------------------
		void rebuild()
		{
			systems.clear();
			games.clear();
			int n = m->src->systemCount();
			for (int i = 0; i < n; i++) systems.push_back(m->src->system(i));
			m->mSys = std::min(std::max(0, m->mSys), std::max(0, n - 1));
			if (m->mView != rnds::UI::HOME)
			{
				int g = m->src->gameCount();
				for (int i = 0; i < g; i++) games.push_back(m->src->game(i));
				m->mGame = std::min(std::max(0, m->mGame), std::max(0, g - 1));
			}
		}
		int count() const { return m->mView == rnds::UI::HOME ? (int)systems.size() : (int)games.size(); }
		int cursor() const { return m->mView == rnds::UI::HOME ? m->mSys : m->mGame; }
		// the zoom's view: "home", or the library's system
		std::string zoomKey() const
		{
			if (m->mView == rnds::UI::HOME) return "home";
			return m->mSys >= 0 && m->mSys < (int)systems.size() ? systems[m->mSys].id : std::string("library");
		}
		int zoomNow() const
		{
			if (zoomSteps <= 0) return 0;
			std::string k = zoomKey();
			auto it = zoomSeen.find(k);
			if (it == zoomSeen.end())
			{
				Library* lib = dynamic_cast<Library*>(m->src);
				int z = lib ? lib->zoom(k) : -1;
				it = zoomSeen.emplace(k, z < 0 ? zoomStart : z).first;
			}
			return std::max(0, std::min(zoomSteps - 1, it->second));
		}
		// a theme's var as it is now (the row moves' "columns")
		mutable bool inVarNum = false;	// (a var reading "page" while varNum works one out: no loop)
		double varNum(const std::string& name, double def) const
		{
			if (inVarNum) return def;
			struct Guard { bool& b; Guard(bool& v) : b(v) { b = true; } ~Guard() { b = false; } } g(inVarNum);
			Scope root;
			root.resolve = [this](const std::string& n, EV& out) { return hook(n, out); };
			Scope vs;
			vs.parent = &root;
			for (auto& v : vars) vs.set(v.first, v.second.eval(vs));
			EV o;
			return vs.lookup(name, o) ? o.num() : def;
		}
		// a page of a "pages" grid: the theme's "columns" x "rows"
		int perPage() const
		{
			return std::max(1, (int)std::lround(varNum("columns", 1))) * std::max(1, (int)std::lround(varNum("rows", 1)));
		}
		// a game's first letter, as the A-Z button groups them: A..Z, or "#" for a digit or anything else
		static std::string initial(const std::string& t)
		{
			for (unsigned char ch : t)
			{
				if (isalpha(ch)) return std::string(1, (char)toupper(ch));
				if (isdigit(ch)) return "#";
			}
			return "#";
		}
		std::string viewName() const { return m->mView == rnds::UI::HOME ? "home" : m->mView == rnds::UI::LIBRARY ? "library" : "launch"; }

		bool sysField(const rnds::SysInfo& si, int index, const std::string& f, EV& out) const
		{
			const int fId = sysFieldIndex(f);	// (the name looked up once, not compared with each)
			if (fId == SYSF("id")) out = EV(si.id);
			else if (fId == SYSF("name")) out = EV(si.name);
			else if (fId == SYSF("maker")) out = EV(si.maker);
			else if (fId == SYSF("color") || fId == SYSF("accent")) out = EV(hex(si.accent));
			else if (fId == SYSF("icon")) out = EV(si.icon);
			else if (fId == SYSF("games")) out = EV((double)si.games);
			else if (fId == SYSF("played")) out = EV((double)si.played);
			else if (fId == SYSF("time")) out = EV(si.time);
			else if (fId == SYSF("fav")) out = EV(si.fav ? 1.0 : 0.0);
			else if (fId == SYSF("app")) out = EV(si.app ? 1.0 : 0.0);
			else if (fId == SYSF("apps")) out = EV(si.apps ? 1.0 : 0.0);
			else if (fId == SYSF("hasResume")) out = EV(si.hasResume ? 1.0 : 0.0);
			else if (fId == SYSF("resumeTitle")) out = EV(si.resumeTitle);
			else if (fId == SYSF("resumeEyebrow")) out = EV(si.resumeEyebrow);
			else if (fId == SYSF("resumeBox")) out = EV(si.resumeBox);
			else if (fId == SYSF("resumeCart")) out = EV(si.resumeCart);
			else if (fId == SYSF("resumeLabel")) out = EV(si.resumeLabel);
			else if (fId == SYSF("resumeArt")) out = EV(!si.resumeBox.empty() ? si.resumeBox : !si.resumeLabel.empty() ? si.resumeLabel : si.resumeCart);
			else if (fId == SYSF("index")) out = EV((double)index);
			else return false;
			return true;
		}
		bool gameField(const rnds::GameInfo& g, int index, const std::string& f, EV& out) const
		{
			const int fId = gameFieldIndex(f);	// (the name looked up once, not compared with each)
			if (fId == GAMEF("title")) out = EV(g.title);
			else if (fId == GAMEF("sub")) out = EV(g.sub);
			else if (fId == GAMEF("plays")) out = EV(g.plays);
			else if (fId == GAMEF("last")) out = EV(g.last);
			else if (fId == GAMEF("time")) out = EV(g.time);
			else if (fId == GAMEF("box")) out = EV(g.box);
			else if (fId == GAMEF("cart")) out = EV(g.cart);
			else if (fId == GAMEF("label")) out = EV(g.label);
			else if (fId == GAMEF("marquee")) out = EV(g.marquee);
			else if (fId == GAMEF("art")) out = EV(!g.box.empty() ? g.box : !g.label.empty() ? g.label : g.cart);
			else if (fId == GAMEF("rom")) out = EV(g.rom);
			else if (fId == GAMEF("romIcon")) out = EV(g.rom.empty() ? std::string() : "romicon:" + g.rom);
			else if (fId == GAMEF("icon")) out = EV(g.icon);
			else if (fId == GAMEF("color")) out = EV(hex(g.accent));
			else if (fId == GAMEF("tool")) out = EV(g.tool ? 1.0 : 0.0);
			// its details, "" when unknown (gamelist.xml: Scrape artworks fills them from libretro's metadat)
			else if (fId == GAMEF("genre")) out = EV(g.genre);
			else if (fId == GAMEF("year")) out = EV(g.year);
			else if (fId == GAMEF("developer")) out = EV(g.developer);
			else if (fId == GAMEF("publisher")) out = EV(g.publisher);
			else if (fId == GAMEF("players")) out = EV(g.players);
			else if (fId == GAMEF("esrb")) out = EV(g.esrb);
			else if (fId == GAMEF("achA") || fId == GAMEF("achievements")) out = EV((double)g.achA);
			else if (fId == GAMEF("achB") || fId == GAMEF("achievementsTotal")) out = EV((double)g.achB);
			else if (fId == GAMEF("achLabel")) out = EV(g.achLabel);
			else if (fId == GAMEF("achProgress")) out = EV(g.achB > 0 ? (double)g.achA / g.achB : 0.0);
			else if (fId == GAMEF("fav")) out = EV(g.fav ? 1.0 : 0.0);
			else if (fId == GAMEF("index")) out = EV((double)index);
			else if (fId == GAMEF("system") || fId == GAMEF("systemName") || fId == GAMEF("systemId"))
			{
				Library* lib = dynamic_cast<Library*>(m->src);
				if (lib && index >= 0 && index < m->src->gameCount()) out = EV(fId == GAMEF("systemName") ? lib->systemOf(index).name : lib->systemOf(index).id);
				else out = EV(m->mSys < (int)systems.size() ? (fId == GAMEF("systemName") ? systems[m->mSys].name : systems[m->mSys].id) : std::string());
			}
			else return false;
			return true;
		}

		// the menu's hooks: everything a theme's expressions can read
		bool hook(const std::string& n, EV& out) const
		{
			const int nId = hookIndex(n);	// (the name looked up once, not compared with each)
			auto pre = [&](const char* p, std::string& rest) { size_t l = strlen(p); if (n.compare(0, l, p) != 0) return false; rest = n.substr(l); return true; };
			std::string rest;
			if (nId == HOOK("time")) { usedTime = true; out = EV(now - start); return true; }
			if (nId == HOOK("glint")) { usedGlint = true; double g = glintPhase(); out = EV(g < GLINT_SWEEP ? g / GLINT_SWEEP : -1.0); return true; }
			if (nId == HOOK("view")) { out = EV(viewName()); return true; }
			if (nId == HOOK("W")) { out = EV((double)W); return true; }
			if (nId == HOOK("H")) { out = EV((double)H); return true; }
			if (nId == HOOK("clock")) { out = EV(clock); return true; }
			if (nId == HOOK("date")) { out = EV(date); return true; }
			if (nId == HOOK("battery"))
			{
				float b = m->src->battery();
				out = EV(b < 0 ? -1.0 : std::round(b * 100));
				return true;
			}
			if (nId == HOOK("charging")) { Library* lib = dynamic_cast<Library*>(m->src); out = EV(lib && lib->power().charging ? 1.0 : 0.0); return true; }
			if (nId == HOOK("batteryMode")) { out = EV(m->src->batteryMode()); return true; }
			if (nId == HOOK("online")) { out = EV(m->src->online() ? 1.0 : 0.0); return true; }
			if (nId == HOOK("motion")) { out = EV(m->src->topMotion() ? 1.0 : 0.0); return true; }
			if (nId == HOOK("brand")) { out = EV(rnds::brandNote); return true; }
			if (nId == HOOK("accent") || nId == HOOK("accent.base")) { out = EV(hex(rnds::accent.base)); return true; }
			if (nId == HOOK("accent.light")) { out = EV(hex(rnds::accent.light)); return true; }
			if (nId == HOOK("accent.dark")) { out = EV(hex(rnds::accent.dark)); return true; }
			if (nId == HOOK("accent.band")) { out = EV(hex(rnds::accent.band)); return true; }
			if (nId == HOOK("accent.low")) { out = EV(hex(rnds::accent.low)); return true; }
			// text on the accent: dark or light by contrast (Settings > Text on accent), and a second line in its hue
			if (nId == HOOK("accent.ink")) { out = EV(hex(rnds::inkOn(rnds::accent.base))); return true; }
			if (nId == HOOK("accent.inkSub")) { out = EV(hex(rnds::subInkOn(rnds::accent.base))); return true; }
			if (pre("palette.", rest)) { rnds::Color c; if (rnds::themeColor(rest.c_str(), c)) { out = EV(hex(c)); return true; } out = EV(""); return true; }
			if (nId == HOOK("cursor")) { out = EV((double)cursor()); return true; }
			if (nId == HOOK("scroll")) { out = EV((double)scroll); return true; }
			if (nId == HOOK("count")) { out = EV((double)count()); return true; }
			if (nId == HOOK("moved")) { out = EV(now - movedAt); return true; }
			if (nId == HOOK("entered")) { out = EV(now - enteredAt); return true; }
			if (nId == HOOK("dir")) { out = EV((double)moveDir); return true; }
			if (nId == HOOK("systems.count") || nId == HOOK("systemCount")) { out = EV((double)systems.size()); return true; }
			if (nId == HOOK("games.count") || nId == HOOK("gameCount")) { out = EV((double)games.size()); return true; }
			if (nId == HOOK("launch.t")) { out = EV(launchAt < 0 ? 0.0 : now - launchAt); return true; }
			if (nId == HOOK("launch.progress")) { out = EV(launchAt < 0 ? 0.0 : std::min(1.0, (now - launchAt) / std::max(1.0, launchMs))); return true; }
			if (nId == HOOK("zoom")) { out = EV((double)zoomNow()); return true; }
			if (nId == HOOK("zoom.steps")) { out = EV((double)zoomSteps); return true; }
			if (nId == HOOK("zoomed")) { out = EV(now - zoomedAt); return true; }
			// a "pages" grid's page (the theme's "columns" x "rows" a page) and how many there are
			if (nId == HOOK("page") || nId == HOOK("pages"))
			{
				int per = perPage();
				out = EV(nId == HOOK("page") ? (double)(std::max(0, cursor()) / per) : (double)std::max(1, (count() + per - 1) / per));
				return true;
			}
			if (nId == HOOK("letter")) { out = EV(m->mView != rnds::UI::HOME && m->mGame < (int)games.size() ? initial(games[m->mGame].title) : std::string()); return true; }
			if (nId == HOOK("empty")) { out = EV(m->mView != rnds::UI::HOME && games.empty() ? 1.0 : 0.0); return true; }
			if (nId == HOOK("empty.title")) { out = EV(m->src->emptyTitle()); return true; }
			if (nId == HOOK("empty.hint")) { out = EV(m->src->emptyHint()); return true; }
			if (pre("sys.", rest)) { if (m->mSys < (int)systems.size()) { if (sysField(systems[m->mSys], m->mSys, rest, out)) return true; } out = EV(""); return true; }
			if (pre("game.", rest))
			{
				if (m->mView != rnds::UI::HOME && m->mGame < (int)games.size() && gameField(games[m->mGame], m->mGame, rest, out)) return true;
				out = EV("");
				return true;
			}
			return false;
		}

		// ---- evaluation ------------------------------------------------------------------------------------------
		struct Ctx
		{
			const Node* n;
			const Scope* sc;
			std::vector<const Node::State*> on;	// the states that hold, the last first
			const std::string* key;	// the element's identity (its node and list indices): its eased values (held by the caller)
		};
		static const std::string& noKey() { static const std::string k; return k; }
		Ctx ctx(const Node* n, const Scope* sc, const std::string& key) const
		{
			Ctx c{ n, sc, {}, &key };
			for (auto it = n->states.rbegin(); it != n->states.rend(); ++it) if (it->when.eval(*sc).truthy()) c.on.push_back(&*it);
			return c;
		}
		const Prop* find(const Ctx& c, const Key& k) const
		{
			for (auto* st : c.on) if (const Prop* p = st->idx.get(k.id)) return p;
			return c.n->idx.get(k.id);
		}
		bool has(const Ctx& c, const Key& k) const { return find(c, k) != nullptr; }
		EV val(const Ctx& c, const Key& k, const EV& def = EV("")) const
		{
			const Prop* p = find(c, k);
			return p ? p->eval(*c.sc) : def;
		}
		std::string str(const Ctx& c, const Key& k, const std::string& def = "") const
		{
			const Prop* p = find(c, k);
			if (!p) return def;
			return p->kind == Prop::LITERAL ? p->lit.str() : p->eval(*c.sc).str();
		}
		// a theme's number as an int or a float in a range, NaN as lo: the casts of 1e88 and the sums with it are undefined,
		// and a text 1e6 px high asked for terabytes
		static int intIn(double v, int lo, int hi) { return v >= hi ? hi : v > lo ? (int)v : lo; }
		static float floatIn(double v, float lo, float hi) { return v >= hi ? hi : v > lo ? (float)v : lo; }
		// a size on the screen in device px (at most a screen's area is ever drawn: shape() and drawImage refuse more)
		static int pxOf(double v) { return intIn(std::round(v), -(1 << 20), 1 << 20); }
		// a length: a number, or "50%" of the parent's (rel)
		double num(const Ctx& c, const Key& k, double def, double rel = 0)
		{
			const Prop* p = find(c, k);
			if (!p) return smoothOf(c, k, def);
			// (a value written as it is: read in place, not copied)
			EV ev;
			const EV& v = p->kind == Prop::LITERAL ? p->lit : (ev = p->eval(*c.sc));
			double r = def;
			if (v.isStr)
			{
				const std::string& t = v.s;
				if (!t.empty() && t.back() == '%') r = atof(t.c_str()) / 100 * rel;
				else if (!t.empty()) r = v.num();
			}
			else r = v.n;
			return smoothOf(c, k, r);
		}
		double smoothOf(const Ctx& c, const Key& k, double target)
		{
			auto sm = c.n->smooth.find(k.name);
			if (sm == c.n->smooth.end() || sm->second <= 0) return target;
			Smoothed& st = smoothed[*c.key + "." + std::string(k.name)];
			if (!st.set) { st.set = true; st.v = target; st.target = target; st.at = now; return target; }
			if (c.n->bounce)
			{
				// a timed move from where it is, on Banana's own themes' curve (cubic-bezier(0.2, 1.4, 0.32, 1)): past
				// the target a little, then back
				if (target != st.target) { st.from = st.v; st.target = target; st.t0 = now; }
				st.at = now;
				double p = (now - st.t0) / sm->second;
				if (p >= 1) { st.v = target; return target; }
				st.v = st.from + (target - st.from) * rnds::cubicBezier(0.2f, 1.4f, 0.32f, 1, (float)p);
				smoothMoving = true;
				return st.v;
			}
			st.target = target;
			double dt = std::max(0.0, now - st.at);
			st.at = now;
			st.v += (target - st.v) * (1 - std::exp(-dt / sm->second));
			if (std::fabs(target - st.v) < 0.05) st.v = target;
			else smoothMoving = true;
			return st.v;
		}
		bool color(const Ctx& c, const Key& k, uint32_t& out) const
		{
			const Prop* p = find(c, k);
			if (!p) return false;
			if (p->kind == Prop::LITERAL)
			{
				// a colour written as it is: read once
				if (!p->lit.isStr) { out = 0xff000000 | (uint32_t)p->lit.n; return true; }
				if (p->litColor < 0) p->litColor = parseColorText(p->lit.s, p->litColorV) ? 1 : 0;
				if (p->litColor) out = p->litColorV;
				return p->litColor == 1;
			}
			EV v = p->eval(*c.sc);
			if (!v.isStr) { out = 0xff000000 | (uint32_t)v.n; return true; }
			return parseColorText(v.s, out);
		}
		bool flag(const Ctx& c, const Key& k, bool def = false) const { const Prop* p = find(c, k); return p ? (p->kind == Prop::LITERAL ? p->lit.truthy() : p->eval(*c.sc).truthy()) : def; }

		// ---- drawing ---------------------------------------------------------------------------------------------
		struct Frame { float x, y, k; float opacity; int screen; };	// the parent's origin (layout px), scale, opacity

		std::shared_ptr<rnds::Font> font(const std::string& name)
		{
			auto it = fonts.find(name);
			if (it != fonts.end()) return it->second;
			auto f = fontFiles.find(name);
			std::shared_ptr<rnds::Font> r;
			if (f != fontFiles.end()) r = rnds::Font::load(f->second);
			if (!r && name != defaultFont) { err("font \"" + name + "\" can't be loaded (" + (f != fontFiles.end() ? f->second : "not in fonts") + ")"); r = font(defaultFont); }
			if (!r && name != "pixel") r = font("pixel");
			fonts[name] = r;
			return r;
		}

		static bool readsTitle(const std::string& n) { return n == "game.title" || n == "item.title" || n == "sys.resumeTitle" || n == "item.resumeTitle"; }
		// text's own size (layout px): the widest line and the lines' height
		struct TextLayout { std::vector<rnds::TextLine> lines; float w = 0, h = 0, lineH = 0, asc = 0; rnds::TextStyle st; };
		TextLayout layoutText(const Ctx& c, float k, float boxW)
		{
			TextLayout L;
			// a text with a game's title in it is drawn as it is (not through the menu's language, whose "Keep %s" turned
			// the game Keep Calm into Säilytä Calm)
			const Prop* tp = find(c, K("text"));
			rnds::Verbatim named(tp && tp->reads(readsTitle));
			std::string t = str(c, K("text"));
			L.st.font = font(str(c, K("font"), defaultFont));
			if (!L.st.font) return L;
			L.st.size = floatIn(num(c, K("size"), 16) * k, 0, 1024);
			L.st.letterSpacing = floatIn(num(c, K("spacing"), 0) * k, -1024, 1024);
			L.st.upper = flag(c, K("upper"));
			L.asc = L.st.font->ascent(L.st.size);
			L.lineH = has(c, K("lineHeight")) ? floatIn(num(c, K("lineHeight"), 0) * k, 0, 4096) : L.st.font->normalLineHeight(L.st.size);
			if (t.empty()) { L.h = 0; return L; }
			std::u32string u = rnds::utf8to32(t);
			int maxLines = intIn(num(c, K("maxLines"), flag(c, K("wrap")) ? 0 : 1), 0, 4096);
			const int boxPx = intIn(boxW, 0, 1 << 20);
			// lines the text itself breaks, each wrapped or cut to the box
			std::vector<std::u32string> paras;
			std::u32string cur;
			for (char32_t ch : u) { if (ch == U'\n') { paras.push_back(cur); cur.clear(); } else cur += ch; }
			paras.push_back(cur);
			for (auto& p : paras)
			{
				if (maxLines > 0 && (int)L.lines.size() >= maxLines) break;
				if (boxW > 0 && (flag(c, K("wrap")) || maxLines != 1))
				{
					int left = maxLines > 0 ? maxLines - (int)L.lines.size() : 0;
					for (auto& l : rnds::layoutWrap(p, L.st, boxPx, left)) L.lines.push_back(l);
				}
				else if (boxW > 0 && flag(c, K("ellipsis"), true)) L.lines.push_back(rnds::layoutEllipsis(p, L.st, boxPx));
				else L.lines.push_back(rnds::layoutLine(p, L.st));
			}
			for (auto& l : L.lines) L.w = std::max(L.w, l.width);
			L.h = L.lines.size() * L.lineH;
			return L;
		}

		void drawLine(const rnds::TextLine& l, const rnds::TextStyle& st, float asc, float x, float y, const rnds::Color& col)
		{
			if (l.text.empty()) return;
			// the cache's key (printf'd numbers) worked out once for the same values as they are (bytes)
			struct Raw { const void* font; float size, spacing, width; bool upper; } raw;
			memset(&raw, 0, sizeof raw);
			raw.font = st.font.get(); raw.size = st.size; raw.spacing = st.letterSpacing; raw.width = l.width; raw.upper = st.upper;
			std::string rawKey((const char*)&raw, sizeof raw);
			rawKey.append((const char*)l.text.data(), l.text.size() * sizeof(char32_t));
			auto known = textKeys.find(rawKey);
			if (known == textKeys.end())
			{
				std::string k = std::to_string((uintptr_t)st.font.get()) + "|" + std::to_string(st.size) + "|" + std::to_string(st.letterSpacing) +
					(st.upper ? "U|" : "|") + std::to_string(l.width) + "|";
				for (char32_t ch : l.text) { k += (char)(ch & 0xff); if (ch > 0xff) { k += (char)(ch >> 8); k += (char)(ch >> 16); } }
				if (textKeys.size() >= 4096) textKeys.clear();
				known = textKeys.emplace(std::move(rawKey), std::move(k)).first;
			}
			const std::string& key = known->second;
			auto it = texts.find(key);
			if (it == texts.end())
			{
				// the line drawn at device size: layout px times s, at the size already scaled
				rnds::TextBitmap tb = rnds::renderLine(l, st, s, asc);
				TextTex tt;
				if (!tb.bmp.empty()) tt.tex = m->be->upload(tb.bmp, true);
				tt.padX = tb.padX; tt.padY = tb.padY; tt.w = l.width;
				if (texts.size() > 800) evictOldest(texts, 600);
				it = texts.emplace(key, tt).first;
			}
			it->second.used = ++useTick;
			const TextTex& tt = it->second;
			if (tt.tex) m->be->draw(tt.tex, std::floor(x * s) - tt.padX, std::floor(y * s) - tt.padY, (float)tt.tex->w, (float)tt.tex->h, col);
		}

		// a rounded box's pixels: fill (a colour or a gradient), border, and a soft shadow, by its signed distance
		rnds::TexPtr shape(int w, int h, const float rad[4], uint32_t fill, const std::vector<std::pair<float, uint32_t>>& stops, float angle,
			float border, uint32_t borderColor, float blur, float spread, uint32_t shadowColor, int& padOut)
		{
			int pad = shadowColor >> 24 ? intIn(std::ceil(blur + std::max(0.0f, spread)), 0, 4096) + 1 : 0;
			struct Raw { int w, h; float rad[4]; uint32_t fill; float angle, border; uint32_t borderColor; float blur, spread; uint32_t shadowColor; } raw;
			memset(&raw, 0, sizeof raw);
			raw.w = w; raw.h = h; memcpy(raw.rad, rad, sizeof raw.rad); raw.fill = fill; raw.angle = angle; raw.border = border;
			raw.borderColor = borderColor; raw.blur = blur; raw.spread = spread; raw.shadowColor = shadowColor;
			std::string rawKey((const char*)&raw, sizeof raw);
			for (auto& st : stops) { rawKey.append((const char*)&st.first, sizeof st.first); rawKey.append((const char*)&st.second, sizeof st.second); }
			auto known = shapeKeys.find(rawKey);
			if (known == shapeKeys.end())
			{
				char kb[256];
				snprintf(kb, sizeof kb, "%d|%d|%g,%g,%g,%g|%08x|%g|%g|%08x|%g|%g|%08x", w, h, rad[0], rad[1], rad[2], rad[3], fill, angle, border, borderColor, blur, spread, shadowColor);
				std::string k = kb;
				for (auto& st : stops) { snprintf(kb, sizeof kb, "|%g:%08x", st.first, st.second); k += kb; }
				if (shapeKeys.size() >= 4096) shapeKeys.clear();
				known = shapeKeys.emplace(std::move(rawKey), std::move(k)).first;
			}
			const std::string& key = known->second;
			padOut = pad;
			auto it = shapes.find(key);
			if (it != shapes.end()) { it->second.used = ++useTick; return it->second.tex; }
			rnds::Bitmap b;
			b.w = w + 2 * pad; b.h = h + 2 * pad;
			if (b.w <= 0 || b.h <= 0 || (size_t)b.w * b.h > 4096u * 4096u) return nullptr;
			b.px.assign((size_t)b.w * b.h * 4, 0);
			float hw = w / 2.0f, hh = h / 2.0f;
			float maxR = std::min(hw, hh);
			// the gradient's direction (CSS: 180deg runs top to bottom)
			float ar = (angle - 90) * 3.14159265f / 180, dx = std::cos(ar), dy = std::sin(ar);
			float span = std::fabs(w * dx) + std::fabs(h * dy);
			auto sdf = [&](float px, float py, float grow)	// px, py from the centre
			{
				float r = std::min(maxR, px < 0 ? (py < 0 ? rad[0] : rad[3]) : (py < 0 ? rad[1] : rad[2]));
				r = std::max(0.0f, r + grow);
				float qx = std::fabs(px) - (hw + grow) + r, qy = std::fabs(py) - (hh + grow) + r;
				float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
				return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
			};
			auto ch = [](uint32_t c, int sh) { return ((c >> sh) & 255) / 255.0f; };
			// inside, where the fill covers all of a pixel with no border on it, the pixel depends on the fill's
			// colour alone when the fill is solid (whatever the shadow under it: the shadow isn't worked out there) or
			// there is no shadow: with a plain fill it is the same one each time (made once), with a gradient the
			// same as the last one when its colour is
			bool solidFill = stops.empty() ? (fill >> 24) == 255 : std::all_of(stops.begin(), stops.end(), [](const std::pair<float, uint32_t>& st) { return (st.second >> 24) == 255; });
			bool borderOn = border > 0 && borderColor >> 24;
			// with no gradient, a box whose corners match side to side (top to bottom) is the same mirrored: pixel
			// centres are whole numbers and a half from its middle, exactly, so the mirrored pixel's sums are the
			// same ones and only half of it (a quarter) is worked out
			bool xSym = stops.empty() && rad[0] == rad[1] && rad[3] == rad[2], ySym = stops.empty() && rad[0] == rad[3] && rad[1] == rad[2];
			// the colours' channels (0..1) worked out once, not for every pixel (a division each)
			const float shC[4] = { ch(shadowColor, 16), ch(shadowColor, 8), ch(shadowColor, 0), ch(shadowColor, 24) };
			const float bdC[4] = { ch(borderColor, 16), ch(borderColor, 8), ch(borderColor, 0), ch(borderColor, 24) };
			// rows [ya, yb), with their own remembered colours (the same pixels whichever rows go together)
			auto rows = [&](int ya, int yb)
			{
				uint8_t inner[4];
				bool innerMade = false;
				float fillC[4] = { 0, 0, 0, 0 };
				uint32_t fillFor = 0;	// (no colour has its alpha 0 here)
				// a gradient's colour by where the pixel is along it (the last one: along a row it's mostly the same), and
				// a covered pixel by its colour (the last one)
				float lastT = std::nanf("");
				uint32_t lastFc = 0, lastCoveredFc = 0;
				uint8_t lastCovered[4];
				bool coveredMade = false;
				size_t lastK = 0;
				float lastF = 0;
				uint32_t lastMixed = 0;
				auto gradient = [&](float px, float py)
				{
					float t = span > 0 ? ((px * dx + py * dy) / span + 0.5f) : 0;
					if (t == lastT) return lastFc;
					// the colour between the last two stops it is past (the ones before that were worked out and replaced)
					size_t k = 0;
					while (k + 1 < stops.size() && !(t <= stops[k].first)) k++;
					uint32_t fc = stops.front().second;
					if (k > 0)
					{
						float t0 = stops[k - 1].first, t1 = stops[k].first;
						float f = t1 > t0 ? std::min(1.0f, (t - t0) / (t1 - t0)) : 1;
						if (k == lastK && f == lastF) fc = lastMixed;
						else
						{
							uint32_t c0 = stops[k - 1].second, c1 = stops[k].second;
							auto lp = [&](int sh) { return (uint32_t)roundHalfUp(((c0 >> sh) & 255) + ((float)((c1 >> sh) & 255) - ((c0 >> sh) & 255)) * f) << sh; };
							fc = lp(24) | lp(16) | lp(8) | lp(0);
							lastK = k; lastF = f; lastMixed = fc;
						}
					}
					lastT = t; lastFc = fc;
					return fc;
				};
				for (int y = ya; y < yb; y++)
				{
					int xEnd = xSym ? (b.w + 1) / 2 : b.w;
					for (int x = 0; x < xEnd; x++)
					{
						float px = x - pad + 0.5f - hw, py = y - pad + 0.5f - hh;
						float d = sdf(px, py, 0);
						bool covered = (solidFill || !pad) && std::min(1.0f, std::max(0.0f, 0.5f - d)) == 1.0f && !(borderOn && std::min(1.0f, std::max(0.0f, 0.5f + d + border)) > 0);
						if (covered && innerMade && stops.empty()) { memcpy(&b.px[((size_t)y * b.w + x) * 4], inner, 4); continue; }
						uint32_t gfc = stops.empty() || !(0.5f - d > 0) ? 0 : gradient(px, py);
						if (covered && !stops.empty() && coveredMade && gfc == lastCoveredFc) { memcpy(&b.px[((size_t)y * b.w + x) * 4], lastCovered, 4); continue; }
						float r = 0, g = 0, bl = 0, a = 0;	// premultiplied while it's built
						auto over = [&](float cr, float cg, float cb, float ca)
						{
							r = cr * ca + r * (1 - ca); g = cg * ca + g * (1 - ca); bl = cb * ca + bl * (1 - ca); a = ca + a * (1 - ca);
						};
						if (pad && !covered)
						{
							float ds = sdf(px, py, spread);
							float sa = blur > 0 ? 1 - std::min(1.0f, std::max(0.0f, (ds + blur) / (2 * blur))) : std::min(1.0f, std::max(0.0f, 0.5f - ds));
							sa = sa * sa * (3 - 2 * sa);
							if (sa > 0) over(shC[0], shC[1], shC[2], sa * shC[3]);
						}
						float cov = std::min(1.0f, std::max(0.0f, 0.5f - d));
						if (cov > 0)
						{
							uint32_t fc = fill;
							if (!stops.empty()) fc = gfc;
							if (fc >> 24)
							{
								if (fc != fillFor) { fillFor = fc; fillC[0] = ch(fc, 16); fillC[1] = ch(fc, 8); fillC[2] = ch(fc, 0); fillC[3] = ch(fc, 24); }
								over(fillC[0], fillC[1], fillC[2], cov * fillC[3]);
							}
							if (border > 0 && borderColor >> 24)
							{
								float bc = cov * std::min(1.0f, std::max(0.0f, 0.5f + d + border));
								if (bc > 0) over(bdC[0], bdC[1], bdC[2], bc * bdC[3]);
							}
						}
						uint8_t* o = &b.px[((size_t)y * b.w + x) * 4];
						if (a == 1.0f) { o[0] = (uint8_t)roundHalfUp(r * 255); o[1] = (uint8_t)roundHalfUp(g * 255); o[2] = (uint8_t)roundHalfUp(bl * 255); }	// (x / 1 is x)
						else if (a > 0) { o[0] = (uint8_t)roundHalfUp(r / a * 255); o[1] = (uint8_t)roundHalfUp(g / a * 255); o[2] = (uint8_t)roundHalfUp(bl / a * 255); }
						o[3] = (uint8_t)roundHalfUp(a * 255);
						if (covered && !innerMade) { memcpy(inner, o, 4); innerMade = true; }
						if (covered && !stops.empty()) { memcpy(lastCovered, o, 4); lastCoveredFc = gfc; coveredMade = true; }
					}
					for (int x = xEnd; x < b.w; x++) memcpy(&b.px[((size_t)y * b.w + x) * 4], &b.px[((size_t)y * b.w + (b.w - 1 - x)) * 4], 4);
				}
			};
			// a big one's rows shared out among the cores, the mirrored half after
			int yEnd = ySym ? (b.h + 1) / 2 : b.h;
			int parts = (size_t)b.w * yEnd >= 16384 ? std::min(16, std::max(1, yEnd / 8)) : 1;
			if (parts > 1) Pool::get().run(parts, [&](int i) { rows(yEnd * i / parts, yEnd * (i + 1) / parts); });
			else rows(0, yEnd);
			for (int y = yEnd; y < b.h; y++) memcpy(&b.px[(size_t)y * b.w * 4], &b.px[(size_t)(b.h - 1 - y) * b.w * 4], (size_t)b.w * 4);
			if (shadowColor == 0xffffffffu && !(fill >> 24) && stops.empty() && !(border > 0 && borderColor >> 24))
			{
				// a white glow drawn in its colour: kept as coverage (one byte a pixel, blended as text is)
				rnds::Bitmap a8;
				a8.w = b.w; a8.h = b.h; a8.alpha = true;
				a8.px.resize((size_t)b.w * b.h);
				for (size_t i = 0; i < a8.px.size(); i++) a8.px[i] = b.px[i * 4 + 3];
				b = std::move(a8);
			}
			rnds::TexPtr t = m->be->upload(b, false);
			// at most 400, and 32 screens' worth (100 MB at the Plus' 1024x768, 39 MB at 640x480: Nebula's home row
			// keeps ~90 MB at the Plus' size, a gradient and a glow for each system; with less, moving along it made
			// them again all the time). Dropped when a game starts (trim)
			ShapeTex st{ t, ++useTick, (size_t)b.w * b.h * (b.alpha ? 1 : 4) };
			const size_t budget = (size_t)(32.0 * W * s * H * s * 4);
			if (shapes.size() >= 400 || shapeBytes + st.bytes > budget) evictOldest(shapes, shapes.size() * 3 / 4, &shapeBytes);
			while (!shapes.empty() && shapeBytes + st.bytes > budget) evictOldest(shapes, shapes.size() - 1, &shapeBytes);
			shapes[key] = st;
			shapeBytes += st.bytes;
			return t;
		}

		void drawRect(const Ctx& c, float x, float y, float w, float h, const Frame& f)
		{
			float k = f.k;
			uint32_t fill = 0;
			bool hasFill = color(c, K("fill"), fill) || color(c, K("color"), fill);
			std::vector<std::pair<float, uint32_t>> stops;
			for (int i = 0; i < 16; i++)
			{
				// (the keys made once)
				static const std::vector<std::string> stopNames = [] { std::vector<std::string> v; for (int j = 0; j < 16; j++) v.push_back("gradient.stops." + std::to_string(j)); return v; }();
				static const std::vector<std::string> shortNames = [] { std::vector<std::string> v; for (int j = 0; j < 16; j++) v.push_back("gradient." + std::to_string(j)); return v; }();
				static const std::vector<Key> stopKeys(stopNames.begin(), stopNames.end()), shortKeys(shortNames.begin(), shortNames.end());
				const Key* key = &stopKeys[i];
				if (!has(c, *key)) { key = &shortKeys[i]; if (!has(c, *key)) break; }
				std::string t = str(c, *key);
				// "#rrggbb" or "#rrggbb 40%"
				size_t sp = t.find(' ');
				uint32_t col = 0;
				if (!parseColorText(sp == std::string::npos ? t : t.substr(0, sp), col)) continue;
				float at = sp == std::string::npos ? -1 : atof(t.c_str() + sp + 1) / 100.0f;
				stops.emplace_back(at, col);
			}
			if (!stops.empty())
			{
				for (size_t i = 0; i < stops.size(); i++) if (stops[i].first < 0) stops[i].first = stops.size() == 1 ? 0 : (float)i / (stops.size() - 1);
				if (stops.size() == 1) { fill = stops[0].second; hasFill = true; stops.clear(); }
			}
			float angle = (float)num(c, K("gradient.angle"), 180);
			float rad[4];
			double r0 = num(c, K("radius"), 0, std::min(w, h));
			static const Key radKeys[4] = { Key("radius.0"), Key("radius.1"), Key("radius.2"), Key("radius.3") };
			for (int i = 0; i < 4; i++) rad[i] = (float)(has(c, radKeys[i]) ? num(c, radKeys[i], 0) : r0) * k * s;
			float border = (float)num(c, K("border"), 0) * k * s;
			if (has(c, K("border.width"))) border = (float)num(c, K("border.width"), 0) * k * s;
			uint32_t bc = 0;
			if (!color(c, K("borderColor"), bc)) color(c, K("border.color"), bc);
			uint32_t shc = 0;
			color(c, K("shadow.color"), shc);
			float blur = floatIn(num(c, K("shadow.blur"), 0) * k * s, 0, 4096), spread = floatIn(num(c, K("shadow.spread"), 0) * k * s, -4096, 4096);
			float sx = (float)num(c, K("shadow.x"), 0) * k * s, sy = (float)num(c, K("shadow.y"), 0) * k * s;
			if (!hasFill && stops.empty() && !(border > 0 && bc >> 24) && !(shc >> 24)) return;
			float dx = x * s, dy = y * s, dw = w * s, dh = h * s;
			bool plain = stops.empty() && !(border > 0 && bc >> 24) && !(shc >> 24) && rad[0] <= 0 && rad[1] <= 0 && rad[2] <= 0 && rad[3] <= 0;
			if (plain) { m->be->fill(std::round(dx), std::round(dy), std::round(dx + dw) - std::round(dx), std::round(dy + dh) - std::round(dy), colorFrom(fill, f.opacity)); return; }
			int iw = pxOf(dw), ih = pxOf(dh);
			if (iw <= 0 || ih <= 0) return;
			rnds::Color tint(1, 1, 1, f.opacity);
			if (shc >> 24 && (sx != 0 || sy != 0))
			{
				// the shadow offset: drawn on its own, under the box
				int pad;
				float zero[4] = { rad[0], rad[1], rad[2], rad[3] };
				// (made in white and drawn in its colour: one picture for every colour it takes, as Nebula's glow
				// takes the selected system's)
				rnds::TexPtr st = shape(iw, ih, zero, 0, {}, 0, 0, 0, blur, spread, 0xffffffffu, pad);
				if (st) m->be->draw(st, std::round(dx + sx) - pad, std::round(dy + sy) - pad, (float)st->w, (float)st->h, colorFrom(shc, f.opacity));
				shc = 0;
			}
			int pad;
			if (!hasFill && stops.empty() && !(border > 0 && bc >> 24) && shc >> 24)
			{
				// a shadow alone (a glow): in white, drawn in its colour, as above
				rnds::TexPtr t = shape(iw, ih, rad, 0, stops, angle, 0, 0, blur, spread, 0xffffffffu, pad);
				if (t) m->be->draw(t, std::round(dx) - pad, std::round(dy) - pad, (float)t->w, (float)t->h, colorFrom(shc, f.opacity));
				return;
			}
			rnds::TexPtr t = shape(iw, ih, rad, hasFill ? fill : 0, stops, angle, border, bc, blur, spread, shc, pad);
			if (t) m->be->draw(t, std::round(dx) - pad, std::round(dy) - pad, (float)t->w, (float)t->h, tint);
		}

		void drawText(const Ctx& c, float x, float y, float w, float h, const Frame& f, const TextLayout& L)
		{
			if (L.lines.empty() || !L.st.font) return;
			uint32_t col = 0xffffffff;
			color(c, K("color"), col);
			std::string align = str(c, K("align"), "left"), valign = str(c, K("valign"), "top");
			float top = y;
			if (h > 0 && valign == "middle") top = y + (h - L.h) / 2;
			else if (h > 0 && valign == "bottom") top = y + h - L.h;
			uint32_t shc = 0;
			bool shadow = color(c, K("shadow.color"), shc) && shc >> 24;
			float sx = (float)num(c, K("shadow.x"), 1) * f.k, sy = (float)num(c, K("shadow.y"), 1) * f.k;
			uint32_t olc = 0;
			bool outline = color(c, K("outline.color"), olc) && olc >> 24;
			float ow = (float)num(c, K("outline.width"), 1) * f.k;
			for (size_t i = 0; i < L.lines.size(); i++)
			{
				const rnds::TextLine& l = L.lines[i];
				float lx = x;
				if (w > 0 && align == "center") lx = x + (w - l.width) / 2;
				else if (w > 0 && align == "right") lx = x + w - l.width;
				float ly = top + i * L.lineH + (L.lineH - L.st.font->normalLineHeight(L.st.size)) / 2;
				if (outline)
					for (int k = 0; k < 8; k++)
					{
						static const int ox[8] = { -1, 0, 1, -1, 1, -1, 0, 1 }, oy[8] = { -1, -1, -1, 0, 0, 1, 1, 1 };
						drawLine(l, L.st, L.asc, lx + ox[k] * ow, ly + oy[k] * ow, colorFrom(olc, f.opacity));
					}
				if (shadow) drawLine(l, L.st, L.asc, lx + sx, ly + sy, colorFrom(shc, f.opacity));
				drawLine(l, L.st, L.asc, lx, ly, colorFrom(col, f.opacity));
			}
		}

		std::string imageSrc(const Ctx& c, const Key& k)
		{
			std::string v = str(c, k);
			if (v.empty() || v.compare(0, 8, "romicon:") == 0 || v[0] == '/') return v;
			// the theme's own files are next to it; a hook's path (relative only in a test run) is the host's
			std::string t = file(v);
			return std::ifstream(t) ? t : v;
		}

		void drawImage(const Ctx& c, float x, float y, float w, float h, const Frame& f)
		{
			std::string src = imageSrc(c, K("src"));
			if ((src.empty() || failed.count(src)) && has(c, K("fallback"))) src = imageSrc(c, K("fallback"));
			if (src.empty() || failed.count(src)) { drawPlaceholder(c, x, y, w, h, f); return; }
			std::string fit = str(c, K("fit"), "cover"), crop = str(c, K("crop"));
			int iw = pxOf(w * s), ih = pxOf(h * s);
			if (iw <= 0 || ih <= 0 || (size_t)iw * ih > 4096u * 4096u) return;	// (a picture bigger than that: as shape() refuses a box)
			float radius = (float)num(c, K("radius"), 0, std::min(w, h)) * f.k * s;
			char kb[64];
			snprintf(kb, sizeof kb, "|%d|%d|%g", iw, ih, radius);
			std::string key = src + "|" + fit + "|" + crop + kb;
			uint32_t tc = 0xffffffff;
			color(c, K("tint"), tc);
			rnds::Color tint = colorFrom(tc, f.opacity);
			auto it = images.find(key);
			if (it == images.end())
			{
				// another size of the same picture meanwhile, scaled (an element growing), else the placeholder
				auto lt = latest.find(src);
				if (lt != latest.end()) it = images.find(lt->second);
				std::lock_guard<std::mutex> l(m->jm);
				if (!pending.count(key) && !pendingSrc.count(src))
				{
					pending.insert(key);
					pendingSrc.insert(src);
					jobs.push_back(Job{ key, src, fit, crop, iw, ih, radius });
					while (jobs.size() > 32) { pending.erase(jobs.front().key); pendingSrc.erase(jobs.front().src); jobs.pop_front(); }
					if (m->mQueued) m->mQueued();
				}
				if (it == images.end()) { drawPlaceholder(c, x, y, w, h, f); return; }
				ImgTex& im = it->second;
				im.used = ++useTick;
				if (!im.tex) return;
				float kx = iw / std::max(1.0f, im.w + 2 * im.ox), ky = ih / std::max(1.0f, im.h + 2 * im.oy);
				m->be->draw(im.tex, std::round(x * s) + im.ox * kx, std::round(y * s) + im.oy * ky, im.w * kx, im.h * ky, tint);
				return;
			}
			ImgTex& im = it->second;
			im.used = ++useTick;
			if (!im.tex) return;
			m->be->draw(im.tex, std::round(x * s) + im.ox, std::round(y * s) + im.oy, im.w, im.h, tint);
			drawGlint(c, std::round(x * s) + im.ox, std::round(y * s) + im.oy, im.w, im.h, f);
		}
		// an image's "glint" (0..1, the "glint" hook): a slanted band of "glintColor" crossing the picture as drawn
		void drawGlint(const Ctx& c, float px, float py, float pw, float ph, const Frame& f)
		{
			if (!has(c, K("glint"))) return;
			double g = num(c, K("glint"), -1);
			if (g < 0 || g >= 1 || pw < 1 || ph < 1) return;
			int dh = (int)std::lround(ph);
			if (!glints.count(dh) && glints.size() >= 8) glints.clear();	// (another few heights: the old ones go)
			rnds::TexPtr& t = glints[dh];
			if (!t)
			{
				int band = (int)std::lround(22 * s), slant = (int)std::lround(dh * 0.45f);
				rnds::Bitmap b;
				b.w = band + slant; b.h = dh; b.alpha = true;
				b.px.assign((size_t)b.w * b.h, 0);
				for (int y = 0; y < dh; y++)
				{
					int x0 = slant - (int)std::lround((float)y * slant / std::max(1, dh));
					for (int x = x0; x < x0 + band && x < b.w; x++) b.px[(size_t)y * b.w + x] = (x - x0) < band / 3 ? 150 : 255;
				}
				t = m->be->upload(b, true);
			}
			if (!t) return;
			uint32_t gc = 0x48ffffff;
			color(c, K("glintColor"), gc);
			float gw = (float)t->w, gx = px - gw + (pw + gw) * (float)g;
			m->be->pushClip(px, py, pw, ph);
			m->be->draw(t, std::round(gx), py, gw, (float)t->h, colorFrom(gc, f.opacity));
			m->be->popClip();
		}
		void drawPlaceholder(const Ctx& c, float x, float y, float w, float h, const Frame& f)
		{
			uint32_t pc;
			if (color(c, K("placeholder"), pc) && pc >> 24) m->be->fill(std::round(x * s), std::round(y * s), std::round(w * s), std::round(h * s), colorFrom(pc, f.opacity));
		}

		// an element's box in its parent (layout px, before the frame's scale): x, y, w, h
		struct Box { float x, y, w, h; };
		Box boxOf(const Ctx& c, float pw, float ph, float natW, float natH)
		{
			float w = (float)num(c, K("w"), -1, pw), h = (float)num(c, K("h"), -1, ph);
			bool hasX = has(c, K("x")), hasR = has(c, K("right")), hasY = has(c, K("y")), hasB = has(c, K("bottom"));
			float x = (float)num(c, K("x"), 0, pw), y = (float)num(c, K("y"), 0, ph);
			if (w < 0 && hasX && hasR) w = pw - x - (float)num(c, K("right"), 0, pw);
			if (h < 0 && hasY && hasB) h = ph - y - (float)num(c, K("bottom"), 0, ph);
			if (w < 0) w = natW >= 0 ? natW : (c.n->type == "text" || c.n->type == "image" ? 0 : pw);
			if (h < 0) h = natH >= 0 ? natH : (c.n->type == "text" || c.n->type == "image" ? 0 : ph);
			if (!hasX && hasR) x = pw - (float)num(c, K("right"), 0, pw) - w;
			if (!hasY && hasB) y = ph - (float)num(c, K("bottom"), 0, ph) - h;
			// the anchor: where on the element its x, y are ("center", "bottom", "top right", or ax, ay 0..1)
			float ax = 0, ay = 0;
			std::string an = str(c, K("anchor"));
			if (!an.empty())
			{
				if (an.find("center") != std::string::npos || an.find("middle") != std::string::npos) { ax = 0.5f; ay = 0.5f; }
				if (an.find("left") != std::string::npos) ax = 0;
				if (an.find("right") != std::string::npos) ax = 1;
				if (an.find("top") != std::string::npos) ay = 0;
				if (an.find("bottom") != std::string::npos) ay = 1;
				if (an == "top" || an == "bottom") ax = 0.5f;
				if (an == "left" || an == "right") ay = 0.5f;
			}
			ax = (float)num(c, K("ax"), ax); ay = (float)num(c, K("ay"), ay);
			// "scale": the element grown or shrunk about its anchor point
			float sc = (float)num(c, K("scale"), 1);
			x -= ax * w * sc; y -= ay * h * sc;
			return { x, y, w * sc, h * sc };
		}

		// a group's children placed one after another ("layout": "row" or "column"): their positions along it
		struct Placed { float dx = 0, dy = 0; bool set = false; };

		// the natural size of an element (text: its lines; groups laid out in a row or column: the sum)
		void natural(const Ctx& c0, float pw, float ph, float k, float& nw, float& nh)
		{
			nw = -1; nh = -1;
			// a component's parameters are in the scope its size is worked out in, as in its drawing
			Scope inner;
			Ctx c = c0;
			if (!c0.n->with.empty())
			{
				inner.parent = c0.sc;
				for (auto& w : c0.n->with) inner.set(w.first, w.second.eval(*c0.sc));
				c.sc = &inner;
			}
			if (c.n->type == "text")
			{
				float bw = (float)num(c, K("w"), 0, pw);
				TextLayout L = layoutText(c, k, bw * k);
				nw = bw > 0 ? bw : L.w / k; nh = L.h / k;
				return;
			}
			// a row or a column: its children's sizes, the gaps and the padding (a pill as wide as its text)
			std::string lay = str(c, K("layout"));
			if (c.n->type != "group" || (lay != "row" && lay != "column")) return;
			bool row = lay == "row";
			float gap = (float)num(c, K("gap"), 0), pad = (float)num(c, K("padding"), 0), along = 0, across = 0;
			int kids = 0;
			for (auto& ch : c.n->children)
			{
				Ctx cc = ctx(ch.get(), c.sc, noKey());
				if ((has(cc, K("visible")) && !flag(cc, K("visible"))) || (has(cc, K("if")) && !flag(cc, K("if")))) continue;
				float kw, kh;
				natural(cc, pw, ph, k, kw, kh);
				kw = (float)num(cc, K("w"), kw >= 0 ? kw : 0, pw); kh = (float)num(cc, K("h"), kh >= 0 ? kh : 0, ph);
				along += row ? kw : kh;
				across = std::max(across, row ? kh : kw);
				kids++;
			}
			along += gap * std::max(0, kids - 1) + 2 * pad;
			across += 2 * pad;
			nw = row ? along : across;
			nh = row ? across : along;
		}

		void renderNode(const Node* n, const Scope& sc, const Frame& f, float pw, float ph, const std::string& key)
		{
			Ctx c = ctx(n, &sc, key);
			if (has(c, K("visible")) && !flag(c, K("visible"))) return;
			if (has(c, K("if")) && !flag(c, K("if"))) return;
			float opacity = f.opacity * (float)std::min(1.0, std::max(0.0, num(c, K("opacity"), 1)));
			if (opacity <= 0.002f) return;
			// the scope of the children: a component's parameters
			Scope inner;
			inner.parent = &sc;
			for (auto& w : n->with) inner.set(w.first, w.second.eval(sc));
			const Scope& csc = n->with.empty() ? sc : inner;
			if (!n->with.empty()) c.sc = &csc;
			float nw = -1, nh = -1;
			TextLayout L;
			if (n->type == "text")
			{
				float bw = (float)num(c, K("w"), 0, pw);
				float sc0 = (float)num(c, K("scale"), 1);
				L = layoutText(c, f.k * sc0, bw * f.k * sc0);
				nw = L.w / (f.k * sc0); nh = L.h / (f.k * sc0);
				if (bw > 0) nw = bw;
			}
			else if (n->type == "group" && (!has(c, K("w")) || !has(c, K("h")))) natural(c, pw, ph, f.k, nw, nh);
			Box b = boxOf(c, pw, ph, nw, nh);
			float ax0 = f.x + b.x * f.k, ay0 = f.y + b.y * f.k, aw = b.w * f.k, ah = b.h * f.k;	// absolute layout px
			if (has(c, K("onTap")) || has(c, K("tap")))
				hits.push_back(Hit{ f.screen, ax0 * s, ay0 * s, (ax0 + aw) * s, (ay0 + ah) * s, "", -1, str(c, has(c, K("onTap")) ? "onTap" : "tap") });
			// its scale to 1/100: boxes and texts are drawn anew for every size they are seen at, and a scale that
			// moves all the time (Noir's pulsing cards) made new ones each frame; to the hundredth, a pulse goes
			// through a few sizes that stay cached (a step is ~1 px on a 100 px box)
			double scl = num(c, K("scale"), 1);
			if (scl != 1) scl = std::round(scl * 100) / 100;
			Frame cf{ ax0, ay0, f.k * (float)scl, opacity, f.screen };
			if (n->type == "rect") drawRect(c, ax0, ay0, aw, ah, cf);
			else if (n->type == "text")
			{
				// scaled text is laid out at its scaled size (sharp, not a stretched bitmap)
				drawText(c, ax0, ay0, has(c, K("w")) ? aw : 0, has(c, K("h")) ? ah : 0, cf, L);
			}
			else if (n->type == "image") drawImage(c, ax0, ay0, aw, ah, cf);
			else if (n->type == "group")
			{
				// a group can paint a box behind its children too
				if (has(c, K("fill")) || has(c, K("gradient.stops.0")) || has(c, K("gradient.0")) || has(c, K("border")) || has(c, K("border.width")) || has(c, K("shadow.color"))) drawRect(c, ax0, ay0, aw, ah, cf);
			}
			bool clip = flag(c, K("clip"));
			if (clip) m->be->pushClip(std::round(ax0 * s), std::round(ay0 * s), std::round(aw * s), std::round(ah * s));
			if (n->type == "list") renderList(c, csc, cf, b.w, b.h, key);
			else if (!n->children.empty())
			{
				std::string lay = str(c, K("layout"));
				if (lay == "row" || lay == "column") renderFlow(c, csc, cf, b.w, b.h, key, lay == "row");
				else for (size_t i = 0; i < n->children.size(); i++) renderNode(n->children[i].get(), csc, cf, b.w, b.h, key + "/" + std::to_string(i));
			}
			if (clip) m->be->popClip();
		}

		// children one after another: each one's size from its own w/h (or its text), gap between, justify along and
		// align across the group
		void renderFlow(const Ctx& c, const Scope& sc, const Frame& f, float w, float h, const std::string& key, bool row)
		{
			float gap = (float)num(c, K("gap"), 0), pad = (float)num(c, K("padding"), 0);
			std::string justify = str(c, K("justify"), "start"), align = str(c, K("align"), "start");
			struct Kid { const Node* n; float w, h; };
			std::vector<Kid> kids;
			float total = 0;
			for (auto& ch : c.n->children)
			{
				Ctx cc = ctx(ch.get(), &sc, noKey());
				if ((has(cc, K("visible")) && !flag(cc, K("visible"))) || (has(cc, K("if")) && !flag(cc, K("if")))) continue;
				float nw, nh;
				natural(cc, w, h, f.k, nw, nh);
				float kw = (float)num(cc, K("w"), nw >= 0 ? nw : 0, w), kh = (float)num(cc, K("h"), nh >= 0 ? nh : 0, h);
				kids.push_back({ ch.get(), kw, kh });
				total += row ? kw : kh;
			}
			if (kids.empty()) return;
			total += gap * (kids.size() - 1);
			float avail = (row ? w : h) - 2 * pad, at = pad, extra = 0;
			if (justify == "center") at = pad + (avail - total) / 2;
			else if (justify == "end") at = pad + avail - total;
			else if (justify == "between" && kids.size() > 1) extra = (avail - total) / (kids.size() - 1);
			for (size_t i = 0; i < kids.size(); i++)
			{
				const Kid& k = kids[i];
				float cross = row ? h - 2 * pad - k.h : w - 2 * pad - k.w, off = pad;
				if (align == "center") off = pad + cross / 2;
				else if (align == "end") off = pad + cross;
				Frame kf = f;
				kf.x = f.x + (row ? at : off) * f.k;
				kf.y = f.y + (row ? off : at) * f.k;
				renderNode(k.n, sc, kf, k.w, k.h, key + "/" + std::to_string(i));
				at += (row ? k.w : k.h) + gap + extra;
			}
		}

		void renderList(const Ctx& c, const Scope& sc, const Frame& f, float w, float h, const std::string& key)
		{
			const Node* tpl = c.n->item.get();
			if (!tpl) { if (c.n->children.empty()) return; tpl = c.n->children[0].get(); }
			std::string source = str(c, K("source"), "systems");
			int n = 0, cur = -1;
			std::vector<std::pair<std::string, std::string>> hl;
			if (source == "systems") { n = (int)systems.size(); cur = m->mSys; }
			else if (source == "games") { n = (int)games.size(); cur = m->mView == rnds::UI::HOME ? -1 : m->mGame; }
			else if (source == "hints") { hl = hintsNow(); n = (int)hl.size(); }
			else if (source == "range") n = intIn(num(c, K("count"), 0), 0, 4096);
			else { err("list source \"" + source + "\": systems, games, hints or range"); return; }
			std::string dirn = str(c, K("direction"), "free");
			float itemW = (float)num(c, K("itemW"), dirn == "column" ? w : 100), itemH = (float)num(c, K("itemH"), dirn == "row" ? h : 40);
			float gap = (float)num(c, K("gap"), 0);
			int cols = intIn(num(c, K("columns"), 1), 1, 1024);
			// "pages": a grid of "rows" x "columns" a page, the pages side by side ("pageW" apart: the list's width),
			// the one with the selection in view, sliding to the next as it changes
			const bool paged = dirn == "pages";
			int per = paged ? cols * intIn(num(c, K("rows"), 1), 1, 1024) : 1;
			float pageW = paged ? (float)num(c, K("pageW"), w) : 0;
			float stepX = (float)num(c, K("stepX"), itemW + gap), stepY = (float)num(c, K("stepY"), itemH + gap);
			std::string mode = str(c, K("scrollMode"), "center");
			bool loop = flag(c, K("loop")) && n > 0 && (source != "systems" || rnds::endlessHome);	// (Endless row off: two ends)
			// the list the cursor is on scrolls with its eased position; another one stands at its selection
			bool active = (source == "systems" && m->mView == rnds::UI::HOME) || (source == "games" && m->mView != rnds::UI::HOME);
			float pos0 = active ? scroll : (float)std::max(0, cur);
			// the scroll along the list (items, or rows of a grid): "center" keeps the selection in the middle,
			// "edge" scrolls only when it would leave the box, "none" doesn't
			float along = dirn == "row" ? w : h, step = dirn == "row" ? stepX : stepY;
			int lineOfCur = std::max(0, cur) / (dirn == "grid" ? cols : 1);
			float posLine = dirn == "grid" ? pos0 / cols : pos0;
			int visible = intIn(std::floor((along + gap) / std::max(1.0f, step)), 1, 1 << 20);
			float first = 0;
			if (mode == "center") first = posLine - (along - (step - gap)) / 2 / std::max(1.0f, step);
			else if (mode == "edge")
			{
				Smoothed& st = smoothed[key + ".first"];
				double target = st.set ? st.target : std::max(0, lineOfCur - visible + 1);
				// (not while a finger holds this list: it may be away from the selection until it lets go)
				if (!(dragging && drag.key == key + ".first"))
				{
					if (lineOfCur < target) target = lineOfCur;
					if (lineOfCur > target + visible - 1) target = lineOfCur - visible + 1;
				}
				double dt = st.set ? std::max(0.0, now - st.at) : 0;
				if (!st.set) { st.set = true; st.v = target; }
				st.target = target;
				st.at = now;
				st.v += (st.target - st.v) * (1 - std::exp(-dt / std::max(1.0, scrollMs)));
				if (std::fabs(st.v - st.target) < 0.002) st.v = st.target; else smoothMoving = true;
				first = (float)st.v;
			}
			int lines = dirn == "grid" ? (n + cols - 1) / cols : n;
			bool freeList = dirn == "free";
			if (active && (mode == "center" || (mode == "edge" && !loop)) && (mode == "edge" && !freeList ? lines > visible : lines > 1))
			{
				DragList dl;
				dl.screen = f.screen; dl.x0 = f.x * s; dl.y0 = f.y * s; dl.x1 = (f.x + w * f.k) * s; dl.y1 = (f.y + h * f.k) * s;
				dl.stepX = std::max(1.0f, (freeList ? itemW : stepX) * f.k * s);
				dl.stepY = std::max(1.0f, (freeList ? itemH : stepY) * f.k * s);
				dl.edge = mode == "edge" && !freeList;
				dl.loop = loop;
				dl.first = dl.edge ? first : posLine;
				dl.cols = dirn == "grid" ? cols : 1; dl.visible = visible; dl.lines = lines;
				dl.alongX = freeList || dirn == "row";
				dl.alongY = freeList || dirn != "row";
				dl.key = key + ".first";
				dragLists.push_back(dl);
			}
			// the items in view (and one more each side); a free list draws those within "range" of the scroll position
			int lo = 0, hi = n - 1;
			if (dirn == "free") { int r = intIn(num(c, K("range"), 8), 0, 4096); int cc = (int)std::lround(pos0); lo = cc - r; hi = cc + r; if (!loop) { lo = std::max(0, lo); hi = std::min(n - 1, hi); } }
			else
			{
				int l0 = intIn(std::floor(first), -(1 << 20), 1 << 20) - 1, l1 = intIn(std::ceil(first + along / std::max(1.0f, step)), -(1 << 20), 1 << 20) + 1;
				if (!loop) { l0 = std::max(0, l0); l1 = std::min(lines - 1, l1); }
				lo = dirn == "grid" ? l0 * cols : l0;
				hi = dirn == "grid" ? l1 * cols + cols - 1 : l1;
				if (!loop) hi = std::min(n - 1, hi);
			}
			float pv = 0;	// (pages: the eased page in view)
			if (paged)
			{
				Smoothed& st = smoothed[key + ".page"];
				double target = std::max(0, cur) / per;
				double dt = st.set ? std::max(0.0, now - st.at) : 0;
				if (!st.set) { st.set = true; st.v = target; }
				st.target = target;
				st.at = now;
				st.v += (st.target - st.v) * (1 - std::exp(-dt / std::max(1.0, scrollMs)));
				if (std::fabs(st.v - st.target) < 0.002) st.v = st.target; else smoothMoving = true;
				pv = (float)st.v;
				lo = std::max(0, (int)std::floor(pv) * per);
				hi = std::min(n - 1, ((int)std::ceil(pv) + 1) * per - 1);
			}
			if (n == 0) return;
			hi = std::min(hi, lo + 8192);	// (a looping list has no end of its own: at most this many are drawn)
			std::vector<int> order;
			for (int i = lo; i <= hi; i++) order.push_back(i);
			// the selected one drawn last (over its neighbours) unless the theme says otherwise
			if (flag(c, K("selectedOnTop"), true) && cur >= 0) std::stable_sort(order.begin(), order.end(), [&](int a, int b) { auto idx = [&](int v) { return ((v % n) + n) % n; }; return (idx(a) == cur) < (idx(b) == cur); });
			// an item's scope: its index, whether it's the selection, where it is from the cursor, its own fields
			auto fill = [&](Scope& is, int v, int i)
			{
				is.parent = &sc;
				float rel = (float)(v - std::max(0, cur)), pos = (float)v - pos0;
				if (loop && n > 1)
				{
					// the shortest way round
					float half = n / 2.0f;
					while (pos > half) pos -= n;
					while (pos < -half) pos += n;
					while (rel > half) rel -= n;
					while (rel < -half) rel += n;
				}
				is.vars.reserve(12);
				is.set("i", EV((double)i));
				is.set("n", EV((double)n));
				is.set("sel", EV(i == cur ? 1.0 : 0.0));
				is.set("rel", EV((double)rel));
				is.set("pos", EV((double)pos));
				is.set("first", EV(i == 0 ? 1.0 : 0.0));
				is.set("last", EV(i == n - 1 ? 1.0 : 0.0));
				if (source == "hints") { is.set("item.key", EV(hl[i].first)); is.set("item.label", EV(hl[i].second)); }
				else if (source == "systems") { const rnds::SysInfo* si = &systems[i]; int idx = i; is.resolve = [this, si, idx](const std::string& k, EV& o) { return k.compare(0, 5, "item.") == 0 && sysField(*si, idx, k.substr(5), o); }; }
				else if (source == "games") { const rnds::GameInfo* gi = &games[i]; int idx = i; is.resolve = [this, gi, idx](const std::string& k, EV& o) { return k.compare(0, 5, "item.") == 0 && gameField(*gi, idx, k.substr(5), o); }; }
			};
			// "flow": each item as wide (row) or high (column) as it is, one after another (hints of different lengths)
			std::vector<float> flowAt;
			if (flag(c, K("flow")) && (dirn == "row" || dirn == "column"))
			{
				float at = 0;
				for (int i = 0; i < n; i++)
				{
					flowAt.push_back(at);
					Scope is;
					fill(is, i, i);
					Ctx tc = ctx(tpl, &is, noKey());
					float nw, nh;
					natural(tc, itemW, itemH, f.k, nw, nh);
					at += (float)(dirn == "row" ? num(tc, K("w"), nw >= 0 ? nw : itemW, itemW) : num(tc, K("h"), nh >= 0 ? nh : itemH, itemH)) + gap;
				}
			}
			for (int v : order)
			{
				int i = ((v % n) + n) % n;
				Scope is;
				fill(is, v, i);
				std::string ik = key + "@" + std::to_string(i);
				// where the item's box goes
				float ix = 0, iy = 0;
				if (dirn == "row") ix = (v - first) * stepX;
				else if (dirn == "column") iy = (v - first) * stepY;
				else if (paged) { int pg = v / per, k = v % per; ix = (pg - pv) * pageW + (k % cols) * stepX; iy = (float)(k / cols) * stepY; }
				else if (dirn == "grid") { int row = (int)std::floor((float)v / cols); ix = (v - row * cols) * stepX; iy = (row - first) * stepY; }
				if (dirn == "row" && mode == "none") ix = v * stepX;
				if (dirn == "column" && mode == "none") iy = v * stepY;
				if (!flowAt.empty()) { if (dirn == "row") ix = flowAt[i]; else iy = flowAt[i]; }
				is.set("ix", EV((double)ix));
				is.set("iy", EV((double)iy));
				Frame itf = f;
				itf.x = f.x + ix * f.k; itf.y = f.y + iy * f.k;
				float iw = dirn == "free" ? w : itemW, ih = dirn == "free" ? h : itemH;
				size_t before = hits.size();
				renderNode(tpl, is, itf, iw, ih, ik);
				// the item can be tapped: its box (a free list's: the template's root box)
				if (source != "range" && hits.size() == before)
				{
					Ctx tc = ctx(tpl, &is, ik);
					float nw, nh;
					natural(tc, iw, ih, f.k, nw, nh);
					Box tb = boxOf(tc, iw, ih, nw, nh);
					float x0 = itf.x + tb.x * f.k, y0 = itf.y + tb.y * f.k;
					hits.push_back(Hit{ f.screen, x0 * s, y0 * s, (x0 + tb.w * f.k) * s, (y0 + tb.h * f.k) * s, source, i,
						source == "hints" ? "key:" + hl[i].first : "" });
				}
			}
		}

		std::vector<std::pair<std::string, std::string>> hintsNow()
		{
			std::string v = m->mView == rnds::UI::HOME ? "home" : "library";
			auto r = hintSets[v];
			if (extraHints)
				for (auto& h : m->src->hints(m->mView != rnds::UI::HOME, m->mSys, m->mGame))
					if (std::none_of(r.begin(), r.end(), [&](const std::pair<std::string, std::string>& e) { return e.first == h.first; })) r.push_back(h);
			return r;
		}

		const std::vector<NodePtr>* screenFor(const std::string& view, const char* side) const
		{
			for (const std::string& v : { view, std::string(view == "launch" ? "library" : "home"), std::string("home") })
			{
				auto it = screens.find(v + "." + side);
				if (it != screens.end() && !it->second.empty()) return &it->second;
			}
			return nullptr;
		}

		void render()
		{
			hits.clear();
			dragLists.clear();
			usedTime = false;
			usedGlint = false;
			smoothMoving = false;
			Scope root;
			root.resolve = [this](const std::string& n, EV& out) { return hook(n, out); };
			Scope vs;
			vs.parent = &root;
			for (auto& v : vars) vs.set(v.first, v.second.eval(vs));
			for (int screen = 0; screen < 2; screen++)
			{
				const char* side = screen == 0 ? "top" : "bottom";
				m->be->beginScreen(screen);
				Scope ss;
				ss.parent = &vs;
				ss.set("screen", EV((double)screen));
				Frame f{ 0, 0, 1, 1, screen };
				if (const auto* nodes = screenFor(viewName(), side))
					for (size_t i = 0; i < nodes->size(); i++) renderNode((*nodes)[i].get(), ss, f, W, H, std::string(side) + std::to_string(i));
				auto all = screens.find(std::string("all.") + side);
				if (all != screens.end())
					for (size_t i = 0; i < all->second.size(); i++) renderNode(all->second[i].get(), ss, f, W, H, std::string("all.") + side + std::to_string(i));
				if (debug && screen == 0 && !m->mErrors.empty()) drawErrors();
				m->be->endScreen();
			}
			lastFrame = monoMs();
		}

		void drawErrors()
		{
			auto f = font("pixel");
			if (!f) return;
			m->be->fill(0, 0, W * s, std::min(H, 16.0f + 14 * m->mErrors.size()) * s, rnds::Color(0.3f, 0, 0, 0.85f));
			rnds::TextStyle st; st.font = f; st.size = 12;
			for (size_t i = 0; i < m->mErrors.size() && i < 30; i++)
				drawLine(rnds::layoutEllipsis(rnds::utf8to32(m->mErrors[i]), st, (int)W - 16), st, f->ascent(12), 8, 4 + 14 * i, rnds::Color(1, 0.85f, 0.85f, 1));
		}

		// ---- the picture worker --------------------------------------------------------------------------------------
		static rnds::Bitmap roundCorners(rnds::Bitmap b, float r)
		{
			if (r <= 0 || b.empty() || b.alpha) return b;
			rnds::Bitmap mask = rnds::paintMask(b.w, b.h, r);
			for (size_t i = 0; i < (size_t)b.w * b.h; i++) b.px[i * 4 + 3] = (uint8_t)(b.px[i * 4 + 3] * mask.px[i] / 255);
			return b;
		}
		bool work()
		{
			Job j;
			{
				std::lock_guard<std::mutex> l(m->jm);
				if (jobs.empty()) return false;
				j = jobs.back();	// the newest first: what the cursor is on now
				jobs.pop_back();
			}
			rnds::Bitmap src = j.src.compare(0, 8, "romicon:") == 0 ? rnds::romIcon(j.src.substr(8)) : rnds::decodeFile(j.src);
			ImgTex it;
			if (!src.empty())
			{
				if (j.crop == "cardLabel") src = rnds::cardLabelArt(src);
				else if (j.crop == "noStrip") src = rnds::coverWithoutStrip(src);
				rnds::Bitmap out;
				float ox = 0, oy = 0;
				if (j.fit == "contain" || j.fit == "pixelContain")
				{
					float fw, fh;
					rnds::containSize(src.w, src.h, j.w, j.h, fw, fh);
					int iw = std::max(1, (int)std::lround(fw)), ih = std::max(1, (int)std::lround(fh));
					if (j.fit == "pixelContain")
					{
						// whole multiples of the pixels when it's grown
						int k = std::max(1, std::min(j.w / std::max(1, src.w), j.h / std::max(1, src.h)));
						if (k >= 1 && src.w * k <= j.w && src.h * k <= j.h) { iw = src.w * k; ih = src.h * k; }
						out = rnds::resizeNearest(src, iw, ih);
					}
					else out = rnds::resize(src, iw, ih);
					ox = (j.w - iw) / 2.0f; oy = (j.h - ih) / 2.0f;
				}
				else if (j.fit == "fill") out = rnds::resize(src, j.w, j.h);
				else if (j.fit == "pixel") out = rnds::resizeNearest(src, j.w, j.h);
				else if (j.fit == "coverTop") out = rnds::coverTop(src, j.w, j.h);
				else out = rnds::cover(src, j.w, j.h);
				out = roundCorners(out, j.radius);
				it.tex = m->be->upload(out, false);
				it.ox = std::round(ox); it.oy = std::round(oy); it.w = (float)out.w; it.h = (float)out.h;
			}
			{
				std::lock_guard<std::mutex> l(m->jm);
				done.emplace_back(j.key, it);
				if (src.empty()) failed.insert(j.src);
			}
			if (m->mFinished) m->mFinished();
			return true;
		}

		void take()
		{
			std::lock_guard<std::mutex> l(m->jm);
			for (auto& dn : done)
			{
				pending.erase(dn.first);
				std::string src = dn.first.substr(0, dn.first.find('|'));
				// (the src itself may hold '|': the key's own last four fields are what follow it)
				size_t cut = dn.first.size();
				for (int k = 0; k < 5 && cut != std::string::npos; k++) cut = dn.first.rfind('|', cut - 1);
				if (cut != std::string::npos) src = dn.first.substr(0, cut);
				pendingSrc.erase(src);
				if (!dn.second.tex) continue;
				ImgTex& im = images[dn.first] = dn.second;
				im.used = ++useTick;
				latest[src] = dn.first;
			}
			done.clear();
			// the least recently drawn go, not the first made: scrolling through games (their boxes, logos and the
			// bounce's sizes) dropped the wallpaper, made first, and the screens went plain white or black meanwhile
			if (images.size() > 160) evictOldest(images, 120);
		}
	};

	// ---- the menu ----------------------------------------------------------------------------------------------------
	LayoutMenu::LayoutMenu(rnds::Source* src_, rnds::Backend* be_, const std::string& path, float scale,
		const std::string& pixelFonts, const std::string& interFonts)
		: d(new Impl), src(src_), be(be_)
	{
		d->m = this;
		d->s = scale;
		d->path = path;
		d->dir = path.substr(0, path.rfind('/'));
		d->load(pixelFonts, interFonts);
		d->rebuild();
	}
	LayoutMenu::~LayoutMenu() {}

	// (a layout theme's status bar is its own, 36 px high in most: the pill in its middle, unless the theme's
	// "timeLeft" puts it elsewhere, as Plaza's does, beside its clock)
	void LayoutMenu::timeLeftAt(float& x, float& y, float& room) const
	{
		x = 320; y = 18; room = 640;
		const JVal* t = d->doc ? d->doc->get("timeLeft") : nullptr;
		if (t) { x = (float)t->num("x", x); y = (float)t->num("y", y); }
	}

	void LayoutMenu::setLog(std::function<void(const std::string&)> log)
	{
		mLog = log;
	}

	void LayoutMenu::setHome(int sys)
	{
		mView = rnds::UI::HOME;
		mSys = sys;
		d->rebuild();
		d->scroll = (float)mSys;
		d->enteredAt = d->now;
		d->launchAt = -1;
	}

	void LayoutMenu::setLibrary(int sys, int game)
	{
		mView = rnds::UI::LIBRARY;
		mSys = sys;
		mGame = game;
		d->rebuild();
		d->scroll = (float)mGame;
		d->enteredAt = d->now;
		d->launchAt = -1;
	}

	void LayoutMenu::trim()
	{
		d->shapes.clear();
		d->shapeBytes = 0;
		d->shapeKeys.clear();
		d->textKeys.clear();
		d->texts.clear();
		d->glints.clear();
	}

	void LayoutMenu::dataChanged()
	{
		d->rebuild();
		d->texts.clear();
	}

	namespace
	{
		const char* buttonName(rnds::UI::Button b)
		{
			switch (b)
			{
			case rnds::UI::LEFT: return "left";
			case rnds::UI::RIGHT: return "right";
			case rnds::UI::UP: return "up";
			case rnds::UI::DOWN: return "down";
			case rnds::UI::A: return "a";
			case rnds::UI::B: return "b";
			case rnds::UI::X: return "x";
			case rnds::UI::Y: return "y";
			case rnds::UI::L: return "l";
			case rnds::UI::R: return "r";
			}
			return "";
		}
	}

	bool LayoutMenu::press(Button b)
	{
		if (d->launchAt >= 0) return false;
		touchCancel();
		std::string v = mView == rnds::UI::HOME ? "home" : "library";
		auto& map = d->input[v];
		auto it = map.find(buttonName(b));
		if (it == map.end()) return false;
		return runAction(it->second);
	}

	// L2 and R2 (the host's: L and R when the theme doesn't map them)
	bool LayoutMenu::pressNamed(const std::string& name, bool* used)
	{
		*used = false;
		auto& map = d->input[mView == rnds::UI::HOME ? "home" : "library"];
		auto it = map.find(name);
		if (it == map.end()) return false;
		*used = d->launchAt < 0 && runAction(it->second);	// ("none" does nothing: runAction's)
		return true;
	}

	// one of input's actions ("next", "prev:10", "zoomIn"...): a button's, or a tap's "do:<action>"
	bool LayoutMenu::runAction(const std::string& action)
	{
		if (d->launchAt >= 0) return false;
		std::string act = action, arg;
		size_t colon = act.find(':');
		if (colon != std::string::npos) { arg = act.substr(colon + 1); act = act.substr(0, colon); }
		int n = d->count(), c = d->cursor();
		auto move = [&](int to)
		{
			if (n == 0) return false;
			if (d->wraps()) to = ((to % n) + n) % n;
			else to = std::min(std::max(0, to), n - 1);
			if (to == c) return false;
			d->moveDir = to > c ? 1 : -1;
			if (d->wraps() && std::abs(to - c) > n / 2) d->moveDir = -d->moveDir;
			if (mView == rnds::UI::HOME) { mSys = to; src->selectSystem(to); }
			else { mGame = to; src->selectGame(to); }
			// (a wrap's jump: the eased scroll goes the short way, as if it came from beside)
			if (d->wraps() && std::abs(to - c) > n / 2) d->scroll += to > c ? n : -n;
			d->movedAt = d->now;
			return true;
		};
		auto launch = [&](int game)
		{
			d->launchGame = game;
			d->launchAt = d->now;
			d->cuesDone = 0;
			mView = rnds::UI::LAUNCH;
			d->enteredAt = d->now;
		};
		int k = arg.empty() ? 1 : std::max(1, atoi(arg.c_str()));
		if (act == "none") return false;
		if (act == "prev") return move(c - k);
		if (act == "next") return move(c + k);
		if (act == "first") return move(0);
		if (act == "last") return move(n - 1);
		// a grid's rows: as many as the theme's "columns" var (its zoom's); the last row's short end still reached
		if (act == "prevRow" || act == "nextRow")
		{
			int cols = std::max(1, (int)std::lround(d->varNum("columns", 1)));
			int to = c + (act == "nextRow" ? cols : -cols);
			if (to >= n) to = c / cols < (n - 1) / cols ? n - 1 : (d->wraps() ? to : c);
			if (to < 0 && !d->wraps()) return false;
			return move(to);
		}
		// a "pages" grid: left and right go on to the page beside at a row's end, up and down stay on the page, a
		// swipe turns the page (the same place on it, or its last)
		if (act == "gridLeft" || act == "gridRight" || act == "gridUp" || act == "gridDown" || act == "nextPage" || act == "prevPage")
		{
			if (n == 0) return false;
			int cols = std::max(1, (int)std::lround(d->varNum("columns", 1))), per = d->perPage();
			int pg = c / per, k = c % per, col = k % cols, row = k / cols, pages = (n + per - 1) / per;
			int to = c;
			if (act == "gridRight") to = col < cols - 1 && c + 1 < n ? c + 1 : pg + 1 < pages ? std::min(n - 1, (pg + 1) * per + row * cols) : c;
			else if (act == "gridLeft") to = col > 0 ? c - 1 : pg > 0 ? (pg - 1) * per + row * cols + cols - 1 : c;
			else if (act == "gridUp") to = row > 0 ? c - cols : c;
			else if (act == "gridDown") to = (row + 1) * cols < per && pg * per + (row + 1) * cols < n ? std::min(n - 1, c + cols) : c;
			else if (act == "nextPage") to = pg + 1 < pages ? std::min(n - 1, (pg + 1) * per + k) : c;
			else to = pg > 0 ? (pg - 1) * per + k : c;
			return move(to);
		}
		if (act == "zoomIn" || act == "zoomOut")
		{
			if (d->zoomSteps <= 0) return false;
			int z = d->zoomNow(), to = std::max(0, std::min(d->zoomSteps - 1, z + (act == "zoomIn" ? 1 : -1)));
			if (to == z) return false;
			std::string key = d->zoomKey();
			d->zoomSeen[key] = to;
			if (Library* lib = dynamic_cast<Library*>(src)) lib->setZoom(key, to);
			d->zoomedAt = d->now;
			return true;
		}
		// the A-Z button: the first game of the next (or the previous) letter, round to the start
		if ((act == "nextLetter" || act == "prevLetter") && mView != rnds::UI::HOME && n > 1)
		{
			const std::string here = Impl::initial(d->games[c].title);
			if (act == "nextLetter")
			{
				for (int i = c + 1; i < n; i++) if (Impl::initial(d->games[i].title) != here) return move(i);
				return move(0);
			}
			int i = c;
			while (i > 0 && Impl::initial(d->games[i - 1].title) == here) i--;	// (the start of this letter, then the one before's)
			if (i != c) return move(i);
			if (i == 0) return false;
			std::string before = Impl::initial(d->games[i - 1].title);
			while (i > 0 && Impl::initial(d->games[i - 1].title) == before) i--;
			return move(i);
		}
		if (mView == rnds::UI::HOME)
		{
			if (n == 0) return false;
			if (act == "open")
			{
				if (d->systems[c].app) { int g = src->openLibrary(c); mGame = g; d->rebuild(); launch(g); return true; }
				mGame = src->openLibrary(c);
				mView = rnds::UI::LIBRARY;
				d->rebuild();
				d->scroll = (float)mGame;
				d->enteredAt = d->now; d->moveDir = 1;
				return true;
			}
			if (act == "resume")
			{
				int g = src->resumeGame(c);
				if (g < 0) return false;
				mView = rnds::UI::LIBRARY;
				mGame = g;
				d->rebuild();
				d->scroll = (float)g;
				launch(g);
				return true;
			}
			if (act == "fav") { src->toggleSystemFav(c); d->rebuild(); return true; }
			return false;
		}
		if (act == "open" || act == "launch") { if (n == 0) return false; launch(c); return true; }
		if (act == "back")
		{
			src->backToHome();
			mView = rnds::UI::HOME;
			d->rebuild();
			d->scroll = (float)mSys;
			d->enteredAt = d->now; d->moveDir = -1;
			return true;
		}
		if (act == "fav") { if (n == 0) return false; src->toggleGameFav(c); d->rebuild(); return true; }
		if (act == "prevSystem" || act == "nextSystem")
		{
			int ns = (int)d->systems.size(), dd = act == "nextSystem" ? 1 : -1, to = mSys;
			for (int i = 0; i < ns; i++) { to = (to + dd + ns) % ns; if (!d->systems[to].app) break; }
			if (to == mSys) return false;
			src->backToHome();
			mSys = to;
			src->selectSystem(to);
			mGame = src->openLibrary(to);
			d->rebuild();
			d->scroll = (float)mGame;
			d->enteredAt = d->now; d->moveDir = dd;
			return true;
		}
		return false;
	}

	void LayoutMenu::touchCancel() { mDown = false; d->dragging = false; }

	bool LayoutMenu::touch(int screen, float x, float y, bool down)
	{
		if (d->launchAt >= 0) return false;
		if (down)
		{
			mDown = true; downX = x; downY = y; downScreen = screen;
			d->dragging = false;
			d->drag = Impl::DragList();
			for (auto& l : d->dragLists)	// (the last drawn is on top)
				if (l.screen == screen && x >= l.x0 && x < l.x1 && y >= l.y0 && y < l.y1) d->drag = l;
			return false;
		}
		if (!mDown) return false;
		mDown = false;
		if (d->dragging) return endDrag();
		// a swipe across the bottom screen (not on a list the finger drags): the theme's own action for it ("input":
		// { "library": { "swipeLeft": "nextPage" } }); nothing in a theme that names none
		float dx = x - downX, dy = y - downY;
		if (screen == 1 && downScreen == 1 && x >= 0 && std::fabs(dx) > 56 * d->s && std::fabs(dx) > std::fabs(dy) * 1.2f)
		{
			auto& map = d->input[mView == rnds::UI::HOME ? "home" : "library"];
			auto sw = map.find(dx < 0 ? "swipeLeft" : "swipeRight");
			if (sw != map.end()) return runAction(sw->second);
		}
		if (screen != downScreen || std::fabs(dx) > 24 * d->s || std::fabs(dy) > 24 * d->s) return false;
		// the topmost thing under the finger: the last drawn
		for (auto it = d->hits.rbegin(); it != d->hits.rend(); ++it)
		{
			const Impl::Hit& h = *it;
			if (h.screen != screen || x < h.x0 || x >= h.x1 || y < h.y0 || y >= h.y1) continue;
			std::string act = h.action;
			if (act.compare(0, 4, "key:") == 0) act = act.substr(4);
			if (!act.empty())
			{
				std::string a = act;
				for (auto& ch : a) ch = (char)tolower((unsigned char)ch);
				static const std::map<std::string, Button> btn = { { "a", rnds::UI::A }, { "b", rnds::UI::B }, { "x", rnds::UI::X }, { "y", rnds::UI::Y },
					{ "l", rnds::UI::L }, { "r", rnds::UI::R }, { "left", rnds::UI::LEFT }, { "right", rnds::UI::RIGHT }, { "up", rnds::UI::UP }, { "down", rnds::UI::DOWN } };
				// X (a game's page), START (Settings) and SELECT (Search) are the host's: it takes them (takeTapKey)
				if (a == "x" || a == "start" || a == "select") { d->tapKey = a; return true; }
				if (act.compare(0, 3, "do:") == 0) return runAction(act.substr(3));
				auto b = btn.find(a);
				if (b != btn.end()) return press(b->second);
				continue;
			}
			bool homeList = h.source == "systems" && mView == rnds::UI::HOME, gameList = h.source == "games" && mView == rnds::UI::LIBRARY;
			if (!homeList && !gameList) continue;
			int c = d->cursor();
			if (h.index == c) return press(rnds::UI::A);
			if (homeList) { mSys = h.index; src->selectSystem(h.index); }
			else { mGame = h.index; src->selectGame(h.index); }
			d->moveDir = h.index > c ? 1 : -1;
			d->movedAt = d->now;
			return true;
		}
		return false;
	}

	bool LayoutMenu::touchMove(int screen, float x, float y)
	{
		if (!mDown || d->launchAt >= 0 || screen != downScreen || d->drag.key.empty()) return false;
		const Impl::DragList& l = d->drag;
		if (!d->dragging)
		{
			// further than a tap may wander, the way this list goes
			float ax = std::fabs(x - downX), ay = std::fabs(y - downY);
			bool across = ax > ay;
			if (std::max(ax, ay) <= 24 * d->s || !(across ? l.alongX : l.alongY)) return false;
			d->dragging = true;
			d->dragX = across;
			d->dragFrom = l.first;
			downX = x; downY = y;	// (no jump by the distance it took to tell)
		}
		float at = d->dragFrom - (d->dragX ? (x - downX) / l.stepX : (y - downY) / l.stepY);
		if (!l.loop) at = std::min(std::max(0.0f, at), (float)std::max(0, l.edge ? l.lines - l.visible : l.lines - 1));
		if (l.edge)
		{
			auto& st = d->smoothed[l.key];
			st.v = st.target = at;
			st.set = true;
			st.at = d->now;
		}
		else d->scroll = at * l.cols;
		return true;
	}

	// the finger let go: the list settles on a whole line, and the selection comes with it
	bool LayoutMenu::endDrag()
	{
		const Impl::DragList& l = d->drag;
		d->dragging = false;
		int n = d->count(), c = d->cursor();
		if (n == 0) return true;
		int line = c / l.cols, col = c % l.cols;
		if (l.edge)
		{
			auto& st = d->smoothed[l.key];
			int top = (int)std::lround(st.v);
			st.target = top;
			line = std::min(std::max(line, top), top + l.visible - 1);	// the nearest line in view
		}
		else line = (int)std::lround(d->scroll / l.cols);
		int to = line * l.cols + col;
		if (l.loop)
		{
			int in = ((to % n) + n) % n;
			d->scroll -= (float)(to - in);	// (the same place on the loop, so it settles the short way)
			to = in;
		}
		else to = std::min(std::max(0, to), n - 1);
		if (to != c)
		{
			if (mView == rnds::UI::HOME) { mSys = to; src->selectSystem(to); }
			else { mGame = to; src->selectGame(to); }
			d->moveDir = to > c ? 1 : -1;
		}
		d->movedAt = d->now;
		return true;
	}

	void LayoutMenu::update(double t)
	{
		double dt = d->last > 0 ? std::max(0.0, t - d->last) : 16;	// (a long gap: nothing moved meanwhile, it arrives)
		d->last = t;
		d->now = t;
		if (d->start < 0) d->start = t;
		d->take();
		d->clock = src->clockText();
		d->date = src->dateText();
		float to = (float)d->cursor();
		if (d->dragging && !d->drag.edge) {}	// (a finger dragging the list: it follows the finger)
		else if (d->scrollBounce)
		{
			if (to != d->scrollTo) { d->scrollFrom = d->scroll; d->scrollTo = to; d->scrollT0 = t; }
			double p = (t - d->scrollT0) / std::max(1.0, d->scrollMs);
			d->scroll = p >= 1 ? to : d->scrollFrom + (to - d->scrollFrom) * rnds::cubicBezier(0.2f, 1.4f, 0.32f, 1, (float)p);
		}
		else
		{
			float k = 1 - (float)std::exp(-dt / std::max(1.0, d->scrollMs));
			d->scroll += (to - d->scroll) * k;
			if (std::fabs(to - d->scroll) < 0.002f) d->scroll = to;
		}
		if (d->launchAt >= 0)
		{
			while (d->cuesDone < d->cues.size() && t - d->launchAt >= d->cues[d->cuesDone].second) src->cue(d->cues[d->cuesDone++].first);
			if (t - d->launchAt >= d->launchMs)
			{
				d->launchAt = -1;
				mView = rnds::UI::LIBRARY;
				src->launch(d->launchGame);	// the main loop starts it (the library's pending launch)
			}
		}
	}

	void LayoutMenu::render() { d->render(); }

	bool LayoutMenu::animating() const
	{
		return std::fabs(d->scroll - (float)d->cursor()) > 0.002f || d->launchAt >= 0 || d->smoothMoving ||
			(d->scrollBounce && d->now - d->scrollT0 < d->scrollMs) || (d->usedGlint && d->glintPhase() < Impl::GLINT_SWEEP) ||
			d->now - std::max(std::max(d->movedAt, d->enteredAt), d->zoomedAt) < d->settleMs;
	}

	std::string LayoutMenu::takeTapKey() { std::string k; k.swap(d->tapKey); return k; }

	int LayoutMenu::nextWake() const
	{
		if (animating()) return 0;
		{
			std::lock_guard<std::mutex> l(jm);
			if (!d->done.empty()) return 0;
		}
		if (d->usedTime) return std::max(0, (int)(d->lastFrame + 1000.0 / d->fps - monoMs()));
		if (d->usedGlint) return std::max(0, (int)(Impl::GLINT_PERIOD - d->glintPhase()));	// (the next sweep)
		return -1;
	}

	bool LayoutMenu::workOnce() { return d->work(); }
}
