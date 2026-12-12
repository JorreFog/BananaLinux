#pragma once
// banana-ui: the game library, as the Pixel engine's Source. Systems come from systems.conf (which folder, which
// files, how to start them), their look (icon, colour, maker) from the theme's rnds/systems.cfg, games from the ROM
// folders, names and art from an EmulationStation gamelist.xml when there is one (a card scraped on ROCKNIX keeps
// its art) or from media/<kind>/<rom name>.png, and play counts, play time and favourites from Banana's own files.
#include "parental.h"
#include "boxart_pick.h"
#include "../rnds/RndsUI.h"
#include <ctime>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace banana
{
	struct SystemDef
	{
		std::string id, name, maker, folder, run, perf;
		std::vector<std::string> exts;	// lower case, no dot
		bool always = false;			// on the shelf with no games (the DS: a fresh card shows where games go)
		bool flat = false;				// games only in the folder itself (ports: their own folders hold scripts too)
		std::string changed;			// a command run when its folder changes (Game & Watch: names and covers)
		std::string pick;				// a command run before a game starts that may name its run line (main.cpp pickRun)
		std::string group;				// systems.conf's group: two or more of one group's systems on the home row share
										// one tile there (Arcade), which opens a row of those systems
	};

	struct Game
	{
		std::string path, rel, title, genre, year;	// rel: the path under the system's folder
		std::string developer, publisher, players, esrb;	// gamelist.xml's (the scrape's, from libretro's metadat)
		std::string scraped;	// the title before the game page's own name (gamelist.xml's, or the file's)
		std::string sort;		// the sort title, when it isn't the title (gamelist.xml's sortname, or the game page's)
		std::string box, cart, label;	// box: the top screen's cover
		std::string boxBottom;			// the bottom screen's cover when a source was picked for either screen
		bool topPicked = false, bottomPicked = false;	// a source's cover found for that screen (boxart_pick.h)
		std::string marquee;	// the game's logo (media/marquee, gamelist.xml's <marquee>)
		std::string toolIcon;	// a tool among the games (PICO-8's Splore), not a game: its icon, shown as an app's
		int plays = 0;
		long seconds = 0;
		time_t last = 0;
		int achA = -1, achB = 0;	// RetroAchievements: unlocked / total, as the emulator last said (-1: never said)
		bool fav = false;
	};

	struct Shelf
	{
		SystemDef def;
		bool favorites = false;		// the Favorites collection
		bool recent = false;		// the Recently played collection (also favorites = true: copies, sysOf)
		bool search = false;		// the Search collection (also favorites = true: a collection of copies, sysOf)
		// the Apps tile: every app (Bshare, Files, Poketool, Döda Kvarter, the Store and what it installed), each entry
		// with its own system in appDefs (how it starts, its icon); last on the row, never in the collections
		bool apps = false;
		std::vector<SystemDef> appDefs;
		std::vector<Game> games;	// favourites: copies, with sysOf giving each one's own system
		std::vector<int> sysOf;
		int order = 0;				// its place in systems.conf
		// a group's tile (SystemDef::group): its systems' games as copies (sysOf), for the tile's counts and last game;
		// A on it shows the group's own row (Library::enterGroup), it never opens as a list
		std::string group;
	};

	class Library : public rnds::Source
	{
	public:
		// romRoot: where the system folders are; dataDir: Banana's own files (stats, favourites); assets: the theme's rnds/
		Library(const std::string& confPath, const std::string& romRoot, const std::string& dataDir, const std::string& assets);
		void scan();	// (re)read everything from disk
		std::map<std::string, std::string> shelfModes() const;	// settings.conf's shelf.<id>: auto, hide, show
		const std::vector<SystemDef>& systemDefs() const { return defs; }
		// the folders whose changes change the library: the ROM root, each system's folder and its media folders
		std::vector<std::string> watchDirs() const;
		// the systems' "changed" commands whose folder (on either card) or a folder in it is among dirs, once each
		std::vector<std::string> changedRuns(const std::set<std::string>& dirs) const;
		// every system's "changed" command, once each (the menu's start)
		std::vector<std::string> changedCommands() const;
		// the folders with system folders in them: romRoot, then the second SD card's roms folder while it's in and
		// Settings lets it be read (bananad's sd2 script names it in /run/banana/sd2/roms); its games' rel is "@sd2/..."
		std::vector<std::string> roots() const;
		// true when the second card's roms folder is named now but wasn't among the roots the last scan read: the card
		// was mounted while the library was being read. The menu's watches are installed before that read, so the
		// folder's coming is a change they hear; this is for a read that ran before the card came (main.cpp).
		bool sd2RootAppeared() const;
		// a favourite was starred or unstarred since the shelf was arranged: arrange() puts the Favorites collection
		// and the favourite systems right (from memory; the host calls it when the shelf is showing)
		bool favouritesChanged() const { return changed; }
		void arrange();
		// Search: the games whose name has every word of the query, as a collection first on the shelf (an empty query
		// takes it away); the shelf's index, or -1
		void setSearch(const std::string& q) { query = q; if (!q.empty()) inGroup.clear(); arrange(); }	// (its results: on the home row)
		const std::string& searchQuery() const { return query; }
		int countMatches(const std::string& q) const;	// the games a search for q would find
		int searchShelf() const { return !shelves.empty() && shelves[0].search ? 0 : -1; }
		// The groups' tiles (systems.conf's group =, Settings > Look & sound > Arcade systems). The row the engine sees
		// is shelves [0, systemCount()): the home row, or one group's systems while that group is open. The shelves
		// after those are the systems the row doesn't show (a group's on the home row, every other inside a group),
		// kept so that Favorites, Recently played and Search still point into them.
		bool isGroupTile(int sys) const { return sys >= 0 && sys < rows && !shelves[sys].group.empty(); }
		const std::string& openGroup() const { return inGroup; }
		// A on a group's tile: the row is that group's systems; the cursor's place in it (the system the group was
		// last left on, or with onLast the one with the group's last game), -1 when sys isn't a group's tile
		int enterGroup(int sys, bool onLast = false);
		// B on a group's row: the home row again; the place of the group's tile (at: the cursor, remembered), -1 when
		// no group is open
		int leaveGroup(int at);
		// X on a group's tile (the engine's resume, which a tile doesn't do itself): the tile's place, once, else -1
		int takeGroupResume() { int r = groupResume; groupResume = -1; return r; }
		// every shelf, the row's and the rest (a game looked for by its path, main.cpp's launchPath)
		int shelfCount() const { return (int)shelves.size(); }
		// a system's shelf put on the row (its group opened, or the home row again): its place there, -1 for a
		// collection; rowMoved() is then true once, for the menu to read the row again
		int reveal(int shelf);
		bool takeRowMoved() { bool r = moved; moved = false; return r; }
		// the place on the home row the menu comes back to at the next start (last-system): inside a group, its tile's
		int homePlace(int at) const { return inGroup.empty() ? at : tileAt; }
		int pendingLaunch() const { return launchGame; }
		void clearLaunch() { launchGame = -1; }
		const Shelf& shelf(int i) const { return shelves[i]; }
		int currentShelf() const { return lib; }
		// the game's own system and entry, for a game of the current shelf (favourites point into their system)
		const SystemDef& systemOf(int game) const;
		const Game& gameAt(int game) const { return shelves[lib].games[game]; }
		// after a game ran: one more play, its time, now as its last play; and its RetroAchievements progress when the
		// emulator wrote it (unlocked total in /run/banana/ra-progress, docs/EMULATORS.md), achB 0 when it didn't
		// countApps false: an app's play (playtime.h) not recorded (Settings > System > Apps in play time, #348)
		void recordPlay(int game, long seconds, int achA = -1, int achB = 0, bool countApps = true);
		std::function<void(const std::string&)> onCue;
		bool twelveHour = false;
		std::string dateFormat = "md";	// Settings > Look & sound > Date (lang::date's formats)
		bool appsTile = true;	// Settings > Look & sound > Home row > Apps: in one Apps tile, else each on the row as a system

		// the battery: percent (-1 unknown) and whether it is charging (or full on the charger)
		struct Power { int percent = -1; bool charging = false; };
		Power power();
		Power testPower;	// headless: used instead of /sys when its percent is set
		Power powerSeen;	// the last reading of /sys and when (power(), online(): at most every 2 s)
		double powerAt = 0, onlineAt = 0;
		bool onlineSeen = false;

		// a layout theme's zoom (its "behavior.zoom"), kept per view: "home", or a system's id. -1: none yet. In
		// banana/zoom.txt, "<view> <level>" a line
		int zoom(const std::string& view);
		void setZoom(const std::string& view, int level);
		std::map<std::string, int> zooms;
		bool zoomsRead = false;

		// rnds::Source
		int systemCount() override { return rows; }
		rnds::SysInfo system(int i) override;
		int gameCount() override;
		rnds::GameInfo game(int i) override;
		std::string clockText() override;
		std::string dateText() override;
		float battery() override;
		bool charging() override { return power().charging; }
		void powerChanged() { powerAt = 0; }	// a power_supply uevent: read /sys again at the next ask
		bool online() override;
		void selectSystem(int i) override { home = i; }
		void selectGame(int) override {}
		int openLibrary(int sys) override;
		void backToHome() override {}
		void launch(int game) override { launchGame = game; }
		void toggleSystemFav(int sys) override;
		void toggleGameFav(int game) override;
		int resumeGame(int sys) override;
		void cue(const std::string& name) override { if (onCue) onCue(name); }
		std::string emptyTitle() override;
		std::string emptyHint() override;
		std::vector<std::pair<std::string, std::string>> hints(bool library, int sys, int game) override;
		struct Titles { std::string name, sort; };
		// a game's own name and sort title (the game page, #29): "<system>/<rel>"; empty ones mean the scraped or
		// file name again. Kept in banana/game-titles.tsv, which a scrape never writes; the library is read again
		std::string gameKey(int game);
		Titles gameTitles(const std::string& key) const { auto it = titles.find(key); return it == titles.end() ? Titles() : it->second; }
		void setGameTitles(const std::string& key, const std::string& name, const std::string& sort);
		// Parental controls (parental.h): on as of the last scan, and every game for the Allowed games page
		bool parentalOn() const { return kids; }
		const std::vector<parental::GameRef>& allGames() const { return everything; }
		// the daily play time (parental::playLeft): the seconds left today, -1 with no limit. Read at most every 20 s
		// (the top screen asks on every frame it draws)
		long playLeft();
		double playLeftAt = -1e9;
		long playLeftSeen = -1;
		// Settings > Look & sound > Theme options > Game pictures: "box" (the scraped box art, the game's own icon without one) or
		// "icon" (the DS game's own icon on every cartridge, as the DSi menu shows it)
		bool dsCartIcons = false;

	private:
		struct Look { std::string icon, maker; rnds::Color accent; bool hasAccent = false, app = false; };
		std::string confPath, romRoot, dataDir, assets;
		std::vector<SystemDef> defs;
		std::vector<Shelf> shelves;
		std::map<std::string, Look> looks;
		std::set<std::string> favGames, favSystems;	// "<system>/<rel>", system ids
		std::set<std::string> hidden;				// system ids the Store took off the menu (its built-in apps removed)
		// System > Parental controls on (parental.h): only the allowed games, no app or empty system on the row
		bool kids = false;
		std::set<std::string> kidsGames;
		std::vector<parental::GameRef> everything;	// every game, whatever the controls (the Allowed games page)
		struct Stat { int plays = 0; long seconds = 0; time_t last = 0; int achA = -1, achB = 0; };
		std::map<std::string, Stat> stats;			// "<system>/<rel>"
		bool statsRead = false;					// playstats.tsv read (or not there yet) at least once (#442)
		std::map<std::string, Titles> titles;
		boxart::Prefs artPrefs;				// which source's cover each screen shows (Settings > System > Box art)
		std::set<std::string> matched;				// "<system>/<file name without .ext>": a cover picked by name (#28)		// "<system>/<rel>": the game page's name and sort title
		int lib = 0, home = 0, launchGame = -1;
		bool changed = false;
		std::string query;
		// the groups (above): the shelves on the row, the group open ("" the home row), where its tile was, the system
		// each group was last left on, the groups Settings puts on the row a system a tile (<group>_tile = off)
		int rows = 0, tileAt = 0, groupResume = -1;
		bool moved = false;
		std::string inGroup;
		std::map<std::string, std::string> groupAt;
		std::set<std::string> loose;
		std::vector<std::string> scannedRoots;	// roots() as the last scan read them (the second card can mount beside it)

		void loadDefs();
		void loadLooks();
		void loadState();
		std::string storeDir() const;
		void saveFavs();
		void saveStats();
		Look lookOf(const std::string& id) const;
		void groupRows();
		rnds::Color accentOf(const SystemDef& d) const;	// a system's colour (its look's, its maker's, else blue)
		int resumeIndex(const Shelf& s) const;
		Game* sourceOf(int shelf, int game, int* sys = nullptr);
	};
}
