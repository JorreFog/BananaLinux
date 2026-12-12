#!/bin/sh
# banana-ui's headless test: a test library, then the menu's three views at both panel sizes, checked for what
# must hold (the right view after each button, a game launched from the ready screen, frames rendered) and
# timed. The PNGs are left in $OUT for a look.
set -e
# the clock every headless render draws: the same one for the whole suite. The library screens show the time, and
# two renders a minute apart drew different pictures, so a check that compares one run's picture with another's failed
# whenever a minute boundary fell between them (the verbatim check, which compares English with a test language).
export BANANA_FAKE_NOW=1767225600
# a /run of its own, where this can make one (root, with unshare: a container, a build machine): banana-ui keeps a few
# files in /run/banana whatever --data says (the box art's and the sync's progress, the recorder's socket), and the
# last check below makes that folder. With it there, one run's files were the next run's menus' (the setup's box art
# slide found a fetch "running"): as root the suite passed once on a machine and failed from then on. Without the
# rights for it, as before (/run can't be written then, and nothing is left there)
# ...and a /data of its own the same way: Settings writes the emulators' own files where they are on the handheld
# (/data/bananads/bananads.conf, /data/retroarch/retroarch.cfg) whatever --data says, so as root the checks changed
# this machine's /data, and found there what the run before had set (BANANA_TEST_OWN_DATA: it is this run's alone)
# ...and processes of its own where it can (a PID namespace, its own /proc): Settings tells bananad of a change with a
# SIGHUP to every process named bananad that /proc shows, and the headless menus here sent theirs to this machine's
# own too (a developer's, or a sleep test's beside this run). There the suite is a child of a shell of its own, the
# namespace's init, and a stand-in bananad out here (a copy of sleep, which a SIGHUP ends) must outlive it; where
# only the mount namespace is allowed, that alone, as before
if [ -z "$BANANA_TEST_OWN_RUN" ] && [ "$(id -u)" = 0 ] && unshare -m true 2>/dev/null; then
    own='mount -t tmpfs tmpfs /run 2>/dev/null
        mkdir -p /data 2>/dev/null && mount -t tmpfs tmpfs /data 2>/dev/null && export BANANA_TEST_OWN_DATA=1
        '
    if unshare -m -p -f --mount-proc true 2>/dev/null; then
        SB=$(mktemp -d); cp "$(command -v sleep)" "$SB/bananad"; "$SB/bananad" 7200 & B=$!
        BANANA_TEST_OWN_RUN=1 unshare -m -p -f --kill-child --mount-proc sh -c "$own"'"$0" "$@"' "$0" "$@" && r=0 || r=$?
        case $(awk '{print $3}' "/proc/$B/stat" 2>/dev/null) in    # (ended: gone, or a zombie not reaped yet)
            ''|Z) echo "FAIL: the menus' SIGHUP reached a process named bananad outside the test"; r=1 ;;
            *) kill $B ;;
        esac
        rm -rf "$SB"; exit $r
    fi
    BANANA_TEST_OWN_RUN=1 exec unshare -m sh -c "$own"'exec "$0" "$@"' "$0" "$@"
fi
HERE=$(cd "$(dirname "$0")/.." && pwd)
OUT=${OUT:-$HERE/tests/out}
FX=$OUT/fixture
rm -rf "$OUT"; mkdir -p "$OUT"
"$HERE/tests/fixture.sh" "$FX" >/dev/null
fail=0
# the systems list: the card's systems.conf merged over the image's per system (systems-merge), and the history of old
# defaults it uses up to date with git (tools/systems-history.sh)
sh "$HERE/tests/systems-merge.sh" || fail=1
sh "$HERE/../tools/systems-history.sh" --check || fail=1
# the Save Mover puts each save where the card's sync and emulators look (node, when there is one)
if command -v node >/dev/null; then node "$HERE/tests/save-mover-test.js" > "$OUT/save-mover-test.log" 2>&1 || { echo "FAIL the Save Mover: $(grep FAIL "$OUT/save-mover-test.log" | head -3)"; fail=1; }
else echo "SKIP the Save Mover's test (no node here)"; fi
# the Pokémon companion's decoder (on data made from the documented layouts), and the made-up game and replies it
# leaves in $OUT for the game panel's run below
make -s -C "$HERE" tests/pokemon-test >/dev/null && "$HERE/tests/pokemon-test" "$OUT" 2> "$OUT/pokemon-test.log" || { echo "FAIL the Pokémon companion's decoder: $(grep FAIL "$OUT/pokemon-test.log" | head -3)"; fail=1; }
# the game companion's engine (matching, reads, values), and the made-up ROMs and replies for the game panel's run below
make -s -C "$HERE" tests/gamecomp-test >/dev/null && "$HERE/tests/gamecomp-test" "$OUT" "$HERE/tests/companions" "$HERE/../system/rootfs/usr/share/banana/companions" 2> "$OUT/gamecomp-test.log" || { echo "FAIL the game companion's engine: $(grep FAIL "$OUT/gamecomp-test.log" | head -3)"; fail=1; }
make -s -C "$HERE" tests/complink-test >/dev/null && TMPDIR="$OUT" "$HERE/tests/complink-test" 2> "$OUT/complink-test.log" || { echo "FAIL the companion's shared-memory link: $(grep FAIL "$OUT/complink-test.log" | head -3)"; fail=1; }
# the DS Pokémon companion's ROM reader: containers and text on data made from the documented layouts (the player's
# own ROMs: tests/nds-rom-test <roms dir> [cache dir], on a PC that has them)
make -s -C "$HERE" tests/nds-rom-test >/dev/null && "$HERE/tests/nds-rom-test" 2> "$OUT/nds-rom-test.log" || { echo "FAIL the DS companion's ROM reader: $(grep FAIL "$OUT/nds-rom-test.log" | head -3)"; fail=1; }
# the DS Pokémon companion's region maps: the marker and the cache on made-up data (with NDS_ROMS=<the player's own ROMs>
# set, every game's town map too; tests/nds-townmap-test <roms dir> <out dir> writes them with the spots outlined)
make -s -C "$HERE" tests/nds-townmap-test >/dev/null && "$HERE/tests/nds-townmap-test" 2> "$OUT/nds-townmap-test.log" || { echo "FAIL the DS companion's region maps: $(grep FAIL "$OUT/nds-townmap-test.log" | head -3)"; fail=1; }
# the DS Pokémon companion's guide: the validator on the shipped data, then the loader on a made-up file and on the data
GD="$HERE/../system/rootfs/usr/share/banana/companions/nds-pokemon"
python3 -I "$HERE/../tools/companions/nds-validate.py" -q > "$OUT/nds-validate.log" 2>&1 || { echo "FAIL the DS Pokémon guide data: $(grep -m3 error "$OUT/nds-validate.log")"; fail=1; }
make -s -C "$HERE" tests/guide-test >/dev/null && "$HERE/tests/guide-test" "$HERE/tests/nds-guide" "$GD" > "$OUT/guide-test.log" 2>&1 || { echo "FAIL the DS Pokémon guide's loader: $(grep -m3 FAIL "$OUT/guide-test.log")"; fail=1; }
# the DS Pokémon companion's pages on made-up games: every page at both sizes and in a few themes as PNGs
# ($OUT/nds-pages/, for a look), and their touches (tabs, rows, dragging, Normal/Shiny, Back to game)
make -s -C "$HERE" tests/nds-pages-test >/dev/null && "$HERE/tests/nds-pages-test" "$OUT" "$HERE/assets/rnds" "$HERE/../system/rootfs/usr/share/banana/themes" 2> "$OUT/nds-pages-test.log" || { echo "FAIL the DS companion's pages: $(grep FAIL "$OUT/nds-pages-test.log" | head -3)"; fail=1; }
# the DS Pokémon companion's RAM reader (synthetic RAM in every game's layout)
make -s -C "$HERE" tests/nds-ram-test >/dev/null && "$HERE/tests/nds-ram-test" 2> "$OUT/nds-ram-test.log" || { echo "FAIL the DS companion's RAM reader: $(grep FAIL "$OUT/nds-ram-test.log" | head -3)"; fail=1; }
# the GBA Pokémon games' ROM data for the DS companion's pages (src/gba/gen3rom.*): header checks, and on the player's own
# ROMs when GBA_ROMS names a folder of them (tests/gba-rom-test <roms dir> [png dir] on a PC that has them)
# (and each ROM's guide: every place a zone of it, every milestone's foe one of its trainers)
make -s -C "$HERE" tests/gba-rom-test >/dev/null && BANANA_GBA_GUIDE="$HERE/../system/rootfs/usr/share/banana/companions/gba-pokemon" "$HERE/tests/gba-rom-test" 2> "$OUT/gba-rom-test.log" || { echo "FAIL the GBA companion's ROM reader: $(grep FAIL "$OUT/gba-rom-test.log" | head -3)"; fail=1; }
# the pokeemerald-expansion ROM hacks (src/gba/expansion.*): the smol decoder, and the owner's four hacks when GBA_HACKS
# (default ~/gba-companion/hacks) has them
make -s -C "$HERE" tests/gba-exp-test >/dev/null && "$HERE/tests/gba-exp-test" 2> "$OUT/gba-exp-test.log" || { echo "FAIL the GBA companion's expansion hacks: $(grep FAIL "$OUT/gba-exp-test.log" | head -3)"; fail=1; }
make -s -C "$HERE" tests/nds-romfile-test >/dev/null && "$HERE/tests/nds-romfile-test" 2> "$OUT/nds-romfile-test.log" || { echo "FAIL the DS companion's zipped games: $(grep FAIL "$OUT/nds-romfile-test.log" | head -3)"; fail=1; }
make -s -C "$HERE" tests/nds-logic-test >/dev/null && "$HERE/tests/nds-logic-test" 2> "$OUT/nds-logic-test.log" || { echo "FAIL the DS companion's advice: $(grep FAIL "$OUT/nds-logic-test.log" | head -3)"; fail=1; }
make -s -C "$HERE" tests/soft-base-test >/dev/null && "$HERE/tests/soft-base-test" 2> "$OUT/soft-base-test.log" || { echo "FAIL the software backend's background copy: $(grep FAIL "$OUT/soft-base-test.log" | head -3)"; fail=1; }
make -s -C "$HERE" tests/gba-live-test >/dev/null && "$HERE/tests/gba-live-test" 2> "$OUT/gba-live-test.log" || { echo "FAIL the GBA companion's state: $(grep FAIL "$OUT/gba-live-test.log" | head -3)"; fail=1; }
# the Achievements page's data: the systems' consoles, the server's replies, the card's cache, the ROM's hash (a .zip's
# too), the loader's states against made-up replies (never a session started)
make -s -C "$HERE" tests/ach-test >/dev/null && "$HERE/tests/ach-test" "$OUT" 2> "$OUT/ach-test.log" || { echo "FAIL the achievements list's data: $(grep FAIL "$OUT/ach-test.log" | head -3)"; fail=1; }
# the left stick as a d-pad: its deadzone and hysteresis
make -s -C "$HERE" banana-scrape >/dev/null && sh "$HERE/tests/scrape-test.sh" "$HERE/banana-scrape" "$OUT" 2> "$OUT/scrape-test.log" || { echo "FAIL banana-scrape: $(grep FAIL "$OUT/scrape-test.log" | head -3)"; fail=1; }
make -s -C "$HERE" tests/boxart-pick-test >/dev/null && "$HERE/tests/boxart-pick-test" "$OUT" 2> "$OUT/boxart-pick-test.log" || { echo "FAIL which box art each screen shows: $(grep FAIL "$OUT/boxart-pick-test.log" | head -3)"; fail=1; }
# a PBP's own name from its PARAM.SFO: EBOOT.PBP matched by its TITLE, malformed ones by their file's name
make -s -C "$HERE" tests/pbp-test >/dev/null && "$HERE/tests/pbp-test" "$OUT" 2> "$OUT/pbp-test.log" || { echo "FAIL a PBP's own name: $(grep FAIL "$OUT/pbp-test.log" | head -3)"; fail=1; }
make -s -C "$HERE" tests/input-test >/dev/null && "$HERE/tests/input-test" 2> "$OUT/input-test.log" || { echo "FAIL the stick: $(grep FAIL "$OUT/input-test.log" | head -3)"; fail=1; }
# the reader's text: encodings, line ends, a file that isn't text, the wrap
make -s -C "$HERE" tests/textfile-test >/dev/null && "$HERE/tests/textfile-test" 2> "$OUT/textfile-test.log" || { echo "FAIL the reader's text: $(grep FAIL "$OUT/textfile-test.log" | head -3)"; fail=1; }
# the JSON reader's strings: a \u escape that isn't four hex digits refused, a surrogate alone read as U+FFFD
make -s -C "$HERE" tests/json-test >/dev/null && "$HERE/tests/json-test" 2> "$OUT/json-test.log" || { echo "FAIL the JSON reader's strings: $(grep FAIL "$OUT/json-test.log" | head -3)"; fail=1; }
make -s -C "$HERE" tests/gbarun-test >/dev/null && "$HERE/tests/gbarun-test" 2> "$OUT/gbarun-test.log" || { echo "FAIL the Game Boy Advance line beside GBA DS: $(grep FAIL "$OUT/gbarun-test.log" | head -3)"; fail=1; }
# the translations: a line's %d takes a number only, not a game's or a file's name
make -s -C "$HERE" tests/lang-raw-test >/dev/null && "$HERE/tests/lang-raw-test" "$OUT" 2> "$OUT/lang-raw-test.log" || { echo "FAIL the translations: $(grep FAIL "$OUT/lang-raw-test.log" | head -3)"; fail=1; }
# the speaker EQ: profiles parsed as Equalizer APO's, the curves against reference values, headroom, no clipping, stability
make -s -C "$HERE" tests/eq-test >/dev/null && "$HERE/tests/eq-test" > "$OUT/eq-test.log" || { echo "FAIL the speaker EQ: $(grep FAIL "$OUT/eq-test.log" | head -3)"; fail=1; }
# the menu's WAV reader: a theme's broken sample rate is refused, not divided by
make -s -C "$HERE" tests/wav-test >/dev/null && "$HERE/tests/wav-test" "$OUT" 2> "$OUT/wav-test.log" || { echo "FAIL the menu's WAV reader: $(grep FAIL "$OUT/wav-test.log" | head -3)"; fail=1; }
# a failed atomic commit is logged and retried once with ALLOW_MODESET (kms.cpp's light-up)
make -s -C "$HERE" tests/kms-retry-test >/dev/null && "$HERE/tests/kms-retry-test" 2> "$OUT/kms-retry-test.log" || { echo "FAIL the display's commit retry: $(grep FAIL "$OUT/kms-retry-test.log" | head -3)"; fail=1; }
make -s -C "$HERE" tests/colors-test >/dev/null && "$HERE/tests/colors-test" "$OUT" 2> "$OUT/colors-test.log" || { echo "FAIL the screen colours' file: $(grep FAIL "$OUT/colors-test.log" | head -3)"; fail=1; }
# settings.conf made whole at the start: Swap A/B and X/Y, two rows now (#343), as a card from before had it
make -s -C "$HERE" tests/settings-test >/dev/null && "$HERE/tests/settings-test" 2> "$OUT/settings-test.log" || { echo "FAIL settings.conf at the start: $(grep FAIL "$OUT/settings-test.log" | head -3)"; fail=1; }
# the entries Settings > System > Apps in play time leaves out (#348): apps, not games or ports
make -s -C "$HERE" tests/playtime-test >/dev/null && "$HERE/tests/playtime-test" 2> "$OUT/playtime-test.log" || { echo "FAIL apps in play time: $(grep FAIL "$OUT/playtime-test.log" | head -3)"; fail=1; }
# a game's play time without the time the lid was shut or the handheld asleep (#338: hours on the charger counted)
make -s -C "$HERE" tests/away-test >/dev/null && "$HERE/tests/away-test" 2> "$OUT/away-test.log" || { echo "FAIL play time while away: $(grep FAIL "$OUT/away-test.log" | head -3)"; fail=1; }
make -s -C "$HERE" tests/lang-test >/dev/null && "$HERE/tests/lang-test" "$HERE/assets/lang" 2> "$OUT/lang-test.log" || { echo "FAIL the menu's languages: $(grep FAIL "$OUT/lang-test.log" | head -3)"; fail=1; }
make -s -C "$HERE" tests/sd2-race-test >/dev/null && "$HERE/tests/sd2-race-test" "$OUT" 2> "$OUT/sd2-race-test.log" || { echo "FAIL the second card boot race: $(grep FAIL "$OUT/sd2-race-test.log" | head -3)"; fail=1; }
make -s -C "$HERE" tests/pico8-art-test >/dev/null && "$HERE/tests/pico8-art-test" "$OUT" 2> "$OUT/pico8-art-test.log" || { echo "FAIL PICO-8 cart artwork: $(grep FAIL "$OUT/pico8-art-test.log" | head -3)"; fail=1; }
make -s -C "$HERE" tests/portmaster-art-test >/dev/null && "$HERE/tests/portmaster-art-test" 2> "$OUT/portmaster-art-test.log" || { echo "FAIL PortMaster artwork: $(grep FAIL "$OUT/portmaster-art-test.log" | head -3)"; fail=1; }
make -s -C "$HERE" tests/arcade-tile-test >/dev/null && "$HERE/tests/arcade-tile-test" "$OUT" 2> "$OUT/arcade-tile-test.log" || { echo "FAIL the Arcade tile: $(grep FAIL "$OUT/arcade-tile-test.log" | head -3)"; fail=1; }
# the save sync's blank saves, vault and journal
make -s -C "$HERE" tests/vault-test >/dev/null && rm -rf "$OUT/vault-card" && "$HERE/tests/vault-test" "$OUT/vault-card" 2> "$OUT/vault-test.log" || { echo "FAIL the save sync's vault: $(grep FAIL "$OUT/vault-test.log" | head -3)"; fail=1; }
make -s -C "$HERE" tests/gamesync-test >/dev/null && "$HERE/tests/gamesync-test" "$OUT/gamesync" 2> "$OUT/gamesync-test.log" || { echo "FAIL the sync around a game: $(grep FAIL "$OUT/gamesync-test.log" | head -3)"; fail=1; }
make -s -C "$HERE" tests/paths-test >/dev/null && rm -rf "$OUT/paths-card" && sh "$HERE/tests/paths-test.sh" "$OUT/paths-card" 2> "$OUT/paths-test.log" || { echo "FAIL the save sync's save paths: $(grep FAIL "$OUT/paths-test.log" | head -3)"; fail=1; }
# every icon the theme's systems.cfg names is there (Poketool's tile pointed at the old Bank & Trade logo)
awk '!/^#/ && NF >= 3 && $2 != "-" { print $2 }' "$HERE/assets/rnds/systems.cfg" | while read -r ic; do
    [ -f "$HERE/assets/rnds/icons/$ic" ] || { echo "FAIL systems.cfg: no icons/$ic"; exit 1; }
done || fail=1
grep -q '^rocknixdsbank .* poketool\.png ' "$HERE/assets/rnds/systems.cfg" || { echo "FAIL systems.cfg: Poketool's tile isn't its own logo"; fail=1; }
# fileops' job on its own thread, as on the handheld (the runs below do it in sync mode): Stop in a file, a move between
# file systems stopped, quitting in the middle, long names; with ThreadSanitizer where the compiler and kernel have it.
# And on the cards' own file systems where this machine lets us make them (root, losetup, mkfs.vfat and mkfs.exfat: a
# privileged container will do): an exFAT image mounted as rcS mounts the data card and a FAT32 one as the sd2 script
# mounts the second, with those scripts' own options, for what tmpfs can't show (fileops-test's card())
FT=$OUT/fileops-test FTLOG=$OUT/fileops-test.log
O2=$OUT; [ -w /dev/shm ] && [ "$(stat -c %d /dev/shm)" != "$(stat -c %d "$OUT")" ] && O2=/dev/shm
CD="" LF="" LE=""
cards_up()
{
    why="not root"; [ "$(id -u)" = 0 ] || return 1
    for t in losetup mkfs.vfat mkfs.exfat; do why="no $t"; command -v $t >/dev/null || return 1; done
    exopt=$(sed -n 's|.*mount -t exfat -o \([^ ]*\) .* /data .*|\1|p' "$HERE/../system/rootfs/etc/init.d/rcS" | head -n 1)
    fatopt=$(sed -n 's|.*mount -t vfat -o \([^ ]*\) .*|\1|p' "$HERE/../system/rootfs/usr/libexec/banana/sd2" | head -n 1)
    why="rcS's or sd2's mount options not found"; [ -n "$exopt" ] && [ -n "$fatopt" ] || return 1
    why="the images couldn't be made"
    CD=$(mktemp -d) && mkdir "$CD/fat" "$CD/ex" && truncate -s 128M "$CD/fat.img" "$CD/ex.img" &&
        mkfs.vfat -F 32 "$CD/fat.img" >/dev/null 2>&1 && mkfs.exfat "$CD/ex.img" >/dev/null 2>&1 || return 1
    why="no loop device (not a privileged container?)"
    LF=$(losetup -f --show "$CD/fat.img" 2>/dev/null) && LE=$(losetup -f --show "$CD/ex.img" 2>/dev/null) || return 1
    why="vfat or exfat can't be mounted"
    mount -t vfat -o "$fatopt" "$LF" "$CD/fat" 2>/dev/null && mount -t exfat -o "$exopt" "$LE" "$CD/ex" 2>/dev/null
}
cards_down()
{
    [ -n "$CD" ] || return 0
    umount "$CD/fat" "$CD/ex" 2>/dev/null || true
    for l in $LF $LE; do losetup -d $l 2>/dev/null || true; done
    rm -rf "$CD" || true
    CD="" LF="" LE=""
}
trap cards_down EXIT; trap 'exit 1' INT TERM
cards_up || { cards_down; echo "note: fileops on FAT32 and exFAT skipped: $why"; }
TSAN=-fsanitize=thread
echo 'int main() { return 0; }' | ${CXX:-g++} -x c++ $TSAN -o "$OUT/tsan-probe" - 2>/dev/null && "$OUT/tsan-probe" 2>/dev/null || TSAN=
if ${CXX:-g++} -std=c++17 -O1 -g $TSAN -o "$FT" "$HERE/tests/fileops-test.cpp" "$HERE/src/fileops.cpp" -lpthread; then
    "$FT" "$OUT" "$O2" ${CD:+"$CD/fat" "$CD/ex"} > "$FTLOG" 2>&1 || { echo "FAIL: fileops-test (see $FTLOG)"; fail=1; }
    grep -q "WARNING: ThreadSanitizer" "$FTLOG" && { echo "FAIL: fileops-test: a data race (see $FTLOG)"; fail=1; }
else echo "FAIL: fileops-test doesn't build"; fail=1; fi
cards_down; trap - EXIT INT TERM
# the line a Game Boy Advance game starts with when GBA DS has taken over the list (#322, gbarun.h): a Pokémon game
# (the decoder test's made-up Emerald) gets Banana's own line while the Pokémon companion is on, any other game GBA DS's,
# the game page's choice (banana/gba-per-game.conf) wins; Banana's own list is left as it is
GR=$OUT/gbarun; rm -rf "$GR"; mkdir -p "$GR/data" "$GR/roms/gba" "$GR/gbads"
: > "$GR/gbads/launch.sh"
GBL="if [ -f '$GR/gbads/banana-play.sh' ]; then bash '$GR/gbads/banana-play.sh' %ROM%; else /usr/libexec/banana/run''-retroarch gpsp %ROM%; fi"
sed "/^\[gba\]/,/^\[/s#^run = .*#run = $GBL#" "$HERE/../system/rootfs/etc/banana/systems.conf" > "$GR/systems-gbads.conf"
printf '[gba]\n# gba-ds: run = /usr/libexec/banana/run-retroarch mgba %%ROM%%\nrun = %s\n' "$GBL" > "$GR/data/systems.conf"
cp "$OUT/poke.gba" "$GR/roms/gba/Emerald.gba"
head -c 512 /dev/zero > "$GR/roms/gba/Other.gba"
gbarun() { "$HERE/banana-ui" --headless "$GR/" --size 640x480 --assets "$HERE/assets/rnds" --systems "$1" --roms "$GR/roms" --data "$GR/data" \
    --script "gbarun $GR/roms/gba/$2" 2>&1 | sed -n "s#^.*gbarun $GR/roms/gba/$2: ##p"; }
gcheck() { [ "$1" = "$2" ] || { echo "FAIL GBA DS's list ($3): got '$1', want '$2'"; fail=1; }; }
echo "pokemon_companion = on" > "$GR/data/settings.conf"
gcheck "$(gbarun "$GR/systems-gbads.conf" Emerald.gba)" "/usr/libexec/banana/run-retroarch mgba %ROM%" "a Pokémon game, companion on: Banana's own line, the one GBA DS kept"
gcheck "$(gbarun "$GR/systems-gbads.conf" Other.gba)" "$GBL" "another game: GBA DS's line"
echo "pokemon_companion = off" > "$GR/data/settings.conf"
gcheck "$(gbarun "$GR/systems-gbads.conf" Emerald.gba)" "$GBL" "a Pokémon game, companion off: GBA DS's line"
echo "Other.gba = banana" > "$GR/data/gba-per-game.conf"
gcheck "$(gbarun "$GR/systems-gbads.conf" Other.gba)" "/usr/libexec/banana/run-retroarch mgba %ROM%" "another game, BananaOS's chosen on its page"
echo "Emerald.gba = gbads" > "$GR/data/gba-per-game.conf"; echo "pokemon_companion = on" > "$GR/data/settings.conf"
gcheck "$(gbarun "$GR/systems-gbads.conf" Emerald.gba)" "banana-perf performance >/dev/null 2>&1; exec bash '$GR/gbads/launch.sh' %ROM%" "GBA DS chosen on its page: GBA DS, companion or not"
rm -f "$GR/data/gba-per-game.conf" "$GR/data/systems.conf"
gcheck "$(gbarun "$HERE/../system/rootfs/etc/banana/systems.conf" Emerald.gba)" "/usr/libexec/banana/run-retroarch gpsp %ROM%" "Banana's own list: as it is"
for size in 640x480 1024x768; do
    log=$OUT/$size.log
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" \
        --splash "$HERE/assets/splash" --banana "$HERE/assets/banana" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" \
        --script "splash boot-drop 200; splash boot-word 700; splash boot-click 1100 1; home nds; wait 2400; shot home; bench 120; press a; wait 2400; shot lib; press right; wait 2400; shot lib2; bench 120; press a; wait 3000; shot ready; press b; press b; press start; shot settings; press a; press down; shot settings-list; press r; shot settings-page; press b; press r; press r; press r; press r; press r; press a; shot settings-system; press down; press right; shot settings-tz; press b; press b; row Other systems ra_systems; shot settings-other; row Per system configurations ra_sys.gba; shot settings-systems; row Game Boy Advance ra_screen.gba; press right; press right; shot settings-gba; row Game Boy Advance ra_shader.gba; press right; press left; press start; romicon $FX/roms/nds/Yellow Planet [!].zip; romicon $FX/roms/nds/Peel Quest.nds; battery 50; battery 19; shot battery-low; press left; battery 18; battery 14; battery 4; wait 2400; shot battery-empty; battery 3; battery 4 charging; shot battery-charging; battery 19; \
            outro bye-start 0; outro bye-eject 330; outro bye-word 520; outro bye-fall 820; outro bye-crt 1030; outro bye-end 1300" \
        2> "$log" || { echo "FAIL $size: banana-ui exited $?"; fail=1; continue; }
    check() { grep -q "$1" "$log" || { echo "FAIL $size: no '$1'"; fail=1; }; }
    check "press a: used, view 1"          # home -> the DS library
    check "press right: used, view 1 sys 2 game 1"
    check "press a: used, view 2"          # library -> ready screen
    check "launch 1: .*Monkey Puzzle League.nds"
    check "splash boot-click at 1100 ms"
    check "press start: settings open"
    check "press b: settings closed"
    check "romicon .*Yellow Planet \[!\].zip: 32x32, middle #ffe721"     # the icon from inside the zip
    check "romicon .*Peel Quest.nds: none"                             # no banner
    grep -q '^timezone = [^U]' "$FX/data/settings.conf" || { echo "FAIL $size: the time zone wasn't saved"; fail=1; }
    check "battery 19%: notice Battery low: 19%"
    check "press left: notice hidden"
    check "battery 4%: notice Battery nearly empty: 4%"
    check "battery 14%: notice Battery low: 14%"    # the steps: 20, 15, 10, 5, then each percent
    check "battery 3%: notice Battery nearly empty: 3%"
    check "battery 4%: notice hidden"      # the charger on
    check "outro cue eject"                 # the shutdown animation: the cartridge popped out
    for s in bye-start bye-eject bye-word bye-fall bye-crt; do
        for p in top bot; do
            f=$OUT/$size-$s-$p.png
            [ -s "$f" ] || { echo "FAIL $size: no $f"; fail=1; continue; }
            [ "$(convert "$f" -format '%[fx:standard_deviation>0.01]' info:)" = 1 ] || { echo "FAIL $size: $f is blank"; fail=1; }
        done
    done
    for p in top bot; do     # the shutdown ends on black panels
        [ "$(convert "$OUT/$size-bye-end-$p.png" -format '%[fx:maxima]' info:)" = 0 ] || { echo "FAIL $size: the shutdown's last frame isn't black ($p)"; fail=1; }
    done
    [ "$(grep -c 'notice Battery low: 19%' "$log")" = 2 ] || { echo "FAIL $size: the notice didn't come back after charging"; fail=1; }
    grep -q "battery 18%" "$log" && { echo "FAIL $size: a second notice in the same step"; fail=1; }
    # Other systems > a system's own values (ra_screen.gba Bottom kept; ra_shader.gba set and back to Same as all: no line)
    if [ $size = 640x480 ]; then
        grep -q '^ra_screen.gba = bottom$' "$FX/data/settings.conf" || { echo "FAIL $size: Game Boy Advance > Screen: Bottom wasn't kept: $(grep '^ra_screen' "$FX/data/settings.conf")"; fail=1; }
        grep -q '^ra_shader.gba' "$FX/data/settings.conf" && { echo "FAIL $size: Game Boy Advance > Shader back to Same as all kept a line"; fail=1; }
    fi
    for s in boot-drop boot-word boot-click home lib lib2 ready settings settings-list settings-system settings-tz settings-other settings-systems settings-gba battery-low battery-empty battery-charging; do
        for p in top bot; do
            f=$OUT/$size-$s-$p.png
            [ -s "$f" ] || { echo "FAIL $size: no $f"; fail=1; continue; }
            # a frame that is one flat colour means nothing was drawn
            [ "$(convert "$f" -format '%[fx:standard_deviation>0.01]' info:)" = 1 ] || { echo "FAIL $size: $f is blank"; fail=1; }
        done
    done
    # Wi-Fi: Settings > Network, the networks from a stand-in wifi script, a password typed by touch, joining,
    # forgetting, an open network and a WPA3-only one (Settings > Network > Network, by its row)
    wlog=$OUT/$size-wifi.log
    rm -f "$FX/data/wifi.conf"
    key() { for rc in "$@"; do awk -v rc=$rc 'BEGIN { split(rc, a, ","); printf "touch 1 %.0f %.0f; ", 18 + a[2] * 60.4 + 27, 80 + a[1] * 66 + 29 }'; done; }
    BANANA_WIFI="$HERE/tests/fake-wifi.sh" FAKE_WIFI_CONF="$FX/data/wifi.conf" "$HERE/banana-ui" --headless "$OUT/$size-" --size $size \
        --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" \
        --script "home nds; press start; press r; press r; press r; press a; press up; shot wifi-row; press up; shot share-row; press down; press a; shot wifi-list; press a; \
            $(key 3,4 2,0 3,5) press start; shot wifi-short; $(key 2,0 3,5 2,0 0,0 0,1) shot wifi-keys; press start; wait 2500; shot wifi-joined; \
            press y; press down; press down; press a; wait 2500; press up; press a; press x; $(key 1,0 1,1 1,2 1,3 1,4 1,5 4,0 1,6 1,7) press start; \
            wait 2500; shot wifi-end" 2> "$wlog" || { echo "FAIL $size: banana-ui (Wi-Fi) exited $?"; fail=1; }
    conf=$FX/data/wifi.conf
    [ "$(sed -n 's/^[[:space:]]*ssid=//p' "$conf" | tr '\n' '|')" = '"Neighbour 5G"|"Cafe Free"|' ] || { echo "FAIL $size: wifi.conf networks: $(grep ssid= "$conf" | tr -d '\t' | tr '\n' ' ')"; fail=1; }
    grep -q 'psk="QWERTYui"' "$conf" && grep -q 'key_mgmt=SAE' "$conf" && grep -q 'ieee80211w=2' "$conf" || { echo "FAIL $size: the WPA3 network's block"; fail=1; }
    grep -q 'key_mgmt=NONE' "$conf" || { echo "FAIL $size: the open network's block"; fail=1; }
    grep -q 'priority=2' "$conf" || { echo "FAIL $size: the last network joined isn't first"; fail=1; }
    for s in wifi-row wifi-list wifi-short wifi-keys wifi-joined wifi-end; do
        [ -s "$OUT/$size-$s-top.png" ] && [ -s "$OUT/$size-$s-bot.png" ] || { echo "FAIL $size: no $s shot"; fail=1; }
    done
    # a saved network (#40): A joins it with the password wifi.conf already has, no keyboard; its block moves first
    # with the highest priority, its psk as it was
    nlog=$OUT/$size-wifi-saved.log
    printf 'ctrl_interface=/run/wpa\nnetwork={\n\tssid="Cafe Free"\n\tkey_mgmt=NONE\n\tpriority=2\n}\nnetwork={\n\tssid="Banana Home"\n\tpsk="oldpassw"\n\tpriority=1\n}\n' > "$conf"
    BANANA_WIFI="$HERE/tests/fake-wifi.sh" FAKE_WIFI_CONF="$conf" "$HERE/banana-ui" --headless "$OUT/$size-" --size $size \
        --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" \
        --script "home nds; press start; press r; press r; press r; press a; press up; press a; wait 2500; shot wifi-saved-list; press a; shot wifi-saved; wait 2500; shot wifi-saved-joined" 2> "$nlog" || { echo "FAIL $size: banana-ui (saved Wi-Fi) exited $?"; fail=1; }
    [ "$(sed -n 's/^[[:space:]]*ssid=//p' "$conf" | tr '\n' '|')" = '"Banana Home"|"Cafe Free"|' ] || { echo "FAIL $size: saved network not moved first: $(grep ssid= "$conf" | tr -d '\t' | tr '\n' ' ')"; fail=1; }
    grep -q 'psk="oldpassw"' "$conf" && grep -q 'priority=3' "$conf" && [ "$(grep -c priority= "$conf")" = 2 ] || { echo "FAIL $size: the saved block: $(tr -d '\t' < "$conf" | tr '\n' ' ')"; fail=1; }
    rm -f "$conf"
    # Bluetooth: Settings > Network > Bluetooth (its page) > Bluetooth switched on (the script's up), Bluetooth devices: a search (a stand-in
    # bluetooth script: headphones, a pad, an 8BitDo that refuses), the headphones paired (and connected), forgotten,
    # the 8BitDo's refusal, the headphones paired again, then Bluetooth off (down); settings.conf keeps it off
    blog=$OUT/$size-bt.log; BT=$OUT/$size-bt; rm -rf "$BT"
    BANANA_BLUETOOTH="$HERE/tests/fake-bluetooth.sh" FAKE_BT="$BT" "$HERE/banana-ui" --headless "$OUT/$size-" --size $size \
        --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" \
        --script "home nds; press start; row Network net_bt; shot bt-row; press a; press right; wait 300; \
            press down; shot bt-devices-row; press a; shot bt-list; press down; press a; shot bt-paired; press y; shot bt-forgot; press up; press a; shot bt-refused; \
            press down; press a; press b; press up; press left; wait 300; shot bt-off; press down; press down; press right; wait 300; shot bt-audio" 2> "$blog" || { echo "FAIL $size: banana-ui (Bluetooth) exited $?"; fail=1; }
    [ "$(grep -v '^devices$' "$BT/log" 2>/dev/null | tr '\n' '|')" = "up|up|scan|pair AA:BB:CC:DD:EE:01|forget AA:BB:CC:DD:EE:01|pair AA:BB:CC:DD:EE:03|pair AA:BB:CC:DD:EE:01|down|audio|" ] \
        || { echo "FAIL $size: the bluetooth script's calls: $(tr '\n' '|' < "$BT/log" 2>/dev/null)"; fail=1; }
    [ "$(cat "$BT/paired" 2>/dev/null)" = AA:BB:CC:DD:EE:01 ] || { echo "FAIL $size: paired at the end: $(cat "$BT/paired" 2>/dev/null)"; fail=1; }
    grep -q '^bluetooth = off$' "$FX/data/settings.conf" && grep -q '^bt_audio = quality$' "$FX/data/settings.conf" || { echo "FAIL $size: settings.conf: $(grep -E 'bluetooth|bt_audio' "$FX/data/settings.conf" | tr '\n' ' ')"; fail=1; }
    sed -i '/^bt_audio = /d' "$FX/data/settings.conf"	# (the next size starts at the default again)
    for s in bt-row bt-devices-row bt-list bt-paired bt-forgot bt-refused bt-off bt-audio; do
        [ -s "$OUT/$size-$s-top.png" ] && [ -s "$OUT/$size-$s-bot.png" ] || { echo "FAIL $size: no $s shot"; fail=1; }
    done
    # the file sharing login (#24): Network > File sharing (the third row) > Sharing name and password, the keyboard on the name (banana), START, then
    # on the password (linux), START: both in accounts.conf, where the share script reads them
    alog=$OUT/$size-smb.log
    rm -f "$FX/data/accounts.conf"
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "home nds; press start; row Network net_share; press a; press down; press down; press a; shot smb-name; \
            press b; press start; shot smb-pass; press start; wait 300; shot smb-done" 2> "$alog" || { echo "FAIL $size: banana-ui (sharing login) exited $?"; fail=1; }
    grep -qx 'smb_user=banan' "$FX/data/accounts.conf" && grep -qx 'smb_password=linux' "$FX/data/accounts.conf" || { echo "FAIL $size: accounts.conf: $(tr '\n' ' ' < "$FX/data/accounts.conf" 2>/dev/null)"; fail=1; }
    rm -f "$FX/data/accounts.conf"
    # the RetroAchievements account outside the first-time setup (#56): System > RetroAchievements account (reached by
    # its key: the rows are ordered by how often they are used, so its place is not a number of presses from the top),
    # the keyboard on the name, START, then on the password, START: both in
    # accounts.conf, where the launchers read them, and the row shows the name (BANANA_RA_CHECK=0: no site here)
    BANANA_RA_CHECK=0 "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "home 0; press start; row System ra_account; shot ra-row; \
            press a; type banana-fan; press start; shot ra-pass; type s3cret; press start; wait 300; shot ra-done" 2> "$OUT/$size-ra-account.log" || { echo "FAIL $size: banana-ui (RetroAchievements account) exited $?"; fail=1; }
    grep -qx 'ra_user=banana-fan' "$FX/data/accounts.conf" && grep -qx 'ra_password=s3cret' "$FX/data/accounts.conf" || { echo "FAIL $size: the RetroAchievements account isn't in accounts.conf: $(tr '\n' ' ' < "$FX/data/accounts.conf" 2>/dev/null)"; fail=1; }
    cmp -s "$OUT/$size-ra-row-bot.png" "$OUT/$size-ra-done-bot.png" && { echo "FAIL $size: the RetroAchievements account row doesn't show the name typed"; fail=1; }
    rm -f "$FX/data/accounts.conf"
    # Favorites (before every system, after Recently played): a GBA favourite launches with GBA's emulator, not the
    # shelf's one along (its systems' places moved when the collections went in before them)
    flog=$OUT/$size-favorites.log
    cp "$FX/data/favorites.txt" "$OUT/favorites.txt.keep"
    echo "gba/Orchard Tactics.gba" > "$FX/data/favorites.txt"; echo favorites > "$FX/data/favorite-systems.txt"
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" \
        --script "lib favorites 0; press a; wait 3000; wait 1" 2> "$flog" || { echo "FAIL $size: banana-ui (favorites) exited $?"; fail=1; }
    grep -q "launch 0: .*Orchard Tactics.gba (system gba)" "$flog" || { echo "FAIL $size: the favourite: $(grep launch "$flog")"; fail=1; }
    mv "$OUT/favorites.txt.keep" "$FX/data/favorites.txt"; rm -f "$FX/data/favorite-systems.txt"
    # a game's own name and sort title (#29): X on the last DS game (Yellow Planet), down to Sort title, "a" typed by
    # touch, START; up to Name, one letter deleted, START: both in game-titles.tsv, and the game first on the shelf
    tlog=$OUT/$size-titles.log; T="$FX/data/game-titles.tsv"; rm -f "$T"
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "lib nds 4; press x; press down; press down; press down; press down; press down; press down; press down; press down; shot titles-page; press a; $(key 2,0) press start; \
            press up; press a; press b; press start; wait 300; shot titles-done" 2> "$tlog" || { echo "FAIL $size: banana-ui (titles) exited $?"; fail=1; }
    [ "$(cat "$T" 2>/dev/null)" = "$(printf 'nds/Yellow Planet [!].zip\tYellow Plane\ta')" ] || { echo "FAIL $size: game-titles.tsv: $(cat "$T" 2>/dev/null)"; fail=1; }
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "lib nds 0; press a; wait 3000; wait 1" 2>> "$tlog" || { echo "FAIL $size: banana-ui (titles 2) exited $?"; fail=1; }
    grep -q "launch 0: .*Yellow Planet" "$tlog" || { echo "FAIL $size: the sort title didn't put it first: $(grep launch "$tlog")"; fail=1; }
    rm -f "$T"
    # #137: distinguish variants whose gamelist gives them the same label.
    RF=$OUT/rom-filenames
    mkdir -p "$RF/roms/nds" "$RF/data"
    : > "$RF/roms/nds/Example (USA) [Original].nds"
    : > "$RF/roms/nds/Example (USA) [Translation].nds"
    cat > "$RF/roms/nds/gamelist.xml" <<'EOF'
<gameList>
    <game><path>./Example (USA) [Original].nds</path><name>Example Quest</name></game>
    <game><path>./Example (USA) [Translation].nds</path><name>Example Quest</name></game>
</gameList>
EOF
    rlog=$OUT/$size-rom-filenames.log
    "$HERE/banana-ui" --headless "$OUT/$size-" --size "$size" --assets "$HERE/assets/rnds" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$RF/roms" --data "$RF/data" \
        --script "lib 0 0; press x; shot original-rom; press b; lib 0 1; press x; shot translated-rom" 2> "$rlog" \
        || { echo "FAIL $size: banana-ui (ROM filenames) exited $?"; fail=1; }
    # Compare the filename band on the top panel, below the shared title and above the row's help.
    rom_width=${size%x*}
    rom_band="${rom_width}x$((30 * rom_width / 640))+0+$((152 * rom_width / 640))"
    for variant in original translated; do
        convert "$OUT/$size-$variant-rom-top.png" -crop "$rom_band" +repage "rgb:$RF/$variant.rgb" \
            || { echo "FAIL $size: no $variant ROM filename band"; fail=1; }
    done
    if [ "$(grep -c 'game page title: Example Quest$' "$rlog")" -ne 2 ] ||
        cmp -s "$RF/original.rgb" "$RF/translated.rgb"; then
        echo "FAIL $size: ROMs with the same title are indistinguishable in game options"
        fail=1
    fi
    # #228: an app started from the Apps tile (Activity: systems.conf's [activity], "[app]" in systems.cfg)
    # comes back to the Apps tile's list on it when it quits; a game still comes back to its
    # system's list on the game (Activity's folder is the image's /usr/share/banana/apps/activity: one in $OUT here)
    alog=$OUT/$size-app-end.log; AC=$OUT/app-end
    mkdir -p "$AC/activity"; : > "$AC/activity/Activity.app"
    sed "s|^folder = /usr/share/banana/apps/activity\$|folder = $AC/activity|" "$HERE/../system/rootfs/etc/banana/systems.conf" > "$AC/systems.conf"
    grep -q "^folder = $AC/activity\$" "$AC/systems.conf" || { echo "FAIL $size: app end: no [activity] folder line in systems.conf"; fail=1; }
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$AC/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "homeid activity; press a; wait 3000; wait 1; gameend; shot app-end; home nds; press a; press right; press a; wait 3000; wait 1; gameend" \
        2> "$alog" || { echo "FAIL $size: banana-ui (app end) exited $?"; fail=1; }
    grep -q "launch [0-9]*: $AC/activity/Activity.app (system activity)" "$alog" || { echo "FAIL $size: app end: Activity didn't start from its tile: $(grep 'launch\|homeid' "$alog")"; fail=1; }
    grep -q "gameend: view 1 sys [0-9]* game [0-9]* (storeapps)" "$alog" || { echo "FAIL $size: app end: Activity's end isn't the Apps tile's list on it: $(grep gameend "$alog" | head -n 1)"; fail=1; }
    grep -q "gameend: view 1 sys [0-9]* game 1 (nds)" "$alog" || { echo "FAIL $size: app end: a DS game's end isn't its list on the game: $(grep gameend "$alog" | tail -n 1)"; fail=1; }
    # #348: Settings > System > Apps in play time. Off: an app's time (Activity) isn't added to playstats.tsv, a game's
    # still is; on (the default): both are. "gameend <seconds>" records the play as the handheld's end of a game does
    plog=$OUT/$size-playtime.log; PT=$OUT/playtime-data
    for mode in off on; do
        rm -rf "$PT"; cp -r "$FX/data" "$PT"; printf 'playtime_apps = %s\n' $mode >> "$PT/settings.conf"
        "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$AC/systems.conf" \
            --roms "$FX/roms" --data "$PT" --script "homeid activity; press a; wait 3000; wait 1; gameend 600; home 0; press a; press right; press a; wait 3000; wait 1; gameend 60" \
            2> "$plog" || { echo "FAIL $size: banana-ui (playtime $mode) exited $?"; fail=1; }
        # (the DS games' plays and seconds added up: the fixture's 17 and 85320, the game's minute on top)
        app=$(grep -c "^activity/" "$PT/playstats.tsv" || true); ds=$(awk -F '\t' '/^nds\// { p += $2; s += $3 } END { print p, s }' "$PT/playstats.tsv")
        want=$([ $mode = off ] && echo 0 || echo 1)
        [ "$app $ds" = "$want 18 85380" ] || { echo "FAIL $size: apps in play time $mode: activity lines $app, DS plays and seconds '$ds' (want $want, '18 85380')"; fail=1; }
    done
    rm -rf "$PT"
    # Power off after sleeping: bananad's banana/resume-boot names the game it saved; at the next start it is launched
    # once (on its own shelf, not Favorites) and the marker is gone; one naming a game no longer there launches nothing
    rlog=$OUT/$size-resume.log
    printf 'rom=%s\nemulator=superdrastic\n' "$FX/roms/nds/Peel Quest.nds" > "$FX/data/resume-boot"
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "home nds; resumeboot; wait 100; resumeboot; wait 100" 2> "$rlog" || { echo "FAIL $size: banana-ui (resume) exited $?"; fail=1; }
    grep -q "launch [0-9]*: .*/nds/Peel Quest.nds (system nds)" "$rlog" || { echo "FAIL $size: the game wasn't resumed at boot: $(grep -i 'launch\|resume' "$rlog")"; fail=1; }
    [ "$(grep -c 'launch [0-9]*:' "$rlog")" = 1 ] || { echo "FAIL $size: resume-boot launched more than once"; fail=1; }
    [ -e "$FX/data/resume-boot" ] && { echo "FAIL $size: resume-boot not consumed"; fail=1; }
    printf 'rom=%s\nemulator=retroarch\n' "$FX/roms/gba/Gone.gba" > "$FX/data/resume-boot"
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "home nds; resumeboot; wait 100" 2>> "$rlog" || { echo "FAIL $size: banana-ui (resume 2) exited $?"; fail=1; }
    grep -q "resume after power-off: no game at .*Gone.gba" "$rlog" || { echo "FAIL $size: a missing game: $(tail -n 3 "$rlog")"; fail=1; }
    rm -f "$FX/data/resume-boot"
    # one on the second SD card, which isn't mounted yet at boot (QA #8): waited for, not given up at once
    printf 'rom=%s\nemulator=retroarch\n' "/run/sd2/roms/gba/Later.gba" > "$FX/data/resume-boot"
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "home nds; resumeboot; wait 100" 2>> "$rlog" || { echo "FAIL $size: banana-ui (resume 3) exited $?"; fail=1; }
    grep -q "resume after power-off: /run/sd2/roms/gba/Later.gba is on the second SD card, waiting" "$rlog" || { echo "FAIL $size: second card game: $(tail -n 3 "$rlog")"; fail=1; }
    [ -e "$FX/data/resume-boot" ] && { echo "FAIL $size: resume-boot (second card) not consumed"; fail=1; }
    rm -f "$FX/data/resume-boot"
    # Screen colours (N3, #74): Look & sound > Screen colours. Each screen keeps its own values; the Screen row picks
    # what the values change (Top, Bottom, Both) and moves neither screen's values. A new process for each run, so what
    # is read back is what a reboot reads.
    clog=$OUT/$size-colors.log; CF="$FX/data/screen-colors.conf"; rm -f "$CF"; : > "$clog"
    L10="press left; press left; press left; press left; press left; press left; press left; press left; press left; press left;"
    colrun() { "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "home nds; press start; row Look & sound colors; press a; $1" 2>> "$clog" \
        || { echo "FAIL $size: banana-ui (screen colours: $2) exited $?"; fail=1; }; }
    colhas() { for l in "$@"; do grep -qx "$l" "$CF" || return 1; done; }
    colfile() { grep -v '^#' "$CF" 2>/dev/null | tr '\n' ' '; }
    # no file: the page on the bottom; Red down 10 steps and A: the bottom's red 0.90, the top untouched
    colrun "press down; $L10 shot colors; press a" "the bottom"
    colhas 'target = bottom' 'bottom.red = 0.90' 'top.red = 1.00' 'screen = bottom' 'red = 0.90' \
        || { echo "FAIL $size: screen-colors.conf (the bottom): $(colfile)"; fail=1; }
    # Left to the top, Red down 5 and A: the top's own 0.95, and the bottom's 0.90 kept (before #74 the top took the
    # bottom's values and the bottom lost them); both corrected, the table on the top for an older BananaOS
    colrun "press left; press down; press left; press left; press left; press left; press left; press a" "the top"
    colhas 'target = top' 'top.red = 0.95' 'bottom.red = 0.90' 'screen = top' 'red = 0.95' \
        || { echo "FAIL $size: switching to the top reset a screen: $(colfile)"; fail=1; }
    # the Screen row round all three and A: neither screen's values moved
    colrun "press right; press right; press right; press a" "targets only"
    colhas 'target = top' 'top.red = 0.95' 'bottom.red = 0.90' || { echo "FAIL $size: switching targets changed the values: $(colfile)"; fail=1; }
    # Both: Red down 3 moves each screen's own value (0.95 -> 0.92, 0.90 -> 0.87), seen on both screens at once
    colrun "press left; press down; press left; press left; press left; shot colors-both; press a" "both"
    colhas 'target = both' 'top.red = 0.92' 'bottom.red = 0.87' || { echo "FAIL $size: Both didn't move both screens' own values: $(colfile)"; fail=1; }
    # B after a change: what was kept stays, the file unchanged
    before=$(cat "$CF")
    colrun "press down; press left; press b" "cancel"
    [ "$(cat "$CF")" = "$before" ] || { echo "FAIL $size: B changed the file: $(colfile)"; fail=1; }
    # X on the bottom: the bottom uncorrected, the top's 0.92 kept
    colrun "press left; press x; press a" "X on the bottom"
    colhas 'target = bottom' 'bottom.red = 1.00' 'top.red = 0.92' 'screen = top' || { echo "FAIL $size: X on the bottom touched the top: $(colfile)"; fail=1; }
    # Both at the end of the range: the top's red at 100% and the bottom's at 90%: Right moves neither (the difference
    # kept), Left moves both
    printf 'target = both\ntop.red = 1.00\nbottom.red = 0.90\n' > "$CF"
    colrun "press down; press right; press a" "both at the end"
    colhas 'top.red = 1.00' 'bottom.red = 0.90' || { echo "FAIL $size: Both past the end changed one screen: $(colfile)"; fail=1; }
    colrun "press down; press left; press a" "both from the end"
    colhas 'top.red = 0.99' 'bottom.red = 0.89' || { echo "FAIL $size: Both from the end: $(colfile)"; fail=1; }
    # a file edited by hand, from before #74 (review M1/L1): a capital, an empty value, a letter O for a zero, an
    # indented key: read as the bottom's (empty and wrong: the default, not the bottom of the range), and A keeps that
    printf 'screen = Bottom\nred =\ngreen = O.9\n  blue = 0.8\n' > "$CF"
    colrun "press a" "an older file"
    colhas 'target = bottom' 'bottom.red = 1.00' 'bottom.green = 1.00' 'bottom.blue = 0.80' 'top.blue = 1.00' \
        || { echo "FAIL $size: a hand-edited older file: $(colfile)"; fail=1; }
    rm -f "$CF"
    # Speaker EQ: Look & sound > Speaker EQ (its last row). The page writes what the speakers' ALSA plugin plays
    # (BANANA_SPEAKER_EQ stands in for /run/banana/speaker-eq): the RG DS Plus's tuned profile from the start; 8 kHz
    # down 3 dB and A keeps it in settings.conf and the file; B puts back what was kept; Off and A: no file; a profile of
    # the player's own in banana/speaker-eq (comments dropped, its preamp kept), picked with Right twice from Tuned
    elog=$OUT/$size-speaker-eq.log; EQF=$OUT/$size-speaker-eq; S="$FX/data/settings.conf"; rm -f "$EQF"
    EQ_OPEN="home nds; press start; row Look & sound speaker_eq_page; press a;"
    eqrun() { BANANA_BOARD=rgds-plus BANANA_SPEAKER_EQ="$EQF" "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" --script "$1" 2>> "$elog" \
        || { echo "FAIL $size: banana-ui (speaker EQ: $2) exited $?"; fail=1; }; }
    eqrun "$EQ_OPEN shot speaker-eq; press b" "open"
    [ "$(grep -c '^Filter [0-9]*: ON ' "$EQF" 2>/dev/null)" = 7 ] && grep -q '^Preamp: -3.00 dB' "$EQF" \
        || { echo "FAIL $size: the tuned profile isn't what the plugin is given: $(tr '\n' ' ' < "$EQF" 2>/dev/null)"; fail=1; }
    eqrun "$EQ_OPEN press down; press down; press down; press down; press down; press down; press down; press left; press left; press left; shot speaker-eq-8k; press a" "8 kHz"
    grep -qx 'speaker_eq_bands = 0,0,0,0,0,-3,0' "$S" && grep -q '^Filter 8: ON PK Fc 8000.00 Hz Gain -3.00 dB Q 1.4100' "$EQF" \
        || { echo "FAIL $size: 8 kHz -3 dB not kept: $(grep '^speaker_eq' "$S" | tr '\n' ' ') / $(tail -n 1 "$EQF" 2>/dev/null)"; fail=1; }
    eqrun "$EQ_OPEN press right; press b" "cancel"
    grep -qx 'speaker_eq = on' "$S" && [ "$(grep -c '^Filter' "$EQF" 2>/dev/null)" = 8 ] || { echo "FAIL $size: B didn't put back what was kept"; fail=1; }
    eqrun "$EQ_OPEN press right; shot speaker-eq-off; press a" "off"
    grep -qx 'speaker_eq = off' "$S" && [ ! -e "$EQF" ] || { echo "FAIL $size: Off kept a file for the plugin"; fail=1; }
    mkdir -p "$FX/data/speaker-eq"
    printf '# from AutoEq\nPreamp: -2 dB\nFilter 1: ON PK Fc 3000 Hz Gain -4 dB Q 2   # the shrill one\nFilter 2: OFF PK Fc 100 Hz Gain 5 dB Q 1\n' > "$FX/data/speaker-eq/Mine.txt"
    eqrun "$EQ_OPEN press right; press down; press right; press right; press x; shot speaker-eq-mine; press a" "own profile"
    grep -qx 'speaker_eq_profile = Mine.txt' "$S" && grep -qx 'speaker_eq_bands = 0,0,0,0,0,0,0' "$S" && grep -q '^Preamp: -2.00 dB' "$EQF" \
        && [ "$(grep -c '^Filter' "$EQF")" = 1 ] && grep -q '^Filter 1: ON PK Fc 3000.00 Hz Gain -4.00 dB Q 2.0000$' "$EQF" \
        || { echo "FAIL $size: the card's profile: $(grep '^speaker_eq' "$S" | tr '\n' ' ') / $(tr '\n' ' ' < "$EQF" 2>/dev/null)"; fail=1; }
    rm -rf "$FX/data/speaker-eq" "$EQF"; sed -i '/^speaker_eq/d' "$S"
    # a DS game's own Threaded 3D and microphone (#27): X on the first DS game, down to Threaded 3D, right (On), down to
    # Microphone, right (Low), A: both kept per game; then both back to "As in Settings": no lines (and no files) left
    plog3=$OUT/$size-pergame-opts.log; F3="$FX/data/nds-per-game-3d.conf"; FM="$FX/data/nds-per-game-mic.conf"; rm -f "$F3" "$FM"
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "lib nds 0; press x; press down; press down; press down; press right; press down; press right; shot pergame-opts; press a" 2> "$plog3" \
        || { echo "FAIL $size: banana-ui (game options) exited $?"; fail=1; }
    [ "$(cat "$F3" 2>/dev/null)" = "Banana Kart DS.nds = 1" ] && [ "$(cat "$FM" 2>/dev/null)" = "Banana Kart DS.nds = low" ] \
        || { echo "FAIL $size: game options: $(cat "$F3" "$FM" 2>&1 | tr '\n' ' ')"; fail=1; }
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "lib nds 0; press x; press down; press down; press down; press left; press down; press left; press a" 2>> "$plog3" \
        || { echo "FAIL $size: banana-ui (game options 2) exited $?"; fail=1; }
    [ -e "$F3" ] || [ -e "$FM" ] && { echo "FAIL $size: back to As in Settings left $(ls "$F3" "$FM" 2>/dev/null)"; fail=1; }
    # kept at once, B too (B, every page's way out, used to drop the changes without a word): right on Threaded 3D, B
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "lib nds 0; press x; press down; press down; press down; press right; press b" 2>> "$plog3" \
        || { echo "FAIL $size: banana-ui (game options 3) exited $?"; fail=1; }
    [ "$(cat "$F3" 2>/dev/null)" = "Banana Kart DS.nds = 1" ] || { echo "FAIL $size: game options, B: $(cat "$F3" 2>&1)"; fail=1; }
    rm -f "$F3"
    # 4x asked first (it runs hot): left from "As in Settings" on 3D resolution is 4x; B keeps it as it was (nothing
    # written), Use 4x (down, A) writes it; right from 4x (leaving it) asks nothing
    FR="$FX/data/nds-per-game-res.conf"; rm -f "$FR"
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "lib nds 0; press x; press down; press down; press left; shot hot4x; press b" 2>> "$plog3" \
        || { echo "FAIL $size: banana-ui (4x prompt) exited $?"; fail=1; }
    [ -e "$FR" ] && { echo "FAIL $size: 4x kept without Use 4x: $(cat "$FR")"; fail=1; }
    [ "$(convert "$OUT/$size-hot4x-top.png" -format '%[fx:standard_deviation>0.01]' info:)" = 1 ] || { echo "FAIL $size: no 4x prompt drawn"; fail=1; }
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "lib nds 0; press x; press down; press down; press left; press down; press a" 2>> "$plog3" \
        || { echo "FAIL $size: banana-ui (4x prompt 2) exited $?"; fail=1; }
    [ "$(cat "$FR" 2>/dev/null)" = "Banana Kart DS.nds = 4" ] || { echo "FAIL $size: Use 4x: $(cat "$FR" 2>&1)"; fail=1; }
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "lib nds 0; press x; press down; press down; press right" 2>> "$plog3" \
        || { echo "FAIL $size: banana-ui (4x prompt 3) exited $?"; fail=1; }
    [ -e "$FR" ] && { echo "FAIL $size: leaving 4x asked or kept it: $(cat "$FR")"; fail=1; }
    # Settings > Nintendo DS > BananaDS > 3D resolution lists 1x, 2x, 3x, 4x left to right (#250: it was 2x, 1x, 3x, 4x,
    # so Left from the default 2x went round to the 4x question): Left from 2x is 1x, a change, not the question
    # (from BananaDS's settings as a new card has them: with a /data of this run's own, the other panel size's run of
    # this check left 1x there)
    [ -z "$BANANA_TEST_OWN_DATA" ] || rm -f /data/bananads/bananads.conf
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "home nds; press start; row BananaDS render.scale; press left" 2> "$OUT/$size-res-order.log" \
        || { echo "FAIL $size: banana-ui (3D resolution order) exited $?"; fail=1; }
    grep -q 'press left: settings result 2' "$OUT/$size-res-order.log" || { echo "FAIL $size: Left from 2x on BananaDS's 3D resolution: $(grep 'press left' "$OUT/$size-res-order.log")"; fail=1; }
    # Settings > Other systems > Picture & sound > Game Boy colours and GBC colour correction (#314): Gambatte's own
    # core options, written into its file as RetroArch writes them (quoted; the folder made), each a change at once;
    # a value RetroArch's menu left that isn't a choice here stays in the file until the row is changed. The rows are
    # reached by their keys: counted presses from the top stopped on another row once Frontend and Screen came first
    if [ -n "$BANANA_TEST_OWN_DATA" ]; then
        GO=/data/retroarch/config/Gambatte/Gambatte.opt; rm -rf /data/retroarch/config/Gambatte
        "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
            --roms "$FX/roms" --data "$FX/data" --script "home 0; row Picture & sound gambatte_gb_colorization; shot gb-colours; press right; press down; press right" 2> "$OUT/$size-gb-colours.log" \
            || { echo "FAIL $size: banana-ui (Game Boy colours) exited $?"; fail=1; }
        [ "$(grep -c 'press right: settings result 2' "$OUT/$size-gb-colours.log")" = 2 ] && grep -qx 'gambatte_gb_colorization = "internal"' $GO && grep -qx 'gambatte_gbc_color_correction = "disabled"' $GO ||
            { echo "FAIL $size: Game Boy colours: $(grep 'press right' "$OUT/$size-gb-colours.log" | tr '\n' ' ') $(tr '\n' ' ' < $GO 2>&1)"; fail=1; }
        printf 'gambatte_gb_colorization = "custom"\ngambatte_dark_filter_level = "10"\n' > $GO
        "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
            --roms "$FX/roms" --data "$FX/data" --script "home 0; row Picture & sound gambatte_gbc_color_correction; press right" 2>> "$OUT/$size-gb-colours.log" \
            || { echo "FAIL $size: banana-ui (Game Boy colours 2) exited $?"; fail=1; }
        [ "$(tr '\n' '|' < $GO)" = 'gambatte_gb_colorization = "custom"|gambatte_dark_filter_level = "10"|gambatte_gbc_color_correction = "disabled"|' ] ||
            { echo "FAIL $size: Gambatte's other options: $(tr '\n' '|' < $GO 2>&1)"; fail=1; }
        rm -rf /data/retroarch/config/Gambatte
    fi
    # a DS game's own BananaDS timing (Origin HeartGold's Fast while Golden Sun stays Accurate): down to Timing (the row
    # after Microphone), right (Accurate), right (Fast): kept at once; left twice back to "As in Settings": no file left
    FT="$FX/data/nds-per-game-timing.conf"; rm -f "$FT"
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "lib nds 0; press x; press down; press down; press down; press down; press down; press right; press right; shot pergame-timing; press b" 2>> "$plog3" \
        || { echo "FAIL $size: banana-ui (game timing) exited $?"; fail=1; }
    [ "$(cat "$FT" 2>/dev/null)" = "Banana Kart DS.nds = fast" ] || { echo "FAIL $size: game timing: $(cat "$FT" 2>&1)"; fail=1; }
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "lib nds 0; press x; press down; press down; press down; press down; press down; press left; press left; press a" 2>> "$plog3" \
        || { echo "FAIL $size: banana-ui (game timing 2) exited $?"; fail=1; }
    [ -e "$FT" ] && { echo "FAIL $size: timing back to As in Settings left $(cat "$FT")"; fail=1; }
    # a DS game's own DS CPU speed (Origin HeartGold's 1066 MHz while another stays as in Settings): down to the row after
    # Timing, right to 67 MHz, right to 133: kept at once; left twice back to "As in Settings": no file left
    FC="$FX/data/nds-per-game-cpu.conf"; rm -f "$FC"
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "lib nds 0; press x; press down; press down; press down; press down; press down; press down; press right; press right; shot pergame-cpu; press b" 2>> "$plog3" \
        || { echo "FAIL $size: banana-ui (game CPU speed) exited $?"; fail=1; }
    [ "$(cat "$FC" 2>/dev/null)" = "Banana Kart DS.nds = 133" ] || { echo "FAIL $size: game CPU speed: $(cat "$FC" 2>&1)"; fail=1; }
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "lib nds 0; press x; press down; press down; press down; press down; press down; press down; press left; press left; press a" 2>> "$plog3" \
        || { echo "FAIL $size: banana-ui (game CPU speed 2) exited $?"; fail=1; }
    [ -e "$FC" ] && { echo "FAIL $size: CPU speed back to As in Settings left $(cat "$FC")"; fail=1; }
    # review fixes on the game page and the keyboard: m7 a pre-filled "Café" loses its whole é to one B (not half of it);
    # m4 a name of its own deleted, then the scraped one typed again: no name of its own; m6 a sharing name with the
    # password step left by B: nothing written
    rlog=$OUT/$size-review.log; TT="$FX/data/game-titles.tsv"
    printf 'nds/Yellow Planet [!].zip\tCafé\t\n' > "$TT"
    run_r() { "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "$1" 2>> "$rlog" || { echo "FAIL $size: banana-ui (review) exited $?"; fail=1; }; }
    run_r "lib nds 1; press x; press down; press down; press down; press down; press down; press down; press down; press a; press b; press start"
    [ "$(cat "$TT")" = "$(printf 'nds/Yellow Planet [!].zip\tCaf\t')" ] || { echo "FAIL $size: m7 UTF-8 delete: $(od -c "$TT" | head -2 | tr -s ' ')"; fail=1; }
    printf 'nds/Yellow Planet [!].zip\tCustom\t\n' > "$TT"
    run_r "lib nds 1; press x; press down; press down; press down; press down; press down; press down; press down; press a; press b; press b; press b; press b; press b; press b; press start; press a; shot review-m4; press start"
    [ -s "$TT" ] && { echo "FAIL $size: m4 the scraped name typed again kept a name: $(cat "$TT")"; fail=1; }
    rm -f "$TT" "$FX/data/accounts.conf"
    run_r "home nds; press start; row Network net_share; press a; press down; press down; press a; press b; press start; press b"
    [ -e "$FX/data/accounts.conf" ] && grep -q smb_user "$FX/data/accounts.conf" && { echo "FAIL $size: m6 the name was written without the password"; fail=1; }
    rm -f "$FX/data/accounts.conf"
    # Box art by name (#28): X on the last DS game, up to Box art (the last row but Delete game), A types (its name, as it is), START
    # looks (a stand-in banana-scrape: two names), down to the second, A fetches it: banana-scrape --match with the
    # game's system, file and that name; B closes the page and the library is read again
    alog2=$OUT/$size-boxart.log; SL=$OUT/$size-fake-scrape.txt; rm -f "$SL"
    BANANA_SCRAPE="$HERE/tests/fake-scrape.sh" FAKE_SCRAPE_LOG="$SL" "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" \
        --script "lib nds 4; press x; press up; press up; press up; shot boxart-row; press a; press start; shot boxart-list; press down; press a; shot boxart-done; press b" 2> "$alog2" \
        || { echo "FAIL $size: banana-ui (box art) exited $?"; fail=1; }
    [ "$(cat "$SL" 2>/dev/null)" = "nds|$FX/roms/nds/Yellow Planet [!].zip|Yellow Planet - Second Orbit (Europe)" ] || { echo "FAIL $size: --match: $(cat "$SL" 2>/dev/null)"; fail=1; }
    grep -q 'titles nds/Yellow Planet' "$alog2" || { echo "FAIL $size: closing the page didn't read the library again"; fail=1; }
    [ -e "$FX/data/game-titles.tsv" ] && { echo "FAIL $size: a cover alone wrote game-titles.tsv"; fail=1; }
    rm -f "$FX/data/game-titles.tsv"
    # each screen's box art source (boxart_pick.h): the SNES game has a cyan IGDB cover beside its purple scraped one. The
    # top screen IGDB's for the SNES: cyan on the top screen, the bottom's cartridge still purple; then the bottom's:
    # cyan on the bottom, the top back to purple. Then its game page: up four rows to "Box art, bottom screen", right
    # four times to IGDB: kept in boxart-pick.tsv at once, the library read again as the page closes
    FA=$OUT/fixture-art; "$HERE/tests/fixture.sh" "$FA" >/dev/null; mkdir -p "$FA/roms/snes/media/box-igdb"
    convert -size 420x380 xc:'#00e8e8' "$FA/roms/snes/media/box-igdb/Super Smoothie World.png"
    cyan() { python3 -I - "$1" <<'PY'
import subprocess, sys
o = subprocess.run(['magick', sys.argv[1], '-depth', '8', 'rgb:-'], capture_output=True).stdout
print(sum(1 for i in range(0, len(o) - 2, 3) if o[i] < 60 and o[i + 1] > 180 and o[i + 2] > 180))
PY
    }
    arts() { "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FA/roms" --data "$FA/data" --script "$1" 2>> "$OUT/$size-boxart-src.log" || { echo "FAIL $size: banana-ui (box art sources) exited $?"; fail=1; }; }
    arts "homeid snes; press a; wait 500; shot art-auto"
    printf 'boxart_top.snes = igdb\n' >> "$FA/data/settings.conf"
    arts "homeid snes; press a; wait 500; shot art-top"
    sed -i 's/^boxart_top.snes = igdb$/boxart_bottom.snes = igdb/' "$FA/data/settings.conf"
    arts "homeid snes; press a; wait 500; shot art-bottom"
    a0=$(cyan "$OUT/$size-art-auto-top.png"); b0=$(cyan "$OUT/$size-art-auto-bot.png")
    a1=$(cyan "$OUT/$size-art-top-top.png"); b1=$(cyan "$OUT/$size-art-top-bot.png")
    a2=$(cyan "$OUT/$size-art-bottom-top.png"); b2=$(cyan "$OUT/$size-art-bottom-bot.png")
    [ "$a0" -lt 50 ] && [ "$b0" -lt 50 ] || { echo "FAIL $size: box art sources: cyan without a source picked ($a0 top, $b0 bottom)"; fail=1; }
    [ "$a1" -gt 1000 ] && [ "$b1" -lt 50 ] || { echo "FAIL $size: box art sources: top screen IGDB: $a1 cyan on top, $b1 on the bottom"; fail=1; }
    [ "$a2" -lt 50 ] && [ "$b2" -gt 200 ] || { echo "FAIL $size: box art sources: bottom screen IGDB: $a2 cyan on top, $b2 on the bottom"; fail=1; }
    sed -i '/^boxart_bottom.snes/d' "$FA/data/settings.conf"
    # the Carts theme: its large top-screen cartridge the top's source, the shelf's cartridges the bottom's
    printf 'theme = carts\nboxart_top.snes = igdb\n' >> "$FA/data/settings.conf"
    arts "homeid snes; press a; wait 1500; shot art-carts"
    a4=$(cyan "$OUT/$size-art-carts-top.png"); b4=$(cyan "$OUT/$size-art-carts-bot.png")
    [ "$a4" -gt 300 ] && [ "$b4" -lt 50 ] || { echo "FAIL $size: box art sources, Carts: top screen IGDB: $a4 cyan on top, $b4 on the bottom"; fail=1; }
    sed -i '/^theme = carts$/d; /^boxart_top.snes/d' "$FA/data/settings.conf"
    arts "homeid snes; press a; wait 300; press x; press up; press up; press up; press right; press right; press right; press right; shot art-gamepage; press b; wait 300; shot art-gamepage-after"
    [ "$(cat "$FA/data/boxart-pick.tsv" 2>/dev/null)" = "$(printf 'snes/Super Smoothie World.sfc\tsystem\tigdb')" ] || { echo "FAIL $size: game page box art: $(cat "$FA/data/boxart-pick.tsv" 2>&1)"; fail=1; }
    grep -q 'titles snes/Super Smoothie World' "$OUT/$size-boxart-src.log" || { echo "FAIL $size: the game page's box art didn't read the library again"; fail=1; }
    b3=$(cyan "$OUT/$size-art-gamepage-after-bot.png")
    [ "$b3" -gt 200 ] || { echo "FAIL $size: game page box art: the bottom screen not IGDB's after the page ($b3 cyan)"; fail=1; }
    # the game page (X on a DS game): its own shader, Down to the Shader row, Right to None, A keeps it in
    # nds-per-game-shader.conf; then Left back to "As in Settings" and the file goes (nothing chosen: no file)
    plog=$OUT/$size-pergame.log; G="$FX/data/nds-per-game-shader.conf"; rm -f "$G"
    run_pg() { "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" --script "$1" 2>> "$plog" ||
        { echo "FAIL $size: banana-ui (game page) exited $?"; fail=1; }; }
    run_pg "lib nds 0; press x; wait 300; shot pergame; press down; press right; wait 300; shot pergame-shader; press a; wait 300; wait 1"
    grep -q ' = none$' "$G" 2>/dev/null || { echo "FAIL $size: the game's shader wasn't kept: $(cat "$G" 2>&1)"; fail=1; }
    run_pg "lib nds 0; press x; wait 300; press down; shot pergame-none; press left; press a; wait 300; wait 1"
    [ -e "$G" ] && { echo "FAIL $size: back to As in Settings left $G"; fail=1; }
    for s in pergame pergame-shader pergame-none; do
        [ -s "$OUT/$size-$s-top.png" ] && [ -s "$OUT/$size-$s-bot.png" ] || { echo "FAIL $size: no $s shot"; fail=1; }
    done
    # Settings > System's two resets: the system one puts the menu's own keys back (theme, sounds, ...) and leaves
    # the emulator's (core.gba, ra_shader) alone; then the emulator one puts those back and leaves the menu's alone
    rlog=$OUT/$size-reset.log
    # (ra_vsync = lcd: a value from another key's list, which the start (normalizeSettings) must put back; the system
    # reset leaves ra_vsync alone)
    # (a system's own RetroArch button, ra_btn_l2.snes, an emulator key the system reset keeps; ra_btn_r3.gba = bogus
    # a value its list hasn't, which the start drops: no line is the template's or the game's own)
    for kv in "theme = light" "sounds = off" "core.gba = mgba" "ra_shader = crt" "ra_vsync = lcd" "ra_btn_l2.snes = load" "ra_btn_r3.gba = bogus"; do
        k=${kv%% *}
        grep -q "^$k = " "$FX/data/settings.conf" && sed -i "s/^$k = .*/$kv/" "$FX/data/settings.conf" || printf '%s\n' "$kv" >> "$FX/data/settings.conf"
    done
    # System > Reset options (a page): its first row Reset system settings, A twice
    run_reset() { "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" --script "$1" 2>> "$rlog" ||
        { echo "FAIL $size: banana-ui (reset) exited $?"; fail=1; }; }
    run_reset "home nds; press start; row System sys_reset; press a; press a; press a; wait 300; shot reset-system"
    grep -q '^theme = dark' "$FX/data/settings.conf" || { echo "FAIL $size: system reset didn't restore theme: $(grep '^theme' "$FX/data/settings.conf")"; fail=1; }
    grep -q '^sounds = on' "$FX/data/settings.conf" || { echo "FAIL $size: system reset didn't restore sounds"; fail=1; }
    grep -q '^ra_vsync = on' "$FX/data/settings.conf" || { echo "FAIL $size: an invalid ra_vsync was kept: $(grep '^ra_vsync' "$FX/data/settings.conf")"; fail=1; }
    grep -q '^core.gba = mgba' "$FX/data/settings.conf" || { echo "FAIL $size: system reset wiped an emulator core: $(grep '^core.gba' "$FX/data/settings.conf")"; fail=1; }
    grep -q '^ra_shader = crt' "$FX/data/settings.conf" || { echo "FAIL $size: system reset wiped ra_shader"; fail=1; }
    grep -q '^ra_btn_l2.snes = load' "$FX/data/settings.conf" || { echo "FAIL $size: a system's own RetroArch button was lost: $(grep '^ra_btn_l2' "$FX/data/settings.conf" | tr '\n' ' ')"; fail=1; }
    grep -q '^ra_btn_r3.gba' "$FX/data/settings.conf" && { echo "FAIL $size: an invalid ra_btn_r3.gba was kept"; fail=1; }
    # its second, Reset emulator settings, A twice (theme and sounds are already back)
    run_reset "home nds; press start; row System sys_reset; press a; press down; press a; press a; wait 300; shot reset-emulator"
    grep -q '^core.gba = gpsp' "$FX/data/settings.conf" || { echo "FAIL $size: emulator reset didn't restore core.gba: $(grep '^core.gba' "$FX/data/settings.conf")"; fail=1; }
    grep -q '^ra_shader = off' "$FX/data/settings.conf" || { echo "FAIL $size: emulator reset didn't restore ra_shader"; fail=1; }
    grep -q '^ra_btn_l2.snes' "$FX/data/settings.conf" && { echo "FAIL $size: emulator reset left a system's own RetroArch button"; fail=1; }
    grep -q '^theme = dark' "$FX/data/settings.conf" || { echo "FAIL $size: emulator reset wiped a system key"; fail=1; }
    for s in reset-system reset-emulator; do
        [ -s "$OUT/$size-$s-top.png" ] && [ -s "$OUT/$size-$s-bot.png" ] || { echo "FAIL $size: no $s shot"; fail=1; }
    done
    # an action is A's alone: on Shut down (Power, Y on the groups: up from Sleep, its first row), RIGHT twice (as a held
    # RIGHT repeats) isn't the second press; A twice then is (result 6: POWEROFF)
    alog=$OUT/$size-action.log
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" \
        --script "home nds; press start; press y; press up; press right; press right; press a; press a" \
        2> "$alog" || { echo "FAIL $size: banana-ui (action) exited $?"; fail=1; }
    [ "$(grep -c 'press right: settings result 0' "$alog")" = 2 ] && grep -q 'press a: settings result 6' "$alog" ||
        { echo "FAIL $size: Shut down by RIGHT, or not by A: $(grep 'press [ar]' "$alog" | tail -4 | tr '\n' ' ')"; fail=1; }
    # a layout theme (the image's canvas.json): every screen drawn from its JSON, home -> library -> a launch, a
    # tap on a system, and no complaint about the theme in the log
    llog=$OUT/$size-layout.log
    "$HERE/banana-ui" --headless "$OUT/$size-layout-" --size $size --assets "$HERE/assets/rnds" --banana "$HERE/assets/banana" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" \
        --theme "$HERE/../system/rootfs/usr/share/banana/themes/canvas.json" \
        --script "home nds; wait 1000; shot home; press right; wait 1000; shot home2; touch 1 160 250; wait 1000; press a; wait 1000; shot lib; \
            press down; wait 600; shot lib2; press a; wait 350; shot launch; wait 1000; wait 1" 2> "$llog" || { echo "FAIL $size: banana-ui (layout) exited $?"; fail=1; }
    grep -q "theme:" "$llog" && { echo "FAIL $size: the layout theme: $(grep 'theme:' "$llog" | head -3)"; fail=1; }
    grep -q "touch 160 250: used" "$llog" || { echo "FAIL $size: the layout theme's tap on a system"; fail=1; }
    grep -q "press down: used, view 1 sys 2 game 1" "$llog" || { echo "FAIL $size: the layout theme's own buttons (down: the next game)"; fail=1; }
    grep -q "launch 1: .*Monkey Puzzle League.nds" "$llog" || { echo "FAIL $size: the layout theme's launch: $(grep launch "$llog")"; fail=1; }
    for s in home home2 lib lib2 launch; do
        for p in top bot; do
            f=$OUT/$size-layout-$s-$p.png
            [ -s "$f" ] || { echo "FAIL $size: no $f"; fail=1; continue; }
            [ "$(convert "$f" -format '%[fx:standard_deviation>0.01]' info:)" = 1 ] || { echo "FAIL $size: $f is blank"; fail=1; }
        done
    done
    # layout touch drag: a free list draws items around scroll mid-drag past "range" (not blanking out),
    # scrollMode "none" and "edge" with "loop" stay fixed, and non-looping "edge" drags into view
    drag_theme() {
        cat > "$OUT/drag-theme.json" <<EOF
{ "name": "DragTest", "screens": { "home": { "top": { "type": "rect", "w": 640, "h": 480, "fill": "#000000" },
  "bottom": { "type": "group", "w": 640, "h": 480, "children": [
    { "type": "rect", "w": 640, "h": 480, "fill": "#000000" },
    { "type": "list", "source": "systems", "direction": "$1", "scrollMode": "$2", "loop": $3, "range": 1,
      "x": 0, "y": 100, "w": 640, "h": 200, "itemW": $4, "itemH": 100,
      "item": { "type": "rect", "x": "=320 + pos * 320 - 40", "y": 60, "w": 80, "h": 80, "fill": "#ff0000" } }
  ] } } } }
EOF
    }
    drag_run() {
        "$HERE/banana-ui" --headless "$OUT/$size-drag-$1-" --size $size --assets "$HERE/assets/rnds" --banana "$HERE/assets/banana" \
            --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" --theme "$OUT/drag-theme.json" \
            --script "$2" 2> "$OUT/$size-drag-$1.log" || { echo "FAIL $size: banana-ui (drag $1) exited $?"; fail=1; }
    }
    drag_theme free center false 160
    drag_run free-center "home 0; touchdown 1 600 200; touchmove 1 560 200; touchmove 1 80 200; shot mid; touchup 1 80 200"
    grep -q "touchup 80 200: used, view 0 sys 3" "$OUT/$size-drag-free-center.log" ||
        { echo "FAIL $size: free list drag didn't settle on sys 3: $(cat "$OUT/$size-drag-free-center.log")"; fail=1; }
    [ "$(convert "$OUT/$size-drag-free-center-mid-bot.png" -format '%[fx:maxima>0.5]' info:)" = 1 ] ||
        { echo "FAIL $size: free list blanked out mid-drag past range"; fail=1; }
    drag_theme free none false 160
    drag_run free-none "home 0; touchdown 1 600 200; touchmove 1 100 200; touchup 1 100 200"
    grep -q "touchmove 100 200: unused" "$OUT/$size-drag-free-none.log" && grep -q "touchup 100 200: unused, view 0 sys 0" "$OUT/$size-drag-free-none.log" ||
        { echo "FAIL $size: free list with scrollMode none dragged: $(cat "$OUT/$size-drag-free-none.log")"; fail=1; }
    drag_theme free edge true 160
    drag_run free-edge-loop "home 0; touchdown 1 600 200; touchmove 1 100 200; touchup 1 100 200"
    grep -q "touchmove 100 200: unused" "$OUT/$size-drag-free-edge-loop.log" && grep -q "touchup 100 200: unused, view 0 sys 0" "$OUT/$size-drag-free-edge-loop.log" ||
        { echo "FAIL $size: free list with scrollMode edge + loop dragged: $(cat "$OUT/$size-drag-free-edge-loop.log")"; fail=1; }
    drag_theme column edge false 640
    drag_run col-edge "home 0; touchdown 1 320 260; touchmove 1 320 220; touchmove 1 320 20; touchup 1 320 20"
    grep -q "touchmove 320 20: used" "$OUT/$size-drag-col-edge.log" && grep -q "touchup 320 20: used, view 0 sys 2" "$OUT/$size-drag-col-edge.log" ||
        { echo "FAIL $size: column edge drag failed: $(cat "$OUT/$size-drag-col-edge.log")"; fail=1; }
    drag_theme column none false 640
    drag_run col-none "home 0; touchdown 1 320 260; touchmove 1 320 20; touchup 1 320 20"
    grep -q "touchmove 320 20: unused" "$OUT/$size-drag-col-none.log" && grep -q "touchup 320 20: unused, view 0 sys 0" "$OUT/$size-drag-col-none.log" ||
        { echo "FAIL $size: column with scrollMode none dragged: $(cat "$OUT/$size-drag-col-none.log")"; fail=1; }
    # the game panel with the Pokémon companion (a made-up Emerald with made-up icons, RetroArch's replies from the
    # decoder's test): its pages from the start - the made-up ROM is none of the games the pages read, so "Not
    # supported" alone, as for a ROM hack not in the list -, Back to game (the tiles, no tabs of the pages), a battle
    # (the tiles stay);
    # then the same in the light theme and in Chinese
    klog=$OUT/$size-pokemon.log
    pkscript="home nds; gamepanel 1 $OUT/poke.gba; gshot pk-wait; gbahost; pokefeed $OUT/poke-party.txt; gshot pk-party; gtouch 600 28; gshot pk-game; \
        gtouch 185 447; gshot pk-team; wait 300; pokefeed $OUT/poke-battle.txt; wait 300; pokefeed $OUT/poke-battle.txt; gshot pk-battle; \
        gbutton back; gbutton back; gbutton back; gbutton f; gbutton f; gbutton l3"
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "$pkscript; gamepanel 1 $FX/roms/nds/Peel Quest.nds; gshot pk-none" 2> "$klog" ||
        { echo "FAIL $size: banana-ui (Pokémon companion) exited $?"; fail=1; }
    kcheck() { grep -q "$1" "$klog" || { echo "FAIL $size: no '$1' (Pokémon companion)"; fail=1; }; }
    kcheck "gamepanel .*poke.gba: companion Pokémon Emerald"
    kcheck "413 icons (413 palette numbers, 3 palettes), 6 growth rates"
    kcheck "gbahost: unsupported .*view pages:Party"
    kcheck "pokefeed .*poke-party.txt: asked [0-9]*, party 4, battle 0, foes 0, view pages:Party"
    kcheck "gtouch 600 28: action 0 keys 0 view game"
    kcheck "gtouch 185 447: action 0 keys 0 view game"
    kcheck "pokefeed .*poke-battle.txt: asked [0-9]*, party 4, battle 1, foes 1, view game"
    # the switch: Back (its job Companion, the template's) the companion and the menu again; F the menu, and nothing on
    # it; L3 (the game's own) nothing
    kcheck "gbutton back: switched view pages:"
    kcheck "gbutton back: switched view game"
    kcheck "gbutton f: switched view game"
    kcheck "gbutton f: nothing view game"
    kcheck "gbutton l3: nothing view game"
    kcheck "gamepanel .*Peel Quest.nds: companion none"
    # the GBA companion's pages (gba/panel.h) on the player's own Emerald (GBA_ROMS, default ~/gba-companion/roms): its
    # data read, Back to game shows the tiles with the pages' own tabs, and each of those opens its page
    EM=$(ls "${GBA_ROMS:-$HOME/gba-companion/roms}"/*Emerald*.gba 2>/dev/null | head -n 1)
    if [ -n "$EM" ]; then
        GL=$OUT/$size-gba-pages.log
        gs="home nds; gamepanel 1 $EM; pokefeed $OUT/poke-party.txt; gbahost; gshot gba-pages"
        # Menu (the pages' corner) shows the menu, the icon in the same corner the pages again; then each page by the
        # pages' own tabs (eight across the dock, x 12..628)
        gs="$gs; gtouch 600 28; gshot gba-game; gtouch 600 28; gshot gba-again"
        i=0
        for page in Battle Party Team Here Map Guide Dex Log; do
            gs="$gs; gtouch $((12 + i * 604 / 8 + 604 / 16)) 447; gshot gba-tab-$page"
            i=$((i + 1))
        done
        # a battle starting shows the Battle page (the made-up battle's replies on the player's Emerald)
        gs="$gs; wait 300; pokefeed $OUT/poke-battle.txt; wait 300; pokefeed $OUT/poke-battle.txt; gshot gba-battle"
        "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
            --roms "$FX/roms" --data "$FX/data" --script "$gs" 2> "$GL" || { echo "FAIL $size: banana-ui (GBA pages) exited $?"; fail=1; }
        grep -q "gbahost: ready Emerald view pages:" "$GL" || { echo "FAIL $size: the GBA pages didn't take the panel: $(grep gbahost "$GL")"; fail=1; }
        grep -q "pokefeed .*poke-battle.txt: asked [0-9]*, party 4, battle 1, foes 1, view pages:Battle" "$GL" || { echo "FAIL $size: a battle didn't show the Battle page: $(grep poke-battle "$GL" | tail -1)"; fail=1; }
        # a Spanish release (#181: Esmeralda, BPES, the English one's tables) is read as its game, not "unsupported"
        # (#209's new pages knew the English codes only): the player's Emerald with the Spanish code
        ES=$OUT/esmeralda.gba; cp "$EM" "$ES"; printf 'BPES' | dd of="$ES" bs=1 seek=172 conv=notrunc 2>/dev/null
        EL=$OUT/$size-gba-es.log
        "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
            --roms "$FX/roms" --data "$FX/data" --script "home nds; gamepanel 1 $ES; pokefeed $OUT/poke-party.txt; gbahost; gshot gba-es" 2> "$EL" ||
            { echo "FAIL $size: banana-ui (Esmeralda) exited $?"; fail=1; }
        grep -q "gbahost: ready Esmeralda view pages:" "$EL" || { echo "FAIL $size: the Spanish Emerald: $(grep gbahost "$EL")"; fail=1; }
        rm -f "$ES"
        grep -q "gtouch 600 28: action 0 keys 0 view game" "$GL" || { echo "FAIL $size: Menu didn't show the menu: $(grep -m1 'gtouch 600' "$GL")"; fail=1; }
        grep -q "gtouch 600 28: action 0 keys 0 view pages:" "$GL" || { echo "FAIL $size: the menu's icon didn't show the pages: $(grep 'gtouch 600' "$GL" | tail -1)"; fail=1; }
        cmp -s "$OUT/$size-gba-pages-bot.png" "$OUT/$size-gba-game-bot.png" && { echo "FAIL $size: the menu is the pages' picture"; fail=1; }
        i=0
        for page in Battle Party Team Here Map Guide Dex Log; do
            # (Battle: dimmed outside a battle, the tap stays on the page before)
            x=$((12 + i * 604 / 8 + 604 / 16))
            if [ $page = Battle ]; then want="pages:"; else want="pages:$page\$"; fi
            grep -q "gtouch $x 447: action 0 keys 0 view $want" "$GL" || { echo "FAIL $size: the pages' $page tab: $(grep "gtouch $x 447" "$GL")"; fail=1; }
            i=$((i + 1))
        done
    else
        echo "the GBA pages' panel test skipped (no Emerald ROM in GBA_ROMS)"
    fi
    # Pokémon Unbound (CFRU; GBA_HACKS, default ~/gba-companion/hacks): its pages take the panel too (2026-11-04: it
    # had only the old views), and switch with the menu
    UB=$(find "${GBA_HACKS:-$HOME/gba-companion/hacks}" -maxdepth 2 -name '*Unbound*.gba' 2>/dev/null | head -n 1)
    if [ -n "$UB" ]; then
        UL=$OUT/$size-gba-unbound.log
        "$HERE/banana-ui" --headless "$OUT/$size-ub-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
            --roms "$FX/roms" --data "$FX/data" --script "home nds; gamepanel 1 $UB; gbahost; gshot ub-pages; gtouch 600 28; gshot ub-game; gtouch 600 28; gshot ub-again" 2> "$UL" ||
            { echo "FAIL $size: banana-ui (Unbound's pages) exited $?"; fail=1; }
        grep -q "gbahost: ready Unbound view pages:" "$UL" || { echo "FAIL $size: Unbound's pages: $(grep -E 'gbahost|gba companion' "$UL" | head -n 3 | tr '\n' ' ')"; fail=1; }
        # (no save fed: the pages wait for it, their tabs not yet usable - the switch both ways)
        grep -q "gtouch 600 28: action 0 keys 0 view game" "$UL" || { echo "FAIL $size: Unbound's Menu: $(grep 'gtouch 600' "$UL" | head -1)"; fail=1; }
        grep -q "gtouch 600 28: action 0 keys 0 view pages:" "$UL" || { echo "FAIL $size: Unbound's icon: $(grep 'gtouch 600' "$UL" | tail -1)"; fail=1; }
    else
        echo "the Unbound panel test skipped (no Unbound ROM in GBA_HACKS)"
    fi
    # the game panel's on-screen keyboard (a computer's game: C64, ZX Spectrum): the Keys tile opens it, a key types,
    # Done brings the tiles back (BANANA_TEST_VKBD: the tile without a /dev/uinput device)
    KK=$OUT/$size-keys.log
    BANANA_TEST_VKBD=1 "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" \
        --script "home nds; gamepanel 1 /nonexistent.gba; gshot keys-tile; gtouch 576 360; gshot keys-page; gtouch 43 92; gshot keys-typed; gtouch 590 350; gshot keys-back" 2> "$KK" ||
        { echo "FAIL $size: banana-ui (panel keyboard) exited $?"; fail=1; }
    for s in keys-tile keys-page keys-typed keys-back; do
        [ -s "$OUT/$size-$s-bot.png" ] || { echo "FAIL $size: no $s picture"; fail=1; }
    done
    grep -q "gtouch 576 360: action 0 keys 1" "$KK" || { echo "FAIL $size: the Keys tile didn't open the keyboard"; fail=1; }
    grep -q "gtouch 590 350: action 0 keys 0" "$KK" || { echo "FAIL $size: Done didn't close the keyboard"; fail=1; }
    # a PSP game's panel (#291: PPSSPP, run-psp): its own panel (R2 fast-forwards, no States view: BANANA_TEST_PSP)
    # that still takes its tiles' taps, and it is not the plain panel's picture
    PL=$OUT/$size-psp.log; PN=$OUT/$size-plain.log
    BANANA_TEST_PSP=1 BANANA_TEST_VKBD=1 "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" \
        --script "home 0; gamepanel 1 /nonexistent.gba; gshot psp-panel; gtouch 66 360; gtouch 372 360; gtouch 474 360" 2> "$PL" ||
        { echo "FAIL $size: banana-ui (PSP panel) exited $?"; fail=1; }
    BANANA_TEST_VKBD=1 "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" \
        --script "home 0; gamepanel 1 /nonexistent.gba; gshot plain-panel" 2> "$PN" ||
        { echo "FAIL $size: banana-ui (plain panel) exited $?"; fail=1; }
    [ -s "$OUT/$size-psp-panel-bot.png" ] || { echo "FAIL $size: no psp-panel picture"; fail=1; }
    cmp -s "$OUT/$size-psp-panel-bot.png" "$OUT/$size-plain-panel-bot.png" && { echo "FAIL $size: the PSP panel is the plain panel's picture"; fail=1; }
    grep -q "gtouch 66 360: action 1 " "$PL" || { echo "FAIL $size: the PSP Save tile: $(grep 'gtouch 66' "$PL")"; fail=1; }
    grep -q "gtouch 372 360: action 4 " "$PL" || { echo "FAIL $size: the PSP Fast tile: $(grep 'gtouch 372' "$PL")"; fail=1; }
    grep -q "gtouch 474 360: action 5 " "$PL" || { echo "FAIL $size: the PSP Quit tile: $(grep 'gtouch 474' "$PL")"; fail=1; }
    # Second screen > Game panel theme > Dark (#75): under the light theme the game panel is the dark theme's own, pixel
    # for pixel; with the row as it comes ("As the menu") it is light; and Settings after the game is light again
    PT=$OUT/fixture-panel-theme
    ptrun() {   # ptrun <name> <settings.conf lines> <script>
        rm -rf "$PT"; cp -r "$FX/data" "$PT"; printf "$2" >> "$PT/settings.conf"
        "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
            --roms "$FX/roms" --data "$PT" --script "$3" 2> "$OUT/$size-$1.log" || { echo "FAIL $size: banana-ui ($1) exited $?"; fail=1; }
    }
    ptrun pt-light 'theme = light\n' "home 0; gamepanel 1 /nonexistent.gba; gshot pt-light; gameclose; press start; shot pt-light-settings"
    ptrun pt-dark 'theme = light\nretroarch_panel_theme = dark\n' "home 0; gamepanel 1 /nonexistent.gba; gshot pt-dark; gameclose; press start; shot pt-dark-settings"
    ptrun pt-ref 'theme = dark\nretroarch_panel_theme = dark\n' "home 0; gamepanel 1 /nonexistent.gba; gshot pt-ref"
    cmp -s "$OUT/$size-pt-dark-bot.png" "$OUT/$size-pt-ref-bot.png" || { echo "FAIL $size: Game panel theme > Dark: the panel under the light theme isn't the dark theme's"; fail=1; }
    cmp -s "$OUT/$size-pt-light-bot.png" "$OUT/$size-pt-ref-bot.png" && { echo "FAIL $size: the light theme's game panel is the dark one without being asked"; fail=1; }
    cmp -s "$OUT/$size-pt-dark-settings-bot.png" "$OUT/$size-pt-light-settings-bot.png" || { echo "FAIL $size: Game panel theme > Dark: Settings after the game isn't in the light theme again"; fail=1; }
    grep -q '^retroarch_panel_theme = dark$' "$PT/settings.conf" || { echo "FAIL $size: retroarch_panel_theme = dark didn't stay in settings.conf"; fail=1; }
    LX=$OUT/fixture-light; rm -rf "$LX"; cp -r "$FX/data" "$LX"; printf 'theme = light\nlanguage = zh-cn\n' >> "$LX/settings.conf"
    "$HERE/banana-ui" --headless "$OUT/$size-zh-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$LX" --script "$pkscript" 2> "$OUT/$size-pokemon-zh.log" || { echo "FAIL $size: banana-ui (Pokémon companion, light, zh-cn) exited $?"; fail=1; }
    for s in pk-wait pk-party pk-game pk-team pk-battle pk-none zh-pk-party zh-pk-game zh-pk-team zh-pk-battle; do
        f=$OUT/$size-$s-bot.png
        [ -s "$f" ] || { echo "FAIL $size: no $f"; fail=1; continue; }
        [ "$(convert "$f" -format '%[fx:standard_deviation>0.01]' info: 2>/dev/null)" = 1 ] || { echo "FAIL $size: $f is blank"; fail=1; }
    done
    # the game panel with the game companion (gamecomp.h; definitions from the companion data in tests/companions):
    # Castlevania's seven pages by their tabs with RetroArch's replies for each, a list row opened and closed, Menu (the
    # corner) to the menu, its icon and Back back to the companion, F to the menu; Golden Sun's party list; Tetris
    # Worlds (reference pages: nothing read); Emerald (the Pokémon companion's)
    glog=$OUT/$size-gamecomp.log
    tab() { echo "gtouch $((18 + 604 * $1 / $2 + 302 / $2)) 447"; }
    gcs="home nds; gcpanel 1 $HERE/tests/companions $OUT/gc-castlevania.gba; gshot gc-wait; gcfeed $OUT/gc-cv-status.txt; gshot gc-status"
    i=1; for pg in detail battle map bag collection progress; do
        gcs="$gcs; $(tab $i 7); gcfeed $OUT/gc-cv-$pg.txt; gshot gc-$pg"; i=$((i + 1))
    done
    gcs="$gcs; $(tab 4 7); gcfeed $OUT/gc-cv-bag.txt; gshot gc-bag2; gtouch 200 175; gshot gc-row; gtouch 200 175; gshot gc-row-back; gtouch 600 28; gshot gc-game"
    gcs="$gcs; gtouch 600 28; gbutton back; gbutton back; gbutton f; gbutton f"
    gcs="$gcs; gcpanel 1 $HERE/tests/companions $OUT/gc-goldensun.gba; gcfeed $OUT/gc-gs-status.txt; gshot gc-gs-status; $(tab 1 7); gcfeed $OUT/gc-gs-detail.txt; gshot gc-gs-detail"
    gcs="$gcs; gcpanel 1 $HERE/tests/companions $OUT/gc-tetris.gba; gcfeed -; gshot gc-tetris; gcpanel 1 $HERE/tests/companions $OUT/gc-emerald.gba"
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "$gcs" 2> "$glog" || { echo "FAIL $size: banana-ui (game companion) exited $?"; fail=1; }
    gcheck() { grep -q "$1" "$glog" || { echo "FAIL $size: no '$1' (game companion)"; fail=1; }; }
    gcheck "gcpanel .*gc-castlevania.gba: companion Castlevania"
    gcheck "gcfeed .*gc-cv-status.txt: asked [1-6] .* seen 1"
    gcheck "gcpanel .*gc-goldensun.gba: companion Golden Sun"
    gcheck "gcfeed -: asked 0 () seen 1"
    gcheck "gcpanel .*gc-emerald.gba: companion none"
    gcheck "gtouch 600 28: action 0 keys 0 view game"
    gcheck "gtouch 600 28: action 0 keys 0 view gc:bag"
    gcheck "gbutton back: switched view game"
    gcheck "gbutton back: switched view gc:bag"
    gcheck "gbutton f: switched view game"
    gcheck "gbutton f: nothing view game"
    for s in gc-wait gc-status gc-detail gc-battle gc-map gc-bag gc-collection gc-progress gc-row gc-row-back gc-game gc-gs-status gc-gs-detail gc-tetris; do
        f=$OUT/$size-$s-bot.png
        [ -s "$f" ] || { echo "FAIL $size: no $f"; fail=1; continue; }
        [ "$(convert "$f" -format '%[fx:standard_deviation>0.01]' info: 2>/dev/null)" = 1 ] || { echo "FAIL $size: $f is blank"; fail=1; }
    done
    for pair in "gc-wait gc-status" "gc-status gc-detail" "gc-detail gc-map" "gc-map gc-bag" "gc-bag gc-row" "gc-row gc-row-back" "gc-collection gc-progress" "gc-progress gc-game" "gc-gs-status gc-gs-detail"; do
        a=${pair% *}; b=${pair#* }
        cmp -s "$OUT/$size-$a-bot.png" "$OUT/$size-$b-bot.png" && { echo "FAIL $size: $a and $b are the same picture (game companion)"; fail=1; }
    done
    # the menu's UX checks (the row's ends, the box art's frame, text on the accent, ...)
    . "$HERE/tests/ux.sh"
    # the first-time setup's slides and the first boot's arrival
    . "$HERE/tests/setup.sh"
    # the reader: text files from Files, a game's guide from its page (#173, #203)
    . "$HERE/tests/reader.sh"
    # each view drew something of its own (not the same frame again)
    # (a ROM not supported: the tiles have no tabs and a battle leaves them be, so pk-game, pk-team and pk-battle match)
    for pair in "pk-party pk-game" "pk-party zh-pk-party"; do
        a=${pair% *}; b=${pair#* }
        cmp -s "$OUT/$size-$a-bot.png" "$OUT/$size-$b-bot.png" && { echo "FAIL $size: $a and $b are the same picture"; fail=1; }
    done
    # Files (the shelf's tile): a card of its own (the fixture again) and a second card in /dev/shm when that is a
    # file system of its own (a move between the two then copies and deletes, as between the RG DS Plus's cards).
    # Copy to the second card, move back into gba, folders made and renamed by touch (a name refused), a paste over
    # names already there (Replace, Keep both, Skip), a copy beside itself, a card's own folder offered no Move or
    # Delete, a folder pasted into itself refused, a folder deleted with what is in it, a file too big for the room
    # refused before a byte, and a folder of 200 long names scrolled through within the settings' cache budget
    FM=$OUT/fm-$size; mlog=$OUT/$size-files.log; : > "$mlog"
    "$HERE/tests/fixture.sh" "$FM" >/dev/null
    SD2=$(mktemp -d /dev/shm/banana-sd2.XXXXXX 2>/dev/null || true)
    if [ -z "$SD2" ] || [ "$(stat -c %d "$SD2")" = "$(stat -c %d "$FM")" ]; then
        [ -n "$SD2" ] && rmdir "$SD2"
        SD2=$OUT/sd2-$size; rm -rf "$SD2"; mkdir -p "$SD2"
        echo "note $size: /dev/shm isn't a file system of its own here: the move between cards is a rename"
    fi
    run_fm() { BANANA_SD2="$SD2" "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" \
        --banana "$HERE/assets/banana" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FM/roms" \
        --data "$FM/data" --script "$1" 2>> "$mlog" || { echo "FAIL $size: banana-ui (files) exited $?"; fail=1; }; }
    fcheck() { grep -q "$1" "$mlog" || { echo "FAIL $size: files: no '$1'"; fail=1; }; }
    fsame() { cmp -s "$1" "$2" || { echo "FAIL $size: files: $1 isn't $2"; fail=1; }; }
    fhas() { [ -e "$1" ] || { echo "FAIL $size: files: no $1"; fail=1; }; }
    fnot() { [ -e "$1" ] && { echo "FAIL $size: files: $1 is there"; fail=1; }; true; }
    N=$FM/roms/nds G=$FM/roms/gba
    # the cards; This card's root (data, roms) > roms (gb, gba, nds, snes) > nds; two games marked, copied, pasted on the second card
    run_fm "homeid files; press a; shot files-cards; press a; press down; press a; press down; press down; press a; shot files-folder; \
        press down; press y; press down; press y; press x; shot files-actions; press a; press b; press b; press b; press down; press a; \
        press x; press a; shot files-pasted"
    fcheck "press a: banana:files open"
    fcheck "files: Copied 2 files (8.0 KB) into Second SD card."
    fsame "$SD2/Banana Kart DS.nds" "$N/Banana Kart DS.nds"; fsame "$SD2/Monkey Puzzle League.nds" "$N/Monkey Puzzle League.nds"
    # both moved from the second card into gba (a file at a time between two file systems)
    run_fm "homeid files; press a; press down; press a; press y; press down; press y; press x; press down; press a; press b; press up; \
        press a; press down; press a; press down; press a; press x; press a; shot files-moved"
    fcheck "files: Moved 2 files (8.0 KB) into This card/roms/gba."
    fnot "$SD2/Banana Kart DS.nds"; fnot "$SD2/Monkey Puzzle League.nds"
    fsame "$G/Banana Kart DS.nds" "$N/Banana Kart DS.nds"; fsame "$G/Monkey Puzzle League.nds" "$N/Monkey Puzzle League.nds"
    # in gba: New folder "a:b" refused, then "rpg"; "x"; rpg renamed to x (taken: refused), then to y; a game renamed (.NDS)
    run_fm "homeid files; press a; press a; press down; press a; press down; press a; press x; press down; press down; press down; \
        press down; press a; $(key 2,0) press x; $(key 2,9) press x; $(key 3,4) press start; shot files-badname; press b; press b; press b; \
        $(key 1,3 1,9 2,4) press start; press x; press down; press down; press down; press down; press a; $(key 3,1) press start; \
        press up; press x; press down; press down; press a; press b; press b; press b; $(key 3,1) press start; press b; $(key 1,5) press start; \
        press down; press x; press down; press down; press a; press b; press b; press b; press x; $(key 3,5 2,2 2,1) press start"
    fcheck "files: new folder refused: A name can't have : in it"
    fcheck "files: Made the folder rpg."
    fcheck "files: rename refused: There is already something called x here."
    fcheck "files: Renamed rpg to y."
    fcheck "files: Renamed Banana Kart DS.nds to Banana Kart DS.NDS."
    fhas "$G/x"; fhas "$G/y"; fnot "$G/rpg"; fnot "$G/a:b"; fhas "$G/Banana Kart DS.NDS"
    # Peel Quest from nds into gba, where an older one is: Replace (A twice), then Keep both, then Skip
    echo old > "$G/Peel Quest.nds"
    run_fm "homeid files; press a; press a; press down; press a; press down; press down; press a; press down; press down; press down; \
        press x; press a; press b; press up; press a; press x; press a; shot files-clash; press down; press a; press a; \
        press x; press a; press a; press x; press a; press down; press down; press a"
    fsame "$G/Peel Quest.nds" "$N/Peel Quest.nds"; fsame "$G/Peel Quest (2).nds" "$N/Peel Quest.nds"; fnot "$G/Peel Quest (3).nds"
    fcheck "files: Nothing was pasted. 1 left as it was."
    # roms: gb (a system's folder) offered no Move, Rename or Delete; gba copied and pasted into itself: refused; in gba
    # the folder old deleted with what is in it; Orchard Tactics copied beside itself
    mkdir -p "$G/old/sub"; echo f > "$G/old/sub/f"; echo g > "$G/old/g"
    run_fm "homeid files; press a; press a; press down; press a; press x; press b; press down; press x; press a; press a; press x; press a; \
        press x; press down; press down; press down; press down; press a; press a; press down; press down; press down; press down; press x; \
        press down; press a; press x; press a"
    fcheck "files: actions for gb: Copy, New folder, Mark all"
    fcheck "files: paste refused: A folder can't go into itself"
    fcheck "files: Deleted 1 folder."
    fnot "$G/old"; fhas "$N/Peel Quest.nds"
    fsame "$G/Orchard Tactics (2).gba" "$G/Orchard Tactics.gba"
    # a file bigger than the second card's room: refused before a byte is written
    truncate -s 1T "$FM/roms/gb/big.gb"
    run_fm "homeid files; press a; press a; press down; press a; press a; press x; press a; press b; press b; press b; press down; press a; \
        press x; press a"
    fcheck "files: Not enough room: "
    fnot "$SD2/big.gb"; [ -z "$(ls -A "$SD2")" ] || { echo "FAIL $size: files: left on the second card: $(ls -A "$SD2")"; fail=1; }
    rm -f "$FM/roms/gb/big.gb"
    # 200 long names: the settings' cache stays within its budget, banana-ui's memory within 64 MB of where it was
    mkdir -p "$FM/long"
    for i in $(seq 100 299); do : > "$FM/long/$i Some Rather Long Game Title With A Subtitle - The Revenge of the Long File Names (Europe) (En,Fr,De,Es,It) (Rev 1).nds"; done
    steps=""; for i in $(seq 200); do steps="$steps press down; frame;"; done
    run_fm "homeid files; press a; press a; press down; press a; mem; $steps mem; shot files-long"
    awk '/mem: RSS/ { rss[++n] = $3; for (i = 1; i <= NF; i++) if ($i == "settings") { used = $(i + 4); budget = $(i + 8) } }
        END { if (n < 2 || used == "" || used + 0 > budget + 0 || rss[2] - rss[1] > 65536) { print "FAIL: files: cache " used " of " budget " MB, RSS " rss[1] " -> " rss[2] " kB"; exit 1 } }' "$mlog" \
        || { echo "FAIL $size: files: memory, see $mlog"; fail=1; }
    # a fresh card for the rest (fm2): a job on its thread, its page shot while it works and Y twice stopping it; RIGHT
    # never choosing an action; a 244-byte name copied; an empty folder copied and a folder merged said as one folder;
    # Mark all in roms moving or deleting only the user's own folder; SELECT leaving a rename; a Windows device name
    FM=$OUT/fm2-$size; mlog=$OUT/$size-files2.log; : > "$mlog"
    "$HERE/tests/fixture.sh" "$FM" >/dev/null
    rm -rf "$SD2"/* 2>/dev/null || true
    N=$FM/roms/nds G=$FM/roms/gba
    # in gba: X, down to Delete, RIGHT twice (as a held RIGHT repeats: a page down, to Mark all); B, RIGHT twice in the
    # folder (pages too): nothing deleted or copied
    run_fm "homeid files; press a; press a; press down; press a; press down; press a; press x; press down; press down; press down; \
        press right; press right; press b; press right; press right"
    fhas "$G/Orchard Tactics.gba"; grep -q "files: Deleted\|files: copy" "$mlog" && { echo "FAIL $size: files: RIGHT chose an action"; fail=1; }
    # Big.gba (256 MB, sparse) copied beside itself on its thread, slower than a card (100 ms a MiB: 25 s, longer than
    # a shot takes even in a sanitizer's build; Stop ends it within a block): its page shot while it works (the page
    # comes 300 ms after the first update since the paste: frame, then wait), Y twice
    truncate -s 256M "$G/Big.gba"
    BANANA_FILES_ASYNC=1 BANANA_FILES_PACE=100 run_fm "homeid files; press a; press a; press down; press a; press down; press a; press x; press a; \
        press x; press a; frame; wait 400; sleep 30; shot files-job; press y; press y; filesdone"
    fcheck "files: Stopped: 0 of 1 done."
    fnot "$G/Big (2).gba"; [ -z "$(ls -A "$G" | grep '^\.banana-')" ] || { echo "FAIL $size: files: a hidden copy left in gba"; fail=1; }
    rm -f "$G/Big.gba"
    long=$(printf 'A%.0s' $(seq 241)).gb; : > "$FM/roms/gb/$long"
    run_fm "homeid files; press a; press a; press down; press a; press a; press x; press a; press b; press b; press b; press down; press a; \
        press x; press a"
    fcheck "files: Copied 1 file into Second SD card."; fhas "$SD2/$long"
    mkdir "$G/empty"; mkdir -p "$N/pack" "$G/pack"; : > "$N/pack/a.nds"; : > "$N/pack/b.nds"
    run_fm "homeid files; press a; press a; press down; press a; press down; press a; press x; press a; press b; press b; press b; \
        press down; press a; press x; press a"
    fcheck "files: Copied 1 folder into Second SD card."; fhas "$SD2/empty"
    run_fm "homeid files; press a; press a; press down; press a; press down; press down; press a; press down; press x; press down; press a; \
        press b; press up; press a; press x; press a; press down; press a; press a"
    fcheck "files: Moved 1 folder into This card/roms/gba."; fhas "$G/pack/a.nds"; fnot "$N/pack"
    mkdir "$FM/roms/my-stuff"
    run_fm "homeid files; press a; press a; press down; press a; press x; press down; press down; press a; press x; press down; press down; \
        press a; press a"
    fcheck "files: actions for 5 items: Copy, Move, Delete, New folder, Unmark all"
    fcheck "files: Deleted 1 folder."; fnot "$FM/roms/my-stuff"; fhas "$FM/roms/gb"
    # (SELECT on the keyboard: back to the actions, the cursor on Rename; two down is New folder)
    run_fm "homeid files; press a; press a; press down; press a; press down; press a; press x; press down; press down; press a; press select; \
        press down; press down; press a; $(key 3,5 1,6 2,8) press start"
    fhas "$G/empty"; grep -q "files: Renamed" "$mlog" && { echo "FAIL $size: files: SELECT renamed"; fail=1; }
    fcheck "files: new folder refused: Windows keeps the name nul"
    # a swipe up that starts on a row (the fourth) scrolls a page (the sixth chosen), not a tap on that row
    mkdir -p "$FM/swipe"; for i in 00 01 02 03 04 05 06 07 08 09 10 11; do : > "$FM/swipe/f$i"; done
    run_fm "homeid files; press a; press a; press down; press down; press a; swipe 300 300 300 100; press x"
    fcheck "files: actions for f05:"
    # LEFT and RIGHT turn a page (5 rows), L and R go to the first and last rows: in swipe, from f00, RIGHT twice is f10,
    # R f11, LEFT f06, L f00 (X on each: its actions)
    run_fm "homeid files; press a; press a; press down; press down; press a; press right; press right; press x; press b; press r; press x; \
        press b; press left; press x; press b; press l; press x"
    for f in f10 f11 f06 f00; do fcheck "files: actions for $f:"; done
    # a systems.conf of the user's made before Files (no [files]): the tile is there all the same
    awk '/^\[files\]/ { skip = 1; next } /^\[/ { skip = 0 } !skip' "$HERE/../system/rootfs/etc/banana/systems.conf" > "$OUT/systems-nofiles.conf"
    nlog=$OUT/$size-nofiles.log
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --banana "$HERE/assets/banana" \
        --systems "$OUT/systems-nofiles.conf" --roms "$FM/roms" --data "$FM/data" --script "homeid files; press a" 2> "$nlog" \
        || { echo "FAIL $size: banana-ui (no [files]) exited $?"; fail=1; }
    grep -q "press a: banana:files open" "$nlog" || { echo "FAIL $size: no Files tile without [files] in systems.conf"; fail=1; }
    for s in files-cards files-folder files-actions files-pasted files-moved files-badname files-clash files-long files-job; do
        for p in top bot; do
            f=$OUT/$size-$s-$p.png
            [ -s "$f" ] || { echo "FAIL $size: no $f"; fail=1; continue; }
            [ "$(convert "$f" -format '%[fx:standard_deviation>0.01]' info:)" = 1 ] || { echo "FAIL $size: $f is blank"; fail=1; }
        done
    done
    case $SD2 in /dev/shm/*) rm -rf "$SD2" ;; esac
    # Files' servers (settings_servers.cpp), with banana-fetch itself (built when this computer has its libraries; the
    # top Makefile's test does it) and its test protocol, "dir", standing in for a server (a folder here; only with
    # BANANA_FETCH_TEST=1). Headless, the menu runs banana-fetch's runner to the end at once. A server's folder browsed,
    # two files marked and downloaded into the folder their type says (the zip unpacked, as asked; RIGHT on the server
    # logs in to nothing); a folder made and chosen through Files' own navigation (and a choice given up on); a file
    # copied on the server and pasted into a new folder of the card (not into banana/); an archive on the card unpacked
    # where it is; an option changed, a server added, a locked server's password typed; the connection lost with Wi-Fi
    # off (the folder back once it connects, B out of it meanwhile); a job's runner at work beside the menu (its
    # progress, the retry's countdown, X Stop and Y Cancel tapped); a server's folder of long names within the cache
    if [ -x "$HERE/banana-fetch" ]; then
        SV=$OUT/sv-$size; slog=$OUT/$size-servers.log; NAS=$OUT/nas-$size; SRUN=$OUT/srun-$size
        "$HERE/tests/fixture.sh" "$SV" >/dev/null
        rm -rf "$NAS" "$SRUN"; mkdir -p "$NAS/Games/nds" "$NAS/Games/gba" "$SRUN"; : > "$slog"
        head -c 70000 /dev/urandom > "$NAS/Games/nds/Alpha Quest.nds"
        head -c 1000 /dev/zero > "$NAS/Games/gba/Echo.gba"
        python3 - "$NAS/Games/nds/Beta Racer.zip" "$SV/Delta.zip" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1], 'w', zipfile.ZIP_DEFLATED) as z:
    z.writestr('Beta Racer.nds', b'B' * 50000)
with zipfile.ZipFile(sys.argv[2], 'w', zipfile.ZIP_DEFLATED) as z:
    z.writestr('Delta/Delta.gba', b'D' * 30000)
PY
        printf '[locked]\nname = Locked\nprotocol = dir\nhost = %s\nuser = u\nremember = no\n\n[testnas]\nname = Test NAS\nprotocol = dir\nhost = %s\nguest = yes\nstart = /Games\n' \
            "$NAS" "$NAS" > "$SV/data/nas.conf"
        SV_SD2=""  # (the second card: set only where a scenario wants it)
        # (box art fetched by itself after a download: a stand-in that notes it ran)
        printf '#!/bin/sh\necho ran >> "%s"\necho "done 1 1" > "%s"\n' "$OUT/$size-scrape-ran.txt" "$SRUN/scrape.status" > "$OUT/scrape-stub.sh"; chmod +x "$OUT/scrape-stub.sh"
        run_sv() { BANANA_SCRAPE="$OUT/scrape-stub.sh" BANANA_SD2="$SV_SD2" BANANA_FETCH="$HERE/banana-fetch" BANANA_FETCH_TEST=1 BANANA_FETCH_TEST_FAST=1 BANANA_FETCH_TEST_PASSWORD=qwe BANANA_RUN="$SRUN" \
            "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --banana "$HERE/assets/banana" \
            --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$SV/roms" --data "$SV/data" --script "$1" 2>> "$slog" ||
            { echo "FAIL $size: banana-ui (servers) exited $?"; fail=1; }; }
        scheck() { grep -q "$1" "$slog" || { echo "FAIL $size: servers: no '$1'"; fail=1; }; }
        # (headless, a press the menu takes isn't followed by its update: "wait 1" lets banana-fetch's answer in)
        # one card: Files opens on its list all the same (the servers are in it), and B at the card's root comes back to
        # it; B there closes Files
        n=$(wc -l < "$slog")
        run_sv "homeid files; press a; shot sv-one-root; press a; shot sv-one-card; press b; shot sv-one-back; press b"
        tail -n +$((n + 1)) "$slog" | grep '^banana-ui: press b' | head -n 1 | grep -q 'settings result' &&
            tail -n +$((n + 1)) "$slog" | grep '^banana-ui: press b' | sed -n 2p | grep -q 'settings closed' ||
            { echo "FAIL $size: servers: with one card, B at its root didn't come back to Files' list"; fail=1; }
        # Files' list: This card, Locked, Test NAS (Add a server and Download options are START's). RIGHT on Test NAS twice
        # (a page down: it stays on the last row, and logs in to nothing), then A: its
        # /Games (gba, nds); in nds Alpha Quest.nds and Beta Racer.zip marked, X, Download: the folder by type (roms/nds),
        # Unpack archives (No: the DS plays zips) turned to Yes; START. B on the job's page comes back to nds, B up to
        # /Games, / and Files' list
        run_sv "homeid files; press a; shot sv-root; press down; press down; press right; press right; press a; wait 1; shot sv-browse; \
            press down; press a; wait 1; press y; press down; press y; press x; shot sv-actions; press a; press down; press right; shot sv-target; \
            press start; wait 1; wait 300; shot sv-status; fetchdone; shot sv-done; press b; wait 1; press b; wait 1; press b; wait 1; press b; shot sv-root-done"
        [ "$(grep -c 'servers: connected to Test NAS' "$slog")" = 1 ] || { echo "FAIL $size: servers: RIGHT on a server logged in"; fail=1; }
        scheck "servers: connected to Test NAS (DIR), home /"
        scheck "servers: /Games/nds: 2 entries"
        scheck "2 files from Test NAS into $SV/roms/nds$"
        scheck "notice: Downloaded: 2 files from Test NAS"
        scheck "servers: /: 1 entries"
        cmp -s "$NAS/Games/nds/Alpha Quest.nds" "$SV/roms/nds/Alpha Quest.nds" || { echo "FAIL $size: servers: Alpha Quest.nds wasn't downloaded"; fail=1; }
        [ -f "$SV/roms/nds/Beta Racer.nds" ] && cmp -s "$NAS/Games/nds/Beta Racer.zip" "$SV/roms/nds/Beta Racer.zip" ||
            { echo "FAIL $size: servers: Beta Racer.zip wasn't downloaded and unpacked, the zip kept"; fail=1; }
        printf 'target = /Games/nds\tdata:roms/nds\n' | grep -qxFf - "$SV/data/nas.conf" || { echo "FAIL $size: servers: the folder wasn't remembered"; fail=1; }
        # Files' list: Last download, This card, Locked, Test NAS... /Games/gba's Echo.gba, Download: the folder roms/gba;
        # A on it: Files on roms/gba, X makes Hacks (opened at once, empty), A chooses it; START. Then the same again: the folder
        # is Hacks (last time), and B from it up to the cards and once more gives the choice up
        run_sv "homeid files; press a; press down; press down; press down; press a; wait 1; press a; wait 1; press x; press a; press a; shot sv-pick; \
            press x; type Hacks; press start; shot sv-pick-new; press a; shot sv-picked; press start; wait 1; wait 300; fetchdone; press b; wait 1; \
            press x; press a; press a; press b; press b; press b; press b; press b; shot sv-pick-cancelled"
        scheck "files: Made the folder Hacks."
        scheck "files: folder chosen: $SV/roms/gba/Hacks$"
        scheck "1 files from Test NAS into $SV/roms/gba/Hacks$"
        scheck "files: no folder chosen"
        [ -f "$SV/roms/gba/Hacks/Echo.gba" ] || { echo "FAIL $size: servers: Echo.gba isn't in the folder chosen"; fail=1; }
        printf 'target = /Games/gba\tdata:roms/gba/Hacks\n' | grep -qxFf - "$SV/data/nas.conf" || { echo "FAIL $size: servers: the folder chosen wasn't remembered"; fail=1; }
        # the second card in (Files' list: Last download, This card, Second SD card, Locked, Test NAS...): Echo.gba again,
        # its folder Hacks as last time, chosen again in Files by A on its file (Echo.gba: A takes the folder shown, as Y),
        # and the Card row turned to the second card: the same folder there (made by the
        # download). The page's job done, START closes Files before the runner's word comes: its banner over the menu
        SV_SD2=$OUT/svsd2-$size; rm -rf "$SV_SD2"; mkdir -p "$SV_SD2"
        n=$(wc -l < "$slog")
        run_sv "homeid files; press a; press down; press down; press down; press down; press a; wait 1; press a; wait 1; press x; press a; \
            press a; press a; press down; press right; shot sv-card; press start; wait 1; wait 300; press start; shot sv-closed; fetchdone; shot sv-banner; wait 600; followart"
        scheck "1 files from Test NAS into $SV_SD2/roms/gba/Hacks$"
        tail -n +$((n + 1)) "$slog" | grep -q "files: folder chosen: $SV/roms/gba/Hacks$" ||
            { echo "FAIL $size: servers: A on a file didn't choose the folder shown"; fail=1; }
        [ -f "$SV_SD2/roms/gba/Hacks/Echo.gba" ] || { echo "FAIL $size: servers: Echo.gba isn't on the second card"; fail=1; }
        tail -n +$((n + 1)) "$slog" | grep -A 3 'press start: settings closed' | grep -q 'notice: Downloaded: Echo.gba' ||
            { echo "FAIL $size: servers: no banner for a job done with Files closed"; fail=1; }
        cmp -s "$OUT/$size-sv-closed-top.png" "$OUT/$size-sv-banner-top.png" && { echo "FAIL $size: servers: the banner isn't drawn over the menu"; fail=1; }
        # a game downloaded: box art for it fetched by itself (covers and logos for games added later)
        tail -n +$((n + 1)) "$slog" | grep -q "box art: fetching for the new games" ||
            { echo "FAIL $size: servers: no box art fetched after a download"; fail=1; }
        # and the fetch started by itself is followed with Settings closed: its done line (the stub's), read once the
        # 500 ms between looks has passed (the wait), and the library read again - an empty scrape line after the start
        # left it unfollowed and the covers missing (#289)
        tail -n +$((n + 1)) "$slog" | grep -q "box art: done, the library again" ||
            { echo "FAIL $size: servers: the box art fetched by itself wasn't followed"; fail=1; }
        printf 'target = /Games/gba\tsd2:roms/gba/Hacks\n' | grep -qxFf - "$SV/data/nas.conf" || { echo "FAIL $size: servers: the second card's folder wasn't remembered"; fail=1; }
        SV_SD2=""
        # Alpha Quest.nds copied (X, Copy) on the server; up and out to This card: Paste here in its banana folder (here
        # data) refused; on roms, X, New folder Downloads; in it, X, Paste here: the Download page on it, START
        run_sv "homeid files; press a; press down; press down; press down; press a; wait 1; press down; press a; wait 1; press a; press down; press a; \
            shot sv-copied; press b; wait 1; press b; wait 1; press b; wait 1; press up; press up; press a; press a; press x; press a; shot sv-banana; \
            press b; press down; press x; press down; press down; press a; type Downloads; press start; press a; press x; shot sv-paste; press a; \
            shot sv-paste-target; press start; wait 1; wait 300; fetchdone"
        scheck "servers: copy 1 from Test NAS /Games/nds"
        scheck "files: paste refused: Not into banana/"
        scheck "files: download 1 from Test NAS into $SV/Downloads$"
        cmp -s "$NAS/Games/nds/Alpha Quest.nds" "$SV/Downloads/Alpha Quest.nds" || { echo "FAIL $size: servers: the paste didn't download into Downloads"; fail=1; }
        ls "$SV/data" | grep -q 'Alpha' && { echo "FAIL $size: servers: something went into banana/"; fail=1; }
        # This card's root (data, Downloads, roms, Delta.zip): Delta.zip, X, Unpack...: the folder it is in, Delete the
        # archive after (Options' Ask) to Yes, START: its one folder unwrapped; B back to the card's folder, without it
        run_sv "homeid files; press a; press down; press a; press down; press down; press down; press x; press down; press down; press down; press down; \
            shot sv-unpack-action; press a; shot sv-unpack; press down; press right; press start; wait 1; wait 300; fetchdone; shot sv-unpacked; press b; shot sv-unpack-back"
        scheck "1 archive unpacked into $SV$"
        scheck "notice: Unpacked Delta.zip"
        [ "$(cat "$SV/Delta.gba" 2>/dev/null | wc -c)" = 30000 ] || { echo "FAIL $size: servers: Delta.zip wasn't unpacked on the card"; fail=1; }
        [ -e "$SV/Delta.zip" ] && { echo "FAIL $size: servers: Delta.zip wasn't deleted, as asked"; fail=1; }
        # two archives marked among other files (Packs: Notes.txt, One.zip, Two.zip): Unpack... takes the archives, one job
        mkdir -p "$SV/Packs"; echo notes > "$SV/Packs/Notes.txt"
        python3 - "$SV/Packs" <<'PY'
import sys, zipfile
for n in ('One', 'Two'):
    with zipfile.ZipFile(sys.argv[1] + '/' + n + '.zip', 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr(n + '.gba', n[0].encode() * 1000)
PY
        run_sv "homeid files; press a; press down; press a; press down; press down; press a; press down; press y; press down; press y; press x; \
            shot sv-multi-actions; press down; press down; press down; press a; shot sv-multi; press start; wait 1; wait 300; fetchdone; press b; shot sv-multi-back"
        scheck "files: actions for 2 items: Copy, Move, Delete, Unpack..., New folder, Mark all"
        scheck "2 archives unpacked into $SV/Packs$"
        scheck "notice: Unpacked 2 archives"
        [ "$(cat "$SV/Packs/One.gba" "$SV/Packs/Two.gba" 2>/dev/null | wc -c)" = 2000 ] || { echo "FAIL $size: servers: the two archives weren't unpacked"; fail=1; }
        # an archive with a password (7zz's): Unpack... looks into it, the keyboard asks; a wrong one asks again; the right
        # one unpacks it. Neither is in the log
        if command -v 7zz >/dev/null; then
            cp "$HERE/tests/archives/encrypted.7z" "$SV/Packs/"
            run_sv "homeid files; press a; press down; press a; press down; press down; press a; press x; press down; press down; press down; press down; \
                press a; press start; wait 1; shot sv-arcpw; type wrong; press start; wait 1; shot sv-arcpw-wrong; type Secret123; press start; wait 1; \
                wait 300; fetchdone; shot sv-arcpw-done"
            scheck "servers: inspect: password: "
            scheck "servers: inspect: wrong_password: "
            scheck "1 archive unpacked into $SV/Packs$"
            [ "$(cat "$SV/Packs/game.nds" 2>/dev/null | wc -c)" = 32768 ] || { echo "FAIL $size: servers: the archive with a password wasn't unpacked"; fail=1; }
            grep -q 'Secret123\|wrong$' "$slog" && { echo "FAIL $size: servers: a password is in the log"; fail=1; }
            ls "$SRUN"/*.apw >/dev/null 2>&1 && { echo "FAIL $size: servers: the archive's password file stayed in /run"; fail=1; }
            for s in sv-arcpw sv-arcpw-wrong sv-arcpw-done; do for p in top bot; do [ -s "$OUT/$size-$s-$p.png" ] || { echo "FAIL $size: no $s"; fail=1; }; done; done
        else
            echo "SKIP $size: servers: an archive with a password (no 7zz)"
        fi
        # START on Files' list: its settings (Add a server, Download options). Download options: Unpack after a download to
        # Always; B back to the settings, on Download options; Add a server: SFTP, its address typed (qwe), START saves it;
        # Locked: its password typed (qwe)
        run_sv "homeid files; press a; press start; shot sv-settings; press down; press a; press right; shot sv-options; press b; press up; press a; \
            press down; press right; press down; press a; type qwe; press start; shot sv-edit; press start; wait 1; shot sv-saved"
        grep -q '^files_unpack = always$' "$SV/data/settings.conf" || { echo "FAIL $size: servers: Download options didn't keep Unpack after a download"; fail=1; }
        grep -q '^host = qwe$' "$SV/data/nas.conf" && grep -q '^protocol = sftp$' "$SV/data/nas.conf" ||
            { echo "FAIL $size: servers: the server added isn't in nas.conf"; fail=1; }
        scheck "servers: server .* saved"
        run_sv "homeid files; press a; press down; press down; press a; shot sv-password; type qwe; press start; wait 1; shot sv-locked"
        scheck "servers: connected to Locked (DIR), home /"
        # the lid shut in a server's folder: Wi-Fi unloaded, back only a while after the lid opens. In nds the connection
        # is gone (the 3rd listing) and connecting again fails (the 2nd connection): SELECT reads the folder in vain, then
        # B connects again by itself and goes up to /Games. And with B first: Files' list, not nds for good
        export BANANA_FETCH_TEST_DROPLIST=3 BANANA_FETCH_TEST_OFFLINE=2
        n=$(wc -l < "$slog")
        run_sv "homeid files; press a; press down; press down; press down; press down; press a; wait 1; press down; press a; wait 1; \
            press select; wait 1; press b; wait 1; shot sv-reconnected"
        tail -n +$((n + 1)) "$slog" | grep -A 4 "servers: list: network: " | grep -q "servers: /Games: 2 entries" ||
            { echo "FAIL $size: servers: the folder didn't come back after connecting again failed"; fail=1; }
        n=$(wc -l < "$slog")
        run_sv "homeid files; press a; press down; press down; press down; press down; press a; wait 1; press down; press a; wait 1; \
            press b; wait 1; shot sv-unreachable; press b"
        tail -n +$((n + 1)) "$slog" | grep -A 2 "servers: list: network: " | grep -q "press b: settings closed" ||
            { echo "FAIL $size: servers: B didn't get out of the folder of a server that can't be reached"; fail=1; }
        unset BANANA_FETCH_TEST_DROPLIST BANANA_FETCH_TEST_OFFLINE
        # a job's runner at work beside the menu (started here, a piece every 100 ms, the connection cut at 1 MB): its row
        # first in Files' list; the job's page while it downloads (its two bars) and while it waits to try again; X Stop
        # tapped twice stops it, its part and its job kept (the part shown as downloading, nothing to do with it); then Y
        # Cancel tapped twice deletes both. ("sleep": real time, for the runner)
        head -c 3000000 /dev/urandom > "$NAS/Games/nds/Gamma Big.nds"
        JOB=$SV/data/downloads/20990101-000000-1.job
        printf 'title = Gamma Big.nds\nserver = testnas\nunpack = no\ntemp_root = %s\nget\t3000000\t/Games/nds/Gamma Big.nds\t%s\n' "$SV" "$SV/roms/nds/Gamma Big.nds" > "$JOB"
        BANANA_DATA="$SV/data" BANANA_RUN="$SRUN" BANANA_FETCH_TEST=1 BANANA_FETCH_TEST_DELAY=100 BANANA_FETCH_TEST_CUT=1000000 "$HERE/banana-fetch" run 2>> "$slog" & rp=$!
        upto() { i=0; until grep -q "^$1 " "$SRUN/fetch/status" 2>/dev/null || [ $i -ge 100 ]; do sleep 0.1; i=$((i + 1)); done; }
        upto get
        run_sv "homeid files; press a; shot sv-job-row; press a; shot sv-progress"
        upto retry
        run_sv "homeid files; press a; press a; shot sv-retry; touch 1 180 442; shot sv-stop; touch 1 180 442; sleep 1500; wait 600; shot sv-stopped"
        wait $rp || true
        grep -q '^stopped' "$SRUN/fetch/status" && [ -f "$JOB" ] && [ -s "$SV/roms/nds/Gamma Big.nds.part" ] ||
            { echo "FAIL $size: servers: X Stop (tapped) didn't stop the download, its part and job kept: $(cat "$SRUN/fetch/status")"; fail=1; }
        # (This card: data, Downloads, Packs, roms; roms: gb, gba, nds; nds: media, Alpha Quest.nds, Banana Kart DS.nds,
        # Beta Racer.nds, Beta Racer.zip, Gamma Big.nds.part)
        run_sv "homeid files; press a; press down; press a; press down; press down; press down; press a; press down; press down; press a; \
            press down; press down; press down; press down; press down; shot sv-part; press x"
        scheck "files: actions for This card/roms/nds: New folder, Mark all"
        run_sv "homeid files; press a; press a; touch 1 180 442; shot sv-cancel; touch 1 180 442; wait 1; shot sv-cancelled"
        scheck "servers: $JOB cancelled"
        [ ! -e "$JOB" ] && [ ! -e "$SV/roms/nds/Gamma Big.nds.part" ] || { echo "FAIL $size: servers: Y Cancel (tapped) left the job or its part"; fail=1; }
        cmp -s "$OUT/$size-sv-progress-top.png" "$OUT/$size-sv-retry-top.png" && { echo "FAIL $size: servers: the retry's countdown looks like the progress"; fail=1; }
        # a server's folder of long names scrolled through (DOWN, then a frame, as the device draws it), on a card of its
        # own: the settings' texture cache keeps to its budget, and banana-ui's memory with it
        NAMES=$OUT/names-$size; rm -rf "$NAMES"; mkdir -p "$NAMES/nas" "$NAMES/data" "$NAMES/run" "$NAMES/roms"
        i=1; while [ $i -le 200 ]; do : > "$NAMES/nas/$i - Mystery Dungeon - Explorers of the Long Name, Special Edition (Europe) (En,Fr,De,Es,It) (Rev 1).nds"; i=$((i + 1)); done
        printf '[names]\nname = Names\nprotocol = dir\nhost = %s\nguest = yes\n' "$NAMES/nas" > "$NAMES/data/nas.conf"
        S=""; i=1; while [ $i -lt 200 ]; do S="$S press down; frame;"; i=$((i + 1)); done
        n=$(wc -l < "$slog")
        BANANA_FETCH="$HERE/banana-fetch" BANANA_FETCH_TEST=1 BANANA_RUN="$NAMES/run" "$HERE/banana-ui" --headless "$OUT/$size-" --size $size \
            --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$SV/roms" --data "$NAMES/data" \
            --script "homeid files; press a; press down; press a; wait 1; frame; mem; $S mem; shot sv-names" 2>> "$slog" ||
            { echo "FAIL $size: banana-ui (a server's folder of long names) exited $?"; fail=1; }
        scheck "servers: /: 200 entries"
        m0=$(tail -n +$((n + 1)) "$slog" | grep 'mem: RSS' | head -n 1); m1=$(tail -n +$((n + 1)) "$slog" | grep 'mem: RSS' | tail -n 1)
        if [ -z "$m0" ] || [ "$m0" = "$m1" ]; then echo "FAIL $size: servers: no mem lines from the folder of long names"; fail=1
        else
            kb() { echo "$1" | sed 's/.*RSS[^0-9]*\([0-9]*\) kB.*/\1/'; }
            grown=$(( ($(kb "$m1") - $(kb "$m0")) / 1024 ))
            [ $grown -lt 64 ] || { echo "FAIL $size: servers: 200 long names scrolled through took $grown MB more"; fail=1; }
            echo "$m1" | awk '{ sub(/.*settings cache /, ""); exit !($3 <= $7) }' ||
                { echo "FAIL $size: servers: the settings' texture cache went past its budget: ${m1##*settings cache }"; fail=1; }
        fi
        for s in sv-one-root sv-one-card sv-one-back sv-card sv-closed sv-banner sv-multi-actions sv-multi sv-multi-back sv-root sv-browse sv-actions sv-target sv-status sv-done sv-root-done sv-pick sv-pick-new sv-picked sv-pick-cancelled sv-copied \
            sv-banana sv-paste sv-paste-target sv-unpack-action sv-unpack sv-unpacked sv-unpack-back sv-settings sv-options sv-edit sv-saved sv-password \
            sv-locked sv-reconnected sv-unreachable sv-job-row sv-progress sv-retry sv-stop sv-stopped sv-part sv-cancel sv-cancelled sv-names; do
            for p in top bot; do
                f=$OUT/$size-$s-$p.png
                [ -s "$f" ] || { echo "FAIL $size: no $f"; fail=1; continue; }
                [ "$(convert "$f" -format '%[fx:standard_deviation>0.01]' info:)" = 1 ] || { echo "FAIL $size: $f is blank"; fail=1; }
            done
        done
    else
        echo "SKIP $size: Files' servers (no ui/banana-fetch: make -C ui banana-fetch, with libcurl, libssh2 and OpenSSL's dev packages)"
    fi
    # Bshare's pages (settings_bshare.cpp) against a stand-in helper (its arguments noted, a send's state written): a
    # device's request accepted into a folder chosen on the card (Location), a game in roms/gb (the first folder) sent
    # to a device seen, Options' Receive when closed turned to Ask
    blog=$OUT/$size-bshare.log; BRUN=$OUT/bsrun
    rm -rf "$BRUN"; mkdir -p "$BRUN"; : > "$blog"; sed -i '/^bshare_/d' "$FX/data/settings.conf"
    printf '#!/bin/sh\necho "$@" >> "%s/args"\n[ "$1" = send ] && printf "sending\\tMy Mac\\t1\\t2\\t500\\t1000\\n" > "%s/bshare-send"\nexit 0\n' "$BRUN" "$BRUN" > "$BRUN/helper"
    chmod +x "$BRUN/helper"
    printf 'id\tabc123\nfrom\tPixel 8\nmodel\tPixel\nfiles\t3\nbytes\t12400000\nfirst\tPokemon Emerald.gba\n' > "$BRUN/bshare-request"
    printf 'mac-fp\t10.0.0.5\t53317\thttps\tMy Mac\tMacBook\tdesktop\t1\nph-fp\t10.0.0.6\t53317\thttps\tPixel 8\tPixel\tmobile\t1\n' > "$BRUN/bshare-peers"
    run_bs() { BANANA_BSHARE="$BRUN/helper" BSHARE_RUN="$BRUN" "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" --script "$1" 2>> "$blog" ||
        { echo "FAIL $size: banana-ui (bshare) exited $?"; fail=1; }; }
    # a request there as the app opens: its Receive page at Accept; Location: the card itself, chosen; then Accept
    run_bs "homeid bshare; shot bs-tile; press a; wait 1; shot bs-request; press down; press down; press a; shot bs-location; press a; shot bs-card; \
        press a; shot bs-located; press up; press up; press a; wait 1; shot bs-accepted"
    grep -q "press a: banana:bshare open" "$blog" || { echo "FAIL $size: bshare: the tile didn't open its page"; fail=1; }
    grep -q "^accept abc123 $FX$" "$BRUN/bshare-answer" 2>/dev/null || { echo "FAIL $size: bshare: no accept into the card ($(cat "$BRUN/bshare-answer" 2>/dev/null))"; fail=1; }
    rm -f "$BRUN/bshare-request"
    # Send: Device (My Mac), Files (roms/gb's game, A picks it), START done, START sends; then Options' Receive when
    # closed to Ask
    run_bs "homeid bshare; press a; wait 1; shot bs-home; press down; press a; shot bs-send; press a; shot bs-devices; press a; \
        press down; press a; press a; press down; press a; press a; press a; shot bs-files; press start; shot bs-send-ready; press start; wait 1; \
        shot bs-status; press b; press b; press down; press a; press right; shot bs-options; press down; press a; shot bs-options-pin"
    for i in $(seq 30); do grep -q "^send " "$BRUN/args" && break; sleep 0.1; done    # (the helper started on its own)
    grep -q "^send mac-fp $FX/roms/gb/Pocket Peel.gb$" "$BRUN/args" || { echo "FAIL $size: bshare: no send to My Mac: $(cat "$BRUN/args")"; fail=1; }
    grep -q '^bshare_receive = ask$' "$FX/data/settings.conf" || { echo "FAIL $size: bshare: Options' Receive when closed didn't turn to Ask"; fail=1; }
    grep -q '^bshare_require_pin = on$' "$FX/data/settings.conf" && grep -Eq '^bshare_pin = [0-9]{4}$' "$FX/data/settings.conf" ||
        { echo "FAIL $size: bshare: Options' Require PIN didn't turn on with a PIN: $(grep '^bshare_' "$FX/data/settings.conf")"; fail=1; }
    grep -q "^serve$" "$BRUN/args" || { echo "FAIL $size: bshare: the helper wasn't started to serve"; fail=1; }
    sed -i '/^bshare_/d' "$FX/data/settings.conf"
    # a device that asks for a PIN (LocalSend's Require PIN): the helper says "pin", the keyboard comes up on its own,
    # the PIN typed and START: the same file sent again with it
    : > "$BRUN/args"; rm -f "$BRUN/bshare-send"
    printf '#!/bin/sh\necho "$@" >> "%s/args"\nif [ "$1" = send ] && [ "$2" = --pin ]; then printf "done\\tMy Mac\\t1\\t1\\t1000\\t1000\\n" > "%s/bshare-send"; elif [ "$1" = send ]; then printf "pin\\tMy Mac\\t0\\t1\\t0\\t1000\\n" > "%s/bshare-send"; fi\nexit 0\n' "$BRUN" "$BRUN" "$BRUN" > "$BRUN/helper"
    run_bs "homeid bshare; press a; wait 1; shot bs-pin-home; press down; press a; shot bs-pin-send; press a; shot bs-pin-devices; press a; \
        press down; press a; press a; press down; press a; press a; press a; shot bs-pin-files; press start; shot bs-pin-ready; press start; wait 1; \
        shot bs-pin-status; sleep 800; shot bs-pin; type 4242; press start; sleep 800; shot bs-pin-sent"
    for i in $(seq 30); do grep -q "^send --pin" "$BRUN/args" && break; sleep 0.1; done
    grep -q "^send mac-fp $FX/roms/gb/Pocket Peel.gb$" "$BRUN/args" && grep -q "^send --pin 4242 mac-fp $FX/roms/gb/Pocket Peel.gb$" "$BRUN/args" ||
        { echo "FAIL $size: bshare: the PIN wasn't asked for and sent: $(cat "$BRUN/args")"; fail=1; }
    sed -i '/^bshare_/d' "$FX/data/settings.conf"
    # settings.conf values not in their lists are put back to the defaults at start (the lists of allowed values were
    # read on past their ends: "accent = on" or "nds_emulator = off" could pass, the next list's values, or the menu crash)
    vlog=$OUT/$size-values.log
    sed -i '/^accent = /d; /^nds_emulator = /d' "$FX/data/settings.conf"
    printf 'accent = on\nnds_emulator = off\n' >> "$FX/data/settings.conf"
    "$HERE/banana-ui" --headless "$OUT/$size-values-" --size $size --assets "$HERE/assets/rnds" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" --script "home nds" 2> "$vlog" ||
        { echo "FAIL $size: banana-ui (invalid settings) exited $?"; fail=1; }
    grep -q '^accent = yellow$' "$FX/data/settings.conf" || { echo "FAIL $size: an invalid accent kept: $(grep '^accent' "$FX/data/settings.conf")"; fail=1; }
    grep -q '^nds_emulator = superdrastic$' "$FX/data/settings.conf" || { echo "FAIL $size: an invalid DS emulator kept: $(grep '^nds_emulator' "$FX/data/settings.conf")"; fail=1; }
    grep 'bench:' "$log" | sed "s/^banana-ui: /$size /"
    # the game panel with an emulator's RetroAchievements block (the universal companion's tier 0: rich presence and the
    # achievements closest to done, from BananaFront's rcheevos through the shared memory)
    printf 'state 3\ngame 0\nrp Lv 23 Charmeleon, Viridian Forest, 3 badges\nnear 101 68 34/50 Collect 50 coins in World 1\nnear 102 40 2/5 Beat every boss without a hit\n' > "$OUT/ra1.txt"
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "home nds; gamepanel 1 /nonexistent.gba; rablock $OUT/ra1.txt; gshot ra-block" 2> "$OUT/$size-rablock.log" ||
        { echo "FAIL $size: banana-ui (RA block) exited $?"; fail=1; }
    # the game panel's save states (tier 0): a tap on the achievements box opens them, a slot tapped twice loads it
    SD=$OUT/states-$size; mkdir -p "$SD"; echo x > "$SD/test.state"; echo y > "$SD/test.state3"
    convert -size 240x160 xc:'#3a8a4a' "$SD/test.state3.png" 2>/dev/null
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "home nds; gstates $SD; gamepanel 1 /x.gba; gtouch 300 150; gtouch 400 150; gshot states-sel; gtouch 400 150" 2> "$OUT/$size-states.log" ||
        { echo "FAIL $size: banana-ui (save states) exited $?"; fail=1; }
    grep -q "gtouch 400 150: action 6" "$OUT/$size-states.log" || { echo "FAIL $size: slot 3 tapped twice didn't load it"; fail=1; }
    grep -q "rablock .*: state 3 rp 'Lv 23 Charmeleon, Viridian Forest, 3 badges' near 2" "$OUT/$size-rablock.log" || { echo "FAIL $size: the RA block wasn't read"; fail=1; }
    [ "$(convert "$OUT/$size-ra-block-bot.png" -format '%[fx:standard_deviation>0.01]' info: 2>/dev/null)" = 1 ] || { echo "FAIL $size: the RA block panel is blank"; fail=1; }
done
# the Achievements page and the game panel's list against made-up RetroAchievements replies, at both sizes
OUT="$OUT" sh "$HERE/tests/achievements.sh" || fail=1
# updates over the air (#69): the update script against a stand-in for GitHub, and the Update page
OUT="$OUT" "$HERE/tests/ota.sh" || fail=1
OUT="$OUT" bash "$HERE/tests/update-apply.sh" || fail=1
OUT="$OUT" bash "$HERE/tests/boot-guard.sh" || fail=1
# home server sync (banana-sync) against a stand-in RomM and, when its source is here, the real Romhost
OUT="$OUT" "$HERE/tests/sync.sh" || fail=1
# the flight recorder's part in banana-ui: with /run/banana/recording there, its events go to the recorder's socket
# (a stand-in for bananad here): Settings opened, a group, a setting changed (old -> new), closed, a library
# (closed with START, from wherever the presses before it got to: two presses of B no longer leave Settings from
# there, and this check, which only root's runs get to, had failed since without anyone seeing it)
if [ -w /run ] || [ -w /run/banana ]; then
    mkdir -p /run/banana; rm -f /run/banana/recorder.sock; : > /run/banana/recording
    python3 -I - "$OUT/recorder.txt" <<'PY' &
import socket, sys, time
s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM); s.bind('/run/banana/recorder.sock'); s.settimeout(0.5)
out, end = open(sys.argv[1], 'w'), time.time() + 20
while time.time() < end:
    try: out.write(s.recv(400).decode() + '\n'); out.flush()
    except socket.timeout: pass
PY
    L=$!; sleep 0.5
    "$HERE/banana-ui" --headless "$OUT/rec-" --size 640x480 --assets "$HERE/assets/rnds" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" \
        --script "home nds; press start; press r; press a; press right; press left; press start; press a; wait 300" 2> "$OUT/rec.log" ||
        { echo "FAIL: banana-ui (recorder) exited $?"; fail=1; }
    sleep 0.5; kill $L 2>/dev/null; rm -f /run/banana/recording /run/banana/recorder.sock
    R=$OUT/recorder.txt
    # (the Developer options page and Settings' own events are not in this port: the menu's screens, a game, Settings closed)
    for want in "settings	closed" "menu	library: "; do
        grep -qF "$want" "$R" || { echo "FAIL: the recorder: no '$want' ($(tr '\n' '|' < "$R"))"; fail=1; }
    done
fi
# search: a word with a genre's spelling of its own ("rpg": role playing) finds the genre and a game with the word in its name
SX=$OUT/search-fx; "$HERE/tests/fixture.sh" "$SX" >/dev/null
cp "$SX/roms/snes/Super Smoothie World.sfc" "$SX/roms/snes/Super Mario RPG (USA).sfc"
printf '<gameList><game><path>./Super Smoothie World.sfc</path><name>Super Smoothie World</name><genre>Role Playing Game</genre></game></gameList>\n' > "$SX/roms/snes/gamelist.xml"
for qn in "rpg:2" "mario rpg:1" "smoothie rpg:1" "shmup:0" "nosuchgame rpg:0"; do
    q=${qn%:*}
    "$HERE/banana-ui" --headless "$OUT/search-" --size 640x480 --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$SX/roms" --data "$SX/data" --script "home nds; search $q; press start" 2> "$OUT/search.log" || { echo "FAIL: banana-ui (search $q) exited $?"; fail=1; }
    grep -q "search \"$q\": shelf 0, ${qn##*:} games" "$OUT/search.log" || { echo "FAIL: search \"$q\" (wanted ${qn##*:}): $(grep 'search "' "$OUT/search.log")"; fail=1; }
done
# ...and a Chinese name by the first letters of its pinyin (#212): "sed" is 塞尔达 (Sai Er Da), the name's Latin part as
# it is, a letter that isn't the next character's finds nothing; and the table is the one its tool writes
python3 -I "$HERE/../tools/pinyin-initials.py" --check || { echo "FAIL: ui/src/pinyin_initials.h is out of step with tools/pinyin-initials.py"; fail=1; }
cp "$SX/roms/snes/Super Smoothie World.sfc" "$SX/roms/snes/塞尔达传说 时之笛 DX.sfc"
for qn in "sed:1" "sedcs:1" "szd dx:1" "sedx:0" "rpg:2"; do
    q=${qn%:*}
    "$HERE/banana-ui" --headless "$OUT/search-" --size 640x480 --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
        --roms "$SX/roms" --data "$SX/data" --script "home 0; search $q; press start" 2> "$OUT/search.log" || { echo "FAIL: banana-ui (search $q) exited $?"; fail=1; }
    grep -q "search \"$q\": shelf 0, ${qn##*:} games" "$OUT/search.log" || { echo "FAIL: search \"$q\" by pinyin (wanted ${qn##*:}): $(grep 'search "' "$OUT/search.log")"; fail=1; }
done
# a DS game's icon, cached per file: two games of one name in two folders each show their own, and a ROM replaced
# under its name gets its own again
IX=$OUT/icons-fx; "$HERE/tests/fixture.sh" "$IX" >/dev/null
mkdir -p "$IX/roms/nds/A" "$IX/roms/nds/B"
python3 -I -c 'import sys, zipfile; z = zipfile.ZipFile(sys.argv[1]); open(sys.argv[2], "wb").write(z.read([n for n in z.namelist() if n.endswith(".nds")][0]))' \
    "$IX/roms/nds/Yellow Planet [!].zip" "$IX/roms/nds/B/Game.nds"
mv "$IX/roms/nds/Peel Quest.nds" "$IX/roms/nds/A/Game.nds"
irun() { "$HERE/banana-ui" --headless "$OUT/icons-" --size 640x480 --assets "$HERE/assets/rnds" --systems "$HERE/../system/rootfs/etc/banana/systems.conf" \
    --roms "$IX/roms" --data "$IX/data" --script "$1" 2>> "$OUT/icons.log" || { echo "FAIL: banana-ui (icons) exited $?"; fail=1; }; }
irun "homeid nds; press a; wait 2400; shot a; press right; wait 2400; shot b; press right; wait 2400; shot c; press right; wait 2400; shot d"
icn() { find "$IX/data/cache/icons" -name "Game.nds*" $1 | wc -l; }
[ "$(icn)" = 2 ] && [ "$(icn -empty)" = 1 ] || { echo "FAIL: icons: A/Game.nds and B/Game.nds share a cached icon: $(ls -s "$IX/data/cache/icons" | tr '\n' ' ')"; fail=1; }
cp "$IX/roms/nds/B/Game.nds" "$IX/roms/nds/A/Game.nds"; touch -d '2001-01-01' "$IX/roms/nds/A/Game.nds"
irun "homeid nds; press a; wait 2400; shot a; press right; wait 2400; shot b; press right; wait 2400; shot c; press right; wait 2400; shot d"
[ "$(icn '! -empty')" = 2 ] || { echo "FAIL: icons: a ROM replaced under its name kept the old one's (no) icon: $(ls -s "$IX/data/cache/icons" | tr '\n' ' ')"; fail=1; }
# a layout theme's absurd numbers (a text's size and spacing, its lines, a shadow's blur, a list's count) draw
# nothing much, and never take the menu down (a 1e6 px text asked for terabytes)
BT2=$OUT/bad-theme.json
sed -e 's/"text": "{sys.played}", "font": "inter-bold", "size": 20/"text": "{sys.played}", "font": "inter-bold", "size": 1e6/' \
    -e 's/"text": "{upper(sys.maker)}", "size": 13, "spacing": 2/"text": "{upper(sys.maker)}", "size": "=1e308", "spacing": 1e6, "maxLines": 1e300, "wrap": true/' \
    -e 's/"blur": 14/"blur": 1e300/' -e 's/"fit": "pixelContain", "x": 320, "y": 150, "w": 128, "h": 128/"fit": "pixelContain", "x": 320, "y": 150, "w": 1e6, "h": 1e6/' \
    -e 's/"text": "{clock}", "font": "inter-semibold", "size": 15/"text": "{clock}", "font": "inter-semibold", "size": -5/' "$HERE/../system/rootfs/usr/share/banana/themes/canvas.json" > "$BT2"
[ "$(grep -c '1e6\|1e300' "$BT2")" -ge 3 ] || { echo "FAIL: bad theme: the sed didn't apply"; fail=1; }
"$HERE/banana-ui" --headless "$OUT/badtheme-" --size 640x480 --assets "$HERE/assets/rnds" --banana "$HERE/assets/banana" \
    --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" --theme "$BT2" \
    --script "home nds; wait 300; shot home; press a; wait 300; shot lib; wait 1" 2> "$OUT/badtheme.log" ||
    { echo "FAIL: a theme's absurd numbers took the menu down (exit $?): $(grep -m1 -i 'terminate\|error' "$OUT/badtheme.log")"; fail=1; }
BT3=$OUT/bad-range.json
sed -e 's/"count": 12,/"count": 1e300, "loop": true,/' -e 's/"range": 64/"range": 1e9/' "$HERE/../system/rootfs/usr/share/banana/themes/swiss-poster.json" > "$BT3"
timeout 60 "$HERE/banana-ui" --headless "$OUT/badrange-" --size 640x480 --assets "$HERE/assets/rnds" --banana "$HERE/assets/banana" \
    --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" --theme "$BT3" \
    --script "home nds; wait 300; shot home; wait 1" 2> "$OUT/badrange.log" || { echo "FAIL: a theme's list of 1e300 items took the menu down (exit $?)"; fail=1; }
# what the player named is drawn as it is: a language whose lines match the fixture's game titles, file names, a
# network's and a Bluetooth device's names ("Peel %s", "Split %s", "Office", "Cafe Free", "Wireless Controller") must
# draw every one of these screens exactly as English does (the translator once made "Keep Calm" "Säilytä Calm")
VX=$OUT/verbatim; rm -rf "$VX"; mkdir -p "$VX/assets/lang" "$VX/assets/rnds"; ln -s "$HERE/assets/rnds/"* "$VX/assets/rnds/"	# (rnds/../lang: the test's)
printf '#: language = Test\n#: translated-by = nobody\nmenu\t\tPeel %%s\tZZ %%s\nmenu\t\tSplit %%s\tZZ %%s\nsettings\t\tPeel %%s\tZZ %%s\nsettings\t\tOffice\tZZ\nsettings\t\tCafe Free\tZZ\nsettings\t\tWireless Controller\tZZ\n' > "$VX/assets/lang/xx.tsv"
for l in en xx; do
    "$HERE/tests/fixture.sh" "$VX/fx-$l" >/dev/null
    printf 'language = %s\n' $l >> "$VX/fx-$l/data/settings.conf"
    vrun() { BANANA_WIFI="$HERE/tests/fake-wifi.sh" FAKE_WIFI_CONF="$VX/wifi-$l.conf" BANANA_BLUETOOTH="$HERE/tests/fake-bluetooth.sh" FAKE_BT="$VX/bt-$l" \
        "$HERE/banana-ui" --headless "$VX/$l-" --size 640x480 --assets "$VX/assets/rnds" --banana "$HERE/assets/banana" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$VX/fx-$l/roms" --data "$VX/fx-$l/data" "$@" 2>> "$VX/$l.log" ||
        { echo "FAIL: banana-ui (verbatim, $l) exited $?"; fail=1; }; }
    vrun --script "homeid nds; press a; wait 2400; press right; press right; wait 2400; shot lib; press right; wait 2400; shot lib2; press x; shot page"
    vrun --theme "$HERE/../system/rootfs/usr/share/banana/themes/canvas.json" --script "homeid nds; press a; wait 1000; press down; press down; wait 1000; shot llib"
    vrun --script "homeid files; press a; press a; press down; press a; press down; press down; press a; shot folder"
    vrun --script "home nds; press start; press r; press r; press r; press a; press down; press a; wait 2500; shot wifi"
    vrun --script "home nds; press start; press r; press r; press r; press a; press down; press down; press a; press right; wait 300; press down; press a; shot bt"
done
grep -q "language: Test (xx)" "$VX/xx.log" || { echo "FAIL: verbatim: the test language wasn't loaded"; fail=1; }
for s in lib lib2 page llib folder wifi bt; do
    for p in top bot; do
        d=$(compare -metric AE "$VX/en-$s-$p.png" "$VX/xx-$s-$p.png" null: 2>&1) || true; d=${d%% *}
        [ "$d" = 0 ] || { echo "FAIL: verbatim: $s-$p differs from English ($d px): a name went through the translator"; fail=1; }
    done
done
# the DS companion's overlay (nds/overlay.h, COMPANION-SPEC section 10) end to end: banana-ui paints the test page
# while a child plays BananaDS's part (the icon, a tap open, a drag, the page's Back to game), at both panel sizes;
# the pictures it took are left as <size>-ndsoverlay-{icon,open,drag}.png
for size in 640x480 1024x768; do
    "$HERE/banana-ui" --headless "$OUT/$size-" --size $size --assets "$HERE/assets/rnds" \
        --systems "$HERE/../system/rootfs/etc/banana/systems.conf" --roms "$FX/roms" --data "$FX/data" \
        --script "ndsoverlay" 2> "$OUT/$size-ndsoverlay.log" ||
        { echo "FAIL $size: the DS companion's overlay: $(grep -h 'FAIL\|ndsoverlay:' "$OUT/$size-ndsoverlay.log" | head -2)"; fail=1; }
done
# systems.conf's pick (main.cpp pickRun) and its integration with gbaRunFor (#322)
OUT="$OUT" FX="$FX" sh "$HERE/tests/pick-test.sh" || fail=1
# RomM's slotted saves, which the save sync is built on: the stand-in checked against what a real RomM 5.4.1 does
OUT="$OUT" "$HERE/tests/sync-slots.sh" || fail=1
OUT="$OUT" "$HERE/tests/romm-interop.sh" || fail=1
[ $fail = 0 ] && echo "banana-ui: all checks passed ($OUT)"
exit $fail
