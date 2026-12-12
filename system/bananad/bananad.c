/* bananad: Banana's power daemon for the Anbernic RG DS and RG DS Plus.
 *
 *   - Sleep: a short press of the power button, closing the lid, or (in the menu) a few idle minutes put the
 *     handheld into suspend-to-RAM. The running game is paused first (SIGSTOP to its process group) and resumed
 *     after, the hooks in /etc/banana/sleep.d run around it, and banana-ui is told to draw its panels again.
 *     Opening the lid or pressing power wakes it (the device tree marks both as wakeup sources). A copy, move or
 *     delete of the shelf's Files (/run/banana/files.pid) holds the idle sleep; the lid still sleeps (it pauses). A
 *     download or an unpacking of Files' (banana-fetch's runner, /run/banana/transfer.pid) holds the idle sleep, and
 *     the lid's (the panels go dark): it sleeps once the job is done.
 *   - A long press of the power button shuts down cleanly.
 *   - Volume keys change the mixer; F (BTN_MODE) + volume changes both panels' backlights.
 *   - A battery about to run out shuts the handheld down before the data partition can be cut off mid-write.
 *   - The LEDs, as on ROCKNIX's RG DS: the upper one green, red at 20%, blinking red at 5%; the lower one amber while
 *     the charger is plugged in and the battery isn't full (steady: from the charger's online state, not the gauge's
 *     status, which says "Charging" only for a moment). The kernel blinks the red one (its timer trigger): bananad
 *     only changes them when the power state changes (power_supply uevents, and the battery poll).
 *   - Brightness and volume are kept across reboots (/data/banana/backlight, /data/banana/asound.state).
 *   - Sound goes where it should with no sound server: the RG DS has one card (the rk817 codec, its playback mux set
 *     to HP, which drives the speaker amplifier and the jack, as ROCKNIX sets it; the amplifier is switched off
 *     while headphones are in, its "Internal Speakers Switch"); the RG DS Plus has two (the
 *     aw88166 speaker amplifiers, and the rk817 for the headphones and the microphone). Playback goes to the
 *     speakers, or to the rk817 while headphones are in (the jack's switch event); recording always comes from the
 *     rk817, whose capture gain bananad sets for the DS's microphone (audio_setup). The route is ALSA's default
 *     device, written to /run/banana/asound.conf (/etc/asound.conf points
 *     there), so everything opened after a change follows it; the volume keys change the card that plays.
 *     Bluetooth headphones or speakers, while connected, come before both: the bluetooth script writes the one
 *     playing to /run/banana/bt/audio (from bluez-alsa's events), bananad watches that folder and plays through
 *     bluez-alsa's ALSA plugin, and back to the speakers or the jack when the file goes.
 *     On the speakers (only: never the headphones or Bluetooth) the sound goes through the speaker EQ, banana-ui's
 *     ALSA plugin banana_eq, which follows the profile Settings writes to /run/banana/speaker-eq (none: untouched).
 *
 * The menu's Sleep: banana-ui writes /run/banana/sleep-now and sends SIGHUP; the power button's sleep follows.
 * Settings: /etc/banana/bananad.conf, then /data/banana/bananad.conf (key = value lines, see bananad.conf); SIGHUP
 * reads them again (the menu's settings screen sends it).
 * It reads the input devices alongside banana-ui and the games (evdev allows many readers) and grabs nothing.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <linux/netlink.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#define MAXDEV 32

static struct {
	char mixer[64];			/* ALSA simple control the volume keys change; "auto": the playing card's own */
	int volume_step;		/* percent */
	int brightness_step;	/* percent of max */
	double autosleep_min;	/* idle minutes in the menu before sleeping; 0 = never */
	int lid_sleep;			/* closing the lid sleeps */
	int power_long_ms;		/* holding power this long shuts down */
	int battery_off_pct;	/* at or under this, discharging: shut down (0, a phone's: the gauge's 0% is 3.4 V, the cell's
							 * reserve kept, rk817 patch 011) */
	char mem_sleep[16];		/* deep (suspend to RAM) or s2idle */
	int led_brightness;		/* 0..255; 0: the LEDs stay off */
	int led_low, led_critical;	/* percent: red, blinking red */
	int fast_resume;		/* devices resume in parallel (/sys/power/pm_async) */
	double sleep_check_hours;	/* asleep: wake this often to look at the battery (0: never) */
	int sleep_poweroff_pct;	/* found at or under this while asleep: shut down cleanly */
	double dim_min;			/* idle minutes in the menu before the panels dim (0: never) */
	int dim_pct;			/* dimmed to this percent of their brightness */
	int mic_gain;			/* the rk817's microphone preamp, 0..15 (-1: left as it is) */
	double poweroff_after_min;	/* asleep this long on the battery: the game saved, then a clean shutdown (0: never) */
	int recorder;			/* the flight recorder (Developer options): everything bananad sees, written to banana/logs/sessions */
} cfg = { "auto", 5, 8, 10, 1, 2000, 3, "deep", 128, 20, 5, 1, 4, 5, 2, 30, 12, 0, 0 };

static int devfd[MAXDEV], ndev;
static void leds_update(void);
static void audio_route(void);
static pid_t sound_child;	/* (the sound's setup at start, sound_start) */
static void undim(void);
static void find_bottom_bl(void);
static char bottom_bl[64];	/* the bottom panel's backlight name; banana-ui's idle dim owns it while it runs */
static int headphones;
static int fn_held, power_down, lid_closed;
static int lid_retry_off;	/* a suspend failed with the lid shut: no retry until it opens */
static double lid_sleep_at;	/* the lid shut in a DS game: the sleep a moment later, once the game has seen it */
#define BACK_TWICE 0.5	/* seconds: Back pressed again within this is "twice" */
static double back_once_at;	/* Back pressed once in PICO-8: Splore again then, unless a second press came first */
static double menu_sleep_at;	/* the menu's Sleep (banana-ui wrote /run/banana/sleep-now and sent SIGHUP): a moment later,
				 * once the button that chose it is let go */
static double power_since, last_input, ignore_power_until;
static int sel_down, sel_marked;	/* Select held: the recorder's marker at 2 s (once a hold) */
static double sel_since;

static volatile sig_atomic_t reload, stopping;
static void on_hup(int sig) { (void)sig; reload = 1; }
/* the main loop, its poll and its own work, and a sleep from its wake on: a TERM there is taken by the loop at its next
 * turn (the recording written out). Only the poll before: a TERM while the loop read a datagram of banana-ui's, read
 * the touchscreen (every 0.2 s while recording), blinked the LED for a marker, or just after a wake, ended bananad at
 * once, and the last half-minute of the recording was lost at that restart */
static volatile sig_atomic_t term_to_loop;
/* rcK's: the recording written out, then gone. Anywhere else (a sleep's or a shutdown's own waits, which may not come
 * back to the loop) at once, as before the recorder */
static void on_term(int sig) { (void)sig; stopping = 1; if (!term_to_loop) _exit(0); }

static double mono(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsyslog(LOG_INFO, fmt, ap);
	va_end(ap);
}

static void trim(char *s)
{
	char *e = s + strlen(s);
	while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
	char *b = s;
	while (*b && isspace((unsigned char)*b)) b++;
	memmove(s, b, strlen(b) + 1);
}

static void load_conf(const char *path)
{
	FILE *f = fopen(path, "r");
	if (!f) return;
	char ln[256];
	while (fgets(ln, sizeof ln, f)) {
		char *eq = strchr(ln, '=');
		if (ln[0] == '#' || !eq) continue;
		*eq = 0;
		char *k = ln, *v = eq + 1;
		trim(k); trim(v);
		if (!strcmp(k, "mixer")) snprintf(cfg.mixer, sizeof cfg.mixer, "%s", v);
		else if (!strcmp(k, "volume_step")) cfg.volume_step = atoi(v);
		else if (!strcmp(k, "brightness_step")) cfg.brightness_step = atoi(v);
		else if (!strcmp(k, "autosleep_minutes")) cfg.autosleep_min = atof(v);
		else if (!strcmp(k, "lid_sleep")) cfg.lid_sleep = !strcmp(v, "yes") || !strcmp(v, "1");
		else if (!strcmp(k, "mic_gain")) cfg.mic_gain = atoi(v);
		else if (!strcmp(k, "power_long_ms")) cfg.power_long_ms = atoi(v);
		else if (!strcmp(k, "battery_shutdown_percent")) cfg.battery_off_pct = atoi(v);
		else if (!strcmp(k, "mem_sleep")) snprintf(cfg.mem_sleep, sizeof cfg.mem_sleep, "%s", v);
		else if (!strcmp(k, "led_brightness")) cfg.led_brightness = atoi(v);
		else if (!strcmp(k, "led_low_percent")) cfg.led_low = atoi(v);
		else if (!strcmp(k, "led_critical_percent")) cfg.led_critical = atoi(v);
		else if (!strcmp(k, "fast_resume")) cfg.fast_resume = !strcmp(v, "yes") || !strcmp(v, "1");
		else if (!strcmp(k, "sleep_check_hours")) cfg.sleep_check_hours = atof(v);
		else if (!strcmp(k, "sleep_poweroff_percent")) cfg.sleep_poweroff_pct = atoi(v);
		else if (!strcmp(k, "dim_minutes")) cfg.dim_min = atof(v);
		else if (!strcmp(k, "dim_percent")) cfg.dim_pct = atoi(v);
		else if (!strcmp(k, "poweroff_after_sleep_minutes")) cfg.poweroff_after_min = atof(v);
		else if (!strcmp(k, "recorder")) cfg.recorder = !strcmp(v, "on") || !strcmp(v, "yes") || !strcmp(v, "1");
	}
	fclose(f);
}

/* Parental controls' daily play time (settings.conf's parental and parental_minutes; playtime_step) */
static int pt_on, pt_minutes;

/* the time zone the settings screen keeps in banana-ui's settings.conf (a POSIX rule), for sleep.log's times; and
 * Parental controls' daily play time, from the same file */
static void load_timezone(void)
{
	pt_on = 0;
	pt_minutes = 0;
	FILE *f = fopen("/data/banana/settings.conf", "r");
	if (!f) return;
	char ln[256];
	while (fgets(ln, sizeof ln, f)) {
		char *eq = strchr(ln, '=');
		if (ln[0] == '#' || !eq) continue;
		*eq = 0;
		char *k = ln, *v = eq + 1;
		trim(k); trim(v);
		if (!strcmp(k, "timezone") && *v) { setenv("TZ", v, 1); tzset(); }
		if (!strcmp(k, "parental")) pt_on = !strcmp(v, "on");
		if (!strcmp(k, "parental_minutes")) pt_minutes = atoi(v);
	}
	fclose(f);
}

static int write_file(const char *path, const char *s)
{
	int fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);	/* as a shell's > does (sysfs takes it) */
	if (fd < 0) return -1;
	ssize_t n = write(fd, s, strlen(s));
	int e = errno;
	close(fd);
	errno = e;
	return n == (ssize_t)strlen(s) ? 0 : -1;
}

static int read_int(const char *path, int def)
{
	FILE *f = fopen(path, "r");
	if (!f) return def;
	int v = def;
	if (fscanf(f, "%d", &v) != 1) v = def;
	fclose(f);
	return v;
}

static void read_str(const char *path, char *out, size_t n)
{
	out[0] = 0;
	FILE *f = fopen(path, "r");
	if (!f) return;
	if (fgets(out, (int)n, f)) trim(out);
	fclose(f);
}

/* fork + exec, no shell; waits */
static int run(char *const argv[])
{
	pid_t p = fork();
	if (p == 0) {
		execvp(argv[0], argv);
		_exit(127);
	}
	int st = 0;
	if (p > 0) while (waitpid(p, &st, 0) < 0 && errno == EINTR) {}
	return st;
}

/* every executable in /etc/banana/sleep.d, in name order, with "pre" or "post"; background: not waited for (after a
 * wake, the game and the menu come first and Wi-Fi catches up) */
static void hooks_run(const char *when);
static void hooks(const char *when, int background)
{
	if (!background) { hooks_run(when); return; }
	pid_t p = fork();
	if (p == 0) {
		if (fork() == 0) { setsid(); hooks_run(when); _exit(0); }
		_exit(0);
	}
	if (p > 0) while (waitpid(p, NULL, 0) < 0 && errno == EINTR) {}
}

static void hooks_run(const char *when)
{
	struct dirent **list;
	int n = scandir("/etc/banana/sleep.d", &list, NULL, alphasort);
	if (n < 0) return;
	for (int i = 0; i < n; i++) {
		char path[300];
		snprintf(path, sizeof path, "/etc/banana/sleep.d/%s", list[i]->d_name);
		struct stat st;
		if (list[i]->d_name[0] != '.' && !stat(path, &st) && S_ISREG(st.st_mode) && (st.st_mode & 0111)) {
			char *argv[] = { path, (char *)when, NULL };
			run(argv);
		}
		free(list[i]);
	}
	free(list);
}

/* the pid in a pid file, when that process is still the one the file names: the file may hold "<pid> <starttime>"
 * (banana-ui's game.pid), and a pid whose process started at another time is a reused one; without it, the pid */
static pid_t pid_of(const char *pidfile)
{
	FILE *f = fopen(pidfile, "r");
	if (!f) return 0;
	int p = 0;
	unsigned long long started = 0;
	int got = fscanf(f, "%d %llu", &p, &started);
	fclose(f);
	if (got < 1 || p <= 0 || kill(p, 0) != 0) return 0;
	/* (no file-time test: /proc/<pid>'s times are when its inode was first looked up, not the process's start, so a
	 * live game looked "newer" than its pid file; only the start time in the file can tell a reused pid) */
	if (!started) return p;
	char path[32], buf[1024];
	snprintf(path, sizeof path, "/proc/%d/stat", p);
	f = fopen(path, "r");
	if (!f || !fgets(buf, sizeof buf, f)) { if (f) fclose(f); return 0; }
	fclose(f);
	char *q = strrchr(buf, ')');
	if (!q) return 0;
	q += 2;
	for (int i = 0; i < 19 && *q; i++) { while (*q && *q != ' ') q++; while (*q == ' ') q++; }
	return strtoull(q, NULL, 10) == started ? p : 0;
}

/* banana-ui's pid, by its name in /proc */
static pid_t ui_pid(void)
{
	DIR *d = opendir("/proc");
	if (!d) return 0;
	struct dirent *e;
	pid_t r = 0;
	while (!r && (e = readdir(d))) {
		if (!isdigit((unsigned char)e->d_name[0])) continue;
		char path[300], comm[32];
		snprintf(path, sizeof path, "/proc/%s/comm", e->d_name);
		read_str(path, comm, sizeof comm);
		if (!strcmp(comm, "banana-ui")) r = atoi(e->d_name);
	}
	closedir(d);
	return r;
}

/* the menu's level card for a volume or brightness key: what changed and its percent in /run/banana/osd, then
 * SIGUSR2 tells banana-ui to show it (it ignores a file older than a moment, e.g. one written during a game) */
static void osd(const char *what, int percent)
{
	char v[64];
	snprintf(v, sizeof v, "%s %d\n", what, percent);
	FILE *f = fopen("/run/banana/osd.new", "w");
	if (!f) return;
	fputs(v, f);
	fclose(f);
	rename("/run/banana/osd.new", "/run/banana/osd");
	pid_t ui = ui_pid();
	if (ui > 0) kill(ui, SIGUSR2);
}

/* The time away from the game, for banana-ui's play time (#338): the lid shut, or a sleep (suspend_now: the hooks, and
 * on the charger the whole of it, dark and awake so the charging light stays on). A real suspend doesn't move
 * CLOCK_MONOTONIC, the clock banana-ui times a game with, so only these count. Without them a game left on the charger
 * with the lid shut counted every hour as play. /run/banana/away: "<seconds away in all> <since>", since the monotonic
 * second this time away began, 0 when not away now; banana-ui reads it as a game starts and as it ends. */
static int in_sleep;	/* suspend_now running */
static double away_total, away_since;
static void away_update(void)
{
	static int written;
	int away = in_sleep || lid_closed;
	if (away && !away_since) away_since = mono();
	else if (!away && away_since) { away_total += mono() - away_since; away_since = 0; }
	else if (written) return;
	FILE *f = fopen("/run/banana/away.new", "w");
	if (!f) return;
	fprintf(f, "%.3f %.3f\n", away_total, away_since);
	if (fclose(f) == 0 && rename("/run/banana/away.new", "/run/banana/away") == 0) written = 1;
}

/* the lid's state as the kernel has it now (EVIOCGSW), not from events: closed means closed on any device */
static const char *test_lid;	/* tests (tests/sleep-test.sh): the lid's state from this file, not the kernel */
static void read_lid(void)
{
	if (test_lid) lid_closed = read_int(test_lid, 0);
	else {
		lid_closed = 0;
		for (int i = 0; i < ndev; i++) {
			unsigned long sw[(SW_MAX + 8 * sizeof(long)) / (8 * sizeof(long))] = { 0 };
			if (ioctl(devfd[i], EVIOCGSW(sizeof sw), sw) >= 0 && (sw[SW_LID / (8 * sizeof(long))] >> (SW_LID % (8 * sizeof(long))) & 1))
				lid_closed = 1;
		}
	}
	away_update();
}

/* the headphone jack's state as the kernel has it (the codec's jack is an input device with a switch) */
static int headphones_in(void)
{
	for (int i = 0; i < ndev; i++) {
		unsigned long sw[(SW_MAX + 8 * sizeof(long)) / (8 * sizeof(long))] = { 0 };
		if (ioctl(devfd[i], EVIOCGSW(sizeof sw), sw) >= 0 &&
		    (sw[SW_HEADPHONE_INSERT / (8 * sizeof(long))] >> (SW_HEADPHONE_INSERT % (8 * sizeof(long))) & 1))
			return 1;
	}
	return 0;
}

static int drain_inputs(void)
{
	int saw_power = 0;
	struct input_event ev[64];
	for (int i = 0; i < ndev; i++) {
		ssize_t r;
		while ((r = read(devfd[i], ev, sizeof ev)) > 0)
			for (int k = 0; k < r / (ssize_t)sizeof ev[0]; k++)
				if (ev[k].type == EV_KEY && ev[k].code == KEY_POWER) saw_power = 1;
	}
	return saw_power;
}

/* ---- sleep ------------------------------------------------------------------------------------------------------
 * Closing the lid: the game is paused, the pre-sleep hooks run (Wi-Fi down), the card is flushed (this kernel skips
 * its own sync), an RTC alarm is set for the battery check, and the SoC suspends to RAM. Opening the lid: the game
 * and the menu go on first, then the post-sleep hooks in the background. Woken with the lid still shut (the power
 * button pressed in a bag, the battery check): straight back to sleep, without running anything again. */
static void shutdown_now(const char *why);
static int battery_discharging_pct(void);
/* shutting down (#46): shutdown_now started, or rcK runs (a shutdown from the menu or over SSH writes
 * /run/banana/powering-off first). No sleep from then on: the lid still shut while the game saves and the card is
 * unmounted put the handheld to sleep instead, found asleep hours later */
static int shutting_down;
static int powering_off(void) { return shutting_down || access("/run/banana/powering-off", F_OK) == 0; }
/* rcK's flag, written here too before a game is asked to quit for a shutdown: the menu comes back from the game while
 * the handheld is still going down, and reads it to leave the game's save unsynced (a sync cut by the power, or one
 * that put the server's save in place over the resume state just written); the game's next start sends it */
static void mark_powering_off(void)
{
	int fd = open("/run/banana/powering-off", O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	if (fd >= 0) close(fd);
}
static int sleep_fallback;		/* 0 as configured; 1 devices one at a time; 2 also s2idle (a suspend failed) */
/* (the fallback to s2idle is for the one sleep that needed it: the next sleep, and a sleep again after the battery
 * check, try deep again. Both handhelds' xhci-hcd fails a suspend now and then ("Clearing Run/Stop bit failed",
 * -ETIMEDOUT), with the devices one at a time too, and two of those in one boot used to leave every later sleep in
 * s2idle until a reboot, which drains the battery more) */

/* ---- the flight recorder (Settings > System > Developer: recorder = on) -------------------------------------------
 * What bananad sees, a line each, to find later what happened: buttons and touches, the lid and the jack, the
 * backlights and the LEDs, volume and brightness, sleep and wake, shutdown, the battery and the charger, Wi-Fi.
 *   HH:MM:SS.mmm  <seconds since boot, sleep counted: a gap is a sleep>  <source>  <what>
 * Lines wait in memory and go to the card every 30 s, before a sleep or a shutdown, and when the buffer fills: a file
 * a session (banana/logs/sessions/session-<date>-<time>.txt), a new one past 8 MB, the newest 10 kept. While it
 * records /run/banana/recording is there (banana-ui's dot). Select held 2 s puts a marker in (rec_mark, below). */
#define REC_DIR "/data/banana/logs/sessions"
#define REC_KEEP 10
static struct { int on; char path[192]; char buf[32768]; size_t len; double flush_at; long long written; } recst;	/* (the recorder's state; rec() writes a line) */

static void rec_start(void);
static void rec_flush(void)
{
	if (!recst.len) return;
	FILE *f = fopen(recst.path, "a");
	if (f) {
		fwrite(recst.buf, 1, recst.len, f);
		fflush(f);
		fsync(fileno(f));
		fclose(f);
		recst.written += (long long)recst.len;
	}
	recst.len = 0;
	if (recst.written > 8LL * 1024 * 1024) rec_start();	/* (a new file past 8 MB) */
}

/* a line, at monotonic time t (a touch's own time; now for the rest) */
static void rec_vat(double t, const char *src, const char *fmt, va_list ap)
{
	if (!recst.on) return;
	char what[256], line[320];
	vsnprintf(what, sizeof what, fmt, ap);
	struct timespec wall, boot;
	clock_gettime(CLOCK_REALTIME, &wall);
	clock_gettime(CLOCK_BOOTTIME, &boot);
	double ago = mono() - t;
	if (ago < 0) ago = 0;
	double w = wall.tv_sec + wall.tv_nsec / 1e9 - ago, b = boot.tv_sec + boot.tv_nsec / 1e9 - ago;
	time_t ws = (time_t)w;
	struct tm tm;
	localtime_r(&ws, &tm);
	int n = snprintf(line, sizeof line, "%02d:%02d:%02d.%03d %10.3f  %-8s %s\n", tm.tm_hour, tm.tm_min, tm.tm_sec,
		(int)((w - (double)ws) * 1000), b, src, what);
	if (n < 0) return;
	if ((size_t)n >= sizeof line) n = (int)sizeof line - 1;
	if (recst.len + (size_t)n > sizeof recst.buf) rec_flush();
	memcpy(recst.buf + recst.len, line, (size_t)n);
	recst.len += (size_t)n;
}
static void rec(const char *src, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void rec(const char *src, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	rec_vat(mono(), src, fmt, ap);
	va_end(ap);
}
static void rec_at(double t, const char *src, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void rec_at(double t, const char *src, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	rec_vat(t, src, fmt, ap);
	va_end(ap);
}

static int rec_session_file(const struct dirent *e) { return !strncmp(e->d_name, "session-", 8); }
/* a new session file (the newest REC_KEEP kept), and its header */
static void rec_start(void)
{
	recst.len = 0; recst.written = 0;
	mkdir("/data/banana/logs", 0755);
	mkdir(REC_DIR, 0755);
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	char name[64];
	strftime(name, sizeof name, "session-%Y-%m-%d-%H%M%S.txt", &tm);
	snprintf(recst.path, sizeof recst.path, REC_DIR "/%s", name);
	struct dirent **list;
	int n = scandir(REC_DIR, &list, rec_session_file, alphasort);	/* (names sort by date) */
	for (int i = 0; i < n; i++) {
		if (i < n - (REC_KEEP - 1)) {
			char old[320];
			snprintf(old, sizeof old, REC_DIR "/%s", list[i]->d_name);
			unlink(old);
		}
		free(list[i]);
	}
	if (n >= 0) free(list);
	char board[32] = "", slot[8] = "";
	read_str("/etc/banana/board", board, sizeof board);
	read_str("/run/banana/slot", slot, sizeof slot);
	char head[256];
	int k = snprintf(head, sizeof head, "# BananaOS flight recorder: %s, slot %s, %04d-%02d-%02d\n"
		"# time of day, seconds since boot (sleep counted), source, what\n", board, slot,
		tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
	if (k > 0 && (size_t)k < sizeof recst.buf) { memcpy(recst.buf, head, (size_t)k); recst.len = (size_t)k; }
	int fd = open("/run/banana/recording", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);	/* (write_file doesn't create) */
	if (fd >= 0) { if (write(fd, recst.path, strlen(recst.path)) < 0) {} close(fd); }
}
/* recorder on or off, as bananad.conf says now */
static void rec_apply(void)
{
	if (cfg.recorder && !recst.on) {
		recst.on = 1;
		rec_start();
		recst.flush_at = mono() + 30;
		rec("recorder", "on");
	} else if (!cfg.recorder && recst.on) {
		rec("recorder", "off");
		rec_flush();
		recst.on = 0;
		unlink("/run/banana/recording");
	}
}

/* a button's name, as the RG DS's buttons are */
static const char *key_name(int code)
{
	switch (code) {
	case KEY_POWER: return "power"; case KEY_VOLUMEUP: return "volume-up"; case KEY_VOLUMEDOWN: return "volume-down";
	case BTN_SOUTH: return "b"; case BTN_EAST: return "a";	/* (the RG DS pad: A is BTN_EAST, B BTN_SOUTH, as banana-ui reads them) */ case BTN_NORTH: return "x"; case BTN_WEST: return "y";
	case BTN_TL: return "l"; case BTN_TR: return "r"; case BTN_TL2: return "l2"; case BTN_TR2: return "r2";
	case BTN_SELECT: return "select"; case BTN_START: return "start"; case BTN_MODE: return "f"; case BTN_Z: return "back";
	case BTN_THUMBL: return "l3"; case BTN_THUMBR: return "r3";
	case BTN_DPAD_UP: return "up"; case BTN_DPAD_DOWN: return "down"; case BTN_DPAD_LEFT: return "left"; case BTN_DPAD_RIGHT: return "right";
	}
	return NULL;
}

static void sleep_log(const char *fmt, ...)
{
	char line[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof line, fmt, ap);
	va_end(ap);
	say("%s", line);
	const char *path = "/data/banana/logs/sleep.log";
	struct stat st;
	if (!stat(path, &st) && st.st_size > 64 * 1024) rename(path, "/data/banana/logs/sleep.log.1");
	FILE *f = fopen(path, "a");
	if (!f) return;
	time_t now = time(NULL);
	char when[32];
	strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", localtime(&now));
	fprintf(f, "%s %s\n", when, line);
	fclose(f);
	rec("sleep", "%s", line);
}

/* the RTC alarm that wakes the handheld for the battery check; 0 clears it. Returns the alarm's time (0: none) */
static time_t rtc_alarm(int seconds)
{
	write_file("/sys/class/rtc/rtc0/wakealarm", "0");
	if (seconds <= 0) return 0;
	char v[32];
	snprintf(v, sizeof v, "+%d", seconds);
	if (write_file("/sys/class/rtc/rtc0/wakealarm", v)) return 0;
	return time(NULL) + seconds;
}

static void sleep_mode(void)
{
	/* deep: suspend to RAM (TF-A turns the SoC off, DRAM in self-refresh); s2idle as the fallback */
	char modes[128];
	read_str("/sys/power/mem_sleep", modes, sizeof modes);
	const char *want = sleep_fallback >= 2 ? "s2idle" : cfg.mem_sleep;
	char chosen[32];
	snprintf(chosen, sizeof chosen, "[%s]", want);
	if (strstr(modes, want) && !strstr(modes, chosen)) write_file("/sys/power/mem_sleep", want);	/* only if it changes */
	write_file("/sys/power/pm_async", cfg.fast_resume && sleep_fallback == 0 ? "1" : "0");
}

/* the backlights off and on again without changing their level (the lid shut with sleep off) */
static void backlights_power(int on)
{
	DIR *d = opendir("/sys/class/backlight");
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char p[320];
		snprintf(p, sizeof p, "/sys/class/backlight/%s/bl_power", e->d_name);
		write_file(p, on ? "0" : "4");
	}
	closedir(d);
	rec("screen", on ? "backlights on" : "backlights off");
}

/* a process's state, the letter after its name in /proc/<pid>/stat (R, S, T for stopped, Z...); 0 unknown */
static char proc_state(pid_t pid)
{
	char path[64], line[512];
	snprintf(path, sizeof path, "/proc/%d/stat", (int)pid);
	read_str(path, line, sizeof line);
	const char *name_end = strrchr(line, ')');	/* (the name may hold spaces and parentheses) */
	return name_end && name_end[1] == ' ' ? name_end[2] : 0;
}

/* a download or an unpacking of Files' (banana-fetch's runner, its pid in /run/banana/transfer.pid) with no game
 * running: the lid shut makes the panels dark, and the sleep waits until it is done (the "lid still closed" check then
 * sleeps). During a game the runner is stopped anyway, and the lid sleeps as ever; the power button always does. A
 * runner left stopped (banana-ui went away during a game and didn't let it go on) or ended unreaped is no job either:
 * it would hold the sleep until a reboot. */
static int lid_held;	/* the lid was shut during a job: dark and awake */
static int transfer_hold(void)
{
	pid_t p = pid_of("/run/banana/transfer.pid");
	if (!p || pid_of("/run/banana/game.pid")) return 0;
	char st = proc_state(p);
	return st != 'T' && st != 't' && st != 'Z';
}

/* /run/banana/panel-off (one-panel): the backlight of the panel a game leaves dark, and on a second line, for a
 * launcher that asked one_panel_dark to follow the game (run-port), that panel's DRM connector ("DSI-1"). 0 if none */
static int panel_off_read(char *bl, size_t bln, char *conn, size_t connn)
{
	bl[0] = conn[0] = 0;
	FILE *f = fopen("/run/banana/panel-off", "r");
	if (!f) return 0;
	if (fgets(bl, bln, f)) bl[strcspn(bl, "\n")] = 0;
	if (fgets(conn, connn, f)) conn[strcspn(conn, "\n")] = 0;
	fclose(f);
	if (strncmp(bl, "/sys/class/backlight/", 21) || strstr(bl, "..")) bl[0] = 0;
	return bl[0] != 0;
}

/* the dark panel lit because the game draws on it (panel_follow): a wake-up leaves it lit */
static int panel_drawn;

/* a game on one panel (RetroArch) keeps the other one's backlight off: run-retroarch names it in this file, and a
 * wake-up or the lid opening, which switch the backlights on, leave that one dark again */
static void panel_off_again(void)
{
	char bl[256], conn[32];
	if (!panel_off_read(bl, sizeof bl, conn, sizeof conn) || panel_drawn) return;
	char p[300];
	snprintf(p, sizeof p, "%s/bl_power", bl);
	write_file(p, "4");
}

/* whether DRM connector name ("DSI-1") shows a framebuffer: 1 yes, 0 no, -1 can't tell. Read as any program may (the
 * mode ioctls that only look); the device's master is dropped at once in case this open was the one that got it (no
 * one held it that moment): a game that then asked for it would have been refused. sleep-test.sh: the answer from
 * the file BANANAD_TEST_PANEL_DRAWN names */
static int connector_drawn(const char *name)
{
	const char *test = getenv("BANANAD_TEST_PANEL_DRAWN");
	if (test) return read_int(test, -1);
	int fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
	if (fd < 0) return -1;
	ioctl(fd, DRM_IOCTL_DROP_MASTER, 0);	/* (EINVAL when it wasn't master: nothing to drop) */
	int r = -1;
	uint32_t ids[16];
	struct drm_mode_card_res res = { 0 };
	if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) == 0 && res.count_connectors <= 16) {
		struct drm_mode_card_res list = { .connector_id_ptr = (uintptr_t)ids, .count_connectors = res.count_connectors };
		if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &list) == 0)
			for (uint32_t i = 0; i < list.count_connectors && r < 0; i++) {
				/* (no modes asked for: a client that isn't master gets no forced probe) */
				struct drm_mode_get_connector c = { .connector_id = ids[i] };
				if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) != 0 || c.connector_type != DRM_MODE_CONNECTOR_DSI) continue;
				char cname[32];
				snprintf(cname, sizeof cname, "DSI-%u", c.connector_type_id);
				if (strcmp(cname, name)) continue;
				r = 0;	/* no encoder or no CRTC: nothing shown */
				struct drm_mode_get_encoder e = { .encoder_id = c.encoder_id };
				if (!c.encoder_id || ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &e) != 0 || !e.crtc_id) break;
				struct drm_mode_crtc crtc = { .crtc_id = e.crtc_id };
				if (ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &crtc) == 0) r = crtc.fb_id != 0;
			}
	}
	close(fd);
	return r;
}

/* A port that draws on both panels (AM2R's map below its game, with gmloader-next's dual-screen plugin) had the bottom
 * one dark: run-port leaves it dark for the ports that draw on the top one only. With one_panel_dark's "follow", the
 * panel is looked at while the game runs: lit once the game shows a picture there, dark again when it stops. Not with
 * the lid shut (the panels are dark then, and the wake lights them) */
static void panel_follow(double now)
{
	static double next;
	char bl[256], conn[32];
	if (!pid_of("/run/banana/game.pid") || !panel_off_read(bl, sizeof bl, conn, sizeof conn) || !conn[0]) {
		panel_drawn = 0;
		return;
	}
	if (lid_closed || now < next) return;
	next = now + 1;	/* (the loop also runs at every button and touch: the display looked at once a second) */
	int d = connector_drawn(conn);
	if (d < 0 || d == panel_drawn) return;
	panel_drawn = d;
	char p[300];
	snprintf(p, sizeof p, "%s/bl_power", bl);
	write_file(p, d ? "0" : "4");
	say("the game %s %s: its backlight %s", d ? "draws on" : "stopped drawing on", conn, d ? "on" : "off");
	rec("screen", "%s %s by the game", conn, d ? "lit" : "dark again");
}

static int charger_online(void);
/* dark and awake on the charger: waits up to ms for a press of the power button (on its release), the other
 * devices' events dropped (a key while dark wakes nothing, as in a sleep) */
static int power_pressed(int ms)
{
	struct pollfd pf[MAXDEV];
	for (int i = 0; i < ndev; i++) pf[i] = (struct pollfd){ devfd[i], POLLIN, 0 };
	if (poll(pf, ndev, ms) <= 0) return 0;
	int got = 0, readable = 0;
	for (int i = 0; i < ndev; i++) {
		if (!(pf[i].revents & POLLIN)) continue;
		readable = 1;
		struct input_event ev[32];
		ssize_t r;
		while ((r = read(devfd[i], ev, sizeof ev)) > 0)
			for (int k = 0; k < r / (ssize_t)sizeof ev[0]; k++)
				if (ev[k].type == EV_KEY && ev[k].code == KEY_POWER && ev[k].value == 0) got = 1;
	}
	/* only a device's hang-up or error (a USB pad pulled out while dark): wait the time out anyway, not a busy loop */
	if (!readable) usleep(ms * 1000);
	return got;
}
/* dark on the charger: the buttons and touchscreens grabbed for bananad alone, so a press there reaches neither the
 * menu nor a game (it looks asleep: A launched the game under the cursor, a tap hit RetroArch's game panel); the lid's
 * hall sensor stays shared, as BananaDS and SuperDrastic must see the lid open to wake the game they put to sleep */
static void inputs_grab(int on)
{
	for (int i = 0; i < ndev; i++) {
		unsigned long sw[(SW_MAX + 8 * sizeof(long)) / (8 * sizeof(long))] = { 0 };
		ioctl(devfd[i], EVIOCGBIT(EV_SW, sizeof sw), sw);
		if (sw[SW_LID / (8 * sizeof(long))] >> (SW_LID % (8 * sizeof(long))) & 1) continue;
		ioctl(devfd[i], EVIOCGRAB, on ? 1 : 0);
	}
}
/* the battery's charge in percent whatever the charger says (-1: none): asleep dark on a charger too weak to keep up,
 * it still goes down */
static int battery_capacity(void)
{
	DIR *d = opendir("/sys/class/power_supply");
	if (!d) return -1;
	struct dirent *e;
	int r = -1;
	while (r < 0 && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char p[320], t[32];
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/type", e->d_name);
		read_str(p, t, sizeof t);
		if (strcmp(t, "Battery")) continue;
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/capacity", e->d_name);
		r = read_int(p, -1);
	}
	closedir(d);
	return r;
}
/* ---- Power off after sleeping (poweroff_after_sleep_minutes) -------------------------------------------------------
 * Asleep that long on the battery, the RTC wakes the handheld quietly (the panels stay dark, no hooks, nothing for the
 * menu), the game saves a resume state and quits, and it shuts down cleanly; /data/banana/resume-boot then names the
 * game, which banana-ui starts again once at the next boot with its resume state loaded (the launchers' resume-once).
 * The lid can't switch it back on: the hall sensor is the SoC's GPIO0_C3 (gpio-keys-hall), which is unpowered once the
 * RK817 has shut down, and the RK817 powers up only from its own PWRON key (and a charger). Power starts it again. */

/* the pid of the process in process group pg named comm (/proc/<pid>/stat), 0 if none */
static pid_t pgrp_member(pid_t pg, const char *comm)
{
	DIR *d = opendir("/proc");
	if (!d) return 0;
	struct dirent *e;
	pid_t r = 0;
	while (!r && (e = readdir(d))) {
		if (!isdigit((unsigned char)e->d_name[0])) continue;
		char path[300], st[512];
		snprintf(path, sizeof path, "/proc/%s/stat", e->d_name);
		read_str(path, st, sizeof st);
		/* "pid (comm) state ppid pgrp ...": the name may hold spaces and parentheses, so from the last ')' */
		char *open = strchr(st, '('), *close = strrchr(st, ')');
		if (!open || !close || close < open) continue;
		int pgrp = 0, ppid;
		char state;
		if (sscanf(close + 1, " %c %d %d", &state, &ppid, &pgrp) != 3 || pgrp != pg) continue;
		*close = 0;
		if (!strcmp(open + 1, comm)) r = atoi(e->d_name);
	}
	closedir(d);
	return r;
}

/* sig to the game's process group, and to the groups its children made of their own: run-port starts a port in a
 * session of its own (setsid, so that a quit reaches all it started), and a SIGSTOP to run-port's group alone left the
 * port running while asleep, its music heard with the lid shut on the charger (#455). run-port passes a TERM on to the
 * port, but a SIGSTOP can't be caught to be passed on */
static void game_signal(pid_t game, pid_t pg, int sig)
{
	kill(pg > 0 ? -pg : game, sig);
	DIR *d = opendir("/proc");
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (!isdigit((unsigned char)e->d_name[0])) continue;
		char path[300], st[512];
		snprintf(path, sizeof path, "/proc/%s/stat", e->d_name);
		read_str(path, st, sizeof st);
		char *close = strrchr(st, ')');
		int ppid = 0, pgrp = 0;
		char state;
		if (!close || sscanf(close + 1, " %c %d %d", &state, &ppid, &pgrp) != 3) continue;
		/* a child of the game leading a group of its own (setsid, setpgid): that group too */
		if (ppid == game && pgrp == atoi(e->d_name) && pgrp != pg) kill(-pgrp, sig);
	}
	closedir(d);
}

/* the game's ROM, as banana-ui gave it to the launcher (BANANA_ROM in its environment); "" if none */
static void game_rom(pid_t game, char *out, size_t n)
{
	out[0] = 0;
	char path[64], env[16384];
	snprintf(path, sizeof path, "/proc/%d/environ", (int)game);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return;
	ssize_t len = read(fd, env, sizeof env - 1);
	close(fd);
	if (len <= 0) return;
	env[len] = 0;
	for (char *p = env; p < env + len; p += strlen(p) + 1)
		if (!strncmp(p, "BANANA_ROM=", 11)) { snprintf(out, n, "%s", p + 11); return; }
}

/* the resume state the DS launchers name for rom (run-drastic, run-bananads): <dir>/<file name without its
 * extension><ext>; "" for another emulator (RetroArch's QUIT waits for its own save, so it isn't checked) */
/* BananaFront's automatic state (RetroArch's name: <state_dir>/<rom_base>.state.auto), from the game-id file it
 * writes at the start (COMPANION-SPEC.md 2; read before the game is told to quit: it removes the file on exit) */
static char bf_resume[1300];
static void bf_resume_path(void)
{
	char dir[600] = "", base[600] = "", ln[600];
	bf_resume[0] = 0;
	FILE *f = fopen("/run/banana/game-id", "r");
	if (!f) return;
	while (fgets(ln, sizeof ln, f)) {
		ln[strcspn(ln, "\n")] = 0;
		if (!strncmp(ln, "state_dir=", 10)) snprintf(dir, sizeof dir, "%s", ln + 10);
		else if (!strncmp(ln, "rom_base=", 9)) snprintf(base, sizeof base, "%s", ln + 9);
	}
	fclose(f);
	if (dir[0] && base[0]) snprintf(bf_resume, sizeof bf_resume, "%s/%s.state.auto", dir, base);
}

static void resume_state_path(const char *emu, const char *rom, char *out, size_t n)
{
	out[0] = 0;
	const char *dir, *ext;
	if (!strcmp(emu, "superdrastic")) dir = "/data/drastic/savestates", ext = ".resume.dss";
	else if (!strcmp(emu, "bananads")) dir = "/data/states/nds", ext = ".resume.mst";
	else if (!strcmp(emu, "bananafront")) { snprintf(out, n, "%s", bf_resume); return; }
	else return;
	const char *b = strrchr(rom, '/');
	b = b ? b + 1 : rom;
	const char *dot = strrchr(b, '.');
	int len = dot && dot != b ? (int)(dot - b) : (int)strlen(b);
	snprintf(out, n, "%s/%.*s%s", dir, len, b, ext);
}

/* a command for RetroArch on its stdin (run-retroarch's pipe, or banana-ui's for the game panel); 0: the pipe is
 * gone (the game exited) or full for 100 ms */
static int ra_command(const char *c)
{
	int fd = open("/run/banana/retroarch.cmd", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) return 0;
	size_t n = strlen(c), at = 0;
	while (at < n) {
		ssize_t w = write(fd, c + at, n - at);
		if (w > 0) { at += (size_t)w; continue; }
		if (w < 0 && errno == EINTR) continue;
		if (w < 0 && errno == EAGAIN) {
			struct pollfd p = { fd, POLLOUT, 0 };
			if (poll(&p, 1, 100) > 0) continue;
		}
		close(fd);
		return 0;
	}
	close(fd);
	return 1;
}

/* L2, R2, L3 or R3 pressed alone in a RetroArch game: its job's command (Settings > Other systems > the system;
 * run-retroarch's /run/banana/ra-buttons, "<button> <command>" lines, there only while a game it applies to runs) */
static void ra_button(const char *name)	/* (c: a command of up to 38, the newline and its end fit) */
{
	FILE *f = fopen("/run/banana/ra-buttons", "r");
	if (!f) return;
	char line[64], b[8], c[40];
	while (fgets(line, sizeof line, f))
		if (sscanf(line, "%7s %38s", b, c) == 2 && !strcmp(b, name)) {
			if (strcmp(c, "-")) { strcat(c, "\n"); ra_command(c); }
			break;
		}
	fclose(f);
}

/* a DS game quit by bananad itself, not through the menu (Power off after sleeping, a shutdown under a game): nds-saves
 * told what its saves hold now, as the menu tells it when a game ends. The game's resume state belongs with those saves,
 * and the launcher's nds-saves drops it at the next start when the save is another by then (replaced on a PC) */
static void nds_played(const char *rom)
{
	if (!rom[0]) return;
	const char *tool = getenv("BANANAD_TEST_NDS_SAVES");	/* (sleep-test.sh's stand-in) */
	char *played[] = { (char *)(tool ? tool : "/usr/libexec/banana/nds-saves"), (char *)rom, "--played", NULL };
	run(played);
}

/* waits up to secs for the game to quit, the backlights kept off meanwhile (a display handed back, or banana-ui's
 * modeset, can switch a panel's backlight on again); 1 when it has */
static int game_gone(pid_t game, double secs)
{
	for (double t0 = mono(); mono() - t0 < secs; usleep(100000)) {
		if (kill(game, 0) != 0) return 1;
		backlights_power(0);
	}
	return kill(game, 0) != 0;
}

/* the game saved and asked to quit, as each emulator does it: SuperDrastic, BananaDS and BananaFront write their resume
 * state (RetroArch its automatic one) and quit; the rest (PortMaster ports, PICO-8) get SIGTERM, with no state to come
 * back to. Doesn't wait: *wait is how long the emulator may take (60 s, never cutting a save short; 10 for the rest).
 * The emulator whose resume state it asked for, or NULL. (sleep_poweroff, and Parental controls' time up) */
static const char *game_save_quit(pid_t game, pid_t pg, double *wait)
{
	const char *emu = NULL;
	pid_t p, grp = pg > 0 ? -pg : game;
	*wait = 60;	/* (the emulators' own limits are shorter: never cut a save short) */
	if (pg > 0 && (p = pgrp_member(pg, "drastic"))) {
		/* SuperDrastic: SIGUSR1 saves the resume state (DSFLIP_RESUME_FILE, which run-drastic always sets) and
		 * quits; sent while stopped, it is the first thing the game does on SIGCONT */
		emu = "superdrastic";
		kill(p, SIGUSR1);
		game_signal(game, pg, SIGCONT);
	} else if (pg > 0 && (p = pgrp_member(pg, "bananads"))) {
		/* BananaDS: SIGUSR1 quits with the resume state written whatever resume.on_quit says, then the save */
		emu = "bananads";
		kill(p, SIGUSR1);
		game_signal(game, pg, SIGCONT);
	} else if (pg > 0 && (p = pgrp_member(pg, "bananafront"))) {
		/* BananaFront: SIGUSR1 quits with the automatic state written (RetroArch's .state.auto, the one Quick
		 * resume loads) whatever the setting, then the save */
		emu = "bananafront";
		bf_resume_path();
		kill(p, SIGUSR1);
		game_signal(game, pg, SIGCONT);
	} else if (pg > 0 && (p = pgrp_member(pg, "retroarch"))) {
		/* RetroArch: a state in its automatic slot (-1: the slot down past 0, from wherever it is; the one
		 * savestate_auto_load reads), then QUIT, which waits for the save task to finish. run-retroarch puts
		 * the slot back after. No state in Hardcore: then it only quits (its SRAM is written on the way). */
		emu = "retroarch";
		game_signal(game, pg, SIGCONT);
		usleep(500000);	/* (the pipe is read once a frame: running first) */
		int slot = 0;
		FILE *f = fopen("/data/retroarch/retroarch.cfg", "r");
		if (f) {
			char ln[256];
			while (fgets(ln, sizeof ln, f)) sscanf(ln, "state_slot = \"%d\"", &slot);
			fclose(f);
		}
		if (slot < 0) slot = 0;
		if (slot > 997) slot = 997;
		int ok = 1;
		for (int i = 0; i < slot + 2 && ok; i++) { ok = ra_command("STATE_SLOT_MINUS\n"); usleep(100000); }	/* (one a frame or more: each is a press) */
		if (ok) { ok = ra_command("SAVE_STATE\n"); usleep(500000); }
		if (ok) ra_command("QUIT\n");
		else {
			/* no state asked for (RetroArch gone, or not reading its pipe): nothing of this save to come back to,
			 * and a resume-boot would load an older automatic state once at the next boot as if it were this one */
			sleep_log("RetroArch's command pipe closed: no resume state saved");
			emu = NULL;
		}
	} else {
		/* the rest (PortMaster ports, PICO-8): SIGTERM, as a shutdown; no resume state to come back to */
		game_signal(game, pg, SIGCONT);
		kill(grp, SIGTERM);
		*wait = 10;
	}
	return emu;
}

/* ---- Parental controls' daily play time -------------------------------------------------------------------------------
 * System > Parental controls > Daily play time (banana-ui's settings.conf: parental = on, a PIN in parental.conf, and
 * parental_minutes). Counted while a game runs and the handheld is awake (mono() stands still asleep), and kept in
 * /data/banana/playtime.txt ("<YYYY-MM-DD> <seconds>", today's; another day's counts as none), so a restart doesn't
 * give the time back. 10 minutes and 1 minute before the end the menu's banner says so (/run/banana/playtime-notice,
 * "left <minutes>", which banana-ui shows, over RetroArch's games too); at the end it says "up", and the game is saved
 * and closed as a power-off from sleep does it (game_save_quit); banana-ui starts no other one until tomorrow. */
static double pt_used, pt_tick, pt_saved_at, pt_close_at;
static char pt_day[16];
static int pt_warned, pt_dirty;
static pid_t pt_game, pt_closing;

static int pt_limit(void)	/* the minutes allowed today, 0 none */
{
	if (!pt_on || pt_minutes <= 0) return 0;
	char pin[256];
	FILE *f = fopen("/data/banana/parental.conf", "r");
	int has = 0;
	if (f) {
		while (fgets(pin, sizeof pin, f)) if (!strncmp(pin, "pin", 3) && strchr(pin, '=')) has = 1;
		fclose(f);
	}
	return has ? pt_minutes : 0;
}

static void pt_today(char *out, size_t n)
{
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	strftime(out, n, "%Y-%m-%d", &tm);
}

static void pt_load(void)
{
	char day[16] = "";
	double used = 0;
	FILE *f = fopen("/data/banana/playtime.txt", "r");
	if (f) {
		if (fscanf(f, "%15s %lf", day, &used) != 2) used = 0;
		fclose(f);
	}
	pt_today(pt_day, sizeof pt_day);
	pt_used = !strcmp(day, pt_day) && used > 0 ? used : 0;
}

static void pt_save(void)
{
	FILE *f = fopen("/data/banana/playtime.txt.new", "w");
	if (!f) return;
	fprintf(f, "%s %.0f\n", pt_day, pt_used);
	fflush(f);
	fsync(fileno(f));
	fclose(f);
	rename("/data/banana/playtime.txt.new", "/data/banana/playtime.txt");
	pt_dirty = 0;
}

static void pt_notice(const char *what)
{
	FILE *f = fopen("/run/banana/playtime-notice.new", "w");
	if (!f) return;
	fprintf(f, "%s %ld\n", what, (long)time(NULL));	/* (the time: the same words another day are news again) */
	fclose(f);
	rename("/run/banana/playtime-notice.new", "/run/banana/playtime-notice");
	pid_t ui = ui_pid();
	if (ui > 0) kill(ui, SIGUSR2);	/* (the menu looks at once, not at its next second) */
	/* and in a RetroArch game, on its screen (its command pipe; nothing when another emulator runs) */
	int m = 0;
	char msg[128];
	if (!strncmp(what, "up", 2)) snprintf(msg, sizeof msg, "SHOW_MSG Play time is up for today: the game is saved and closed\n");
	else if (sscanf(what, "left %d", &m) == 1)
		snprintf(msg, sizeof msg, "SHOW_MSG %d minute%s of play left, then the game is saved and closed\n", m, m == 1 ? "" : "s");
	else return;
	ra_command(msg);
}

/* once a loop: the time counted, the warnings, the end; the seconds until it needs looking at again (-1: not soon) */
static double playtime_step(double now)
{
	char day[16];
	pt_today(day, sizeof day);
	if (!pt_day[0]) pt_load();
	if (strcmp(day, pt_day)) { strcpy(pt_day, day); pt_used = 0; pt_warned = 0; pt_dirty = 1; }	/* midnight: a new day's time */
	int limit = pt_limit();
	pid_t game = pid_of("/run/banana/game.pid");
	if (!game || limit <= 0) {
		if (pt_dirty) pt_save();
		pt_tick = 0; pt_game = 0; pt_close_at = 0; pt_closing = 0;
		return -1;
	}
	if (game != pt_game) { pt_game = game; pt_warned = 0; }	/* a new game: told again how long it has */
	if (pt_tick > 0) {
		double d = now - pt_tick;
		if (d > 0 && d < 120) { pt_used += d; pt_dirty = 1; }	/* (a longer gap: not time played) */
	}
	pt_tick = now;
	if (pt_dirty && now - pt_saved_at >= 60) { pt_save(); pt_saved_at = now; }
	double left = limit * 60.0 - pt_used;
	if (left > 0) {
		char w[32];
		if (left <= 60 && !(pt_warned & 2)) { pt_warned |= 3; pt_notice("left 1"); }
		else if (left <= 600 && !(pt_warned & 1)) {
			pt_warned |= 1;
			snprintf(w, sizeof w, "left %d", (int)((left + 59) / 60));
			pt_notice(w);
		}
		double next = left > 600 ? left - 600 : left > 60 ? left - 60 : left;
		return next < 60 ? next : 60;
	}
	pid_t pg = getpgid(game);
	if (pt_closing != game) {
		/* the end: saved and closed */
		pt_save(); pt_saved_at = now;
		pt_notice("up");
		sleep_log("Parental controls: today's %d min played: the game saved and closed", limit);
		double wait;
		game_save_quit(game, pg, &wait);
		pt_closing = game;
		pt_close_at = now + wait;
		return 1;
	}
	if (now >= pt_close_at) {
		/* it didn't quit in time: as a shutdown would end it */
		sleep_log("Parental controls: the game hasn't quit: stopped");
		kill(pg > 0 ? -pg : game, SIGTERM);
		pt_close_at = now + 5;
		return 5;
	}
	return pt_close_at - now;
}

static void sleep_poweroff(pid_t game, pid_t pg, double asleep)
{
	sleep_log("asleep %.0f min: the game saved, then shutting down (poweroff_after_sleep_minutes)", asleep / 60);
	backlights_power(0);
	mark_powering_off();
	if (game) {
		/* quiet: the game runs again for a moment to save. The levels kept first (the next boot restores them), then
		 * the volume down; not Bluetooth headphones, whose own volume would stay down */
		char mixer[64];
		read_str("/run/banana/mixer", mixer, sizeof mixer);
		if (strncmp(mixer, "bluealsa", 8)) {
			char *store[] = { "alsactl", "-f", "/data/banana/asound.state", "store", NULL };
			run(store);
			char *mute[] = { "/usr/libexec/banana/volume", "set", "0", NULL };
			run(mute);
		}
		char rom[1024];
		game_rom(game, rom, sizeof rom);
		double wait;
		struct timespec asked;	/* the resume state must be newer than this to count as this save's */
		clock_gettime(CLOCK_REALTIME, &asked);
		asked.tv_sec -= 1;	/* (a filesystem's timestamps may be coarser than the clock) */
		const char *emu = game_save_quit(game, pg, &wait);
		if (game_gone(game, wait)) {
			int ds = emu && (!strcmp(emu, "superdrastic") || !strcmp(emu, "bananads"));
			/* SuperDrastic quits after 5 s whether or not DraStic wrote the state, and BananaDS when it can't
			 * write it: then an older resume state (or none) is all there is, and the next boot mustn't start the
			 * game from it as if it were this one (review 0.4.3: resume-boot was written either way) */
			char rs[1400];	/* (bf_resume's size and more) */
			struct stat st;
			if (emu && rom[0]) resume_state_path(emu, rom, rs, sizeof rs); else rs[0] = 0;
			if (rs[0] && (stat(rs, &st) || st.st_mtim.tv_sec < asked.tv_sec)) {
				sleep_log("%s quit without a new resume state (%s): not started again at the next boot", emu, rs);
				emu = NULL;
			}
			if (emu && rom[0]) {
				FILE *f = fopen("/data/banana/resume-boot.new", "w");
				if (f) {
					fprintf(f, "rom=%s\nemulator=%s\n", rom, emu);
					fflush(f);
					fsync(fileno(f));
					fclose(f);
					rename("/data/banana/resume-boot.new", "/data/banana/resume-boot");
				}
				sleep_log("%s saved %s: it starts again at the next boot", emu, rom);
			}
			/* (after resume-boot, which the menu, back from the game by now, also reads before it syncs: nds-saves
			 * reads both saves and syncs the card twice, and resume-boot waited behind that) */
			if (ds) nds_played(rom);
		} else sleep_log("the game hasn't quit after %.0f s: shutting down anyway", wait);
	}
	backlights_power(0);
	shutdown_now("asleep too long");
	for (;;) pause();	/* init is shutting down: nothing more to do (not a sleep again with the lid shut) */
}

static void suspend_now(const char *why)
{
	/* (stopping: a TERM the loop took while it was busy, the stop next: no sleep before it) */
	if (powering_off() || stopping) { static int told; if (!told++) say("no sleep (%s): shutting down", why); return; }
	term_to_loop = 0;	/* (a TERM while asleep or dark: gone at once, see on_term) */
	double t0 = mono();
	/* the panels dark first: the pre-sleep hooks (Wi-Fi down and its driver unloaded, Bluetooth down) take ~2 s on the
	 * RG DS Plus, and the panels stayed lit that long with the lid shut. The wake lights them again (below: the lid
	 * open, or dark while charging) */
	backlights_power(0);
	lid_held = 0;
	in_sleep = 1; away_update();	/* (#338: from here to the wake, no play time) */
	pid_t game = pid_of("/run/banana/game.pid");
	pid_t pg = game ? getpgid(game) : 0;
	if (pg > 0) game_signal(game, pg, SIGSTOP);	/* DraStic's dynarec mustn't run on while the clocks drop (ROCKNIX's finding) */
	hooks("pre", 0);
	sync();
	if (sleep_fallback > 1) sleep_fallback = 1;	/* deep again (devices one at a time), see sleep_fallback */
	sleep_mode();
	int cycles = 0, rtc_wakes = 0, failures = 0, dark = 0, dark_active = 0, dark_lid = 0;
	double asleep = 0, dark_from = 0, led_at = 0;
	int dark_cap = -1;	/* the battery when the dark state began (a charger that can't keep up: it falls from there) */
	const char *woke = "?";
	/* the lid's sleeps ("lid closed", "lid still closed", "lid closed, the download done"): the lid looked at again
	 * before each suspend, below */
	int by_lid = !strncmp(why, "lid", 3);
	/* Power off after sleeping: the wall clock's deadline (it goes on while asleep), from the first real sleep */
	time_t off_at = 0;
	for (;;) {
		/* a shutdown begun meanwhile (rcK, while dark on the charger or awake for the battery check): awake, so the
		 * game, paused, gets its SIGTERM and writes its saves */
		if (powering_off()) { woke = "shutting down"; break; }
		/* charging: no suspend, which turns the charging light off (it is a PWM LED, and the PWM stops in suspend).
		 * Dark and awake instead, the game still paused, until the lid opens or the power button is pressed (back as
		 * from a sleep), or the charger is pulled out (then a real sleep). Since 0.4.2 a power-button sleep too, not
		 * only the lid's (#8: the light went out when the handheld was put to sleep on the charger). */
		if (charger_online()) {
			dark_active = 1;
			/* (no Power off after sleeping here: nothing drains, the charging light would go out, and the handheld is
			 * picked up charged; unplugged, the deadline starts at the real sleep) */
			off_at = 0;
			if (!dark) {
				dark = 1; dark_from = mono(); dark_lid = lid_closed; dark_cap = battery_capacity();
				backlights_power(0);
				inputs_grab(1);
				sleep_log("%s while charging: dark and awake, so the charging light stays on%s", why, game ? ", game paused" : "");
			}
			if (mono() >= led_at) {
				leds_update(); led_at = mono() + 10;	/* (it goes out when the battery is full) */
				/* a charger too weak for the handheld: shut down cleanly before the battery is empty. Only once the
				 * level has fallen since the dark state began: a low battery on a good charger (plugged in at 4%, the
				 * lid shut) charges, and shutting down then cut the game and the charging light for nothing */
				int cap = battery_capacity();
				if (cap >= 0 && cap <= cfg.sleep_poweroff_pct && dark_cap >= 0 && cap < dark_cap) {
					sleep_log("dark on the charger, but the battery is down to %d%%: shutting down", cap);
					inputs_grab(0);
					if (pg > 0) game_signal(game, pg, SIGCONT);	/* the game gets SIGTERM next, to write its saves */
					shutdown_now("battery empty while charging");
					return;
				}
			}
			/* the power button wakes it, as from a sleep; with the lid shut it doesn't (a sleep goes back to
			 * sleep then: a press in a bag mustn't run the game) */
			if (power_pressed(500)) { read_lid(); if (!(lid_closed && cfg.lid_sleep)) { woke = "power button"; break; } }
			read_lid();
			if (dark_lid && !lid_closed) { woke = "lid opened"; break; }
			if (!dark_lid && lid_closed) dark_lid = 1;	/* shut meanwhile: opening it wakes too */
			continue;
		}
		/* unplugged after dark while charging: measure "ms to suspend" from unplug, not from dark entry */
		if (dark_active) { dark_active = 0; t0 = mono(); }
		/* the RTC alarm: the sooner of the battery check and the deadline (passed: woken for it, or anything else
		 * after it with the lid shut, and the game is saved and the handheld shut down). One reading of the clock for
		 * the check and the alarm: read again for the alarm, a second that ticked over in between gave an alarm of 0 s,
		 * which is none, and the handheld slept past the deadline and the battery check until someone woke it */
		time_t now = time(NULL);
		if (cfg.poweroff_after_min > 0 && !off_at) off_at = now + (time_t)(cfg.poweroff_after_min * 60 + 0.5);
		if (off_at && now >= off_at) {
			if (dark) inputs_grab(0);
			sleep_poweroff(game, pg, asleep);
			return;
		}
		/* a sleep the lid started: the lid as it is now, just before the suspend. Opened again while the hooks took
		 * Wi-Fi down (a second or more), its edge has gone by when the SoC suspends, and nothing but the power button
		 * would wake it, the panels going dark under the user's eyes; its event is drained after the wake, so it is
		 * read here. Open: awake as from a sleep (the game goes on, the post hooks bring Wi-Fi back) */
		if (by_lid) {
			read_lid();
			if (!lid_closed) {
				sleep_log("lid opened again before the suspend (%s): awake", why);
				woke = "lid opened before the suspend";
				break;
			}
		}
		int secs = (int)(cfg.sleep_check_hours * 3600);
		if (off_at && (secs <= 0 || off_at - now < secs)) secs = (int)(off_at - now);	/* (>= 1: checked above) */
		time_t alarm = rtc_alarm(secs);
		double t_in = mono();
		struct timespec b0, b1;
		clock_gettime(CLOCK_BOOTTIME, &b0);	/* BOOTTIME counts the time asleep, MONOTONIC doesn't */
		if (cycles == 0 && failures == 0) sleep_log("sleep (%s): %.0f ms to suspend%s", why, (t_in - t0) * 1000, game ? ", game paused" : "");
		rec_flush();	/* (the recording on the card before the sleep) */
		drain_inputs();	/* clear pre-suspend events so an earlier KEY_POWER is not misattributed on wake */
		read_lid();
		int lid_at_sleep = lid_closed;
		int r = write_file("/sys/power/state", "mem");
		int err = errno;
		clock_gettime(CLOCK_BOOTTIME, &b1);
		/* the RTC clears wakealarm when the alarm fires: set before, empty now, is the battery check's wake */
		char pending[32];
		read_str("/sys/class/rtc/rtc0/wakealarm", pending, sizeof pending);
		int rtc_fired = alarm && (!pending[0] || time(NULL) >= alarm);
		rtc_alarm(0);
		if (r) {
			/* it didn't suspend: devices one at a time, then the lighter s2idle, then give up and blank the panels.
			 * Already one at a time (an earlier sleep failed): that once more before s2idle */
			failures++;
			int again = sleep_fallback < 2 && failures <= 2, safer = sleep_fallback == 0 || failures >= 2;
			sleep_log("suspend failed (%s)%s", strerror(err), !again ? "" : safer ? ": trying the safer way" : ": trying again");
			if (again) { if (safer) sleep_fallback++; sleep_mode(); usleep(200000); continue; }
			woke = "failed";
			if (lid_closed) backlights_power(0);	/* can't sleep: at least dark until the lid opens */
			/* ...and not tried again every 5 s with the lid still shut. (Only with it shut: set after a failed sleep by
			 * the power button, lid open, nothing took it back - the lid's opening after a sleep is read below, not
			 * as an event - and "lid still closed" never slept again: a lid shut during a download stayed awake) */
			if (lid_closed) lid_retry_off = 1;
			break;
		}
		cycles++;	/* the suspends that happened: a failed one doesn't count as "slept again" */
		asleep += (b1.tv_sec - b0.tv_sec) + (b1.tv_nsec - b0.tv_nsec) / 1e9;
		failures = 0;	/* it slept: a sleep again (the battery check, the lid still shut) starts from deep */
		if (sleep_fallback > 1) { sleep_fallback = 1; sleep_mode(); }
		/* why it woke: the battery check's alarm, or someone (lid, power button) */
		if (rtc_fired) {
			rtc_wakes++;
			int pct = battery_discharging_pct();
			if (pct >= 0 && pct <= cfg.sleep_poweroff_pct) {
				sleep_log("battery check: %d%% after %.1f h asleep: shutting down", pct, asleep / 3600);
				if (pg > 0) game_signal(game, pg, SIGCONT);	/* the game gets SIGTERM next, to write its saves */
				shutdown_now("battery empty while asleep");
				return;
			}
			continue;	/* enough battery: back to sleep at once */
		}
		read_lid();
		if (lid_closed && cfg.lid_sleep) { woke = "lid shut"; continue; }	/* not meant: back to sleep */
		woke = (lid_at_sleep && !lid_closed) ? "lid opened" : NULL;
		break;
	}
	/* awake: the game and the menu first. From here on back to the loop (a TERM now: the recording written out there) */
	term_to_loop = 1;
	double t_wake = mono();
	/* the panels on when the lid is open: dark while charging, or dark from a lid shut with lid_sleep off before a
	 * power-button sleep (the lid-open event that would light them is drained below) */
	if (dark) inputs_grab(0);	/* the buttons and touchscreens shared again */
	if (dark || !lid_closed) backlights_power(!lid_closed);
	if (pg > 0) game_signal(game, pg, SIGCONT);
	pid_t ui = ui_pid();
	if (ui && !game) kill(ui, SIGUSR1);	/* draws both panels again (the clock and the battery moved on) */
	double t_back = mono();
	undim();
	hooks("post", 1);
	panel_off_again();
	/* drain evdev after wake so the wake press is not handled as a new sleep request. Draining also drops the
	 * lid-open event, so the lid's state is read from the kernel above ("lid opened" takes precedence when the lid
	 * was shut at sleep). Otherwise, "power button" means a KEY_POWER event was observed on /dev/input between the
	 * pre-suspend drain and this post-wake drain — evidence of a press around the wake, not kernel IRQ proof of
	 * wake causation (a press just before freeze, right after wake, or from an external HID keyboard also emits
	 * KEY_POWER, while a hardware pwrkey wake that delivers no evdev KEY_POWER logs "other"). */
	int woke_power = drain_inputs();
	if (!woke) woke = woke_power ? "power button" : "other";
	in_sleep = 0;	/* (read_lid ends the time away when the lid is open: #338) */
	read_lid();
	if (!lid_closed) lid_retry_off = 0;	/* (the lid's opening was drained above: what its event would have done) */
	/* a sleep the menu asked for half a second before this one began (Power > Sleep, then the lid shut at once) is
	 * this sleep: left pending, it put the handheld back to sleep the moment the lid opened */
	menu_sleep_at = 0;
	leds_update();
	if (headphones_in() != headphones) { headphones = !headphones; if (!sound_child) audio_route(); }	/* (else sound_poll routes) */
	ignore_power_until = mono() + 1.0;
	power_down = 0;
	last_input = mono();
	if (dark) sleep_log("dark while charging for %.0f s", t_wake - dark_from);
	sleep_log("awake (%s) after %.0f s asleep%s%s, game and menu back %.1f ms after the kernel", woke, asleep,
		rtc_wakes ? ", battery checked" : "", cycles - rtc_wakes > 1 ? ", slept again with the lid shut" : "",
		(t_back - t_wake) * 1000);
}

static void shutdown_now(const char *why)
{
	term_to_loop = 0;	/* (a TERM during its wait for the game: gone at once) */
	say("shutting down (%s)", why);
	shutting_down = 1;
	rec("power", "shutting down (%s)", why);
	rec_flush();
	mark_powering_off();
	pid_t game = pid_of("/run/banana/game.pid");
	if (game) {
		pid_t pg = getpgid(game);
		char rom[1024] = "";
		if (pg > 0 && (pgrp_member(pg, "drastic") || pgrp_member(pg, "bananads"))) game_rom(game, rom, sizeof rom);
		kill(pg > 0 ? -pg : game, SIGTERM);	/* let the emulator write its saves */
		/* The game's launcher is the pid waited for, and it leaves after the emulator does: SuperDrastic's own save
		 * takes up to 4 s, and run-drastic's launcher holds back its second TERM for 5, so 5 s ended this wait just
		 * as a save finished (the shutdown went on, nds-saves was never told, and rcK's TERM to the group came a
		 * second one: SuperDrastic's launcher sends SIGUSR1 again for each, and its second quits mid-save). The
		 * same 6 s as rcK's wait (#477); one still there then is killed here, so rcK has no game left to TERM again. */
		for (int i = 0; i < 60 && kill(game, 0) == 0; i++) usleep(100000);
		if (kill(game, 0) == 0) {
			say("the game still running 6 s after SIGTERM: killed");
			kill(pg > 0 ? -pg : game, SIGKILL);
		} else nds_played(rom);
	}
	sync();
	/* busybox init runs /etc/init.d/rcK (unmount, sync) on SIGUSR2 = poweroff */
	if (kill(1, SIGUSR2)) reboot(RB_POWER_OFF);
}

static double save_volume_at, save_backlight_at;	/* debounced: written a moment after the last key */

/* ---- sound: which card plays ----------------------------------------------------------------------------------- */
static int card_codec = -1, card_speaker = -1, card_play = 0;	/* rk817; aw88166 (RG DS Plus only); the one playing */
#define BT_AUDIO_DIR "/run/banana/bt"
static char bt_mac[18], bt_pcm[160];	/* Bluetooth headphones playing now ("" none): their address, bluez-alsa's PCM */

/* the bluetooth script's /run/banana/bt/audio: "<MAC> <PCM path>" while A2DP headphones are connected */
static int bt_audio_read(void)
{
	char mac[32] = "", pcm[160] = "";
	FILE *f = fopen(BT_AUDIO_DIR "/audio", "r");
	if (f) {
		if (fscanf(f, "%31s %159s", mac, pcm) != 2) mac[0] = pcm[0] = 0;
		fclose(f);
	}
	/* AA:BB:CC:DD:EE:FF, and a path with nothing ALSA's configuration would read as its own */
	int ok = strlen(mac) == 17 && strncmp(pcm, "/org/bluealsa/", 14) == 0;
	for (int i = 0; ok && i < 17; i++) ok = i % 3 == 2 ? mac[i] == ':' : isxdigit((unsigned char)mac[i]);
	for (char *c = pcm; ok && *c; c++) ok = isalnum((unsigned char)*c) || *c == '/' || *c == '_';
	if (!ok) mac[0] = pcm[0] = 0;
	snprintf(bt_mac, sizeof bt_mac, "%s", mac);
	snprintf(bt_pcm, sizeof bt_pcm, "%s", pcm);
	return bt_mac[0] != 0;
}

/* the cards by what they are, from /proc/asound/cards (" 0 [rk817hp ]: simple-card - rk817_hp") */
static void audio_find_cards(void)
{
	FILE *f = fopen("/proc/asound/cards", "r");
	if (!f) return;
	char ln[256];
	while (fgets(ln, sizeof ln, f)) {
		int n;
		if (sscanf(ln, " %d [", &n) != 1) continue;
		for (char *c = ln; *c; c++) *c = (char)tolower((unsigned char)*c);
		if (strstr(ln, "aw88166")) card_speaker = n;
		else if (strstr(ln, "rk817") && card_codec < 0) card_codec = n;
	}
	fclose(f);
	/* a card that isn't the rk817 or the aw88166 (a USB sound card alone): the first one; none at all stays -1 */
	if (card_codec < 0 && card_speaker < 0) {
		FILE *g = fopen("/proc/asound/cards", "r");
		char ln[256];
		int n;
		while (g && fgets(ln, sizeof ln, g)) if (sscanf(ln, " %d [", &n) == 1) { card_codec = n; break; }
		if (g) fclose(g);
	}
}

static void audio_route(void)
{
	int bt = bt_audio_read();
	/* Bluetooth headphones being called back (after a wake, or a codec change: the bluetooth script's bt/hold) and
	 * not back yet: the codec with no speaker on it (the RG DS's amplifier switched off; on the Plus the rk817 drives
	 * only the jack), so a game plays on at its pace, through a real device's clock, and nothing comes out loud */
	int hold = !bt && access(BT_AUDIO_DIR "/hold", F_OK) == 0;
	card_play = card_speaker >= 0 && !headphones && !hold ? card_speaker : card_codec;
	rec("audio", "sound to the %s", card_play < 0 ? "null device (no card)" : card_play == card_speaker ? "speakers" : headphones ? "headphones" : "codec");
	/* the RG DS: one card, whose HP output feeds both the jack and the speaker amplifier; the amplifier is the card's
	 * "Internal Speakers Switch" (a pin switch), off while headphones are in, or the speakers play along (#13) */
	if (card_speaker < 0 && card_codec >= 0) {
		char c[16];
		snprintf(c, sizeof c, "%d", card_codec);
		char *argv[] = { "amixer", "-q", "-c", c, "cset", "name=Internal Speakers Switch", headphones || hold ? "off" : "on", NULL };
		run(argv);
	}
	/* The RG DS Plus's aw88166 amplifiers play 48 kHz whatever rate the I2S is set to (measured: 44.1 kHz audio is
	 * taken at 48,150 samples a second, 9% fast and pitched up; 48 kHz at 48,080), so their stream is always opened
	 * at 48 kHz and ALSA converts. Without it DraStic's 44.1 kHz ran its audio ring dry (stutter, crackles). The
	 * slave is pinned to S16 stereo 48 kHz so every open gets the same stream instead of renegotiating it.
	 *
	 * The same pin for capture, which is the microphone every DS game records through: playback and capture of one
	 * card share its I2S DAI, and the rockchip-i2s-tdm driver marks that DAI symmetric_rate (the RG DS's single
	 * rk817 card; the RG DS Plus's rk817 while headphones are in), so the second stream's hw_params is refused when
	 * its rate differs from the first's. The DS emulators play at 48 kHz but open the mic at 44.1 kHz, so the
	 * capture never started whatever bananad set the gains to (a standalone arecord, with no playback running, was
	 * fine). Pinning the capture's slave to 48 kHz makes the emulator's 44.1 kHz capture run at the playback's
	 * rate, ALSA's plug resampling it, and the two streams agree. */
	char play[256], cap[160];
	/* the speakers, through the speaker EQ (banana-ui's ALSA plugin, ui/src/eq): a tiny speaker's peaks and dips
	 * evened out, in each program's own audio thread, after plug has made the sound S16 stereo 48 kHz. It reads
	 * /run/banana/speaker-eq, which Settings writes, every 10 ms: a change is heard at once, and no
	 * file passes the sound through untouched. Never the headphones or Bluetooth: the profile is the speakers'.
	 * (A build without the plugin, or one missing from the image: the plain route, no EQ.) The plugin is named by its
	 * path in the config, so a program with its own libasound (a port's, whose plugin folder may be elsewhere) finds
	 * it too instead of failing to open the speakers. */
	static const char eq_lib[] = "/usr/lib/alsa-lib/libasound_module_pcm_banana_eq.so";
	const int speakers = !bt && !hold && card_play >= 0 && (card_play == card_speaker || (card_speaker < 0 && !headphones));
	const int eq = speakers && access(eq_lib, R_OK) == 0;
	/* Bluetooth headphones first: bluez-alsa's PCM plugin (A2DP), plug converting the rest; the microphone stays the
	 * rk817's */
	if (bt)
		snprintf(play, sizeof play, "{ type plug slave.pcm { type bluealsa device \"%s\" profile \"a2dp\" } }", bt_mac);
	else if (eq)
		snprintf(play, sizeof play, "{ type plug slave { pcm { type banana_eq slave.pcm \"hw:%d\" } format S16_LE channels 2 rate 48000 } }", card_play);
	else if (card_play >= 0)
		snprintf(play, sizeof play, "{ type plug slave { pcm \"hw:%d\" format S16_LE channels 2 rate 48000 } }", card_play);
	else
		snprintf(play, sizeof play, "\"null\"");
	if (card_codec >= 0)
		/* (route_policy copy: a program that records one channel - the DS emulators' microphone - gets the left one,
		 * where the microphone is, as it is. The plug's own way is the two channels' average: half the level when the
		 * right one is silent, and nothing at all when it is the left one's mirror, as a differential input's can
		 * be: "the game only hears me when I shout", #14) */
		snprintf(cap, sizeof cap, "{ type plug route_policy copy slave { pcm \"hw:%d\" format S16_LE channels 2 rate 48000 } }", card_codec);
	else
		snprintf(cap, sizeof cap, "\"null\"");
	const char *where = bt ? "Bluetooth headphones" : hold ? "nowhere: Bluetooth headphones being called back"
		: eq ? "speakers, through the speaker EQ" : card_play == card_speaker ? "speakers" : headphones ? "headphones" : "the codec";
	char conf[768];
	int n = snprintf(conf, sizeof conf,
		"# bananad: where sound plays now (%s)\n"
		"%s%s%s"
		"pcm.!default { type asym playback.pcm %s capture.pcm %s }\n",
		where, eq ? "pcm_type.banana_eq { lib \"" : "", eq ? eq_lib : "", eq ? "\" }\n" : "", play, cap);
	/* no card yet (the codec probed late, QEMU): "null" keeps the alias valid instead of a "plughw:-1" that would
	 * fail every later open; the ctl defaults to one, so its line goes only with a real card */
	if (card_play >= 0 && n > 0 && (size_t)n < sizeof conf)
		n += snprintf(conf + n, sizeof conf - (size_t)n, "ctl.!default { type hw card %d }\n", card_play);
	/* snprintf returns what it would have written, not what it did: clamp before the buffer goes to fwrite, or a
	 * truncated (or negative) n would read past conf */
	if (n < 0) n = 0;
	if ((size_t)n >= sizeof conf) n = (int)sizeof conf - 1;
	FILE *f = fopen("/run/banana/asound.conf.new", "w");
	if (f) {
		fwrite(conf, 1, (size_t)n, f);
		fclose(f);
		rename("/run/banana/asound.conf.new", "/run/banana/asound.conf");
	}
	/* the control the volume keys change, for the settings screen's Volume (amixer -c <card> sset <control>) */
	f = fopen("/run/banana/mixer.new", "w");
	if (f) {
		if (bt) fprintf(f, "bluealsa %s\n", bt_pcm);	/* (the volume script: the headphones' own volume) */
		else fprintf(f, "%d %s\n", card_play, strcmp(cfg.mixer, "auto") ? cfg.mixer : card_play == card_speaker ? "PCM" : "Master");
		fclose(f);
		rename("/run/banana/mixer.new", "/run/banana/mixer");
	}
	/* a running RetroArch game panel (banana-ui's command pipe to it) opens its sound again where it plays now: alsa-lib
	 * reads its configuration once per process (Banana's RetroArch patch forgets it on AUDIO_REINIT). The other
	 * players watch the file themselves (banana-ui's sound, SuperDrastic, BananaDS). */
	int rc = open("/run/banana/retroarch.cmd", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	if (rc >= 0) {
		if (write(rc, "AUDIO_REINIT\n", 13) < 0) {}
		close(rc);
	}
	if (bt) say("sound: playback on Bluetooth %s, recording on card %d (48 kHz)", bt_mac, card_codec);
	else say("sound: playback on card %d (%s), recording on card %d (both 48 kHz, the shared DAI's one rate)", card_play,
	    where, card_codec);
}

static void audio_setup(void)
{
	audio_find_cards();
	if (card_codec < 0) { audio_route(); return; }	/* no sound card at all (QEMU): nothing to set */
	char c[16];
	snprintf(c, sizeof c, "%d", card_codec);
	/* the rk817's output path: HP drives both its jack and (on the RG DS) the speaker amplifier */
	char *argv[] = { "amixer", "-q", "-c", c, "sset", "Playback Mux", "HP", NULL };
	run(argv);
	/* the microphone (#14): the rk817's "Master" is the DAC's volume AND the ADC's, and the volume keys set both, so
	 * with the volume down the games heard next to nothing (a card saved at volume 0 recorded at -95 dB, at 43% at
	 * -54 dB). The ADC at 0 dB always (the volume script changes playback only now), and the preamp at mic_gain: a
	 * word from 30 cm reached an RMS of 0.01 at the old 6, 0.08 at 12 (the room's noise 0.012), where the games' and
	 * BananaDS's thresholds expect a voice */
	char *cap[] = { "amixer", "-q", "-c", c, "cset", "name=Master Capture Volume", "255,255", NULL };
	run(cap);
	if (cfg.mic_gain >= 0 && cfg.mic_gain <= 15) {
		char g[8];
		snprintf(g, sizeof g, "%d", cfg.mic_gain);
		char *gain[] = { "amixer", "-q", "-c", c, "sset", "Mic Capture Gain", g, NULL };
		run(gain);
	}
	audio_route();
}

/* ---- the sound at start, without holding up the buttons (#87) ------------------------------------------------
 * alsactl's restore and audio_setup's amixers are programs, and at boot they load from the squashfs while the menu
 * and the GPU's and Wi-Fi's modules come up too: run before the loop, they kept the power and volume keys deaf for
 * the first seconds of the boot animation. A child does them now while the loop takes the buttons; volume steps
 * pressed meanwhile wait for it (a restore after a press would undo the press). (Closed PR #86's, without its wait
 * for the sound in rcS.) */
static int sound_ready, volume_pending;

/* a boot milestone in /run/banana/boot-times, as rcS's mark() writes them (logs/boot.txt) */
static void boot_mark(const char *what)
{
	char up[32] = "";
	read_str("/proc/uptime", up, sizeof up);
	FILE *f = fopen("/run/banana/boot-times", "a");
	if (f) { fprintf(f, "%-28s %6.2f s\n", what, atof(up)); fclose(f); }
}

/* the saved volumes first, then the route: the restore also brings back the speakers' switch as it was last saved
 * (off if headphones were in then), and the route sets it from the jack as it is now */
static void sound_setup(void)
{
	if (access("/data/banana/asound.state", R_OK) == 0) {
		char *argv[] = { "alsactl", "-f", "/data/banana/asound.state", "restore", NULL };
		run(argv);
	}
	audio_setup();
}

static void sound_start(void)
{
	pid_t p = fork();
	if (p == 0) { sound_setup(); _exit(0); }
	if (p < 0) { sound_setup(); sound_ready = 1; return; }	/* (no fork: in line, as before) */
	sound_child = p;
}

static void volume(int dir);
/* the loop's look at the child: done, the route once more from here (the jack, Bluetooth, the cards as this process
 * knows them, whatever changed while it ran), then the volume steps that waited */
static void sound_poll(void)
{
	if (sound_child <= 0) return;
	pid_t r = waitpid(sound_child, NULL, WNOHANG);
	if (r == 0 || (r < 0 && errno == EINTR)) return;	/* still running (any other answer: it is gone, go on) */
	sound_child = 0;
	sound_ready = 1;
	audio_find_cards();
	audio_route();
	boot_mark("bananad: sound ready");
	for (; volume_pending > 0; volume_pending--) volume(1);
	for (; volume_pending < 0; volume_pending++) volume(-1);
}

static void volume(int dir)
{
	if (!sound_ready) { volume_pending += dir; return; }	/* (the sound still being set up: sound_poll) */
	/* the volume script changes the control /run/banana/mixer names, the aw88166's as an attenuation (see it) */
	char step[16];
	snprintf(step, sizeof step, "%d", cfg.volume_step);
	char cmd[96];
	snprintf(cmd, sizeof cmd, "/usr/libexec/banana/volume %s %s 2>/dev/null", dir > 0 ? "up" : "down", step);
	save_volume_at = mono() + 2;
	int pct = -1;
	FILE *p = popen(cmd, "r");	/* (it prints the new level) */
	if (p) {
		if (fscanf(p, "%d", &pct) != 1) pct = -1;
		pclose(p);
	}
	if (pct >= 0) { osd("volume", pct); rec("audio", "volume %d%%", pct); }
}

static void brightness(int dir)
{
	DIR *d = opendir("/sys/class/backlight");
	if (!d) return;
	struct dirent *e;
	int pct = -1;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char p[320], v[32];
		snprintf(p, sizeof p, "/sys/class/backlight/%s/max_brightness", e->d_name);
		int max = read_int(p, 0);
		snprintf(p, sizeof p, "/sys/class/backlight/%s/brightness", e->d_name);
		int cur = read_int(p, 0);
		int step = max * cfg.brightness_step / 100;
		if (step < 1) step = 1;
		int nv = cur + dir * step;
		if (nv < step) nv = step;	/* never fully dark: a black panel looks like a dead one */
		if (nv > max) nv = max;
		snprintf(v, sizeof v, "%d", nv);
		write_file(p, v);
		if (max > 0) pct = nv * 100 / max;
	}
	closedir(d);
	save_backlight_at = mono() + 2;
	if (pct >= 0) { osd("brightness", pct); rec("screen", "brightness %d%%", pct); }
}

/* The two panels' backlights, each its own level (N2): backlight1 lights the top panel (dsi1, DSI-2), backlight0 the
 * bottom one (dsi0, DSI-1), as the device trees of both handhelds have it. The level kept in /data/banana/backlight is
 * "<top> <bottom>" in thousandths of the maximum; a file with one number (before 0.4.2) is both. */
static const char *BL[2] = { "backlight1", "backlight0" };	/* top, bottom */
static void backlight_set_one(int i, int pm)
{
	char p[96], v[32];
	snprintf(p, sizeof p, "/sys/class/backlight/%s/max_brightness", BL[i]);
	int max = read_int(p, 0);
	if (max <= 0) return;
	int nv = (max * pm + 500) / 1000;	/* (rounded both ways: the panels' 1666 steps kept in thousandths, a level
						 * saved and restored at every shutdown no longer creeps down a step each time) */
	if (nv < 1) nv = 1;
	snprintf(p, sizeof p, "/sys/class/backlight/%s/brightness", BL[i]);
	snprintf(v, sizeof v, "%d", nv);
	write_file(p, v);
}
static void backlight_set_pair(int top, int bottom) { backlight_set_one(0, top); backlight_set_one(1, bottom); }
/* a level file ("<top> <bottom>" or one number for both): 0 when it has none */
static int read_pair(const char *path, int *top, int *bottom)
{
	FILE *f = fopen(path, "r");
	if (!f) return 0;
	int n = fscanf(f, "%d %d", top, bottom);
	fclose(f);
	if (n < 1) return 0;
	if (n == 1) *bottom = *top;
	/* one panel's level unusable (a 0 kept while that panel was off): the other's for both, instead of the whole
	 * file ignored and both panels left at the kernel's 50% */
	int okt = *top > 0 && *top <= 1000, okb = *bottom > 0 && *bottom <= 1000;
	if (!okt && okb) *top = *bottom;
	else if (okt && !okb) *bottom = *top;
	return okt || okb;
}
/* a panel's level now, in thousandths of its maximum (-1: no such backlight) */
static int backlight_permille(int i)
{
	char p[96];
	snprintf(p, sizeof p, "/sys/class/backlight/%s/max_brightness", BL[i]);
	int max = read_int(p, 0);
	snprintf(p, sizeof p, "/sys/class/backlight/%s/brightness", BL[i]);
	return max > 0 ? (read_int(p, 0) * 1000 + max / 2) / max : -1;
}

/* the bottom panel's backlight (BL[1], backlight0 on both handhelds). While banana-ui is managing the bottom's idle dim
 * itself (it writes /run/banana/bottom-ui, see ui/src/main.cpp), the menu's own dim leaves that one backlight to it:
 * it would otherwise dim the bottom twice and undo banana-ui's restore. The empty string: no bottom panel (QEMU). */
static void find_bottom_bl(void)
{
	char path[96];
	snprintf(path, sizeof path, "/sys/class/backlight/%s", BL[1]);
	if (access(path, F_OK)) return;
	snprintf(bottom_bl, sizeof bottom_bl, "%s", BL[1]);
	/* published for banana-ui, whose idle timer dims the bottom itself (ui/src/main.cpp) */
	FILE *f = fopen("/run/banana/backlight-bottom.new", "w");
	if (f) {
		fprintf(f, "%s\n", path);
		fclose(f);
		rename("/run/banana/backlight-bottom.new", "/run/banana/backlight-bottom");
	}
	say("bottom panel's backlight: %s", bottom_bl);
}

/* idle in the menu: the panels down to dim_percent of what they were, back at the first press (the levels are
 * remembered here, not saved: the user's brightness is untouched) */
static int dimmed, dim_count;
static char dim_name[4][256];
static int dim_level[4];
static void dim(void)
{
	DIR *d = opendir("/sys/class/backlight");
	if (!d) return;
	struct dirent *e;
	dim_count = 0;
	while ((e = readdir(d)) && dim_count < 4) {
		if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof dim_name[0]) continue;
		if (bottom_bl[0] && !strcmp(e->d_name, bottom_bl) && !access("/run/banana/bottom-ui", F_OK)) continue;
		char p[600], v[32];
		snprintf(dim_name[dim_count], sizeof dim_name[0], "%s", e->d_name);
		snprintf(p, sizeof p, "/sys/class/backlight/%.255s/brightness", dim_name[dim_count]);
		int cur = read_int(p, -1);
		if (cur < 0) continue;
		dim_level[dim_count++] = cur;
		int nv = cur * cfg.dim_pct / 100;
		if (nv < 1) nv = 1;
		snprintf(v, sizeof v, "%d", nv);
		write_file(p, v);
	}
	closedir(d);
	dimmed = dim_count > 0;
	if (dimmed) rec("screen", "dimmed to %d%%", cfg.dim_pct);
	/* the level before dimming, for the settings screen (opened by the press that undims) */
	if (dimmed) {
		/* (dim_level is per backlight already; the pair, top and bottom, from those levels before dimming) */
		int lv[2] = { -1, -1 };
		for (int k = 0; k < dim_count; k++)
			for (int i = 0; i < 2; i++)
				if (!strcmp(dim_name[k], BL[i])) {
					char p[96];
					snprintf(p, sizeof p, "/sys/class/backlight/%s/max_brightness", BL[i]);
					int max = read_int(p, 0);
					if (max > 0) lv[i] = dim_level[k] * 1000 / max;
				}
		/* (fopen, not write_file: that one opens without O_CREAT, for sysfs, and this file is new each time: never
		 * written, rcK saved the dimmed level as the user's at every shutdown during a dim, 30% less each time: the
		 * black screens of 0.5.0-beta.3) */
		if (lv[0] > 0) {
			FILE *f = fopen("/run/banana/dim", "w");
			if (f) { fprintf(f, "%d %d\n", lv[0], lv[1] > 0 ? lv[1] : lv[0]); fclose(f); }
			else say("dim: /run/banana/dim not written: %s", strerror(errno));
		}
	}
}
static void undim(void)
{
	if (!dimmed) return;
	for (int i = 0; i < dim_count; i++) {
		char p[600], v[32];
		snprintf(p, sizeof p, "/sys/class/backlight/%.255s/brightness", dim_name[i]);
		snprintf(v, sizeof v, "%d", dim_level[i]);
		write_file(p, v);
	}
	dimmed = 0;
	unlink("/run/banana/dim");
	rec("screen", "undimmed");
}

/* A saved level under 5% (in thousandths) is never one a person chose: the Settings rows go down to 10% and F + volume
 * to one brightness step; under it the panels look black, as if dead. Such a level (a dim saved as the user's, 0.5.0
 * beta.3's black screens after a reboot) comes back as 50%. */
#define BL_FLOOR_PM 50
static int bl_sane(int pm) { return pm < BL_FLOOR_PM || pm > 1000 ? 500 : pm; }
static void save_settings(double now)
{
	if (save_backlight_at > 0 && now >= save_backlight_at) {
		save_backlight_at = 0;
		int t = backlight_permille(0), b = backlight_permille(1);
		if (t >= BL_FLOOR_PM && (b <= 0 || b >= BL_FLOOR_PM)) {
			FILE *f = fopen("/data/banana/backlight", "w");
			if (f) { fprintf(f, "%d %d\n", t, b > 0 ? b : t); fclose(f); }
		}
	}
	if (save_volume_at > 0 && now >= save_volume_at) {
		save_volume_at = 0;
		char *argv[] = { "alsactl", "-f", "/data/banana/asound.state", "store", NULL };
		run(argv);
	}
}

static void restore_settings(void)
{
	int t, b;
	if (read_pair("/data/banana/backlight", &t, &b)) backlight_set_pair(bl_sane(t), bl_sane(b));
	/* started again while the panels were dimmed (/run/banana/dim: the levels before): undimmed, as the last one would */
	if (read_pair("/run/banana/dim", &t, &b)) { backlight_set_pair(bl_sane(t), bl_sane(b)); unlink("/run/banana/dim"); }
}

/* ---- the LEDs -------------------------------------------------------------------------------------------------- */
/* the LED whose name ends in :<function> (green:power, red:status, amber:charging), "" if none */
static void led_path(const char *function, char *out, size_t n)
{
	out[0] = 0;
	DIR *d = opendir("/sys/class/leds");
	if (!d) return;
	struct dirent *e;
	size_t fl = strlen(function);
	while ((e = readdir(d))) {
		size_t l = strlen(e->d_name);
		if (l > fl && e->d_name[l - fl - 1] == ':' && !strcmp(e->d_name + l - fl, function)) {
			snprintf(out, n, "/sys/class/leds/%s", e->d_name);
			break;
		}
	}
	closedir(d);
}

static void led_write(const char *led, const char *file, const char *v)
{
	if (!led[0]) return;
	char p[400];
	snprintf(p, sizeof p, "%s/%s", led, file);
	write_file(p, v);
}

/* one LED: off, on, blinking (the kernel's timer trigger) or following a trigger (the charger's) */
static void led_set(const char *led, const char *how, int level)
{
	char v[16];
	snprintf(v, sizeof v, "%d", level);
	if (!strcmp(how, "off")) { led_write(led, "trigger", "none"); led_write(led, "brightness", "0"); }
	else if (!strcmp(how, "on")) { led_write(led, "trigger", "none"); led_write(led, "brightness", v); }
	else if (!strcmp(how, "blink")) {
		led_write(led, "trigger", "timer");
		led_write(led, "delay_on", "500");
		led_write(led, "delay_off", "500");
		led_write(led, "brightness", v);
	} else { led_write(led, "trigger", how); led_write(led, "brightness", v); }
}

/* the battery: its directory under /sys/class/power_supply, capacity and whether it charges */
static int battery_state(char *name, size_t n, int *pct, int *charging)
{
	DIR *d = opendir("/sys/class/power_supply");
	if (!d) return 0;
	struct dirent *e;
	int found = 0;
	while (!found && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char p[320], s[32];
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/type", e->d_name);
		read_str(p, s, sizeof s);
		if (strcmp(s, "Battery")) continue;
		snprintf(name, n, "%s", e->d_name);
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/capacity", e->d_name);
		*pct = read_int(p, -1);
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/status", e->d_name);
		read_str(p, s, sizeof s);
		*charging = !strcmp(s, "Charging");
		found = 1;
	}
	closedir(d);
	return found;
}

/* a charger plugged in: a power supply that isn't the battery (USB, Mains) and is online. The battery's own status is
 * no use for the charging LED: the rk817's gauge says "Charging" only for a moment after the cable goes in, then
 * "Discharging" or "Not charging" while it still charges (the amber LED on its trigger lit up and went out again) */
static int charger_online(void)
{
	DIR *d = opendir("/sys/class/power_supply");
	if (!d) return 0;
	struct dirent *e;
	int on = 0;
	while (!on && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char p[320], s[32];
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/type", e->d_name);
		read_str(p, s, sizeof s);
		if (!strcmp(s, "Battery")) continue;
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/online", e->d_name);
		on = read_int(p, 0) > 0;
	}
	closedir(d);
	return on;
}

int leds_last = -2;	/* the upper LED's state as last set; -2: set it again */
static int amber_last = -2;	/* the charging LED's, the same way */
static void leds_update(void)
{
	static char green[300], red[300], amber[300];
	static int looked;
	int last = leds_last;
	if (!looked) {
		looked = 1;
		led_path("power", green, sizeof green);
		led_path("status", red, sizeof red);
		led_path("charging", amber, sizeof amber);
	}
	char bat[256] = "";
	int pct = -1, charging = 0;
	if (!battery_state(bat, sizeof bat, &pct, &charging)) pct = 100;
	int plugged = charger_online();
	if (plugged) charging = 1;	/* plugged in counts as charging (see charger_online) */
	int level = cfg.led_brightness;
	/* the upper LED: green, red when low, blinking red when critical (not while charging) */
	int state = level <= 0 ? 0 : (!charging && pct >= 0 && pct <= cfg.led_critical) ? 3 : (!charging && pct >= 0 && pct <= cfg.led_low) ? 2 : 1;
	if (state != last) {
		leds_last = state;
		led_set(green, state == 1 ? "on" : "off", level);
		led_set(red, state == 3 ? "blink" : state == 2 ? "on" : "off", level);
		say("LEDs: battery %d%%%s", pct, charging ? ", charging" : "");
		static const char *const looks[] = { "off", "green", "red", "red blinking" };
		rec("led", "upper %s%s (battery %d%%%s)", looks[state], "", pct, charging ? ", charging" : "");
	}
	/* the lower LED: amber, steady, the whole time the charger is plugged in and the battery isn't full */
	int amber_on = level > 0 && plugged && (pct < 0 || pct < 100);
	if (amber_on != amber_last || last == -2) {
		amber_last = amber_on;
		led_set(amber, amber_on ? "on" : "off", level);
		rec("led", "charging light %s", amber_on ? "on" : "off");
	}
}

/* the kernel's uevents (no udev here): the battery and the charger, and drivers for USB devices plugged in */
static int uevent_open(void)
{
	int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
	if (fd < 0) return -1;
	struct sockaddr_nl a = { .nl_family = AF_NETLINK, .nl_groups = 1 };
	if (bind(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
	return fd;
}

/* a program in the background, not waited for (a double fork: no zombie, SIGCHLD stays default) */
static void spawn_bg(char *const argv[])
{
	pid_t p = fork();
	if (p == 0) {
		if (fork() == 0) { execv(argv[0], argv); _exit(127); }
		_exit(0);
	}
	if (p > 0) while (waitpid(p, NULL, 0) < 0 && errno == EINTR) {}
}

/* a USB or HID device's driver, as udev would load it: the module its MODALIAS names (an Xbox pad's xpad, a USB
 * serial adapter's; a Bluetooth controller's HID driver, hid-nintendo for a Switch Pro controller); the handheld's own
 * hardware is built into the kernel */
static void load_driver(const char *alias)
{
	if (strncmp(alias, "usb:", 4) && strncmp(alias, "hid:", 4)) return;
	char a[256];
	snprintf(a, sizeof a, "%s", alias);
	char *argv[] = { "/sbin/modprobe", "-q", a, NULL };
	spawn_bg(argv);
}

/* the USB devices there before bananad started (a pad plugged in at boot) */
static void load_drivers_present(void)
{
	DIR *d = opendir("/sys/bus/usb/devices");
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char p[320], alias[256];
		snprintf(p, sizeof p, "/sys/bus/usb/devices/%s/modalias", e->d_name);
		FILE *f = fopen(p, "r");
		if (!f) continue;
		if (fgets(alias, sizeof alias, f)) { alias[strcspn(alias, "\n")] = 0; load_driver(alias); }
		fclose(f);
	}
	closedir(d);
}

/* the second SD card: mounted, and its games offered to the library, to match the slot (/usr/libexec/banana/sd2).
 * In the background (a slow card's mount mustn't hold up the power button or sleep), one scan at a time: a card
 * going in sends several uevents. -o: the scan's children don't get the lock's descriptor (its "share restart"
 * starts ksmbd.mountd, which kept the lock for as long as it ran, and every later scan waited forever: the card's
 * games missing until Settings scanned again, #65) */
static void sd2_scan(void)
{
	char *argv[] = { "/bin/sh", "-c", "flock -o /run/banana/sd2.lock /usr/libexec/banana/sd2 scan </dev/null >/dev/null 2>&1 &", NULL };
	run(argv);
}

/* the kernel's uevents: true when one was about the battery or the charger; a device added gets its driver */
static int uevent_read(int fd)
{
	char buf[8192];
	ssize_t n;
	int hit = 0;
	while ((n = recv(fd, buf, sizeof buf - 1, 0)) > 0) {
		buf[n] = 0;
		const char *alias = NULL;
		int add = 0, block = 0, mmc = 0;
		for (char *p = buf; p < buf + n; p += strlen(p) + 1) {
			if (!strcmp(p, "SUBSYSTEM=power_supply")) hit = 1;
			else if (!strcmp(p, "SUBSYSTEM=block")) block = 1;
			else if (!strncmp(p, "DEVNAME=mmcblk", 14)) mmc = 1;
			else if (!strcmp(p, "ACTION=add")) add = 1;
			else if (!strncmp(p, "MODALIAS=", 9)) alias = p + 9;
		}
		if (add && alias) load_driver(alias);
		if (block && mmc) sd2_scan();	/* a card in or out of the second slot (the script looks at what's there) */
	}
	return hit;
}

/* ---- input the idle timers can't hear on devfd ------------------------------------------------------------------
 * The timers count from the last input, and devfd carries only keys and switches: the touchscreen's and the sticks'
 * motion woke bananad 60-200 times a second (open_inputs). But a DS game played with the stylus alone, or a stick
 * alone, isn't idle. Each touchscreen and stick gets a second descriptor that takes only EV_ABS, stamped with the
 * monotonic clock and never polled: quiet_scan() reads what piled up when the timers are looked at, and moves
 * last_input to the newest touch, or the newest time a stick was pushed at least halfway out (not its jitter round
 * the centre; a stick held out counts as now). */
#define QUIET_AXES 4
static const int quiet_axis[QUIET_AXES] = { ABS_X, ABS_Y, ABS_RX, ABS_RY };
static struct quiet { int fd, touch; int lo[QUIET_AXES], hi[QUIET_AXES]; int x, y, down, pend; } quiet[MAXDEV];
static int nquiet;

static int test_bit(const unsigned long *bits, int n) { return (bits[n / (8 * sizeof *bits)] >> (n % (8 * sizeof *bits))) & 1; }

static void quiet_add(const char *path, int touch_only)
{
	if (nquiet >= MAXDEV) return;
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) return;
	struct quiet q = { .fd = fd, .touch = touch_only };
	if (!touch_only) {
		unsigned long abs[(ABS_CNT + 8 * sizeof(long) - 1) / (8 * sizeof(long))] = { 0 };
		unsigned long keys[(KEY_CNT + 8 * sizeof(long) - 1) / (8 * sizeof(long))] = { 0 };
		if (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof abs), abs) < 0) { close(fd); return; }	/* (not an evdev node) */
		ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys);
		q.touch = test_bit(abs, ABS_MT_POSITION_X) || test_bit(keys, BTN_TOUCH);
		int any = q.touch;
		for (int a = 0; a < QUIET_AXES && !q.touch; a++) {
			struct input_absinfo ai;
			if (test_bit(abs, quiet_axis[a]) && !ioctl(fd, EVIOCGABS(quiet_axis[a]), &ai) && ai.maximum > ai.minimum) {
				q.lo[a] = ai.minimum; q.hi[a] = ai.maximum; any = 1;
			}
		}
		if (!any) { close(fd); return; }	/* buttons only: devfd hears them */
		unsigned long types = 1ul << EV_ABS;	/* (EV_SYN always comes; an empty report doesn't) */
		struct input_mask m = { .type = 0, .codes_size = sizeof types, .codes_ptr = (uint64_t)(uintptr_t)&types };
		ioctl(fd, EVIOCSMASK, &m);
		int clk = CLOCK_MONOTONIC;
		ioctl(fd, EVIOCSCLOCKID, &clk);
	}
	quiet[nquiet++] = q;
}

/* a stick at least halfway out */
static int quiet_pushed(const struct quiet *q, int code, int value)
{
	for (int a = 0; a < QUIET_AXES; a++)
		if (quiet_axis[a] == code && q->hi[a] > q->lo[a]) {
			long mid = ((long)q->lo[a] + q->hi[a]) / 2, half = ((long)q->hi[a] - q->lo[a]) / 2;
			return labs((long)value - mid) * 2 > half;
		}
	return 0;
}

/* 1 when it moved last_input on */
static int quiet_scan(void)
{
	double newest = 0, now = mono();
	for (int i = 0; i < nquiet; i++) {
		struct quiet *q = &quiet[i];
		struct input_event ev[64];
		ssize_t r;
		while ((r = read(q->fd, ev, sizeof ev)) > 0)
			for (int k = 0; k < r / (ssize_t)sizeof ev[0]; k++) {
				const struct input_event *e = &ev[k];
				/* (SYN_DROPPED: the buffer overflowed with motion, at its time) */
				int moved = q->touch ? (e->type == EV_ABS || (e->type == EV_SYN && e->code == SYN_DROPPED))
					: (e->type == EV_ABS && quiet_pushed(q, e->code, e->value));
				double t = e->input_event_sec + e->input_event_usec / 1e6;
				if (moved && t > newest) newest = t > now ? now : t;
				/* the recorder: a touch down and its lift, where (the first finger; no position while the on-screen
				 * keyboard is open, /run/banana/keyboard from banana-ui: a password mustn't be read back) */
				if (recst.on && q->touch) {
					if (e->type == EV_ABS && (e->code == ABS_MT_POSITION_X || e->code == ABS_X)) q->x = e->value;
					else if (e->type == EV_ABS && (e->code == ABS_MT_POSITION_Y || e->code == ABS_Y)) q->y = e->value;
					else if (e->type == EV_ABS && e->code == ABS_MT_TRACKING_ID) {
						if (e->value >= 0 && !q->down) { q->down = 1; q->pend |= 1; }
						else if (e->value < 0 && q->down) { q->down = 0; q->pend |= 2; }
					} else if (e->type == EV_SYN && e->code == SYN_REPORT && q->pend) {
						int typing = access("/run/banana/keyboard", F_OK) == 0;
						for (int b = 1; b <= 2; b <<= 1) {
							if (!(q->pend & b)) continue;
							if (typing) rec_at(t, "touch", "%s (keyboard open: where not recorded)", b == 1 ? "down" : "up");
							else rec_at(t, "touch", "%s %d,%d", b == 1 ? "down" : "up", q->x, q->y);
						}
						q->pend = 0;
					}
				}
			}
		for (int a = 0; a < QUIET_AXES && !q->touch; a++) {
			struct input_absinfo ai;
			if (q->hi[a] > q->lo[a] && !ioctl(q->fd, EVIOCGABS(quiet_axis[a]), &ai) && quiet_pushed(q, quiet_axis[a], ai.value)) newest = now;
		}
	}
	if (newest <= last_input) return 0;
	last_input = newest;
	return 1;
}

/* The buttons bananad follows from press to release (power: held 2 s shuts down; F: the volume keys change the
 * brightness; Select: the recorder's marker), after the devices were opened again: an event that came between the last
 * read and the close went with the old descriptors (the 0.2 s the loop waits for a new node, mostly). A release lost
 * that way left the button "held": a tap of the power button as a pad connected, or as a port's virtual pad
 * (gptokeyb's uinput device) came or went, shut the handheld down 2 s later. So what the kernel says is held now
 * (EVIOCGKEY) takes a button bananad still has down back up; the tap itself is dropped, no sleep from it.
 * (Only asked while one is down: the ioctl also empties the descriptor's queue of key events.) */
static const char *test_keys;	/* tests (tests/sleep-test.sh): the codes of the keys held now from this file, not the kernel */
static void read_held(void)
{
	if (!power_down && !fn_held && !sel_down) return;
	int known = 0, power = 0, fn = 0, sel = 0;
	if (test_keys) {
		FILE *f = fopen(test_keys, "r");
		if (!f) return;
		known = 1;
		for (int c; fscanf(f, "%d", &c) == 1; ) { power |= c == KEY_POWER; fn |= c == BTN_MODE; sel |= c == BTN_SELECT; }
		fclose(f);
	}
	for (int i = 0; i < ndev && !test_keys; i++) {
		unsigned long keys[(KEY_CNT + 8 * sizeof(long) - 1) / (8 * sizeof(long))] = { 0 };
		if (ioctl(devfd[i], EVIOCGKEY(sizeof keys), keys) < 0) continue;
		known = 1;
		power |= test_bit(keys, KEY_POWER); fn |= test_bit(keys, BTN_MODE); sel |= test_bit(keys, BTN_SELECT);
	}
	if (!known) return;
	if (power_down && !power) { power_down = 0; say("the power button's release was lost while the input devices were opened again: not held"); }
	if (fn_held && !fn) fn_held = 0;
	if (sel_down && !sel) sel_down = 0;
}

static void open_inputs(void)
{
	for (int i = 0; i < ndev; i++) close(devfd[i]);
	ndev = 0;
	for (int i = 0; i < nquiet; i++) close(quiet[i].fd);
	nquiet = 0;
	/* the sleep test's stand-in touchscreen (a FIFO of input_event records with monotonic times) */
	const char *test_touch = getenv("BANANAD_TEST_TOUCH");
	if (test_touch) quiet_add(test_touch, 1);
	DIR *d = opendir("/dev/input");
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d)) && ndev < MAXDEV) {
		if (strncmp(e->d_name, "event", 5)) continue;
		char path[300];
		snprintf(path, sizeof path, "/dev/input/%s", e->d_name);
		int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) continue;
		/* only keys and switches reach us (handle() reads nothing else): the touchscreens' and the sticks' motion during
		 * a game woke bananad 60-200 times a second for nothing. The kernel drops a report left empty, so no wake;
		 * EV_SYN stays, its report is what wakes us for the rest (no EVIOCSMASK, an old kernel: everything, as before) */
		unsigned long types = (1ul << EV_SYN) | (1ul << EV_KEY) | (1ul << EV_SW);
		struct input_mask m = { .type = 0, .codes_size = sizeof types, .codes_ptr = (uint64_t)(uintptr_t)&types };
		ioctl(fd, EVIOCSMASK, &m);
		devfd[ndev++] = fd;
		quiet_add(path, 0);	/* (the flight recorder's touches and sticks: a descriptor of their own, never polled) */
	}
	closedir(d);
	read_lid();
	read_held();
}

/* the game running is a DS one (its command line): its emulator passes the lid on to the game */
static int ds_game(void)
{
	pid_t g = pid_of("/run/banana/game.pid");
	if (!g) return 0;
	char p[64], cmd[512] = "";
	snprintf(p, sizeof p, "/proc/%d/cmdline", (int)g);
	FILE *f = fopen(p, "r");
	if (!f) return 0;
	size_t n = fread(cmd, 1, sizeof cmd - 1, f);
	fclose(f);
	for (size_t i = 0; i < n; i++) if (!cmd[i]) cmd[i] = ' ';
	cmd[n] = 0;
	/* (the launchers exec the emulator: /usr/bin/bananads, superdrastic-run then /data/drastic/drastic) */
	return strstr(cmd, "bananads") || strstr(cmd, "drastic") || strstr(cmd, "run-nds");
}

/* Select held 2 s: a marker in the recording, and the power LED blinked twice to say so (in a game too) */
static void rec_mark(void)
{
	static int marks;
	rec("MARK", "*** marker %d ***", ++marks);
	rec_flush();
	char green[300] = "";
	led_path("power", green, sizeof green);
	if (green[0]) {
		char p[340];
		snprintf(p, sizeof p, "%s/brightness", green);
		for (int i = 0; i < 2; i++) { write_file(p, "0"); usleep(120000); write_file(p, "255"); usleep(120000); }
		leds_last = -2;
		leds_update();
	}
}

static void handle(const struct input_event *e)
{
	double now = mono();
	if (e->type == EV_KEY && (e->value != 2 || e->code == KEY_VOLUMEUP || e->code == KEY_VOLUMEDOWN)) {
		const char *k = key_name(e->code);
		/* (the recorder: not which button while the on-screen keyboard is open, as a touch's place isn't: the
		 * keyboard is typed on with the d-pad and A too, its cursor always starting on the same key, so the buttons'
		 * names in a session file read back as the password. The power and volume keys type nothing) */
		int typing = recst.on && e->code != KEY_POWER && e->code != KEY_VOLUMEUP && e->code != KEY_VOLUMEDOWN &&
			access("/run/banana/keyboard", F_OK) == 0;
		if (typing) rec("button", "%s (keyboard open: which not recorded)", e->value == 1 ? "down" : e->value == 2 ? "held" : "up");
		else if (k) rec("button", "%s %s", k, e->value == 1 ? "down" : e->value == 2 ? "held" : "up");
		else rec("button", "key %d %s", e->code, e->value == 1 ? "down" : e->value == 2 ? "held" : "up");
		if (e->code == BTN_SELECT && e->value != 2) { sel_down = e->value; sel_since = now; sel_marked = 0; }	/* (the loop times the hold) */
	}
	if (e->type == EV_SW && e->code == SW_LID) rec("lid", e->value ? "closed" : "opened");
	if (e->type == EV_SW && e->code == SW_HEADPHONE_INSERT) rec("audio", e->value ? "headphones in" : "headphones out");
	if (e->type == EV_KEY) { last_input = now; undim(); }
	if (e->type == EV_SW && e->code == SW_LID) {
		lid_closed = e->value;
		away_update();	/* (#338: the lid shut is no play time) */
		if (!lid_closed) { if (lid_sleep_at > 0) say("lid opened again before the sleep"); undim(); lid_retry_off = 0; lid_sleep_at = 0; lid_held = 0; }
		/* a DS game: the panels dark now, the sleep 1.5 s later, so the game sees its lid close first (BananaDS and
		 * SuperDrastic read the hall sensor too: its sleep mode, its lid sound); opened before that, no sleep */
		if (lid_closed && cfg.lid_sleep && ds_game()) { lid_sleep_at = now + 1.5; backlights_power(0); say("lid shut in a DS game: asleep in 1.5 s"); }
		else if (lid_closed && cfg.lid_sleep && transfer_hold()) {
			backlights_power(0);
			if (!lid_held) sleep_log("lid closed during a download: dark and awake until it is done");
			lid_held = 1;
		}
		else if (lid_closed && cfg.lid_sleep) suspend_now("lid closed");
		else if (!lid_closed || !cfg.lid_sleep) { backlights_power(!lid_closed); if (!lid_closed) panel_off_again(); }	/* no sleep: at least the panels go dark */
		return;
	}
	if (e->type == EV_SW && e->code == SW_HEADPHONE_INSERT) {
		if (headphones != e->value) { headphones = e->value; if (!sound_child) audio_route(); }	/* (else sound_poll routes) */
		return;
	}
	if (e->type != EV_KEY) return;
	/* a volume key held down: the kernel's autorepeat (gpio-keys-volume's), a step every 150 ms so the level card keeps
	 * up; every other key's repeats mean nothing here */
	if (e->value == 2) {
		static double last_repeat;
		if ((e->code != KEY_VOLUMEUP && e->code != KEY_VOLUMEDOWN) || now - last_repeat < 0.15) return;
		last_repeat = now;
	}
	switch (e->code) {
	case BTN_MODE: fn_held = e->value; break;
	/* (with F held they are RetroArch's own hotkeys: F + L2 rewinds) */
	case BTN_TL2: if (e->value == 1 && !fn_held) ra_button("l2"); break;
	case BTN_TR2: if (e->value == 1 && !fn_held) ra_button("r2"); break;
	case BTN_THUMBL: if (e->value == 1 && !fn_held) ra_button("l3"); break;
	case BTN_THUMBR: if (e->value == 1 && !fn_held) ra_button("r3"); break;
	case BTN_Z:
		/* Back twice within half a second, in a port (run-port's, PortMaster's menu too) or in PICO-8: it quits, as a
		 * shutdown ends it (SIGTERM to its group; run-port stops what the port started). Neither has a quit of
		 * its own that works the same everywhere. Once, in PICO-8's Splore: back to Splore (back_once_at, below) */
		if (e->value == 1) {
			static double back_at;
			pid_t g = pid_of("/run/banana/game.pid"), pg = g ? getpgid(g) : 0;
			int port = g && pg > 0 && pgrp_member(pg, "run-port"), pico8 = g && pg > 0 && pgrp_member(pg, "pico8_64");
			if (!port && !pico8) { back_at = back_once_at = 0; break; }
			if (now - back_at > BACK_TWICE) { back_at = now; if (pico8) back_once_at = now + BACK_TWICE; break; }
			back_at = back_once_at = 0;
			sleep_log("back twice: %s quits", port ? "the port" : "PICO-8");
			kill(-pg, SIGCONT);
			kill(-pg, SIGTERM);
		}
		break;
	case KEY_POWER:
		if (now < ignore_power_until) break;
		if (e->value) { power_down = 1; power_since = now; }
		else if (power_down) { power_down = 0; suspend_now("power button"); }
		break;
	case KEY_VOLUMEUP: if (e->value) { if (fn_held) brightness(1); else volume(1); } break;
	case KEY_VOLUMEDOWN: if (e->value) { if (fn_held) brightness(-1); else volume(-1); } break;
	}
}

/* percent, or -1 when there is no battery or it is charging */
static int battery_discharging_pct(void)
{
	/* (the rk817's gauge says "Discharging" while a charger charges it, see charger_online: plugged in at 2% must not
	 * shut down) */
	if (charger_online()) return -1;
	DIR *d = opendir("/sys/class/power_supply");
	if (!d) return -1;
	struct dirent *e;
	int r = -1;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char p[320], s[32];
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/type", e->d_name);
		read_str(p, s, sizeof s);
		if (strcmp(s, "Battery")) continue;
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/status", e->d_name);
		read_str(p, s, sizeof s);
		if (!strcmp(s, "Discharging")) {
			snprintf(p, sizeof p, "/sys/class/power_supply/%s/capacity", e->d_name);
			r = read_int(p, -1);
		}
		break;
	}
	closedir(d);
	return r;
}

/* the recorder's events from banana-ui (ui/src/recorder.cpp): datagrams "<source>\t<what>" on
 * /run/banana/recorder.sock, copied in as they come (banana-ui sends only while it records, and never waits) */
static int rec_sock_open(void)
{
	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) return -1;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", "/run/banana/recorder.sock");
	unlink(a.sun_path);
	if (bind(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
	return fd;
}
static void rec_sock_read(int fd)
{
	char m[400];
	ssize_t n;
	while ((n = recv(fd, m, sizeof m - 1, 0)) > 0) {
		m[n] = 0;
		for (char *p = m; *p; p++) if ((unsigned char)*p < 32 && *p != '\t') *p = ' ';	/* (a line each, always) */
		const char *src = "menu", *what = m;
		char *tab = strchr(m, '\t');
		if (tab) { *tab = 0; if (tab - m <= 8) src = m; what = tab + 1; }
		rec(src, "%s", what);
	}
}

/* the recorder: the charger plugged in or pulled out (a uevent, and each minute) */
static void rec_charger(void)
{
	static int last = -1;
	if (!recst.on) return;
	int on = charger_online();
	if (on != last) { if (last >= 0 || on) rec("power", on ? "charger in" : "charger out"); last = on; }
}
/* the recorder's look each minute: the battery as its gauge says, Wi-Fi when its state or signal changed */
static void rec_minute(void)
{
	if (!recst.on) return;
	rec_charger();
	DIR *d = opendir("/sys/class/power_supply");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char p[320], s[32] = "", st[32] = "";
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/type", e->d_name);
		read_str(p, s, sizeof s);
		if (strcmp(s, "Battery")) continue;
		#define PS(f) (snprintf(p, sizeof p, "/sys/class/power_supply/%s/" f, e->d_name), p)
		/* (the rk817's gauge has only the averages. One PS() a statement: they share p, and as one call's two
		 * arguments, in the order the compiler chose, the average's path could be the one read for "now" too) */
		int pct = read_int(PS("capacity"), -1), mv = read_int(PS("voltage_avg"), 0), ma = read_int(PS("current_avg"), 0);
		mv = read_int(PS("voltage_now"), mv) / 1000;
		ma = read_int(PS("current_now"), ma) / 1000;
		int t = read_int(PS("temp"), -1000);
		read_str(PS("status"), st, sizeof st);
		#undef PS
		/* (tenths of a degree; the sign by itself: -0.5 C is t / 10 = 0, and was written "0.5 C") */
		if (t > -1000) rec("battery", "%d%% %s, %d mV, %d mA, %s%d.%d C", pct, st, mv, ma, t < 0 ? "-" : "", abs(t) / 10, abs(t) % 10);
		else rec("battery", "%d%% %s, %d mV, %d mA", pct, st, mv, ma);
		break;
	}
	if (d) closedir(d);
	char op[16] = "";
	read_str("/sys/class/net/wlan0/operstate", op, sizeof op);
	int level = 0;
	FILE *f = fopen("/proc/net/wireless", "r");
	char ln[256];
	while (f && fgets(ln, sizeof ln, f)) {
		char ifc[32]; int status; float link, lvl;
		if (sscanf(ln, " %31[^:]: %x %f %f", ifc, &status, &link, &lvl) == 4 && !strcmp(ifc, "wlan0")) level = (int)lvl;
	}
	if (f) fclose(f);
	static char last_op[16] = "?";
	static int last_level = 1000;
	if (strcmp(op, last_op) || abs(level - last_level) >= 5) {
		if (!op[0]) rec("wifi", "no Wi-Fi");
		else if (level) rec("wifi", "%s, signal %d dBm", op, level);
		else rec("wifi", "%s", op);
		snprintf(last_op, sizeof last_op, "%s", op);
		last_level = level;
	}
}

int main(int argc, char **argv)
{
	(void)argc; (void)argv;
	openlog("bananad", LOG_PID, LOG_DAEMON);
	test_lid = getenv("BANANAD_TEST_LID");
	test_keys = getenv("BANANAD_TEST_KEYS");
	load_conf("/etc/banana/bananad.conf");
	load_conf("/data/banana/bananad.conf");
	load_timezone();
	/* the LEDs at the user's level first: everything below (the inputs, alsactl, the mixer, the second card) takes a
	 * while, and the power LED is the first sign the handheld is starting (U-Boot lit it, the kernel kept it on) */
	leds_update();
	unlink("/run/banana/recording");	/* (left by a bananad stopped before: as bananad.conf says now) */
	rec_apply();
	rec("bananad", "started");
	signal(SIGCHLD, SIG_DFL);
	signal(SIGPIPE, SIG_IGN);	/* a game's pipe that closed must not take the daemon with it */
	struct sigaction sa = { 0 };
	sa.sa_handler = on_hup;		/* no SA_RESTART: the loop's wait returns, and the loop reloads */
	sigaction(SIGHUP, &sa, NULL);
	sa.sa_handler = on_term;
	sigaction(SIGTERM, &sa, NULL);
	sigset_t loop_sigs, sigs_before;	/* (the two the loop's wait must not miss, below) */
	sigemptyset(&loop_sigs);
	sigaddset(&loop_sigs, SIGHUP);
	sigaddset(&loop_sigs, SIGTERM);
	mkdir("/run/banana", 0755);
	/* a menu Sleep asked for while bananad wasn't running would otherwise come true at the next, unrelated SIGHUP
	 * (any settings change): dropped */
	unlink("/run/banana/sleep-now");
	find_bottom_bl();	/* which backlight is the bottom one: banana-ui's idle dim owns it */
	mkdir(BT_AUDIO_DIR, 0755);

	int ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	int wd_input = -1, wd_bt = -1;
	if (ino >= 0) {
		wd_input = inotify_add_watch(ino, "/dev/input", IN_CREATE | IN_DELETE);
		/* Bluetooth headphones coming and going (its own folder: nothing else written in /run/banana wakes us) */
		wd_bt = inotify_add_watch(ino, BT_AUDIO_DIR, IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE);
	}
	unlink("/run/banana/bananad-ready");
	open_inputs();
	headphones = headphones_in();
	restore_settings();	/* the backlight */
	audio_find_cards();	/* (the loop's own idea of the cards; the child writes the route) */
	sound_start();		/* the volumes and the route, in a child (above) */
	int uev = uevent_open();
	int recsock = rec_sock_open();	/* (the recorder's events from banana-ui) */
	sd2_scan();	/* a card already in the second slot at boot */
	load_drivers_present();
	leds_update();
	last_input = mono();
	double next_battery = 0, pt_due = -1;	/* pt_due: when Parental controls' play time wants a look (playtime_step) */
	int low_count = 0;
	say("running: lid %s, auto-sleep %g min, %s", cfg.lid_sleep ? "sleeps" : "ignored", cfg.autosleep_min, cfg.mem_sleep);
	/* the power and volume keys heard from here: rcS waits for this before the menu (and its boot animation) starts */
	boot_mark("bananad: buttons live");
	FILE *rf = fopen("/run/banana/bananad-ready", "w");
	if (rf) fclose(rf);

	for (;;) {
		term_to_loop = 1;	/* (again after a sleep or a shutdown_now that came back here) */
		struct pollfd pf[MAXDEV + 3];
		int n = 0;
		for (int i = 0; i < ndev; i++) pf[n++] = (struct pollfd){ devfd[i], POLLIN, 0 };
		int ino_at = -1, uev_at = -1, rs_at = -1;
		if (ino >= 0) { ino_at = n; pf[n++] = (struct pollfd){ ino, POLLIN, 0 }; }
		if (uev >= 0) { uev_at = n; pf[n++] = (struct pollfd){ uev, POLLIN, 0 }; }
		if (recsock >= 0) { rs_at = n; pf[n++] = (struct pollfd){ recsock, POLLIN, 0 }; }
		/* sleep until something is due: the battery look (a minute), the dim or the auto-sleep deadline, the lid
		 * check, a pending save, the power button's hold; nothing wakes bananad otherwise */
		double tnow = mono(), wait = next_battery - tnow;
		int game = pid_of("/run/banana/game.pid") != 0;
		/* a job that must not be slept through (banana-scrape's downloads: its pid in /run/banana/awake.pid; a Files
		 * job's: banana-ui's in /run/banana/files.pid; a download of Files': transfer_hold); looked at again every 5 s,
		 * so the idle sleep, or the lid's, comes once it is over */
		int awake = pid_of("/run/banana/awake.pid") != 0 || pid_of("/run/banana/files.pid") != 0 || transfer_hold();
		if (awake && wait > 5) wait = 5;
		/* (only deadlines still ahead: one already passed was acted on after the last poll, or is held back by what
		 * the action checks (the charger, the lid, no backlight) and a uevent or an input event brings it back; counted
		 * here it spun this loop every 20 ms, on the charger for as long as the menu sat idle) */
		if (!game) {
			if (cfg.autosleep_min > 0 && !awake) { double d = cfg.autosleep_min * 60.0 - (tnow - last_input); if (d > 0 && d < wait) wait = d; }
			if (cfg.dim_min > 0 && !dimmed) { double d = cfg.dim_min * 60.0 - (tnow - last_input); if (d > 0 && d < wait) wait = d; }
		}
		/* recording: the touchscreen read every 0.2 s, before its buffer of motion can overflow (a touch's own time is
		 * in its event, so it's recorded when it happened). Dimmed: the same, so a touch lights the panels again at
		 * once and not at the next minute's look (only while dimmed in the menu: nothing else wakes bananad for it) */
		if ((recst.on || dimmed) && nquiet && wait > 0.2) wait = 0.2;
		if (lid_closed && cfg.lid_sleep && !lid_retry_off) { double d = 5.0 - (tnow - last_input); if (d > 0 && d < wait) wait = d; }
		if ((save_volume_at > 0 || save_backlight_at > 0) && wait > 0.5) wait = 0.5;
		if (power_down && wait > 0.1) wait = 0.1;
		if (recst.on && sel_down && !sel_marked && wait > 0.1) wait = 0.1;	/* (Select held: the marker at 2 s) */
		if (sound_child > 0 && wait > 0.05) wait = 0.05;	/* the sound's setup running: its end looked for (the first second or so) */
		if (lid_sleep_at > 0) { double d = lid_sleep_at - tnow; if (d < wait) wait = d > 0 ? d : 0; }
		if (menu_sleep_at > 0) { double d = menu_sleep_at - tnow; if (d < wait) wait = d > 0 ? d : 0; }
		if (pt_due >= 0 && pt_due < wait) wait = pt_due;	/* Parental controls: a game's time counted, its warnings, its end */
		if (game && access("/run/banana/panel-off", F_OK) == 0 && wait > 1) wait = 1;	/* panel_follow, once a second */
		if (back_once_at > 0) { double d = back_once_at - tnow; if (d < wait) wait = d > 0 ? d : 0; }
		int timeout = wait <= 0 ? 20 : (int)(wait * 1000) + 20;
		/* SIGHUP and SIGTERM are held back from the look at their flags until the wait itself has begun (ppoll lets
		 * them in as it starts to wait). A SIGHUP that came while the loop was busy (alsactl storing the volume, the
		 * volume script, the 0.2 s for a new input device) only set its flag, and poll() then slept on for up to a
		 * minute, until the next battery look or a button: a setting not taken, the menu's Sleep not slept, which
		 * then came at the next press. A flag already up: no wait at all. */
		struct timespec ts = { timeout / 1000, timeout % 1000 * 1000000L };
		sigprocmask(SIG_BLOCK, &loop_sigs, &sigs_before);
		if (!stopping && !reload) ppoll(pf, n, &ts, &sigs_before);
		sigprocmask(SIG_SETMASK, &sigs_before, NULL);
		double now = mono();
		sound_poll();
		if (stopping) {	/* a restart or a turn-off from the menu, an update: banana-ui's last events, then the card's copy */
			if (rs_at >= 0) rec_sock_read(recsock);
			rec("bananad", "stopped (the handheld restarts or turns off)");
			rec_flush();
			exit(0);
		}
		if (reload) {
			reload = 0;
			load_conf("/etc/banana/bananad.conf");
			load_conf("/data/banana/bananad.conf");
			load_timezone();
			rec_apply();
			rec("bananad", "settings read again");
			save_volume_at = mono() + 2;	/* the settings screen may have set the volume: keep it as the keys' is kept */
			leds_last = -2;
			leds_update();
			say("settings read again: lid %s, auto-sleep %g min, LEDs %d", cfg.lid_sleep ? "sleeps" : "ignored", cfg.autosleep_min, cfg.led_brightness);
			/* the menu's Power > Sleep: the same sleep as a press of the power button, half a second on */
			if (unlink("/run/banana/sleep-now") == 0) { menu_sleep_at = mono() + 0.5; say("the menu asked for a sleep"); }
		}

		for (int i = 0; i < ndev; i++) {
			if (!(pf[i].revents & POLLIN)) continue;
			struct input_event ev[64];
			ssize_t r;
			while ((r = read(devfd[i], ev, sizeof ev)) > 0)
				for (int k = 0; k < r / (ssize_t)sizeof ev[0]; k++) handle(&ev[k]);
		}
		if (uev_at >= 0 && (pf[uev_at].revents & POLLIN) && uevent_read(uev)) { leds_update(); rec_charger(); }
		if (rs_at >= 0 && (pf[rs_at].revents & POLLIN)) rec_sock_read(recsock);
		save_settings(now);
		if (ino_at >= 0 && (pf[ino_at].revents & POLLIN)) {
			char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
			ssize_t len;
			int inputs = 0, bt = 0;
			while ((len = read(ino, buf, sizeof buf)) > 0)
				for (char *p = buf; p < buf + len; p += sizeof(struct inotify_event) + ((struct inotify_event *)p)->len) {
					struct inotify_event *ev = (struct inotify_event *)p;
					if (ev->wd == wd_input) inputs = 1;
					else if (ev->wd == wd_bt && ev->len && (!strcmp(ev->name, "audio") || !strcmp(ev->name, "hold"))) bt = 1;
				}
			if (bt && !sound_child) audio_route();
			if (inputs) {
				usleep(200000);	/* udev/mdev sets the node's permissions */
				open_inputs();
			}
		}

		if (power_down && now - power_since >= cfg.power_long_ms / 1000.0) { power_down = 0; shutdown_now("power held"); }
		if (recst.on && sel_down && !sel_marked && now - sel_since >= 2.0) { sel_marked = 1; rec_mark(); }

		/* idle in the menu (no game running): the panels dim, then it sleeps */
		game = pid_of("/run/banana/game.pid") != 0;
		/* touches and sticks, recording or not: they count for the idle timers below (a menu used by touch alone, the
		 * on-screen keyboard, dimmed and slept while touched when only the flight recorder read them, so turning it on
		 * changed what it recorded); quiet_scan records them only while the recorder is on */
		if (quiet_scan()) undim();
		if (recst.on && now >= recst.flush_at) { rec_flush(); recst.flush_at = now + 30; }
		if (cfg.dim_min > 0 && !dimmed && !game && !lid_closed && now - last_input >= cfg.dim_min * 60.0) dim();
		/* (not while charging: a sleep would put the charging light out; the menu stays dimmed instead) */
		if (cfg.autosleep_min > 0 && !game && now - last_input >= cfg.autosleep_min * 60.0 && !charger_online() &&
		    !pid_of("/run/banana/awake.pid") && !pid_of("/run/banana/files.pid") && !transfer_hold())
			suspend_now("idle");
		if (lid_sleep_at > 0 && now >= lid_sleep_at) { lid_sleep_at = 0; if (lid_closed) suspend_now("lid closed"); }
		if (menu_sleep_at > 0 && now >= menu_sleep_at) { menu_sleep_at = 0; suspend_now("the menu's Sleep"); }
		/* Back once in PICO-8 started on Splore (run-pico8's pico8-splore): PICO-8 has no key back to Splore from a cart
		 * on every version, so it is ended and run-pico8 starts Splore again (pico8-back). A cart started on its own:
		 * nothing (twice quits) */
		if (back_once_at > 0 && now >= back_once_at) {
			back_once_at = 0;
			pid_t g = pid_of("/run/banana/game.pid"), pg = g ? getpgid(g) : 0, p;
			if (pg > 0 && (p = pgrp_member(pg, "pico8_64")) && access("/run/banana/pico8-splore", F_OK) == 0) {
				close(open("/run/banana/pico8-back", O_WRONLY | O_CREAT, 0644));
				sleep_log("back: PICO-8 back to Splore");
				kill(p, SIGTERM);
			}
		}
		/* started or woken with the lid shut, or shut during a download that is over now */
		if (lid_closed && cfg.lid_sleep && !lid_retry_off && lid_sleep_at == 0 && now - last_input > 5 && !transfer_hold())
			suspend_now(lid_held ? "lid closed, the download done" : "lid still closed");

		pt_due = playtime_step(now);
		panel_follow(now);
		if (now >= next_battery) {
			next_battery = now + 60;
			leds_update();	/* a capacity change has no uevent on every gauge */
			rec_minute();
			int pct = battery_discharging_pct();
			low_count = pct >= 0 && pct <= cfg.battery_off_pct ? low_count + 1 : 0;
			if (low_count >= 2) shutdown_now("battery empty");	/* two readings in a row: not a load spike */
		}
	}
}
