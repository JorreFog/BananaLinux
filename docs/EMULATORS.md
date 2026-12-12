# What Banana gives an emulator, and what it expects back

This is the contract between the menu and any program that plays a game: DraStic (through SuperDrastic),
RetroArch, BananaDS and MAME (Game & Watch). Keep to it and the rest of Banana (sleep, the volume keys, the logs,
the settings) works around the emulator without knowing it.

## Starting

`systems.conf` names a `run` command per system, with `%ROM%` the game's path (quoted) and `%SYSTEM%` the system's
id. The commands are the launchers in `/usr/libexec/banana/`: one per emulator (`run-drastic`, `run-bananads`,
`run-retroarch`), and `run-nds`, which picks the DS emulator chosen in Settings > Nintendo DS > Emulator
(`nds_emulator` in `banana/settings.conf`) or whichever is installed.

A system can also have a `pick` command, for a program that plays only some of its games: banana-ui runs it just
before the game starts, with `%ROM%` and `%SYSTEM%` filled in as for `run` (and `BANANA_ROM`, `BANANA_SYSTEM` set).
If it exits 0 having printed a line, that line is this game's run command, and everything decided from the run
command (the game panel beside a RetroArch game, the recorder's launcher name) goes by it. Otherwise (nothing
printed, another exit code, or no answer in 3 seconds, when it is stopped) the system's own `run` is used, as if
there were no `pick`. A line naming one of the menu's own pages (`banana:...`) isn't taken. So an app can take the
games it supports and leave the rest exactly as they were, with one key in the card's `banana/systems.conf`:

```
[gba]
pick = bash '/data/store/apps/gbads/banana-play.sh' --pick %ROM%
```

The pick should answer quickly (it runs while the menu waits) and print nothing for a game it doesn't take.

Before the launcher runs, banana-ui has:

- closed its display (it is no longer DRM master; both panels are free), closed the input devices and the sound
  device;
- set the system's clock profile (`banana-perf`, the `perf` in `systems.conf`: `superdrastic` is the performance
  governor, which SuperDrastic's own governor then lowers per game);
- written the game's pid to `/run/banana/game.pid`;
- exported `BANANA_ROM` and `BANANA_SYSTEM`, and, where set by the kernel command line (`banana.top=`,
  `banana.touch=`), `BANANA_TOP` and `BANANA_TOUCH`.

The launcher runs in its own session (`setsid`), with signals at their defaults and `/data` as the card.

## The hardware, as an emulator sees it

| | |
|---|---|
| Panels | KMS on `/dev/dri/card0`: two connected DSI connectors of the same mode, both 640x480 (RG DS) or 1024x768 (RG DS Plus). The top panel is `BANANA_TOP` (default `DSI-2`), the bottom the other one. Take DRM master, set the modes as they are (never change the timing: the DTB carries a measured 60 Hz), page-flip on vblank. Give it all back on exit. |
| GPU | Panfrost (Mali-G52), EGL on GBM, OpenGL ES 3.1; loaded by rcS after the menu. Software rendering is fine: SuperDrastic's rasterizer draws the DS in software and hands the GPU only the shader. |
| Touch | evdev; the bottom panel's touchscreen is the device whose sysfs path contains `BANANA_TOUCH` (default `fe5e0000.i2c`), multitouch protocol B, 640x480 or 1024x768. The top panel has its own, unused by the DS. |
| Buttons | evdev, one device: the ADC joypad (`rocknix-singleadc-joypad`). A = `BTN_EAST`, B = `BTN_SOUTH`, X = `BTN_NORTH`, Y = `BTN_WEST`, d-pad = `BTN_DPAD_*`, L/R = `BTN_TL`/`BTN_TR`, Start/Select = `BTN_START`/`BTN_SELECT`, F = `BTN_MODE`. Read it, never grab it (`EVIOCGRAB`): bananad reads the same device for the lid, the power button and the volume keys. The volume keys (`KEY_VOLUMEUP/DOWN`) and F + volume (brightness) are bananad's; ignore them. |
| Sound | ALSA, device `default` (bananad routes it to the speakers, the headphones or the RG DS Plus's amplifier through `/run/banana/asound.conf`). Open it once; a route change while playing is only taken at the next open (a known gap). 44.1 or 48 kHz, S16, stereo; playback and capture of one card share an I2S DAI whose driver is `symmetric_rate`, so bananad pins both to 48 kHz and ALSA's `plug` resamples (a capture opened at 44.1 kHz against a 48 kHz playback is refused — the reason a game's mic stayed silent). The microphone: `default`'s capture side, which bananad points at the rk817 (the real microphone) and whose capture gains it sets at boot. Both emulators open it unless the card's settings turn it off (`DSHOOK_MIC_THRESH = 0`, or BananaDS's `mic.source = none`). |
| CPU | 4x Cortex-A55; the governor and limits are set by `banana-perf` before the game starts. An emulator with its own governor (SuperDrastic) may lower `scaling_max_freq` and must put it back on exit. |
| Clock | The kernel's; the time zone is in `TZ`. |

## While it runs

- **Sleep**: closing the lid (or the power button) sends `SIGSTOP` to the game's process group, then suspends;
  on waking, `SIGCONT`, within a millisecond of the kernel returning. The emulator sees nothing but a gap in time:
  don't drop audio on a timing jump, and don't treat a vblank that took seconds as an error. The panels come
  back on by themselves (the kernel's DRM resume restores the last framebuffer), so no modeset is needed on wake.
- **Quitting**: a hotkey of the emulator's own (SuperDrastic: F + Start). On exit, banana-ui reopens the panels
  and records the play (anything over 5 s). Exit code 0 is a normal quit; anything else is logged.
- **Shutdown while playing**: a long power press or an empty battery sends `SIGTERM` to the process group and
  waits up to 5 s for saves to be written before powering off. Write saves on `SIGTERM`.
- **Power off after sleeping** (Settings > Sleep & power): asleep past the deadline, bananad continues the game with
  a request to save a resume state and quit, then shuts down: `SIGUSR1` to `drastic` (SuperDrastic) or `bananads`,
  RetroArch's `STATE_SLOT_MINUS` (to the automatic slot) + `SAVE_STATE` + `QUIT` on `/run/banana/retroarch.cmd`,
  `SIGTERM` to anything else. It waits up to 60 s. At the next boot banana-ui launches the game again with its ROM in
  `/run/banana/resume-once`: the launcher deletes that file and loads the resume state this once, even with Quick
  resume off (SuperDrastic `DSFLIP_RESUME_LOAD=1`, BananaDS `resume.on_start` left on, RetroArch
  `savestate_auto_load`).

## Where things go on the card

| | |
|---|---|
| Games | `/data/roms/<system>` (`folder` in `systems.conf`); `.zip` ROMs are the emulator's to read |
| BIOS files | `/data/bios` (DS: `bios7.bin`, `bios9.bin`, `firmware.bin` if the emulator wants them) |
| Saves and states | Saves: `/data/saves/nds` (BananaDS), `/data/saves/gba` (every GBA core), `/data/saves/gameandwatch`, and the one flat `/data/saves` for RetroArch's and BananaFront's other systems (below), with PICO-8's cart data in `/data/saves/cdata`. States: `/data/states/nds`, `/data/states/gameandwatch`, and `/data/states/<core>`, the core's own name, for RetroArch and BananaFront, which keep the same files (the GBA cores too). DraStic keeps both in `/data/drastic` (`backup/`, `savestates/`) |
| The emulator's own files | `/data/<emulator>` (settings it writes, per-game memory) |
| Logs | `/data/banana/logs/<emulator>/` (readable on a computer; keep them small) |
| Screenshots | `/data/screenshots` |

Everything under `/usr` is read-only: an emulator that writes next to itself (DraStic) is copied to `/data`
first by its launcher.

RetroArch and BananaFront keep every system's saves in the one flat `/data/saves` since 0.5.3: run-retroarch turns
RetroArch's sorting by core off at every start, and `saves-flat` moves what a core's folder from before then still
holds, once a boot (the launchers run it at each start, and the home server's sync before it decides anything, until a
run has moved everything). The file it moves is kept in `banana/saves-legacy/<core>/`, and a flat one it replaces in
`banana/saves-legacy/replaced/`. Two saves of one name that it can't give to one game stay where they are.

The Game Boy Advance is the exception: every GBA core uses `/data/saves/gba/<game>.srm` in either frontend, so a game can
switch between gpSP, mGBA and BananaGBA (Settings > Other systems) with the same save. Those three write it as 128 KB,
0xFF past the game's data: gpSP always did, and BananaOS's mGBA and BananaGBA, mGBA's fork, are patched to
(`buildroot/package/libretro-mgba`, `buildroot/package/libretro-bananagba`), because upstream's writes the size the game
reached in that session, which cut a 128 KB Flash save to 64 KB when the game stayed in its first bank, and an 8 KB
EEPROM save to 512 bytes when it stayed in its first 512, the rest gone from the file. The other GBA cores (VBA Next,
VBA-M, Meteor) write what their upstream does. `saves-flat` moves the GBA cores' old folders there as it does the rest;
while that move hasn't gone through, a game with no save there yet gets a copy of its newest non-blank one from a core's
folder (`gba-seed`, which both frontends' launchers run), or of `/data/saves/<game>.srm` when no other system has a
game of that name on either card (a save copied there by hand, or by the Save Mover before it knew); that file stays as
it was. States stay per core (their formats differ).

RetroArch's automatic slot (`<game>.state.auto`, Quick resume) belongs with the save it was made from: when the home
server's sync puts another save in place, the game's automatic states are removed, in each GBA core's folder for a GBA
save, since loading one over the new save would put the old save's memory back and RetroArch would write that over the
new save at the game's end. A save in the flat `/data/saves` doesn't say which core it is, so the automatic state of
that name goes from every core's folder under `/data/states` but the DS's: another system's game of the same file name
(a NES and a Game Boy Pac-Man, which share the one flat save too) loses its Quick resume spot with it, a resume spot at
most, never a save.

The two DS emulators share their in-game saves: `nds-saves`, run by both launchers before a game (and by the home
server's sync, before it looks at a DS save and after it puts one in place), writes whichever of DraStic's
`drastic/backup/<game>.dsv` and BananaDS's `saves/nds/<game>.sav` changed since the two last agreed over the other, in
its own form. Which one changed is told by content, never by the files' times (the handheld's clock is lost with its
battery, and a file dated in the future would win every comparison): the MD5 of the raw save the two last held is kept
in `banana/nds-saves/<game>.md5`. Two that differ with no record yet (a card from before the record) go by the files'
times, this once, at whichever run meets them first, a game's start or a sync; a record there but unreadable (a power
cut while it was written) holds two saves that differ like both changed, until they agree or a start settles them, which
writes it again.

None of this needs a home server: the launchers run it on every card. The file replaced is kept first, in
`banana/save-vault/saves/nds/<game>/` (the vault the sync uses, there without one too), the same bytes once, never
removed by BananaOS; the quick-resume state of the emulator whose save is replaced is removed before the save changes,
since it would put the old save's memory back. A save that can't be read is never taken for one that isn't there:
neither is touched, nor are they when the vault can't keep the one to be replaced, and the emulator starts regardless.
Both changed since they last agreed (one played in each with a copy that failed between, a save edited by hand): the
emulator starting plays its own and gives the other its bytes, the other's kept in the vault, said in the launcher's
log. Each file is written beside its name under a name of `nds-saves`' own (ending `.tmp`, which nothing counts as a
save, a cut run's cleared by the next), the card synced, then renamed over, so the power going at any point leaves the
kept copy whole before the save it was kept for changes. What a paired sync adds, holding a pair that both changed
until the game's next start and leaving out of that sync a game whose two couldn't be brought together, is in
[ARCHITECTURE.md](ARCHITECTURE.md) ("Saves and a home server").

A `.dsv` is in DeSmuME's format, whether DraStic, DeSmuME or a card scraped under another firmware wrote it: the raw
save followed by DeSmuME's 122-byte footer (40 bytes from an older DraStic, without its text line), known by its last 16
bytes, `|-DESMUME SAVE-|`; a file without them is the raw save as it is. `nds-saves` leaves the footer off for BananaDS
when its fields add up: version 0, 20 bytes from the end, and `padded_size`, 36 bytes from the end, the file less the
footer. A `.dsv` of 512 bytes or more whose footer doesn't add up, or whose raw save has a size no DS save has (512
bytes to 8 MiB, a power of two), is left as it is, said, and the sync holds the game, saying why on Manage saves, with
nothing to choose until its owner has looked at the file. DraStic also reads a raw save with no footer, which is what it
gets back, and what the vault keeps of a `.dsv` it replaces. The home server's sync takes a `.dsv` the same way: another
device's DraStic save comes in as the raw save. The raw size is kept as it is: melonDS sizes the save memory from its
game list, not from the file, and quietly cuts short or pads with `0xFF` a file of another size. A save under 512 bytes
is no save (the smallest, a 4 Kbit EEPROM's, is 512): it never goes over one with something in it, and the other's goes
over it (#96). The emulators' own save states (`.dss`, `.mst`) are not shared.

With RomM, states sync only when `homesync_states` is on, and DraStic's (`drastic/savestates`) don't sync at all. A
state from the server is never put in place by itself: it goes to the vault (`banana/save-vault/states`), because
loading one puts the game's memory back over a newer battery save. Settings > Network > Home server > Manage saves can
put one back, as a choice. Romhost's Homeport decides for itself which states move, and places them.

## Settings

Settings > Nintendo DS holds the emulator and Quick resume, then only the chosen emulator's own settings, each kept in
that emulator's files: SuperDrastic's shader and CPU clock in `banana/superdrastic.conf` (`DSFLIP_SHADER`,
`DSFLIP_CPUGOV`) and its 3D resolution in `drastic.cfg` (`hires_3d`); BananaDS's shader, 3D resolution and the rest in
`/data/bananads/bananads.conf` (`kms.shader`, `render.scale`, ...). Both draw 3D with the Gengis Engine, always (no
setting: the launchers set it). A new emulator gets its own file and its own rows in `ui/src/settings.cpp` (one
`add(...)` line per setting: its file, key, names and values, under its `emu` branch).

The microphone has a row each. SuperDrastic's one key is both: `DSHOOK_MIC_THRESH` is its sensitivity and `0` turns
the mic off. BananaDS separates the two, because `mic.threshold = 0` means "gate off — the game hears everything"
rather than "off": its **Microphone** row writes `mic.source = device|none`, and **Mic sensitivity** writes
`mic.threshold`. The launchers write the mic keys a card is missing once and never touch a card that already has
them, so a choice made in Settings survives updates.

**Buttons** (Settings > Nintendo DS > Buttons) are the one setting both emulators share, so a DS game plays the same
in either: what L2, R2, L3 and R3 do, in `banana/settings.conf` (`nds_btn_l2` ... `nds_btn_r3`: L2 swaps the screens,
R2 fast-forwards on and off, L3 blows on the mic, R3 nothing by default; the RG DS Plus has no R3). F + R saves and
F + L loads a state in both, whatever they are. `nds-buttons` gives them to each emulator as it starts: BananaDS as
`BANANADS_INPUT_<BUTTON>`; DraStic as its controls in `drastic.cfg` (save and load state, fast-forward, the fake
microphone, the menu, a DS button: controls_a, then controls_b), the screens' swap as SuperDrastic's
`DSFLIP_SWAP_BUTTONS`. DraStic's save and load state controls always have a button, joystick buttons 30 and 31 (no pad
has them) when none of the four is set to them: SuperDrastic presses them for F + R and F + L, its menu's Save and
Load and Quick resume (`buildroot/patches/superdrastic/0001-*`). Those lines of `drastic.cfg` are Banana's, set again
at every start; the rest of DraStic's buttons stay its own menu's. **Swap A and B** and **Swap X and Y** (`nds_swap_ab`,
`nds_swap_xy`; one row for both pairs before #343, so a card from then gets `nds_swap_xy` from `nds_swap_ab` at the
menu's start, and the launchers read a missing `nds_swap_xy` as `nds_swap_ab`) swap each pair in both emulators.

Settings > Other systems starts with what every system's games share (Frontend, Screen, Second screen, Picture &
sound, Quick resume, RetroAchievements), then **Per system configurations**: every system as "Manufacturer - System"
(Commodore - 64 ... Sony - PlayStation, by manufacturer then system), each opening its own page. A system's page has its **Emulator** (`core.<system>`), then its own **Screen**, **Second screen**,
**Shader** and **Screen border** (`ra_screen.<system>`, `retroarch_panel.<system>`, `ra_shader.<system>`,
`ra_border.<system>` in `banana/settings.conf`; Quick resume stays one setting for all), each **Same as all** at
first: no line, and the general value is used (the choice shows it in brackets). `run-retroarch` and `run-bananafront`
read a system's own value first (`own`); banana-ui does for the screen it lends the game and the game panel. A
system's own screen goes into RetroArch's appended config for that game only, and `retroarch.cfg` keeps the
general one.

**Picture size** (`ra_scale`, Picture & sound, and `ra_scale.<system>`): Default (as RetroArch has it), Fit (the
game's shape, as large as fits), Pixel perfect (the largest whole-number size) or Full screen (both panels are 4:3).
RetroArch gets it as appended lines for that game (put back after it, as the screen border's keys are), BananaFront
as `--scale`, and PlayStation in PCSX-ReARMed's own override (which has the last word there). A screen border has its
own size and wins. **Colour correction** (Game Boy Advance, Game Boy Color: `ra_colour.<system>`) and **Game Boy
palette** (Game Boy: `ra_gb_palette.gb`: grey, green, pocket, gbc, sgb) are the emulators' own options:
`ra-coreopts` writes them into the core's options file (`retroarch/config/<core>/<core>.opt`, which BananaFront reads
too) for gpSP, mGBA and BananaGBA, Gambatte, Gearboy and VBA-M. "Emulator's own" takes Banana's line out again, unless
it was changed in RetroArch's menu since (`banana/.ra-coreopts` remembers what Banana wrote).

**Per game configurations**: X on another system's game (its game page) has its system page's rows for that game only
(Emulator, Screen, Second screen, Shader, Screen border, Picture size, and Colour correction or Game Boy palette where
its system has them), each **Same as system** at first, showing what the system has now. A game's choice is a line in
`banana/ra-per-game-<row>.conf` (`core`, `screen`, `panel`, `shader`, `border`, `scale`, `colour`, `gb_palette`):
`<system>/<ROM file name> = <value>`, as the DS games' `nds-per-game*.conf`. The launchers' `own` (and `pg`),
`ra-coreopts`, `run-ps1` and banana-ui's game start look for the game's line first, then the system's, then the
general one. The buttons stay per system.

The other systems have their buttons too, on each system's page (Settings > Other systems > Per system configurations > the system; `ra_btn_l2.<system>` ... `ra_btn_r3.<system>`, `ra_swap_ab.<system>` and `ra_swap_xy.<system>`, the A/B and X/Y swaps apart since #343 as on the DS page): L2,
R2, L3 or R3 pressed alone does a job of RetroArch's instead of the game's button (fast-forward on and off, save or
load a state, the menu, pause, a screenshot, nothing; R2 fast-forwards by default). RetroArch's own hotkeys only work
with F held, so `run-retroarch` lists the jobs in `/run/banana/ra-buttons` and moves those buttons' RetroPad binds to
joystick buttons no pad has (30-33; put back after the game), and bananad sends the job's command down RetroArch's
stdin pipe when the button is pressed without F. PlayStation and N64 games keep the four buttons, which they use.
The Game Boy Advance's page has a fifth row, **Back** (the button beside F, `ra_btn_back.gba`: Companion, the
template's, or Nothing - it is no RetroPad button, so RetroArch's jobs aren't offered), and a job of its own for all
five, **Companion**: banana-ui switches the second screen between its menu and the Pokémon or Game companion;
`run-retroarch` takes an L2/R2/L3/R3 with that job off the game as it does for Nothing.
The left stick works as the d-pad in every system but N64 (RetroArch's `input_player1_analog_dpad_mode = "1"`, for the
run only); a PlayStation game with the core's DualShock pad keeps its analog stick.

## BananaDS

BananaDS (melonDS's core with SuperDrastic's display path, governor and sound; `bananads/` in
github.com/Bananalinux/SuperDrastic) is in both images. Settings > Nintendo DS > Emulator switches the DS shelf to it
(`nds_emulator = bananads` in `banana/settings.conf`); DraStic stays the default until BananaDS has run on the
handhelds themselves.

- **The package** (`buildroot/package/bananads`): BananaDS at a pinned commit of the SuperDrastic repository, built
  with CMake for the handhelds (melonDS's JIT, `-mcpu=cortex-a55`, link-time optimization, no SDL, ALSA, the KMS
  frontend). Its build would fetch melonDS at configure time; here melonDS is a second download at the commit
  BananaDS pins, and BananaDS's patches to it are applied by Buildroot's patch step. `/usr/bin/bananads`.
- **The display**: `frontend=kms`: DRM master, both panels' modes as they are, each frame's lines drawn straight
  into dumb buffers (no copy) and both panels in one atomic commit from a `SCHED_FIFO` presenter, the plane scaling
  256x192 (512x384 at 2x) to the panel; frames queue one refresh, so a game alternating 19 ms and 12 ms frames
  still shows a new frame each refresh. In QEMU the virtio GPU can't scale planes, so the frame is copied and scaled
  by a whole number on the CPU instead.
- **Input**: the pad and keyboards read (never grabbed), the bottom touchscreen by `BANANADS_TOUCH`. F + Start quits
  (with the resume state), F + R saves slot 1, F + L loads it. Each button does what its `input.<button>` says
  (`buildroot/patches/bananads/0010-*`, #55, #52): a DS button, or a job (the menu, swap the screens, save or load slot
  1, fast-forward held or on/off, a screenshot, a blow on the mic while held, nothing). L2, R2, L3 and R3's come from
  Settings > Nintendo DS > Buttons (below); the others are the pad as printed unless bananads.conf says otherwise.
- **In-game menu**: F or HOME (or a button set to Menu) pauses the game and opens SuperDrastic's menu, in BananaOS's colours, on both panels: Resume,
  Save and Load (8 slots with their pictures; a load can be undone), Quick settings (volume and brightness the way
  bananad keeps them, the microphone's meter and a blow), Restart game, Quit game. Touch works on it too.
- **Clocks**: its own governor: under `banana-perf superdrastic`'s `performance` governor it lowers
  `scaling_max_freq` a step at a time while the game keeps the DS's pace, steps up as soon as it falls a frame
  behind (and keeps off that clock for a while, remembered per game in `/data/bananads/cpugov`), and puts it back on
  exit.
- **Quitting**: F + Start, or `SIGTERM` (shutdown while playing): the resume state, then the save, then the panels
  are given back.

What the launcher (`run-bananads`) gives it: the contract's names, and the same as BananaDS's own settings (it reads
every `BANANADS_<KEY>` as the setting `<key>`, over `/data/bananads/bananads.conf`):

```
BANANADS_TOP      the top panel's connector            BANANADS_TOUCH       the bottom touchscreen's sysfs name
BANANADS_DATA     /data/bananads                        BANANADS_LOGDIR      /data/banana/logs/bananads
BANANADS_SAVES    /data/saves/nds                       BANANADS_STATES      /data/states/nds
BANANADS_BIOS     /data/bios                            argument 1           the ROM (.nds, .zip or .7z)
BANANADS_FRONTEND kms                                   BANANADS_LOG_FILE    logs/bananads/bananads.log (.1: the last)
BANANADS_SAVE_DIR /data/saves/nds                       BANANADS_STATE_DIR   /data/states/nds
BANANADS_RENDER_RENDERER gengis (always)                DSFLIP_SHADER_DIR    SuperDrastic's shaders
```

A card with no microphone keys gets `mic.source = device` and `mic.threshold = 0.05` written into `bananads.conf`
once, so Settings owns them; a card that already names them is left alone. `mic.device` is different: it is not a
Settings row, so the launchers force it to ALSA's `default` on every launch (SuperDrastic hardcodes the same alias in
`src/audio.c`, and `drastic.cfg` has no device key), because only that alias reaches bananad's S16 stereo 48 kHz
capture plug and its resampler. A raw node a card carries from another firmware or an edit over file sharing
(`hw:0`, `plughw:0`, `hw:CARD=…`) has no resampler: it hands the rk817 44.1 kHz against the playback's 48 kHz, the
`symmetric_rate` I2S DAI refuses the capture, the emulator's capture thread logs "no microphone" and exits, and the
game's mic stays silent. `mic.source`/`mic.threshold` are written, not exported: an environment `BANANADS_MIC_*`
wins over the file and would freeze the settings screen's choices. Both launchers also log if
`/run/banana/asound.conf`'s `capture.pcm` is not that plug.

`/data/banana/bananads.env` (shell assignments) adds settings for every run, e.g. `BANANADS_KMS_STATS=600` (the
frame statistics in the log) or `BANANADS_POWER_CPU_LATENCY_US=100` (the cores kept out of deep idle while a game
runs: ~1.5% faster, a battery cost not measured yet). BananaDS needs no BIOS or firmware files (melonDS's FreeBIOS and a
generated firmware).

## DOS

`[dos]` in `systems.conf` runs in RetroArch with **DOSBox Pure** (`dosbox_pure`, package
`buildroot/package/libretro-dosbox-pure`), built with its ARM64 dynamic recompiler.

- **Games:** a game is its zip, as it is (DOSBox Pure mounts it as drive C), or a `.dosz`; CD images (`.iso`, `.chd`,
  `.cue`, `.ins`), floppy and hard disk images (`.img`, `.ima`, `.vhd`), `.m3u` lists and DOSBox `.conf` files, in
  `roms/dos` (or `msdos`, `pc`). Unzipped `.exe`, `.com` and `.bat` files are not listed: a game's folder would put
  every program in it on the shelf. Keep the game zipped.
- **First start:** DOSBox Pure's start menu lists the zip's programs; pick the game's (not SETUP or INSTALL) and it
  remembers it, so the next start runs it straight away. A game that needs installing first is installed from the
  same menu.
- **Buttons:** DOSBox Pure maps the pad to keys, a joystick or a mouse per game, from its own list of known games,
  or a preset changed in its menu (its keyboard preset: the D-pad the arrow keys, START Enter, SELECT Escape). L3
  opens its menu with the on-screen keyboard and disk swapping. A USB or Bluetooth keyboard or mouse works as itself.
- **Speed:** DOSBox Pure picks the emulated CPU's speed from the game's year; a late-90s 3D game may be too much for
  the RK3568. `perf = performance` runs the CPU at its highest clock.
- **No BIOS files.** An MT-32's ROMs and General MIDI SoundFonts (`.sf2`) are optional, in `bios/`.
- **Saves:** what a game writes to its drive goes to `/data/saves/<zip name>.pure.zip`; the game's own zip is left as
  it is. States work for most games; DOSBox Pure warns that complex late games may not restore.

## BananaFront

BananaOS's own frontend for the libretro cores of the systems RetroArch ran (`/usr/bin/bananafront`, source
`~/banana-emu/BananaFront` until it has a GitHub home; launcher `run-bananafront`). It does what RetroArch did here and
nothing more, in the same files, so a game goes on in either:

- **Started** by `run-retroarch` when Settings > Other systems > Frontend (`ra_frontend`) says so: `auto` = the
  systems in run-retroarch's `BF_SYSTEMS` (checked on both handhelds; 2026-11-01: gb gbc gba megadrive pico-8 nes snes),
  unless RetroAchievements is in Hardcore; `bananafront` = every 2D system; `retroarch` = never. N64 and PlayStation
  always stay on RetroArch.
- **Picture:** the game panel by banana-ui's DRM lease (+ a free overlay plane for pop-ups), else DRM master on the
  panel RetroArch's `video_monitor_index` names. The display plane scales the core's own picture (no GPU); with
  `ra_shader` the GPU draws libretro's zfast-lcd / zfast-crt / sharp-bilinear (SuperDrastic's shader folder);
  `auto` (Display appropriate) takes each system's look from its `display` in systems.conf, by `shader-look`.
- **Sound:** ALSA `default` at 48 kHz, `ra_audio_latency`'s buffer, dynamic rate control against the panel's refresh.
- **Files:** RetroArch's names and formats: saves `/data/saves/<game>.srm` (`/data/saves/gba` for every GBA
  core), states `/data/states/<core>/<game>.state[N]` (RASTATE in RZIP) + `.png` thumbnails, `.state.auto` for Quick
  resume (`savestate_auto_save`), screenshots `/data/screenshots/<game>-YYMMDD-HHMMSS.png`, core options read from
  RetroArch's `config/<core>/<core>.opt` and `<game>.opt` (never written).
  Archives: a zip's member (stored or deflate) is read in memory; a .7z, or a zip compressed with bzip2, LZMA,
  Deflate64 and the like, is unpacked with 7zz into `/run/banana/rom-cache/<pid>/` (removed when the game ends).
- **Buttons:** F + START quit, F + X (or F alone) the menu, F + R / F + L save / load state, F + R2 fast-forward,
  F + SELECT screenshot, F + Y FPS counter, F + B the on-screen keyboard (the computers), F + UP / DOWN the slot;
  L2/R2/L3/R3 alone as Settings > Other systems > Buttons (`ra_btn_*`) says.
- **Game panel and bananad:** RetroArch's command words on stdin (`SAVE_STATE`, `LOAD_STATE`, `MENU_TOGGLE`,
  `FAST_FORWARD`, `QUIT`, `READ_CORE_MEMORY`, `AUDIO_REINIT`... + `SAVE_STATE_SLOT n` / `LOAD_STATE_SLOT n`),
  replies on stdout; RetroAchievements' `[RCHEEVOS]` lines in `/run/banana/retroarch.log` for the panel; SIGUSR1 =
  quit with the automatic state (bananad's Power off after sleeping), SIGTERM = quit with the saves written.
- **Companion:** `/run/banana/game-id` and the shared-memory export of COMPANION-SPEC.md (BANANA_COMPANION).
- **RetroAchievements:** rcheevos with the setup's account (accounts.conf; RetroArch's token reused), softcore or
  hardcore as RetroArch's setting, answers cached in `/data/banana/ra-cache` for offline starts.
- **Clock:** by default the system's profile (schedutil) chooses, with a floor under it: `scaling_min_freq` goes up a
  step on a late frame or when a second's slowest frame passes 80 % of a refresh, down after 10 s without (max
  1416 MHz, put back at exit; `BANANAFRONT_FLOOR=0` turns it off). `bananafront_cpugov = on`: its own clock governor
  instead (performance governor + `scaling_max_freq`, per game, remembered in `/data/bananafront/cpugov`).
- **Slow frames:** a frame that misses its refresh is caught up (run with its picture not shown) in the same refresh
  when two fit, else while the next flip waits, so the sound never loses a frame to it.
- Logs: `/data/banana/logs/bananafront.log` (a stats line every 10 s with `BANANAFRONT_STATS=<file>`).

## Commodore 64 and ZX Spectrum

The two 8-bit computers, in BananaFront or RetroArch (Settings > Other systems > Frontend; RetroArch is the
fallback, as for the rest):

- **Commodore 64** (`vice_x64sc`, package `buildroot/package/libretro-vice`): VICE's cycle-exact C64 emulator.
  `[c64]` in `systems.conf` takes `.d64`, `.d71`, `.d81` disks, `.tap` and `.t64` tapes, `.prg` programs, `.crt`
  cartridges, and zip/7z archives. VICE wants keys for most things (autostart, `LOAD"*",8,1`, a trainer's menu):
  BananaFront gives it the handheld's on-screen keyboard (F + B, below) or a USB/Bluetooth one. Saves are
  `/data/saves/<game>.srm` (VICE's own save format) and states `/data/states/VICE x64sc/`, where RetroArch's VICE
  core keeps its own too.
- **ZX Spectrum** (`fuse`, package `buildroot/package/libretro-fuse`): Fuse. `[zxspectrum]` takes `.tap` and `.tzx`
  tapes, `.z80`, `.sna` and `.szx` snapshots, `.dsk` and `.trd` disks, and zip/7z archives. Fuse has libretro's
  on-screen keyboard (SELECT opens it); BananaFront's F + B keyboard works there too, and either is what keyword
  entry and a loader that asks for a key need.
- **50 Hz:** both are PAL machines. BananaFront paces them by time on the 60 Hz panel and matches the sound's rate
  (the path a 50 Hz game already took); RetroArch has its own VSync switch. Neither needs a BIOS or ROM files from
  the card: VICE's and Fuse's own are in the cores.
- **Keyboard:** a USB or Bluetooth keyboard is read as the core's keyboard (`RETRO_DEVICE_KEYBOARD` and
  `RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK`), not as a second pad. Without one, the bottom screen's game panel (the
  other screen while the game runs on the top one) has a **Keys** tile for these two systems: the panel becomes a
  keyboard with a finger, pages for letters, symbols and the keys a game uses (F1-F12, RUN/STOP, Return, Shift, the
  arrows), and every tap is a key of a virtual USB keyboard on `/dev/uinput` that the emulator reads, so it works the
  same in RetroArch and BananaFront; the game keeps running on its own screen. BananaFront also has a quicker one over
  its game picture: F + B (the pad moves and types: A a key, X delete, Y or L/R the page, START Return, SELECT Escape,
  B closes). The panel's keyboard needs the panel to be the bottom screen (the one with the touchscreen: on the RG DS
  Plus the top screen has none, so put the game on the top — Settings > Other systems > Screen > Top).

## Amstrad CPC

`[amstradcpc]` in `systems.conf` runs in RetroArch with **Caprice32** (`cap32`, package
`buildroot/package/libretro-cap32`): the CPC 464, 664 and 6128, and the 6128 Plus with its cartridges. It takes `.dsk`
disks, `.cdt`, `.tap` and `.voc` tapes, `.sna` snapshots, `.cpr` cartridges, `.m3u` lists for games on several disks
and zip archives, from `roms/amstradcpc` (or `cpc`, `amstrad`).

- **No BIOS files:** the CPC's firmware (its BASIC and AMSDOS) is in the core, under Amstrad's permission for
  emulators to include it, as Fuse's Spectrum ROMs are.
- **Starting a game:** Caprice32 types the disk's `RUN"` itself (its Autorun option, on by default). L3 opens its
  on-screen keyboard for a game that asks for keys. With SELECT held (its Combo key), START opens that keyboard too,
  B types `CAT`, A `RUN"DISK`, Y `|CPM`, X the tape loader, and L / R change disk in an `.m3u` list. A USB or
  Bluetooth keyboard is the CPC's keyboard.
- **50 Hz:** the CPC is a PAL machine, paced by RetroArch on the 60 Hz panel as the C64 and Spectrum are.
- **Saves:** a game writes its own disk; Caprice32 keeps the changed disk in `/data/saves`. States are RetroArch's,
  in `/data/states/Caprice32/`.

## BananaNES

BananaNES is the NES / Famicom core: a fork of libretro-fceumm (github.com/libretro/libretro-fceumm, by CaH4e3 and the
FCEUmm developers; GPL-2.0, history and licence kept) tuned for the Cortex-A55 handhelds. It is a libretro core
(`/usr/lib/libretro/banananes_libretro.so`, package `buildroot/package/libretro-banananes`) that runs in BananaFront or
RetroArch: Settings > Other systems > NES core. It reports itself as "FCEUmm", so saves, save states and core options are the
same files as libretro-fceumm's: switching cores loses nothing.

- **Exactness**: its output (picture, sound, save RAM, save state bytes) is identical to libretro-fceumm's on every ROM
  checked: the stress ROM, a VRC3 cycle-IRQ test ROM, three free homebrew games, 136 community accuracy test ROMs
  (blargg and others), 687 register-fuzz runs over every mapper, under other core options (PAL, Dendy, sound quality, overclocking, no sprite limit, NTSC filter, palettes,
  overscan crop), on the PC and on the RG DS. Savestates load across the two cores. One deliberate difference: upstream's VRC2 save state (mappers 22, 23, 25) ended with unrelated bytes because an array lacked its terminator; BananaNES writes it terminated.
- **Speed** (RG DS, stress ROM): BananaFront pinned at 1416 MHz 1.19 ms per frame against 3.93 ms (the title scene
  busy-waits on $2002 like polling games do); 60 % -> 29 % of a core with the governor; RetroArch's CPU work over the whole
  9-scene loop -38 %. Core options cost less too (CPU seconds for 3000 frames, RG DS at 1416 MHz): sound quality High 16.6 -> 8.2, Very High 20.0 -> 11.2, NTSC filter 15.7 -> 8.4. What does it: -O3 -flto and profile-guided optimisation, the CPU core's registers and cycle counters
  kept in locals with inline RAM/ROM fast paths and an APU hook that only runs at its events, the palette table rebuilt only when
  the palette changes, run-length APU mixing, NEON for the palette blit, the sprite scan and the background tiles.
- **Companion**: the libretro memory map has RAM at 0x0000, PRG-RAM at 0x6000 (named ram / sram / exram), `companion/nes/` in
  its repo holds the tier-1 definition of the stress ROM.
- **Tests and tools** (in the BananaNES repo, `banana/tools`): `check-all.sh` (every exactness check), `devcheck.sh` (the same on a
  handheld), `nesrun` (a headless libretro host), the stress ROM and its drivers (`tools/stress-roms/nes`).

## Arduboy

`[arduboy]` in `systems.conf` runs in RetroArch with **Ardens** (`ardens`, package `buildroot/package/libretro-ardens`),
which emulates the Arduboy's ATmega32U4 and its 128x64 screen. It takes `.hex` games as they are built and `.arduboy`
packages (a zip with the `.hex` and its details) from `roms/arduboy`. The Arduboy's games are free homebrew, most of
them on the community's game list; there is no BIOS. The pad's A and B are the Arduboy's A and B; R2 fast-forwards.

## BananaSNES

BananaSNES (`libretro-bananasnes`, `bananasnes_libretro.so`; https://github.com/Bananalinux/BananaSNES) is Snes9x (the libretro port, the core
0.5.0 ships) tuned for the two handhelds and run by BananaFront. Snes9x's licence allows free distribution only, so BananaSNES is free
too; the credit for the emulation is the Snes9x authors' (`LICENSE` in the repo).

- **Chosen** per system in Settings > Other systems > Per system configurations > Nintendo - Super Nintendo > Emulator (BananaSNES next to Snes9x); the default stays Snes9x in RetroArch until
  it is switched after the tests on both handhelds. Chosen, BananaSNES runs in BananaFront even with Frontend on Auto (`run-retroarch`).
- **What differs from Snes9x**: only changes that measured faster on the handhelds' stress ROM and left the picture and sound bit-identical
  (checked on 70 example ROMs and the stress ROM's three variants, and EarthBound's first minute on the Plus): a lazily advanced SPC700 timer set,
  rendering in 16-line bands (all layers of a band before the next, for the A55's shared cache), profile-guided optimisation with a profile
  recorded on the Plus; plus the complete libretro memory map for the game companion (WRAM $7E0000, cartridge SRAM at the virtual $1000000, SA-1 I-RAM).
- **Measured** (tools/stress-roms/snes v4, BananaFront on the RG DS Plus, 1992 MHz, the stress loop): retro_run per frame racer / action / town / audio:
  Snes9x 3.97 / 3.98 / 5.12 / 3.66 ms -> BananaSNES 3.51 / 3.53 / 4.32 / 3.17 ms (-11 to -16%); SA-1 variant -15%, Super FX variant -9%; with BananaFront's
  clock governor the stock core needs a 1156 MHz mean for the same smoothness, BananaSNES holds 805 MHz. Against RetroArch + Snes9x the whole process uses
  25-37% less CPU. EarthBound (owner's game, Plus): identical picture and sound for 3600 frames, about -5% on top of the lazy timers (the profile is from the
  stress ROM and homebrew). Details, every attempt and the exactness gates: the repo's BANANA.md and tools/stress-roms/snes/CALIBRATION.md.

## Atari 800, XL, XE and 5200

**Atari800** (`atari800`, package `buildroot/package/libretro-atari800`) runs two shelves in RetroArch:

- **Atari 800** (`[atari800]`, `roms/atari800`): the 400/800, XL/XE and XE Game System computers. Disks (`.atr`,
  `.atx`, `.xfd`, `.dcm`), programs (`.xex`, `.com`), tapes (`.cas`), cartridges (`.car`, `.rom`, `.bin`), `.m3u`
  lists and zips. The core starts as an 800XL (64K), which runs most games; its Atari System option picks a 130XE or
  another machine for a game that needs one. A tape may need its Boot from Cassette option.
- **Atari 5200** (`[atari5200]`, `roms/atari5200`): `.a52`, `.bin` and `.rom` cartridges and zips. The core tells a
  5200 cartridge from an 8-bit one by its list of known carts, and switches to the 5200 by itself.
- **No BIOS files:** with none in `bios/`, the core uses Avery Lee's AltirraOS (800, XL/XE and 5200) and Altirra
  BASIC, which are built into it and free to copy. The original ROMs (`ATARIXL.ROM`, `5200.ROM`, `ATARIBAS.ROM`...)
  are taken instead when `bios/` has them, and a few games need them.
- **Buttons, 800:** B and A fire, Y is Space, X Return, START, SELECT and L the console keys (L Option), L2 Esc. L3
  opens the core's on-screen keyboard. R2 fast-forwards, as in the other 2D systems (the core gives it the Help key,
  which few games use). A USB or Bluetooth keyboard is the Atari's keyboard.
- **Buttons, 5200:** B and A fire, START Start, SELECT Pause, and the keypad on X (*), Y (#), L, R, L2, R2 and L3
  (0, 1, 2, 3, 7); R3 opens the on-screen keypad for the rest. The RG DS Plus has no R3: there a game that wants
  another number takes it from a USB or Bluetooth keyboard, or a button given to R3 in RetroArch's Controls. R2
  stays the keypad's 3 here: 5200 games ask for their numbers on it.

## PSP and Dreamcast: EasyPSP and EasyCast (RG DS Plus)

PSP games (`roms/psp`: `.iso .cso .chd .pbp`) start in [EasyPSP](https://github.com/artmanul7/easypsp) (PPSSPP) and
Dreamcast games (`roms/dreamcast`: `.chd .cdi .gdi .cue .m3u`; an original BIOS, optional, in `bios/dc`) in
[EasyCast](https://github.com/artmanul7/easycast) (Flycast), both by artmanul7 and made for the RG DS Plus. They are not
in the image: each is its author's release on the card (`banana/easypsp`, `banana/easycast`: `current` names the
version in `runtime/<version>`, `userdata` holds settings, saves and logs), with Arm's Mali driver for Vulkan in it,
which BananaOS doesn't ship. `run-easy` (the launcher of both systems) starts the game in the version on the card;
with none there it fetches the emulator's own installer from its latest release and runs it first (Wi-Fi; about 35 MB
for EasyCast, 50 MB for EasyPSP; the installer checks the download's SHA-256 and that its GPU module is built for the
running kernel). Updates are the emulators' own (EasyCast: Settings > About; EasyPSP: Settings > System > EasyPSP); a
BananaOS update with a new kernel needs a release of theirs built for it, and until then their start says so.

While a game runs they unload Panfrost and load Arm's kernel driver (`mali_kbase.ko`), and swap back at the end. The
menu draws with Panfrost, so `run-easy` makes sure of the way back: a quit from outside (the menu's, a shutdown's
TERM) is sent to the emulator, not to the Python launcher around it (EasyPSP's would die before swapping back), and
after every game the Mali module is taken out and Panfrost loaded if they aren't already, and a panel left dark is
lit. On the RG DS EasyCast starts nothing (the emulators were made and tested for the RG DS Plus only), and a PSP game
starts in the image's PPSSPP (`run-psp`: its saves, states and settings in `saves/ppsspp/PSP`). Quit:
Select + Menu (EasyPSP), the emulator's own menu (EasyCast). The game is on one screen, the other is dark.

## Game & Watch (MAME)

Nintendo's Game & Watch through MAME's own driver (`hh_sm510`), with the user's MAME ROM zips and MAME artwork zips
as they are downloaded: nothing per game in BananaOS, no layouts of its own.

- **The package** (`buildroot/package/mame-gnw`): MAME's 0.289 release built with only that driver
  (`SUBTARGET=gnw SOURCES=src/mame/handheld/hh_sm510.cpp`), SDL2 and its GLES renderer, at most 6 compilers (some
  of MAME's files take 1–2 GB each to compile). `/usr/bin/mame-gnw`, 41 MB. Patches in
  `buildroot/patches/mame-gnw`, each saying what and why: no fontconfig (fonts by path, SDL_ttf), quitting on
  `SIGTERM`, the menu on `SIGUSR1`, the LCD drawn at panel width (`BANANA_SVG_MAXW`), the SDL renderer on the two
  panels (GPU cropping, `BANANA_TARGET_HEIGHT`, the panel swap on `SIGUSR2`), no warning screens, a short menu,
  the menu on the top panel and its text size.
- **The display**: one SDL window over both panels (`SDL_VIDEODRIVER=offscreen`, `SDL_BANANA_PANELS=stack`: SDL's
  zero-copy path), the artwork's "Background(s) Only" view. By MAME's own description of the game (`-listxml`): one
  screen on the top panel; two side by side (`screen_left`/`screen_right`) both on the top panel; two one above the
  other on a panel each. Full speed on the Plus with a core to spare (the main thread at 25–75% of one).
- **Input**: SDL's game controller (the pad's line from SDL's database), `/usr/share/banana/mame-gnw/banana.cfg`:
  Start = Game A, Select = Game B, L = Time, R = Alarm, a right-hand pair (Mario Bros.) on X/B. MAME doesn't see F:
  `gw-hotkeys` (in the package) reads the pad beside it: F + Start quits (`SIGTERM`, `SIGKILL` after 5 s), F alone
  opens the menu (`SIGUSR1`; the game paused), L2 swaps the panels (`SIGUSR2`), F + L2 saves a
  screenshot of the view on the panels (`SIGWINCH`, patch 0009) as `/data/screenshots/<game>-<n>.png`.
- **The launcher** (`run-gw`): ROMs in `roms/gameandwatch` on either card, the artwork beside them in `artwork/`;
  MAME's settings in `/data/mame-gnw`, the games' memory (high scores) in `saves/gameandwatch`, the log of the
  last game in `banana/logs/mame-gnw/last.log`.
- **Names and covers** (`gw-meta`, at the menu's start and when a Game & Watch folder changes, in the background,
  waiting while a game plays; it runs MAME only when a game has no name or no cover): names, years and makers from MAME's game list into the folder's `gamelist.xml` (entries already
  there are left alone), covers drawn by MAME from the artwork's "Unit Only" view into `media/box` (none without
  artwork).
- **RomM**: the `g-and-w` platform syncs to `gameandwatch`; its `artwork` folder, which RomM lists as one ROM of
  several files, comes as each game's artwork zip, checked by size (RomM's hashes of those files aren't theirs).
  RomM's covers aren't downloaded (`covers = own` in systems.conf): every game's cover is gw-meta's, synced or copied
  by hand alike. `covers =` in the card's `banana/systems.conf` brings RomM's (box art from its scraper) instead.

## More systems (RetroArch)

Nineteen consoles and handhelds run in RetroArch with cores built into the image (#303, by swouapiy), each in its own
folder under `roms/` with ROCKNIX's names, so a ROCKNIX card works as it is. The first core is systems.conf's; the
others are in Settings › Other systems › the system › Emulator.

| Folder | System | Cores | BIOS in `bios/` |
|---|---|---|---|
| `mastersystem`, `gamegear`, `sg-1000` | Master System, Game Gear, SG-1000 | PicoDrive, Genesis Plus GX, Gearsystem | none |
| `megacd` | Mega CD | PicoDrive, Genesis Plus GX | `bios_CD_U.bin`, `bios_CD_E.bin`, `bios_CD_J.bin` (the games' region) |
| `sega32x` | 32X | PicoDrive | none |
| `fds` | Famicom Disk System | FCEUmm, Nestopia UE, Mesen | `disksys.rom` |
| `ngp`, `ngpc` | Neo Geo Pocket and Color | RACE, Beetle NeoPop | none |
| `wonderswan`, `wonderswancolor` | WonderSwan and Color | Beetle Cygne | none |
| `atarilynx` | Lynx | Handy, Beetle Lynx | `lynxboot.img` |
| `virtualboy` | Virtual Boy | Beetle VB | none |
| `pokemini` | Pokémon mini | PokeMini | none (optional `bios.min`) |
| `pcengine`, `pcenginecd` | PC Engine and CD | Beetle PCE FAST, Beetle PCE, Geargrafx | CD: `syscard3.pce` |
| `atari2600`, `atari7800` | Atari 2600, Atari 7800 | Stella, Stella 2014; ProSystem | none |
| `coleco` | ColecoVision | Gearcoleco | `colecovision.rom` |
| `intellivision` | Intellivision | FreeIntv | `exec.bin`, `grom.bin` |
| `vectrex` | Vectrex | vecx | none |
| `odyssey` | Odyssey 2 | O2EM | `o2rom.bin` |

The BIOS files are the user's own; none is in the image. R2 fast-forwards, except in the five systems whose games use it
(Intellivision's Enter, Odyssey 2's key 4, ColecoVision's keypad 6, Virtual Boy's right pad, WonderSwan's vertical
Y pad), and Display appropriate gives the handhelds the LCD look and the consoles the CRT look (Virtual Boy and Vectrex
none). The same change adds more cores for the systems main already had (Gearboy, VBA-M, Nestopia UE, Mesen,
Snes9x 2010, Genesis Plus GX, SwanStation, Beetle PSX, ParaLLEl N64, MAME 2003-Plus and FB Alpha 2012) and the
gw core, which no shelf uses yet: Game & Watch runs in MAME (above).

## TIC-80

`[tic-80]` in `systems.conf` runs in RetroArch with the **TIC-80** core (`tic80`, package
`buildroot/package/libretro-tic80`), built with Lua only: most carts are written in Lua, and the other script
engines (JavaScript, Ruby, Wren, Fennel, Python and the rest) would add their libraries and build time for a few carts.
A cart in another language is handed to Lua, which stops with an error. Carts are `.tic` files, or `.png` cart
pictures, in `roms/tic-80`; they are free downloads from tic.computer and there is no BIOS. The pad's A, B, X and Y are TIC-80's;
the core uses R2 and L2 as the mouse's buttons and L as its slow-pointer key, so R2 doesn't fast-forward here.
A cart's saved data (its `pmem`) is RetroArch's save file in `/data/saves`.
