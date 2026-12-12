#pragma once
#include "complink.h"
#include "parental.h"
// banana-ui: the settings screen (Start in the menu), drawn in ROCKNIXDS Pixel's look with the engine's own pieces
// (its box styles painted by rnds::paintBox, Pixelify Sans, the theme's pixel icons). Bottom panel: the list, one
// row per setting in the slots' style, ◀ value ▶ on the right, and the B / A chips; top panel: the setting's
// section icon, its name and what it does. Every change is applied and saved at once:
//   /data/banana/settings.conf     the menu's (theme, motion, sounds, clock, splash, Wi-Fi, Bluetooth)
//   /data/banana/bananad.conf      sleep and the LEDs (bananad reloads it on SIGHUP)
//   /data/banana/superdrastic.conf SuperDrastic's shader and CPU clock (run-drastic reads it)
//   /data/bananads/bananads.conf   BananaDS's own settings (shader, 3D resolution, ...; BananaDS reads it)
//   /data/drastic/config/drastic.cfg  the DS's 3D resolution
//   /sys/class/backlight + /data/banana/backlight   brightness
// and the shelf's Files (settings_files.cpp): the cards' folders, copied, moved, renamed and deleted through fileops.h
// and its servers (settings_servers.cpp): banana/nas.conf through banana-fetch, its jobs in banana/downloads
#include "../rnds/RndsUI.h"
#include "input.h"
#include "wifi.h"
#include "bluetooth.h"
#include "colors.h"
#include "speaker_eq.h"
#include "pokemon.h"
#include "gamecomp.h"
#include "gba/panel.h"
#include "achievements.h"
#include "lang.h"
#include "gamesync.h"
#include <map>
#include <memory>
#include <mutex>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace banana::gba { class Host; }

namespace banana
{
	struct SPal;	// (settings_draw.h: the palette)
	class VirtualKeyboard;	// (vkbd.h: the panel's keyboard, on /dev/uinput)
	class Settings
	{
	public:
		// every Settings row's help and every game page row's (as the panel would lay it out now: the language's too)
		// that doesn't fit its box at the smallest size, one line each to log; and how many were checked (ui/tests)
		int helpCheck(const std::function<void(const std::string&)>& log);
		std::string helpShown(const std::string& key);	// a row's help as the panel words it now, in the language loaded ("" for no such row)
		Settings(rnds::Backend* be, const std::string& assets, const std::string& dataDir, float scale, const std::string& variant);
		void setVariant(const std::string& variant);	// "dark", "light", or "carts" (dark, in Inter: setFontDir first)
		void setFontDir(const std::string& dir) { fontDir = dir; }
		// the library's systems.conf and ROM folder (Files: the card is the ROM folder's parent, the systems' folders stay put)
		void setLibraryPaths(const std::string& systems, const std::string& roms) { systemsConf = systems; romRoot = roms; }
		void open();
		void openPower();	// the Power list (Sleep, Restart, Shut down): Y on the groups
		void toRow(const std::string& key);		// the cursor on that row, in its group's list (headless runs: row)
		void openSection(const std::string& section);	// a list with no tile (Shown systems)
		// the systems for Shown systems (id, name): settings.conf's shelf.<id>; a change there is SHELVES
		// the systems for Shown systems (id, name); withGames: the ids with games on the card (Scrape artworks > Systems
		// lists those, and any set to Skip)
		void setSystems(const std::vector<std::pair<std::string, std::string>>& systems, const std::set<std::string>& withGames = {});
		std::vector<std::pair<std::string, std::string>> shelfSystems;
		std::set<std::string> gameSystems;	// (setSystems' withGames)
		void addShelfRows();
		void addSystemRows();	// Other systems > Per system configurations: a row each system, by manufacturer then system
		void close();
		// the shelf's Files tile: the cards' folders and files, copied, moved, renamed and deleted (settings_files.cpp)
		void openFiles();
		// the headless test's Files jobs on their own thread, as on the handheld (BANANA_FILES_ASYNC; else in sync mode
		// they are done at once)
		bool filesAsync = false;
		bool filesWorking() const;	// a Files job still at work on its thread (the headless test waits for it)
		// a roms folder on the second card not offered to the library yet (a download or an unpacking made it): offered
		void offerSd2Roms();
		// banana-fetch's session (Files' servers) stopped: when Settings closes, and the menu at its end
		void closeServers();
		// a card came or went (the host saw the mount table change): Files' cards again; true when that changed the page
		bool cardsChanged();
		// a line for the log (a Files job's outcome, an action refused): the host's logf
		std::function<void(const std::string&)> log;
		// the first-time setup, from the host: boot = the first boot's (it ends in the host's Welcome and the menu:
		// takeSetupFinished), else as from Settings > System (it ends back in Settings); at: the slide to start on (a
		// setup cut off by a restart or a language change: banana/setup-step)
		void setup(bool boot = true, const std::string& at = "") { mOpen = true; openSetup(boot, at); }
		bool takeSetupFinished() { bool r = setupEnded; setupEnded = false; return r; }
		std::string ownerName() { return dsName(); }
		std::string setupState();	// (the tests) the slide, its choices and the checks' results, as a line	// the DS's name ("" none): the Welcome says it
		// banana/setup-step: the slide a setup was on ("" none) and whether it was the boot's
		static std::string setupStep(const std::string& dataDir, bool* boot = nullptr);
		static bool setupNeeded(const std::string& dataDir);	// no setup-done, or one from before 0.5.0's setup
		static constexpr const char* SETUP_MARK = "setup 2";
		// (the host's library) how many games have a cover, of how many: the Box art slide says so for art fetched before
		std::function<std::pair<int, int>()> artCount;
		// a title card on black (the host's arrival and Welcome): l1 on the top panel at y (CSS px), l2 under it in the
		// muted colour; the bottom panel black
		void renderCard(const std::string& l1, const std::string& l2, float y, float size);
		// the shelf's Bshare tile: files to and from phones and computers with LocalSend (settings_bshare.cpp)
		void openBshare();
		// Bshare's helper serving (seen by LocalSend's apps, receiving): from the start while Receive is on
		static void bshareServe(bool want);
		bool bshareReceiving() const;
		bool isOpen() const { return mOpen; }
		// Sync now waiting for Wi-Fi to come back: update() looks every 250 ms, with Settings closed too (the menu's
		// loop calls it then); the headless tests give wlan0's state
		bool syncWaitsForWifi() const { return syncWifiUntil > 0; }
		// a sync this menu started still to watch with Settings closed: one gone without a word to say, or Get games'
		// picks still waiting on it (a game picked after its last look at the list needs the next run started)
		bool watchesSync() const { return syncGroup > 0 || !pickAsked.empty(); }
		void setWifiFacts(std::function<gamesync::WifiFacts()> f) { wifiFacts = std::move(f); }
		std::vector<std::string> deletedFiles;	// what the last Delete game removed (DELETED)
		int gridCount() const;	// the groups with a tile (Power has none)
		int powerGroup() const;	// -1: none
		// the on-screen keyboard is up (a password or an account being typed): the flight recorder leaves touches'
		// positions out while it is
		bool typing() const { return mOpen && page == KEYBOARD; }
		bool devOn = false;		// System's Developer options row unlocked (settings.conf's developer; PR #94)
		int aboutTaps = 0;		// A's on System > About so far (seven unlock it)
		bool animating() const;	// the highlight or the list still easing into place: frames wanted

		// The game panel (settings.cpp, end): while a RetroArch game runs on one panel through a DRM lease, the other
		// shows the game's RetroAchievements (progress and the latest unlocks with their badges) and touch tiles for
		// RetroArch (save, load, its menu, fast forward, quit), in the in-game menu's look.
		enum GameAction { G_NONE, G_SAVE, G_LOAD, G_MENU, G_FFWD, G_QUIT, G_LOADSLOT };
		void gameOpen(const std::string& title, const std::string& system, int screen, bool touch);
		// the panel's on-screen keyboard (a computer's game: C64, ZX Spectrum): the virtual keyboard the emulator
		// reads as a USB one (vkbd.h), made before the game starts. null: no Keys tile on the panel
		void gameKeyboard(VirtualKeyboard* k) { vkbd = k; }
		// the game's file (before gameOpen): its save states' names (RetroArch's: <name>.state, .state1 ... in
		// /data/states, thumbnails <state>.png) for the panel's States view (a tap on the achievements box)
		void gameRom(const std::string& rom, const std::string& stateDir = "/data/states");
		// the game's system id (systems.conf's [id], before gameOpen): the Achievements list's console when the game panel
		// has no game id from the emulator yet
		void gameSystem(const std::string& id) { gSysId = id; }
		// PPSSPP's game (before gameOpen, after gameRom): its log for the achievements (run-psp's --log), the account
		// from the setup, its own hotkeys' names on the tiles, and no States view (its states aren't RetroArch's)
		void gamePpsspp(bool on) { gPsp = on; }
		int gameSlot() const { return gSlotPick; }	// G_LOADSLOT's slot
		void gameClose();
		bool gameUpdate(double nowMs);		// true: the panel changed (a log line, a reply, a badge, a flash ending)
		// true once after something the player should see came up on the panel (an achievement unlocked): it wakes a
		// dimmed bottom panel, as a touch does (gameplay buttons don't)
		bool gameWake() { bool w = wake; wake = false; return w; }
		void gameRender();
		GameAction gameTouch(float x, float y, bool down);	// device px on the panel's screen
		bool gameKeysOpen() const { return gKeysOpen; }	// (tests: the panel's keyboard page is up)
		// (tests: what the GBA Pokémon companion's panel shows: "game" (the tiles), "pages:<page>", "" without one; the
		// game companion's: "game" or "gc:<page>")
		std::string gamePanelView() const;
		// a Game Boy Advance game's own emulator (the game page; banana/gba-per-game.conf, "<ROM file name> = banana|gbads",
		// no line: as the list; gbarun.h)
		std::string gbaEmulator(const std::string& romName) { return perGame("gba-per-game.conf", romName); }
		// a button pressed while the game runs (its evdev code; the game has it too): F shows the menu (its tiles, where
		// F's combos are printed), a button whose job is Companion (Settings > Other systems > Buttons > Game Boy
		// Advance: Back's, by default) switches between the menu and the companion. True: the panel changed
		bool gameButton(int code, double nowMs);
		void gameTouchMove(float x, float y);				// a press moving (the GBA companion's pages scroll by drag)
		// the GBA Pokémon companion's pages (gba/panel.h) for the game the host runs one for: host, null none (after
		// gameOpen, with companion set); gbaRelease before the host goes
		void gbaAttach(gba::Host* host);
		void gbaRelease();
		int gbaReady() const { return gbaPanel.ready(); }			// (tests: 1 its data read, -1 none, 0 not yet)
		std::string gbaTitle() const { return gbaPanel.title(); }
		bool gameProgress(int& unlocked, int& total);			// the game's achievements, once the server said
		// the Pokémon companion (pokemon.h), when the host runs one for this game: the party, the battle and the
		// achievements as tabs in the panel's middle box (set before gameOpen, null after gameClose)
		pkmn::Companion* companion = nullptr;
		// the game companion (gamecomp.h) for another GBA game with a definition: its seven pages as tabs, the same way
		// (set before gameOpen, null after gameClose; never both)
		gcomp::Engine* gameComp = nullptr;
		// the emulator's memory export (complink.h), when it attached to it: its RetroAchievements block (rich presence,
		// unlocks, the achievements closest to done) replaces RetroArch's log (set before gameOpen, null after gameClose)
		const CompLink* link = nullptr;
		// (tests) every page of the game companion's game drawn once, its values as read so far: a line for each page
		// that needs more than one screen, a tab that falls back to the page's kind, a short reference page
		int gcAudit(const std::function<void(const std::string&)>& log);
		void gcShow(int view) { gcView = view; gcScreen = 0; gcList = gcRow = -1; if (gameComp) gameComp->want(view >= gcomp::NUM_PAGES ? -1 : view); }	// (tests)
		// box art (banana-scrape) finished since the last call: the library is read again
		bool takeLibraryChanged() { bool r = libChanged; libChanged = false; return r; }

		// what the host has to do after an input (ACTED: a page did something that changes no setting, as Files' copy or
		// rename: the select sound alone, not CHANGED's settings.conf read again and the menu's texts made again)
		enum Result { NONE, MOVED, CHANGED, CLOSED, THEME, REBOOT, POWEROFF, SEARCH, TITLES, LANGUAGE, DELETED, SHELVES, ACTED, LAUNCH };
		// LAUNCH: an entry of the library to start (launchPath: Other systems > Open RetroArch; the Settings already closed)
		std::string launchPath;
		static constexpr const char* RA_MENU_ENTRY = "/usr/share/banana/apps/retroarch/RetroArch.app";
		// DELETED: the game page's Delete game removed the ROM (deletedFiles says what went): the library read again
		// SELECT in the menu: the keyboard alone, for a search of the games; SEARCH when it is done, with the text in
		// searchText (empty: the search taken away)
		void openSearch(const std::string& start);
		// X on a DS game in the library: which emulator runs this one game (title shown, ROM file name as the key)
		// X on a game: its own page. A DS game's emulator and shader, and every game's name and sort title (#29):
		// TITLES when one of those was typed, with them in gameName / gameSort for gameKey ("" each: as scraped)
		void openGame(const std::string& title, const std::string& romName, bool nds = true,
			const std::string& key = "", const std::string& name = "", const std::string& sort = "", const std::string& path = "",
			const std::string& scraped = "", const std::string& system = "",
			const std::string& folder = "");	// system: its id (Achievements); folder: the system's on the card (Save sync's key)
		std::string gameKey, gameName, gameSort;
		bool achWorking() const;	// (tests) the Achievements page's list still being made, or its badges fetched
		std::string achState() const;	// (tests) "<state> <items> <unlocked> offline|online", or "closed"
		// a game's Achievements page straight away (its game page under it: B goes there), for a game of the library
		void openAchievements(const std::string& title, const std::string& path, const std::string& system);
		bool gameAchShown() const { return gAchOpen; }	// (tests) the game panel's list is up
		// the display's colour table (main: Display::setColors), for Screen colours: off while its page is up, the saved
		// values when it closes
		std::function<std::string(const ScreenColors&)> setColors;	// "" when it took, else why not
		bool colorsOpen() const { return mOpen && page == COLORS; }
		std::string searchText;
		std::function<int(const std::string&)> searchCount;
		// Parental controls: every game on the card, whatever the controls hide (the host's library), for Allowed games
		std::function<std::vector<parental::GameRef>()> allGames;
		// the menu with Parental controls on: Settings opens on the PIN's keypad, the rest only once it's right
		void openLocked() { open(); openPin(PIN_UNLOCK); }	// the games the text typed so far finds (the host's library)
		// wakes the host's loop from another thread (a Files job finished: update() takes it); unset, the pages look
		// for it on their own wake instead
		std::function<void()> wakeHost;
		Result press(Key k);
		Result touch(float x, float y, bool down);	// bottom panel, device px
		void render();
		// the textures the pages keep (the headless test's mem): their entries, the bytes they hold, the byte budget
		struct CacheStats { size_t entries = 0, bytes = 0, budget = 0; };
		CacheStats cacheStats() const;
		// background work (the Wi-Fi scan, joining a network): true when something changed and wants a frame
		bool update(double nowMs);
		// ms until update() has something to do, -1 nothing pending
		int nextWake(double nowMs) const;
		int pageWake(double nowMs) const;	// (the pages' own)
		// run commands at once instead of in the background (the headless test)
		void setSync(bool on) { sync = on; }

		// a notification over the screen being drawn (between the backend's beginScreen and endScreen): a banner across
		// the top as the toasts' (one look for all of them), its sign in the accent's square, a title and a line or
		// two. notice: the battery at percent in the square; banner: sign 1 a tick, 2 a cross, 3 an exclamation mark
		void notice(const std::string& title, const std::string& body, int percent);
		void banner(const std::string& title, const std::string& body, int sign, uint32_t accent);
		// the volume or brightness keys' level: a small bubble near the bottom of the panel, its label, the percent and
		// a bar (drawn like notice)
		void level(const std::string& label, int percent);
		// Parental controls' play time left today (minutes, rounded up), as a pill centred on (cx, cy) on the top
		// screen, over every theme's status bar: in the accent, red for the last 5 minutes; "20 min" and no "left" when
		// it wouldn't fit in room
		void timeLeftPill(long minutes, float cx, float cy, float room = 640);
		// a pop-up along the top of the top panel in ROCKNIXDS's look (the RetroAchievements account check's result);
		// the host draws it over the top panel while Settings is open
		void drawToast(double nowMs);
		// banana-ui's own arguments for drawing a theme's picture headless (--assets, --banana, --systems, --roms)
		std::string thumbArgs;
		// the same pop-up for the menu (Settings closed): the host's own message ("i" sign, the accent colour)
		void popup(const std::string& l1, const std::string& l2);

	private:
		struct Item
		{
			std::string section, icon, label, help;
			std::string mirror;						// a hotkeys page's L2 to R3 (INFO): the row whose value it shows
			std::string inherit;					// a system's own (Other systems > the system): the general row's key,
													// whose value its first choice, "Same as all", follows (no line kept)
			std::string file, key;					// where it is kept ("" for the special ones)
			std::vector<std::string> names, values;	// shown, stored
			std::vector<std::string> hints;			// what each option does, a short line (optional; the top screen)
			std::string def;						// the value shown while the file has none, when it isn't the first choice
			int at = 0;
			enum Kind { CHOICE, BRIGHTNESS, VOLUME, INFO, ACTION, PAGE } kind = CHOICE;
		};
		rnds::Backend* be;
		std::string assets, data;
		float s;
		bool light = false, mOpen = false;
		std::vector<Item> items;
		std::string langHelp;	// (the Language row's help: who translated each)
		std::string coreSig;	// the RetroArch cores installed when the rows were made (coreSignature)
		int sel = 0, top = 0, armed = -1;			// armed: an action waiting for its second A
		// the groups (the items' sections, in order): Settings opens on a grid of them, as the in-game menu's main page;
		// A opens one's list, B goes back to the grid
		std::vector<std::string> groups;
		std::map<std::string, std::string> groupIcon;	// a section's icon: its first row's as build adds them, whatever ORDER puts first
		int gsel = 0;
		bool inGroups = true;
		int groupOf(int item) const;			// the group an item is in
		int groupStart(int g) const, groupEnd(int g) const;	// its items: [start, end)
		std::string groupHint(int g, int names = 2) const;	// what is in it, for its tile (its first rows' names)
		// a section's place: the tile's section down to its own, through the rows that open each subpage
		// (Nintendo DS, SuperDrastic, SuperDrastic hotkeys); a tile's section alone
		std::vector<std::string> sectionPath(const std::string& section) const;
		const Item* itemByKey(const std::string& key) const;	// the first row with that key, or none
		Result pressGroups(Key k);
		void renderGroups();
		bool downOnRow = false;
		float downX = 0, downY = 0;
		std::string about, wifiInfo, ip;
		// System > About's facts, a label and its value each, for the top screen while the row is on (refreshInfo)
		std::vector<std::pair<std::string, std::string>> aboutFacts;

		// the Wi-Fi pages: the networks around, and the keyboard for a password (settings-wifi.cpp)
		enum Page { LIST, NETWORKS, KEYBOARD, UPDATES, SETUP, GAME, ARTPICK, COLORS, BLUETOOTH, THEMES, CREDITS, PICKGAMES, FILES, BSHARE, SERVERS, SPEAKEREQ, SAVES, HOMESRV, ACHIEVEMENTS, TEXT, PIN, KIDGAMES } page = LIST;
		// Home server > Choose games: the server's games (banana-sync games), a system at a time, ticked to sync
		struct PickGame { std::string sys, key, title, failed; long long bytes = 0; bool on = false, there = false; };	// failed: why its download didn't come (Get games)
		std::vector<PickGame> pickGames;
		std::vector<std::string> pickSys;		// the systems' folders, by their names
		int pickLevel = 0, pickSysSel = 0, pickSel = 0, pickTop = 0;	// level 0: the systems, 1: a system's games
		bool pickLoading = false, pickDirty = false;
		std::string pickError;
		wifi::Job pickJob;
		// get: RomM's Get games, the same lists, A putting a game on the download list (banana/homesync-get.txt, which
		// any sync takes games off as they come) and starting a sync; on: waiting on that list
		bool pickGet = false;
		double pickPoll = 0;
		// query: Get games' search (Y), the titles holding it; from the systems, every system's (pickSysSel -1)
		std::string pickQuery;
		// asked: the games A put on the list on this visit; restarted: those a sync has been started again for, once
		// each, when one ended without reading the list after they were asked for (wasSync: a sync ran at the last look)
		std::set<std::string> pickAsked, pickRestarted;
		bool pickWasSync = false;
		std::string pickServer;	// the paired address pickAsked's games were picked for
		double getRestartAt = 0;
		bool pollGetRestart();
		// Get games' list as banana-sync keeps it on the card (banana/homesync-server-games.tsv): when the server listed
		// it, the file's time as last read, and a refresh (X) under way with the kept list still up
		double pickListedAt = 0;
		long long pickCacheMtime = -1;
		double pickCacheAt = 0;
		bool pickRefreshing = false;
		std::string pickCachePath() const;
		bool loadPickCache();
		std::string takePickRows(const std::string& text);	// banana-sync games' lines as the page's, the cursor kept; "" or why not
		void openPickGames(bool get);
		bool editGetList(const std::string& key, bool add);
		std::set<std::string> readGetList() const;
		bool gameOnCard(const std::string& rel) const;
		int getWaiting = -1;		// the Get games row's count (-1 not read yet)
		double getWaitingAt = 0;
		bool pollPickGames();
		Result pressPickGames(Key k);
		void renderPickGames();
		// Home server > Saves: each game with a conflict, a held save, or kept copies; what can be done with it (by
		// banana-sync's saves, resolve and restore)
		struct SaveAct { std::string label, args; };
		struct SaveGame { std::string rel, tag, detail; std::vector<SaveAct> acts; };
		std::vector<SaveGame> saveGames;
		std::string savesOpen;	// the game open at level 1, by its save: the list is rebuilt after each choice
		int savesLevel = 0, savesGame = 0, savesSel = 0, savesTop = 0;	// level 0: the games, 1: one game's
		bool savesBusy = false, savesAct = false;	// savesAct: what is running is a choice, not the list
		std::string savesMsg;
		wifi::Job savesJob;
		void openSaves();
		void savesRun(const std::string& args, bool act);
		bool pollSaves();
		Result pressSaves(Key k);
		void renderSaves();
		void savePickGames();
		std::vector<int> pickList() const;		// the games of the system open (indices into pickGames)
		void stopSync();
		// System > Parental controls (settings_parental.cpp, parental.h): the PIN's keypad, to unlock Settings, or to
		// choose a new PIN (typed twice); and the Allowed games, a system at a time, ticked
		enum PinMode { PIN_UNLOCK, PIN_NEW, PIN_AGAIN } pinMode = PIN_UNLOCK;
		std::string pinTyped, pinFirst, pinNote;	// pinNote: the line under the prompt (a wrong PIN, two that differ)
		int pinSel = 0, pinFails = 0;
		double pinWaitUntil = 0;					// after 5 wrong PINs: none taken until then (wall clock, s)
		bool pinThenOn = false;						// the PIN chosen on the way to turning the controls on
		void openPin(PinMode m);
		Result pressPin(Key k);
		Result touchPin(float cx, float cy);
		Result pinKey(int key);						// 0-9 a digit, 10 delete, 11 OK
		void renderPin();
		struct KidGame { std::string sys, key, title; bool on = false; };
		std::vector<KidGame> kidGames;
		std::vector<std::string> kidSys;			// the systems, in the library's order
		int kidLevel = 0, kidSysSel = 0, kidRow = 0, kidSysRow = 0, kidTop = 0;
		bool kidDirty = false;
		void openKidGames();
		std::vector<int> kidList() const;
		Result kidSet(bool on);						// Select all (true) or Deselect all: every game, or the system's
		Result pressKidGames(Key k);
		Result touchKidGames(float cx, float cy);
		void renderKidGames();
		// System > Credits: the people who made this version, from the image's /etc/banana/credits.txt ("[Section]",
		// then "Name = Title" lines; BANANA_CREDITS another file, the host's tests). Never the card's: they belong to the
		// build. No file, or nothing in it: no row
		struct Credit { std::string section, name, title; };
		std::vector<Credit> credits;
		int crSel = 0, crTop = 0;
		static std::vector<Credit> readCredits();
		void openCredits();
		Result pressCredits(Key k);
		void renderCredits();
		// the credits list's lines: a section's heading, then its names (index into credits; -1 - section for a heading)
		std::vector<int> crLines;
		// Look & sound > Theme, A: the themes as a gallery, each a picture of its home screen (the theme's own
		// "preview", else drawn by banana-ui itself, headless, once per theme file, kept in banana/themes/.thumbs)
		std::vector<std::string> thNames, thValues;
		int thSel = 0, thTop = 0;
		wifi::Job thumbJob;
		std::map<std::string, rnds::TexPtr> thumbTex;	// by file (with its time: a picture made again is read again)
		double thumbPoll = 0;
		void openThemes();
		Result pressThemes(Key k);
		Result touchThemes(float cx, float cy);
		void renderThemes();
		std::string thumbFile(const std::string& value, bool bottom) const;
		rnds::TexPtr thumb(const std::string& value, bool bottom);
		void startThumbs();
		// the game page (X on a DS game in the library): its emulator, this game only (banana/nds-per-game.conf, read by
		// run-nds: "<ROM file name> = superdrastic|bananads", no line = Settings > Nintendo DS > Emulator)
		// the game page (X on a DS game): its own emulator and shader, each "As in Settings" (index 0) or a choice
		std::string pgTitle, pgRom;
		int pgRow = 0, pgTop = 0, pgEmu = 0, pgShader = 0, pg3d = 0, pgMic = 0, pgRes = 0, pgTiming = 0, pgCpu = 0;	// (pg3d, pgMic, pgRes, pgTiming, pgCpu: 0 as in Settings)
		bool pgNds = true;
		enum PgRow { PG_EMU, PG_SHADER, PG_3D, PG_MIC, PG_NAME, PG_SORT, PG_ART, PG_DELETE, PG_RES, PG_TIMING, PG_CPU, PG_ACH, PG_GUIDE, PG_ART_TOP, PG_ART_BOTTOM, PG_GBA, PG_SYNC, PG_RA = 32 };
		int pgGba = 0;	// a Game Boy Advance game's own emulator (PG_GBA, with GBA DS on the card): 0 as the list, GBA_EMUS
		// Save sync (paired with RomM): off keeps this game's saves on this handheld, its line "<system folder>/<ROM file
		// name>" in banana/homesync-local.txt, which banana-sync reads
		std::string pgLocalKey;
		bool pgLocal = false;
		bool setSaveLocal(const std::string& key, bool local);
		// another system's game (X on it): its system page's rows for this game only (PG_RA + the index), each "Same as
		// system" first: banana/ra-per-game-<name>.conf, "<system>/<ROM file name> = <value>" (run-retroarch's pg)
		struct PgRa { std::string label, head, help, file; std::vector<std::string> names, values; int at = 0; };
		std::vector<PgRa> pgRa;
		std::string pgRaKey;
		bool pgDelAll = false, pgDelArmed = false;	// Delete game: its saves, states and art too; A pressed once
		std::string pgPath;	// the game's file (Box art: banana-scrape --match)
		std::string pgScraped;	// the game's title without its own name (the page's name compares with it)
		std::string pgSystem;	// the game's system id (the Achievements row's console)
		std::string pgAchValue;	// the Achievements row's value: "12 / 40" from the card's cache, else "Show the list"
		// the game's guide (#203): a text file beside it with its name (<name>.txt or .md), read in the reader; "" none
		std::string pgGuide;
		// ---- the Achievements page (settings_achievements.cpp): a game's whole list from RetroAchievements, read-only.
		// The loader (achievements.h) does the hashing and the network on its threads; the page draws its snapshots
		std::shared_ptr<ach::Loader> achLoader;
		int achSel = 0, achTop = 0, achSeen = -1;
		std::map<std::string, rnds::TexPtr> achTex;	// badge textures by name (name_lock: the greyed one)
		void openAch();
		Result pressAch(Key k);
		Result touchAch(float cx, float cy);
		void renderAch();
		std::string achCacheDir() const { return data + "/cache/ra"; }
		std::string achBadgeDir() const { return data + "/cache/ra-badges"; }
		// the list's pieces, shared with the game panel's list: a row (badge, title, description in up to descLines
		// lines, points, when or Locked), the header's line, an item's state line, a state's sentence
		void achRow(const SPal& p, const ach::Item& it, float y, float h, int descLines, bool on, const rnds::TexPtr& badge);
		rnds::TexPtr achBadge(const std::string& file, std::map<std::string, rnds::TexPtr>& texs);
		static std::string achCounts(const ach::List& l);
		static std::string achStatus(const ach::Item& it);
		static std::string achDate(long long t);
		static std::string achAsOf(const ach::List& l);
		static std::string achStateText(ach::Loader::State st);
		static std::string achPoints(unsigned n);
		void achPlaceholder(const SPal& p, bool unlocked, float x, float y, float size);	// a badge not there (yet)
		bool pgArtDone = false;
		bool pgArtPicked = false;	// a screen's cover changed on the page: the library read again when it closes
		int pgArtTop = 0, pgArtBottom = 0;	// the game's own cover for each screen: GAME_ART_VALUES (0 as for its system)
		std::string pgArtTopOf, pgArtBottomOf;	// what "As for <system>" means now (its system's or all games')	// a cover fetched on the page: the library read again when it closes
		std::vector<PgRow> pgRows;
		std::vector<std::string> pgShaderNames, pgShaderValues;
		std::string gameEmulator(const std::string& rom);
		void setGameEmulator(const std::string& rom, const std::string& emu);
		std::string perGame(const std::string& file, const std::string& rom);
		void setPerGame(const std::string& file, const std::string& rom, const std::string& value);
		Result pressGame(Key k);
		Result touchGame(float cx, float cy);
		void renderGame();
		// the keyboard types a text for a purpose: a Wi-Fi password, or an account's name or password
		// (banana/accounts.conf: RetroAchievements for DraStic and RetroArch, ScreenScraper for the scraper to come)
		enum Entry { ENTRY_WIFI, ENTRY_RA_USER, ENTRY_RA_PASS, ENTRY_SS_USER, ENTRY_SS_PASS, ENTRY_IGDB_ID, ENTRY_IGDB_SECRET, ENTRY_SMB_USER, ENTRY_SMB_PASS, ENTRY_GAME_NAME, ENTRY_GAME_SORT, ENTRY_ART_SEARCH, ENTRY_DS_NAME, ENTRY_SEARCH, ENTRY_HS_ADDR, ENTRY_HS_CODE, ENTRY_HS_URL, ENTRY_HS_PORT, ENTRY_HS_NAME, ENTRY_HS_SLOT, ENTRY_BETA_PASS, ENTRY_GET_SEARCH, ENTRY_FOLDER, ENTRY_RENAME, ENTRY_BSHARE_PIN, ENTRY_BSHARE_MYPIN, ENTRY_SERVER } entry = ENTRY_WIFI;
		std::string entryTitle, entrySub;
		std::string entryHelp;		// what the keyboard is for, when the purpose says it itself (Files' names, Bshare's PINs)
		size_t entryMax = 63;		// the longest text (Wi-Fi's 63; a path or an address is longer)
		Page entryBack = NETWORKS;
		void startEntry(Entry e, const std::string& title, const std::string& sub, Page back, const std::string& start = "");
		Result finishEntry();
		bool urlKeys() const;		// the keyboard's symbols are an address's pieces (RomM's address)
		std::string account(const char* key);
		std::string shareUser();
		static void popChar(std::string& t);
		std::string smbNewUser;	// the sharing name typed, kept with the password (both at once, or neither)
		std::string dsName();
		void setDsName(const std::string& name);
		std::string sharePassword();
		// the RetroAchievements account typed in the setup, checked with the server at once (on a thread: libcurl)
		struct RaCheck { std::mutex mu; bool done = false; int kind = 0; std::string l2; };	// kind: 1 ok, 2 refused, 3 no network
		std::shared_ptr<RaCheck> raCheck;
		void startRaCheck(const std::string& user, const std::string& pass, const std::string& token = "");
		std::string toast1, toast2;
		uint32_t toastAccent = 0;
		int toastIcon = 0;			// 0 "i", 1 a tick, 2 a cross
		double toastUntil = 0;
		void toast(const std::string& l1, const std::string& l2, uint32_t accent, int icon, double ms);
		void drawPopup();
		// the first-time setup (owner, 2026-10-27: "one thing at a time"): a slide per step, each a title, what it is
		// for, the result so far and its choices (bottom panel), B back and A on a choice, START past it. Run once after
		// the installation (banana/setup-done written at the end) and from Settings > System > First-time setup
		enum Slide { SL_LANG, SL_WIFI, SL_TZ, SL_NAME, SL_RA, SL_ART, SL_DONE };
		enum SetupAct { SA_NEXT, SA_SKIP, SA_LANG, SA_NETWORKS, SA_TEST, SA_TZ, SA_NAME, SA_RA, SA_RACHECK, SA_ART, SA_FINISH, SA_WAIT };
		struct Choice { std::string label, value; SetupAct act; };
		std::vector<Slide> slides;
		std::vector<bool> wskipped;		// the slides passed with Skip (the summary says so)
		bool wizard = false, wizardBoot = false, setupEnded = false;
		int wsel = 0, wpick = 0;		// the slide, the choice picked on it
		int langAt = -1;				// the Language slide's choice (saved with Next: a change restarts the menu)
		// Wi-Fi's test (wifi test: connected with an address, the internet, the clock), its lines as they come in
		// runDir/wifi-test; -1 not known yet, 0 failed, 1 fine
		wifi::Job testJob;
		int tLink = -1, tNet = -1, tTime = -1;
		std::string tIp, tSsid;
		bool testing = false, testAfterJoin = false, autoTested = false, raAuto = false;
		bool statusKnown = false;		// the Wi-Fi status has come in since the setup opened
		double testPoll = 0;
		void startTest();
		bool pollTest();				// true when something to show changed
		// the RetroAchievements check as the slide shows it: 0 not checked, 1 logged in, 2 refused, 3 no answer
		int raKind = 0;
		std::string raLine;
		void openSetup(bool boot, const std::string& at);
		void setupGo(int slide);
		std::vector<Choice> setupChoices();
		Result setupAct(SetupAct a);
		Result pressSetup(Key k);
		void renderSetup();
		void setupDone();
		static const char* slideKey(Slide s);
		std::string wifiTool, wifiConf;
		bool sync = false;
		wifi::Job scanJob, statusJob;
		wifi::Job volJob;			// the Volume row's level (the volume script), read as Settings opens without waiting on it
		bool volPending = false;	// its answer still to be shown (a press on the row first: the press's level stays)
		// the game page's Box art (#28): the names banana-scrape --search found for the words typed, one picked, and
		// banana-scrape --match fetching its pictures
		wifi::Job artJob;
		std::vector<std::string> artNames;
		int asel = 0, atop = 0;
		bool artMatching = false;
		std::string artWords;
		void saveGameRows();
		bool pgChanged = false;	// a DS row changed (and kept) since the game page opened
		Result pressArt(Key k);
		Result touchArt(float cx, float cy);
		void renderArt();
		std::string scrapeTool() const;
		// Screen colours (#N3): the values being tried (drawn in software over the test pattern of the screen they
		// correct; the hardware table is off while the page is up) and the pattern shown
		ScreenColors colEdit, colSaved;
		int colRow = 0, colPattern = 0;
		void openColors();
		Result pressColors(Key k);
		Result touchColors(float cx, float cy);
		void renderColors();
		void colorsPattern(int screen, float y0, float h);
		// Speaker EQ: what is being tried (playing already: the plugin follows the file) and what was kept; the
		// profiles Profile offers, read when the page opens
		speakereq::State eqEdit, eqSaved;
		std::vector<speakereq::Choice> eqChoices;
		int eqRow = 0;
		std::string eqText;				// what the plugin was given last (the curve drawn is its)
		std::vector<double> eqCurve, eqProfCurve;	// eqText's curve and the profile's own, at the graph's frequencies (dB)
		// what each slider shows: the curve's level at its frequency (the profile with the changes made to it), and the
		// profile's own there (the tick on its track)
		double eqBand[speakereq::BANDS] = {}, eqBandProfile[speakereq::BANDS] = {};
		std::string eqShare() const { return speakereq::shareDir(assets); }	// (/usr/share/banana/speaker-eq)
		void openEq();
		void eqLive(const speakereq::State& s);
		Result pressEq(Key k);
		Result touchEq(float cx, float cy);
		void renderEq();
		std::vector<wifi::Network> nets;
		wifi::Status wstat;
		bool scanning = false, scannedOnce = false, wifiEnabled = true;
		int nsel = 0, ntop = 0;
		std::string joining, message;	// the network being joined; the last thing to tell
		std::string failed;				// the last network that couldn't be joined: A on it asks for the password again
		double joinStart = 0, nextStatus = 0, nextScan = 0, now = 0;
		wifi::Network target;			// the network the keyboard is for
		std::string pw;
		int kcol = 0, krow = 1, layer = 0;	// the keyboard's selection (column 0..9, row 0..4), lower / upper / symbols

		// the updates page: the packages in banana/updates on the card, one being applied (settings-update)
		struct Pkg { std::string path, version, board; };
		std::vector<Pkg> pkgs;
		int usel = 0;
		std::string ustatus;			// the updater's status line ("writing 42%", "done 0.2.0", "failed: ...")
		bool applying = false, updated = false;
		// the install's own screen: from A on a package (or Install) until the result is read (QA: a single line on
		// the top panel was all that showed the install, while the package list stayed on the bottom one)
		bool installView = false;
		std::string installVersion;
		void renderInstall();
		double nextStatus2 = 0;
		std::string slot, version, board;
		void openUpdates();
		void listPkgs();
		// the owner's request (2026-10-27): old update packages can go from the card. Y on a package deletes it, X removes
		// every package not newer than the version running now (each after a second press); only banana/updates' own
		// .update.tar files, never while a slot is being written or a download runs
		bool pkgOld(const Pkg& k) const;			// not newer than the running version (the same one included)
		int oldPkgs(long long* bytes) const;		// how many of those, and their size
		bool deletePkg(int i);
		int deleteOldPkgs();
		void pollUpdate();
		void startApply(int pkg);
		Result pressUpdates(Key k);
		void renderUpdates();
		// over the air (#69): the update script's check (the newest release on GitHub for this board, its answer kept
		// in banana/updates/.check) and its download (a process of its own, which goes on when the page is left: its
		// line in /run/banana/update-download, polled). The page's first row is the online one, the packages follow.
		struct Online
		{
			std::string state, lastState, current, latest, file, notes, error, board, preSetting, channel;
			bool pre = false;
			long long size = 0, checked = 0;
		};
		Online online;
		wifi::Job checkJob;
		std::string dlLine;				// "downloading <bytes> <total>", "verifying", "ready <package>", "failed: ..."
		bool downloading = false;
		double dlStarted = 0, nextDl = 0;
		int utop = 0;					// the page's first row shown
		std::string updateTool, runDir, updatesDir;
		std::string backlightDir, volumeTool;	// /sys/class/backlight and the volume script (the tests name their own)
		double nextLevels = 0;		// when the open Volume and brightness rows look at their levels again (#362: the keys change them)
		bool levelsShowing() const;
	public:
		std::string levelsLine() const;	// the Volume and brightness rows' steps, for the test script's "levels"
	private:
		void readOnline();
		void pollDownload();
		void startCheck();
		bool checkDone();				// the check's answer taken (true when there was one)
		void startDownload();
		bool onlineNewer() const;		// the last check found a newer version for this board
		int onlinePkg() const;			// that version's package among pkgs (downloaded), or -1
		long long partialBytes() const;	// how much of it an unfinished download left in banana/updates/.partial
		std::string onlineRow(std::string& tag, std::string& act) const;
		Result pressOnline();
		// the beta channel (the page's second row): test builds from the BananaOS site's password-protected folder
		// instead of GitHub. The password typed once, checked with the site by the update script (beta-login, the
		// password on its stdin: never on a command line), kept on the card for the script alone (banana/updates/.beta)
		wifi::Job betaJob;
		bool betaOn() const;
		bool betaKept() const;					// the beta password on the card (on or only turned off)
		std::string betaRun(const char* what);	// update beta-on / beta-off / beta-forget			// the password is there: check and download ask the beta server
		bool betaDone();				// the password check's answer taken
		Result pressBeta();
	public:
		std::string updateState() const;	// the page as text (the headless test's "upstate")
		void typeText(const std::string& t) { if (page == KEYBOARD) pw += t; }	// (the headless test: text typed at once)
	private:

		// Bluetooth (Settings > Network > Bluetooth > Bluetooth devices): the devices known and found, paired, connected, through
		// the bluetooth script (BANANA_BLUETOOTH: the test's stand-in)
		std::string btTool;
		wifi::Job btListJob, btScanJob, btActJob;
		std::vector<bt::Device> btDevs;
		int bsel = 0, btop = 0;
		bool btScanning = false, btScanned = false, btEnabled = false;
		std::string btBusy, btBusyName, btVerb;	// the device a pair / connect / ... is running for, its name, the verb
		double btNextList = 0;
		bool btOn() const;
		bool btUpdate();	// (update's part: the jobs' answers) true when something changed
		void btSetOn(bool on);
		void openBluetooth();
		void btScan();
		void btAct(const char* verb, const bt::Device& d);
		Result pressBluetooth(Key k);
		Result touchBluetooth(float cx, float cy);
		void renderBluetooth();
		std::string btRow() const;	// the Bluetooth devices row: what is connected

		bool wifiOn() const;
		void openNetworks();
		void startScan();
		void pollStatus();
		void markNetworks(const std::string* selected = nullptr);
		void join(const wifi::Network& n, const std::string& password);
		Result pressNetworks(Key k);
		Result pressKeyboard(Key k);
		Result touchNetworks(float cx, float cy);
		Result touchKeyboard(float cx, float cy);
		Result keyboardKey(int row, int col);
		void renderNetworks();
		void renderKeyboard();
		void bars(int n, float x, float y, const rnds::Color& on, const rnds::Color& off);
		void lock(float x, float y, const rnds::Color& c);
		// (upper, ls: the style the text is drawn in, as text() takes them: measured otherwise, a label in capitals and
		// letter-spaced ran past its width)
		std::string fit(const std::string& t, bool medium, float size, float width, bool upper = false, float ls = 0);
		std::string fitEnd(const std::string& t, bool medium, float size, float width, bool upper = false, float ls = 0);	// "..." and the end that fits

		std::shared_ptr<rnds::Font> R, M;
		std::string fontDir;		// Inter's TTFs (the Carts theme)
		bool cleanFonts = false;
		std::string fontsLoaded;	// the fonts R and M are (setVariant): a user theme's, or "carts"
		std::string drawnLook;	// what the cache's pictures were drawn for (setVariant): the same look again keeps them
		// what the pages draw, by what it is (a box's kind and size, a line's text and style, an icon): its texture, and a
		// line's width. A line only measured (a value's width, a name too long for its row, which fit() cuts) is laid out,
		// not drawn: its bitmap is made when something draws it. After each frame (render(), gameRender()) the least
		// recently used go while the cache holds more than its budget (evict): Files lists any number of names
		struct Cached { rnds::TexPtr tex; int ox = 0, oy = 0; float w = 0; bool drawn = false; size_t bytes = 0; uint64_t used = 0; };
		std::map<std::string, Cached> cache;
		uint64_t frame = 0;					// render()'s count: an entry's used is the last frame that drew or measured it
		size_t cacheBytes = 0, budget = 0;	// what the entries hold; CACHE_1X at this scale
		std::map<std::string, Cached>::iterator put(const std::string& key, Cached c, const rnds::Bitmap& b);
		Cached& keep(std::map<std::string, Cached>::iterator it) { it->second.used = frame; return it->second; }
		void evict();
		void renderPage();	// render()'s frame: the page open
		void gameFrame();	// gameRender()'s frame: the game panel, a companion's view or the tiles

		void build();
		void loadAll();						// every row's value read from its file
		void load(Item& it);
		Result change(int dir);
		// the language switch asked first (owner: "Are you sure?"), in the language now and the one picked, No first:
		// langAsk the picked choice's index on the Language row (-1: not asking), langYes the button on
		int langAsk = -1;
		bool langYes = false;
		// the language list (2026-11-04, owner: "a list instead of left or right"): the Language row and the setup's
		// language slide open it; UP/DOWN pick, A takes it (Settings: then asked first, as before; the setup: the slide's
		// pick), B leaves it. langPick: the row picked, -1 closed
		int langPick = -1, langTop = 0;
		bool langPickSetup = false;
		std::vector<lang::Info> langList;
		void openLangPick(bool setup);
		Result pressLangPick(Key k);
		void renderLangPick();
		void loadCjkFont();
		bool rawText = false;	// text() draws the string as it is (not through the menu's language): the other language's
		// while one is alive, text() and fit() draw names as they are: a game's, a file's, a network's, a device's
		struct AsNamed
		{
			Settings& s; bool was;
			explicit AsNamed(Settings& x, bool on = true) : s(x), was(x.rawText) { s.rawText = was || on; }
			~AsNamed() { s.rawText = was; }
			AsNamed(const AsNamed&) = delete;
			AsNamed& operator=(const AsNamed&) = delete;
		};
		bool cjkLoaded = false;
		Result pressLangAsk(Key k);
		void renderLangAsk();
		// the same question's look for 4x (owner: it runs hot and drains the battery): asked before a DS 3D resolution
		// is set to 4x, the Settings row (1) or a game's own (2); hotAt the value it would get, hotOld the one kept
		int hotAsk = 0, hotAt = 0;
		bool hotYes = false;
		std::string hotOld;
		Result pressHotAsk(Key k);
		void renderHotAsk();
		// the questions' bottom panel: a line, then No and Yes (each its words in the menu's language, and a second line
		// under it when there is one), B Back and A OK; and a tap on it: -1 nothing, 0 the other button picked, 1 OK
		void askButtons(const std::string& title, const std::string& no1, const std::string& no2, const std::string& yes1,
			const std::string& yes2, bool yes);
		int askTouch(float cx, float cy, bool& yes);
		Result resetApply(bool emulator);	// the Reset rows: schema defaults written, live bits applied, rows reloaded
		void save(const Item& it);
		void refreshInfo();

		// drawing, in CSS px of a 640x480 panel
		float X(float v) const { return v * s; }
		// motion: the list's highlight and scroll ease toward sel and top (in rows), the groups' highlight toward gsel
		// (column and row); advanced at each render by the time since the last one
		float aPick = -1, aTop = -1, aCol = -1, aRow = -1;
		int aGroup = -1;
		double aLast = 0;
		bool aMoving = false;
		void advance();
		// box art: banana-scrape runs on its own and says how far it got in /run/banana/scrape.status
		std::string scrapeLine;				// that file's line, as last read
		double scrapeNext = 0;
		bool libChanged = false;
		bool scraping() const { return scrapeLine.compare(0, 8, "running ") == 0; }
		bool pollScrape(double nowMs);		// true when the line changed
		void startScrape();
	public:
		// a download or unpacking brought files: box art for the new games (the ones without; Wi-Fi on, none running),
		// so their covers and logos come by themselves. True when it started
		bool artForNewGames();
		// with Settings closed: that box art's run followed (the library read again once it's done: takeLibraryChanged)
		void followArt(double nowMs) { if (scraping()) pollScrape(nowMs); }
	private:
		std::string artShort() const;		// Look & sound's row: "410 of 530 games", "None yet", "120 / 530"
		std::string scrapeShort() const;	// for a row: "Not yet", "120 / 530", "410 of 530 found", "No connection"
		// home server sync (Network > Home server): banana-sync runs on its own and says how far it got in
		// /run/banana/sync.status; the pairing is in banana/romsync.json
		std::string syncLine;				// that file's line, as last read
		double syncNext = 0;
		std::string hsUrl, hsName, hsKind;	// the server being paired with
		int hsStep = 0;						// pairing: 0 not, 1 looking on the LAN, 2 asking an address, 3 banana-sync pair running,
											// 4 asking RomM's address (probe --romm), 5 reading its certificate
											// (cert), 6 keeping the one its owner trusted (trust)
		wifi::Job hsJob;
		wifi::Job nameJob;	// banana-sync rename, from the Device name row
		wifi::Job forgetJob;	// banana-sync forget, from Forget this server
		pid_t hsPairGroup = 0;	// the pairing running: its process group (banana-sync and the sh before it), what B stops
		static bool groupAlive(pid_t p);	// a process group with a process still running in it (a zombie is gone)
		pid_t syncGroup = 0;	// the process group of the sync the menu started, until its first line replaces the menu's own
		pid_t hsStopGroup = 0;	// a pairing stopped, its group not gone yet: the next one waits for it
		double hsStopAt = 0;	// (when it was stopped: SIGKILL after 5 s)
		bool hsStopKilled = false;
		bool hsStopping = false;	// a pairing asked for while that one ends: started once it has
		std::string hsStopCode;	// (its code, "" for the device flow)
		std::string hsPrevSync;	// the status line a pairing replaced (the last sync's), put back when it doesn't pair
		bool syncing() const { return syncLine.compare(0, 8, "running ") == 0; }
		bool pollSync(double t);			// true when something to show changed
		bool pollSyncStatus(double t, bool force);	// sync.status read (also with Settings closed); true when its line changed
		bool syncLineFresh = false;
		double hsRowsAt = 0;	// the next look at whether the Home server rows are still the pairing's	// a new status line pollSync hasn't yet handled (the pairing screen's)
		bool hsTurnAutoOn();	// a first pairing's: Auto sync on when it was off (true: it was)
		bool hsWasPaired = false;	// a server was paired already when the pairing running began
		double hsGoneAt = 0;		// when RomM's pairing was first seen with no process left and no last word (0: not)
		bool hsTurnLaunchOn();
		bool hsSlotsKept();			// the paired RomM keeps save slots (5.4 and newer, as the pairing found it)
		std::string hsSlot();		// the slot saves sync with, as Settings names it: autosave unless a custom one
		std::string slotShown = "autosave";	// (the Save slot row's value, read when the page is built and when it is set)	// a RomM 5.4 pairing's: Sync before playing on when it was off (true: it was)
		bool startSync(bool gamesOnly = false);	// (true: a sync was started, or waits for Wi-Fi coming back to start; gamesOnly: Get games' downloads alone)
		void runSync();
		// Sync now as Wi-Fi comes back (pressed as the lid opens, before it has an address): waited for until this time
		// (the menu's clock, 0 not waiting), as the sync before a game waits; wifiFacts: wlan0's state, the headless
		// tests' "wifi" in place of the device's
		double syncWifiUntil = 0;
		bool syncGamesOnly = false;	// the sync started (or waiting for Wi-Fi) is Get games' own, sync --games-only
		std::function<gamesync::WifiFacts()> wifiFacts;
		bool pollSyncWifi();
		void startPairing();
		pid_t hsRun(const std::string& args);	// banana-sync <args> in the background (its process group, 0 if unknown)
		// banana-sync with this card's root, pairing and settings, then args, as one sh command line (the Sync row's
		// runs, the Saves page's and the games to choose from all start it so)
		std::string syncCmd(const std::string& args) const;
		std::string syncShort() const;		// for the Sync now row: "Not yet", "12 / 300", "Done", "Didn't work"
		std::string homeServer() const;		// the paired server's name, "" when none
		std::string hsBackend() const;		// the paired server's kind: "romm", "romhost", "" when none
		mutable std::string hsPaired, hsPairedKind, hsPairedUrl, hsPairedName;
		mutable int hsConflicts = 0, hsHeld = 0;	// the paired server's saves to settle and held back (romsync.json)
		std::string hsSettleShort() const;		// "1 conflict, 2 held", "" for none
		mutable std::string hsPairedSig;	// romsync.json as last read (inode, size, time), "" to read it again
		std::string hsRowsFor = "?";		// the kind the Home server page's rows were made for (build())
		void hsRebuild();					// the rows made again for the kind paired now, the cursor on the same row
		// Home server, the pages of its own (settings_homesrv.cpp): RomM or Romhost chosen, RomM's address (protocol,
		// address, port, certificate check), and RomM's pairing screen (its code, the page that approves it as a QR code)
		enum HsView { HS_CHOOSE, HS_FORM, HS_PAIR } hsView = HS_CHOOSE;
		int hsSel = 0;
		bool hsHttps = true;
		std::string hsHost, hsPort, hsPath;	// RomM's address as typed, in parts (hsPort "": the protocol's own)
		std::string hsMsg;					// the form's or the pairing screen's last word
		std::string hsCause, hsMoved;		// why the address failed (probe's word), and where a redirect went
		std::string hsNote;					// said on the pairing screen too (a RomM before 5.4)
		std::string hsCode, hsVerify;		// RomM's code and the page that approves it
		double hsExpires = 0;				// when the code runs out (the menu's clock)
		int hsShownSec = -1;				// the second the countdown last drew
		bool hsDone = false;				// paired: the pairing screen says so, A goes on
		rnds::TexPtr hsQr;					// the QR code of hsVerify, made for hsQrFor at hsQrPx a module
		std::string hsQrFor;
		int hsQrPx = 0, hsQrSize = 0;
		void openHome(HsView v);
		Result pressHome(Key k);
		Result touchHome(float cx, float cy);
		void renderHome();
		std::string hsBase() const;			// the form's parts as one base URL
		void hsSetAddress(const std::string& typed);	// a URL typed (or pasted) into the parts
		void hsConnect();					// probe --romm on the form's address
		// a certificate nothing vouches for, shown for its owner to trust or not (Y on the form's error): what banana-sync
		// cert read, asked about over the form until A (banana-sync trust, then Connect again) or B
		bool hsCertAsk = false;
		std::string hsCertFor, hsCertSubject, hsCertIssuer, hsCertDates, hsCertPrint;
		void hsReadCert();
		void hsCertRead(const std::string& out);
		void hsCertTrusted(const std::string& out);
		bool hsBusy() const { return hsStep >= 4; }	// the form waiting on banana-sync: its rows don't answer
		bool hsTrusts(const std::string& origin) const;	// whether that server's certificate was trusted by hand
		void hsProbed(const std::string& out);
		void hsRommFound(const std::string& url, const std::string& ver, bool old);	// a probe's RomM, about to be paired
		void hsStartPair(const std::string& code);	// banana-sync pair --romm (no code: the device flow)
		void hsPairLine(const std::string& ln);	// a line of the status file while RomM pairs
		void hsCancelPair();				// the pairing running stopped (its process group)
		bool hsPollStopped();				// a pairing stopped, once gone: the last sync's line back, a pairing waiting started
		void hsPutBackSync();				// the last sync's status line back over a pairing's own
		std::string hsWhy(const std::string& cause, const std::string& detail) const;	// probe's word, for a person
		void hsFailed(const std::string& kind, const std::string& detail);	// hsCause, hsMoved and hsMsg for a failure
		std::vector<int> hsFormRows() const;
		void syncBar(float x, float y, float w);
		std::string syncTool() const;
		void scrapeBar(float x, float y, float w);	// the progress bar and the game being fetched, while it runs
		struct RaWatch;							// the achievements: RetroArch's log and the server (settings.cpp)
		std::shared_ptr<RaWatch> raw;
		// Files (settings_files.cpp): its pages' state, the job copying, moving or deleting (fileops.h)
		struct Files;
		std::shared_ptr<Files> fm;
		std::string systemsConf = "/etc/banana/systems.conf", romRoot = "/data/roms";
		Result pressFiles(Key k);
		Result touchFiles(float cx, float cy);
		void renderFiles();
		bool updateFiles(double nowMs);
		int filesWake(double nowMs) const;
		Result finishFilesEntry();
		void sd2Scan();	// the sd2 script again (Files: a roms folder made on the second card is offered to the library)
		// Files and its servers' pages (settings_servers.cpp), each other's ways in. Files lists the servers beside the
		// cards and chooses a folder by its own navigation; a server's files copied wait in Files' clipboard
		struct RemoteClip
		{
			struct Item { std::string name; bool dir = false, link = false; int64_t size = -1; };
			std::string server, title, dir;	// the server's id and name, the folder the items are in
			std::vector<Item> items;
		};
		struct ServerInfo { std::string id, title, protocol, address; bool plainFtp = false; };
		void filesShow(const std::string& dir, const std::string& focus, bool actions);	// Files on a folder (its actions open)
		void filesRoot(const std::string& focus, const std::string& message);	// Files' list: "job", "server:<id>"; its settings: "add", "options"
		void pickFolder(int purpose, const std::string& start, const std::string& what);	// 1 a download's folder, 2 an unpacking's
		void setRemoteClip(const RemoteClip& c);
		// Files' servers (settings_servers.cpp): a server's folders, a download's or an unpacking's page, the job in the
		// background, a server's editor, the options; banana-fetch does the network and the unpacking (nas.h)
		struct Servers;
		std::shared_ptr<Servers> srv;
		Servers& servers();
		void serversRefresh();			// the servers' list and the job read again (Files opened)
		std::vector<ServerInfo> serverList();
		// the job in the background, for Files' list: false when there is none
		bool fetchJobRow(std::string& label, std::string& value, std::string& title, std::string& state, bool& warn);
		std::set<std::string> fetchParts();	// the .part files the job at work still writes (Files leaves them alone)
		void openServer(const std::string& id);
		void editServer(const std::string& id);	// "" a new one
		void openServerOptions();
		void openFetchJob();
		std::string pasteDownload(const RemoteClip& c, const std::string& dir);	// "" when its page opened, else why not
		void unpackArchives(const std::vector<std::string>& archives, const std::string& dir);
		void folderPicked(const std::string& dir);
		void pickCancelled();
		bool serversCardsChanged();
		Result pressServers(Key k);
		Result touchServers(float cx, float cy);
		void renderServers();
		bool updateServers(double nowMs);
		int serversWake(double nowMs) const;
		Result finishServersEntry();
		// Bshare (settings_bshare.cpp): its pages, reading banana-bshare's files in /run/banana
		struct Bshare;
		std::shared_ptr<Bshare> bs;
		Result pressBshare(Key k);
		Result touchBshare(float cx, float cy);
		void renderBshare();
		bool updateBshare(double nowMs);
		int bshareWake(double nowMs) const;
		Result finishBshareEntry();
		void closeBshare();
		void tick(float x, float y, const rnds::Color& c);	// a mark on a 2 px grid (a chosen file)
		void meter(float x, float y, float w, double fraction);	// a progress bar
		std::string gTitle, gSystem;
		bool gPsp = false;	// (gamePpsspp)
		int gScreen = 1, gFlash = -1, gDown = -1;
		// the States view (universal companion tier 0): slots 0-9 with their thumbnails; a slot tapped twice loads it
		bool gStates = false;
		int gSlotSel = -1, gSlotPick = -1;
		std::string gStateBase;			// <state dir>/<the game's name> (the dir found at each scan)
		std::string gStateRoot, gStateName;	// /data/states, the game's name
		struct StateFile { long long mtime = 0; rnds::TexPtr tex; };
		StateFile gStateFiles[10];
		double gStatesScan = 0;
		void gameStatesScan();
		void gameStatesFrame(const SPal& p);
		bool gTouch = true;
		bool gPanelDark = false;	// the game panel is dark under a light theme (retroarch_panel_theme): gameClose puts the theme back
		// the panel's on-screen keyboard (a computer's game: the C64's LOAD"*",8,1 with a finger on the bottom screen).
		// vkbd is the emulator's own keyboard (vkbd.h), made before the game started and gone after it; the Keys tile
		// opens the pages, a tap types the key into the game
		VirtualKeyboard* vkbd = nullptr;
		bool gKeysOpen = false;
		int gKeyPage = 0, gKeyShift = 0;
		std::string gKeyTyped;
		void gameKeysFrame(const SPal& p);
		void gameKeyTap(int code, bool shift, const char* label);
		double gFlashUntil = 0;
		int gSeen = -1;						// the watch's generation last drawn
		int awardsSeen = 0; bool wake = false;	// (gameWake)
		std::map<std::string, rnds::TexPtr> gBadges;	// badge textures by file
		// the panel's achievements list (the List button on the achievements box): the game's whole list in the panel, a
		// page of rows at a time; from the watch once the server answered, else the card's cache (the last one seen)
		std::string gSysId, gRomPath;
		bool gAchOpen = false;
		int gAchPage = 0;
		ach::List gAchCache;		// (read once as the list opens, while the watch has none)
		void gameAchOpen();
		void gameAchFrame(const SPal& p);
		ach::List gameAchList(int& state, bool& cached);	// what the list shows now
		static constexpr float GACH_Y = 80, GACH_PITCH = 72, GACH_H = 66;
		static constexpr int GACH_ROWS = 4;
		float gAchBtnX = 0, gAchBtnW = 0;	// the List button on the achievements box, as last drawn (0: none)
		gba::Panel gbaPanel;		// the GBA Pokémon companion's pages
		// the companion's switch (either companion): the icon on the menu's header, the button that switches
		std::vector<int> gCompKeys;	// (the buttons whose job is Companion: evdev codes, read at gameOpen)
		rnds::TexPtr gIconTex;
		int gIconBadge = -1;
		bool compOn() const;
		bool compCorner(float lx, float ly) const;	// (CSS px: the top-right corner, the icon's and Menu's place)
		void compIcon();
		void compToggle();
		void compMenu();
		void pager(const SPal& p, int page, int pages, const std::string& left);
		// a pager's back and on buttons, side by side (w x h each, gap between): drawn, greyed at the first and the
		// last page; a tap on them: -1 back, 1 on, 0 neither (each button's whole box and a little around it)
		struct PagerButtons { float x, y, w, h, gap; };
		static const PagerButtons PAGER;	// (the game companion's pages)
		void pagerButtons(const SPal& p, int page, int pages, const PagerButtons& b);
		int pagerStep(float lx, float ly, const PagerButtons& b) const;
		// the game companion's views: a page (gcomp::PageId) or GC_GAME (the panel's tiles); within a page, its screen
		// (a page longer than the panel is paged); a list's row opened (its fields in full); where the tabs and the
		// rows were drawn (for touch)
		enum { GC_GAME = gcomp::NUM_PAGES, GC_TABS = gcomp::NUM_PAGES + 1 };	// (GC_GAME: the menu)
		int gcView = 0, gcScreen = 0, gcScreens = 1, gcList = -1, gcRow = -1, gcLast = 0;	// (gcLast: the page the menu left)
		bool gcFightAtMenu = false;	// (a fight was on when the menu was shown: back to the page left, not Battle)
		bool gcBattle = false;
		float gcTabX[GC_TABS] = {}, gcTabW[GC_TABS] = {};
		struct GcHit { float y0, y1; int list, row; };
		std::vector<GcHit> gcHits;
		struct GcBlock { const gcomp::Widget* w; int part; float h; };	// a widget, or one of its rows/paragraphs
		void gcRender(const SPal& p);
		void gcTabs(const SPal& p);
		void gcMenuButton(const SPal& p);
		void gcRowView(const SPal& p);
		std::vector<GcBlock> gcBlocks(const gcomp::Page& pg, float width);
		void gcBlock(const SPal& p, const GcBlock& b, float x, float y, float w);
		std::string gcValue(const gcomp::Val& v, const std::string& enumName, const std::string& format) const;
		int wrapLines(const std::string& t, float size, float width);
		float num(const std::string& t, float size, float x, float top, const rnds::Color& c, bool measureOnly = false);
		float chip(const std::string& label, uint32_t rgb, float x, float y, bool measureOnly = false);
		void hpBar(int hp, int maxHp, float x, float y, float w, uint32_t rgb = 0);
		void sprite(const char* const* rows, int h, float x, float y, int k, const std::function<rnds::Color(char)>& colour);
		void box(const std::string& kind, bool on, float x, float y, float w, float h);
		bool glassBox(const std::string& kind, bool on, float x, float y, float w, float h);
		// the screen being drawn (a Glass theme's panels show their screen's picture)
		int scr = 0;
		void beginScreen(int n) { scr = n; be->beginScreen(n); }
		float text(const std::string& t, bool medium, float size, float x, float top, const rnds::Color& c, bool upper = false, float ls = 0, bool measureOnly = false);
		void wrapped(const std::string& t, float size, float x, float top, float width, int maxLines, const rnds::Color& c);
		// text in a box of `width`: as it is when it fits, else cut with "...", or scrolling while picked (a marquee);
		// right: against the box's right edge
		float textFit(const std::string& t, bool medium, float size, float x, float top, float width, const rnds::Color& c, bool picked, bool right = false);
		void marqueeFrame();
		static constexpr float FACE_MAX = 196;	// a button chip's widest (the bottom bar's B / Y / A)	// (each render: the marquees drawn this frame start counting)
		std::map<std::string, std::pair<double, long>> mqSince;	// a marquee's text -> when it was first drawn picked, the frame last drawn
		long mqFrame = 0;
		bool mqMoving = false;
		double mqWake = -1;
		// the top panel's header and help text (Settings' rows and a game's page): where they go, in 640x480 CSS px
		static constexpr float HEAD_ICON_Y = 42, HEAD_SECTION_Y = 46, HEAD_LABEL_Y = 70, HEAD_VALUE_Y = 110;
		static constexpr float HELP_X = 50, HELP_W = 540, HELP_TOP = 152, HELP_BOTTOM = 438;
		static constexpr float LANG_Y = 80, LANG_H = 52, LANG_PITCH = 58;	// the language list's rows (bottom panel)
		static constexpr int LANG_VIS = 5;
		static constexpr float HINT_TOP = 300;	// a choice's hint, under the row's sentence
		bool helpFit(const std::string& t, float top, float bottom, float& size, int& lines) const;
		void helpText(const std::string& t, float top, float bottom, const rnds::Color& c);
		std::string helpOf(int item);
		std::string gameHelpOf(int row);
		void icon(const std::string& name, float x, float y, int scale);
		bool pictureIcon(const std::string& name, float x, float y, int scale, bool centred);
		void iconCentred(const std::string& name, float cx, float y, int scale);
		void arrow(bool right, float x, float y, const rnds::Color& c);
		// a theme's "switches": an off/on row's switch (its state 0 or 1; -1 not such a row), Brightness and Volume's slider
		int switchOf(const Item& it) const;
		void pill(float x, float y, float w, float h, const rnds::Color& c);
		void drawSwitch(float x, float y, bool state, bool picked);
		void drawSlider(float x, float y, float w, float frac, bool picked);
		void face(const std::string& key, const std::string& label, float x, float w);
		float faceWidth(const std::string& key, const std::string& label, float most = FACE_MAX);
		// a page's buttons along the bottom panel: B and the page's others from the left, its main one (right) at the
		// right. Drawn and tapped from the same list, so a tap presses the chip it is on (or the nearest one).
		struct Chip { Key key; std::string face, label; bool right = false; };
		void drawChips(const std::vector<Chip>& cs);
		std::vector<Chip> homeChips();		// the Home server pages' buttons
		Key chipAt(const std::vector<Chip>& cs, float x);	// Key::NONE with no chips
		std::vector<float> chipXs(const std::vector<Chip>& cs, std::vector<float>& ws);
		std::vector<Chip> keyboardChips();
		std::vector<Chip> achChips(int n);	// the Achievements page's buttons: Back, and L / R Page for a list longer than the panel
		// the reader (settings_text.cpp, #173, #203): a text file on both panels, read-only, opened by Files and by a game's
		// page (its guide); B goes back to textBack. openText: "" when it opened, else why not (a file that isn't text).
		// The place in each file is kept for the session in Files' own store of where each folder was (readAt)
		struct Reader;
		std::shared_ptr<Reader> rd;
		Page textBack = FILES;
		std::string openText(const std::string& path, Page back);
		Result pressText(Key k);
		Result textTo(int line);
		Result touchText(float cx, float cy);
		void renderText();
		std::vector<Chip> textChips();
		int readAt(const std::string& path);
		void keepReadAt(const std::string& path, int line);
		static constexpr int ROWS = 5;
		static constexpr float SETUP_Y = 82, SETUP_PITCH = 66, SETUP_H = 58;	// the setup's choices on the bottom panel
	};

	// key = value files: the line for key changed (or added), the rest kept; written beside and renamed over
	void setConfValue(const std::string& path, const std::string& key, const std::string& value, const char* sep = " = ");
	std::string getConfValue(const std::string& path, const std::string& key, const std::string& def);
}
