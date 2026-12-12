// banana-ui: Banana's frontend. ROCKNIXDS Pixel's engine (ui/rnds, imported unchanged) drawn in software straight
// onto the RG DS's two panels: no EmulationStation, no compositor, no GPU. It sleeps in poll() until a button, a
// finished picture or an animation step needs a frame, and gives the panels, the input devices and the sound device
// away completely while a game runs.
//
//   banana-ui [--assets DIR] [--systems FILE] [--roms DIR] [--data DIR]
//   banana-ui --headless OUTPREFIX --script "home 0; wait 2400; shot home" [--size 640x480] ...   (renders PNGs)
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include "../third_party/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../third_party/stb_image_write.h"

#include "../rnds/RndsUI.h"
#include "input.h"
#include <linux/input.h>
#include "kms.h"
#include "library.h"
#include "away.h"
#include "soft.h"
#include "splash.h"
#include "arrival.h"
#include "lang.h"
#include "settings.h"
#include "complink.h"
#include "nds/overlay.h"
#include "nds/pages_page.h"
#include "nds/session.h"
#include "gba/host.h"
#include "nds/rom.h"
#include "nds/romfile.h"
#include "nds/guide.h"
#include "recorder.h"
#include "settings_defaults.h"
#include "theme.h"
#include "vkbd.h"
#include "colors.h"
#include "zip.h"
#include "sound.h"
#include "menu.h"
#include "carts.h"
#include "layout.h"
#include "nas.h"
#include "gamesync.h"
#include "gbarun.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <functional>
#include <future>
#include <list>
#include <sys/stat.h>
#include <map>
#include <memory>
#include <mutex>
#include <poll.h>
#include <sstream>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434	// (the toolchain's headers predate it; the handhelds' kernel has it)
#endif
#include <sys/inotify.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <set>
#include <sys/socket.h>
#include <linux/netlink.h>
#include <sys/wait.h>
#include <thread>
#include <time.h>
#include <unistd.h>
#include <vector>

using namespace banana;

static double nowMs()
{
	timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

// bananad's seconds away by now (#338, away.h: the lid shut, asleep, dark on the charger), on the same clock as nowMs
static double awayNow()
{
	std::ifstream f("/run/banana/away");
	std::string t((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
	return banana::awaySeconds(t, nowMs() / 1000);
}

static void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void logf(const char* fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fprintf(stderr, "banana-ui: ");
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
}

static rnds::Bitmap stbLoad(const std::string& path)
{
	rnds::Bitmap b;
	int w, h, n;
	unsigned char* p = stbi_load(path.c_str(), &w, &h, &n, 4);
	if (!p) return b;
	b.w = w; b.h = h;
	b.px.assign(p, p + (size_t)w * h * 4);
	stbi_image_free(p);
	return b;
}

// The last pictures decoded, kept a little: one box art makes several pictures, each its own job (Pixel's cartridge
// and cover, Carts' cartridge in the row, lifted and on the top screen), and decoding the PNG was most of each job's
// time. A file is known by its path, size and time (art scraped again is read again); a picture another worker is
// decoding is waited for, not decoded twice
typedef std::shared_ptr<const rnds::Bitmap> DecodedPic;
struct Decoded { std::string key; std::shared_future<DecodedPic> pic; size_t bytes; };
static std::mutex decodedLock;
static std::list<Decoded> decoded;		// the newest first
static size_t decodedBytes = 0;
static const size_t DECODED_BUDGET = 12u << 20;	// a dozen covers or so (a 500x450 one is 0.9 MB)

// (a game is starting: the memory is the game's)
static void forgetDecoded()
{
	std::lock_guard<std::mutex> l(decodedLock);
	decoded.clear();
	decodedBytes = 0;
}

static rnds::Bitmap stbDecode(const std::string& path)
{
	struct stat st;
	if (stat(path.c_str(), &st) != 0) return rnds::Bitmap();
	std::string key = path + '\0' + std::to_string((long long)st.st_size) + ':' + std::to_string((long long)st.st_mtime) + '.' +
		std::to_string((long)st.st_mtim.tv_nsec);
	auto same = [&](const Decoded& e) { return e.key == key; };
	std::shared_future<DecodedPic> pic;
	std::promise<DecodedPic> mine;
	bool decode = false;
	{
		std::lock_guard<std::mutex> l(decodedLock);
		auto it = std::find_if(decoded.begin(), decoded.end(), same);
		if (it != decoded.end())
		{
			decoded.splice(decoded.begin(), decoded, it);
			pic = it->pic;
		}
		else
		{
			pic = mine.get_future().share();
			decoded.push_front(Decoded{ key, pic, 0 });
			decode = true;
		}
	}
	if (decode)
	{
		auto b = std::make_shared<const rnds::Bitmap>(stbLoad(path));
		mine.set_value(b);
		std::lock_guard<std::mutex> l(decodedLock);
		auto it = std::find_if(decoded.begin(), decoded.end(), same);
		if (it != decoded.end()) { it->bytes = b->px.size(); decodedBytes += it->bytes; }
		while (decodedBytes > DECODED_BUDGET && decoded.size() > 1) { decodedBytes -= decoded.back().bytes; decoded.pop_back(); }
	}
	return *pic.get();
}

// a picture's size from its header (stbi_info reads the first few KB, no decoding): the game list's cover frame is
// drawn at the picture's fitted size while the picture itself is still being decoded
static bool stbSize(const std::string& path, int& w, int& h)
{
	int n;
	return stbi_info(path.c_str(), &w, &h, &n) != 0;
}

// settings.conf: key = value lines, the image's defaults under the card's own (settings_defaults.cpp)

using gamesync::shellQuote;

static std::string replaceAll(std::string s, const std::string& from, const std::string& to)
{
	for (size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += to.size()) s.replace(at, from.size(), to);
	return s;
}

// systems.conf's pick: a command run just before one of the system's games starts, with %ROM% and %SYSTEM% filled in as
// for run (and BANANA_ROM / BANANA_SYSTEM set). If it exits 0 having printed a line, that line is this game's run line,
// and everything that follows from the run line (the game panel, the recorder's launcher name) goes by it; otherwise
// (nothing printed, another exit code, no such command, 3 s gone by) the system's own run line, as if there were no
// pick. So an app that plays only some of a system's games (GBA DS) can take those and leave the rest as they were,
// game panel and all, without replacing the system's run line. A line naming one of the menu's own pages (banana:...)
// is not taken. Logged either way.
static std::string pickRun(const SystemDef& sd, const std::string& rom)
{
	if (sd.pick.empty()) return sd.run;
	std::string cmd = replaceAll(replaceAll(sd.pick, "%ROM%", shellQuote(rom)), "%SYSTEM%", shellQuote(sd.id));
	int fd[2];
	if (pipe2(fd, O_CLOEXEC) != 0) { logf("pick (%s): no pipe: %s: the system's run line", sd.id.c_str(), strerror(errno)); return sd.run; }
	pid_t pid = fork();
	if (pid < 0)
	{
		logf("pick (%s): fork failed: %s: the system's run line", sd.id.c_str(), strerror(errno));
		::close(fd[0]); ::close(fd[1]);
		return sd.run;
	}
	if (pid == 0)
	{
		setpgid(0, 0);	// (its own group: a pick that hangs is stopped with everything it started)
		signal(SIGPIPE, SIG_DFL);
		sigset_t none;
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, nullptr);
		int devnull = ::open("/dev/null", O_RDONLY);
		if (devnull >= 0) { dup2(devnull, 0); if (devnull > 2) ::close(devnull); }
		dup2(fd[1], 1);
		setenv("BANANA_ROM", rom.c_str(), 1);
		setenv("BANANA_SYSTEM", sd.id.c_str(), 1);
		execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)nullptr);
		_exit(127);
	}
	setpgid(pid, pid);	// (both sides: whichever runs first)
	::close(fd[1]);
	std::string out;
	const double until = nowMs() + 3000;
	bool timedOut = false;
	for (;;)
	{
		int left = (int)(until - nowMs());
		if (left <= 0) { timedOut = true; break; }
		pollfd p = { fd[0], POLLIN, 0 };
		int r = poll(&p, 1, left);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) { timedOut = r == 0; break; }
		char buf[512];
		ssize_t n = read(fd[0], buf, sizeof buf);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		if (out.size() < 4096) out.append(buf, (size_t)n);
	}
	::close(fd[0]);
	if (timedOut) kill(-pid, SIGKILL);
	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
	if (timedOut) { logf("pick (%s): no answer in 3 s: the system's run line", sd.id.c_str()); return sd.run; }
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
	{
		logf("pick (%s): %s %d: the system's run line", sd.id.c_str(), WIFEXITED(status) ? "exit" : "signal",
			WIFEXITED(status) ? WEXITSTATUS(status) : WTERMSIG(status));
		return sd.run;
	}
	std::string line = out.substr(0, out.find('\n'));
	while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
	size_t at = line.find_first_not_of(" \t");
	line = at == std::string::npos ? "" : line.substr(at);
	if (line.empty()) { logf("pick (%s): nothing printed: the system's run line", sd.id.c_str()); return sd.run; }
	if (line.compare(0, 7, "banana:") == 0) { logf("pick (%s): %s is one of the menu's pages, not taken: the system's run line", sd.id.c_str(), line.c_str()); return sd.run; }
	logf("pick (%s): %s", sd.id.c_str(), line.c_str());
	return line;
}

// ---- the Source with a few host settings on top -------------------------------------------------------------------
struct Host : Library
{
	using Library::Library;
	bool motion = true;
	bool topMotion() override { return motion; }
	std::string batteryShown = "icon";		// "icon", or "text": the percentage too
	std::string batteryMode() override { return batteryShown; }
};

// ---- the workers that decode and fit pictures off the main thread -----------------------------------------------
// A few threads (one fewer than the cores, at most three), so scrolling through a big library keeps up with its
// pictures; niced, so the frames' thread is never the one kept waiting for a core
struct Worker
{
	std::shared_ptr<Menu> ui;	// (shared: a menu doing its own locking is kept alive by the job running without uiLock)
	std::mutex uiLock, wlock;
	std::condition_variable cv;
	bool stop = false;
	uint64_t kicks = 0;		// jobs queued: each thread works until the queue is empty once it sees a new one
	int wakeFd = -1;		// eventfd: a job finished, the main loop has something to upload
	std::vector<std::thread> th;

	void start(std::shared_ptr<Menu> u)
	{
		ui = u;
		wakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
		ui->setNotifiers([this] { kick(); }, [this] { uint64_t one = 1; if (write(wakeFd, &one, 8) < 0) {} });
		int n = std::max(1, std::min(3, (int)std::thread::hardware_concurrency() - 1));
		for (int i = 0; i < n; i++) th.emplace_back([this] { run(); });
	}
	// a new UI (the theme changed): called with uiLock held
	void attach(std::shared_ptr<Menu> u)
	{
		ui = u;
		ui->setNotifiers([this] { kick(); }, [this] { uint64_t one = 1; if (write(wakeFd, &one, 8) < 0) {} });
	}
	void kick()
	{
		{ std::lock_guard<std::mutex> l(wlock); kicks++; }
		cv.notify_all();
	}
	void run()
	{
		setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 5);
		uint64_t seen = 0;
		for (;;)
		{
			{
				std::unique_lock<std::mutex> l(wlock);
				cv.wait(l, [&] { return stop || kicks != seen; });
				if (stop) return;
				seen = kicks;
			}
			for (;;)
			{
				{ std::lock_guard<std::mutex> l(wlock); if (stop) return; }
				std::shared_ptr<Menu> u;
				bool more;
				{
					std::unique_lock<std::mutex> l(uiLock);
					u = ui;
					// a menu that guards its own state (both do: their jobs only share the queue) works without the
					// lock the frames need; one that didn't would work with it
					if (u->ownLocking()) l.unlock();
					more = u->workOnce();
				}
				if (!more) break;
			}
		}
	}
	void finish()
	{
		{ std::lock_guard<std::mutex> l(wlock); stop = true; }
		cv.notify_all();
		for (auto& t : th) if (t.joinable()) t.join();
		if (wakeFd >= 0) close(wakeFd);
	}
};

// ---- signals: a self-pipe ---------------------------------------------------------------------------------------
static int sigPipe[2] = { -1, -1 };
static void onSignal(int sig)
{
	char c = (char)sig;
	int e = errno;
	if (write(sigPipe[1], &c, 1) < 0) {}
	errno = e;
}

struct Options
{
	std::string assets = "/usr/share/banana/rnds", splash = "/usr/share/banana/splash", banana = "/usr/share/banana/banana";
	std::string systems = "/etc/banana/systems.conf", roms = "/data/roms", data = "/data/banana";
	std::string top = "DSI-2", touch = "fe5e0000.i2c";
	std::string headless, script;
	std::string theme;		// --theme FILE: that theme's .json instead of the settings' (a theme being made)
	std::string brand;		// --brand TEXT: beside the logo, as the device's version file makes it ("Alpha 0.5.3"; headless)
	int w = 640, h = 480;
};

static std::string envOr(const char* name, const std::string& def)
{
	const char* v = getenv(name);
	return v && *v ? v : def;
}

// ---- held buttons repeat, like a list in any frontend -----------------------------------------------------------
struct Repeat
{
	Key key = Key::NONE;
	double since = 0, last = 0;
	bool due(double now)
	{
		if (key == Key::NONE) return false;
		double held = now - since, gap = held > 1500 ? 60 : 120;
		if (held < 400 || now - last < gap) return false;
		last = now;
		return true;
	}
	int wait(double now) const
	{
		if (key == Key::NONE) return -1;
		double held = now - since;
		if (held < 400) return (int)std::ceil(400 - held);
		double gap = held > 1500 ? 60 : 120;
		return (int)std::max(0.0, std::ceil(last + gap - now));
	}
};

static bool uiButton(Key k, rnds::UI::Button& b)
{
	switch (k)
	{
	case Key::LEFT: b = rnds::UI::LEFT; return true;
	case Key::RIGHT: b = rnds::UI::RIGHT; return true;
	case Key::UP: b = rnds::UI::UP; return true;
	case Key::DOWN: b = rnds::UI::DOWN; return true;
	case Key::A: b = rnds::UI::A; return true;
	case Key::B: b = rnds::UI::B; return true;
	case Key::X: b = rnds::UI::X; return true;
	case Key::Y: b = rnds::UI::Y; return true;
	case Key::L: b = rnds::UI::L; return true;
	case Key::R: b = rnds::UI::R; return true;
	default: return false;
	}
}

static const char* soundOf(Key k, rnds::UI::View before, rnds::UI::View after)
{
	switch (k)
	{
	case Key::LEFT: case Key::RIGHT: case Key::UP: case Key::DOWN: case Key::L: case Key::R: return "scroll";
	case Key::A: return after == rnds::UI::LAUNCH && before != rnds::UI::LAUNCH ? "ready" : "select";
	case Key::B: return "back";
	case Key::Y: return "fav";
	case Key::X: return "select";
	default: return nullptr;
	}
}

// what a finger did on the menu's bottom screen sounds as the button that does the same (#276: the home row and the game
// lists were silent by touch, while Settings' rows weren't): a game or an app started is A's chime, a list opened A's
// select, back B's, and the cursor on another tile (a tap on it, a swipe, the rail) the d-pad's scroll
static const char* touchSound(rnds::UI::View before, int sysBefore, int gameBefore, rnds::UI::View after, int sys, int game)
{
	if (after != before)
	{
		if (after == rnds::UI::LAUNCH) return "ready";
		return before == rnds::UI::LAUNCH || after == rnds::UI::HOME ? "back" : "select";
	}
	if (after == rnds::UI::HOME) return sys != sysBefore ? "scroll" : nullptr;
	if (after == rnds::UI::LIBRARY) return game != gameBefore ? "scroll" : nullptr;
	return nullptr;
}

// GBA DS's folder, where the Store or a hand install put it ("" not there): for a game whose own choice is GBA DS
// (gbarun.h) when the list's line doesn't name it
static std::string gbadsInstalled()
{
	for (const char* d : { "/data/store/apps/gbads", "/data/roms/ports/gba-ds" })
		if (access((std::string(d) + "/launch.sh").c_str(), F_OK) == 0) return d;
	return "";
}

// the line a Game Boy Advance game starts with (gbarun.h, #322): GBA DS's on the list gives a game a companion on
// the game panel is for the list's own line; the game page's choice (banana/gba-per-game.conf) wins.
//   conf the menu's settings.conf, data the card's banana/ folder, image the image's systems list
static std::string gbaRunFor(Settings& sv, const std::map<std::string, std::string>& conf, const std::string& data,
	const std::string& image, const std::string& rom, const std::string& listRun,
	const std::string& listPick = "", bool* decided = nullptr)
{
	if (decided) *decided = false;
	const std::string choice = sv.gbaEmulator(rom.substr(rom.rfind('/') + 1));
	const bool gbads = gbarun::isGbads(listRun) || gbarun::isGbads(listPick);
	if (!gbads && choice != "gbads" && choice != "banana") return listRun;	// (no GBA DS in it, and not asked for: nothing read, as before)
	std::string dir = gbarun::gbadsDir(listRun);
	if (dir.empty()) dir = gbarun::gbadsDir(listPick);
	if (dir.empty()) dir = gbadsInstalled();
	auto on = [&](const char* k) { auto it = conf.find(k); return it != conf.end() && it->second == "on"; };
	bool comp = false;
	if (gbads && choice.empty())
		comp = (on("pokemon_companion") && pkmn::Companion::knows(rom)) ||
			(on("game_companion") && (!gcomp::findDef(data + "/companions", rom, nullptr, "gba").empty() ||
				!gcomp::findDef("/usr/share/banana/companions", rom, nullptr, "gba").empty()));
	std::string own;
	{
		std::ifstream f(data + "/systems.conf");
		own = gbarun::markedRun(f);
	}
	if (own.empty())
	{
		std::ifstream f(image);
		own = gbarun::sectionValue(f, "gba", "run");
	}
	if (decided) *decided = choice == "banana" || (choice == "gbads" && !dir.empty()) || comp;
	std::string r = gbarun::pick(listRun, choice, comp, own, dir);
	if (r != listRun) logf("gba: %s for this game (%s)", r.c_str(), choice.empty() ? "a companion's game" : ("its own choice: " + choice).c_str());
	return r;
}

// a tile whose run is "banana:<page>" is one of the menu's own pages (systems.conf's [files]), not a program: A or X
// on it opens the page at once, with no cartridge going in, and a launch of its entry (by touch, or the Carts and
// layout themes' own start of an app) does the same. The page's name, or "" for a program
static std::string internalPage(const SystemDef& sd) { return sd.run.compare(0, 7, "banana:") == 0 ? sd.run.substr(7) : ""; }

// opens that page on the settings screen; false for a name no page has
static bool openPage(Settings& st, const std::string& page)
{
	if (page == "files") { st.openFiles(); return true; }
	if (page == "bshare") { st.openBshare(); return true; }
	return false;
}

// a game's (or an app's) play added to playstats.tsv as it ends (runGame, and the headless "gameend <seconds>"). Settings >
// System > Apps in play time off (#348): an app's (the Store, Activity, Banana Player, PortMaster...: playtime.h) is left
// out, so the play time and Activity count games only
static void recordPlay(Host& lib, const std::string& data, int game, long secs, int achA, int achB)
{
	const bool apps = getConfValue(data + "/settings.conf", "playtime_apps", settingDefault("playtime_apps")) != "off";
	lib.recordPlay(game, secs, achA, achB, apps);
}

// where the menu comes back to when a game or an app ends (runGame, and the headless "gameend"): a game to its
// system's list with the cursor on it; an app ("[app]" in the theme's systems.cfg: Activity, the Store, Döda Kvarter)
// to the home row on its tile, where A started it. Its one-entry list, the game card the app's entry is drawn as,
// isn't a place anyone went to (#228: quitting Activity landed there)
template <class H, class U> static void backFromGame(H& lib, U& ui, int game)
{
	if (lib.takeRowMoved()) ui.dataChanged();	// (a game inside a group's tile started by its path: that group's row)
	const int sys = lib.currentShelf();
	if (sys >= 0 && sys < lib.systemCount() && lib.system(sys).app) ui.setHome(sys);
	else ui.setLibrary(sys, game);
}

// a favourite starred or unstarred: once the shelf shows, the Favorites collection and the favourite systems are put
// right, and the cursor stays on the system it was on
template <class U> static bool rearrange(Host& lib, U& ui)
{
	if (!lib.favouritesChanged() || ui.view() != rnds::UI::HOME) return false;
	int at = ui.systemIndex();
	std::string id = at >= 0 && at < lib.systemCount() ? lib.shelf(at).def.id : "";
	lib.arrange();
	int to = 0;
	for (int i = 0; i < lib.systemCount(); i++)
		if (lib.shelf(i).def.id == id) to = i;
	ui.dataChanged();
	ui.setHome(to);
	return true;
}

// A group's tile (Arcade: systems.conf's group =, library.h) never shows a list of its own: opened (A, a tap, a
// layout theme's "open") the row shows its systems instead; X (Resume, its chip) opens that row on the system of the
// tile's last game and resumes it there, so the game ends back in that system's list as it would from its own tile.
// Called after each press and touch; true when it opened one
template <class U> static bool openGroup(Host& lib, U& ui)
{
	int sys = lib.takeGroupResume();
	const bool resume = sys >= 0;
	if (!resume && ui.view() == rnds::UI::LIBRARY && lib.isGroupTile(lib.currentShelf())) sys = lib.currentShelf();
	if (sys < 0) return false;
	const int at = lib.enterGroup(sys, resume);
	if (at < 0) return false;
	ui.dataChanged();
	ui.setHome(at);
	logf("group %s: %d systems, on %s", lib.openGroup().c_str(), lib.systemCount(), lib.shelf(at).def.id.c_str());
	if (resume) ui.press(rnds::UI::X);
	return true;
}

// B on a group's row: the home row again, on the group's tile
template <class U> static bool closeGroup(Host& lib, U& ui)
{
	if (lib.openGroup().empty() || ui.view() != rnds::UI::HOME) return false;
	const std::string g = lib.openGroup();
	const int at = lib.leaveGroup(ui.systemIndex());
	ui.dataChanged();
	ui.setHome(at);
	logf("group %s closed: the home row, tile %d", g.c_str(), at);
	return true;
}

// ---- games copied onto the card while the menu runs (file sharing) ------------------------------------------------
// inotify on the ROM folders; the library is read again once the copying has been quiet for 2 s, and only while the
// menu shows its home screen (a game list under the cursor isn't reshuffled)
struct RomWatch
{
	int fd = -1;
	double due = 0;
	std::map<int, std::string> dirOf;	// each watch's folder
	static constexpr uint32_t EVENTS = IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE;
	void add(const std::string& d)
	{
		int wd = inotify_add_watch(fd, d.c_str(), EVENTS);
		if (wd >= 0) dirOf[wd] = d;
	}
	void watch(const std::vector<std::string>& dirs)
	{
		if (fd < 0) fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
		if (fd < 0) return;
		for (auto& d : dirs) add(d);	// a folder that isn't there yet is caught by its parent's watch, then added here
	}
	void read(double now)
	{
		alignas(inotify_event) char buf[4096];
		bool any = false;
		for (ssize_t n; (n = ::read(fd, buf, sizeof buf)) > 0;)
		{
			any = true;
			// a folder made or moved in (a game folder copied over file sharing): watched at once, so the games
			// copied into it afterwards are seen too (the rescan 2 s after the folder came may find it still empty)
			for (char* p = buf; p < buf + n;)
			{
				auto* e = (inotify_event*)p;
				auto it = dirOf.find(e->wd);
				if (it != dirOf.end())
				{
					changed.insert(it->second);
				}
				if ((e->mask & IN_ISDIR) && (e->mask & (IN_CREATE | IN_MOVED_TO)) && e->len && it != dirOf.end() && e->name[0] != '.')
					add(it->second + "/" + e->name);
				// what started a new wait, in the log (the owner saw "Looking for games" after every game and
				// nothing here showed why)
				if (due == 0 && !logged && it != dirOf.end())
				{
					logf("games folder changed: %s/%s (mask 0x%x)", it->second.c_str(), e->len ? e->name : "", e->mask);
					logged = true;
				}
				p += sizeof(inotify_event) + e->len;
			}
		}
		if (any) due = now + 2000;
	}
	bool logged = false;	// this wait's first change logged
	std::set<std::string> changed;	// the folders changed since the last rescan (systems.conf's "changed" commands)
	// systems.conf's "changed" commands: in the background, detached from the menu
	static void run(const std::vector<std::string>& cmds, const char* why)
	{
		for (auto& cmd : cmds)
		{
			logf("%s: %s", why, cmd.c_str());
			if (system(("( " + cmd + " ) </dev/null >/dev/null 2>&1 &").c_str()) != 0) {}
		}
	}
};

// ---- boot timing: seconds since the kernel started, for logs/boot.txt (rcS gathers /run/banana/boot-times) ------
static void bootMark(const char* what)
{
	timespec t;
	clock_gettime(CLOCK_BOOTTIME, &t);
	double s = t.tv_sec + t.tv_nsec / 1e9;
	logf("%s at %.2f s after the kernel started", what, s);
	if (FILE* f = fopen("/run/banana/boot-times", "a")) { fprintf(f, "%-28s %6.2f s\n", what, s); fclose(f); }
}

// ---- the low-battery notice ---------------------------------------------------------------------------------------
// At 20% (the LED turns red), 15%, 10%, 5% (it blinks) and each percent below, on the battery (as Android warns): a
// banner at the top for 5 s, which any button hides. Each step once, until the charger has been on; during a RetroArch
// game on the game panel, during another game when the menu is back. bananad does the
// shutting down (battery_shutdown_percent); this only says it is coming.
struct LowBattery
{
	int shownStep = 101, percent = -1;
	double until = 0;
	std::string title, body;

	bool showing(double now) const { return until > now; }
	// true when the notice came or went
	bool check(const Library::Power& p, int shutdownAt, double now)
	{
		if (p.percent < 0) return false;
		if (p.charging)
		{
			shownStep = 101;
			return hide(now);
		}
		int step = p.percent <= 5 ? std::max(1, p.percent) : p.percent <= 10 ? 10 : p.percent <= 15 ? 15 : p.percent <= 20 ? 20 : 0;
		if (!step || step >= shownStep) return false;
		shownStep = step;
		percent = p.percent;
		until = now + 5000;
		std::string off = std::to_string(shutdownAt) + "%";
		if (step <= 5)
		{
			title = "Battery nearly empty: " + std::to_string(percent) + "%";
			body = "Save your game now. At " + off + " Banana closes it and shuts down.";
		}
		else
		{
			title = "Battery low: " + std::to_string(percent) + "%";
			body = step == 10 ? "Plug in the charger soon. At " + off + " Banana closes the game and shuts down."
				: "Time to find the charger.";
		}
		return true;
	}
	bool hide(double now)
	{
		bool was = showing(now);
		until = 0;
		return was;
	}
};

// Bshare's news (its helper's files, settings_bshare.cpp): a device asking to send, a transfer done or declined;
// shown as the battery's notice is (the banner at the top, 4 s, any press hides it), looked at once a second
struct BshareNotice
{
	std::string title, body;
	int sign = 1;			// Settings::banner's
	uint32_t accent = 0x6ad07a;
	double until = 0, lookedAt = -1e9;
	std::string bsReq, bsRecv = "?", bsSend = "?";	// the request, receive and send, as last read ("?": not yet)
	std::string ptSeen = "?";	// Parental controls' play time notice (bananad's), as last read ("?": not yet)
	bool showing(double now) const { return until > now; }
	bool hide(double now) { bool was = showing(now); until = 0; return was; }
	void show(const std::string& t, const std::string& b, int sg, uint32_t acc, double now)
	{
		title = t; body = b; sign = sg; accent = acc; until = now + 4000;
	}
	// Parental controls' daily play time: what bananad says ("left <minutes>", "up"), and a game asked for once it's up
	void showPlaytime(const std::string& what, int minutes, double now)
	{
		if (what == "left")
			show(minutes == 1 ? "1 minute of play left" : std::to_string(minutes) + " minutes of play left",
				"Then the game is saved and closed until tomorrow.", 2, 0xffb340, now);
		else show("Play time is up for today", "The game is saved. More tomorrow.", 2, 0xffb340, now);
		until = now + 6000;
	}
	// true when a new one came
	bool check(double now)
	{
		if (now - lookedAt < 1000) return false;
		lookedAt = now;
		bool came = false;
		// Parental controls: bananad's word on the daily play time (/run/banana/playtime-notice: "left <minutes> <when>",
		// "up <when>"; the time makes each one new)
		{
			std::ifstream f("/run/banana/playtime-notice");
			std::string pt;
			std::getline(f, pt);
			if (pt != ptSeen)
			{
				std::istringstream in(pt);
				std::string what;
				int minutes = 0;
				in >> what >> minutes;
				if (ptSeen != "?" && (what == "left" || what == "up")) { showPlaytime(what, minutes, now); came = true; }
				ptSeen = pt;
			}
		}
		const char* run = getenv("BSHARE_RUN");
		std::string dir = run && *run ? run : "/run/banana";
		auto read = [&](const char* n) { std::ifstream f(dir + "/" + n); std::stringstream s; s << f.rdbuf(); return s.str(); };
		auto cols = [](const std::string& l) { std::vector<std::string> c; std::stringstream s(l); std::string x; while (std::getline(s, x, '\t')) c.push_back(x); return c; };
		std::string req = read("bshare-request");
		if (req != bsReq)
		{
			std::string from, n;
			std::stringstream in(req);
			std::string l;
			while (std::getline(in, l)) { auto c = cols(l); if (c.size() >= 2 && c[0] == "from") from = c[1]; if (c.size() >= 2 && c[0] == "files") n = c[1]; }
			if (!req.empty()) { show(from + " wants to send " + n + (n == "1" ? " file" : " files"), "Open Bshare to accept.", 3, 0x4a9bff, now); came = true; }
			bsReq = req;
		}
		std::string rc = read("bshare-receive");
		if (rc != bsRecv)
		{
			auto c = cols(rc.substr(0, rc.find('\n')));
			if (bsRecv != "?" && c.size() >= 7 && (c[0] == "done" || c[0] == "partly"))
			{
				show("Received " + c[2] + (c[2] == "1" ? " file" : " files") + " from " + c[1],
					c[6] == "received" ? "In banana/received." : c[6] == "games" || c[6] == "both" ? "Games went into their system's folder." : "In " + c[6] + ".", 1, 0x6fdc87, now);
				came = true;
			}
			bsRecv = rc;
		}
		std::string sc = read("bshare-send");
		if (sc != bsSend)
		{
			auto c = cols(sc.substr(0, sc.find('\n')));
			if (bsSend != "?" && c.size() >= 4 && c[0] == "done") { show("Sent " + c[3] + (c[3] == "1" ? " file" : " files") + " to " + c[1], "", 1, 0x6fdc87, now); came = true; }
			if (bsSend != "?" && c.size() >= 2 && c[0] == "declined") { show(c[1] + " said no", "Nothing was sent.", 2, 0xffb340, now); came = true; }
			bsSend = sc;
		}
		return came;
	}
};

// Files' downloads and unpackings (banana-fetch's runner, settings_servers.cpp): a job finished, said whatever the menu
// shows, as Bshare's news is (the banner at the top, 4 s, any press hides it). The runner says so in
// /run/banana/fetch.finished, which the launch watch hears; the finished jobs not seen yet are counted (the first look
// only notes the ones there already: a job finished before the menu started isn't news)
struct FetchNotice
{
	std::string title, body;
	int sign = 1;
	uint32_t accent = 0x6ad07a;
	double until = 0;
	std::set<std::string> seen;
	bool looked = false;
	bool added = false;	// the last check's jobs brought files (downloaded or unpacked): new games, maybe
	bool showing(double now) const { return until > now; }
	bool hide(double now) { bool was = showing(now); until = 0; return was; }
	// true when a job finished since the last look
	bool check(const std::string& data, double now)
	{
		std::vector<std::string> done = fetch::finishedJobs(fetch::Paths::fromEnv(data).jobs());
		bool first = !looked;
		looked = true;
		fetch::Status st;
		int jobs = 0, unpacks = 0;
		std::string name;
		for (auto& f : done)
		{
			if (!seen.insert(f).second || first) continue;
			fetch::Job j;
			if (!fetch::readJob(f, j)) continue;
			fetch::Status s = fetch::summary(j, fetch::readOutcomes(f + ".done"));
			st.downloaded += s.downloaded;
			st.unpacked += s.unpacked;
			st.packed += s.packed;
			st.failed += s.failed;
			name = j.title;
			jobs++;
			if (j.server.empty()) unpacks++;
		}
		added = st.downloaded + st.unpacked > 0;
		if (!jobs) return false;
		std::string what;
		auto part = [&](int n, const char* word) { if (n > 0) what += (what.empty() ? "" : ", ") + std::to_string(n) + " " + word; };
		part(st.downloaded, "downloaded");
		part(st.unpacked, "unpacked");
		part(st.packed, "left packed");
		part(st.failed, "failed");
		std::string kind = unpacks == jobs ? "Unpacked" : "Downloaded";
		title = (jobs > 1 ? std::to_string(jobs) + " jobs done" : name) + (st.failed ? ": not all of it" : "");
		body = (what.empty() ? "Nothing new" : what) + ". In Files.";
		// (an unpacking's title says it already: "Unpack Delta.zip")
		if (!st.failed && jobs == 1) title = unpacks ? "Unpacked" + (name.compare(0, 7, "Unpack ") == 0 ? name.substr(6) : ": " + name) : kind + ": " + name;
		sign = st.failed ? 2 : 1;
		accent = st.failed ? 0xffb340 : 0x6fdc87;
		until = now + 4000;
		return true;
	}
};

// ---- the system's notifications -----------------------------------------------------------------------------------
// What changed that is worth a word, shown as Bshare's news is (the banner at the top, 4 s, any press hides it): Wi-Fi
// connected, Bluetooth headphones connected or gone, the flight recorder on. Looked at once a second; a newer one
// replaces the one showing. Not said: what a sleep does by itself (the Wi-Fi going and coming back within two minutes
// awake, the headphones' hold through a sleep: bananad's /run/banana/bt/hold).
struct EventNotice
{
	std::string title, body;
	int sign = 1;			// Settings::banner's
	uint32_t accent = 0x6ad07a;
	double until = 0, lookedAt = -1e9, wifiDownAt = -1e9;
	int recording = -1, wifi = -1, bt = -1;	// (-1: not looked at yet)
	bool btHeld = false;	// the headphones gone for a sleep: their coming back isn't news
	bool showing(double now) const { return until > now; }
	bool hide(double now) { bool was = showing(now); until = 0; return was; }
	void show(const std::string& t, const std::string& b, int sg, uint32_t acc, double now)
	{
		title = t; body = b; sign = sg; accent = acc; until = now + 4000;
	}
	static std::string address()
	{
		std::string a;
		ifaddrs* ifs = nullptr;
		if (getifaddrs(&ifs) != 0) return a;
		for (ifaddrs* i = ifs; i && a.empty(); i = i->ifa_next)
			if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && i->ifa_name && !strcmp(i->ifa_name, "wlan0"))
			{
				char b[INET_ADDRSTRLEN] = "";
				inet_ntop(AF_INET, &((sockaddr_in*)i->ifa_addr)->sin_addr, b, sizeof b);
				a = b;
			}
		freeifaddrs(ifs);
		return a;
	}
	// true when a new one came
	bool check(double now)
	{
		if (now - lookedAt < 1000) return false;
		lookedAt = now;
		bool came = false;
		int rec = access("/run/banana/recording", F_OK) == 0;
		if (rec != recording)
		{
			if (rec) { show("Flight recorder on", "Hold Select for 2 seconds to mark a moment.", 3, 0xff5a4f, now); came = true; }
			recording = rec;
		}
		std::string op;
		{ std::ifstream f("/sys/class/net/wlan0/operstate"); std::getline(f, op); }
		int up = op == "up";
		if (up != wifi)
		{
			if (up && wifi >= 0 && now - wifiDownAt > 120000)
			{
				std::string a = address();
				show("Wi-Fi connected", a.empty() ? "" : "Address " + a, 1, 0x5ac8fa, now);
				came = true;
			}
			if (!up) wifiDownAt = now;
			wifi = up;
		}
		int head = access("/run/banana/bt/audio", F_OK) == 0;
		if (head != bt)
		{
			bool held = access("/run/banana/bt/hold", F_OK) == 0;
			if (bt >= 0 && head && !btHeld) { show("Bluetooth headphones connected", "The sound plays through them.", 1, 0x5ac8fa, now); came = true; }
			if (bt >= 0 && !head && !held) { show("Bluetooth headphones disconnected", "The sound is back on the speakers.", 2, 0xffb340, now); came = true; }
			btHeld = !head && held;
			bt = head;
		}
		return came;
	}
};
// The home-server game sync has its own end-of-game notice.
// the top as Files' and Bshare's news are, so leaving a game says whether its save reached the server. banana-sync
// writes its lines to a file of this game end's own, <run>/gameend-<ms>.status ("running ..." then "done <games>
// <removed> <up> <down> <conflicts> <errors>|<first error or note>"), so an earlier game's sync still going, which
// writes to its own, isn't read as this one's.
// A sync that takes more than a second shows "Syncing the save" while it runs (a press hides that, the outcome still
// shows); a sync that wrote nothing in 15 s (not paired: banana-sync says nothing then), or whose "running" line is
// 120 s old with no run holding save.lock, is let go quietly
struct GameEndNotice
{
	std::string title, body, game, file, run;
	int sign = 1;
	uint32_t accent = 0x6ad07a;
	double until = 0, from = 0, lookedAt = -1e9;
	bool watching = false, running = false, quiet = false;
	bool showing(double now) const { return until > now; }
	bool hide(double now) { bool was = showing(now); until = 0; if (running) quiet = true; return was; }
	void arm(const std::string& runDir, const std::string& name, double now)
	{
		run = runDir;
		file = run + "/gameend-" + std::to_string((long long)now) + ".status";
		unlink(file.c_str());
		sweep();
		game = name;
		from = now;
		lookedAt = -1e9;
		watching = true;
		running = quiet = false;
		until = 0;
	}
	// a run holds save.lock: a shared look that fails while one has it, and leaves it as it was
	bool saveLockHeld() const
	{
		int fd = open((run + "/save.lock").c_str(), O_RDONLY | O_CLOEXEC);
		if (fd < 0) return false;
		bool held = flock(fd, LOCK_SH | LOCK_NB) != 0;
		close(fd);
		return held;
	}
	// the earlier game ends' files, each gone once its run is over: read already and removed then, or let go while its
	// sync still ran. One still running is left to finish; the next look (a game's end, or this one's last line) removes it
	void sweep() const
	{
		if (DIR* d = opendir(run.c_str()))
		{
			while (dirent* e = readdir(d))
			{
				std::string n = e->d_name, p = run + "/" + n;
				if (n.compare(0, 8, "gameend-") != 0 || n.size() < 15 || n.compare(n.size() - 7, 7, ".status") != 0 || p == file) continue;
				std::string line;
				std::getline(std::ifstream(p), line);
				if (line.compare(0, 5, "done ") == 0 || line.compare(0, 6, "error ") == 0 || line == "error" || runGone(p, line)) unlink(p.c_str());
			}
			closedir(d);
		}
	}
	// a run gone without its last line, crashed: "running" unchanged for 120 s and save.lock, which the run holds while
	// it works, free. A long upload writes no new line, and is still holding it
	bool runGone(const std::string& path, const std::string& line) const
	{
		struct stat st;
		return line.compare(0, 7, "running") == 0 && stat(path.c_str(), &st) == 0 && time(nullptr) - st.st_mtime > 120 && !saveLockHeld();
	}
	// how soon the loop should look again (-1: not watching)
	int wake(double now) const { return watching ? std::max(1, (int)(lookedAt + 500 - now) + 1) : -1; }
	// true when what is shown changed
	bool check(double now)
	{
		if (!watching || now - lookedAt < 500) return false;
		lookedAt = now;
		std::string line;
		std::getline(std::ifstream(file), line);
		std::istringstream in(line);
		std::string state;
		in >> state;
		std::string rest = line.find('|') == std::string::npos ? "" : line.substr(line.find('|') + 1);
		auto show = [&](const std::string& t, const std::string& b, int sg, uint32_t acc, double ms)
		{
			title = t; body = b; sign = sg; accent = acc; until = now + ms;
		};
		if (state == "running")
		{
			if (runGone(file, line))
			{
				unlink(file.c_str());
				watching = running = false;
				bool was = showing(now);
				until = 0;
				logf("game end: the sync said nothing more");
				return was;
			}
			running = true;
			if (quiet || now - from < 1000) return false;
			bool was = showing(now);
			show("Syncing the save", game, 0, 0x4a9bff, 1500);	// (kept up by each look while it runs)
			return !was;
		}
		if (state == "done" || state == "error")
		{
			watching = running = false;
			unlink(file.c_str());	// (the run is over: its line read, nothing more to come)
			sweep();
			// (banana-sync's own words, "saves: " off them; it says itself when the save waits for the next sync)
			const size_t sp = line.find(' ');
			std::string why = state != "error" ? rest : sp == std::string::npos ? "" : line.substr(sp + 1);
			if (why.compare(0, 7, "saves: ") == 0) why = why.substr(7);
			const std::string about = why.empty() ? game : game + ": " + why;
			if (state == "error") { show("Save not synced", about, 2, 0xffb340, 4000); return true; }
			int g = 0, rm = 0, up = 0, dn = 0, cf = 0, er = 0;
			in >> g >> rm >> up >> dn >> cf >> er;
			// (sync.cpp's line for a game whose saves stay on this handheld: nothing to say)
			if (rest == "its saves stay on this handheld") { bool was = showing(now); until = 0; return was; }	// ("Syncing the save" taken down if it was up)
			if (er) show("Save not synced", about, 2, 0xffb340, 4000);
			else if (cf) show("Save conflict", game + ": settle it in Settings > Network > Home server > Manage saves.", 3, 0xffb340, 5000);
			// (a note beside it, a state kept in the vault or a save held back: said, with "!" rather than the tick)
			else show(up || dn ? "Save synced" : "Save up to date", about, why.empty() ? 1 : 3, why.empty() ? 0x6fdc87 : 0xffb340, why.empty() ? 3000 : 4000);
			return true;
		}
		if (now - from > 15000) { watching = running = false; until = 0; }
		return false;
	}
};

static int shutdownPercent(const std::string& data)
{
	return atoi(getConfValue(data + "/bananad.conf", "battery_shutdown_percent",
		getConfValue("/etc/banana/bananad.conf", "battery_shutdown_percent", "0")).c_str());
}

// a game in the library by its path, launched as A on it in its own system's shelf would (false: not in the library)
static bool launchPath(Host& lib, const std::string& want)
{
	for (int s = 0; s < lib.shelfCount(); s++)
		for (int i = 0; i < (int)lib.shelf(s).games.size(); i++)
			if (lib.shelf(s).games[i].path == want && !lib.shelf(s).favorites) { lib.openLibrary(lib.reveal(s)); lib.launch(i); return true; }	// (a system inside a group's tile: the group's row)
	return false;
}

// a game's title in the library by its path (its file's name, without the extension, when it isn't there)
static std::string gameTitle(Host& lib, const std::string& path)
{
	for (int s = 0; s < lib.shelfCount(); s++)
		for (auto& g : lib.shelf(s).games)
			if (g.path == path && !g.title.empty()) return g.title;
	std::string n = path.substr(path.find_last_of('/') + 1);
	return n.substr(0, n.find_last_of('.'));
}

// Settings > Sleep & power > Power off after sleeping: bananad saved the game's resume state and shut the handheld
// down, naming the game in banana/resume-boot ("rom=", "emulator=" lines). It starts again once, at this boot: the
// marker goes first (a game that fails at once isn't started at every boot), and once (/run/banana/resume-once) names
// it for its launcher, which loads the resume state then, Quick resume on or off.
// A game on the second SD card isn't in the library yet at boot (bananad's sd2 mounts it beside the menu's start: QA
// #8, back on the home row): it is kept in later and tried again after each new read of the games, for 30 s or until
// a press (the menu is someone's by then).
struct ResumeLater
{
	std::string rom, emu;
	double until = 0;	// (0: nothing waiting)
	double next = 0;	// the next look for its file
};

static bool resumeLaunch(Host& lib, const std::string& rom, const std::string& emu, const char* once)
{
	std::ofstream(once) << rom << "\n";
	if (launchPath(lib, rom)) { logf("resume after power-off: %s (%s)", rom.c_str(), emu.c_str()); return true; }
	unlink(once);
	return false;
}

static void resumeAfterPoweroff(Host& lib, const std::string& data, const char* once, ResumeLater* later = nullptr, double now = 0)
{
	const std::string path = data + "/resume-boot";
	std::string rom, emu, ln;
	{
		std::ifstream f(path);
		if (!f) return;
		while (std::getline(f, ln))
		{
			if (ln.compare(0, 4, "rom=") == 0) rom = ln.substr(4);
			else if (ln.compare(0, 9, "emulator=") == 0) emu = ln.substr(9);
		}
	}
	unlink(path.c_str());
	sync();
	if (rom.empty() || resumeLaunch(lib, rom, emu, once)) return;
	if (later && rom.compare(0, 9, "/run/sd2/") == 0)
	{
		*later = { rom, emu, now + 30000 };
		logf("resume after power-off: %s is on the second SD card, waiting for its games", rom.c_str());
	}
	else logf("resume after power-off: no game at %s", rom.c_str());
}

// ---- headless: the same UI rendered to PNGs, for tests and screenshots ------------------------------------------
// a game deleted on its page (Settings::DELETED): the card read again, back in the same system's list on the game
// after it (the home row when that list is now empty), and what went in the log
template <class U> static void afterDelete(Host& lib, U& ui, const std::vector<std::string>& gone)
{
	std::string id = lib.systemCount() ? lib.shelf(ui.systemIndex()).def.id : "";
	int g = ui.gameIndex();
	for (auto& f : gone) logf("deleted %s", f.c_str());
	lib.scan();
	ui.dataChanged();
	for (int i = 0; i < lib.systemCount(); i++)
		if (lib.shelf(i).def.id == id)
		{
			int n = lib.openLibrary(i) >= 0 ? lib.gameCount() : 0;
			if (n > 0) { ui.setLibrary(i, std::min(std::max(0, g), n - 1)); logf("deleted: %s's list again, %d games", id.c_str(), n); return; }
			ui.setHome(i);
			logf("deleted: %s's last game, the home row", id.c_str());
			return;
		}
	ui.setHome(0);
}

// the games with a cover, of all the games on the shelves (each once: a favourite is in its system too), for the setup's
// Box art slide
static std::pair<int, int> artCount(Host& lib)
{
	std::set<std::string> all, have;
	for (int i = 0; i < lib.shelfCount(); i++)
		for (auto& g : lib.shelf(i).games) { all.insert(g.path); if (!g.box.empty()) have.insert(g.path); }
	return { (int)have.size(), (int)all.size() };
}

// the systems for Settings > Look & sound > Shown systems (id, name), from systems.conf
static std::vector<std::pair<std::string, std::string>> shelfSystems(const Host& lib)
{
	std::vector<std::pair<std::string, std::string>> r;
	for (auto& d : lib.systemDefs()) r.push_back({ d.id, d.name });
	return r;
}
// the systems with games on the home row (Scrape artworks > Systems lists them)
static std::set<std::string> gameSystems(Host& lib)
{
	std::set<std::string> r;
	for (int i = 0; i < lib.systemCount(); i++) if (!lib.shelf(i).games.empty()) r.insert(lib.shelf(i).def.id);
	return r;
}

// a change in Shown systems (Settings::SHELVES): the home row read again, on the same system when it is still there
template <class U> static void afterShelves(Host& lib, U& ui)
{
	std::string id = lib.systemCount() ? lib.shelf(ui.systemIndex()).def.id : "";
	lib.scan();
	ui.dataChanged();
	int at = 0;
	for (int i = 0; i < lib.systemCount(); i++) if (lib.shelf(i).def.id == id) at = i;
	ui.setHome(at);
	logf("shown systems: %d on the home row", lib.systemCount());
}

// the recorder: the menu's screen when it changes (home, a system's library, a game being started)
template <class U> static void recordView(U& ui, Host& lib)
{
	static int lastView = -1, lastSys = -1;
	int v = (int)ui.view(), sys = ui.systemIndex();
	if (v == lastView && (v != rnds::UI::LIBRARY || sys == lastSys)) return;
	lastView = v; lastSys = sys;
	std::string name = sys >= 0 && sys < lib.systemCount() ? lib.shelf(sys).def.name : std::string("?");
	if (v == rnds::UI::HOME) recordEvent("menu", "home");
	else if (v == rnds::UI::LIBRARY) recordEvent("menu", "library: %s", name.c_str());
	else if (ui.gameIndex() >= 0) recordEvent("menu", "starting: %s (%s)", lib.gameAt(ui.gameIndex()).title.c_str(), name.c_str());
}

// the headless test's BananaDS (ndsoverlay below): the companion overlay's presenter in a child process, by bovl.h alone
// as BananaDS's compoverlay.cpp does it: it waits for the icon, opens, takes the first picture, drags a finger over the
// page and takes the next one by its changed part, then a tap on the page's own Back to game must ask for the close.
// The pictures: <out>ndsoverlay-{icon,open,drag}.png. 0 when everything held
static int ndsPresenterTest(const std::string& file, const std::string& out, bool pages = false)
{
	auto fail = [](const char* why) { fprintf(stderr, "ndsoverlay presenter: FAIL %s\n", why); return 1; };
	bovl_shm* s = nullptr;
	if (bovl_attach(file.c_str(), &s) != 0) return fail("no file");
	bovl_presenter_ready(s, 1);
	const int W = (int)s->width, H = (int)s->height;
	auto wait = [](const std::function<bool()>& f, int ms) { for (int i = 0; i < ms / 5; i++) { if (f()) return true; usleep(5000); } return f(); };
	auto png = [&](const std::string& name, const uint16_t* px, int w, int h, int stride)
	{
		std::vector<uint8_t> rgb((size_t)w * h * 3);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++)
			{
				const uint16_t v = px[(size_t)y * stride + x];
				uint8_t* d = &rgb[((size_t)y * w + x) * 3];
				d[0] = (uint8_t)((v >> 11) << 3 | (v >> 13)); d[1] = (uint8_t)(((v >> 5) & 63) << 2 | ((v >> 9) & 3)); d[2] = (uint8_t)((v & 31) << 3 | ((v >> 2) & 7));
			}
		stbi_write_png((out + name).c_str(), w, h, 3, rgb.data(), w * 3);
	};
	// the icon (over mid-grey, as on a game)
	static bovl_icon ic;
	uint32_t iseq = 0;
	if (!wait([&] { return bovl_icon_read(s, &iseq, &ic) == 1 && ic.on; }, 3000)) return fail("no icon");
	if (!ic.w || !ic.h || (!pages && ic.badge != 2) || ic.corner != BOVL_CORNER_TR) return fail("the icon's fields");
	{
		// a tap counts 4 mm past the plate (the picture's inner sides hold the badge's 9 px of the look past it): the panels
		// are 81 mm (640 px) and 87 mm (1024 px) wide
		const double mm = (ic.slop + std::lround(9 * H / 480.0)) / (W / (W >= 1024 ? 87.0 : 81.0));
		if (mm < 3.9) { fprintf(stderr, "ndsoverlay presenter: slop %u px = %.1f mm past the plate\n", ic.slop, mm); return fail("the icon's tap area is too small"); }
	}
	{
		std::vector<uint16_t> g(ic.w * ic.h);
		for (size_t i = 0; i < g.size(); i++)
		{
			const uint32_t p = ic.px[i], a = p >> 24, k = 255 - a;
			const uint32_t r = ((p >> 16) & 255) + 0x80 * k / 255, gg = ((p >> 8) & 255) + 0x80 * k / 255, b = (p & 255) + 0x80 * k / 255;
			g[i] = (uint16_t)((r >> 3) << 11 | (gg >> 2) << 5 | (b >> 3));
		}
		png("ndsoverlay-icon.png", g.data(), (int)ic.w, (int)ic.h, (int)ic.w);
	}
	const bovl_rect icon{ W - (int)ic.margin - (int)ic.w, (int)ic.margin, (int)ic.w, (int)ic.h };
	bovl_set_rects(s, icon, bovl_rect{ 0, 0, W, H });
	// open: the first picture made for this opening
	std::vector<uint16_t> pic((size_t)W * H, 0);
	uint64_t has = 0;
	bovl_set_open(s, 1);
	const uint32_t seq = bovl_open_seq(s);
	bovl_slot h;
	auto take = [&](uint32_t wantSeq) -> bool
	{
		const int k = bovl_claim(s, has, &h);
		if (k < 0) return false;
		const bool ok = h.open_seq == wantSeq;
		if (ok)
		{
			const bovl_rect c = bovl_changed(s, has, h.frame);
			const uint16_t* src = bovl_pixels(s, (uint32_t)k);
			for (int y = c.y; y < c.y + c.h; y++) memcpy(&pic[(size_t)y * W + c.x], &src[(size_t)y * (s->stride / 2) + c.x], (size_t)c.w * 2);
			has = h.frame;
		}
		bovl_release(s);
		return ok;
	};
	if (!wait([&] { return take(seq); }, 3000)) return fail("no picture after opening");
	png("ndsoverlay-open.png", pic.data(), W, H, W);
	size_t lit = 0;
	for (uint16_t v : pic) lit += v != 0;
	if (lit < pic.size() / 2) return fail("the picture is mostly black");
	if (pages)	// (the companion's pages: the picture is the check; Back to game in the icon's place is BananaDS's own)
	{
		bovl_set_open(s, 0);
		usleep(100000);
		bovl_detach(s);
		fprintf(stderr, "ndsoverlay presenter: pages: icon %ux%u badge %u, %d px lit\n", ic.w, ic.h, ic.badge, (int)lit);
		return 0;
	}
	const std::vector<uint16_t> opened = pic;
	// a finger down and dragged: the page draws a dot under it; the next picture comes by its changed part
	const uint32_t ms = 1000;
	bovl_touch_push(s, BOVL_TOUCH_DOWN, W / 6, H * 3 / 4, ms);
	bovl_touch_push(s, BOVL_TOUCH_MOVE, W / 5, H * 3 / 4, ms + 16);
	bovl_touch_push(s, BOVL_TOUCH_MOVE, W / 4, H * 3 / 4, ms + 32);
	const uint64_t before = has;
	if (!wait([&] { take(seq); return has > before && pic[(size_t)(H * 3 / 4) * W + W / 4] != opened[(size_t)(H * 3 / 4) * W + W / 4]; }, 3000))
		return fail("no dot under the finger");
	png("ndsoverlay-drag.png", pic.data(), W, H, W);
	if (memcmp(pic.data(), opened.data(), (size_t)W * 2 * (H / 8))) return fail("the drag changed the page's title too");	// (the counters below it change)
	bovl_touch_push(s, BOVL_TOUCH_UP, W / 4, H * 3 / 4, ms + 48);
	// the page's Back to game, left of the icon (BananaDS takes the icon's own place itself): the painter asks to close
	const int bx = icon.x - (int)(40 * H / 480.0f), by = icon.y + (int)(20 * H / 480.0f);
	bovl_touch_push(s, BOVL_TOUCH_DOWN, bx, by, ms + 100);
	bovl_touch_push(s, BOVL_TOUCH_UP, bx, by, ms + 150);
	uint32_t want = 1;
	if (!wait([&] { return bovl_take_request(s, &want) && want == 0; }, 3000)) return fail("Back to game didn't ask to close");
	bovl_set_open(s, 0);
	usleep(100000);
	bovl_detach(s);
	fprintf(stderr, "ndsoverlay presenter: icon %ux%u, pictures %llu, %d px lit\n", ic.w, ic.h, (unsigned long long)has, (int)lit);
	return 0;
}

// Parental controls' play time left today, over every theme's status bar (where its menu says, timeLeftAt), as the
// menu shows it: nothing with no limit
static void drawTimeLeft(Library& lib, const Menu& ui, Settings& settings)
{
	long left = lib.playLeft();
	if (left < 0) return;
	float x = 320, y = 32, room = 640;
	ui.timeLeftAt(x, y, room);
	settings.timeLeftPill((left + 59) / 60, x, y, room);
}

static int runHeadless(const Options& o, Host& lib, const std::string& variant, const std::string& theme)
{
	SoftBackend be(o.w, o.h);
	std::string layout = themePath(theme);
	std::unique_ptr<Menu> uiPtr(theme == "carts" ? (Menu*)new CartMenu(&lib, &be, o.banana + "/fonts", o.h / 480.0f)
		: isLayoutTheme(layout) ? (Menu*)new LayoutMenu(&lib, &be, layout, o.h / 480.0f, o.assets + "/fonts", o.banana + "/fonts")
		: new RndsMenu(&lib, &be, o.assets, o.h / 480.0f, variant));
	Menu& ui = *uiPtr;
	double now = 100000;
	std::stringstream ss(o.script);
	std::string cmd;
	auto settle = [&] { ui.update(now); ui.finishWork(); ui.update(now); };
	auto save = [&](int s, const std::string& path)
	{
		std::vector<uint8_t> rgb((size_t)o.w * o.h * 3);
		const uint32_t* p = be.pixels(s);
		for (size_t i = 0; i < (size_t)o.w * o.h; i++) { rgb[i * 3] = (p[i] >> 16) & 255; rgb[i * 3 + 1] = (p[i] >> 8) & 255; rgb[i * 3 + 2] = p[i] & 255; }
		return stbi_write_png(path.c_str(), o.w, o.h, 3, rgb.data(), o.w * 3) != 0;
	};
	ui.setHome(0);
	Settings settings(&be, o.assets, o.data, o.h / 480.0f, variant);
	settings.setFontDir(o.banana + "/fonts");
	settings.setVariant(theme);	// (as the handheld: a theme's look and fonts, Carts' and Glass' Inter)
	settings.thumbArgs = "--assets " + shellQuote(o.assets) + " --splash " + shellQuote(o.splash) + " --banana " + shellQuote(o.banana) +
		" --systems " + shellQuote(o.systems) + " --roms " + shellQuote(o.roms);
	settings.setSystems(shelfSystems(lib), gameSystems(lib));
	settings.setSync(true);
	settings.filesAsync = getenv("BANANA_FILES_ASYNC") != nullptr;	// (Files' job page and Stop: the sleep and filesdone ops)
	settings.setLibraryPaths(o.systems, o.roms);
	settings.log = [](const std::string& m) { logf("%s", m.c_str()); };
	settings.searchCount = [&](const std::string& q) { return lib.countMatches(q); };
	settings.allGames = [&]() { return lib.allGames(); };
	settings.artCount = [&] { return artCount(lib); };
	LowBattery low;
	FetchNotice fetchNotice;
	fetchNotice.check(o.data, now);	// (the jobs finished before: not news)
	GameEndNotice gameEnd;
	int looking = 0;	// "looking 1|2|0": the games-being-read pop-up as the device shows it (a change waiting, the second card)
	// the sync before a game as on the device, with its files under the output prefix and Wi-Fi as "wifi" says; its two
	// settings read from the card at each game, as the device's are (a pairing turns Auto sync on)
	auto homesync = [&](const char* key) { return getConfValue(o.data + "/settings.conf", key, "off"); };
	gamesync::Wait gate;
	gamesync::WifiFacts testWifi;
	const std::string testRun = o.headless + "run";
	std::string gateRom, gateSys;
	auto gamePlays = [&] { if (!gate.active()) { if (gate.backed()) logf("game not started: %s", gateRom.c_str()); else logf("game starts: %s", gateRom.c_str()); } };
	gate.wifi = [&] { return testWifi; };
	settings.setWifiFacts([&] { return testWifi; });
	gate.log = [](const std::string& s) { logf("%s", s.c_str()); };
	std::string levelLabel;	// (level <Volume|Brightness> <percent>: the keys' bubble, until "level off")
	int levelPercent = 0;
	be.overlay = [&](int screen)
	{
		if (screen == 0 && !settings.isOpen()) drawTimeLeft(lib, ui, settings);
		std::string gl1, gl2;
		if (screen == 0 && !levelLabel.empty()) settings.level(levelLabel, levelPercent);
		else if (screen == 0 && gate.text(gl1, gl2)) settings.popup(gl1, gl2);
		else if (screen == 0 && low.showing(now)) settings.notice(low.title, low.body, low.percent);
		else if (screen == 0 && fetchNotice.showing(now)) settings.banner(fetchNotice.title, fetchNotice.body, fetchNotice.sign, fetchNotice.accent);
		else if (screen == 0 && gameEnd.showing(now)) settings.banner(gameEnd.title, gameEnd.body, gameEnd.sign, gameEnd.accent);
		else if (screen == 0 && looking) settings.popup(looking == 2 ? "Reading the second SD card" : "Looking for games",
			looking == 2 ? "Its games join the list in a moment" : "The game list is updated in a moment");
	};
	int lastLaunch = -1;	// (the headless "gameend": the game the last launch started)
	while (std::getline(ss, cmd, ';'))
	{
		std::stringstream cs(cmd);
		std::string op;
		cs >> op;
		ui.update(now);
		// home <place>: the row on that tile (its place, or its system's id)
		if (op == "home")
		{
			std::string sys; int s = 0; cs >> sys;
			if (!sys.empty() && isdigit((unsigned char)sys[0])) s = atoi(sys.c_str());
			else for (int i = 0; i < lib.systemCount(); i++) if (lib.shelf(i).def.id == sys) s = i;
			ui.setHome(s);
		}
		else if (op == "level") { std::string l; int p = 0; cs >> l >> p; levelLabel = l == "off" ? "" : l; levelPercent = p; }
		else if (op == "homeid")
		{
			// homeid <system id>: the shelf on that system's tile (one whose place depends on the card's games); an app's
			// (files, bshare): the Apps tile's list, on that app, so A starts it
			std::string id; cs >> id;
			int at = -1;
			for (int i = 0; i < lib.systemCount(); i++) if (lib.shelf(i).def.id == id) at = i;
			if (at >= 0) { ui.setHome(at); logf("homeid %s: tile %d", id.c_str(), at); }
			else
			{
				for (int i = 0; i < lib.systemCount() && at < 0; i++)
					if (lib.shelf(i).apps)
						for (size_t k = 0; k < lib.shelf(i).appDefs.size(); k++)
							if (lib.shelf(i).appDefs[k].id == id) { at = i; lib.openLibrary(i); ui.setLibrary(i, (int)k); logf("homeid %s: app %zu on the Apps tile %d", id.c_str(), k, i); break; }
				if (at < 0) { logf("homeid %s: not on the shelf", id.c_str()); return 2; }
			}
		}
		// lib <system> <game>: a system's list (its place on the row, or its id: nds, gba, recently-played, storeapps)
		else if (op == "lib")
		{
			std::string sys; int s = 0, g = 0; cs >> sys >> g;
			if (!sys.empty() && isdigit((unsigned char)sys[0])) s = atoi(sys.c_str());
			else
			{
				// (a system inside a group's tile: that group's row first)
				s = -1;
				for (int i = 0; i < lib.shelfCount(); i++) if (lib.shelf(i).def.id == sys && !lib.shelf(i).favorites) s = i;
				if (s < 0) for (int i = 0; i < lib.shelfCount(); i++) if (lib.shelf(i).def.id == sys) s = i;	// a collection (Favorites)
				if (s >= lib.systemCount()) { s = lib.reveal(s); lib.takeRowMoved(); ui.dataChanged(); }
			}
			if (s < 0 || s >= lib.systemCount()) { logf("lib %s: not on the shelf", sys.c_str()); return 2; }
			lib.openLibrary(s); ui.setLibrary(s, g);
		}
		else if (op == "games")
		{
			// games <system id>: that system's entries as the card has them ("@sd2/" before the second card's)
			std::string id, all; cs >> id;
			int at = -1;
			for (int i = 0; i < lib.shelfCount(); i++) if (lib.shelf(i).def.id == id && !lib.shelf(i).favorites) at = i;
			if (at >= 0) for (auto& g : lib.shelf(at).games) all += " [" + g.rel + "]";
			logf("games %s:%s", id.c_str(), at < 0 ? " not on the shelf" : all.c_str());
		}
		// gbarun <rom>: the line a Game Boy Advance game would start with (gbarun.h), the shelf's [gba] line as the list's
		else if (op == "gbarun")
		{
			std::string rom; std::getline(cs >> std::ws, rom);
			int at = -1;
			for (int i = 0; i < lib.systemCount(); i++) if (lib.shelf(i).def.id == "gba") at = i;
			if (at < 0) { logf("gbarun: no gba system"); return 2; }
			logf("gbarun %s: %s", rom.c_str(), gbaRunFor(settings, readSettings(o.data), o.data, o.systems, rom, lib.shelf(at).def.run).c_str());
		}
		// ended <game>: the program started from the open shelf has ended (what the handheld's loop does then)
		// gameclose: the game panel's game has ended (what runGame does with the panel then)
		else if (op == "gameclose") { settings.gameClose(); logf("gameclose"); }
		else if (op == "ended") { int g = 0; cs >> g; backFromGame(lib, ui, g); logf("ended: view %d sys %d", (int)ui.view(), ui.systemIndex()); }
		else if (op == "wait") { double ms = 0; cs >> ms; now += ms; }
		// sleep <ms>: as wait, but the time really passes (a helper process working meanwhile: the update download)
		else if (op == "sleep") { double ms = 0; cs >> ms; usleep((useconds_t)(ms * 1000)); now += ms; settings.update(now); }
		else if (op == "levels") logf("levels: %s", settings.levelsLine().c_str());	// the Volume and brightness rows' steps
		else if (op == "upstate") { settings.update(now); logf("upstate: %s", settings.updateState().c_str()); }
		// type <text>: typed on the open keyboard at once (the rest of the command, spaces too; never logged)
		else if (op == "type") { std::string t; std::getline(cs >> std::ws, t); settings.typeText(t); }
		else if (op == "resumeboot") { ResumeLater later; resumeAfterPoweroff(lib, o.data, (testRun + "/resume-once").c_str(), &later, now); }	// as at boot after Power off after sleeping
		// filesdone: real time until Files' job on its thread (BANANA_FILES_ASYNC) is over, 30 s at most; the update
		// after this command tells its outcome
		else if (op == "filesdone") { for (int i = 0; i < 3000 && settings.filesWorking(); i++) usleep(10000); }
		// fetchdone: banana-fetch's runner said a job finished (fetch.finished), as the device's loop hears of it
		else if (op == "fetchdone")
		{
			if (fetchNotice.check(o.data, now))
			{
				logf("notice: %s: %s", fetchNotice.title.c_str(), fetchNotice.body.c_str());
				settings.offerSd2Roms();
				if (fetchNotice.added && settings.artForNewGames()) logf("box art: fetching for the new games");
			}
		}
		// followart: the menu's loop with Settings closed, as the handheld runs it - the box art fetch followed, and
		// the library read again when it is done (the device logs the same line there)
		else if (op == "followart")
		{
			settings.followArt(now);
			if (settings.takeLibraryChanged()) logf("box art: done, the library again");
		}
		// wifi online|coming|none: what wlan0 says from now on, as the sync before a game reads it
		else if (op == "wifi")
		{
			std::string w; cs >> w;
			testWifi = {};
			testWifi.operUp = w == "online" || w == "coming";
			testWifi.hasAddr = w == "online";
		}
		else if (op == "launchpath") { std::string p; std::getline(cs >> std::ws, p); if (!launchPath(lib, p)) logf("no game at %s", p.c_str()); }
		// gameend [seconds]: what the menu does when the game last started ends; with seconds, its play recorded as
		// runGame records it (playstats.tsv)
		else if (op == "gameend")
		{
			if (lastLaunch < 0 && gateRom.empty()) { logf("gameend: nothing was launched"); return 2; }
			// (the menu back as runGame brings it back; a game started some other way, a resume's, has no place to go back to)
			if (lastLaunch >= 0)
			{
				long secs = 0;
				if (cs >> secs) recordPlay(lib, o.data, lastLaunch, secs, -1, 0);
				backFromGame(lib, ui, lastLaunch);
				ui.update(now);
				logf("gameend: view %d sys %d game %d (%s)", (int)ui.view(), ui.systemIndex(), ui.gameIndex(),
					ui.systemIndex() >= 0 && ui.systemIndex() < lib.systemCount() ? lib.shelf(ui.systemIndex()).def.id.c_str() : "-");
				lastLaunch = -1;
			}
			if (gamesync::gamePlayed(gateSys, gateRom)) logf("game end: nds-saves told");
			if (gamesync::syncsAfterGame(homesync("homesync_auto")) && !gamesync::shutdownAtGameEnd(o.data, testRun))
			{
				gameEnd.arm(testRun, gameTitle(lib, gateRom), now);
				if (gamesync::syncAfterGame(gamesync::syncTool(), gateRom, testRun, gameEnd.file)) logf("game end: home server sync started");
				else gameEnd.watching = false;
			}
		}
		else if (op == "battery")
		{
			// battery <percent> [charging]: what /sys would say from now on
			std::string ch;
			cs >> lib.testPower.percent >> ch;
			lib.testPower.charging = ch == "charging";
			if (low.check(lib.power(), shutdownPercent(o.data), now)) logf("battery %d%%: notice %s", lib.testPower.percent, low.showing(now) ? low.title.c_str() : "hidden");
		}
		else if (op == "looking") { cs >> looking; ui.update(now); ui.render(); logf("looking %d", looking); }
		else if (op == "press")
		{
			std::string b; cs >> b;
			static const std::map<std::string, Key> keys = { { "left", Key::LEFT }, { "right", Key::RIGHT }, { "up", Key::UP }, { "down", Key::DOWN },
				{ "a", Key::A }, { "b", Key::B }, { "x", Key::X }, { "y", Key::Y }, { "l", Key::L }, { "r", Key::R }, { "start", Key::START }, { "select", Key::SELECT } };
			rnds::UI::Button btn;
			// L2 and R2: the theme's own when it maps them, else L and R (as the handheld's buttons in handle)
			bool namedUsed = false;
			if ((b == "l2" || b == "r2") && !settings.isOpen() && ui.pressNamed(b, &namedUsed))
			{
				recordView(ui, lib);
				logf("press %s: %s, view %d sys %d game %d", b.c_str(), namedUsed ? "used" : "unused", (int)ui.view(), ui.systemIndex(), ui.gameIndex());
				continue;
			}
			if (b == "l2" || b == "r2") b.resize(1);
			auto it = keys.find(b);
			if (it == keys.end()) { logf("unknown button %s", b.c_str()); return 2; }
			if (low.hide(now)) logf("press %s: notice hidden", b.c_str());
			if (gate.active()) { gate.press(it->second == Key::B ? 'b' : it->second == Key::A ? 'a' : it->second == Key::X ? 'x' : 0); gamePlays(); continue; }
			// (as the handheld's own loop: no search and no settings while a game is being started, and X only on a game
			// that is there - a search with no result has none; a script that did either crashed the test run)
			if (!settings.isOpen() && ui.view() == rnds::UI::LAUNCH && (it->second == Key::SELECT || it->second == Key::START)) { logf("press %s: ignored (launching)", b.c_str()); continue; }
			if (!settings.isOpen() && it->second == Key::SELECT) { settings.openSearch(lib.searchQuery()); logf("press select: search open"); continue; }
			if (!settings.isOpen() && it->second == Key::X && lib.parentalOn()) { logf("press x: parental controls, no game page"); continue; }
			if (!settings.isOpen() && it->second == Key::X && ui.view() == rnds::UI::LIBRARY && lib.shelf(lib.currentShelf()).apps) { logf("press x: an app, no game page"); continue; }
			if (!settings.isOpen() && it->second == Key::X && ui.view() == rnds::UI::LIBRARY && ui.gameIndex() >= 0 && ui.gameIndex() < lib.gameCount())
			{
				const std::string& path = lib.gameAt(ui.gameIndex()).path;
				std::string key = lib.gameKey(ui.gameIndex());
				auto t = lib.gameTitles(key);
				settings.openGame(lib.gameAt(ui.gameIndex()).title, path.substr(path.rfind('/') + 1), lib.systemOf(ui.gameIndex()).id == "nds", key, t.name, t.sort, path, lib.gameAt(ui.gameIndex()).scraped,
					lib.systemOf(ui.gameIndex()).id, lib.systemOf(ui.gameIndex()).folder);
				logf("press x: game page for %s", path.c_str());
				logf("game page title: %s", lib.gameAt(ui.gameIndex()).title.c_str());
				continue;
			}
			// A on an app in the Apps tile's list: straight in (no game's ready screen): its page, or it starts
			if (!settings.isOpen() && it->second == Key::A && ui.view() == rnds::UI::LIBRARY && lib.shelf(lib.currentShelf()).apps && ui.gameIndex() >= 0)
			{
				int g = ui.gameIndex();
				if (openPage(settings, internalPage(lib.systemOf(g)))) logf("press %s: %s open", b.c_str(), lib.systemOf(g).run.c_str());
				else { lib.launch(g); logf("press %s: app %s started", b.c_str(), lib.systemOf(g).id.c_str()); }
				continue;
			}
			if (!settings.isOpen() && (it->second == Key::A || it->second == Key::X) && ui.view() == rnds::UI::HOME && ui.systemIndex() >= 0 &&
				ui.systemIndex() < lib.systemCount() && openPage(settings, internalPage(lib.shelf(ui.systemIndex()).def)))
			{
				logf("press %s: %s open", b.c_str(), lib.shelf(ui.systemIndex()).def.run.c_str());
				continue;
			}
			if (settings.isOpen() || it->second == Key::START)
			{
				if (!settings.isOpen())
				{
					if (lib.parentalOn()) settings.openLocked(); else settings.open();
					recordEvent("settings", "open");
					logf("press %s: settings open%s", b.c_str(), lib.parentalOn() ? " (locked: the PIN first)" : "");
					continue;
				}
				int r = (int)settings.press(it->second);
				if (r == Settings::TITLES)
				{
					int sys = ui.systemIndex(), g = ui.gameIndex();
					std::string path = g >= 0 && g < lib.gameCount() ? lib.gameAt(g).path : "";
					lib.setGameTitles(settings.gameKey, settings.gameName, settings.gameSort);
					ui.dataChanged();
					for (int i = 0; i < lib.gameCount(); i++) if (lib.gameAt(i).path == path) { ui.setLibrary(sys, i); break; }
					logf("titles %s: \"%s\" / \"%s\"", settings.gameKey.c_str(), settings.gameName.c_str(), settings.gameSort.c_str());
				}
				if (r == Settings::DELETED) afterDelete(lib, ui, settings.deletedFiles);
				if (r == Settings::CHANGED || r == Settings::THEME) rnds::endlessHome = readSettings(o.data)["home_endless"] != "off";
				if (r == Settings::SHELVES) { lib.appsTile = readSettings(o.data)["apps_tile"] != "off"; afterShelves(lib, ui); }
				// (Other systems > Open RetroArch: the entry the menu would start)
				if (r == Settings::LAUNCH) logf("launch: %s", settings.launchPath.c_str());
				if (r == Settings::SEARCH)
				{
					lib.setSearch(settings.searchText);
					ui.dataChanged();
					int sh = lib.searchShelf();
					if (sh >= 0) { lib.openLibrary(sh); ui.setLibrary(sh, 0); }
					else ui.setHome(0);
					logf("search \"%s\": shelf %d, %d games", settings.searchText.c_str(), sh, sh >= 0 ? (int)lib.shelf(sh).games.size() : -1);
				}
				logf("press %s: settings %s", b.c_str(), settings.isOpen() ? ("result " + std::to_string(r)).c_str() : "closed");
				if (settings.takeSetupFinished()) logf("setup finished: the welcome");
				if (!settings.isOpen()) recordEvent("settings", "closed");
				continue;
			}
			if (!uiButton(it->second, btn)) { logf("unknown button %s", b.c_str()); return 2; }
			bool used = btn == rnds::UI::B && closeGroup(lib, ui);
			if (!used) used = ui.press(btn);
			if (openGroup(lib, ui)) used = true;
			recordView(ui, lib);
			logf("press %s: %s, view %d sys %d game %d", b.c_str(), used ? "used" : "unused", (int)ui.view(), ui.systemIndex(), ui.gameIndex());
		}
		else if (op == "row")
		{
			// row <section> <key>: Settings open on that row of that list ("row System about"; the section may have
			// spaces: the key is the last word)
			std::string rest, sec, key;
			std::getline(cs >> std::ws, rest);
			size_t sp = rest.find_last_of(' ');
			if (sp != std::string::npos) { sec = rest.substr(0, sp); key = rest.substr(sp + 1); } else sec = rest;
			if (!settings.isOpen()) settings.open();
			settings.openSection(sec);
			settings.toRow(key);
			logf("row %s %s", sec.c_str(), key.c_str());
		}
		else if (op == "setup") { settings.setup(); logf("setup open"); }
		// setupagain: the setup as from Settings > System; setupat <slide>: the boot's, back on a slide (setup-step)
		else if (op == "setupneeded") logf("setupneeded: %d", Settings::setupNeeded(o.data) ? 1 : 0);
		else if (op == "setupstate") { settings.update(now); logf("setupstate: %s", settings.setupState().c_str()); }
		else if (op == "setupagain") { settings.setup(false); logf("setup open (again)"); }
		else if (op == "setupat") { std::string at; cs >> at; settings.setup(true, at); logf("setup open at %s", at.c_str()); }
		else if (op == "card")
		{
			// card <name> <text...>: the Welcome card at the setup's end
			std::string name, t; cs >> name; std::getline(cs >> std::ws, t);
			settings.renderCard(t, settings.ownerName(), 196, 30);
			if (!save(0, o.headless + name + "-top.png") || !save(1, o.headless + name + "-bot.png")) return 1;
			logf("card %s", name.c_str());
		}
		else if (op == "arrival" || op == "arrivalbench")
		{
			// arrival <name> <ms>: the first boot's arrival at that time (from the boot animation's last frame);
			// arrivalbench: every frame of it 16.7 ms apart, the drawing timed (run it on a handheld for its CPU)
			static Arrival ar;
			static bool loaded = false;
			if (!loaded)
			{
				Splash sp;
				if (!sp.load(o.splash, o.banana + "/banana-48.png", variant, o.w, o.h) || !ar.load(o.splash, o.w, o.h)) { logf("no splash assets in %s", o.splash.c_str()); return 1; }
				sp.draw(be.canvas(0), be.canvas(1), Splash::INTRO_END, true);
				ar.setStart(be.pixels(0), be.pixels(1));
				settings.renderCard("Welcome to", "", 174, 26);
				ar.setCaption(be.pixels(0));
				ar.onCue = [](const std::string& c) { logf("arrival cue %s", c.c_str()); };
				loaded = true;
			}
			if (op == "arrival")
			{
				std::string name; double t = 0;
				cs >> name >> t;
				ar.draw(be.canvas(0), be.canvas(1), t);
				if (!save(0, o.headless + name + "-top.png") || !save(1, o.headless + name + "-bot.png")) return 1;
				logf("arrival %s at %.0f ms", name.c_str(), t);
			}
			else
			{
				// per phase: the zoom and rumble, the burst, the flight, the glow, the card
				const double ends[] = { Arrival::RUMBLE_END, Arrival::LOCK, Arrival::FOLLOW_END, Arrival::WHITE, Arrival::END };
				const char* names[] = { "zoom", "burst", "follow", "glow", "card" };
				double sum[5] = {}, worst[5] = {};
				int cnt[5] = {}, over = 0;
				for (double t = 0; t < Arrival::END; t += 1000.0 / 60)
				{
					int ph = 0;
					while (ph < 4 && t >= ends[ph]) ph++;
					if (ar.still(t)) continue;
					double t0 = nowMs();
					ar.draw(be.canvas(0), be.canvas(1), t);
					double d = nowMs() - t0;
					sum[ph] += d; worst[ph] = std::max(worst[ph], d); cnt[ph]++;
					if (d > 12) over++;
				}
				for (int i = 0; i < 5; i++)
					logf("arrivalbench %s: %d frames, %.2f ms average, %.2f worst", names[i], cnt[i], cnt[i] ? sum[i] / cnt[i] : 0, worst[i]);
				logf("arrivalbench: %d frames over 12 ms", over);
			}
		}
		// helpcheck: every Settings row's help (and a game page's) laid out as the top panel would: fits or OVERFLOW
		else if (op == "helpcheck") { int n = settings.helpCheck([&](const std::string& l) { logf("%s", l.c_str()); }); logf("helpcheck: %d texts", n); }
		// helpof <key>: that Settings row's help as it is worded now, in the language loaded (a line put together from
		// what the card holds, which helpcheck's layout doesn't read)
		else if (op == "helpof") { std::string k; cs >> k; logf("helpof %s: %s", k.c_str(), settings.helpShown(k).c_str()); }
		// search <text>: the search keyboard open with that text typed (START then searches)
		else if (op == "search") { std::string t; std::getline(cs, t); size_t b = t.find_first_not_of(' '); settings.openSearch(b == std::string::npos ? "" : t.substr(b)); logf("search open: \"%s\"", t.c_str()); }
		else if (op == "inkon")
		{
			// inkon <rrggbb>: the text on that accent (Text on accent's mode) and its second line, with their contrast
			std::string h; cs >> h;
			uint32_t bg = (uint32_t)strtoul(h.c_str(), nullptr, 16), ink = rnds::inkOn(bg), sub = rnds::subInkOn(bg);
			logf("inkon %06x: ink %06x (%.1f:1), sub %06x (%.1f:1)", bg, ink, rnds::contrastRatio(ink, bg), sub, rnds::contrastRatio(sub, bg));
		}
		else if (op == "romicon")
		{
			// romicon <path>: the DS ROM's own icon (from a .nds or a .zip), and a pixel from its middle
			std::string path;
			std::getline(cs >> std::ws, path);
			rnds::Bitmap b = rnds::romIcon(path);
			if (b.empty()) logf("romicon %s: none", path.c_str());
			else
			{
				const uint8_t* px = &b.px[(16 * b.w + 16) * 4];
				logf("romicon %s: %dx%d, middle #%02x%02x%02x", path.c_str(), b.w, b.h, px[0], px[1], px[2]);
			}
		}
		else if (op == "frame")
		{
			// frame: the screens drawn once, as the device draws them after a press (no picture: many in a row are cheap)
			if (settings.isOpen()) { settings.update(now); settings.update(now); settings.render(); }
			else { settle(); ui.render(); }
		}
		else if (op == "mem")
		{
			// mem: what the process holds now (RSS) and the texture caches' shares of it (the menu's, the settings')
			std::ifstream st("/proc/self/status");
			std::string ln, rss;
			while (std::getline(st, ln)) if (ln.compare(0, 6, "VmRSS:") == 0) rss = ln.substr(6);
			Settings::CacheStats ss = settings.cacheStats();
			char sc[96];
			snprintf(sc, sizeof sc, "; settings cache %zu entries, %.1f MB of a %.1f MB budget", ss.entries, ss.bytes / 1048576.0, ss.budget / 1048576.0);
			if (auto* rm = dynamic_cast<RndsMenu*>(&ui))
			{
				rnds::UI::CacheStats cs = rm->engine().cacheStats();
				logf("mem: RSS%s; texture cache %zu entries, %.1f MB of a %.1f MB budget%s", rss.c_str(), cs.entries, cs.bytes / 1048576.0, cs.budget / 1048576.0, sc);
			}
			else logf("mem: RSS%s%s", rss.c_str(), sc);
		}
		else if (op == "touch")
		{
			// touch <screen> <x> <y>: a tap, in px of a 640x480 panel
			int scr = 1; float x = 0, y = 0;
			cs >> scr >> x >> y;
			float k = o.h / 480.0f;
			if (settings.isOpen() && scr == 1)
			{
				settings.touch(x * k, y * k, true);
				logf("touch %.0f %.0f: settings result %d", x, y, (int)settings.touch(x * k, y * k, false));
				if (settings.takeSetupFinished()) logf("setup finished: the welcome");
			}
			else
			{
				auto before = ui.view();
				int sysBefore = ui.systemIndex(), gameBefore = ui.gameIndex();
				ui.touch(scr, x * k, y * k, true);
				logf("touch %.0f %.0f: %s", x, y, ui.touch(scr, x * k, y * k, false) ? "used" : "unused");
				if (const char* snd = touchSound(before, sysBefore, gameBefore, ui.view(), ui.systemIndex(), ui.gameIndex())) logf("touch sound: %s", snd);
				// a layout theme's X, START or SELECT tapped (the device presses them: handleAgain)
				std::string tk = ui.takeTapKey();
				if (!tk.empty()) logf("touch: key %s", tk.c_str());
				if (tk == "select") settings.openSearch(lib.searchQuery());
				else if (tk == "start") settings.open();
			}
		}
		else if (op == "touchdown" || op == "touchmove" || op == "touchup")
		{
			// touchdown / touchmove / touchup <screen> <x> <y>: a finger's drag, in px of a 640x480 panel
			int scr = 1; float x = 0, y = 0;
			cs >> scr >> x >> y;
			float k = o.h / 480.0f;
			if (op == "touchdown")
			{
				settle(); ui.render();
				logf("touchdown %.0f %.0f: %s", x, y, ui.touch(scr, x * k, y * k, true) ? "used" : "unused");
			}
			else if (op == "touchmove")
				logf("touchmove %.0f %.0f: %s", x, y, ui.touchMove(scr, x * k, y * k) ? "used" : "unused");
			else
			{
				bool used = ui.touch(scr, x * k, y * k, false);
				logf("touchup %.0f %.0f: %s, view %d sys %d game %d", x, y, used ? "used" : "unused",
					(int)ui.view(), ui.systemIndex(), ui.gameIndex());
			}
		}
		else if (op == "gamepanel")
		{
			// gamepanel <screen> <rom>: the game panel for a RetroArch game on the other screen, with the Pokémon
			// companion and its pages when the ROM is a game it knows (its tables read before going on), as gamePanel
			// runs them for a real game
			int scr = 1; std::string rom;
			cs >> scr;
			std::getline(cs >> std::ws, rom);
			static pkmn::Companion comp;
			static std::unique_ptr<gba::Host> host;
			settings.gbaRelease();
			host.reset();
			bool pk = comp.open(rom);
			for (int i = 0; pk && i < 300 && !comp.tables(); i++) usleep(10000);
			settings.companion = pk ? &comp : nullptr;
			if (pk)
			{
				mkdir((o.headless + "gba-state").c_str(), 0755);
				host = std::make_unique<gba::Host>(comp, o.headless + "gba-state", false);
			}
			static VirtualKeyboard testVkbd;	// (tests: the panel's Keys tile without a /dev/uinput device)
			settings.gameKeyboard(getenv("BANANA_TEST_VKBD") ? &testVkbd : nullptr);
			settings.gamePpsspp(getenv("BANANA_TEST_PSP") != nullptr);	// (tests: a PSP game's panel)
			settings.gameOpen("Pokemon Test", "Game Boy Advance", scr, true);
			settings.gbaAttach(host.get());
			logf("gamepanel %s: companion %s", rom.c_str(), pk ? comp.game()->name : "none");
		}
		else if (op == "pokefeed")
		{
			// pokefeed <file>: the companion's requests, then the file as RetroArch's answers to them; a read the file has
			// no answer for (the save's, which the pages ask for) answered with zeros: nothing there
			std::string path;
			std::getline(cs >> std::ws, path);
			if (!settings.companion) { logf("pokefeed: no companion"); return 2; }
			std::string r = settings.companion->requests(now);
			std::ifstream f(path);
			std::stringstream b;
			b << f.rdbuf();
			std::string d = b.str();
			std::istringstream asked(r);
			for (std::string line; std::getline(asked, line);)
			{
				std::istringstream w(line);
				std::string cmd, addr; int len = 0;
				if (!(w >> cmd >> addr >> len) || cmd != "READ_CORE_MEMORY" || d.find("READ_CORE_MEMORY " + addr + " ") != std::string::npos) continue;
				d += "READ_CORE_MEMORY " + addr;
				for (int i = 0; i < len; i++) d += " 00";
				d += "\n";
			}
			settings.companion->feed(d.data(), d.size());
			settings.gameUpdate(now);
			const pkmn::Snapshot& sn = settings.companion->snapshot();
			logf("pokefeed %s: asked %d, party %zu, battle %d, foes %zu, view %s", path.c_str(), (int)std::count(r.begin(), r.end(), '\n'),
				sn.party.size(), (int)sn.inBattle, sn.foes.size(), settings.gamePanelView().c_str());
		}
		else if (op == "gcpanel")
		{
			// gcpanel <screen> <definitions folder> <rom>: the game panel with the game companion (gamecomp.h) when a
			// definition there matches the ROM
			int scr = 1; std::string dir, rom;
			cs >> scr >> dir;
			std::getline(cs >> std::ws, rom);
			static gcomp::Engine gc;
			bool on = gc.open(rom, dir);
			settings.companion = nullptr;
			settings.gameComp = on ? &gc : nullptr;
			settings.gameOpen("Companion Test", "Game Boy Advance", scr, true);
			logf("gcpanel %s: companion %s", rom.c_str(), on ? gc.game()->title.c_str() : "none");
		}
		else if (op == "achdone")
		{
			// achdone: real time until the Achievements page's list (and its badges asked for so far) is there, 10 s at most;
			// its state logged
			for (int i = 0; i < 1000 && settings.achWorking(); i++) usleep(10000);
			settings.update(now);
			logf("achdone: %s", settings.achState().c_str());
		}
		else if (op == "achopen")
		{
			// achopen <system id> <rom>: that game's Achievements page, as from its game page
			std::string sys, rom;
			cs >> sys;
			std::getline(cs >> std::ws, rom);
			std::string name = rom.substr(rom.rfind('/') + 1);
			settings.openAchievements(name.substr(0, name.rfind('.')), rom, sys);
			logf("achopen %s %s: %s", sys.c_str(), rom.c_str(), settings.achState().c_str());
		}
		else if (op == "gamesys")
		{
			// gamesys <system id> <rom>: the game panel's game (before gamepanel): its system and file, as runGame gives them
			std::string sys, rom;
			cs >> sys;
			std::getline(cs >> std::ws, rom);
			settings.gameSystem(sys);
			settings.gameRom(rom);
			logf("gamesys %s %s", sys.c_str(), rom.c_str());
		}
		else if (op == "gstates")
		{
			// gstates <dir>: the game panel's save states for <dir>/test.gba, states in <dir> (before gamepanel)
			std::string dir;
			std::getline(cs >> std::ws, dir);
			settings.gameRom(dir + "/test.gba", dir);
			logf("gstates %s", dir.c_str());
		}
		else if (op == "ndsoverlay")
		{
			// ndsoverlay [rom]: the DS companion's overlay (nds/overlay.h) end to end, as on the handheld: this process
			// paints in runWhileGame while a child plays BananaDS's part (ndsPresenterTest); the game's end is the child's.
			// Without a ROM the overlay's test page; with one of the nine games the companion's pages with its ROM data
			std::string romPath;
			std::getline(cs >> std::ws, romPath);
			const std::string f = o.headless + "companion-overlay.shm";
			nds::setAssets(o.assets);
			nds::Overlay ov;
			if (!ov.create(o.w, o.h, f)) { logf("ndsoverlay: no file"); return 2; }
			std::unique_ptr<nds::OverlayPage> page;
			if (romPath.empty()) page = nds::makeTestPage(ov);
			else
			{
				std::string err;
				auto r = nds::loadRom(romPath, o.headless + "nds-cache", &err);
				if (!r) { logf("ndsoverlay: %s: %s", romPath.c_str(), err.c_str()); return 2; }
				auto pp = std::make_unique<nds::PagesPage>(ov, o.assets, variant == "light");
				nds::PageData d;
				d.rom = r;
				pp->setData(d);
				page = std::move(pp);
				logf("ndsoverlay: %s", r->game.title.c_str());
			}
			fflush(nullptr);
			pid_t pid = fork();
			if (pid == 0) _exit(ndsPresenterTest(f, o.headless, !romPath.empty()));
			int status = 0;
			nds::runWhileGame(ov, *page, pid, status);
			const bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
			logf("ndsoverlay: the presenter %s; %llu pictures sent (%.0f KB)", ok ? "passed" : "FAILED", (unsigned long long)ov.framesSent,
				ov.bytesSent / 1024.0);
			ov.close();
			if (!ok || access(f.c_str(), F_OK) == 0) return 1;
		}
		else if (op == "rablock")
		{
			// rablock <file>: an emulator's RetroAchievements block (bcomp.h) from "key value" lines - state N, game N,
			// rp text, near id percent measured title..., unlock id title... - through a producer in this process
			std::string path;
			std::getline(cs >> std::ws, path);
			static CompLink link;
			static bcomp_producer prod;
			if (!link.open())
			{
				link.create(o.headless + "companion.shm");
				bcomp_attach(&prod, (o.headless + "companion.shm").c_str());
				bcomp_publish(&prod);
			}
			std::ifstream f(path);
			std::string ln;
			bcomp_ra_begin(&prod);
			bcomp_ra& ra = prod.shm->ra;
			int nn = 0;
			while (std::getline(f, ln))
			{
				std::istringstream ls(ln);
				std::string k;
				ls >> k;
				if (k == "state") ls >> ra.state;
				else if (k == "game") ls >> ra.game_id;
				else if (k == "rp") { std::string v; std::getline(ls >> std::ws, v); snprintf(ra.rp, sizeof ra.rp, "%s", v.c_str()); }
				else if (k == "near" && nn < BCOMP_RA_NEAR)
				{
					bcomp_ra_near& n = ra.near_[nn++];
					std::string m, t;
					ls >> n.id >> n.percent >> m;
					std::getline(ls >> std::ws, t);
					snprintf(n.measured, sizeof n.measured, "%s", m.c_str());
					snprintf(n.title, sizeof n.title, "%s", t.c_str());
				}
				else if (k == "unlock") { uint32_t id = 0; std::string t; ls >> id; std::getline(ls >> std::ws, t); bcomp_ra_push(&prod, BCOMP_EV_UNLOCK, id, "", t.c_str()); }
			}
			bcomp_ra_end(&prod);
			settings.link = &link;
			settings.gameUpdate(now);
			logf("rablock %s: state %u rp '%s' near %d", path.c_str(), ra.state, ra.rp, nn);
		}
		else if (op == "gcaudit")
		{
			// gcaudit <definitions folder>: every definition's pages drawn once (nothing read): what may want a look
			std::string dir;
			std::getline(cs >> std::ws, dir);
			std::istringstream idx(gcomp::makeIndex(dir));
			std::string ln;
			int n = 0, issues = 0;
			while (std::getline(idx, ln))
			{
				if (ln.empty() || ln[0] == '#') continue;
				std::string why;
				auto d = gcomp::loadDef(dir + "/" + ln.substr(0, ln.find('\t')), &why);
				if (!d) { logf("gcaudit %s: %s", ln.c_str(), why.c_str()); issues++; continue; }
				static gcomp::Engine gc;
				gc.openDef(d);
				gc.requests(0);
				settings.companion = nullptr;
				settings.gameComp = &gc;
				settings.gameOpen(d->title, "Game Boy Advance", 1, true);
				issues += settings.gcAudit([&](const std::string& l) { logf("gcaudit %s", l.c_str()); });
				settings.gameClose();
				settings.gameComp = nullptr;
				n++;
			}
			logf("gcaudit: %d definitions, %d to look at", n, issues);
		}
		else if (op == "gcfeed")
		{
			// gcfeed <file>: the game companion's requests (logged), then the file as RetroArch's answers ("-": none)
			std::string path;
			std::getline(cs >> std::ws, path);
			if (!settings.gameComp) { logf("gcfeed: no companion"); return 2; }
			std::string r = settings.gameComp->requests(now + 1e9);	// (always due)
			std::string d;
			if (path != "-") { std::ifstream f(path); std::stringstream b; b << f.rdbuf(); d = b.str(); }
			settings.gameComp->feed(d.data(), d.size());
			settings.gameUpdate(now);
			std::string one = r;
			std::replace(one.begin(), one.end(), '\n', ';');
			logf("gcfeed %s: asked %d (%s) seen %d", path.c_str(), settings.gameComp->reads(), one.c_str(), (int)settings.gameComp->snapshot().seen);
		}
		else if (op == "gbutton")
		{
			// gbutton <f|back|l2|r2|l3|r3>: that button pressed while the game runs (F: the menu; a Companion button
			// switches between the menu and the companion)
			std::string b;
			cs >> b;
			const int code = b == "f" ? BTN_MODE : b == "back" ? BTN_Z : b == "l2" ? BTN_TL2 : b == "r2" ? BTN_TR2 : b == "l3" ? BTN_THUMBL : b == "r3" ? BTN_THUMBR : 0;
			const bool changed = settings.gameButton(code, now);
			logf("gbutton %s: %s view %s", b.c_str(), changed ? "switched" : "nothing", settings.gamePanelView().c_str());
		}
		else if (op == "gtouch")
		{
			// gtouch <x> <y>: a tap on the game panel, in px of a 640x480 panel
			float x = 0, y = 0;
			cs >> x >> y;
			float k = o.h / 480.0f;
			settings.gameTouch(x * k, y * k, true);
			const Settings::GameAction act = settings.gameTouch(x * k, y * k, false);
			settings.gameUpdate(now);
			logf("gtouch %.0f %.0f: action %d keys %d view %s", x, y, (int)act, settings.gameKeysOpen() ? 1 : 0, settings.gamePanelView().c_str());
		}
		else if (op == "gbahost")
		{
			// gbahost: waits (up to 10 s) for the GBA companion's ROM data (gamepanel's host)
			if (!settings.companion) { logf("gbahost: no companion"); return 2; }
			for (int i = 0; i < 1000; i++)
			{
				settings.gameUpdate(now);
				if (settings.gbaReady() != 0) break;
				usleep(10000);
			}
			settings.gameUpdate(now);
			logf("gbahost: %s %s view %s", settings.gbaReady() > 0 ? "ready" : settings.gbaReady() < -1 ? "unsupported" : settings.gbaReady() < 0 ? "failed" : "timeout",
				settings.gbaTitle().c_str(), settings.gamePanelView().c_str());
		}
		else if (op == "gshot")
		{
			std::string name; cs >> name;
			settings.gameUpdate(now);
			settings.gameRender();
			if (!save(0, o.headless + name + "-top.png") || !save(1, o.headless + name + "-bot.png")) { logf("can't write %s", name.c_str()); return 1; }
			logf("gshot %s", name.c_str());
		}
		else if (op == "swipe")
		{
			// swipe <x1> <y1> <x2> <y2>: a finger down at one point and up at the other, on the bottom panel (the settings',
			// else the menu's)
			float x1 = 0, y1 = 0, x2 = 0, y2 = 0;
			cs >> x1 >> y1 >> x2 >> y2;
			float k = o.h / 480.0f;
			if (!settings.isOpen())
			{
				ui.touch(1, x1 * k, y1 * k, true);
				logf("swipe %.0f %.0f -> %.0f %.0f: %s", x1, y1, x2, y2, ui.touch(1, x2 * k, y2 * k, false) ? "used" : "unused");
				continue;
			}
			settings.touch(x1 * k, y1 * k, true);
			logf("swipe %.0f %.0f -> %.0f %.0f: settings result %d", x1, y1, x2, y2, (int)settings.touch(x2 * k, y2 * k, false));
		}
		else if (op == "unlink")
		{
			// unlink <path>: remove a test file after a completed headless shot
			std::string path;
			std::getline(cs >> std::ws, path);
			if (path.empty() || std::remove(path.c_str()) != 0) { logf("unlink %s: %s", path.c_str(), strerror(errno)); return 1; }
			logf("unlink %s", path.c_str());
		}
		else if (op == "shot" || op == "snap")
		{
			// snap: the menu as one frame on the device shows it, its pictures' loads finished once (a shot settles
			// twice: a picture the cache dropped meanwhile is back)
			std::string name; cs >> name;
			double t0 = 0, t1 = 0;
			if (op == "snap") { settle(); t0 = nowMs(); ui.render(); t1 = nowMs(); }
			else if (settings.isOpen())
			{
				settings.update(now);	// what came back since the last command (a press skips the update below)
				settings.update(now);
				settings.render();
				t0 = nowMs(); settings.render(); t1 = nowMs();
			}
			else
			{
				settle(); ui.render(); settle(); ui.render();
				t0 = nowMs();
				ui.render();
				t1 = nowMs();
			}
			if (!save(0, o.headless + name + "-top.png") || !save(1, o.headless + name + "-bot.png")) { logf("can't write %s", name.c_str()); return 1; }
			logf("shot %s (frame %.2f ms, wake %d)", name.c_str(), t1 - t0, ui.nextWake());
		}
		else if (op == "splash")
		{
			// splash <name> <ms> [ready]: the boot animation at that time
			std::string name; double t = 0; int ready = 0;
			cs >> name >> t >> ready;
			static Splash sp;
			static bool loaded = false;
			if (!loaded && !(loaded = sp.load(o.splash, o.banana + "/banana-48.png", variant, o.w, o.h))) { logf("no splash assets in %s", o.splash.c_str()); return 1; }
			sp.draw(be.canvas(0), be.canvas(1), t, ready != 0);
			if (!save(0, o.headless + name + "-top.png") || !save(1, o.headless + name + "-bot.png")) return 1;
			logf("splash %s at %.0f ms", name.c_str(), t);
		}
		else if (op == "outro")
		{
			// outro <name> <ms>: the shutdown animation at that time
			std::string name; double t = 0;
			cs >> name >> t;
			static Splash sp;
			static bool loaded = false;
			if (!loaded && !(loaded = sp.load(o.splash, o.banana + "/banana-48.png", variant, o.w, o.h))) { logf("no splash assets in %s", o.splash.c_str()); return 1; }
			sp.onCue = [](const std::string& n) { logf("outro cue %s", n.c_str()); };
			sp.drawOutro(be.canvas(0), be.canvas(1), t);
			if (!save(0, o.headless + name + "-top.png") || !save(1, o.headless + name + "-bot.png")) return 1;
			logf("outro %s at %.0f ms", name.c_str(), t);
		}
		else if (op == "bench")
		{
			// bench N [EVERY BUTTON]: N frames 16.7 ms apart, as the panels would show them: the main thread's time per
			// frame (the engine's and the backend's; the drawing alone after it, then the picture worker's, done between
			// the two here), pressing
			// BUTTON every EVERY frames (scrolling)
			int n = 60, every = 0; std::string bn;
			cs >> n >> every >> bn;
			Key bk = bn == "left" ? Key::LEFT : bn == "up" ? Key::UP : bn == "down" ? Key::DOWN : Key::RIGHT;
			double total = 0, worst = 0, draw = 0, drawWorst = 0, work = 0, workWorst = 0;
			be.skipped = 0;
			be.redrawn = 0;
			be.composeMs = 0;
			std::vector<double> dts;
			for (int i = 0; i < n; i++)
			{
				now += 1000.0 / 60;
				rnds::UI::Button btn;
				if (every > 0 && i % every == 0 && uiButton(bk, btn)) ui.press(btn);
				double t0 = nowMs();
				ui.update(now);
				double t1 = nowMs();
				ui.finishWork();
				double t2 = nowMs();
				ui.render();
				double t3 = nowMs(), dt = (t1 - t0) + (t3 - t2);
				total += dt; worst = std::max(worst, dt);
				dts.push_back(dt);
				draw += t3 - t2; drawWorst = std::max(drawWorst, t3 - t2);
				work += t2 - t1; workWorst = std::max(workWorst, t2 - t1);
			}
			// (the main thread's time: the worker's runs beside it on the device)
			std::sort(dts.begin(), dts.end());
			double p95 = dts.empty() ? 0 : dts[std::min(dts.size() - 1, (size_t)(dts.size() * 0.95))];
			int over = 0;
			for (double d : dts) over += d > 16.7;
			logf("bench: %d frames, %.2f ms average, %.2f ms p95, %d over 16.7 ms (composing the screens %.2f ms average)", n, n ? total / n : 0, p95, over, n ? be.composeMs / n : 0);
			logf("bench: %d frames, %.2f ms average, %.2f ms worst (drawing %.2f / %.2f; the worker %.2f / %.2f), %d of %d screens unchanged, %.1f%% of pixels drawn again", n, total / n, worst,
				draw / n, drawWorst, work / n, workWorst, be.skipped, 2 * n, 100.0 * be.redrawn / (2.0 * n * be.width() * be.height()));
		}
		else if (!op.empty()) { logf("unknown command %s", op.c_str()); return 2; }
		if (settings.isOpen()) { settings.update(now); settings.update(now); }
		if (gameEnd.check(now)) logf("notice: %s: %s", gameEnd.title.c_str(), gameEnd.body.c_str());
		if (lib.pendingLaunch() >= 0 && lib.pendingLaunch() >= lib.gameCount()) lib.clearLaunch();	// (the shelf changed under it)
		if (lib.pendingLaunch() >= 0)
		{
			int g = lib.pendingLaunch();
			recordEvent("game", "start: %s (%s)", lib.gameAt(g).title.c_str(), lib.systemOf(g).id.c_str());
			lib.clearLaunch();
			// (an internal page's entry first: in a test there is no .app file for it, so no game at g)
			if (openPage(settings, internalPage(lib.systemOf(g)))) { ui.setHome(lib.currentShelf()); logf("launch %d: %s open", g, lib.systemOf(g).run.c_str()); }
			else if (parental::playLeft(o.data) == 0) logf("launch refused: today's play time is up");
			else
			{
				logf("launch %d: %s (system %s)", g, lib.gameAt(g).path.c_str(), lib.systemOf(g).id.c_str());
				lastLaunch = g;
				const SystemDef& sd = lib.systemOf(g);
				const std::string& rom = lib.gameAt(g).path;
				bool decided = false;
				if (sd.id == "gba")
				{
					std::string r = gbaRunFor(settings, readSettings(o.data), o.data, o.systems, rom, sd.run, sd.pick, &decided);
					if (decided && !sd.pick.empty()) logf("pick (%s): skipped (gba choice/companion: %s)", sd.id.c_str(), r.c_str());
				}
				if (!decided) pickRun(sd, rom);	// (the system's pick, if it has one, as a launch runs it: logged)
				gateRom = lib.gameAt(g).path; gateSys = lib.systemOf(g).id;
				if (gamesync::wanted(homesync("homesync_auto"), homesync("homesync_launch"), o.data + "/romsync.json", o.roms, gateRom, testRun + "/resume-once", gamesync::sd2Roms(testRun)))
					gate.begin(gamesync::syncTool(), gateRom, testRun, now);
				unlink((testRun + "/resume-once").c_str());	// (its launcher's to remove)
				gamePlays();
			}
		}
		else if (gate.active())
		{
			gate.step(now);
			gamePlays();
		}
		ui.update(now);
		if (rearrange(lib, ui)) logf("shelf: %d systems, cursor on %s", lib.systemCount(), lib.shelf(ui.systemIndex()).def.id.c_str());
	}
	gate.end();
	return 0;
}

// a process's start time (/proc/<pid>/stat field 22): the pid file's second word, so a reused pid is not the game
static unsigned long long procStart(pid_t pid)
{
	char path[32], buf[1024];
	snprintf(path, sizeof path, "/proc/%d/stat", (int)pid);
	FILE* f = fopen(path, "r");
	if (!f || !fgets(buf, sizeof buf, f)) { if (f) fclose(f); return 0; }
	fclose(f);
	char* q = strrchr(buf, ')');
	if (!q) return 0;
	q += 2;
	for (int i = 0; i < 19 && *q; i++) { while (*q && *q != ' ') q++; while (*q == ' ') q++; }
	return strtoull(q, nullptr, 10);
}

// a command to the non-blocking game-panel pipe: EAGAIN is retried for 200 ms (a loading game isn't reading yet)
static bool pipeWrite(int fd, const char* p, size_t n)
{
	const double until = nowMs() + 200;
	while (n)
	{
		ssize_t w = write(fd, p, n);
		if (w > 0) { p += w; n -= (size_t)w; continue; }
		if (w == 0) return false;
		if (w < 0 && errno == EINTR) continue;
		if (w < 0 && errno == EAGAIN)
		{
			int left = (int)(until - nowMs());
			if (left > 0)
			{
				pollfd pf = { fd, POLLOUT, 0 };
				int r = poll(&pf, 1, left);
				if (r < 0 && errno == EINTR) continue;
				if (r > 0) continue;
			}
		}
		return false;
	}
	return true;
}

// ---- the boot animation and the hand-over to the menu --------------------------------------------------------
// one frame to the panels, then wait for its flip (or a signal)
static int gUnsent = 0;	// frames present() refused because a flip was still pending (never shown)
// The wait for the flips. A signal (bananad's after a wake, a volume key's) interrupts poll() (EINTR): it used to end the
// wait with the flips still pending, and nothing read their event after that: present() refused every later frame
// ("a flip still pending") and the panels kept one picture until the menu's loop took over (the first boot's arrival
// "froze", 2026-10-27). Now the wait goes on after EINTR, and a frame still waits for an earlier flip before it goes.
static void waitFlips(Display& disp, int sig)
{
	const double until = nowMs() + 250;	// (a flip event never comes: not waited on for good)
	while (disp.flipPending() && nowMs() < until)
	{
		pollfd p[2] = { { disp.pollFd(), POLLIN, 0 }, { sig, POLLIN, 0 } };
		int r = poll(p, sig >= 0 ? 2 : 1, 100);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0 || (sig >= 0 && (p[1].revents & POLLIN))) return;
		if (p[0].revents & POLLIN) disp.handleEvents();
	}
}
static void showFrame(Display& disp, SoftBackend& be, int sig)
{
	if (disp.flipPending()) waitFlips(disp, sig);
	const uint32_t* scr[2] = { be.pixels(0), be.pixels(1) };
	Damage dmg[2] = { be.takeDamage(0), be.takeDamage(1) };
	if (disp.flipPending()) gUnsent++;
	if (!disp.present(scr, dmg)) return;
	waitFlips(disp, sig);
}

static Splash gSplash;

// plays until the intro is over and the menu is ready (with the animation off: only the wait for the menu)
static void playSplash(Display& disp, SoftBackend& be, const Options& o, const std::string& variant, bool on,
	std::atomic<bool>& ready, Sound& sound, int sig)
{
	if (!on || !gSplash.load(o.splash, o.banana + "/banana-48.png", variant, be.width(), be.height()))
	{
		while (!ready) usleep(2000);
		return;
	}
	gSplash.onCue = [&sound](const std::string& n) { sound.playBase(n); };	// (the intro: the menu's own sounds)
	double t0 = nowMs();
	for (;;)
	{
		double t = nowMs() - t0;
		bool r = ready;
		if (gSplash.finished(t, r)) break;
		gSplash.draw(be.canvas(0), be.canvas(1), t, r);
		showFrame(disp, be, sig);
		int wait = gSplash.nextFrame(nowMs() - t0, ready);
		if (wait > 16) usleep(std::min(wait, 50) * 1000);	// waiting on the library: look again now and then
	}
}

// The iris: on each panel a circle round its centre, the picture inside it and black outside. Its edge goes in steps
// of the splash's own pixels (2 at 480 lines), as pixel art would draw it; timed by the clock, a frame each refresh.
struct Iris
{
	Display& disp;
	SoftBackend& be;
	int W, H, block;
	size_t n;
	float full;
	// the boot's (the user: the boot animation keeps its length, only the boot itself gets faster); after a game the
	// opening is GAME_OPEN, 3x as fast
	static constexpr double CLOSE = 360, HOLD = 70, OPEN = 450, GAME_OPEN = 150;
	Iris(Display& d, SoftBackend& b) : disp(d), be(b), W(b.width()), H(b.height())
	{
		n = (size_t)W * H;
		block = std::max(1, (int)std::lround(2 * H / 480.0f));
		full = std::sqrt((float)(W * W + H * H)) / 2 + block;	// the corners
	}
	void frame(const std::vector<uint32_t>* src, float r)
	{
		for (int sc = 0; sc < 2; sc++)
		{
			uint32_t* d = be.canvas(sc);
			for (int y0 = 0; y0 < H; y0 += block)
			{
				// the row band's half-width inside the circle, in whole blocks
				float dy = (y0 + block * 0.5f) - H * 0.5f;
				float h2 = r * r - dy * dy;
				int half = h2 > 0 ? (int)(std::sqrt(h2) / block) * block : -1;
				int xa = half < 0 ? W : std::max(0, W / 2 - half), xb = half < 0 ? W : std::min(W, W / 2 + half);
				for (int y = y0; y < std::min(H, y0 + block); y++)
				{
					uint32_t* row = d + (size_t)y * W;
					const uint32_t* sr = src[sc].data() + (size_t)y * W;
					if (xa > 0) std::fill(row, row + xa, 0xff000000u);
					if (xb > xa) std::copy(sr + xa, sr + xb, row + xa);
					if (xb < W) std::fill(row + std::max(xa, xb), row + W, 0xff000000u);
				}
			}
		}
		be.invalidate();
		showFrame(disp, be, -1);
	}
	// the circle closing over a still picture to black: slow at first, faster into the point (no lingering at a small
	// circle)
	void close(const std::vector<uint32_t>* pic, double dur)
	{
		const double t0 = nowMs();
		for (;;)
		{
			double p = (nowMs() - t0) / dur;
			if (p >= 1) break;
			frame(pic, full * (float)(1 - p * p));
		}
		frame(pic, 0);
	}
	// black until holdUntil, then the circle opening on a still picture: fast at first, settling; the picture is left on
	// the canvas
	void open(const std::vector<uint32_t>* pic, double holdUntil, double dur)
	{
		for (int sc = 0; sc < 2; sc++) std::fill(be.canvas(sc), be.canvas(sc) + n, 0xff000000u);
		be.invalidate();
		while (nowMs() < holdUntil) showFrame(disp, be, -1);
		const double t2 = nowMs();
		for (;;)
		{
			double p = (nowMs() - t2) / dur;
			if (p >= 1) break;
			float e = (float)p; e = 1 - (1 - e) * (1 - e) * (1 - e);
			frame(pic, full * e);
		}
		for (int sc = 0; sc < 2; sc++) std::copy(pic[sc].begin(), pic[sc].end(), be.canvas(sc));
		be.invalidate();	// the next frame is drawn in full
	}
	// black for a moment, then the circle opening on the menu. The menu as it will be 300 ms on (before the opening
	// ends, so its clock never goes back), opened on as a still picture: a live menu frame (16-20 ms) each refresh made
	// the opening miss refreshes
	void openOn(Menu& ui, double hold, double dur = OPEN)
	{
		const double t1 = nowMs();
		std::vector<uint32_t> menu[2] = { std::vector<uint32_t>(n), std::vector<uint32_t>(n) };
		ui.update(t1 + 300);
		ui.finishWork();
		be.invalidate();
		ui.render();
		for (int sc = 0; sc < 2; sc++) std::copy(be.canvas(sc), be.canvas(sc) + n, menu[sc].begin());
		open(menu, t1 + hold, dur);
	}
};

// the splash hands over to the menu through the iris: closing over the splash's last frame to black, holding, then
// opening on the menu
static void irisToMenu(Display& disp, SoftBackend& be, Menu& ui)
{
	if (!gSplash.played()) return;
	Iris iris(disp, be);
	std::vector<uint32_t> was[2] = { std::vector<uint32_t>(be.pixels(0), be.pixels(0) + iris.n), std::vector<uint32_t>(be.pixels(1), be.pixels(1) + iris.n) };
	// the menu's first frame drawn now, before the circle closes (its first draw takes ~130 ms: the glyphs and boxes
	// made; with the splash's last frame still and on screen that wait doesn't show), the splash's put back
	ui.update(nowMs());
	ui.finishWork();
	be.invalidate();
	ui.render();
	for (int sc = 0; sc < 2; sc++) std::copy(was[sc].begin(), was[sc].end(), be.canvas(sc));
	iris.close(was, Iris::CLOSE);
	iris.openOn(ui, Iris::HOLD);
}

// ---- the first boot: the arrival, the setup faded in, and the Welcome into the menu at its end ----------------
static inline uint32_t mulPx(uint32_t p, uint32_t k)
{
	uint32_t rb = (p & 0x00ff00ffu) * k + 0x00800080u;
	rb = ((rb + ((rb >> 8) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu;
	uint32_t g = (p & 0x0000ff00u) * k + 0x00008000u;
	g = ((g + ((g >> 8) & 0x0000ff00u)) >> 8) & 0x0000ff00u;
	return 0xff000000u | rb | g;
}

// a still picture on both panels faded between levels (0 black .. 4 itself), a level a step, in ms: the stepped fade of
// the arrival's (an old console's palette fade)
static void fadeSteps(Display& disp, SoftBackend& be, const std::vector<uint32_t>* pic, int from, int to, double ms)
{
	const int steps = std::abs(to - from), dir = to > from ? 1 : -1;
	if (!steps) return;
	const size_t n = (size_t)be.width() * be.height();
	const double t0 = nowMs();
	int shown = from;
	for (;;)
	{
		double p = (nowMs() - t0) / ms;
		int lvl = from + dir * std::min(steps, 1 + (int)(p * steps));
		if (lvl != shown)
		{
			shown = lvl;
			uint32_t k = (uint32_t)std::min(255, lvl * 64);
			for (int sc = 0; sc < 2; sc++)
			{
				uint32_t* d = be.canvas(sc);
				const uint32_t* sp = pic[sc].data();
				if (k >= 255) std::copy(sp, sp + n, d);
				else if (k == 0) std::fill(d, d + n, 0xff000000u);
				else for (size_t i = 0; i < n; i++) d[i] = mulPx(sp[i], k);
			}
			showFrame(disp, be, -1);
		}
		else usleep(2000);
		if (p >= 1 && shown == to) break;
	}
}

static void grab(SoftBackend& be, std::vector<uint32_t>* pic)
{
	const size_t n = (size_t)be.width() * be.height();
	for (int sc = 0; sc < 2; sc++) pic[sc].assign(be.pixels(sc), be.pixels(sc) + n);
}

// The first boot's arrival (arrival.h), from the boot animation's last frame to black. A or START skips to the setup;
// a signal (a shutdown, a wake from sleep) ends it too. Its frame times go to the log.
static void playArrival(Display& disp, SoftBackend& be, const Options& o, Input& input, Sound& sound, Settings& sv, int sig,
	const std::function<void()>& frameTick)
{
	Arrival a;
	if (!a.load(o.splash, be.width(), be.height())) { logf("arrival: no pictures in %s", o.splash.c_str()); return; }
	a.setStart(be.pixels(0), be.pixels(1));
	sv.renderCard("Welcome to", "", 174, 26);
	a.setCaption(be.pixels(0));
	a.onCue = [&sound](const std::string& c) { sound.playBase(c == "burst" ? "ready" : "fav"); };
	const double t0 = nowMs();
	const int flips0 = disp.failedFlips, sets0 = disp.failedSets, unsent0 = gUnsent;
	double last = -1, drawSum = 0, drawWorst = 0, gapWorst = 0;
	int frames = 0, moving = 0, missed = 0;
	bool skip = false, interrupted = false;
	std::string held;	// the signals that came meanwhile
	for (;;)
	{
		double t = nowMs() - t0;
		if (t >= Arrival::END) break;
		pollfd fds[40];
		int in[32], ni = input.fds(in, 32), nf = 0;
		fds[nf++] = { sig, POLLIN, 0 };
		for (int i = 0; i < ni; i++) fds[nf++] = { in[i], POLLIN, 0 };
		if (poll(fds, nf, 0) > 0)
		{
			if (fds[0].revents & POLLIN)
			{
				// a shutdown (SIGTERM, SIGINT) ends it; a wake (SIGUSR1: the lid opened, the power button) or a volume key
				// (SIGUSR2) doesn't: the next frame is drawn in full anyway. Each goes back in the pipe for the menu's loop
				char c;
				while (read(sig, &c, 1) == 1)
				{
					held.push_back(c);
					if (c == SIGTERM || c == SIGINT) interrupted = true;
				}
				if (interrupted) break;
				be.invalidate();
			}
			for (int i = 1; i < nf; i++)
				if (fds[i].revents & POLLIN)
					input.read(fds[i].fd, [&](const InputEvent& ev) { if (ev.type == InputEvent::PRESS && (ev.key == Key::A || ev.key == Key::START)) skip = true; });
		}
		if (skip) break;
		if (a.still(t)) { usleep(4000); last = -1; continue; }
		frameTick();	// (the CPU's clock up while it moves, as for the menu's animations)
		double d0 = nowMs();
		a.draw(be.canvas(0), be.canvas(1), t);
		double dd = nowMs() - d0;
		showFrame(disp, be, -1);
		double now = nowMs();
		frames++;
		drawSum += dd; drawWorst = std::max(drawWorst, dd);
		if (t < Arrival::WHITE && last > 0)
		{
			// the moving part: a frame that took more than one and a half refreshes missed one
			double gap = now - last;
			moving++;
			gapWorst = std::max(gapWorst, gap);
			if (gap > 25) missed++;
		}
		last = now;
	}
	if (!held.empty() && write(sigPipe[1], held.data(), held.size()) < 0) {}
	logf("arrival: %s after %.0f ms; %d frames, drawing %.2f ms average, %.2f worst; moving part: %d frames, %d missed a refresh, worst gap %.1f ms; flips refused %d (not shown at all %d), frames not sent (a flip still pending) %d",
		skip ? "skipped" : interrupted ? "interrupted" : "played", nowMs() - t0, frames, frames ? drawSum / frames : 0, drawWorst, moving, missed, gapWorst,
		disp.failedFlips - flips0, disp.failedSets - sets0, gUnsent - unsent0);
	if (skip || interrupted)
	{
		std::vector<uint32_t> pic[2];
		grab(be, pic);
		fadeSteps(disp, be, pic, 4, 0, 240);
	}
}

// the setup's first picture faded in from black (the arrival ends on black; the setup again after a restart starts from
// the boot animation, closed over by the iris first)
static void fadeInSettings(Display& disp, SoftBackend& be, Settings& sv)
{
	be.invalidate();
	sv.update(nowMs());
	sv.render();
	std::vector<uint32_t> pic[2];
	grab(be, pic);
	fadeSteps(disp, be, pic, 0, 4, 400);
	be.invalidate();
}

// the end of the first boot's setup: its last picture fades out, "Welcome" (and the DS's name) fades in and stays a
// moment, then the iris closes over it and opens on the menu, as after the boot animation
static void welcomeToMenu(Display& disp, SoftBackend& be, Menu& ui, Settings& sv, Sound& sound)
{
	std::vector<uint32_t> pic[2], card[2];
	grab(be, pic);
	fadeSteps(disp, be, pic, 4, 0, 320);
	usleep(250000);
	sv.renderCard("Welcome", sv.ownerName(), 196, 30);
	grab(be, card);
	sound.playBase("ready");
	fadeSteps(disp, be, card, 0, 4, 400);
	const double hold = nowMs() + 1400;
	// the menu's first frame drawn meanwhile (as irisToMenu does), the card put back
	ui.update(nowMs());
	ui.finishWork();
	be.invalidate();
	ui.render();
	for (int sc = 0; sc < 2; sc++) std::copy(card[sc].begin(), card[sc].end(), be.canvas(sc));
	while (nowMs() < hold) usleep(5000);
	Iris iris(disp, be);
	iris.close(card, Iris::CLOSE);
	iris.openOn(ui, Iris::HOLD);
}

// The shutdown: the menu (whatever is on the panels) closes through the iris, opens on the boot animation's last
// frame, and the animation plays backwards to black (Splash::drawOutro). ~1.9 s: rcK gives the menu up to 6 s to go.
static void playOutro(Display& disp, SoftBackend& be, const Options& o, const std::string& variant, Sound& sound)
{
	Splash sp;
	if (!sp.load(o.splash, o.banana + "/banana-48.png", variant, be.width(), be.height())) return;
	sp.onCue = [&sound](const std::string& n) { if (n == "eject") sound.playBase("back"); };	// (the outro: the menu's own)
	Iris iris(disp, be);
	std::vector<uint32_t> was[2] = { std::vector<uint32_t>(be.pixels(0), be.pixels(0) + iris.n), std::vector<uint32_t>(be.pixels(1), be.pixels(1) + iris.n) };
	std::vector<uint32_t> first[2] = { std::vector<uint32_t>(iris.n), std::vector<uint32_t>(iris.n) };
	sp.drawOutro(first[0].data(), first[1].data(), 0);
	iris.close(was, 280);
	iris.open(first, nowMs() + Iris::HOLD, 300);
	const double t0 = nowMs();
	for (;;)
	{
		double t = nowMs() - t0;
		sp.drawOutro(be.canvas(0), be.canvas(1), t);
		be.invalidate();
		showFrame(disp, be, -1);
		if (t >= Splash::OUTRO_END) break;
	}
}

// a game ended: the panels come back black (its pictures went with it), and the menu opens through the iris as it
// does after the boot animation
static void irisFromGame(Display& disp, SoftBackend& be, Menu& ui)
{
	Iris iris(disp, be);
	for (int sc = 0; sc < 2; sc++) std::fill(be.canvas(sc), be.canvas(sc) + iris.n, 0xff000000u);
	be.invalidate();
	showFrame(disp, be, -1);
	iris.openOn(ui, 40, Iris::GAME_OPEN);
}

// The CPU's lowest clock raised to the menu's highest (banana-perf ui: schedutil up to 1416 MHz) from a press and while
// frames change the panels, and back 300 ms after the last one. schedutil only ramps up after an animation has started, so its first
// frames were drawn at 408 MHz, three times slower than the refresh allows on the RG DS Plus's 1024x768 panels (a
// scroll showed ~10-15% of its frames late). Starting a game puts it back as well (banana-perf sets the lowest clock).
struct ClockBoost
{
	const char* dir = "/sys/devices/system/cpu/cpufreq/policy0";
	bool on = false;
	double lastFrame = 0;
	std::string low;
	void write(const char* file, const std::string& v) { std::ofstream(std::string(dir) + "/" + file) << v << "\n"; }
	std::string read(const char* file) { std::ifstream f(std::string(dir) + "/" + file); std::string v; f >> v; return v; }
	void frame(double now)
	{
		lastFrame = now;
		if (on) return;
		if (read("scaling_governor") != "schedutil") return;	// a game's profile, or no cpufreq: leave it
		low = read("scaling_min_freq");
		std::string high = read("scaling_max_freq");
		if (low.empty() || high.empty()) return;
		write("scaling_min_freq", high);
		on = true;
	}
	void idle(double now) { if (on && now - lastFrame > 300) release(); }
	void release() { if (on) { write("scaling_min_freq", low); on = false; } }
	int wake(double now) const { return on ? std::max(1, (int)(lastFrame + 301 - now)) : -1; }	// ms until idle() has work
};

// The bottom panel's idle dim, for a RetroArch game running on the top screen (Mode A: its game panel is the bottom
// screen). After bottom_idle_seconds with no touch on the bottom screen (screen 1) and no button, the bottom panel's
// backlight goes down to bottom_dim_percent of its brightness (0: right off) and comes back at the next touch or
// button, in the same event handler, so the panel is lit again before the next frame. The menu and every non-RetroArch
// program keep the bottom screen awake: only runGame() takes ownership, and only when a RetroArch game panel is the
// bottom screen. Only the bottom backlight is written: the game on the top keeps running untouched, and the screen a
// game draws on is never dimmed. The bottom's path comes from bananad (/run/banana/backlight-bottom, from the
// backlight0); while banana-ui manages it, /run/banana/bottom-ui tells bananad's own menu dim (dim_minutes)
// to leave the bottom alone, so the two never fight over it.
struct BottomIdle
{
	std::string path;			// /sys/class/backlight/<bottom>; "" : no bottom panel (QEMU), nothing to do
	std::string data;			// the card's banana/ folder (/data/banana), for the brightness bananad saved
	int max = 0, level = 0;		// its max_brightness and the level to come back to
	double seconds = 0;			// the idle timeout; 0: off
	int percent = 0;			// dimmed to this percent of its brightness; 0: the backlight off
	bool owned = false;			// banana-ui is managing the bottom (the marker is written, the timer armed)
	bool dimmed = false;
	double last = 0;

	static int readInt(const std::string& p)
	{
		std::ifstream f(p);
		int v = 0;
		f >> v;
		return v;
	}
	void write(int v) { std::ofstream f(path + "/brightness"); f << v << "\n"; }
	// the timeout and the dim level from settings.conf, and the bottom's path from bananad (once, at startup)
	void configure(double sec, int pc, const std::string& dataDir)
	{
		data = dataDir;
		seconds = sec;
		percent = pc;
		path.clear(); max = level = 0;
		std::ifstream f("/run/banana/backlight-bottom");
		std::getline(f, path);
		while (!path.empty() && (path.back() == '\n' || path.back() == '\r' || path.back() == ' ')) path.pop_back();
		if (path.rfind("/sys/class/backlight/", 0) != 0) { path.clear(); return; }
		max = readInt(path + "/max_brightness");
		level = readInt(path + "/brightness");
		if (max <= 0) { path.clear(); return; }
	}
	// banana-ui has (or no longer has) the bottom panel to itself: the marker tells bananad, and losing it restores
	void setOwned(bool on, double now)
	{
		if (on && (seconds <= 0 || path.empty())) on = false;
		if (on == owned) return;
		owned = on;
		if (on) { std::ofstream("/run/banana/bottom-ui") << "1\n"; last = now; }
		else { if (dimmed) { write(want()); dimmed = false; } unlink("/run/banana/bottom-ui"); }
	}
	// the level to come back to: the user's brightness as bananad saved it (a brightness key pressed while the bottom
	// was dimmed changed it), else the level read when it dimmed
	int want()
	{
		// banana/backlight is "<top> <bottom>" in thousandths (one number before 0.4.2: both)
		std::ifstream f(data + "/backlight");
		int top = 0, bottom = 0;
		f >> top;
		if (!(f >> bottom)) bottom = top;
		if (bottom >= 50 && bottom <= 1000 && max > 0) return std::max(1, max * bottom / 1000);	// (under 5%: bananad's floor)
		return level;
	}
	// a touch on the panel, an achievement shown on it: the timer restarts, and a dimmed bottom comes back at once
	void activity(double now)
	{
		last = now;
		if (dimmed) { write(want()); dimmed = false; }
	}
	// bananad changed the brightness (F + volume writes every backlight): adopt the level it just set, so the next
	// restore cannot put an older one back
	void adopt(int pct, double now)
	{
		if (max > 0) level = std::max(1, max * std::max(0, std::min(100, pct)) / 100);
		dimmed = false;
		last = now;
	}
	// called from the game panel's loop while a RetroArch game runs (owned); a no-op anywhere else
	void tick(double now)
	{
		if (!owned || dimmed || now - last < seconds * 1000.0) return;
		level = readInt(path + "/brightness");
		// a percent of the brightness it has now, not of the panel's maximum (dimmed to 25% of max, a bottom panel set
		// to 15% got brighter when it "dimmed"); at least 1, so dimmed never reads as off. 0: off
		write(percent <= 0 ? 0 : std::max(1, level * percent / 100));
		dimmed = true;
	}
};

// BANANA_FRAME_STATS=1: a log line for each second the menu presented frames: how many, the gaps between presents in
// refreshes, and the time to draw a frame and to copy it to the panels (for judging the menu's smoothness on a device)
struct FrameStats
{
	bool on = getenv("BANANA_FRAME_STATS") != nullptr;
	double start = 0, last = 0, drawSum = 0, drawMax = 0, copySum = 0, copyMax = 0;
	int frames = 0, draws = 0, gap[4] = {};
	// a press's way to the panels: the kernel's event, the frame it changed drawn (from, to), handed to the panels, and
	// both panels' flips done (the vblank that shows it), one log line a press
	double pressAt = 0, drawFrom = 0, drawTo = 0, presentAt = 0;
	void press(double t)
	{
		if (!on) return;
		if (t <= 0) t = nowMs();
		if (pressAt > 0 && t - pressAt > 1000) pressAt = drawFrom = drawTo = presentAt = 0;	// (one that drew nothing)
		if (pressAt == 0) pressAt = t;
	}
	void draw(double t0, double ms)
	{
		if (!on) return;
		draws++; drawSum += ms; drawMax = std::max(drawMax, ms);
		if (pressAt > 0 && drawFrom == 0) { drawFrom = t0; drawTo = t0 + ms; }
	}
	void flipped(double t)
	{
		if (!on || presentAt == 0) return;
		logf("press: %.1f ms to the panels (read+wait %.1f, draw %.1f, copy+flip wait %.1f)", t - pressAt, drawFrom - pressAt, drawTo - drawFrom, t - drawTo);
		pressAt = drawFrom = drawTo = presentAt = 0;
	}
	void present(double t, double copyMs, bool flipped = true)
	{
		if (!on) return;
		if (drawFrom > 0 && presentAt == 0) { if (flipped) presentAt = t; else pressAt = drawFrom = drawTo = 0; }
		if (last > 0 && t - last < 500) { int g = (int)((t - last) / 16.667 + 0.5); gap[std::min(3, std::max(0, g - 1))]++; }
		if (start == 0) start = t;
		last = t;
		frames++; copySum += copyMs; copyMax = std::max(copyMax, copyMs);
		if (t - start >= 1000)
		{
			logf("frames: %d in %.0f ms, gaps 1:%d 2:%d 3:%d 4+:%d refreshes, draw %.1f/%.1f ms, copy %.1f/%.1f ms (avg/max)",
				frames, t - start, gap[0], gap[1], gap[2], gap[3], draws ? drawSum / draws : 0, drawMax, copySum / frames, copyMax);
			double keep[4] = { pressAt, drawFrom, drawTo, presentAt };
			*this = FrameStats();
			pressAt = keep[0]; drawFrom = keep[1]; drawTo = keep[2]; presentAt = keep[3];
		}
	}
};

int main(int argc, char** argv)
{
	Options o;
	o.assets = envOr("BANANA_ASSETS", o.assets);
	o.systems = envOr("BANANA_SYSTEMS", o.systems);
	o.roms = envOr("BANANA_ROMS", o.roms);
	o.data = envOr("BANANA_DATA", o.data);
	o.top = envOr("BANANA_TOP", o.top);
	o.touch = envOr("BANANA_TOUCH", o.touch);
	// --panels-on: rcS's first step at the boot (in the background): both panels powered up while the boot mounts the
	// card and starts the menu (on the RG DS Plus that power-up is ~1.2 s, on the RG DS ~0.3 s, and the menu waited for
	// it); the menu's own open then finds them lit. Nothing else read or drawn
	if (argc == 2 && !strcmp(argv[1], "--panels-on"))
	{
		Display early;
		early.handOver = true;
		std::string err;
		return early.open(o.top, err) ? 0 : 1;
	}
	for (int i = 1; i < argc; i++)
	{
		std::string a = argv[i];
		auto next = [&]() -> std::string { if (i + 1 >= argc) { logf("%s needs a value", a.c_str()); exit(2); } return argv[++i]; };
		if (a == "--assets") o.assets = next();
		else if (a == "--splash") o.splash = next();
		else if (a == "--banana") o.banana = next();
		else if (a == "--systems") o.systems = next();
		else if (a == "--roms") o.roms = next();
		else if (a == "--data") o.data = next();
		else if (a == "--headless") o.headless = next();
		else if (a == "--script") o.script = next();
		else if (a == "--theme") o.theme = next();
		else if (a == "--brand") o.brand = next();
		else if (a == "--size") { std::string s = next(); if (sscanf(s.c_str(), "%dx%d", &o.w, &o.h) != 2) { logf("bad size"); return 2; } }
		else { logf("unknown option %s", a.c_str()); return 2; }
	}

	rnds::setDecoder(stbDecode);
	rnds::setSizer(stbSize);
	rnds::setZipReader(readZip);	// the icon of a DS ROM kept in a .zip
	// the card's settings.conf made whole (missing keys added, invalid values put back): first boot and after an update
	normalizeSettings(o.data);
	auto settings = readSettings(o.data);
	// the home server's Auto sync and Sync before playing, read from the card at each game: a pairing turns Auto sync on
	// without the settings above being read again
	auto homesync = [&](const char* key) { return getConfValue(o.data + "/settings.conf", key, "off"); };
	if (!o.theme.empty()) settings["theme"] = "file:" + o.theme;	// --theme: the theme being made (headless render)
	// the menu's language (Settings > System > Language): every text laid out goes through its translations; the lines
	// with none stay English and are listed in /run/banana/lang-missing.txt (for the translator's next round)
	const std::string langDir = o.assets + "/../lang";
	if (lang::load(langDir, settings["language"], lang::uiParts()) && lang::active())
	{
		lang::missingLog(envOr("BANANA_LANG_MISSING", "/run/banana/lang-missing.txt"));
		rnds::setTranslator(lang::tr32);
		logf("language: %s (%s), translated by %s", lang::current().name.c_str(), lang::current().code.c_str(), lang::current().by.c_str());
	}
	// the characters Pixelify Sans lacks (CJK) from Fusion Pixel 12px, a pixel font drawn at whole multiples of 12 px;
	// only read for a language that needs it (7 MB). scale: device px per CSS px
	auto cjkFont = [&](float scale)
	{
		if (!lang::active()) return;
		auto f = rnds::Font::load(o.assets + "/fonts/fusion-pixel-12px-proportional-zh_hans.ttf");
		if (f) rnds::setFallbackFont(f, 12, scale);
		else logf("language: no CJK font in %s/fonts", o.assets.c_str());
	};
	// banana/themes on the card, for themes of one's own: the image's README and examples to start from (once)
	if (access((o.data + "/themes").c_str(), F_OK) != 0 && access("/usr/share/banana/themes", F_OK) == 0)
		if (system(("mkdir -p '" + o.data + "/themes' && cp -r /usr/share/banana/themes/. '" + o.data + "/themes/' 2>/dev/null").c_str()) != 0) {}	// (-r: a theme's folder of pictures too)
	// the time zone, for the clock and every game started from here (a POSIX rule, see settings.cpp)
	if (!settings["timezone"].empty()) { setenv("TZ", settings["timezone"].c_str(), 1); tzset(); }
	// the palette (a user theme's colours and accent set on the way) and the accent, before anything is drawn: the
	// splash and the menu in it
	rnds::accentTextMode = rnds::accentTextModeOf(settings["accent_text"]);	// the text on the accent: auto, dark or light
	std::string themeWhy, variant = applyTheme(settings["theme"], settings["accent"], &themeWhy);
	if (!themeWhy.empty()) logf("theme: %s (dark instead)", themeWhy.c_str());
	if (variant == "carts") variant = "dark";
	// beside the logo: the release stage and the version ("0.3.0-dev" -> "Alpha 0.3.0"; /etc/banana/stage names
	// another stage)
	{
		std::string v, stage = "Alpha";
		std::ifstream("/etc/banana/version") >> v;
		std::ifstream sf("/etc/banana/stage"); std::string st; if (std::getline(sf, st) && !st.empty()) stage = st;
		if (!v.empty()) rnds::brandNote = stage + " " + v.substr(0, v.find('-'));
		if (!o.brand.empty()) rnds::brandNote = o.brand;
	}
	Host lib(o.systems, o.roms, o.data, o.assets);
	lib.motion = settings["motion"] != "off";
	lib.dsCartIcons = settings["ds_cart_art"] == "icon";
	lib.twelveHour = settings["clock"] == "12h";
	lib.dateFormat = settings["date_format"];
	lib.appsTile = settings["apps_tile"] != "off";
	rnds::endlessHome = settings["home_endless"] != "off";
	lib.batteryShown = settings["battery"] == "percent" ? "text" : "icon";

	if (!o.headless.empty())
	{
		cjkFont(o.h / 480.0f);
		// (the language names in their own script, as on the device: the setup's Language slide, the Language row)
		if (!lang::active() && lang::available(langDir).size() > 1)
			if (auto f = rnds::Font::load(o.assets + "/fonts/fusion-pixel-12px-proportional-zh_hans.ttf")) rnds::setFallbackFont(f, 12, o.h / 480.0f);
		lib.scan();
		return runHeadless(o, lib, variant, settings["theme"]);
	}

	if (pipe2(sigPipe, O_CLOEXEC | O_NONBLOCK)) return 1;
	struct sigaction sa = {};
	sa.sa_handler = onSignal;
	sigaction(SIGTERM, &sa, nullptr);
	sigaction(SIGINT, &sa, nullptr);
	sigaction(SIGUSR1, &sa, nullptr);	// bananad after a resume: draw everything again
	sigaction(SIGUSR2, &sa, nullptr);	// bananad after a volume or brightness key: the level card (/run/banana/osd)
	signal(SIGPIPE, SIG_IGN);

	Display disp;
	std::string err;
	// the panels' drivers may still be probing when init starts us
	for (int tries = 0; !disp.open(o.top, err); tries++)
	{
		if (tries >= 100) { logf("%s", err.c_str()); return 1; }
		usleep(50000);
	}
	SoftBackend be(disp.width(), disp.height());
	logf("panels %dx%d%s", disp.width(), disp.height(), disp.masterAtOpen ? "" : " (the display's master still held by another program: taken at the first frame)");
	bootMark("banana-ui: panels open");
	// the screen colours (Settings > Look & sound > Screen colours): each screen's own (the one colour table on one)
	auto applyColors = [&](const char* when)
	{
		ScreenColors c = ScreenColors::load(o.data + "/screen-colors.conf");
		std::string e = disp.setColors(c);
		if (!e.empty()) logf("screen colours (%s): %s", when, e.c_str());
		else if (!c.neutral()) logf("screen colours (%s): %s", when, c.corrected(0) && c.corrected(1) ? "both screens corrected (the top through the table)" :
			c.corrected(0) ? "the top screen corrected" : "the bottom screen corrected");
	};
	applyColors("start");
	// the speaker EQ (Settings > Look & sound > Speaker EQ): the profile the speakers' ALSA plugin plays, from
	// settings.conf, before any game starts (/run is empty after a boot)
	if (!speakereq::applySaved(o.data, speakereq::shareDir(o.assets)))
		logf("speaker EQ: %s can't be written", speakereq::livePath().c_str());

	Sound sound(o.assets + "/sounds");
	FrameStats fstat;
	ClockBoost boost;
	sound.enabled = settings["sounds"] != "off"; sound.gain = settings["sounds"] == "quiet" ? 0.4f : 1.0f;
	// (a library's cue is a launch animation's: its sound the last before the game, so the device closes once it has played)
	lib.onCue = [&sound](const std::string& n) { sound.play(n, true); };

	std::shared_ptr<Menu> uiPtr;
	// the theme's menu: Carts (Banana's own), else ROCKNIXDS Pixel's engine in the dark or light palette
	auto makeMenu = [&](const std::string& theme, float sc) -> Menu*
	{
		if (theme == "carts") return new CartMenu(&lib, &be, o.banana + "/fonts", sc);
		std::string layout = themePath(theme);
		if (isLayoutTheme(layout)) { applyTheme(theme, settings["accent"]); return new LayoutMenu(&lib, &be, layout, sc, o.assets + "/fonts", o.banana + "/fonts"); }
		return new RndsMenu(&lib, &be, o.assets, sc, applyTheme(theme, settings["accent"]) == "light" ? "light" : "dark");
	};
	// the ROM folders and the second card's folder, watched before the library is read: bananad's sd2 scan mounts the
	// card beside the boot and names its roms folder in /run/banana/sd2, often while this menu is starting. With the
	// watches installed after the read (they were, after the boot animation) a folder appearing between the two was no
	// change anyone heard: the card's games stayed missing until it was put back in or Settings ran a scan (issue #65's
	// report on 0.5.3.4, a card in at boot). From here on whatever comes or goes is a change, and the games are read
	// again once the copying has been quiet for 2 s.
	RomWatch roms;
	roms.watch(lib.watchDirs());
	// the library and the menu are made on another thread while the boot animation plays
	std::atomic<bool> ready{ false };
	std::thread loader([&]
	{
		double t0 = nowMs();
		cjkFont(disp.height() / 480.0f);	// (here, off the boot animation's thread)
		lib.scan();
		logf("library: %d shelves in %.0f ms", lib.systemCount(), nowMs() - t0);
		// the menu always starts at the row's start: Recently played (the first tile; the first system before
		// anything was played)
		int startSys = 0;
		uiPtr.reset(makeMenu(settings["theme"], disp.height() / 480.0f));
		uiPtr->setHome(startSys);
		// the menu's pictures decoded here too, while the animation plays (on the main thread at the hand-over they
		// stopped the screens for ~200 ms)
		uiPtr->update(nowMs());
		uiPtr->finishWork();
		ready = true;
	});
	playSplash(disp, be, o, variant, settings["splash"] != "off", ready, sound, sigPipe[0]);
	loader.join();
	// in English (no language active) the Language row still names each language in its own script (简体中文) and its
	// help credits the translator: the CJK font read once the menu is up, off the boot's path (7 MB, ~80 ms from the
	// card), so those names aren't boxes
	if (!lang::active() && lang::available(langDir).size() > 1)
	{
		const float sc = disp.height() / 480.0f;
		const std::string path = o.assets + "/fonts/fusion-pixel-12px-proportional-zh_hans.ttf";
		// (the first-time setup's first slide is Language: read before it, not beside it)
		if (Settings::setupNeeded(o.data) || access((o.data + "/setup-step").c_str(), F_OK) == 0)
		{
			if (auto f = rnds::Font::load(path)) rnds::setFallbackFont(f, 12, sc);
		}
		else std::thread([path, sc] { if (auto f = rnds::Font::load(path)) rnds::setFallbackFont(f, 12, sc); }).detach();
	}
	Menu* ui = uiPtr.get();
	ui->setLog([](const std::string& m) { logf("%s", m.c_str()); });
	Worker worker;
	worker.start(uiPtr);
	// the first boot after the installation: the setup (Wi-Fi, the time zone, the accounts) before anything else; or a
	// setup a restart cut off (a language picked on its first slide, a power cut, the setup again from Settings)
	// (an update from 0.4.x too: its setup-done is the old setup's, and 0.5.0's runs once, from what the card has)
	bool firstSetup = Settings::setupNeeded(o.data);
	bool stepBoot = true;
	const std::string setupAt = Settings::setupStep(o.data, &stepBoot);
	const bool setupNow = firstSetup || !setupAt.empty();

	Input input;
	input.open(o.touch, disp.width(), disp.height());
	float scale = disp.height() / 480.0f;
	Settings settingsView(&be, o.assets, o.data, scale, variant);
	settingsView.thumbArgs = "--assets " + shellQuote(o.assets) + " --splash " + shellQuote(o.splash) + " --banana " + shellQuote(o.banana) +
		" --systems " + shellQuote(o.systems) + " --roms " + shellQuote(o.roms);	// (the theme gallery's pictures)
	settingsView.setSystems(shelfSystems(lib), gameSystems(lib));
	settingsView.setColors = [&](const ScreenColors& c) { std::string e = disp.setColors(c); if (!e.empty()) logf("screen colours: %s", e.c_str()); return e; };
	settingsView.setFontDir(o.banana + "/fonts");
	settingsView.setLibraryPaths(o.systems, o.roms);
	settingsView.log = [](const std::string& m) { logf("%s", m.c_str()); };
	settingsView.wakeHost = [&] { uint64_t one = 1; if (write(worker.wakeFd, &one, 8) < 0) {} };	// (a Files job finished)
	unlink("/run/banana/files.pid");	// (a job of a menu that went away mid-way holds no sleep)
	settingsView.searchCount = [&](const std::string& q) { return lib.countMatches(q); };
	settingsView.allGames = [&]() { return lib.allGames(); };
	settingsView.artCount = [&] { return artCount(lib); };
	settingsView.setVariant(settings["theme"]);	// (Carts: Inter)
	if (setupNow)
	{
		// the very first start (no step reached yet): the arrival after the boot animation; else the animation's last
		// frame closed over by the iris. Then the setup fades in from black
		if (firstSetup && setupAt.empty() && gSplash.played()) playArrival(disp, be, o, input, sound, settingsView, sigPipe[0], [&] { boost.frame(nowMs()); });
		else if (gSplash.played())
		{
			Iris iris(disp, be);
			std::vector<uint32_t> was[2];
			grab(be, was);
			iris.close(was, Iris::CLOSE);
		}
		settingsView.setup(firstSetup || stepBoot, setupAt);
		fadeInSettings(disp, be, settingsView);
		logf("first-time setup (%s%s)", firstSetup ? "first boot" : "again", setupAt.empty() ? "" : (", back on " + setupAt).c_str());
	}
	else irisToMenu(disp, be, *ui);
	bootMark("banana-ui: the menu");
	// the boot guard's confirmation (#90): a system on trial stays once this file is here, and a boot that never gets
	// here is the one that goes back.
	if (FILE* f = fopen("/run/banana/boot-ok", "w")) fclose(f);
	recordEvent("menu", "up");

	// the bottom panel's idle dim (settings.conf's bottom_idle_seconds / bottom_dim_percent): the bottom backlight's
	// path comes from bananad. It runs only for a RetroArch game whose panel is the bottom screen (Mode A): the menu
	// and every other program keep the bottom screen awake, so ownership is never taken here, only by runGame().
	BottomIdle bottomIdle;
	auto bottomReload = [&]()
	{
		auto cv = [&](const char* k, const char* d) { return getConfValue(o.data + "/settings.conf", k, getConfValue("/etc/banana/settings.conf", k, d)); };
		bottomIdle.setOwned(false, nowMs());	// the menu never dims the bottom screen
		// Settings > Other systems > Second screen > Game panel when idle: stays on (no timer), dims (to bottom_dim_percent, 25 unless
		// set), or turns off (the backlight at 0); a mode-less card from before the row: a dim percent of 0 is off
		std::string mode = cv("bottom_idle_mode", "");
		int pc = atoi(cv("bottom_dim_percent", "25").c_str());
		if (mode.empty()) mode = pc > 0 ? "dim" : "off";
		double sec = mode == "on" ? 0 : atof(cv("bottom_idle_seconds", "30").c_str());
		bottomIdle.configure(sec, mode == "off" ? 0 : (pc > 0 ? pc : 25), o.data);
	};
	bottomReload();

	Repeat rep;
	bool dirty = true, quit = false, drawn = false;	// drawn: a frame on the canvas waiting for the flips
	double dispRetryAt = 0;	// the panels after a game: opened again until they come back
	bool shuttingDown = false;	// SIGTERM: rcK (a shutdown or a restart), so the shutdown animation plays
	double gameEnded = -1e9;
	double quietUntil = 0;	// no frame before this: the last one flipped nothing (see present below)
	int lastMinute = -1;
	pkmn::Companion companion;	// the game panel's Pokémon companion (pokemon.h), for the game running
	std::string gameRomPath;	// the running game's file (the game panel's save states)
	std::string gameSysId;		// its system (the game panel's achievements list)
	CompLink compLink;	// the emulator's memory export (complink.h), when the emulator attaches to it (BananaFront, BananaDS)
	nds::Overlay ndsOverlay;	// the DS companion's picture for BananaDS's bottom screen (nds/overlay.h)
	gcomp::Engine gameComp;		// or its game companion (gamecomp.h), for another GBA game with a definition
	if (settingsView.bshareReceiving()) Settings::bshareServe(true);	// (Bshare's Receive on: seen from the start)
	LowBattery low;
	BshareNotice bsNotice;
	FetchNotice fetchNotice;
	fetchNotice.check(o.data, nowMs());	// (the jobs finished before the menu started: not news)
	EventNotice events;		// Wi-Fi, Bluetooth headphones, the flight recorder
	int gameNoticeScreen = -1;	// a RetroArch game's panel (gamePanel): the notifications there meanwhile
	// the notification showing, if any (the battery's first)
	auto drawNotice = [&](double t)
	{
		if (low.showing(t)) settingsView.notice(low.title, low.body, low.percent);
		else if (bsNotice.showing(t)) settingsView.banner(bsNotice.title, bsNotice.body, bsNotice.sign, bsNotice.accent);
		else if (fetchNotice.showing(t)) settingsView.banner(fetchNotice.title, fetchNotice.body, fetchNotice.sign, fetchNotice.accent);
		else if (events.showing(t)) settingsView.banner(events.title, events.body, events.sign, events.accent);
		else return false;
		return true;
	};
	auto noticeTitle = [&](double t) -> std::string
	{
		return low.showing(t) ? low.title : bsNotice.showing(t) ? bsNotice.title : fetchNotice.showing(t) ? fetchNotice.title
			: events.showing(t) ? events.title : "";
	};
	GameEndNotice gameEnd;				// the sync after a game: what it did
	bool fetchDone = false;				// /run/banana/fetch.finished written: a Files job finished
	// a job of Files' the last menu paused for a game and never let go on (it went away during the game): on again, or
	// it would hold the sleep (bananad) and the queue until a reboot
	nas::pauseRunner(fetch::Paths::fromEnv(o.data), false);
	bool batteryDue = true;
	// (the ROM folders were watched before the library's first read, above: a card that came in after that read is a
	// change this loop hears. If the card named its folder between the read and the watches after all, read again —
	// the first read had no games from it, and no change would come for a folder written before a watch existed.)
	if (lib.sd2RootAppeared())
	{
		logf("the second card came in while the library was read: the games again in 2 s");
		roms.changed.insert("/run/banana/sd2");	// (as the change would have said: the card's folders are new to it)
		roms.due = nowMs() + 2000;
	}
	// the systems' "changed" commands once at the start, now that the folders are watched: what was copied while the
	// menu wasn't running, and the second card when it was mounted before this (one mounted after is a change)
	roms.run(lib.changedCommands(), "the menu started");
	// the volume and brightness keys' level card, 1.5 s from the last key (bananad changes the level and says so)
	std::string osdLabel;
	int osdPercent = 0;
	double osdUntil = 0;
	// the games being read again (QA: after an update the game list was empty for a while, then everything came, and
	// nothing said the menu was at work): a pop-up while the second SD card is being mounted (sd2 marks it) and while
	// a change on the card waits for the list to be read again (2 s after the copying went quiet; on the home screen)
	auto looking = [&]() -> int
	{
		if (settingsView.isOpen()) return 0;
		if (access("/run/banana/sd2/busy", F_OK) == 0) return 2;
		// only where the list is read again (the home screen): in a game list it waited there until B, after every
		// game quit back to the list (owner, beta.7)
		return roms.due > 0 && ui->view() == rnds::UI::HOME ? 1 : 0;
	};
	gamesync::Wait gate;	// the sync before a game
	int gateGame = -1;
	gate.wifi = [] { return gamesync::readWifi("/run/banana"); };
	gate.log = [](const std::string& s) { logf("%s", s.c_str()); };
	be.overlay = [&](int screen)
	{
		if (screen == gameNoticeScreen) { drawNotice(nowMs()); return; }
		if (screen != 0) return;
		double t = nowMs();
		// the flight recorder recording (bananad's /run/banana/recording): a small red dot in the top corner
		if (access("/run/banana/recording", F_OK) == 0)
			be.fill(std::round(disp.width() - 16 * scale), std::round(6 * scale), std::round(6 * scale), std::round(6 * scale), rnds::Color::hex(0xff3b30));
		if (!settingsView.isOpen()) drawTimeLeft(lib, *ui, settingsView);	// (under the notices)
		if (drawNotice(t)) {}
		std::string gl1, gl2;
		if (gate.text(gl1, gl2)) settingsView.popup(gl1, gl2);
		else if (low.showing(t)) settingsView.notice(low.title, low.body, low.percent);
		else if (bsNotice.showing(t)) settingsView.banner(bsNotice.title, bsNotice.body, bsNotice.sign, bsNotice.accent);
		else if (fetchNotice.showing(t)) settingsView.banner(fetchNotice.title, fetchNotice.body, fetchNotice.sign, fetchNotice.accent);
		else if (gameEnd.showing(t)) settingsView.banner(gameEnd.title, gameEnd.body, gameEnd.sign, gameEnd.accent);
		else if (osdUntil > t) settingsView.level(osdLabel, osdPercent);
		else if (int k = looking())
			settingsView.popup(k == 2 ? "Reading the second SD card" : "Looking for games",
				k == 2 ? "Its games join the list in a moment" : ui->view() == rnds::UI::HOME ? "The game list is updated in a moment"
				: "The list is updated on the home screen");
		else settingsView.drawToast(t);	// (only while Settings is open: the account check's result)
	};

	// what a change on the settings screen means for the menu (called with uiLock held)
	auto applySettings = [&](Settings::Result r)
	{
		switch (r)
		{
		case Settings::LAUNCH:
			// Other systems > Open RetroArch: its entry on the Apps shelf, started as a game (the main loop: runGame)
			sound.play("select");
			if (!launchPath(lib, settingsView.launchPath)) logf("launch: %s isn't in the library", settingsView.launchPath.c_str());
			break;
		case Settings::MOVED: sound.play("scroll"); break;
		case Settings::LANGUAGE:
			// every text cached in the menus is in the old language: banana-ui starts again (init runs it anew)
			logf("language changed to %s: starting again", getConfValue(o.data + "/settings.conf", "language", "en").c_str());
			sound.play("select");
			quit = true;
			break;
		case Settings::CHANGED:
		{
			settings = readSettings(o.data);
			lib.motion = settings["motion"] != "off";
			lib.dsCartIcons = settings["ds_cart_art"] == "icon";
			lib.twelveHour = settings["clock"] == "12h";
			lib.dateFormat = settings["date_format"];
			rnds::endlessHome = settings["home_endless"] != "off";
			lib.batteryShown = settings["battery"] == "percent" ? "text" : "icon";
			sound.enabled = settings["sounds"] != "off"; sound.gain = settings["sounds"] == "quiet" ? 0.4f : 1.0f;
			bottomReload();	// the idle dim's timeout or level may have changed
			ui->dataChanged();
			sound.play("select");
			break;
		}
		case Settings::THEME:
		{
			// the menu again in the other palette, on the system it was showing
			settings = readSettings(o.data);
			rnds::accentTextMode = rnds::accentTextModeOf(settings["accent_text"]);
			lib.motion = settings["motion"] != "off";	// (Reset theme options: these too)
			lib.dsCartIcons = settings["ds_cart_art"] == "icon";
			variant = applyTheme(settings["theme"], settings["accent"]);
			if (variant == "carts") variant = "dark";
			int sys = ui->systemIndex();
			uiPtr.reset(makeMenu(settings["theme"], scale));
			ui = uiPtr.get();
			ui->setLog([](const std::string& m) { logf("%s", m.c_str()); });
			worker.attach(uiPtr);
			ui->setHome(sys);
			sound.reload(o.assets + "/sounds");	// the new theme's sounds (a theme's own are only for that theme)
			sound.play("select");
			break;
		}
		case Settings::CLOSED: sound.play("back"); recordEvent("settings", "closed"); break;
		case Settings::TITLES:
		{
			// a game's own name or sort title typed on its page: the library again, the cursor on the same game
			int sys = ui->systemIndex(), g = ui->gameIndex();
			std::string path = g >= 0 && g < lib.gameCount() ? lib.gameAt(g).path : "";
			lib.setGameTitles(settingsView.gameKey, settingsView.gameName, settingsView.gameSort);
			ui->dataChanged();
			for (int i = 0; i < lib.gameCount(); i++) if (lib.gameAt(i).path == path) { ui->setLibrary(sys, i); break; }
			logf("titles %s: \"%s\" / \"%s\"", settingsView.gameKey.c_str(), settingsView.gameName.c_str(), settingsView.gameSort.c_str());
			sound.play("select");
			break;
		}
		case Settings::ACTED: sound.play("select"); break;	// (Files: a copy, a rename... no setting changed)
		case Settings::SEARCH:
		{
			// the Search collection first on the shelf, opened on its first game (an empty text takes it away)
			lib.setSearch(settingsView.searchText);
			ui->dataChanged();
			int s = lib.searchShelf();
			if (s >= 0) { lib.openLibrary(s); ui->setLibrary(s, 0); }
			else ui->setHome(0);
			logf("search \"%s\": %d games", settingsView.searchText.c_str(), s >= 0 ? (int)lib.shelf(s).games.size() : -1);
			sound.play("select");
			break;
		}
		case Settings::SHELVES: settings = readSettings(o.data); lib.appsTile = settings["apps_tile"] != "off"; afterShelves(lib, *ui); roms.watch(lib.watchDirs()); break;
		case Settings::DELETED:
		{
			afterDelete(lib, *ui, settingsView.deletedFiles);
			roms.watch(lib.watchDirs());
			sound.play("select");
			break;
		}
		case Settings::REBOOT: logf("restarting"); recordEvent("menu", "restart (Settings)"); kill(1, SIGTERM); break;		// busybox init: SIGTERM reboots
		case Settings::POWEROFF: logf("shutting down"); recordEvent("menu", "shut down (Settings)"); kill(1, SIGUSR2); break;	// and SIGUSR2 powers off
		default: break;
		}
		dirty = true;
	};

	ResumeLater resumeLater;	// (Power off after sleeping's game on the second card: resumeAfterPoweroff)
	std::function<void(const InputEvent&)> handleAgain;	// (handle, for a tapped button the menu hands back)
	auto handle = [&](const InputEvent& ev)
	{
		// (the bottom screen's idle dim is a game-panel thing only, so its touch handling is in gamePanel's own sink)
		// the back button: B in the menu and on every page (Settings, Files, Bshare...), in every theme
		if (ev.key == Key::OTHER && ev.code == BTN_Z && (ev.type == InputEvent::PRESS || ev.type == InputEvent::RELEASE) && handleAgain)
		{
			InputEvent b = ev;
			b.key = Key::B;
			handleAgain(b);
			return;
		}
		if (ev.key == Key::OTHER) return;	// (L3, R3: the game panel's Companion buttons; nothing in the menu)
		if (ev.type == InputEvent::PRESS || ev.type == InputEvent::TOUCH_DOWN) { boost.frame(nowMs()); fstat.press(ev.t); }	// what it starts drawn fast
		if (ev.type == InputEvent::PRESS || ev.type == InputEvent::TOUCH_DOWN)
		{
			double t = nowMs();
			bool lowWas = low.hide(t), bsWas = bsNotice.hide(t), fetchWas = fetchNotice.hide(t), eventWas = events.hide(t);	// (all hidden, whichever showed)
			if (lowWas || bsWas || fetchWas || eventWas) dirty = true;
		}
		// the sync before a game: the menu is waiting, not listening. B plays now, a press ends a notice, and a question
		// takes A, X and B
		if (gate.active() && (ev.type == InputEvent::PRESS || ev.type == InputEvent::TOUCH_DOWN))
		{
			gate.press(ev.type != InputEvent::PRESS ? 0 : ev.key == Key::B ? 'b' : ev.key == Key::A ? 'a' : ev.key == Key::X ? 'x' : 0);
			return;
		}
		if ((ev.type == InputEvent::PRESS || ev.type == InputEvent::TOUCH_DOWN) && resumeLater.until > 0)
		{
			logf("resume after power-off: a press, %s not waited for any more", resumeLater.rom.c_str());
			resumeLater.until = 0;
		}
		if (settingsView.isOpen())
		{
			std::lock_guard<std::mutex> l(worker.uiLock);
			if (ev.type == InputEvent::TOUCH_DOWN && ev.screen == 1) settingsView.touch(ev.x, ev.y, true);
			else if (ev.type == InputEvent::TOUCH_UP && ev.screen == 1) applySettings(settingsView.touch(ev.x, ev.y, false));
			else if (ev.type == InputEvent::RELEASE) { if (rep.key == ev.key) rep.key = Key::NONE; }
			else if (ev.type == InputEvent::PRESS)
			{
				applySettings(settingsView.press(ev.key));
				if (ev.key == Key::UP || ev.key == Key::DOWN || ev.key == Key::LEFT || ev.key == Key::RIGHT)
				{
					rep.key = ev.key; rep.since = rep.last = nowMs();
				}
			}
			return;
		}
		if (ev.type == InputEvent::PRESS && ev.key == Key::X)
		{
			// X on a game in the library: its own page (Settings' game page): a DS game's emulator and shader, and any
			// game's name and sort title. (Not with Parental controls on: it deletes and renames)
			std::lock_guard<std::mutex> l(worker.uiLock);
			if (lib.parentalOn()) { rep.key = Key::NONE; return; }
			if (lib.currentShelf() < lib.systemCount() && lib.shelf(lib.currentShelf()).apps) { rep.key = Key::NONE; return; }	// (an app: no game page)
			int g = ui->gameIndex();
			if (ui->view() == rnds::UI::LIBRARY && g >= 0 && g < lib.gameCount())
			{
				const std::string& path = lib.gameAt(g).path;
				std::string key = lib.gameKey(g);
				auto t = lib.gameTitles(key);
				ui->touchCancel();
				settingsView.setVariant(settings["theme"]);
				settingsView.openGame(lib.gameAt(g).title, path.substr(path.rfind('/') + 1), lib.systemOf(g).id == "nds", key, t.name, t.sort, path, lib.gameAt(g).scraped,
					lib.systemOf(g).id, lib.systemOf(g).folder);
				rep.key = Key::NONE;
				sound.play("select");
				dirty = true;
				return;
			}
		}
		if (ev.type == InputEvent::PRESS && ev.key == Key::SELECT)
		{
			// SELECT: the keyboard, to search the games
			std::lock_guard<std::mutex> l(worker.uiLock);
			if (ui->view() == rnds::UI::LAUNCH) return;
			ui->touchCancel();
			settingsView.setVariant(settings["theme"]);
			settingsView.openSearch(lib.searchQuery());
			rep.key = Key::NONE;
			sound.play("select");
			dirty = true;
			return;
		}
		if (ev.type == InputEvent::PRESS && ev.key == Key::START)
		{
			std::lock_guard<std::mutex> l(worker.uiLock);
			if (ui->view() == rnds::UI::LAUNCH) return;
			ui->touchCancel();
			settingsView.setVariant(settings["theme"]);
			// (Parental controls on: the PIN's keypad first)
			if (lib.parentalOn()) settingsView.openLocked(); else settingsView.open();
			recordEvent("settings", "open");
			rep.key = Key::NONE;
			sound.play("select");
			dirty = true;
			return;
		}
		if (ev.type == InputEvent::TOUCH_DOWN || ev.type == InputEvent::TOUCH_MOVE || ev.type == InputEvent::TOUCH_UP)
		{
			std::string k;
			{
				std::lock_guard<std::mutex> l(worker.uiLock);
				auto before = ui->view();
				int sysBefore = ui->systemIndex(), gameBefore = ui->gameIndex();
				if (ev.type == InputEvent::TOUCH_MOVE) dirty |= ui->touchMove(ev.screen, ev.x, ev.y);
				else dirty |= ui->touch(ev.screen, ev.x, ev.y, ev.type == InputEvent::TOUCH_DOWN);
				if (ev.type == InputEvent::TOUCH_UP) k = ui->takeTapKey();
				const char* s = touchSound(before, sysBefore, gameBefore, ui->view(), ui->systemIndex(), ui->gameIndex());
				if (openGroup(lib, *ui)) dirty = true;
				// (a tap on one of the menu's own pages' tiles, Files: its page opens with no cartridge going in, as A's select)
				int at = ui->systemIndex();
				if (s && before == rnds::UI::HOME && ui->view() == rnds::UI::LAUNCH && at >= 0 && at < lib.systemCount() && !internalPage(lib.shelf(at).def).empty()) s = "select";
				if (s) sound.play(s);
			}
			// a layout theme's X, START or SELECT button tapped: as if pressed
			Key key = k == "x" ? Key::X : k == "start" ? Key::START : k == "select" ? Key::SELECT : Key::NONE;
			if (key != Key::NONE && handleAgain) { InputEvent p; p.type = InputEvent::PRESS; p.key = key; p.t = ev.t; handleAgain(p); }
			return;
		}
		if (ev.type == InputEvent::RELEASE) { if (rep.key == ev.key) rep.key = Key::NONE; return; }
		if (ev.type == InputEvent::PRESS && ev.key == Key::A)
		{
			// A on an app in the Apps tile's list: straight in, no game's ready screen (the main loop opens its page, or
			// starts it)
			std::lock_guard<std::mutex> l(worker.uiLock);
			int g = ui->gameIndex();
			if (ui->view() == rnds::UI::LIBRARY && lib.currentShelf() < lib.systemCount() && lib.shelf(lib.currentShelf()).apps && g >= 0 && g < lib.gameCount())
			{
				ui->touchCancel();
				lib.launch(g);
				rep.key = Key::NONE;
				sound.play("select");
				dirty = true;
				return;
			}
		}
		if (ev.type == InputEvent::PRESS && (ev.key == Key::A || ev.key == Key::X))
		{
			// A or X on an internal page's tile (Files): its page
			std::lock_guard<std::mutex> l(worker.uiLock);
			int s = ui->systemIndex();
			if (ui->view() == rnds::UI::HOME && s >= 0 && s < lib.systemCount() && !internalPage(lib.shelf(s).def).empty())
			{
				ui->touchCancel();
				settingsView.setVariant(settings["theme"]);
				if (openPage(settingsView, internalPage(lib.shelf(s).def)))
				{
					rep.key = Key::NONE;
					sound.play("select");
					dirty = true;
					return;
				}
			}
		}
		// L2 and R2: a theme's own when it maps them ("l2", "r2": Plaza turns the page); otherwise L and R
		if (ev.type == InputEvent::PRESS && (ev.code == BTN_TL2 || ev.code == BTN_TR2))
		{
			std::lock_guard<std::mutex> l(worker.uiLock);
			ui->update(nowMs());
			bool used = false;
			if (ui->pressNamed(ev.code == BTN_TL2 ? "l2" : "r2", &used))
			{
				rep.key = Key::NONE;
				if (used) { dirty = true; sound.play("scroll"); }
				return;
			}
		}
		rnds::UI::Button b;
		if (!uiButton(ev.key, b)) return;
		double now = nowMs();
		std::lock_guard<std::mutex> l(worker.uiLock);
		ui->update(now);
		auto before = ui->view();
		if (b == rnds::UI::B && closeGroup(lib, *ui))
		{
			dirty = true;
			sound.play("back");
			return;
		}
		if (ui->press(b))
		{
			dirty = true;
			if (const char* s = soundOf(ev.key, before, ui->view())) sound.play(s);
		}
		if (openGroup(lib, *ui)) dirty = true;
		if (fstat.on) logf("press %d: view %d sys %d game %d", (int)ev.key, (int)ui->view(), ui->systemIndex(), ui->gameIndex());
		if (ev.key == Key::LEFT || ev.key == Key::RIGHT || ev.key == Key::UP || ev.key == Key::DOWN || ev.key == Key::L || ev.key == Key::R)
		{
			rep.key = ev.key; rep.since = rep.last = now;
		}
	};
	handleAgain = handle;


	// the game panel's loop while a RetroArch game runs on the other panel: its achievements and tiles drawn when they
	// change, touch on the panel's screen (when the panel is there and that screen has a touchscreen: the RG DS's top one
	// too, with the game on the bottom) turned into RetroArch's commands through the pipe
	// on its stdin (stdin_cmd_enable), until the game ends
	// (outFd: RetroArch's stdout, for the Pokémon companion's replies; -1 without one)
	// the game panel's on-screen keyboard (a computer's game): a virtual keyboard of its own, made before the game
	// starts so the emulator sees it as a keyboard plugged in, gone when the game ends (vkbd.h)
	VirtualKeyboard vkbd;
	bool keysOn = false;
	// a PSP game's panel (PPSSPP, run-psp): the tiles press keys on that keyboard, which run-psp binds to PPSSPP's
	// hotkeys (controls.ini: Save State F2, Load State F4, Pause Escape, Fast-forward F9 while held, Exit App F10)
	bool pspGame = false, pspFast = false;
	auto gamePanel = [&](pid_t pid, int& status, int gameScreen, int cmdFd, int outFd, const std::string& title, const std::string& sysName)
	{
		const int panelScreen = 1 - gameScreen;
		// the GBA Pokémon companion's pages (gba/panel.h, their data gba/host.h): every game the companion opens
		std::unique_ptr<gba::Host> gbaHost;
		if (outFd >= 0 && companion.active())
		{
			mkdir((o.data + "/cache").c_str(), 0755);
			mkdir((o.data + "/cache/gba-companion").c_str(), 0755);
			gbaHost = std::make_unique<gba::Host>(companion, o.data + "/cache/gba-companion",
				getConfValue(o.data + "/settings.conf", "gba_challenge", "off") == "on");	// (its own row: Second screen)
		}
		{
			std::lock_guard<std::mutex> l(worker.uiLock);
			settingsView.companion = outFd >= 0 && companion.active() ? &companion : nullptr;
			settingsView.gameComp = outFd >= 0 && gameComp.active() ? &gameComp : nullptr;
			settingsView.link = compLink.open() ? &compLink : nullptr;	// (the emulator's RA block, once it attaches)
			settingsView.gameRom(gameRomPath);
			settingsView.gameSystem(gameSysId);
			settingsView.gameKeyboard(keysOn ? &vkbd : nullptr);
			settingsView.gamePpsspp(pspGame);
			settingsView.gameOpen(title, sysName, panelScreen, input.hasTouch(panelScreen));
			settingsView.gbaAttach(gbaHost.get());
		}
		gameNoticeScreen = panelScreen;	// (the notifications on the panel meanwhile)
		be.invalidate();
		bool want = true;
		pspFast = false;
		// a tile's command: RetroArch's (its stdin), or PPSSPP's hotkey on the panel's keyboard
		auto command = [&](Settings::GameAction a, const char* via)
		{
			if (pspGame)
			{
				const char* what = a == Settings::G_SAVE ? "save state" : a == Settings::G_LOAD ? "load state" : a == Settings::G_MENU ? "menu" :
					a == Settings::G_FFWD ? (pspFast ? "fast-forward off" : "fast-forward on") : a == Settings::G_QUIT ? "quit" : nullptr;
				if (!what) return;
				logf("game panel: PPSSPP %s%s", what, via);
				if (a == Settings::G_FFWD) { pspFast = !pspFast; vkbd.hold(KEY_F9, pspFast); return; }
				vkbd.tap(a == Settings::G_SAVE ? KEY_F2 : a == Settings::G_LOAD ? KEY_F4 : a == Settings::G_MENU ? KEY_ESC : KEY_F10);
				return;
			}
			char slotCmd[32];
			snprintf(slotCmd, sizeof slotCmd, "LOAD_STATE_SLOT %d\n", settingsView.gameSlot());
			const char* c = a == Settings::G_LOADSLOT ? slotCmd : a == Settings::G_SAVE ? "SAVE_STATE\n" : a == Settings::G_LOAD ? "LOAD_STATE\n" :
				a == Settings::G_MENU ? "MENU_TOGGLE\n" : a == Settings::G_FFWD ? "FAST_FORWARD\n" : a == Settings::G_QUIT ? "QUIT\n" : nullptr;
			if (!c) return;
			logf("game panel: %.*s%s", (int)strlen(c) - 1, c, via);
			if (!pipeWrite(cmdFd, c, strlen(c))) logf("game panel: the command pipe is full or closed: %.*s", (int)strlen(c) - 1, c);
		};
		// the game's end wakes the loop at once (a pidfd is readable then): the 100 ms poll alone kept the menu up to that
		// much longer before it saw it
		const int pidFd = (int)syscall(SYS_pidfd_open, pid, 0);
		bool linkSeen = false, pipeWarned = false;
		const int offAt = shutdownPercent(o.data);	// (the low-battery notice's: read once a game, not every 100 ms)
		for (;;)
		{
			pid_t w = waitpid(pid, &status, WNOHANG);
			if (w == pid || (w < 0 && errno != EINTR)) break;
			double t = nowMs();
			bottomIdle.tick(t);	// the bottom game panel dims on its own idle timer too (the game is on the other)
			if (outFd >= 0)
			{
				// the companion's reads of the game's memory, on RetroArch's stdin beside the tiles' commands
				std::string r = companion.active() ? companion.requests(t) : gameComp.requests(t);
				// through the emulator's memory export when it attached to it (BananaFront), else RetroArch's stdin
				if (!r.empty() && !compLink.send(r) && !pipeWrite(cmdFd, r.data(), r.size()) && !pipeWarned) { logf("companion: the command pipe is full or closed"); pipeWarned = true; }
			}
			if (compLink.attached() != linkSeen)	// (once a game: the log says which way the companion reads)
			{
				linkSeen = !linkSeen;
				if (linkSeen) logf("companion: the emulator attached to its memory export (shared memory)");
			}
			if (compLink.waiting())
			{
				std::string rep = compLink.receive();
				if (!rep.empty())
				{
					if (companion.active()) companion.feed(rep.data(), rep.size());
					else
					{
						std::lock_guard<std::mutex> l(worker.uiLock);
						gameComp.feed(rep.data(), rep.size());
					}
				}
			}
			{
				// the notifications meanwhile: on the panel, lit
				bool was = !noticeTitle(t).empty(), came = false;
				if (low.check(lib.power(), offAt, t) && low.showing(t)) came = true;
				if (bsNotice.check(t)) came = true;
				if (events.check(t)) came = true;
				std::string nt = noticeTitle(t);
				if (came && !nt.empty())
				{
					bottomIdle.activity(t);
					logf("notice in a game: %s", nt.c_str());
					recordEvent("notice", "%s", nt.c_str());
				}
				if (came || was != !nt.empty()) want = true;
			}
			{
				std::lock_guard<std::mutex> l(worker.uiLock);
				if (settingsView.gameUpdate(t)) want = true;
				if (settingsView.gameWake()) bottomIdle.activity(t);	// an achievement on the panel: shown lit
				if (want && !disp.flipPending())
				{
					settingsView.gameRender();
					const uint32_t* scr[2] = { be.pixels(0), be.pixels(1) };
					Damage dmg[2] = { be.takeDamage(0), be.takeDamage(1) };
					disp.present(scr, dmg);
					want = false;
				}
			}
			// for testing over SSH (as /run/banana/launch): "x y" in /run/banana/panel-tap, a tap on the game panel at
			// that place of a 640x480 panel (the companion's tabs and pages, with no hands on the handheld)
			if (access("/run/banana/panel-tap", F_OK) == 0)
			{
				// ("tab N": the game companion's page N, 0-6, 7 the Game tab)
				float tx = -1, ty = -1;
				std::string w;
				{ std::ifstream f("/run/banana/panel-tap"); f >> w; if (w == "tab") f >> tx; else { tx = (float)atof(w.c_str()); f >> ty; } }
				unlink("/run/banana/panel-tap");
				float k = disp.height() / 480.0f;
				std::lock_guard<std::mutex> l(worker.uiLock);
				if (w == "tab") settingsView.gcShow((int)tx);
				else if (tx >= 0 && ty >= 0)
				{
					settingsView.gameTouch(tx * k, ty * k, true);
					// (the tap's command goes to the emulator as a finger's would: a slot loaded from the States view...)
					Settings::GameAction a = settingsView.gameTouch(tx * k, ty * k, false);
					command(a, " (panel-tap)");
				}
				want = true;
				logf("panel tap %s %.0f %.0f", w.c_str(), tx, ty);
			}
			pollfd fds[40];
			int in[32], ni = input.fds(in, 32), nf = 0;
			int outAt = -1, pidAt = -1;
			fds[nf++] = { disp.pollFd(), POLLIN, 0 };
			for (int i = 0; i < ni; i++) fds[nf++] = { in[i], POLLIN, 0 };
			if (outFd >= 0) { outAt = nf; fds[nf++] = { outFd, POLLIN, 0 }; }
			if (pidFd >= 0) { pidAt = nf; fds[nf++] = { pidFd, POLLIN, 0 }; }
			if (poll(fds, nf, compLink.waiting() ? 10 : 100) <= 0) continue;	// (an export's answer is looked for, not signalled)
			if (pidAt >= 0 && (fds[pidAt].revents & POLLIN)) continue;	// it ended: waitpid above
			if (fds[0].revents & POLLIN) disp.handleEvents();
			if (outAt >= 0 && (fds[outAt].revents & POLLIN))
			{
				// (drained every time: RetroArch would wait on a full pipe)
				char buf[16384];
				ssize_t n;
				while ((n = read(outFd, buf, sizeof buf)) > 0)
				{
					if (companion.active()) companion.feed(buf, (size_t)n);
					else
					{
						std::lock_guard<std::mutex> l(worker.uiLock);	// (the panel reads its snapshot while drawing)
						gameComp.feed(buf, (size_t)n);
					}
				}
			}
			for (int i = 1; i <= ni; i++)
				if (fds[i].revents & POLLIN)
					input.read(fds[i].fd, [&](const InputEvent& ev)
					{
						// the buttons are the game's; F and a Companion button (the back button's job by default) also
						// switch the panel between its menu and the companion
						if (ev.type == InputEvent::PRESS)
						{
							std::lock_guard<std::mutex> l(worker.uiLock);
							if (settingsView.gameButton(ev.code, nowMs())) want = true;
							return;
						}
						if (ev.type == InputEvent::RELEASE) return;
						if (ev.screen != panelScreen) return;	// touch only on the panel
						if (ev.type == InputEvent::TOUCH_MOVE)	// (the GBA companion's pages scroll by drag)
						{
							std::lock_guard<std::mutex> l(worker.uiLock);
							settingsView.gameTouchMove(ev.x, ev.y);
							want = true;
							return;
						}
						if (ev.type != InputEvent::TOUCH_DOWN && ev.type != InputEvent::TOUCH_UP) return;
						// a touch on the panel brings a dimmed bottom back (BottomIdle); the game's buttons don't: the
						// panel dims beside a game being played (a QA tester: "goes back with button input, which
						// defeats the point")
						bottomIdle.activity(nowMs());
						Settings::GameAction a;
						{
							std::lock_guard<std::mutex> l(worker.uiLock);
							a = settingsView.gameTouch(ev.x, ev.y, ev.type == InputEvent::TOUCH_DOWN);
						}
						want = true;
						command(a, "");
					});
		}
		if (pidFd >= 0) ::close(pidFd);
		gameNoticeScreen = -1;
		if (gbaHost)
		{
			// (before gbaHost goes: the panel's pages let go of it; the Session saves the journey as it stops)
			std::lock_guard<std::mutex> l(worker.uiLock);
			settingsView.gbaRelease();
			logf("gba companion: %llu states handed to the logic", (unsigned long long)gbaHost->fed);
		}
	};

	auto runGame = [&](int game)
	{
		// Parental controls: today's play time used up (bananad counts it): no game until tomorrow
		if (parental::playLeft(o.data) == 0)
		{
			std::lock_guard<std::mutex> l(worker.uiLock);
			bsNotice.showPlaytime("up", 0, nowMs());
			ui->setLibrary(lib.currentShelf(), game);	// (back from the ready screen's "Starting...": no game comes)
			sound.play("notify");
			dirty = true;
			logf("launch refused: today's play time is up");
			recordEvent("game", "refused: today's play time is up");
			return;
		}
		const SystemDef& sd = lib.systemOf(game);
		std::string rom = lib.gameAt(game).path;
		gameRomPath = rom;
		gameSysId = sd.id;
		// the system's run line, or the one its pick named for this game (the panels and the rest go by it);
		// a Game Boy Advance game's own choice or companion override (gbaRunFor, #322) takes precedence over pick
		std::string run;
		bool gbaDecided = false;
		if (sd.id == "gba")
			run = gbaRunFor(settingsView, settings, o.data, "/etc/banana/systems.conf", rom, sd.run, sd.pick, &gbaDecided);
		if (!gbaDecided)
			run = pickRun(sd, rom);
		std::string cmd = replaceAll(replaceAll(run, "%ROM%", shellQuote(rom)), "%SYSTEM%", shellQuote(sd.id));
		const double letGo = nowMs();
		logf("starting %s: %s", sd.id.c_str(), cmd.c_str());
		{
			// the recorder: the game, its system, how it's run (the launcher's name: run-retroarch, run-nds...)
			std::string how = run.substr(0, run.find(' '));
			how = how.substr(how.rfind('/') + 1);
			recordEvent("game", "start: %s (%s, %s)", lib.gameAt(game).title.c_str(), sd.id.c_str(), how.c_str());
		}
		{
			std::ofstream f(o.data + "/last-system");
			f << lib.homePlace(ui->systemIndex()) << "\n";
		}
		// everything the game wants goes back to the system: the panels, the buttons, the sound device. A RetroArch
		// game with the game panel on (settings.conf retroarch_panel) gets only its own panel, through a DRM lease
		// (Display::lease): the menu keeps the other for the game panel (Settings::gameRender) and reads its touch
		sound.release();
		const double soundMs = nowMs() - letGo;
		boost.release();
		forgetDecoded();
		{
			std::lock_guard<std::mutex> l(worker.uiLock);
			ui->trim();
		}
		const char* FIFO = "/run/banana/retroarch.cmd";
		// run-ps1 and run-pico8's fake-08 fallback end up in run-retroarch just the same, so they get the game panel
		// (settings.conf retroarch_panel) and its touch tiles too; the official PICO-8, when it is on the card, takes
		// the panels itself.
		// BananaFront (run-bananafront) takes the same lease, pipe and tiles: it answers RetroArch's commands
		// PPSSPP (run-psp) takes the lease too, its tiles through a virtual keyboard (pspGame)
		pspGame = run.find("run-psp") != std::string::npos;
		bool ra = pspGame || run.find("run-retroarch") != std::string::npos || run.find("run-ps1") != std::string::npos ||
			run.find("run-bananafront") != std::string::npos ||
			(run.find("run-pico8") != std::string::npos && access("/data/roms/pico-8/pico8_64", F_OK) != 0);
		// this game's own value (X on it: banana/ra-per-game-<name>.conf, "<system>/<ROM file name> = <value>", as
		// run-retroarch's pg), else the system's (Settings > Other systems > Per system configurations > the system:
		// <key>.<system>), else the general one
		auto own = [&](const std::string& key) -> std::string
		{
			{
				const std::string name = key == "retroarch_panel" ? "panel" : key.rfind("ra_", 0) == 0 ? key.substr(3) : key;
				const std::string want = sd.id + "/" + rom.substr(rom.rfind('/') + 1) + " = ";
				std::ifstream f(o.data + "/ra-per-game-" + name + ".conf");
				std::string ln, v;
				while (std::getline(f, ln)) if (ln.compare(0, want.size(), want) == 0) v = ln.substr(want.size());
				if (!v.empty()) return v;
			}
			auto i = settings.find(key + "." + sd.id);
			if (i != settings.end() && !i->second.empty()) return i->second;
			i = settings.find(key);
			return i == settings.end() ? "" : i->second;
		};
		bool panel = ra && own("retroarch_panel") != "off" && disp.isOpen();
		int gameScreen = 0, leaseFd = -1, cmdFd = -1, outFd = -1;
		const char* OUT = "/run/banana/retroarch.out";	// RetroArch's stdout, for the Pokémon companion
		if (panel)
		{
			// the panel RetroArch is set to use (Settings > Other systems > Screen: video_monitor_index 2 the top, 1 the
			// bottom)
			gameScreen = getConfValue("/data/retroarch/retroarch.cfg", "video_monitor_index", "2") == "1" ? 1 : 0;
			// (or the system's own screen: ra_screen.<system>, top or bottom)
			const std::string screen = own("ra_screen");
			if (screen == "top") gameScreen = 0; else if (screen == "bottom") gameScreen = 1;
			leaseFd = disp.lease(gameScreen);
			unlink(FIFO);
			unlink("/run/banana/retroarch.log");	// (the last game's: the panel must not read it as this one's)
			unlink("/run/banana/ppsspp.log");
			if (!compLink.create()) logf("companion: no shared memory: %s", strerror(errno));
			if (leaseFd >= 0 && mkfifo(FIFO, 0600) == 0) cmdFd = ::open(FIFO, O_RDWR | O_NONBLOCK | O_CLOEXEC);	// (read too: RetroArch never sees an end)
			if (leaseFd < 0 || cmdFd < 0)
			{
				logf("game panel: no lease (%d) or command pipe (%d): the game takes both panels", leaseFd, cmdFd);
				if (leaseFd >= 0) ::close(leaseFd);
				if (cmdFd >= 0) ::close(cmdFd);
				leaseFd = cmdFd = -1;
				panel = false;
			}
		}
		// the idle dim is armed for a RetroArch game in Mode A with its panel on the bottom (the game on the top): the
		// only case where the bottom screen is Banana's own while a game runs. A game drawing on the bottom, or on
		// both, is never dimmed. Tell bananad, which leaves the bottom to us for the game's length.
		bottomIdle.setOwned(panel && gameScreen == 0, nowMs());
		// a computer's game (C64, ZX Spectrum): the panel's Keys tile, for the LOAD"*",8,1 the handheld has no
		// keyboard for. Its virtual keyboard is made before the fork, so the emulator finds it as a keyboard plugged
		// in; and only when the game panel's screen has a touchscreen (the RG DS Plus's top one has none: its games'
		// panel is the bottom one)
		keysOn = false;	// (the last game's: only a computer's game has the Keys tile)
		if (panel && (sd.id == "c64" || sd.id == "zxspectrum"))
		{
			if (!input.hasTouch(1 - gameScreen))
				logf("on-screen keyboard: the game panel's screen (%d) has no touchscreen", 1 - gameScreen);
			else
			{
				errno = 0;
				keysOn = vkbd.open();
				if (keysOn) logf("on-screen keyboard: the game panel's Keys tile (a virtual keyboard on /dev/uinput)");
				else logf("on-screen keyboard: no virtual keyboard: %s", strerror(errno ? errno : EINVAL));
			}
		}
		// a PSP game's panel: its tiles' keyboard, made before the fork (SDL finds its keyboards as PPSSPP starts)
		if (panel && pspGame)
		{
			errno = 0;
			if (vkbd.open("Banana game panel keys")) logf("game panel: PPSSPP's hotkeys through a virtual keyboard");
			else logf("game panel: no virtual keyboard for PPSSPP's hotkeys: %s", strerror(errno ? errno : EINVAL));
		}
		// Settings > Other systems > Second screen > Pokémon companion, for a Pokémon game it knows (the ROM header): RetroArch's stdout
		// through a pipe the panel reads (held open both ways here: no end seen when RetroArch quits, and RetroArch
		// never meets a pipe with no reader)
		companion.close();
		gameComp.close();
		// Settings > Other systems > Second screen > Game companion: the same for another GBA game with a definition in
		// /data/banana/companions (the card's own, written or tried out there) or /usr/share/banana/companions
		// (gamecomp.h; the Pokémon games are the Pokémon companion's). A translation is lang/<code>/ under either
		// folder, words put over the English definition (which is still the one matched and read).
		bool pkOn = panel && sd.id == "gba" && settings["pokemon_companion"] == "on" && companion.open(rom);
		// (any system with a definition: the GBA's in the folder itself, another system's in <folder>/<system>/, schema 2)
		bool gcOn = !pkOn && panel && settings["game_companion"] == "on" &&
			((access("/data/banana/companions", F_OK) == 0 && gameComp.open(rom, "/data/banana/companions", sd.id)) ||
				gameComp.open(rom, "/usr/share/banana/companions", sd.id));	// (the card's own first)
		if (pkOn || gcOn)
		{
			unlink(OUT);
			if (mkfifo(OUT, 0600) == 0) outFd = ::open(OUT, O_RDWR | O_NONBLOCK | O_CLOEXEC);
			if (outFd < 0) { logf("companion: no pipe for RetroArch's replies"); companion.close(); gameComp.close(); }
			else if (pkOn) logf("pokemon companion: %s", companion.game()->name);
			else logf("game companion: %s (%s%s%s)", gameComp.game()->title.c_str(), gameComp.game()->file.c_str(),
				gameComp.game()->translation.empty() ? "" : ", words from ", gameComp.game()->translation.c_str());
		}
		// the DS Pokémon companion (alpha; settings.conf nds_companion): no panel of its own beside a DS game, so its
		// pages go to BananaDS through the companion overlay (nds/overlay.h), which BananaDS shows on the bottom screen
		// when its icon is tapped. test: the overlay's test page for any DS game (the overlay's own checks and cost
		// runs); on: the companion's pages for the nine games, wired with them (nds/pages). SuperDrastic never
		// attaches: then nothing shows and the loop below just waits for the game, as before
		// (read at each start: a test flips it in the file between two games, and the Settings row writes the file)
		std::unique_ptr<nds::OverlayPage> ndsPage;
		nds::PagesPage* ndsPages = nullptr;
		std::future<nds::PageData> ndsLoad;	// (the ROM's data read in the background while the game starts)
		auto ndsStop = std::make_shared<std::atomic<bool>>(false);	// (the game ended: ndsLoad stops waiting for an unpacked zip)
		auto ndsHints = std::make_shared<nds::RamHints>();			// (ndsLoad's too: what the ROM tells the RAM reader)
		uint8_t ndsHdr[0x200] = {};
		const std::string ndsMode = !panel && sd.id == "nds" && disp.isOpen() ? getConfValue(o.data + "/settings.conf", "nds_companion", "off") : "off";
		if (ndsMode == "test" || ndsMode == "on")
		{
			nds::Game g;
			if (ndsMode == "on")
			{
				// (a zipped game: the header of the DS game inside it - the library lists .zip for the DS)
				if (!nds::romHeader(rom, ndsHdr)) memset(ndsHdr, 0, sizeof ndsHdr);
				g = nds::detectGame(ndsHdr, sizeof ndsHdr);
			}
			nds::setAssets(o.assets);
			const bool known = g.id != nds::GameId::NONE || (ndsMode == "on" && nds::maybeRomHack(ndsHdr, sizeof ndsHdr));	// (the reader decides)
			if ((ndsMode == "test" || known) && ndsOverlay.create(disp.width(), disp.height()))
			{
				if (ndsMode == "test") ndsPage = nds::makeTestPage(ndsOverlay);
				else
				{
					auto pp = std::make_unique<nds::PagesPage>(ndsOverlay, o.assets, variant == "light");
					nds::PageData reading;
					reading.reading = true;
					pp->setData(reading);
					ndsPages = pp.get();
					ndsPage = std::move(pp);
					// the ROM's names, sprites, places and trainers (decoded once, then from the card's cache) and our
					// guide for the game; the game's memory (the party, battles) comes through CompLink (nds/ram)
					const std::string cache = o.data + "/cache/nds-companion";
					ndsLoad = std::async(std::launch::async, [rom, cache, hdr = std::vector<uint8_t>(ndsHdr, ndsHdr + sizeof ndsHdr), stop = ndsStop, hints = ndsHints]
					{
						nds::PageData d;
						std::string err;
						nds::RomLoadInfo info;
						// a zipped game: the ROM reader reads the copy run-bananads unpacks it to, once that is whole (up to 2
						// minutes: a big zip on a slow card; given up when the game ends - run-bananads failed, a full card)
						std::string path = rom;
						if (nds::romZipped(rom) && (path = nds::waitUnzipped(rom, "/data/bananads/unzipped", hdr.data(), *stop, 120000)).empty())
						{
							logf("nds companion: the unpacked game didn't appear in /data/bananads/unzipped");
							return d;
						}
						nds::useModernTypeChart(false);	// (the DS games: their own chart; a GBA hack may have left Generation VI's on)
						auto r = nds::loadRom(path, cache, &err, &info);
						d.rom = r;
						if (r)
						{
							nds::useModernTypeChart(r->game.modern);	// (an hg-engine hack: Fairy and Generation VI's chart)
							auto gd = std::make_shared<nds::GuideData>();
							const nds::GuideResolver res = nds::guideResolver(*r);
							std::string why;
							// (the pages and the session need a guide object, an empty one when the game's file is missing or
							// bad: without it the session never started and the pages said "Waiting for your save")
							if (!nds::loadGuide(r->game, *gd, &why, &res)) { logf("nds companion: no guide: %s", why.c_str()); *gd = nds::GuideData(); }
							d.guide = gd;
							logf("nds companion: %s read in %.0f ms%s", r->game.title.c_str(), info.ms, info.fromCache ? " (from the cache)" : "");
							// (the battle overlay's bytes: "a battle is on" in any revision, nds/ram.h)
							*hints = nds::ramHints(*r);
							logf("nds companion: %s rev %d, battle code at %08x", r->game.code.c_str(), r->game.revision, hints->battleSig.addr);
						}
						else logf("nds companion: the game's data didn't read: %s", err.c_str());
						return d;
					});
				}
			}
			if (!ndsPage) { if (ndsMode == "test" || known) logf("nds companion: no overlay file: %s", strerror(errno)); ndsOverlay.close(); }
			else
			{
				logf("nds companion: %s (%dx%d)", ndsMode == "test" ? "the overlay's test page" : g.title.c_str(), disp.width(), disp.height());
				if (!compLink.create()) logf("companion: no shared memory: %s", strerror(errno));
			}
		}
		if (!panel)
		{
			input.close();
			disp.close();
		}
		drawn = false;	// the menu is drawn afresh when the panels come back
		rep.key = Key::NONE;
		if (system(("banana-perf " + shellQuote(sd.perf.empty() ? "balanced" : sd.perf)).c_str()) != 0) {}
		// a job of Files' (a download, an unpacking) stops while the game runs (the network, the card and the CPU are the
		// game's), and goes on after it: banana-fetch's runner and its 7zz, stopped as a group
		const fetch::Paths fetchPaths = fetch::Paths::fromEnv(o.data);
		nas::pauseRunner(fetchPaths, true);
		const char* PROGRESS = "/run/banana/ra-progress";	// "<unlocked> <total>", from the emulator (docs/EMULATORS.md)
		unlink(PROGRESS);
		// no sync touches the saves while the game has them (a sync of every save still going stops at its next game; one
		// placing a save, as the sync after the last game may be when it is started again at once, is given 2 s to end).
		// A sync that keeps the lock past that is told the game is starting all the same (game.pid can only name it once
		// it runs): a save it was about to place stays unplaced, for the next sync to decide
		std::ofstream("/run/banana/game.starting") << getpid() << "\n";
		gamesync::gamePlayedDone();	// (the last DS game's end, told to nds-saves before this one's launcher asks it)
		int saveLock = gamesync::holdSaves("/run/banana", 2000);
		if (saveLock < 0) logf("game start: another sync is saving");
		double start = nowMs();
		// (#338: the time away from it, the lid shut or asleep, comes off the game's time at its end: bananad's count)
		const double away0 = awayNow();
		pid_t pid = fork();
		// The parent lets go of its copy of the lease right away, whether the fork worked or not: the child has its own
		// through the fd table it inherited, and a fork that failed (pid < 0) would otherwise leak the lease fd, which
		// nothing else closes on that path.
		if (pid != 0 && leaseFd >= 0) { ::close(leaseFd); leaseFd = -1; }
		if (pid < 0) logf("fork failed: %s", strerror(errno));
		if (pid > 0) logf("game start: the menu let go in %.0f ms (the sound device %.0f ms)", start - letGo, soundMs);
		if (pid == 0)
		{
			setsid();
			signal(SIGPIPE, SIG_DFL);
			sigset_t none;
			sigemptyset(&none);
			sigprocmask(SIG_SETMASK, &none, nullptr);
			setenv("BANANA_ROM", rom.c_str(), 1);
			setenv("BANANA_SYSTEM", sd.id.c_str(), 1);
			setenv("BANANA_RA_PROGRESS", PROGRESS, 1);
			if (panel)
			{
				setenv("BANANA_DRM_LEASE_FD", std::to_string(leaseFd).c_str(), 1);
				setenv("BANANA_RA_CMD", FIFO, 1);
				if (compLink.open()) setenv(BCOMP_ENV, BCOMP_DEFAULT_PATH, 1);
				if (outFd >= 0) setenv("BANANA_RA_OUT", OUT, 1);
			}
			if (ndsPage)
			{
				setenv(BOVL_ENV, ndsOverlay.file().c_str(), 1);
				if (compLink.open()) setenv(BCOMP_ENV, BCOMP_DEFAULT_PATH, 1);
			}
			execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)nullptr);
			_exit(127);
		}
		int status = 0;
		if (pid > 0)
		{
			{
				// bananad: the game to pause before a sleep, and no idle dim or sleep while it runs. Written to a
				// new file and renamed, and closed here: the stream used to stay open (unflushed) until the game
				// ended, so the file was empty the whole session and bananad dimmed and slept mid-game (#242)
				std::ofstream f("/run/banana/game.pid.new");
				f << pid;
				if (unsigned long long st = procStart(pid)) f << " " << st;	// (a reused pid is not this game)
				f << "\n";
				f.close();
				if (!f || rename("/run/banana/game.pid.new", "/run/banana/game.pid") != 0)
					logf("game.pid not written: %s", strerror(errno));
			}
		}
		unlink("/run/banana/game.starting");
		if (pid > 0)
		{
			if (panel)
			{
				gamePanel(pid, status, gameScreen, cmdFd, outFd, lib.gameAt(game).title, sd.name);
			}
			else if (ndsPage)
			{
				// the ROM's data and the guide once read (ndsLoad), then the game's memory: the Session polls it over
				// CompLink (BananaDS's export), works out the advice again when the game changed, and keeps the journey
				// log and the notices seen on the card per game + trainer (nds/session)
				// (the Session runs on a thread of its own, nds::SessionThread: the paint loop only takes what changed; CompLink
				// is the Session's alone while the game runs)
				nds::PageData ndsBase;
				std::unique_ptr<nds::SessionThread> ndsSession;
				nds::runWhileGame(ndsOverlay, *ndsPage, pid, status, [&](double)
				{
					if (!ndsPages) return;
					if (ndsLoad.valid() && ndsLoad.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
					{
						ndsBase = ndsLoad.get();
						ndsPages->setData(ndsBase);
						if (ndsBase.rom && ndsBase.guide)
						{
							auto ss = std::make_unique<nds::Session>(ndsBase.rom, ndsBase.guide, o.data + "/cache/nds-companion");
							ss->send = [&](const std::string& l) { return compLink.send(l); };
							ss->receive = [&] { return compLink.receive(); };
							ss->setChallenge(getConfValue(o.data + "/settings.conf", "nds_challenge", "off") == "on");
							ss->setHints(*ndsHints);
							ndsSession = std::make_unique<nds::SessionThread>(std::move(ss));
						}
					}
					if (!ndsSession) return;
					ndsSession->markSeen(ndsPages->takeSeen());
					ndsSession->setSeason(ndsPages->raw().seasonPick());	// (Gen V: the season picked on Here)
					nds::SessionThread::Snapshot sn;
					if (ndsSession->take(sn))
					{
						nds::PageData d = ndsBase;
						d.live = sn.live;
						d.advice = sn.advice;
						d.journey = sn.journey;
						d.seenNotices = sn.seen;
						ndsPages->setData(d);
					}
				});
				ndsSession.reset();	// (stopped before CompLink closes)
				logf("nds companion: %llu pictures sent (%.0f KB)", (unsigned long long)ndsOverlay.framesSent, ndsOverlay.bytesSent / 1024.0);
			}
			else while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
			unlink("/run/banana/game.pid");
		}
		nas::pauseRunner(fetchPaths, false);
		if (ndsPage)
		{
			*ndsStop = true;
			if (ndsLoad.valid()) ndsLoad.wait();	// (a game quit while its data was still being read)
			ndsPage.reset();
			ndsOverlay.close();
			compLink.close();
		}
		gamesync::releaseSaves(saveLock);
		const double ended = nowMs();
		if (panel)
		{
			{
				std::lock_guard<std::mutex> l(worker.uiLock);
				int a, b;
				if (settingsView.gameProgress(a, b)) std::ofstream(PROGRESS) << a << " " << b << "\n";	// RetroArch's, as the panel had it
				settingsView.gameKeyboard(nullptr);
				settingsView.gameClose();
				settingsView.companion = nullptr;
				settingsView.gameComp = nullptr;
				settingsView.link = nullptr;
			}
			vkbd.close();	// (the game's keyboard gone from /dev/input as the game is)
			::close(cmdFd);
			unlink(FIFO);
			if (outFd >= 0) { ::close(outFd); unlink(OUT); }
			compLink.close();
			companion.close();
			gameComp.close();
			input.close();
			disp.close();
		}
		const double away1 = awayNow();
		long secs = playSeconds(start, nowMs(), away0, away1);
		logf("game ended after %ld s (status %d), not counting %.0f s away (the lid shut, asleep)", secs, status, away1 > away0 ? away1 - away0 : 0.0);
		recordEvent("game", "ended after %ld s (status %d)", secs, status);
		int openTries = 0;
		for (; !disp.open(o.top, err) && openTries < 100; openTries++) usleep(50000);
		if (disp.isOpen()) disp.blank();	// the game's last frame on either panel gone before the menu draws (issue: GBA's bottom UI lingering)
		else { logf("panels: %s: trying again", err.c_str()); dispRetryAt = nowMs() + 500; }
		const double opened = nowMs();
		// the display controller's interrupt storm (from the game's panel, or the lease given back): counted over the
		// iris instead of a 200 ms wait before it (every game's way back waited for it); the full check only if it storms
		const char* forceStorm = getenv("BANANA_STORM_MIN");	// (tests: the full check as before)
		if (forceStorm) disp.stormCheck();
		long long stormIrqs = Display::vopIrqCount();
		double stormFrom = nowMs();
		// (a game's own modeset may have dropped it; the Screen colours page, still up after a game started through the
		// launch file, draws the values itself: no table under it then)
		if (settingsView.colorsOpen()) disp.setColors(ScreenColors());
		else applyColors("after the game");
		be.invalidate();
		input.open(o.touch, disp.width(), disp.height());
		bottomIdle.setOwned(false, nowMs());	// the game session is over: the menu keeps the bottom screen awake
		std::lock_guard<std::mutex> l(worker.uiLock);
		{
			int achA = -1, achB = 0;
			std::ifstream(PROGRESS) >> achA >> achB;
			recordPlay(lib, o.data, game, secs, achA, achB);	// (a start that failed straight away isn't a play)
		}
		ui->dataChanged();
		backFromGame(lib, *ui, game);
		if (disp.isOpen()) irisFromGame(disp, be, *ui);
		if (!forceStorm && stormIrqs >= 0 && disp.isOpen())
		{
			long long c = Display::vopIrqCount();
			double ms = nowMs() - stormFrom;
			if (c >= 0 && ms > 50 && (c - stormIrqs) * 1000 / ms > 20000) disp.stormCheck();	// (calm: ~120 a second)
		}
		gameEnded = nowMs();
		// a DS game: its saves as it left them, told to nds-saves, which drops a resume state the next start finds over
		// another save (one put there by hand since) instead of loading it
		if (gamesync::gamePlayed(sd.id, rom)) logf("game end: nds-saves told");
		// Settings > Network > Home server > Auto sync: the game's save to the server now the game has let go of it
		// (banana-sync reads the setting too, and does nothing unpaired; beside a sync copying games it takes its turn
		// over the saves)
		// (not when the game's end is a shutdown, bananad's own or Power off after sleeping: the handheld turns off
		// now, which would cut the sync; the game's next start sends the save)
		if (gamesync::syncsAfterGame(homesync("homesync_auto")) && !gamesync::shutdownAtGameEnd(o.data, "/run/banana"))
		{
			gameEnd.arm("/run/banana", gameTitle(lib, rom), nowMs());
			if (gamesync::syncAfterGame(gamesync::syncTool(), rom, "/run/banana", gameEnd.file)) logf("game end: home server sync started");
			else gameEnd.watching = false;
		}
		// the menu's clocks only now: the panels opened again and the iris ran at the game's (~1.4 GHz at most on schedutil
		// otherwise, from the game's end)
		if (system("banana-perf ui") != 0) {}
		logf("game end: the menu back in %.0f ms (its iris over; the panels open in %.0f ms, %d retries)", gameEnded - ended,
			opened - ended, openTries);
		dirty = true;
		batteryDue = true;	// a step passed during the game shows now
	};

	if (system("banana-perf ui") != 0) {}
	// the launch hook (below) wakes the menu when it is written: an idle menu sleeps in poll() until a press otherwise,
	// and a launch written then started its game only at the next press, in the middle of whatever came next
	// the kernel's uevents for the charger (as bananad listens to them): the bolt on the battery icon as the cable goes in
	// or out, not at the next minute's redraw
	int uevent = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
	{
		sockaddr_nl a = {};
		a.nl_family = AF_NETLINK;
		a.nl_groups = 1;
		if (uevent >= 0 && bind(uevent, (sockaddr*)&a, sizeof a) < 0) { close(uevent); uevent = -1; }
	}
	bool charging = lib.power().charging;
	int launchWatch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (launchWatch >= 0 && inotify_add_watch(launchWatch, "/run/banana", IN_CLOSE_WRITE | IN_MOVED_TO) < 0)
	{
		logf("launch file: can't watch /run/banana: %s", strerror(errno));
		close(launchWatch);
		launchWatch = -1;
	}
	// the mount table: poll() gives POLLPRI when a file system comes or goes (the second SD card in or out), so Files'
	// list of cards follows it while it is open (no read needed: the poll itself takes the event)
	int mountsFd = open("/proc/self/mounts", O_RDONLY | O_CLOEXEC);
	resumeAfterPoweroff(lib, o.data, "/run/banana/resume-once", &resumeLater, nowMs());	// (its game starts at the loop's first turn)
	std::string launchLater;	// a launch file's game not in the library yet (the rescan after a copy), tried again until launchLaterUntil
	double launchLaterUntil = 0;
	bool wasTyping = false;
	while (!quit)
	{
		recordView(*ui, lib);	// (the recorder: the menu's screen when it changed)
		// the keyboard up or gone: bananad's recorder reads /run/banana/keyboard (no touch positions while typing)
		if (settingsView.typing() != wasTyping)
		{
			wasTyping = !wasTyping;
			if (wasTyping) { if (FILE* f = fopen("/run/banana/keyboard", "w")) fclose(f); }
			else unlink("/run/banana/keyboard");
		}
		if (settingsView.takeSetupFinished() && disp.isOpen())
		{
			// the first boot's setup is over: the Welcome, and the iris onto the menu; presses made meanwhile dropped
			logf("first-time setup done: the welcome");
			{
				std::lock_guard<std::mutex> l(worker.uiLock);
				welcomeToMenu(disp, be, *ui, settingsView, sound);
			}
			int in[32], ni = input.fds(in, 32);
			for (int i = 0; i < ni; i++) input.read(in[i], [](const InputEvent&) {});
			rep.key = Key::NONE;
			dirty = true;
			drawn = false;
		}
		double now = nowMs();
		if (!disp.isOpen() && now >= dispRetryAt)
		{
			if (disp.open(o.top, err)) { disp.blank(); applyColors("the display came back"); be.invalidate(); dirty = true; drawn = false; dispRetryAt = 0; }
			else dispRetryAt = now + 500;
		}
		{
			std::lock_guard<std::mutex> l(worker.uiLock);
			ui->update(now);
		}
		{
			std::lock_guard<std::mutex> l(worker.uiLock);
			if (rearrange(lib, *ui)) dirty = true;
		}
		if (input.rescanDue()) input.open(o.touch, disp.width(), disp.height());	// a pad came or went
		{
			// the display controller's interrupt storm, looked at every 10 s without waiting: over 20000 a second on
			// average since the last look, the full check (it measures again and switches the panels off and on)
			static double stormAt = 0;
			static long long stormIrqs = -1;
			if (now >= stormAt)
			{
				long long c = Display::vopIrqCount();
				if (stormIrqs >= 0 && c >= 0 && stormAt > 0 && (c - stormIrqs) / 10 > 20000) disp.stormCheck();
				stormIrqs = Display::vopIrqCount();
				stormAt = now + 10000;
			}
		}
		if (settingsView.isOpen())
		{
			std::lock_guard<std::mutex> l(worker.uiLock);
			if (settingsView.update(now)) dirty = true;	// a Wi-Fi scan came back, a network joined
			if (settingsView.takeLibraryChanged()) roms.due = now;	// box art fetched: the library again, at home
		}
		else if (settingsView.syncWaitsForWifi() || settingsView.watchesSync())
		{
			std::lock_guard<std::mutex> l(worker.uiLock);
			// (Sync now, left waiting for Wi-Fi: started once it's back; Get games' picks: the next run started for a game
			// picked after the last one's last look at the list; the library again for the games that came)
			settingsView.update(now);
			if (settingsView.takeLibraryChanged()) roms.due = now;
		}
		else
		{
			// box art fetched by itself for new games (artForNewGames): the library again when it's done
			std::lock_guard<std::mutex> l(worker.uiLock);
			settingsView.followArt(now);
			if (settingsView.takeLibraryChanged())
			{
				roms.due = now;
				logf("box art: done, the library again");
			}
		}
		// for testing over SSH: a game's path written to /run/banana/launch starts it, as A on it in the library would
		if (!gate.active() && access("/run/banana/launch", F_OK) == 0)
		{
			std::string want;
			{
				std::ifstream f("/run/banana/launch");
				std::getline(f, want);
			}
			unlink("/run/banana/launch");
			if (!launchPath(lib, want))
			{
				// a game just copied into a games folder isn't in the library until its rescan: kept and tried again
				// for 20 s (scripted stress runs copy the ROM in right before writing the launch file)
				if (access(want.c_str(), F_OK) == 0) { launchLater = want; launchLaterUntil = now + 20000.0; logf("launch file: %s not in the library yet: waiting for its rescan", want.c_str()); }
				else logf("launch file: no game at %s", want.c_str());
			}
		}
		else if (!launchLater.empty())
		{
			if (launchPath(lib, launchLater)) { logf("launch file: %s started after the rescan", launchLater.c_str()); launchLater.clear(); }
			else if (now > launchLaterUntil) { logf("launch file: no game at %s (20 s)", launchLater.c_str()); launchLater.clear(); }
		}
		int g = lib.pendingLaunch();
		if (g >= 0 && !gate.active())
		{
			lib.clearLaunch();
			std::string page = internalPage(lib.systemOf(g));
			if (!page.empty())
			{
				// an internal page's entry launched (a touch, the Carts and layout themes): its page, the shelf behind it
				// on the tile
				std::lock_guard<std::mutex> l(worker.uiLock);
				ui->setHome(lib.currentShelf());
				settingsView.setVariant(settings["theme"]);
				if (openPage(settingsView, page)) { rep.key = Key::NONE; dirty = true; }
				else logf("launch: no page %s", page.c_str());
				continue;
			}
			// the game's save first, while the menu still has the panels (the game waits, the menu goes on drawing)
			gateGame = g;
			const std::string& path = lib.gameAt(g).path;
			if (gamesync::wanted(homesync("homesync_auto"), homesync("homesync_launch"), o.data + "/romsync.json", o.roms, path, "/run/banana/resume-once", gamesync::sd2Roms("/run/banana")))
			{
				rep.key = Key::NONE;
				gate.begin(gamesync::syncTool(), path, "/run/banana", nowMs());
				dirty = true;
			}
		}
		if (gate.active() && gate.step(nowMs())) dirty = true;
		if (gateGame >= 0 && !gate.active())
		{
			g = gateGame;
			gateGame = -1;
			if (gate.backed()) { dirty = true; continue; }
			runGame(g);
			continue;
		}
		if (rep.due(now))
		{
			rnds::UI::Button b;
			std::lock_guard<std::mutex> l(worker.uiLock);
			if (settingsView.isOpen()) applySettings(settingsView.press(rep.key));
			else if (uiButton(rep.key, b) && ui->press(b)) { dirty = true; sound.play("scroll"); }
		}
		// the clock on the top screen
		time_t wall = time(nullptr);
		int minute = (int)(wall / 60);
		if (minute != lastMinute) { lastMinute = minute; dirty = true; batteryDue = true; }
		if (roms.due > 0 && now >= roms.due && !settingsView.isOpen() && !gate.active())	// (a waiting game is held by its place in the list)
		{
			std::lock_guard<std::mutex> l(worker.uiLock);
			if (ui->view() == rnds::UI::HOME)
			{
				roms.due = 0;
				roms.logged = false;
				std::string id = lib.systemCount() ? lib.shelf(ui->systemIndex()).def.id : "";
				lib.scan();
				int at = 0;
				for (int i = 0; i < lib.systemCount(); i++) if (lib.shelf(i).def.id == id) at = i;
				ui->dataChanged();
				ui->setHome(at);
				roms.watch(lib.watchDirs());
				settingsView.setSystems(shelfSystems(lib), gameSystems(lib));	// (Scrape artworks > Systems: new ones with games)
				logf("the games on the card changed: %d systems", lib.systemCount());
				// a system's "changed" command (systems.conf), for a change in its folder
				roms.run(lib.changedRuns(roms.changed), "a system's folder changed");
				roms.changed.clear();
				dirty = true;
			}
		}
		// Power off after sleeping's game on the second card: looked for every half second (the card can be mounted
		// before this menu watches for it), and once its file is there, the games read again and it is started
		if (resumeLater.until > 0 && now >= resumeLater.until)
		{
			logf("resume after power-off: %s didn't come in 30 s", resumeLater.rom.c_str());
			resumeLater.until = 0;
		}
		else if (resumeLater.until > 0 && now >= resumeLater.next && !settingsView.isOpen() && !gate.active())
		{
			resumeLater.next = now + 500;
			struct stat st;
			std::lock_guard<std::mutex> l(worker.uiLock);
			if (stat(resumeLater.rom.c_str(), &st) == 0 && ui->view() == rnds::UI::HOME)
			{
				int at = ui->systemIndex();
				lib.scan();
				ui->dataChanged();
				ui->setHome(std::min(at, std::max(0, lib.systemCount() - 1)));
				roms.watch(lib.watchDirs());
				dirty = true;
				if (resumeLaunch(lib, resumeLater.rom, resumeLater.emu, "/run/banana/resume-once")) resumeLater.until = 0;
			}
		}
		if (batteryDue)
		{
			batteryDue = false;
			if (low.check(lib.power(), shutdownPercent(o.data), now))
			{
				dirty = true;
				if (low.showing(now)) { recordEvent("notice", "%s", low.title.c_str()); sound.play("notify"); }
			}
		}
		if (bsNotice.check(now)) { logf("notice: %s", bsNotice.title.c_str()); dirty = true; sound.play("notify"); }
		if (events.check(now)) { logf("notice: %s", events.title.c_str()); recordEvent("notice", "%s", events.title.c_str()); dirty = true; sound.play("notify"); }
		if (bsNotice.check(now)) { logf("notice: %s", bsNotice.title.c_str()); dirty = true; }
		if (gameEnd.check(now)) { logf("notice: %s: %s", gameEnd.title.c_str(), gameEnd.body.c_str()); dirty = true; }
		if (fetchDone)
		{
			fetchDone = false;
			std::lock_guard<std::mutex> l(worker.uiLock);
			if (fetchNotice.check(o.data, now))
			{
				logf("notice: %s", fetchNotice.title.c_str());
				settingsView.offerSd2Roms();
				if (fetchNotice.added) settingsView.artForNewGames();
				dirty = true; sound.play("notify");
			}
		}

		bool want;
		{
			std::lock_guard<std::mutex> l(worker.uiLock);
			want = dirty || (settingsView.isOpen() ? settingsView.animating() : (ui->animating() || ui->nextWake() == 0));
		}
		// the next frame is drawn while the last one's flips are still pending (present copies it out, so the canvas is
		// free again at once), and handed over when both panels have flipped: drawing (~10 ms on the RG DS) and the wait
		// for the two panels' unaligned vblanks overlap instead of adding up to two refreshes a frame
		if (want && disp.isOpen() && !drawn && nowMs() >= quietUntil)
		{
			double t0 = nowMs();
			{
				std::lock_guard<std::mutex> l(worker.uiLock);
				if (settingsView.isOpen()) settingsView.render();
				else ui->render();
			}
			fstat.draw(t0, nowMs() - t0);
			drawn = true;
			dirty = false;
		}
		if (drawn && disp.isOpen() && !disp.flipPending())
		{
			const uint32_t* scr[2] = { be.pixels(0), be.pixels(1) };
			Damage dmg[2] = { be.takeDamage(0), be.takeDamage(1) };
			double t0 = nowMs();
			bool flipped = disp.present(scr, dmg);
			fstat.present(t0, nowMs() - t0, flipped);
			drawn = false;
			// a frame that changed nothing on the panels flips nothing, so no flip event paces the next one: it waits a
			// refresh instead (an animation that draws the same pixels, a picture still loading, ran this loop at
			// 400-900 frames a second on one core)
			if (!flipped) quietUntil = t0 + 1000.0 / 60;
			else boost.frame(t0);	// moving: the clock stays up (frames that change nothing don't keep it)
			continue;	// see whether the next frame is due before sleeping
		}

		int timeout;
		{
			std::lock_guard<std::mutex> l(worker.uiLock);
			timeout = want || drawn ? -1 : (settingsView.isOpen() ? settingsView.nextWake(now) : ui->nextWake());	// a frame is wanted: the flip event wakes us
			if (!want && !drawn && !settingsView.isOpen() && (settingsView.syncWaitsForWifi() || settingsView.watchesSync())) timeout = timeout < 0 ? 250 : std::min(timeout, 250);
		}
		if (want && !drawn && !disp.flipPending())	// ...unless no flip is pending: then the end of the quiet refresh
			timeout = std::max(1, (int)(quietUntil - nowMs() + 0.999));
		boost.idle(nowMs());
		if (!want && !drawn)
		{
			int b = boost.wake(nowMs());
			if (b >= 0 && (timeout < 0 || b < timeout)) timeout = b;
		}
		int toMinute = (int)((60 - wall % 60) * 1000);
		if (timeout < 0 || timeout > toMinute) timeout = want || drawn ? timeout : toMinute;
		int r = rep.wait(now);
		if (r >= 0 && (timeout < 0 || r < timeout)) timeout = r;
		bool rescanCan;
		{
			std::lock_guard<std::mutex> l(worker.uiLock);
			rescanCan = roms.due > 0 && !settingsView.isOpen() && !gate.active() && ui->view() == rnds::UI::HOME;	// else the next press brings it
		}
		if (rescanCan)
		{
			int left = std::max(0, (int)(roms.due - now)) + 1;
			if (timeout < 0 || left < timeout) timeout = left;
		}
		if (resumeLater.until > 0 && (timeout < 0 || timeout > 500)) timeout = 500;
		if (gate.polls() && (timeout < 0 || timeout > 100)) timeout = 100;
		if (low.showing(now))
		{
			int left = (int)(low.until - now) + 1;
			if (timeout < 0 || left < timeout) timeout = left;
		}
		if (bsNotice.showing(now))
		{
			int left = (int)(bsNotice.until - now) + 1;
			if (timeout < 0 || left < timeout) timeout = left;
		}
		if (fetchNotice.showing(now))
		{
			int left = (int)(fetchNotice.until - now) + 1;
			if (timeout < 0 || left < timeout) timeout = left;
		}
		if (events.showing(now))
		{
			int left = (int)(events.until - now) + 1;
			if (timeout < 0 || left < timeout) timeout = left;
		}
		if (gameEnd.showing(now))
		{
			int left = (int)(gameEnd.until - now) + 1;
			if (timeout < 0 || left < timeout) timeout = left;
		}
		if (int left = gameEnd.wake(now); left > 0 && (timeout < 0 || left < timeout)) timeout = left;
		{
			int left = (int)(bsNotice.lookedAt + 5000 - now) + 1;	// (a look at least every 5 s: the menu idle isn't woken more)
			if (left > 0 && (timeout < 0 || left < timeout)) timeout = left;
		}
		if (osdUntil > now)
		{
			int left = (int)(osdUntil - now) + 1;
			if (timeout < 0 || left < timeout) timeout = left;
		}

		pollfd fds[40];
		int in[32], ni = input.fds(in, 32), nf = 0;
		fds[nf++] = { sigPipe[0], POLLIN, 0 };
		fds[nf++] = { worker.wakeFd, POLLIN, 0 };
		if (roms.fd >= 0) fds[nf++] = { roms.fd, POLLIN, 0 };
		if (launchWatch >= 0) fds[nf++] = { launchWatch, POLLIN, 0 };
		if (uevent >= 0) fds[nf++] = { uevent, POLLIN, 0 };
		if (disp.isOpen()) fds[nf++] = { disp.pollFd(), POLLIN, 0 };
		for (int i = 0; i < ni; i++) fds[nf++] = { in[i], POLLIN, 0 };
		if (mountsFd >= 0) fds[nf++] = { mountsFd, POLLPRI, 0 };
		int n = poll(fds, nf, timeout);
		if (n == 0 && !want) dirty = true;	// the engine's next step is due
		if (n <= 0) continue;
		for (int i = 0; i < nf; i++)
		{
			auto& p = fds[i];
			if (p.fd == mountsFd)
			{
				if (!(p.revents & (POLLPRI | POLLERR))) continue;
				std::lock_guard<std::mutex> l(worker.uiLock);
				if (settingsView.isOpen() && settingsView.cardsChanged()) dirty = true;
				continue;
			}
			if (!(p.revents & POLLIN)) continue;
			if (p.fd == sigPipe[0])
			{
				char c;
				while (read(sigPipe[0], &c, 1) == 1)
				{
					if (c == SIGTERM || c == SIGINT) quit = true;
					if (c == SIGTERM) shuttingDown = true;
					// after a wake: the kernel has the panels showing our buffers again; a redraw brings the clock and
					// the battery up to date (no modeset: that would run the panels' power-on sequence once more)
					if (c == SIGUSR1) { bottomIdle.activity(nowMs()); std::lock_guard<std::mutex> l(worker.uiLock); be.invalidate(); ui->dataChanged(); dirty = true; batteryDue = true; }
					if (c == SIGUSR2)
					{
						// "volume 85" / "brightness 40", written just now (an old one is from a key pressed in a game)
						struct stat st;
						std::ifstream f("/run/banana/osd");
						std::string what; int pct = -1;
						if (stat("/run/banana/osd", &st) == 0 && time(nullptr) - st.st_mtime <= 2 && (f >> what >> pct) && pct >= 0)
						{
							osdLabel = what == "brightness" ? "Brightness" : "Volume";
							osdPercent = pct;
							osdUntil = nowMs() + 1500;
							if (what == "brightness") bottomIdle.adopt(pct, nowMs());	// bananad already wrote it
							dirty = true;
						}
					}
				}
			}
			else if (p.fd == roms.fd)
			{
				roms.read(nowMs());
				dirty = true;	// (the pop-up saying so)
			}
			else if (p.fd == launchWatch)
			{
				// (the loop's next pass looks for the launch file); banana-fetch's runner's word that a job finished: said over
				// the top panel, whatever the menu shows (its progress is in a folder of its own, not watched)
				alignas(inotify_event) char buf[1024];
				for (ssize_t n; (n = read(launchWatch, buf, sizeof buf)) > 0;)
					for (char* q = buf; q < buf + n;)
					{
						auto* e = (inotify_event*)q;
						if (e->len && strcmp(e->name, "fetch.finished") == 0) fetchDone = true;
						q += sizeof(inotify_event) + e->len;
					}
			}
			else if (p.fd == uevent)
			{
				char buf[4096];
				ssize_t got;
				bool power = false;
				while ((got = recv(uevent, buf, sizeof buf - 1, 0)) > 0)
				{
					buf[got] = 0;
					for (char* s = buf; s < buf + got; s += strlen(s) + 1) if (!strcmp(s, "SUBSYSTEM=power_supply")) power = true;
				}
				if (power)
				{
					lib.powerChanged();
					bool c = lib.power().charging;
					if (c != charging) { charging = c; dirty = true; batteryDue = true; logf("charger %s", c ? "in" : "out"); }
				}
			}
			else if (p.fd == worker.wakeFd)
			{
				uint64_t v;
				if (read(worker.wakeFd, &v, 8) < 0) {}
				dirty = true;
			}
			else if (disp.isOpen() && p.fd == disp.pollFd())
			{
				disp.handleEvents();
				if (!disp.flipPending()) fstat.flipped(nowMs());
			}
			else
				input.read(p.fd, handle);
		}
	}
	gate.end();	// (a quit while a game waited: no sync left behind)
	{
		std::ofstream f(o.data + "/last-system");
		f << lib.homePlace(ui->systemIndex()) << "\n";
	}
	recordEvent("menu", "quit");
	bottomIdle.setOwned(false, nowMs());	// the backlight and the marker back as they were
	{
		std::lock_guard<std::mutex> l(worker.uiLock);
		settingsView.closeServers();	// (banana-fetch's session first: its answers wake the loop through the worker's eventfd)
	}
	worker.finish();
	// not straight after a game: a shutdown from it (the power button held) gives rcK's 6 s to its saves instead
	if (shuttingDown && disp.isOpen() && settings["splash"] != "off" && nowMs() - gameEnded > 2000)
	{
		logf("shutdown animation");
		playOutro(disp, be, o, variant, sound);
	}
	return 0;
}
