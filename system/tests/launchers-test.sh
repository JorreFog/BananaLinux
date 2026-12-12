#!/bin/sh
# The DS launchers' file work against a made-up card, no emulator: run-drastic's per-game drastic.cfg lines (#117)
# and nds-buttons' DraStic controls (#151), taken from the launchers themselves (their functions, not a copy); nds-saves on
# a made-up data partition (BANANA_ROOT): an empty save never goes over a real one (#96), and a resume state is loaded
# only over the save the game was quit with.
#   sh system/tests/launchers-test.sh
cd "$(dirname "$0")/../.." || exit 1
R=$PWD L=$PWD/system/rootfs/usr/libexec/banana NSB=$PWD/system/rootfs/usr/libexec/banana-noswap
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
passed=0 failed=0
check() { if [ "$1" = "$2" ]; then passed=$((passed + 1)); echo "  ok: $3"; else failed=$((failed + 1)); echo "  FAIL: $3 (got '$1', want '$2')"; fi; }
# a sleep program for the stand-ins: this bash has a sleep builtin, which command -v names instead of a file
sleepbin() { local s; s=$(command -v sleep); case $s in /*) echo "$s";; *) for d in /usr/bin /bin; do [ -x "$d/sleep" ] && { echo "$d/sleep"; return; }; done;; esac; }
# fn <file> <name>...: those shell functions out of a launcher, defined here
fn() { f=$1; shift; for n; do eval "$(sed -n "/^$n() {/,/^}/p" "$f")"; done; }

echo "run-bananads: the dsi timing and Settings' DS CPU speed"
fn "$L/run-bananads" dsi_arm9
ARM9T=$(mktemp)
arm9() { (unset BANANADS_CORE_ARM9_MHZ; dsi_arm9 "$1"; echo "${BANANADS_CORE_ARM9_MHZ:-conf}"); }
check "$(arm9 /nonexistent)" "133" "no bananads.conf: the DSi's 133"
: > "$ARM9T"; check "$(arm9 "$ARM9T")" "133" "no line: 133"
echo "core.arm9_mhz = 67" > "$ARM9T"; check "$(arm9 "$ARM9T")" "133" "Settings' 67 under the game's dsi timing: 133"
echo "core.arm9_mhz = 133" > "$ARM9T"; check "$(arm9 "$ARM9T")" "conf" "Settings' 133: its own"
printf 'render.scale = 3\ncore.arm9_mhz = 1066\n' > "$ARM9T"; check "$(arm9 "$ARM9T")" "conf" "Settings' 1066 wins over dsi's 133"
fn "$L/run-bananads" own_arm9
own() { (export BANANADS_CORE_ARM9_MHZ=$1; own_arm9 "$2"; echo "$BANANADS_CORE_ARM9_MHZ"); }
check "$(own 133 1066)" "1066" "the game's own speed wins over its dsi timing's 133"
check "$(own 133 67)" "67" "... also when it is lower"
check "$(own 133 '')" "133" "no own speed: as it was"
rm -f "$ARM9T"

echo "run-drastic: a game's own 3D resolution (hires_3d) and Threaded 3D"
fn "$L/run-drastic" cfg_game cfg_back hires_of
check "$(hires_of 1) $(hires_of 2) $(hires_of 3) $(hires_of 4) [$(hires_of '')] [$(hires_of 5)]" "0 1 1 1 [] []" "1x is 0, 2x 3x 4x are 1, nothing else"
cd "$T" && mkdir config || exit 1
hires() { sed -n '/^hires_3d = /{s///p;q}' config/drastic.cfg; }
# run <hires_3d before> <game's res>: what run-drastic does around SuperDrastic; prints the line during the run, after, and whether it would exec
run() {
    printf 'threaded_3d = 0\nhires_3d = %s\n' "$1" > config/drastic.cfg
    CH=; cfg_game hires_3d "$(hires_of "$2")" && CH=1
    during=$(hires); marker=$( [ -f config/.hires_3d.settings ] && cat config/.hires_3d.settings)
    cfg_back hires_3d
    echo "${CH:-exec} during=$during marker=${marker:-none} after=$(hires) left=$(ls -A config | grep -c settings)"
}
check "$(run 0 '')" "exec during=0 marker=none after=0 left=0" "no line for the game: Settings' 0, exec"
check "$(run 1 1)" "1 during=0 marker=1 after=1 left=0" "1x over Settings' 2x: 0 for the run, 1 back"
check "$(run 0 1)" "exec during=0 marker=none after=0 left=0" "1x over Settings' 1x: no change, no marker"
check "$(run 0 2)" "1 during=1 marker=0 after=0 left=0" "2x over 1x: 1 for the run, 0 back"
check "$(run 0 4)" "1 during=1 marker=0 after=0 left=0" "4x is 2x (never hires_3d = 4)"
check "$(run 1 3)" "exec during=1 marker=none after=1 left=0" "3x over Settings' 2x: no change"
# both lines: Threaded 3D and the 3D resolution together, both back
printf 'threaded_3d = 1\nhires_3d = 0\n' > config/drastic.cfg
cfg_game threaded_3d 0; cfg_game hires_3d 1
check "$(tr '\n' ' ' < config/drastic.cfg)" "threaded_3d = 0 hires_3d = 1 " "both of the game's lines in for the run"
cfg_back threaded_3d; cfg_back hires_3d
check "$(tr '\n' ' ' < config/drastic.cfg)[$(ls -A config | grep -c settings)]" "threaded_3d = 1 hires_3d = 0 [0]" "both of Settings' back, no marker left"
# a power cut mid-run: the next start puts Settings' back from the marker; an empty one is dropped
printf 'threaded_3d = 0\nhires_3d = 0\n' > config/drastic.cfg; echo 1 > config/.hires_3d.settings
cfg_back hires_3d
check "$(hires) $(ls -A config | grep -c settings)" "1 0" "power cut: Settings' 1 back at the next start, marker gone"
: > config/.hires_3d.settings
cfg_back hires_3d
check "$(hires) $(ls -A config | grep -c settings)" "1 0" "an empty marker is dropped, the line left alone"
cfg_game hires_3d 4
check "$(hires) $(ls -A config | grep -c settings)" "1 0" "a value other than 0 or 1 never goes in"

echo "nds-buttons: DraStic's L2, R2, L3, R3 from Settings > Nintendo DS > Buttons (#151, replaces #113/#77's fixed move)"
IMG=$R/buildroot/board/rgds/drastic.cfg
keys() { grep -E "^controls_$1\[CONTROL_INDEX_(FAST_FORWARD|SAVE_STATE|LOAD_STATE|FAKE_MICROPHONE|MENU)\]" "${2:-config/drastic.cfg}" | sed 's/.*_INDEX_//; s/\] = /=/' | tr '\n' ' '; }
check "$(keys a "$IMG")" "MENU=65535 SAVE_STATE=1054 LOAD_STATE=1055 FAST_FORWARD=1031 FAKE_MICROPHONE=1035 " "the image's controls_a: F+R save, F+L load, R2 fast forward, L3 blow, L3 not the menu"
check "$(grep -c '^controls_a.* = 1036$' "$IMG")" "0" "nothing on R3 in the image's set a"
# a card from before (0.5.0.1: fast forward R3, save R2, load L2, the menu on L3) with the defaults: the image's set a
sed -e 's/^\(controls_a\[CONTROL_INDEX_SAVE_STATE\]\) = .*/\1 = 1031/' -e 's/^\(controls_a\[CONTROL_INDEX_LOAD_STATE\]\) = .*/\1 = 1030/' \
    -e 's/^\(controls_a\[CONTROL_INDEX_FAST_FORWARD\]\) = .*/\1 = 1036/' -e 's/^\(controls_a\[CONTROL_INDEX_MENU\]\) = .*/\1 = 1035/' "$IMG" > config/drastic.cfg
: > "$T/settings.conf"
sw=$(NDS_BUTTONS_SETTINGS=$T/settings.conf sh "$L/nds-buttons" drastic config/drastic.cfg)
check "$(keys a)" "$(keys a "$IMG")" "an old card's set a becomes the image's"
check "$sw" "6" "L2 swaps the screens (DSFLIP_SWAP_BUTTONS 6)"
cp config/drastic.cfg config/once; NDS_BUTTONS_SETTINGS=$T/settings.conf sh "$L/nds-buttons" drastic config/drastic.cfg >/dev/null
check "$(cmp -s config/drastic.cfg config/once && echo same)" "same" "twice changes nothing"
# a player's choice: L2 saves, R2 nothing
printf 'nds_btn_l2 = save\nnds_btn_r2 = none\n' > "$T/settings.conf"
sw=$(NDS_BUTTONS_SETTINGS=$T/settings.conf sh "$L/nds-buttons" drastic config/drastic.cfg)
check "$(keys a | grep -o 'SAVE_STATE=[0-9]*\|FAST_FORWARD=[0-9]*' | tr '\n' ' ')$sw" "SAVE_STATE=1030 FAST_FORWARD=65535 " "L2 = save, R2 = nothing: save on L2, no fast forward, no swap button"
# Swap A and B, Swap X and Y: two rows (#343); a card from before (nds_swap_ab alone) swaps both, as it did
abxy() { grep -E "^controls_b\[CONTROL_INDEX_(A|B|X|Y)\]" config/drastic.cfg | sed 's/.*_INDEX_//; s/\] = /=/' | tr '\n' ' '; }
nb() { NDS_BUTTONS_SETTINGS=$T/settings.conf sh "$L/nds-buttons" "$@"; }
printf 'nds_swap_ab = on\nnds_swap_xy = off\n' > "$T/settings.conf"; nb drastic config/drastic.cfg >/dev/null
check "$(nb swapab) $(nb swapxy) $(abxy)" "on off A=1024 B=1025 X=1026 Y=1027 " "A/B on, X/Y off: DraStic's A and B swapped, X and Y as printed"
printf 'nds_swap_ab = off\nnds_swap_xy = on\n' > "$T/settings.conf"; nb drastic config/drastic.cfg >/dev/null
check "$(nb swapab) $(nb swapxy) $(abxy)" "off on A=1025 B=1024 X=1027 Y=1026 " "A/B off, X/Y on: only X and Y swapped"
printf 'nds_swap_ab = on\n' > "$T/settings.conf"; nb drastic config/drastic.cfg >/dev/null
check "$(nb swapab) $(nb swapxy) $(abxy)" "on on A=1024 B=1025 X=1027 Y=1026 " "a card from before, nds_swap_ab on alone: both swapped as before"
printf 'nds_swap_ab = on\nnds_swap_xy = on\nnds_swap_ab = off\n' > "$T/settings.conf"
check "$(nb swapab) $(nb swapxy)" "off on" "the last line counts"
: > "$T/settings.conf"; nb drastic config/drastic.cfg >/dev/null
check "$(nb swapab) $(nb swapxy) $(abxy)" "off off A=1025 B=1024 X=1026 Y=1027 " "no lines: as printed"
printf 'nds_swap_ab = on\nnds_swap_xy = on\n' > "$T/settings.conf"; NDS_RESET_SETTINGS=$T/settings.conf sh "$L/nds-reset" ds-buttons
check "$(nb swapab) $(nb swapxy)" "off off" "Reset buttons puts both rows back to off"
rm -f config/drastic.cfg; NDS_BUTTONS_SETTINGS=$T/settings.conf sh "$L/nds-buttons" drastic config/drastic.cfg >/dev/null
check "$(ls config | grep -c drastic.cfg)" "0" "no drastic.cfg yet: nothing made"
cd - >/dev/null || exit 1

echo "run-bananads, run-retroarch: Swap A and B, Swap X and Y apart (#343)"
fn "$L/run-bananads" swap_env
benv() { (unset BANANADS_INPUT_A BANANADS_INPUT_B BANANADS_INPUT_X BANANADS_INPUT_Y; NDS_BUTTONS_SETTINGS=$T/settings.conf swap_env; echo "a=$BANANADS_INPUT_A b=$BANANADS_INPUT_B x=$BANANADS_INPUT_X y=$BANANADS_INPUT_Y"); }
NDS_BUTTONS=$L/nds-buttons
printf 'nds_swap_ab = on\nnds_swap_xy = off\n' > "$T/settings.conf"
check "$(benv)" "a=b b=a x= y=" "BananaDS: A/B on, X/Y off"
printf 'nds_swap_ab = off\nnds_swap_xy = on\n' > "$T/settings.conf"
check "$(benv)" "a= b= x=y y=x" "BananaDS: X/Y alone"
printf 'nds_swap_ab = on\n' > "$T/settings.conf"
check "$(benv)" "a=b b=a x=y y=x" "BananaDS: a card from before swaps both"
fn "$L/run-retroarch" swap_binds
# (run-retroarch's setting(): the card's line, then the template's; here a made-up card)
setting() { sed -n "/^ *$1 *= */{s///;h};\${x;p}" "$T/settings.conf"; }
rab() { swap_binds "$1" | tr '\n' ' '; }
printf 'ra_swap_ab.snes = on\nra_swap_xy.snes = off\nra_swap_ab.gba = on\nra_swap_xy.nes = on\n' > "$T/settings.conf"
check "$(rab snes)" 'input_player1_a_btn = "0" input_player1_b_btn = "1" ' "RetroArch SNES: A/B alone"
check "$(rab gba)" 'input_player1_a_btn = "0" input_player1_b_btn = "1" input_player1_x_btn = "3" input_player1_y_btn = "2" ' "RetroArch GBA: a card from before, both"
check "$(rab nes)" 'input_player1_x_btn = "3" input_player1_y_btn = "2" ' "RetroArch NES: X/Y alone"
check "[$(rab md)]" "[]" "RetroArch, no lines: nothing"
unset -f setting

echo "nds-saves: an empty save never goes over one with something in it (#96)"
D=$T/data
# saves <dsv bytes|-> <sav bytes|-> <newer: dsv|sav>: a made-up card with those two files ('-': none), then nds-saves
saves() {
    rm -rf "$D"; mkdir -p "$D/drastic/backup" "$D/saves/nds"
    [ "$1" = - ] || head -c "$1" /dev/zero | tr '\0' d > "$D/drastic/backup/Game.dsv"
    [ "$2" = - ] || head -c "$2" /dev/zero | tr '\0' s > "$D/saves/nds/Game.sav"
    for f in "$D/drastic/backup/Game.dsv" "$D/saves/nds/Game.sav"; do [ -f "$f" ] && touch -d '2026-01-01 10:00' "$f"; done
    case $3 in dsv) touch -d '2026-01-01 11:00' "$D/drastic/backup/Game.dsv" ;; sav) touch -d '2026-01-01 11:00' "$D/saves/nds/Game.sav" ;; esac
    BANANA_ROOT=$D sh "$L/nds-saves" "/roms/nds/Game.nds" > "$T/log"
}
# what each holds now: <bytes><its letter>
held() { for f in "$D/drastic/backup/Game.dsv" "$D/saves/nds/Game.sav"; do [ -f "$f" ] && printf '%s%s ' "$(wc -c < "$f" | tr -d ' ')" "$(head -c 1 "$f")" || printf -- '- '; done; }
saves 8192 0 sav
check "$(held)" "8192d 8192d " "an empty .sav newer than an 8 KB .dsv: the .dsv kept and copied over it"
check "$(grep -c 'empty (0 bytes)' "$T/log")" "1" "...and said so"
saves 8192 100 sav
check "$(held)" "8192d 8192d " "a 100-byte .sav (no save) newer: the same"
saves 0 8192 dsv
check "$(held)" "8192s 8192s " "an empty .dsv newer than an 8 KB .sav: the .sav kept and copied over it"
saves 8192 512 sav
check "$(held)" "512s 512s " "a 512-byte .sav newer (a 4 Kbit EEPROM): taken, as before"
saves 512 8192 dsv
check "$(held)" "512d 512d " "a newer .dsv that is a save: taken, as before"
saves 8192 - x
check "$(held)" "8192d 8192d " "no .sav yet: made from the .dsv"
saves - 8192 x
check "$(held)" "8192s 8192s " "no .dsv yet: made from the .sav"
saves 8192 0 sav; saves_again=$(held)
BANANA_ROOT=$D sh "$L/nds-saves" "/roms/nds/Game.nds" > "$T/log"
check "$(held) $(wc -c < "$T/log" | tr -d ' ')" "$saves_again 0" "a second run: nothing more to do"
# the record of what the two last held unreadable (a power cut while it was written) holds two saves at a sync, not a
# save and a file that is none: the empty one gives way at once, as it does with a record, and no file's time is asked
saves 8192 - x
head -c 100 /dev/zero | tr '\0' s > "$D/saves/nds/Game.sav"; : > "$D/banana/nds-saves/Game.md5"
BANANA_ROOT=$D sh "$L/nds-saves" "/roms/nds/Game.nds" > "$T/log"; rc=$?
check "$rc $(held)" "0 8192d 8192d " "an unreadable record, a 100-byte .sav and a real .dsv: the .dsv over it, not held"
check "$(grep -c 'empty (100 bytes)' "$T/log") $(grep -c 'never agreed' "$T/log")" "1 0" "...said as the empty save it is, not as two that never agreed"
check "$(cat "$D/banana/nds-saves/Game.md5" | wc -c | tr -d ' ')" "33" "...and the record written again"
head -c 8192 /dev/zero | tr '\0' t > "$D/saves/nds/Game.sav"; : > "$D/banana/nds-saves/Game.md5"
BANANA_ROOT=$D sh "$L/nds-saves" "/roms/nds/Game.nds" > "$T/log"; rc=$?
check "$rc $(held)" "3 8192d 8192t " "an unreadable record and two real saves that differ: held, neither touched"
# a ROCKNIX save beside the game (#25): an empty one is not taken
rm -rf "$D"; mkdir -p "$T/roms"; : > "$T/roms/Game.dsv"
BANANA_ROOT=$D sh "$L/nds-saves" "$T/roms/Game.nds" > "$T/log"
check "$(held)" "- - " "an empty ROCKNIX .dsv beside the game is not taken"
head -c 8192 /dev/zero | tr '\0' r > "$T/roms/Game.dsv"
BANANA_ROOT=$D sh "$L/nds-saves" "$T/roms/Game.nds" > "$T/log"
check "$(held)" "8192r 8192r " "one with a save in it is"
check "$(ls "$D/drastic/backup" | grep -c 'tmp$')" "0" "...through a file of its own beside it, renamed over, none left behind"

# the save folders: RetroArch's per-core saves move to the one folder the Home server syncs; GBA stays in its own;
# system folders (nds, megadrive) and their files are left alone
D=$T/flat; mkdir -p "$D/data/saves/PicoDrive" "$D/data/saves/gpSP" "$D/data/saves/nds" "$D/data/saves/megadrive" "$D/run" "$D/etc"
printf '[gba]\n[nds]\n[megadrive]\n' > "$D/etc/systems.conf"
echo gen > "$D/data/saves/PicoDrive/Game.srm"; echo gba > "$D/data/saves/gpSP/Game.srm"
echo nds > "$D/data/saves/nds/Game.sav"; echo sys > "$D/data/saves/megadrive/Game.srm"
BANANA_DATA="$D/data" BANANA_RUN="$D/run" BANANA_SYSTEMS="$D/etc/systems.conf" sh "$L/saves-flat"
check "$(cat "$D/data/saves/Game.srm" 2>/dev/null)" "gen" "a core's save is flat, for the Home server"
check "$(cat "$D/data/saves/gba/Game.srm" 2>/dev/null)" "gba" "a GBA core's save is in saves/gba"
check "$(cat "$D/data/saves/nds/Game.sav" 2>/dev/null)" "nds" "a system folder's save is left alone"
check "$(cat "$D/data/saves/megadrive/Game.srm" 2>/dev/null)" "sys" "a system folder (megadrive) is left alone"
[ -f "$D/run/saves-flat" ] && [ -f "$D/data/banana/saves-legacy/PicoDrive/Game.srm" ] &&
    passed=$((passed + 1)) || { failed=$((failed + 1)); echo "  FAIL: no migration marker or backup"; }
[ ! -e "$D/data/saves/PicoDrive/Game.srm" ] && [ ! -e "$D/data/saves/gpSP/Game.srm" ] &&
    passed=$((passed + 1)) || { failed=$((failed + 1)); echo "  FAIL: a migrated core file stayed in saves/"; }
# PICO-8's cart data (saves/cdata) stays where it is; a flat save a newer core copy replaces is kept in saves-legacy
D=$T/flat2; mkdir -p "$D/data/saves/cdata" "$D/data/saves/Snes9x" "$D/run" "$D/etc"
printf '[gba]\n' > "$D/etc/systems.conf"
echo cart > "$D/data/saves/cdata/game.p8d.txt"
echo old > "$D/data/saves/Game.srm"; touch -t 202601010000 "$D/data/saves/Game.srm"
echo new > "$D/data/saves/Snes9x/Game.srm"
BANANA_DATA="$D/data" BANANA_RUN="$D/run" BANANA_SYSTEMS="$D/etc/systems.conf" sh "$L/saves-flat"
check "$(cat "$D/data/saves/cdata/game.p8d.txt" 2>/dev/null)" "cart" "PICO-8's cart data stays in saves/cdata"
check "$(cat "$D/data/saves/Game.srm" 2>/dev/null)" "new" "the newer core save is the flat one"
check "$(cat "$D/data/banana/saves-legacy/replaced/Game.srm" 2>/dev/null)" "old" "the flat save it replaced is kept"
# a core folder's saves go flat together, the card synced twice for the folder and not twice for each save (sync stood
# in for, and counted: twice for the folder, once more for the marker); and a game two cores have a save of is weighed
# folder by folder, the later folder's newer save against the flat one the earlier folder left, which is kept too
D=$T/flat-batch; mkdir -p "$D/data/saves/Snes9x" "$D/data/saves/gpSP" "$D/data/saves/mGBA" "$D/run" "$D/etc" "$D/bin"
printf '[gba]\n' > "$D/etc/systems.conf"
printf '#!/bin/sh\necho sync >> "%s"\n' "$D/synced" > "$D/bin/sync"; chmod +x "$D/bin/sync"
for g in One Two Three; do echo "snes $g" > "$D/data/saves/Snes9x/$g.srm"; done
PATH="$D/bin:$PATH" BANANA_DATA="$D/data" BANANA_RUN="$D/run" BANANA_SYSTEMS="$D/etc/systems.conf" sh "$L/saves-flat"
check "$(cat "$D/data/saves/One.srm" "$D/data/saves/Two.srm" "$D/data/saves/Three.srm" 2>/dev/null | tr '\n' ',')" "snes One,snes Two,snes Three," "a core folder's saves all flat"
check "$(wc -l < "$D/synced" | tr -d ' ')" "3" "the card synced twice for the folder, not for each save"
check "$(ls "$D/data/saves/Snes9x" "$D/data/saves" | grep -c '\.tmp$')" "0" "nothing left beside the flat saves"
rm -f "$D/run/saves-flat"
echo older > "$D/data/saves/gpSP/Game.srm"; touch -t 202601010000 "$D/data/saves/gpSP/Game.srm"; echo newer > "$D/data/saves/mGBA/Game.srm"
PATH="$D/bin:$PATH" BANANA_DATA="$D/data" BANANA_RUN="$D/run" BANANA_SYSTEMS="$D/etc/systems.conf" sh "$L/saves-flat"
check "$(cat "$D/data/saves/gba/Game.srm" 2>/dev/null)" "newer" "two cores' saves of one game: the later folder's newer one is the flat one"
check "$(cat "$D/data/banana/saves-legacy/replaced/gba/Game.srm" 2>/dev/null)" "older" "...and the earlier folder's, which it replaced, is kept"
# the card's second sync failing (the flat saves under their names, not known to be on the card): the core folder's
# files stay where they are and no marker is written; the next run finds the flat save as new as the core's, moves the
# core's to the backup and keeps no second copy of a save it replaced
D=$T/flat-sync2; mkdir -p "$D/data/saves/Snes9x" "$D/run" "$D/etc" "$D/bin"
printf '[gba]\n' > "$D/etc/systems.conf"
printf '#!/bin/sh\necho sync >> "%s"\n[ "$(wc -l < "%s")" != 2 ]\n' "$D/synced" "$D/synced" > "$D/bin/sync"; chmod +x "$D/bin/sync"
echo was > "$D/data/saves/Game.srm"; touch -t 202601010000 "$D/data/saves/Game.srm"; echo now > "$D/data/saves/Snes9x/Game.srm"
PATH="$D/bin:$PATH" BANANA_DATA="$D/data" BANANA_RUN="$D/run" BANANA_SYSTEMS="$D/etc/systems.conf" sh "$L/saves-flat"
check "$(cat "$D/data/saves/Snes9x/Game.srm" 2>/dev/null)/$(cat "$D/data/saves/Game.srm")/$([ -e "$D/run/saves-flat" ] && echo marked)" "now/now/" "the second sync failed: the core folder's save stays, no marker"
PATH="$D/bin:$PATH" BANANA_DATA="$D/data" BANANA_RUN="$D/run" BANANA_SYSTEMS="$D/etc/systems.conf" sh "$L/saves-flat"
check "$(cat "$D/data/saves/Game.srm")/$(cat "$D/data/banana/saves-legacy/Snes9x/Game.srm" 2>/dev/null)/$([ -e "$D/run/saves-flat" ] && echo marked)" "now/now/marked" "...the next run finishes the move"
check "$(ls "$D/data/banana/saves-legacy/replaced" | tr '\n' ',')/$(cat "$D/data/banana/saves-legacy/replaced/Game.srm")" "Game.srm,/was" "...with one copy of the save it replaced"
check "$(ls "$D/data/saves/Snes9x" "$D/data/saves" | grep -c '\.tmp$')" "0" "...and nothing left beside the flat save"
# a blank save (only 0xff or only 0x00 bytes: a core that never got to write one) never goes over one with data in it,
# newer or not; a save with data goes over a blank one (fl: its first bytes, a blank one's as F or 0)
fl() { head -c 4 "$1" 2>/dev/null | tr '\377\000' F0; }
D=$T/flat3; mkdir -p "$D/data/saves/gpSP" "$D/data/saves/mGBA" "$D/data/saves/gba" "$D/data/saves/Snes9x" "$D/run" "$D/etc"
printf '[gba]\n' > "$D/etc/systems.conf"
echo real > "$D/data/saves/gpSP/Game.srm"; touch -t 202601010000 "$D/data/saves/gpSP/Game.srm"
head -c 1024 /dev/zero | tr '\0' '\377' > "$D/data/saves/mGBA/Game.srm"
head -c 1024 /dev/zero > "$D/data/saves/Snes9x/Other.srm"
echo real > "$D/data/saves/Other.srm"; touch -t 202601010000 "$D/data/saves/Other.srm"
head -c 1024 /dev/zero > "$D/data/saves/gba/Third.srm"
echo real > "$D/data/saves/gpSP/Third.srm"; touch -t 202601010000 "$D/data/saves/gpSP/Third.srm"
BANANA_DATA="$D/data" BANANA_RUN="$D/run" BANANA_SYSTEMS="$D/etc/systems.conf" sh "$L/saves-flat"
check "$(fl "$D/data/saves/gba/Game.srm")" "real" "a newer blank 0xff save doesn't go over a real one"
check "$(fl "$D/data/saves/Other.srm")" "real" "a newer blank 0x00 save doesn't go over a real flat one"
check "$(fl "$D/data/saves/gba/Third.srm")" "real" "an older real save goes over a newer blank one"
check "$(wc -c < "$D/data/banana/saves-legacy/mGBA/Game.srm" 2>/dev/null)" "1024" "the blank one is kept in saves-legacy"
# a core that runs more than one system (mGBA: GBA, GB and GBC): each save goes where its game's system keeps them, by
# where the game is (either card, a subfolder too); a save with no game found stays the GBA's
D=$T/flat4; mkdir -p "$D/data/saves/mGBA" "$D/data/roms/gb" "$D/data/roms/gbc/Zelda" "$D/data/roms/gba" "$D/sd2/roms/gb" "$D/run/sd2" "$D/etc"
printf '[gba]\n[gb]\n[gbc]\n' > "$D/etc/systems.conf"; echo "$D/sd2/roms" > "$D/run/sd2/roms"
touch "$D/data/roms/gb/Tetris (World) (Rev 1).gb" "$D/data/roms/gbc/Zelda/Zelda [DX] (USA).gbc" "$D/data/roms/gba/Pokemon Emerald (USA).gba" "$D/sd2/roms/gb/Kirby's Dream Land (USA, Europe).zip"
for g in "Tetris (World) (Rev 1)" "Zelda [DX] (USA)" "Pokemon Emerald (USA)" "Kirby's Dream Land (USA, Europe)" "No Game Here"; do echo "$g" > "$D/data/saves/mGBA/$g.srm"; done
BANANA_DATA="$D/data" BANANA_RUN="$D/run" BANANA_SYSTEMS="$D/etc/systems.conf" sh "$L/saves-flat"
check "$(cat "$D/data/saves/Tetris (World) (Rev 1).srm" 2>/dev/null)" "Tetris (World) (Rev 1)" "mGBA's Game Boy save is flat (roms/gb)"
check "$(cat "$D/data/saves/Zelda [DX] (USA).srm" 2>/dev/null)" "Zelda [DX] (USA)" "mGBA's Game Boy Color save is flat (a subfolder of roms/gbc)"
check "$(cat "$D/data/saves/Kirby's Dream Land (USA, Europe).srm" 2>/dev/null)" "Kirby's Dream Land (USA, Europe)" "a game on the second card counts too"
check "$(cat "$D/data/saves/gba/Pokemon Emerald (USA).srm" 2>/dev/null)" "Pokemon Emerald (USA)" "mGBA's GBA save is in saves/gba"
check "$(cat "$D/data/saves/gba/No Game Here.srm" 2>/dev/null)" "No Game Here" "a save with no game found stays the GBA's"
check "$(ls "$D/data/saves/gba" | wc -l)" "2" "no Game Boy save in saves/gba"
# two core folders with a save of the same name: one game (one system has it: the newer save is flat) or two games of
# different systems, or none found to tell (both left where they are, said in the log, tried again at the next boot)
D=$T/flat5; mkdir -p "$D/data/saves/FCEUmm" "$D/data/saves/Gambatte" "$D/data/saves/Snes9x" "$D/data/saves/bsnes" \
    "$D/data/roms/nes" "$D/data/roms/gb" "$D/data/roms/snes" "$D/run" "$D/etc"
printf '[nes]\n[gb]\n[snes]\n' > "$D/etc/systems.conf"
touch "$D/data/roms/nes/Pac-Man (USA).nes" "$D/data/roms/gb/Pac-Man (USA).gb" "$D/data/roms/snes/Mario (USA).sfc"
echo nes > "$D/data/saves/FCEUmm/Pac-Man (USA).srm"; touch -t 202601010000 "$D/data/saves/FCEUmm/Pac-Man (USA).srm"
echo gb > "$D/data/saves/Gambatte/Pac-Man (USA).srm"
echo nes > "$D/data/saves/FCEUmm/Unknown.srm"; echo gb > "$D/data/saves/Gambatte/Unknown.srm"
echo old > "$D/data/saves/Snes9x/Mario (USA).srm"; touch -t 202601010000 "$D/data/saves/Snes9x/Mario (USA).srm"
echo new > "$D/data/saves/bsnes/Mario (USA).srm"
BANANA_DATA="$D/data" BANANA_RUN="$D/run" BANANA_SYSTEMS="$D/etc/systems.conf" sh "$L/saves-flat" 2> "$T/log"
check "$(cat "$D/data/saves/FCEUmm/Pac-Man (USA).srm" "$D/data/saves/Gambatte/Pac-Man (USA).srm" 2>/dev/null | tr '\n' ' ')" "nes gb " \
    "two systems' saves of one name both stay in their core folders"
check "$([ -e "$D/data/saves/Pac-Man (USA).srm" ] && echo flat || echo none)" "none" "neither goes flat over the other"
check "$(cat "$D/data/saves/FCEUmm/Unknown.srm" "$D/data/saves/Gambatte/Unknown.srm" 2>/dev/null | tr '\n' ' ')" "nes gb " \
    "with no game found to tell, both stay too"
check "$(cat "$D/data/saves/Mario (USA).srm" 2>/dev/null)" "new" "one system's game in two cores: the newer save is flat"
check "$(grep -c 'Pac-Man (USA).srm' "$T/log")" "1" "the clash is said in the log, once"
check "$([ -f "$D/run/saves-flat" ] && echo marked || echo again)" "again" "no marker: tried again at the next boot"
check "$(find "$T"/flat* -name '*.tmp' -o -name '*.new' | wc -l | tr -d ' ')" "0" "saves-flat leaves no file of its own beside a save"
# a run cut before its rename left its copy beside the save: cleared by the next run that writes that save, one of a
# run still going (this shell's number) left alone
D=$T/flat5; mkdir -p "$D/data/saves/Snes9x" "$D/run" "$D/etc"; : > "$D/etc/systems.conf"
echo new > "$D/data/saves/Snes9x/Game.srm"; echo cut > "$D/data/saves/Game.srm.saves-flat.999999999.tmp"; echo mine > "$D/data/saves/Game.srm.saves-flat.$$.tmp"
BANANA_DATA="$D/data" BANANA_RUN="$D/run" BANANA_SYSTEMS="$D/etc/systems.conf" sh "$L/saves-flat"
check "$(cat "$D/data/saves/Game.srm" 2>/dev/null) $(ls "$D/data/saves" | grep -c '\.tmp$')" "new 1" "a cut run's copy beside the save is cleared, a running one's left"

echo "gba-seed: a GBA game with no save in saves/gba yet gets its newest non-blank one from a core's folder"
# (banana-sync blank, which the seed asks: a stand-in that calls all 0xff or all 0x00 blank, as the real one does a GBA core's)
D=$T/seed; mkdir -p "$D/bin" "$D/saves/gpSP" "$D/saves/mGBA" "$D/saves/VBA-M"
cat > "$D/bin/banana-sync" <<'EOS'
#!/bin/sh
[ "$1" = blank ] || exit 2
[ "$(tr -d '\377' < "$2" | head -c 1 | wc -c)" = 0 ] || [ "$(tr -d '\000' < "$2" | head -c 1 | wc -c)" = 0 ]
EOS
chmod +x "$D/bin/banana-sync"
seed() { PATH="$D/bin:$PATH" BANANA_ROOT=$D sh "$L/gba-seed" "/roms/gba/$1.gba" 2> "$T/log"; }
echo old > "$D/saves/gpSP/Game.srm"; touch -d '2026-01-01 10:00' "$D/saves/gpSP/Game.srm"
echo new > "$D/saves/mGBA/Game.srm"; touch -d '2026-01-01 11:00' "$D/saves/mGBA/Game.srm"
head -c 1024 /dev/zero | tr '\0' '\377' > "$D/saves/VBA-M/Game.srm"; touch -d '2026-01-01 12:00' "$D/saves/VBA-M/Game.srm"
echo cut > "$D/saves/gba.pre"; mkdir -p "$D/saves/gba"; mv "$D/saves/gba.pre" "$D/saves/gba/Game.srm.seed.999999999.tmp"
echo mine > "$D/saves/gba/Game.srm.seed.$$.tmp"
seed Game; rc=$?
check "$rc $(cat "$D/saves/gba/Game.srm" 2>/dev/null)" "0 new" "the newest with data in it, not a newer blank one"
check "$(cat "$D/saves/gpSP/Game.srm" "$D/saves/mGBA/Game.srm" | tr '\n' ' ')" "old new " "the core folders' files stay as they were"
check "$(ls "$D/saves/gba" | tr '\n' ' ')" "Game.srm Game.srm.seed.$$.tmp " "its own copy renamed over, a cut run's cleared, a running one's left"
check "$(grep -c "the GBA save from $D/saves/mGBA/Game.srm" "$T/log")" "1" "...and said"
echo newer > "$D/saves/gpSP/Game.srm"; seed Game
check "$(cat "$D/saves/gba/Game.srm")" "new" "a save already there is never seeded over"
head -c 1024 /dev/zero > "$D/saves/gpSP/Blank.srm"; seed Blank
check "$([ -e "$D/saves/gba/Blank.srm" ] && echo seeded || echo none) $(wc -c < "$T/log" | tr -d ' ')" "none 0" "only a blank one in a core's folder: nothing seeded"
seed Nothing
check "$(ls "$D/saves/gba" | grep -c Nothing)" "0" "no save in any core's folder: nothing"
check "$(grep -c 'gba-seed "\$2"' "$L/run-retroarch") $(grep -c 'gba-seed "\$ROM"' "$L/run-bananafront")" "1 1" "both frontends' launchers seed by it"

echo "run-nds: a DSi game goes to BananaDS whatever Settings say, zipped too"
# (the launcher with its paths in a made-up root: the two emulators' launchers only say which one would run)
D=$T/nds; mkdir -p "$D/lib" "$D/banana" "$D/roms/in/sub"
printf '#!/bin/sh\necho superdrastic\n' > "$D/lib/run-drastic"; printf '#!/bin/sh\necho bananads\n' > "$D/lib/run-bananads"; chmod +x "$D/lib/"*
sed "s|/usr/libexec/banana/|$D/lib/|g; s|/data/banana/|$D/banana/|g" "$L/run-nds" > "$D/run-nds"
echo 'nds_emulator = superdrastic' > "$D/banana/settings.conf"
# header <file> <unit code>: a ROM's first 512 bytes with that unit code at 0x12 (3: DSi only, 0: DS)
header() { { head -c 18 /dev/zero; printf "\\$(printf %03o "$2")"; head -c 493 /dev/zero; } > "$1"; }
header "$D/roms/DSi Game (USA).nds" 3; header "$D/roms/DS Game (USA).nds" 0
header "$D/roms/in/sub/DSi Game [b] (USA).NDS" 3
(cd "$D/roms/in" && zip -q -r "../DSi Game [b] (USA).zip" sub) && rm -rf "$D/roms/in/sub"
header "$D/roms/in/DS Game (USA).nds" 0; (cd "$D/roms/in" && zip -q "../DS Game (USA).zip" "DS Game (USA).nds")
printf x > "$D/roms/in/Ware (USA).dsi"; (cd "$D/roms/in" && zip -q "../DSiWare (USA).zip" "Ware (USA).dsi")
nds() { sh "$D/run-nds" "$D/roms/$1" 2>/dev/null; }
check "$(nds "DSi Game (USA).nds") $(nds "DS Game (USA).nds")" "bananads superdrastic" "a DSi .nds to BananaDS, a DS one as Settings say"
check "$(nds "DSi Game [b] (USA).zip")" "bananads" "a zipped DSi-only .nds (in a folder in the zip) to BananaDS"
check "$(nds "DSiWare (USA).zip")" "bananads" "a zipped .dsi to BananaDS"
check "$(nds "DS Game (USA).zip")" "superdrastic" "a zipped DS game as Settings say"

echo "run-nds, nds-unpack: .7z'd DS games"
# 7zz as the image has it; a PC's 7z or 7za reads the same archives. None: skipped
Z=$(command -v 7zz || command -v 7z || command -v 7za)
if [ -z "$Z" ]; then echo "  skip: no 7zz, 7z or 7za"; else
mkdir -p "$T/z7" "$D/roms/in/sub"; ln -sf "$Z" "$T/z7/7zz"
pack() { (cd "$D/roms/in" && "$T/z7/7zz" a -bd "../$1" "$2" > /dev/null); }
header "$D/roms/in/sub/DSi.nds" 3; pack "DSi (USA).7z" sub; rm -rf "$D/roms/in/sub"
header "$D/roms/in/DS.nds" 0; pack "DS (USA).7z" DS.nds
printf x > "$D/roms/in/Ware.dsi"; pack "Ware [a] (USA).7z" Ware.dsi
echo readme > "$D/roms/in/readme.txt"; pack "Empty.7z" readme.txt
n7() { (PATH=$T/z7:$PATH; nds "$1"); }
check "$(n7 "DSi (USA).7z") $(n7 "Ware [a] (USA).7z") $(n7 "DS (USA).7z")" "bananads bananads superdrastic" "a 7z'd DSi .nds (in a folder) or .dsi to BananaDS, a DS game as Settings say"
fn "$L/nds-unpack" unpack unpacked
u7() { (PATH=$T/z7:$PATH BANANA_UNPACK_DIR=$D/cache; o=$(unpacked "$D/roms/$1" test 2>/dev/null); s=$?; echo "$o $s"); }
check "$(u7 "DS (USA).7z")" "$D/cache/DS (USA).nds 0" "a .7z's game, named after the archive"
check "$(cmp -s "$D/cache/DS (USA).nds" "$D/roms/in/DS.nds" && echo same)" "same" "...unpacked whole"
check "$(u7 "Empty.7z")" " 1" "a .7z with no game in it fails"
head -c 20 "$D/roms/DS (USA).7z" > "$D/roms/Cut.7z"
check "$(u7 "Cut.7z") $([ -e "$D/cache/Cut.nds" ] && echo kept || echo none)" " 1 none" "a damaged .7z fails, no game kept"
fi

# a full card (writes past 2 KB fail: ulimit -f 4 with SIGXFSZ ignored, so a write returns an error as ENOSPC does and
# nothing is killed for it - busybox awk then goes on and exits 0): nothing a script rewrites is left cut short, and
# a backup it makes never replaces a whole one with a piece
echo "a full card: nds-saves, nds-buttons and nds-reset leave the files whole"
# card <newer: dsv|sav>: both files 8 KB (the .dsv d, the .sav s), that one newer, and nds-saves not run yet
card() {
    rm -rf "$D"; mkdir -p "$D/drastic/backup" "$D/saves/nds"
    head -c 8192 /dev/zero | tr '\0' d > "$D/drastic/backup/Game.dsv"; head -c 8192 /dev/zero | tr '\0' s > "$D/saves/nds/Game.sav"
    touch -d '2026-01-01 10:00' "$D/drastic/backup/Game.dsv" "$D/saves/nds/Game.sav"
    case $1 in dsv) touch -d '2026-01-01 11:00' "$D/drastic/backup/Game.dsv" ;; sav) touch -d '2026-01-01 11:00' "$D/saves/nds/Game.sav" ;; esac
}
card dsv
cp -p "$D/saves/nds/Game.sav" "$D/saves/nds/Game.sav.bak"
( trap "" XFSZ; ulimit -f 4; BANANA_ROOT=$D sh "$L/nds-saves" "/roms/nds/Game.nds" ) > "$T/log" 2>&1; rc=$?
check "$rc" "6" "nds-saves: a temporary-copy write failure is not reported as an unreadable save"
check "$(held)" "8192d 8192s " "nds-saves, DraStic's newer: BananaDS's .sav kept whole on a full card"
check "$(wc -c < "$D/saves/nds/Game.sav.bak" | tr -d ' ')" "8192" "...and its .bak too"
card dsv
mkdir -p "$D/banana/nds-saves"; echo prior > "$D/banana/nds-saves/Game.played"
cp "$D/banana/nds-saves/Game.played" "$D/played.before"
( trap "" XFSZ; ulimit -f 4; BANANA_ROOT=$D sh "$L/nds-saves" "/roms/nds/Game.nds" --played ) > "$T/log" 2>&1; rc=$?
check "$rc" "6" "nds-saves --played: a temporary-copy write failure is reported"
check "$(cmp -s "$D/banana/nds-saves/Game.played" "$D/played.before" && echo same)" "same" "nds-saves --played: the prior played record survives a failed copy"
card sav
cp -p "$D/drastic/backup/Game.dsv" "$D/drastic/backup/Game.dsv.bak"
( trap "" XFSZ; ulimit -f 4; BANANA_ROOT=$D sh "$L/nds-saves" "/roms/nds/Game.nds" > "$T/log" 2>&1 )
check "$(held)" "8192d 8192s " "nds-saves, BananaDS's newer: DraStic's .dsv kept whole on a full card"
check "$(wc -c < "$D/drastic/backup/Game.dsv.bak" | tr -d ' ')" "8192" "...and its .bak too"
mkdir -p "$T/btn"; cp "$R/buildroot/board/rgds/drastic.cfg" "$T/btn/drastic.cfg"; printf 'nds_btn_l2 = a\nnds_btn_r2 = b\nnds_btn_l3 = x\nnds_btn_r3 = y\n' > "$T/btn/settings.conf"
want=$(wc -c < "$T/btn/drastic.cfg" | tr -d ' ')
cp "$T/btn/drastic.cfg" "$T/btn/free.cfg"; NDS_BUTTONS_SETTINGS=$T/btn/settings.conf sh "$L/nds-buttons" drastic "$T/btn/free.cfg" > /dev/null 2>&1
cmp -s "$T/btn/drastic.cfg" "$T/btn/free.cfg" && check same differs "(the test itself: these buttons change drastic.cfg)"
( trap "" XFSZ; ulimit -f 4; NDS_BUTTONS_SETTINGS=$T/btn/settings.conf sh "$L/nds-buttons" drastic "$T/btn/drastic.cfg" > /dev/null 2>&1 )
check "$(wc -c < "$T/btn/drastic.cfg" | tr -d ' ')" "$want" "nds-buttons: drastic.cfg not cut short on a full card"
mkdir -p "$T/reset"; head -c 4000 /dev/zero | tr '\0' '#' | fold -w 79 > "$T/reset/settings.conf"; printf '\nnds_btn_r2 = save\n' >> "$T/reset/settings.conf"
want=$(wc -c < "$T/reset/settings.conf" | tr -d ' ')
cp "$T/reset/settings.conf" "$T/reset/free.conf"; NDS_RESET_SETTINGS=$T/reset/free.conf sh "$L/nds-reset" ds-buttons > /dev/null 2>&1
grep -q '^nds_btn_r2 = ff$' "$T/reset/free.conf" || check same differs "(the test itself: ds-buttons resets R2)"
( trap "" XFSZ; ulimit -f 4; NDS_RESET_SETTINGS=$T/reset/settings.conf sh "$L/nds-reset" ds-buttons > /dev/null 2>&1 )
check "$(wc -c < "$T/reset/settings.conf" | tr -d ' ')" "$want" "nds-reset ds-buttons: settings.conf not cut short on a full card"
cp "$R/buildroot/board/rgds/drastic.cfg" "$T/reset/def.cfg"; sed 's/^\(controls_a\[[^]]*\] = \).*/\165535/' "$T/reset/def.cfg" > "$T/reset/drastic.cfg"
want=$(wc -c < "$T/reset/drastic.cfg" | tr -d ' ')
cp "$T/reset/drastic.cfg" "$T/reset/free.cfg"; NDS_RESET_DEF=$T/reset/def.cfg NDS_RESET_CFG=$T/reset/free.cfg sh "$L/nds-reset" buttons > /dev/null 2>&1
cmp -s "$T/reset/free.cfg" "$T/reset/def.cfg" || check same differs "(the test itself: buttons puts the image's controls back)"
( trap "" XFSZ; ulimit -f 4; NDS_RESET_DEF=$T/reset/def.cfg NDS_RESET_CFG=$T/reset/drastic.cfg sh "$L/nds-reset" buttons > /dev/null 2>&1 )
check "$(wc -c < "$T/reset/drastic.cfg" | tr -d ' ')" "$want" "nds-reset buttons: drastic.cfg not cut short on a full card"


echo "nds-saves: a resume state is loaded only over the save the game was quit with (the menu's --played at its end)"
MST=$D/states/nds/Game.resume.mst DSS=$D/drastic/savestates/Game.resume.dss
nds() { BANANA_ROOT=$D sh "$L/nds-saves" /roms/nds/Game.nds "$@" > "$T/log"; }
states() { printf '%s %s' "$( [ -f "$MST" ] && echo mst || echo -)" "$( [ -f "$DSS" ] && echo dss || echo -)"; }
# st <file>: a state written anew, as an emulator leaves one: never the bytes of the one before
STN=0; st() { for _f; do STN=$((STN + 1)); echo "state $STN" > "$_f"; done; }
# sav <letter>, dsv <letter>: that save as the game writes another in play
sav() { head -c 8192 /dev/zero | tr '\0' "$1" > "$D/saves/nds/Game.sav"; }
dsv() { head -c 8192 /dev/zero | tr '\0' "$1" > "$D/drastic/backup/Game.dsv"; }
# record: the game-end record, its MD5s told only as that
record() { sed 's/[0-9a-f]\{32\}/md5/g' "$D/banana/nds-saves/Game.played" | tr '\n' ' '; }
saves 8192 - x; mkdir -p "$D/states/nds" "$D/drastic/savestates"; st "$MST" "$DSS"
nds --played
check "$(record)" "dsv md5 sav md5 " "--played: the raw save each file holds, recorded"
nds --prefer sav
check "$(states) $(record)" "mst dss dsv md5 started sav md5 md5 " "the save as the game left it: BananaDS's state stays, its line of the record taken up with what the save and the state hold, DraStic's left"
# (the session quit: its state written anew, as an emulator leaves it)
st "$MST"; nds --played; sav n
nds --prefer sav
check "$(states) $(grep -c 'resume state dropped' "$T/log")" "- - 1" "the .sav replaced by hand since: BananaDS's state dropped, said (DraStic's goes with the save nds-saves gives it)"
st "$MST" "$DSS"; sav m; rm -f "$D/banana/nds-saves/Game.played"
nds --prefer sav
check "$(states)" "mst -" "no record of the game's end (a power-off's resume, a card from before): BananaDS's state kept"
nds --played; dsv e
nds --prefer dsv
check "$(states)" "- -" "the .dsv replaced: DraStic's state dropped, and BananaDS's with the save nds-saves gives it"
# a session that never came to its end (the battery, a crash: no --played): the state it started from would put back
# what the game saved during it, so that emulator's goes at its next start; the other's, and a clean quit's, stay.
# Nothing saved in the game, the state is its save's still, and stays: the spot it holds is the only one there is
st "$MST" "$DSS"; nds --played; nds --prefer sav
check "$(states)" "mst dss" "a start after a clean quit: both states stay"
# (no state written from here on: both are the ones the start just made found)
nds --prefer sav
check "$(states) $(grep -c 'never came to its end' "$T/log")" "mst dss 0" "a start after a session with no end told, nothing saved in the game: BananaDS's state stays"
nds --prefer sav
check "$(states)" "mst dss" "...and after a second such session"
# (the files' times say nothing: a clock set back, or forward, between the sessions)
touch -t 202001010000 "$MST" "$D/banana/nds-saves/Game.played"; nds --prefer sav
touch -t 203001010000 "$MST"; nds --prefer sav
check "$(states) $(grep -c 'never came to its end' "$T/log")" "mst dss 0" "...whatever the files' times say"
sav p; touch -t 203001010000 "$MST"
nds --prefer sav
check "$(states | cut -d' ' -f1) $(grep -c 'never came to its end' "$T/log")" "- 1" "the game saved in a session with no end told: BananaDS's state from before it dropped, said, though its time is the newer"
st "$DSS"; nds --played; nds --prefer dsv
check "$(states)" "- dss" "DraStic's start after a clean quit: its state stays"
dsv q; nds --prefer dsv
check "$(states) $(grep -c 'never came to its end' "$T/log")" "- - 1" "...its session with no end told, the game saved in it: dropped at the start after"
st "$DSS"; nds --played; nds --prefer dsv
check "$(states) $(record)" "- dss sav md5 started dsv md5 md5 " "a clean quit writes the record afresh: the state stays"
# a start that finds the end not yet told (the menu's --played still running, the game started again at once) keeps a
# state the session wrote, and an end told with the state the one from before (the emulator crashed, the menu still
# there to tell it) drops it when the game saved, and leaves it when it didn't
nds --played; st "$MST"; nds --played; nds --prefer sav; sav r; st "$MST"
nds --prefer sav
check "$(states | cut -d' ' -f1) $(grep -c 'never came to its end' "$T/log")" "mst 0" "started again before its end was told: the state the session wrote stays"
nds --played
check "$(states | cut -d' ' -f1) $(grep -c 'no resume state written' "$T/log")" "mst 0" "an end told with no state written and nothing saved in the game: the state stays"
nds --prefer sav; sav u; nds --played
check "$(states | cut -d' ' -f1) $(grep -c 'no resume state written' "$T/log")" "- 1" "an end told with the state still the one from before the session, the game having saved: dropped, said"
st "$MST"; nds --played; nds --prefer sav; st "$DSS"; sav v; nds --played
check "$(states)" "- dss" "...the other emulator's state, whose session it wasn't, left"
# (the record as the release before left it, a bare "started": nothing known of that start, so the state stays)
st "$MST"; nds --played; nds --prefer sav; sed -i 's/^started sav .*/started sav/' "$D/banana/nds-saves/Game.played"; sav w
nds --prefer sav
check "$(states | cut -d' ' -f1) $(record | grep -c 'started sav md5 md5')" "mst 1" "a bare \"started\" from the release before: the state stays, and the line is written as it is now"

echo "nds-saves: BananaDS's save cut short (a power cut as it was written) is never written for DraStic"
card sav; nds; cp "$D/drastic/backup/Game.dsv" "$T/good.dsv"
head -c 5000 /dev/zero | tr '\0' t > "$D/saves/nds/Game.sav"
nds; rc=$?
check "$rc $(cmp -s "$D/drastic/backup/Game.dsv" "$T/good.dsv" && echo kept) $(grep -c 'cut short' "$T/log")" "6 kept 1" "5000 bytes, a size no DS save has: DraStic's left as it is, said, exit 6"
nds --prefer sav; rc=$?
check "$rc $(cmp -s "$D/drastic/backup/Game.dsv" "$T/good.dsv" && echo kept)" "6 kept" "...BananaDS starting too"
rm "$D/drastic/backup/Game.dsv"; nds; rc=$?
check "$rc $([ -e "$D/drastic/backup/Game.dsv" ] || echo none)" "6 none" "...and with no save of DraStic's: none made from it"
cp "$T/good.dsv" "$D/drastic/backup/Game.dsv"; head -c 8192 /dev/zero | tr '\0' t > "$D/saves/nds/Game.sav"
nds; rc=$?
check "$rc $(cmp -s "$D/drastic/backup/Game.dsv" "$D/saves/nds/Game.sav" && echo taken)" "0 taken" "written whole again by BananaDS: DraStic takes it"
# File sharing keeps the Home server's pairing off the network: romsync.json holds the server's token, and the copy
# written beside it while it is replaced (romsync.json.new) holds it too
check "$(grep -c '^[[:space:]]*veto files = .*/\*romsync\.json\*/' "$L/share")" "1" "the share vetoes romsync.json and the copy beside it"
# ...and root's SSH keys: a share login that wrote banana/ssh/authorized_keys and turned SSH on would get root
check "$(grep -c '^[[:space:]]*veto files = .*/\*authorized_keys\*/' "$L/share")" "1" "the share vetoes root's SSH keys"
# ...and every other secret on the card, as ksmbd matches the veto list (its match_pattern: * and ? over the whole
# path from the share's top when a file or folder is opened, created or renamed to, over the bare name when a folder
# is listed; letters in either case): Bshare's identity key and the PINs it keeps, the Bluetooth pairings, the
# parental controls' PIN, the Home server's trusted certificate, PPSSPP's RetroAchievements token. Also by the
# spellings the card's exFAT takes for them: their letters in another case, dots after a name (dropped at lookup)
vetoes=$(sed -n 's|^[[:space:]]*veto files = ||p' "$L/share" | tr '/' ' ')
vetoed() {
    _n=$(printf '%s' "$1" | tr 'A-Z' 'a-z')
    # (noglob: the entries are patterns for case, never this folder's files)
    set -f
    for _p in $vetoes; do
        _p=$(printf '%s' "$_p" | tr 'A-Z' 'a-z')
        case $_n in $_p) set +f; return 0 ;; esac
    done
    set +f
    return 1
}
open=
for f in banana/bshare banana/bshare/key.pem banana/bshare/pins banana/bshare/pins.new banana/bluetooth.tar \
        banana/bluetooth.tar.new banana/parental.conf banana/parental.conf.new banana/homesync-server.pem \
        saves/ppsspp/PSP/SYSTEM/ppsspp_retroachievements.dat banana/ssh/authorized_keys banana/accounts.conf \
        banana/romsync.json.new BANANA/RA.TOKEN banana/Bshare/Key.pem Banana/SSH/Authorized_Keys \
        banana/accounts.conf. banana/wifi.conf.. banana/ra.token. banana/nas.key. banana/ssh/host_key_ed25519. \
        banana/ssh/authorized_keys. banana/bshare./key.pem banana./bshare../pins. banana/bshare. banana/BSHARE.. banana/bshare./pins banana/romsync.json. banana/zz/key.pem \
        bshare bluetooth.tar parental.conf homesync-server.pem ppsspp_retroachievements.dat authorized_keys; do
    vetoed "$f" || open="$open $f"
done
check "${open:-none}" "none" "the share neither opens nor lists a secret on the card"
shown=
for f in themes/mine/icons/bshare.png banana/logs/bshare.log banana/bshare.id banana/parental-games.txt \
        banana/settings.conf roms/nds/Game.nds saves/ppsspp/PSP/SAVEDATA/GAME/DATA.BIN bshare.png; do
    vetoed "$f" && shown="$shown $f"
done
check "${shown:-none}" "none" "...and hides none of the files around them (a theme's Bshare icon, its log)"
# ...and so does the share's SFTP (sftp-session masks them by name): romsync.json was shown there (the token, which
# may write saves on the server) while SMB hid it. Each secret the share vetoes is masked there too (the SSH host key
# and root's authorized_keys with the whole ssh folder, Bshare's two files with its; ksmbd.subauth is ksmbd's own,
# never on the card); the dotted spellings of its folder reach the same mounted folder
missing=
for f in $(sed -n 's|^[[:space:]]*veto files = ||p' "$L/share" | tr '/' '\n' | sed 's/^\*//; s/\*$//'); do
    case $f in ''|host_key_ed25519|authorized_keys|bshare|bshare.|bshare..|key.pem|bshare*pins|ksmbd.subauth) continue ;; esac
    grep -q "/${f}[[:space:];]" "$L/sftp-session" || missing="$missing $f"
done
check "${missing:-none}" "none" "the share's SFTP masks each secret the share vetoes"
check "$(grep -c '^B=$V/banana/banana/bshare$' "$L/sftp-session") $(grep -c '^mount -o remount,bind,ro $B ' "$L/sftp-session")" "1 1" \
    "...Bshare's whole folder, read-only, as the ssh folder"
check "$(grep -c 'banana/romsync\.json\.new' "$L/sftp-session")" "1" "...the copy beside romsync.json too"
# gw-meta on a full card (as above): the Game & Watch folder's gamelist.xml, with the scraper's entries, stays whole
echo "a full card: gw-meta leaves gamelist.xml whole"
GW=$T/gw; mkdir -p "$GW/run" "$GW/data" "$GW/roms"
# a stand-in for MAME: its list of machines (the covers are never asked for: no artwork here)
printf '%s\n' '#!/bin/sh' '[ "$1" = -listxml ] || exit 1' 'printf "<machine name=\"gnw_dkong2\">\n<description>Game &amp; Watch: Donkey Kong II</description>\n<year>1983</year>\n<manufacturer>Nintendo</manufacturer>\n</machine>\n"' > "$GW/mame"
chmod +x "$GW/mame"
: > "$GW/roms/gnw_dkong2.zip"
gwlist() { printf '<?xml version="1.0"?>\n<gameList>\n'; i=0; while [ $i -lt 60 ]; do printf '\t<game>\n\t\t<path>./game%s.zip</path>\n\t\t<name>Game %s</name>\n\t\t<desc>What the scraper wrote about game %s.</desc>\n\t</game>\n' $i $i $i; i=$((i + 1)); done; printf '</gameList>\n'; }
gw() { MAME=$GW/mame GW_META_RUN=$GW/run GW_META_DATA=$GW/data sh "$L/gw-meta" "$GW/roms" > /dev/null 2>&1; }
gwlist > "$GW/roms/gamelist.xml"; want=$(wc -c < "$GW/roms/gamelist.xml" | tr -d ' ')
( trap "" XFSZ; ulimit -f 4; gw )
check "$(wc -c < "$GW/roms/gamelist.xml" | tr -d ' ') $(grep -c '</gameList>' "$GW/roms/gamelist.xml") $(ls "$GW/roms" | grep -c 'new$')" "$want 1 0" "gw-meta: gamelist.xml not cut short on a full card, no piece left beside it"
gw
check "$(grep -c '<game>' "$GW/roms/gamelist.xml") $(grep -c '<name>Donkey Kong II</name>' "$GW/roms/gamelist.xml") $(tail -n 1 "$GW/roms/gamelist.xml")" "61 1 </gameList>" "...and with room again the game's name is added to the 60 there"
rm -f "$GW/roms/gamelist.xml"; gw
check "$(grep -c '<game>' "$GW/roms/gamelist.xml") $(wc -l < "$GW/roms/gamelist.xml" | tr -d ' ')" "1 10" "no gamelist.xml yet: a new one"

echo "rcS: the card the system booted from is the one the root is on"
fn "$R/system/rootfs/etc/init.d/rcS" root_disk
# a made-up /sys: the eMMC, this card in the first slot (mmcblk1), another Banana card in the second (mmcblk2)
S=$T/sys; mkdir -p "$S/dev/block" "$S/class/block"
blk() {   # blk <host> <disk> <major:minor of the disk> <partitions>
    d=$S/devices/platform/$1/block/$2; mkdir -p "$d"; ln -s "../../devices/platform/$1/block/$2" "$S/dev/block/$3"
    i=1; while [ $i -le "$4" ]; do mkdir -p "$d/$2p$i"; ln -s "../../devices/platform/$1/block/$2/$2p$i" "$S/dev/block/${3%:*}:$(( ${3#*:} + i ))"; i=$((i + 1)); done
}
blk mmc0 mmcblk0 179:0 3; blk mmc1 mmcblk1 179:32 4; blk mmc2 mmcblk2 179:64 4
mi() { printf '%s\n' "$@" > "$T/mountinfo"; root_disk "$T/mountinfo" "$S"; }
check "$(mi '1 0 179:34 / / ro,relatime - squashfs /dev/root ro')" "/dev/mmcblk1" "slot a of the first slot's card, a second Banana card in or not"
check "$(mi '1 0 179:35 / / ro,relatime - squashfs /dev/root ro' '20 1 0:5 / /proc rw - proc proc rw')" "/dev/mmcblk1" "slot b"
check "$(mi '1 0 179:66 / / ro,relatime - squashfs /dev/root ro')" "/dev/mmcblk2" "the kernel took the second slot's card for the root: that card"
check "$(mi '1 0 0:2 / / rw - rootfs rootfs rw' '15 1 179:34 / / ro - squashfs /dev/root ro')" "/dev/mmcblk1" "the last mount at / counts"
check "[$(mi '1 0 179:32 / / ro - squashfs /dev/root ro')]" "[]" "a root on a whole disk: nothing (rcS then looks for banana-root-a)"
check "[$(mi '1 0 0:17 / / rw - tmpfs tmpfs rw')]" "[]" "a root that is no block device: nothing"
check "[$(root_disk "$T/none" "$S")]" "[]" "no mountinfo: nothing"

echo "rcS: a machine id of the card's own (#174), made once"
fn "$R/system/rootfs/etc/init.d/rcS" machine_id
mkdir -p "$T/mid"
machine_id "$T/mid/card" "$T/mid/run"; id1=$(cat "$T/mid/card")
check "$(echo "$id1" | grep -cE '^[0-9a-f]{32}$')" "1" "32 hex digits on the card"
check "$(cat "$T/mid/run")" "$id1" "...and the copy /etc/machine-id points at"
rm -f "$T/mid/run"; machine_id "$T/mid/card" "$T/mid/run"
check "$(cat "$T/mid/card") $(cat "$T/mid/run")" "$id1 $id1" "the next boot: the same id"
machine_id "$T/mid/card2" "$T/mid/run2"
check "$([ "$(cat "$T/mid/card2")" != "$id1" ] && echo other)" "other" "another card: another id"
echo "not an id" > "$T/mid/card"; machine_id "$T/mid/card" "$T/mid/run"
check "$(grep -cE '^[0-9a-f]{32}$' "$T/mid/card") $(cmp -s "$T/mid/card" "$T/mid/run" && echo same)" "1 same" "a file that isn't an id is made again"
# (hex digits only, but not 32 of them: it passed as an id, was never copied and never made again)
echo "0123456789abcdef" > "$T/mid/card"; rm -f "$T/mid/run"; machine_id "$T/mid/card" "$T/mid/run"
check "$(grep -cE '^[0-9a-f]{32}$' "$T/mid/card") $(cmp -s "$T/mid/card" "$T/mid/run" && echo same)" "1 same" "an id cut short is made again"
printf '%s' "$id1" > "$T/mid/card"; rm -f "$T/mid/run"; machine_id "$T/mid/card" "$T/mid/run"
check "$(cat "$T/mid/card") $(cat "$T/mid/run" 2>/dev/null)" "$id1 $id1" "an id without its line end is that id still"

echo "ra-secrets: RetroAchievements' login leaves retroarch.cfg only once accounts.conf has it on the card"
RS=$T/ras; mkdir -p "$RS/retroarch" "$RS/banana" "$RS/bin"
sed -e "s|/data/retroarch/|$RS/retroarch/|g" -e "s|/data/banana/|$RS/banana/|g" -e "s|/usr/libexec/banana/|$RS/libexec/|g" \
    -e "s|/run/banana/|$RS/run/|g" "$L/ra-secrets" > "$RS/ra-secrets"
# file sharing as ra-secrets sees it: SMB running while RS_SHARE_UP names a file that is there, SFTP while
# run/sftp/user is there; share down logged and both gone
mkdir -p "$RS/libexec" "$RS/run/sftp"
printf '#!/bin/sh\n[ "$1" = ksmbd.mountd ] && [ -n "$RS_SHARE_UP" ] && [ -e "$RS_SHARE_UP" ]\n' > "$RS/bin/pidof"
printf '#!/bin/sh\necho "share $1" >> "%s"\n[ "$1" = down ] && rm -f "$RS_SHARE_UP" "%s"\nexit 0\n' "$RS/share.log" "$RS/run/sftp/user" > "$RS/libexec/share"
chmod +x "$RS/bin/pidof" "$RS/libexec/share"
# a sync that says what was on the card when accounts.conf was flushed (its fsync: sync with the file), and fails
# that flush when asked to (a card that can't take the write)
cat > "$RS/bin/sync" <<'EOF2'
#!/bin/sh
[ -n "$1" ] || exit 0
[ -z "$RS_FSYNC_FAILS" ] || exit 1
echo "$(grep -c '^ra_retroarch_token=tok1$' "$1") $(grep -c '^cheevos_token = ' "$RS_CFG")" > "$RS_MARK"
EOF2
chmod +x "$RS/bin/sync"
ras_cfg() { printf 'cheevos_username = "alice"\ncheevos_password = "pw1"\ncheevos_token = "tok1"\nvideo_driver = "gl"\n' > "$RS/retroarch/retroarch.cfg"; }
ras() { PATH="$RS/bin:$PATH" RS_CFG="$RS/retroarch/retroarch.cfg" RS_MARK="$RS/flushed" sh "$RS/ra-secrets" scrub 2>/dev/null; }
ras_cfg; printf 'smb_password=secret\nra_user=bob\nra_password=old\n' > "$RS/banana/accounts.conf"; rm -f "$RS/flushed"
ras; rc=$?
check "$rc $(grep -c '^cheevos_\(password\|token\) = ' "$RS/retroarch/retroarch.cfg") $(tr '\n' ' ' < "$RS/banana/accounts.conf")" \
    "0 0 smb_password=secret ra_user=alice ra_password=pw1 ra_retroarch_token=tok1 " "RetroArch's login into accounts.conf, the other accounts kept, out of retroarch.cfg"
check "$(cat "$RS/flushed" 2>/dev/null)" "1 1" "accounts.conf flushed with the token while retroarch.cfg still had it"
check "$(ls "$RS/banana")" "accounts.conf" "no accounts.conf.new left"
# the card can't take it: the login stays in retroarch.cfg (it used to be taken out and lost), accounts.conf as it was
ras_cfg; printf 'smb_password=secret\n' > "$RS/banana/accounts.conf"
RS_FSYNC_FAILS=1 ras; rc=$?
check "$rc $(grep -c '^cheevos_\(password\|token\) = ' "$RS/retroarch/retroarch.cfg") $(tr '\n' ' ' < "$RS/banana/accounts.conf")$(ls "$RS/banana" | grep -c new)" \
    "1 2 smb_password=secret 0" "a flush that fails: the login left in retroarch.cfg, accounts.conf untouched, exit 1"
ras_cfg; rm -rf "$RS/banana"
ras; rc=$?
check "$rc $(grep -c '^cheevos_\(password\|token\) = ' "$RS/retroarch/retroarch.cfg")" "1 2" "no banana folder to write in: the login left in retroarch.cfg"
mkdir -p "$RS/banana"
# while the login is left in retroarch.cfg the share is off: one already running is stopped, but not from inside
# share up (which stops itself) and not when all went well
ras_cfg; printf 'smb_password=secret\n' > "$RS/banana/accounts.conf"; : > "$RS/up"; rm -f "$RS/share.log"
RS_SHARE_UP=$RS/up RS_FSYNC_FAILS=1 ras; rc=$?
check "$rc $(cat "$RS/share.log" 2>/dev/null)$( [ -e "$RS/up" ] || echo ' stopped')" "1 share down stopped" "a flush that fails with the share running: the share stopped, exit 1"
ras_cfg; : > "$RS/up"; rm -f "$RS/share.log"
SHARE_LOCKED=1 RS_SHARE_UP=$RS/up RS_FSYNC_FAILS=1 ras; rc=$?
check "$rc $(cat "$RS/share.log" 2>/dev/null)" "1 " "...run from share up itself: no share down from here (share up stops itself)"
ras_cfg; : > "$RS/up"; rm -f "$RS/share.log"
RS_SHARE_UP=$RS/up ras; rc=$?
check "$rc $(cat "$RS/share.log" 2>/dev/null)$( [ -e "$RS/up" ] && echo ' running')" "0  running" "a scrub that worked: the share left running"
rm -f "$RS/up"
# SFTP still on without the SMB server (a ksmbd that died): stopped too
ras_cfg; printf 'smb_password=secret\n' > "$RS/banana/accounts.conf"; echo banana > "$RS/run/sftp/user"; rm -f "$RS/share.log"
RS_FSYNC_FAILS=1 ras; rc=$?
check "$rc $(cat "$RS/share.log" 2>/dev/null)$( [ -e "$RS/run/sftp/user" ] || echo ' stopped')" "1 share down stopped" "a flush that fails with only SFTP on: the share stopped, exit 1"
ras_cfg; printf 'smb_password=secret\n' > "$RS/banana/accounts.conf"; rm -f "$RS/share.log" "$RS/run/sftp/user"
RS_FSYNC_FAILS=1 ras; rc=$?
check "$rc $(cat "$RS/share.log" 2>/dev/null)" "1 " "a flush that fails with no share on: nothing to stop"

echo "share up: fails closed while RetroAchievements' login can't leave retroarch.cfg"
SU=$T/shareup; mkdir -p "$SU/run" "$SU/data" "$SU/libexec" "$SU/bin"
sed -e "s|/run/banana/|$SU/run/|g" -e "s|/data/banana/|$SU/data/|g" -e "s|/usr/libexec/banana/|$SU/libexec/|g" "$L/share" > "$SU/share"
printf '#!/bin/sh\nexit ${SU_SCRUB:-0}\n' > "$SU/libexec/ra-secrets"
printf '#!/bin/sh\necho "ssh $1" >> "%s"\n' "$SU/log" > "$SU/libexec/ssh"
printf '#!/bin/sh\nexit 0\n' > "$SU/bin/modprobe"; cp "$SU/bin/modprobe" "$SU/bin/ksmbd.adduser"
printf '#!/bin/sh\necho "ksmbd.control $*" >> "%s"\nrm -f "%s"\n' "$SU/log" "$SU/run/mountd.up" > "$SU/bin/ksmbd.control"
printf '#!/bin/sh\n[ "$1" = ksmbd.mountd ] && [ -e "%s" ]\n' "$SU/run/mountd.up" > "$SU/bin/pidof"
printf '#!/bin/sh\necho ksmbd.mountd >> "%s"\n: > "%s"\n' "$SU/log" "$SU/run/mountd.up" > "$SU/bin/ksmbd.mountd"
chmod +x "$SU/share" "$SU/libexec/"* "$SU/bin/"*
# share_up <scrub's exit> [running]: share up's exit, what it ran, whether the server runs after it
share_up() {
    rm -f "$SU/log" "$SU/run/mountd.up"; [ -z "$2" ] || : > "$SU/run/mountd.up"
    SHARE_LOCKED=1 SU_SCRUB=$1 PATH="$SU/bin:$PATH" sh "$SU/share" up 2>"$SU/err"
    echo "$? $(tr '\n' ',' < "$SU/log" 2>/dev/null)$( [ -e "$SU/run/mountd.up" ] && echo ' running')"
}
check "$(share_up 0)" "0 ksmbd.mountd,ssh sftp-on, running" "the scrub worked: SMB and SFTP up"
check "$(share_up 1)" "1 ssh sftp-off,ksmbd.control -s," "the scrub failed: nothing started (and whatever was left stopped), exit 1"
check "$(grep -c "file sharing stays off" "$SU/err")" "1" "...and said"
check "$(share_up 1 running)" "1 ssh sftp-off,ksmbd.control -s," "the scrub failed with the share already running: SFTP and SMB stopped, exit 1"
check "$(share_up 0 running)" "0  running" "the scrub worked with the share already running: left as it is"

echo "run-bananads: a zipped game is only kept when it unpacked whole"
fn "$L/nds-unpack" unpack
# a stand-in for unzip: writes the game (cut short and failing with UNZIP_FAIL set, as on a full card)
mkdir -p "$T/bin" "$T/unz"
cat > "$T/bin/unzip" <<'EOF'
#!/bin/sh
while [ $# -gt 0 ]; do case $1 in -d) d=$2; shift ;; -*) ;; *) z=$1 ;; esac; shift; done
mkdir -p "$d/folder"
[ -n "$UNZIP_NOGAME" ] && { echo readme > "$d/folder/readme.txt"; exit 0; }
[ -n "$UNZIP_FAIL" ] && { head -c 100 "$z" > "$d/folder/Game.nds"; echo "unzip: write error" >&2; exit 1; }
cat "$z" > "$d/folder/Game.nds"
EOF
chmod +x "$T/bin/unzip"
head -c 4096 /dev/zero | tr '\0' 'g' > "$T/unz/Game.zip"
un() { (PATH=$T/bin:$PATH; unpack "$T/unz/Game.zip" "$T/unz/cache" "$T/unz/cache/Game.nds" 2>/dev/null; echo "$? $(wc -c 2>/dev/null < "$T/unz/cache/Game.nds" | tr -d ' ') $(ls -A "$T/unz/cache" | tr '\n' ' ')"); }
mkdir -p "$T/unz/cache"; echo old > "$T/unz/cache/Other.nds"
check "$(un)" "0 4096 Game.nds " "unpacked whole: the game, the one unpacked before gone, nothing else left"
check "$(UNZIP_FAIL=1 un)" "2  " "unzip failed (a full card, a damaged zip): no cut-short game kept, 2"
check "$(UNZIP_NOGAME=1 un)" "1  " "a zip with no game in it: 1"
check "$(un)" "0 4096 Game.nds " "...and unpacked again once there is room"
# non-UTF-8 entry name (e.g. CP949 Korean zip from Windows) rejected by exFAT: unzip fails, fallback streams the ROM (#428)
python3 - "$T/unz/Korean.zip" "$T/unz/NoGame.zip" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.writestr("TESTKO.nds", b"K" * 512)
raw = open(sys.argv[1], "rb").read().replace(b"TESTKO.nds", b"\xc5\xd7\xbd\xba\xc6\xae.nds")
open(sys.argv[1], "wb").write(raw)
with zipfile.ZipFile(sys.argv[2], "w") as z:
    z.writestr("TESTKO.txt", b"readme")
raw2 = open(sys.argv[2], "rb").read().replace(b"TESTKO.txt", b"\xc5\xd7\xbd\xba\xc6\xae.txt")
open(sys.argv[2], "wb").write(raw2)
PY
unk() { (PATH=$T/bin:$PATH UNZIP_FAIL=1 unpack "$1" "$T/unz/cache" "$T/unz/cache/Korean.nds" 2>/dev/null; echo "$? $(wc -c 2>/dev/null < "$T/unz/cache/Korean.nds" | tr -d ' ') $(ls -A "$T/unz/cache" | tr '\n' ' ')"); }
check "$(unk "$T/unz/Korean.zip")" "0 512 Korean.nds " "non-UTF-8 zip entry unpacked when unzip fails on exFAT (#428)"
check "$(unk "$T/unz/NoGame.zip")" "1  " "non-UTF-8 zip with no game returns 1 and leaves nothing (#428)"
python3 - "$T/unz/Korean.zip" "$T/unz/BadCrc.zip" <<'PY'
import sys
b = bytearray(open(sys.argv[1], "rb").read())
i = b.index(b"KKKKKKKK")
b[i] ^= 0xff
open(sys.argv[2], "wb").write(b)
PY
check "$(unk "$T/unz/BadCrc.zip")" "2  " "corrupt non-UTF-8 zip fails CRC check with 2 and leaves nothing (#428)"

echo "gba-seed: a GBA save left in saves/ (the Save Mover's, a copy by hand) is the game's when no other system has a game of that name"
fn "$L/gba-seed" flat_gba_save
G=$T/gbacard; mkdir -p "$G/saves" "$G/roms/gba/hacks" "$G/roms/gb" "$G/run/sd2" "$G/sd2/roms/gbc" "$G/sd2/roms/gba"
fg() { (DATA=$G BANANA_RUN=$G/run; flat_gba_save "$1" "$2"); }
: > "$G/roms/gba/Emerald (USA).gba"; echo save > "$G/saves/Emerald (USA).srm"
check "$(fg 'Emerald (USA)' "$G/roms/gba/Emerald (USA).gba")" "$G/saves/Emerald (USA).srm" "the save in saves/, only a GBA game of that name: it"
: > "$G/roms/gba/Emerald (USA).zip"; : > "$G/roms/gba/hacks/Emerald (USA).gba"
check "$(fg 'Emerald (USA)' "$G/roms/gba/hacks/Emerald (USA).gba")" "$G/saves/Emerald (USA).srm" "...also zipped, and one folder down in the GBA's folder"
check "[$(fg 'Fusion' "$G/roms/gba/Fusion.gba")]" "[]" "no save in saves/: nothing"
: > "$G/saves/Empty.srm"; : > "$G/roms/gba/Empty.gba"
check "[$(fg 'Empty' "$G/roms/gba/Empty.gba")]" "[]" "an empty file: nothing"
: > "$G/roms/gba/Tetris.gba"; : > "$G/roms/gb/Tetris.gb"; echo save > "$G/saves/Tetris.srm"
check "[$(fg 'Tetris' "$G/roms/gba/Tetris.gba")]" "[]" "a Game Boy game of that name too: its save may be the Game Boy's, left alone"
: > "$G/roms/gba/Mario [!].gba"; : > "$G/roms/gb/Mario [x].gb"; echo save > "$G/saves/Mario [!].srm"
check "$(fg 'Mario [!]' "$G/roms/gba/Mario [!].gba")" "$G/saves/Mario [!].srm" "brackets in a name are the name's, not a pattern"
echo "$G/sd2/roms" > "$G/run/sd2/roms"; : > "$G/roms/gba/Zelda.gba"; : > "$G/sd2/roms/gbc/Zelda.gbc"; echo save > "$G/saves/Zelda.srm"
check "[$(fg 'Zelda' "$G/roms/gba/Zelda.gba")]" "[]" "a game of that name on the second card, in another system: left alone"
: > "$G/sd2/roms/gba/Golden Sun.gba"; echo save > "$G/saves/Golden Sun.srm"
check "$(fg 'Golden Sun' "$G/sd2/roms/gba/Golden Sun.gba")" "$G/saves/Golden Sun.srm" "a GBA game on the second card: its save in saves/"
# (the seed itself, by the stand-in banana-sync blank of the cases above)
gseed() { PATH="$T/seed/bin:$PATH" BANANA_ROOT=$G BANANA_RUN=$G/run sh "$L/gba-seed" "$1" 2> /dev/null; }
gseed "$G/sd2/roms/gba/Golden Sun.gba"; gseed "$G/roms/gba/Tetris.gba"
check "$(cat "$G/saves/gba/Golden Sun.srm") $(cat "$G/saves/Golden Sun.srm") $([ -e "$G/saves/gba/Tetris.srm" ] || echo none)" "save save none" "the seed copies it to saves/gba, the file staying; another system's is not taken"

echo "run-port: a port on the second card runs with that card's ports at /roms/ports (#235)"
# run-port itself down to where the port's place is settled, on a made-up pair of cards; what it prints then: the
# script it would start, whose PortMaster is in /roms/ports, and what else is there
PC=$T/portcards; SP=$PC/sys/roms/ports; CP=$PC/sd2/roms/ports
mkdir -p "$PC/run/sd2" "$SP/PortMaster" "$SP/own" "$CP/PortMaster" "$CP/game"
echo system > "$SP/PortMaster/which"; echo second > "$CP/PortMaster/which"; : > "$SP/Own.sh"; : > "$CP/Game.sh"
{ sed -n '1,/^unset BANANA_PORT_NS$/p' "$L/run-port" | sed -e "s|^P=/data/roms/ports\$|P=$SP|" -e "s|/run/banana/sd2/roms|$PC/run/sd2/roms|" -e "s|/run/banana/port-pm|$PC/run/port-pm|"
  echo 'echo "$1 $(cat $P/PortMaster/which 2>/dev/null): $(LC_ALL=C ls $P | tr "\n" " ")"'; } > "$PC/run-port"; chmod +x "$PC/run-port"
check "$(grep -c "$PC" "$PC/run-port")" "3" "(the test's copy of run-port has the made-up cards' three paths)"
port() { sh "$PC/run-port" "$1" 2>&1 | tail -n 1; }
check "$(port "$CP/Game.sh")" "$CP/Game.sh system: Own.sh PortMaster own " "no second card named in /run: as before"
echo "$PC/sd2/roms" > "$PC/run/sd2/roms"
check "$(port "$SP/Own.sh")" "$SP/Own.sh system: Own.sh PortMaster own " "a port on this card: as before"
if [ "$(id -u)" = 0 ] && unshare -m true 2>/dev/null; then
    check "$(port "$CP/Game.sh")" "$SP/Game.sh system: Game.sh PortMaster game " "a port on the second card: its script and folder at /roms/ports, this card's PortMaster"
    check "$(LC_ALL=C ls "$SP" | tr '\n' ' ')$(cat "$CP/PortMaster/which")" "Own.sh PortMaster own second" "...for the port alone: both cards as they were afterwards"
    rm -rf "$CP/PortMaster"
    check "$(port "$CP/Game.sh")" "$SP/Game.sh system: Game.sh PortMaster game " "a second card without PortMaster: this card's"
    check "$(ls -A "$CP/PortMaster" | wc -l | tr -d ' ')" "0" "...and nothing of it written to the second card"
    # a second card that can't be written (its switch, a worn card mounted read-only) and has no PortMaster folder:
    # nowhere there to put this card's PortMaster, so the port runs with this card's /roms/ports, all of it
    rm -rf "$CP/PortMaster"; mount --bind "$CP" "$CP" && mount -o remount,ro,bind "$CP"
    check "$(port "$CP/Game.sh")" "$CP/Game.sh system: Own.sh PortMaster own " "a read-only second card without PortMaster: this card's /roms/ports as it is, not the second card's without PortMaster"
    umount "$CP"
    mv "$SP/PortMaster" "$PC/away"; mkdir -p "$CP/PortMaster"; echo second > "$CP/PortMaster/which"
    check "$(port "$CP/Game.sh")" "$SP/Game.sh second: Game.sh PortMaster game " "no PortMaster on this card: the second card's own"
    mv "$PC/away" "$SP/PortMaster"
else
    echo "  skipped: the second card's port itself (root and unshare -m are needed for its mounts)"
    check "$(port "$CP/Game.sh")" "$CP/Game.sh system: Own.sh PortMaster own " "without unshare -m the port still starts, as before"
fi

echo "run-port: zip for ports, as Info-ZIP's (#275)"
# the stand-in run-port puts last on PATH, on the lines ports run (GameMaker ports: zip -r -0 ./game.port ./assets/)
Z=$R/system/rootfs/usr/share/banana/portmaster/bin/zip
check "$(grep -c '^export PATH="$PATH:/usr/share/banana/portmaster/bin"$' "$L/run-port")" "1" "run-port puts the stand-ins' folder last on PATH"
if command -v python3 >/dev/null; then
    ZD=$T/zip; mkdir -p "$ZD/assets/sub" "$ZD/lib"
    echo droid > "$ZD/assets/game.droid"; seq 1 500 > "$ZD/assets/sub/a.bin"; echo y > "$ZD/assets/place all game files here"
    echo so > "$ZD/lib/libyoyo.so"; touch -d 1975-01-01 "$ZD/assets/sub/old"
    # names <archive>: each entry's name, S for stored and D for deflated, and its size
    names() { python3 -I -c 'import sys, zipfile
for i in zipfile.ZipFile(sys.argv[1]).infolist(): print(i.filename, "SD"[i.compress_type != 0], i.file_size)' "$1" | tr '\n' ';'; }
    (cd "$ZD" && python3 "$Z" -q -r -0 ./game.port ./assets/); check "$?" "0" "zip -r -0 ./game.port ./assets/ (a file from 1975 too)"
    check "$(names "$ZD/game.port")" "assets/ S 0;assets/sub/ S 0;assets/game.droid S 6;assets/place all game files here S 2;assets/sub/a.bin S 1892;assets/sub/old S 0;" "...every file and folder under assets/, stored, no ./"
    (cd "$ZD" && python3 "$Z" -q -r ./game.apk ./lib/ && python3 "$Z" -q -r -0 ./game.apk ./game.apk ./assets/ -x "assets/place all game files here" "assets/sub/*")
    check "$(names "$ZD/game.apk")" "lib/ S 0;lib/libyoyo.so D 3;assets/ S 0;assets/game.droid S 6;" "an archive that is there: its entries kept, -x left out (assets/sub/ too, as Info-ZIP), not itself"
    (cd "$ZD/assets" && python3 "$Z" -q -j ../game.apk sub/a.bin); check "$(names "$ZD/game.apk" | tr ';' '\n' | grep -c '^a.bin D 1892$')" "1" "-j: the name alone"
    (cd "$ZD" && python3 "$Z" -q -r none.zip ./nothing 2>/dev/null); check "$?:$([ -e "$ZD/none.zip" ] && echo made)" "12:" "nothing to pack: exit 12 and no archive, as Info-ZIP"
    (cd "$ZD" && python3 "$Z" -FF game.apk --out fixed.zip 2>/dev/null); check "$?" "16" "an option it doesn't know (-FF): exit 16, the archive left alone"
    # a folder that is a link is gone into (Info-ZIP's way without -y), a link back up isn't gone round, a FIFO is left out
    ZL=$T/ziplinks; mkdir -p "$ZL/assets/real" "$ZL/elsewhere"; echo in > "$ZL/elsewhere/f.txt"; echo r > "$ZL/assets/real/r.txt"
    ln -s ../elsewhere "$ZL/assets/dirlink"; ln -s .. "$ZL/assets/real/up"; mkfifo "$ZL/assets/pipe"
    (cd "$ZL" && timeout 20 python3 "$Z" -q -r -0 ./game.port ./assets/ 2>/dev/null); check "$?" "0" "a tree with a linked folder, a link back up and a FIFO: packed, not waited on for ever"
    check "$(names "$ZL/game.port" | tr ';' '\n' | grep -c -e '^assets/dirlink/f.txt S 3$' -e '^assets/real/r.txt S 2$'):$(names "$ZL/game.port" | grep -c -e pipe -e 'up/assets')" "2:0" "...the linked folder's file is in, the FIFO and the way back up aren't"
    # Signal the Python process directly: this shell's background compound command has a wrapper PID.
    ZT=$T/zipterm; mkdir -p "$ZT/assets"; truncate -s 1500M "$ZT/assets/big"; echo old > "$ZT/keep.txt"
    (cd "$ZT" && python3 "$Z" -q game.port keep.txt)
    python3 - "$Z" "$ZT" <<'PY'
import os
import signal
import subprocess
import sys
import time
import zipfile

script, folder = sys.argv[1:]
proc = subprocess.Popen([sys.executable, script, "-q", "-r", "-6", "./game.port", "./assets/"], cwd=folder)
for _ in range(300):
    if any(name.startswith(".zip-") for name in os.listdir(folder)):
        break
    time.sleep(0.1)
else:
    raise AssertionError("temporary archive was not created")
proc.send_signal(signal.SIGTERM)
assert proc.wait() == 128 + signal.SIGTERM
assert not [name for name in os.listdir(folder) if name.startswith(".zip-")]
with zipfile.ZipFile(os.path.join(folder, "game.port")) as archive:
    assert [(item.filename, item.file_size) for item in archive.infolist()] == [("keep.txt", 4)]
PY
    check "$?" "0" "a TERM while it writes leaves no temporary archive and keeps the old one"
    # Deliver TERM after mkstemp creates the file but before it returns the name.
    ZTC=$T/zipterm-create; mkdir "$ZTC"; cp "$ZT/game.port" "$ZTC/game.port"; cp "$ZT/keep.txt" "$ZTC/keep.txt"
    python3 - "$Z" "$ZTC" <<'PY'
import os
import runpy
import signal
import sys
import tempfile
import zipfile

script, folder = sys.argv[1:]
os.chdir(folder)
sys.argv = [script, "-q", "game.port", "keep.txt"]
mkstemp = tempfile.mkstemp

def term_after_create(*args, **kwargs):
    result = mkstemp(*args, **kwargs)
    os.kill(os.getpid(), signal.SIGTERM)
    return result

tempfile.mkstemp = term_after_create
try:
    runpy.run_path(script, run_name="__main__")
except SystemExit as exc:
    assert exc.code == 128 + signal.SIGTERM
else:
    raise AssertionError("TERM did not exit")
assert not [name for name in os.listdir(".") if name.startswith(".zip-")]
with zipfile.ZipFile("game.port") as archive:
    assert [(item.filename, item.file_size) for item in archive.infolist()] == [("keep.txt", 4)]
PY
    check "$?" "0" "TERM during temporary-file creation leaves no temporary archive"
    python3 - "$Z" "$ZTC" <<'PY'
import contextlib
import io
import os
import runpy
import signal
import sys
import tempfile

script, folder = sys.argv[1:]
os.chdir(folder)
sys.argv = [script, "-q", "game.port", "keep.txt"]
mkstemp = tempfile.mkstemp
pthread_sigmask = signal.pthread_sigmask

def run_case(inject, expected):
    tempfile.mkstemp = mkstemp
    signal.pthread_sigmask = pthread_sigmask
    inject()
    stderr = io.StringIO()
    try:
        with contextlib.redirect_stderr(stderr):
            try:
                runpy.run_path(script, run_name="__main__")
            except SystemExit as exc:
                assert exc.code == expected
            else:
                raise AssertionError("injected failure did not exit")
    finally:
        tempfile.mkstemp = mkstemp
        signal.pthread_sigmask = pthread_sigmask
    assert "Traceback" not in stderr.getvalue()
    assert not [name for name in os.listdir(".") if name.startswith(".zip-")]

def fail_mkstemp():
    tempfile.mkstemp = lambda **kwargs: (_ for _ in ()).throw(OSError("injected"))

def term_before_mask():
    def send_term(*args):
        os.kill(os.getpid(), signal.SIGTERM)
        return pthread_sigmask(*args)
    signal.pthread_sigmask = send_term

run_case(fail_mkstemp, 15)
run_case(term_before_mask, 128 + signal.SIGTERM)
PY
    check "$?" "0" "mkstemp failure and TERM before masking keep their exit codes without tracebacks"
else
    echo "  skipped: the zip stand-in (no python3)"
fi

echo "share: a file-sharing server that didn't start is said, exit 1, and SFTP stays off"
SH=$T/share; mkdir -p "$SH/run" "$SH/data" "$SH/libexec" "$SH/bin"
sed -e "s|/run/banana/|$SH/run/|g" -e "s|/data/banana/|$SH/data/|g" -e "s|/usr/libexec/banana/|$SH/libexec/|g" "$L/share" > "$SH/share"
printf '#!/bin/sh\nexit 0\n' > "$SH/libexec/ra-secrets"
printf '#!/bin/sh\necho "$1" >> "%s"\n' "$SH/ssh.log" > "$SH/libexec/ssh"
# ksmbd's programs: the server as SHARE_MOUNTD says (up: it stays, as pidof sees; fails: exit 1; gone: it went
# into the background and ended at once)
printf '#!/bin/sh\nexit 0\n' > "$SH/bin/modprobe"; cp "$SH/bin/modprobe" "$SH/bin/ksmbd.adduser"; cp "$SH/bin/modprobe" "$SH/bin/ksmbd.control"
printf '#!/bin/sh\n[ "$1" = ksmbd.mountd ] && [ -e "%s" ]\n' "$SH/run/mountd.up" > "$SH/bin/pidof"
printf '#!/bin/sh\ncase $SHARE_MOUNTD in fails) exit 1 ;; gone) exit 0 ;; esac\n: > "%s"\n' "$SH/run/mountd.up" > "$SH/bin/ksmbd.mountd"
chmod +x "$SH/libexec/"* "$SH/bin/"*
share_up() { rm -f "$SH/run/mountd.up" "$SH/ssh.log"; SHARE_LOCKED=1 SHARE_MOUNTD=$1 PATH="$SH/bin:$PATH" sh "$SH/share" up 2>"$SH/err"; echo "$? $(tr '\n' ' ' < "$SH/ssh.log" 2>/dev/null)$(grep -c 'did not start' "$SH/err")"; }
check "$(share_up up)" "0 sftp-on 0" "the server up: exit 0, SFTP on"
check "$(share_up fails)" "1 sftp-off 1" "ksmbd.mountd fails: said, exit 1, SFTP off"
check "$(share_up gone)" "1 sftp-off 1" "ksmbd.mountd gone at once: said, exit 1, SFTP off"

echo "run-retroarch: C64 VICE defaults seeded only when missing and preserved on repeat runs"
fn "$L/run-retroarch" c64_resid_fast c64_vice_defaults
O="$T/c64/VICE x64sc/VICE x64sc.opt"; M=$T/c64/marker; V=$T/c64/vice-marker
mkdir -p "$T/c64/VICE x64sc"
printf 'vice_resid_sampling = "interpolation"\nvice_drive_true_emulation = "enabled"\n' > "$O"; rm -f "$M"
c64_resid_fast "$O" "$M"
check "$(tr '\n' '|' < "$O")" 'vice_drive_true_emulation = "enabled"|vice_resid_sampling = "fast"|' "reSID fast migration replaces old sampling while retaining other options"
rm -f "$O" "$M"; c64_resid_fast "$O" "$M"; c64_vice_defaults "$O" "$V"
check "$(tr '\n' '|' < "$O")" 'vice_resid_sampling = "fast"|vice_drive_sound_emulation = "disabled"|vice_autoloadwarp = "enabled"|' "a card with no VICE options gets fast SID, quiet drive and automatic loading warp"
printf 'vice_drive_true_emulation = "enabled"\nvice_drive_sound_emulation = "20%%"\nvice_autoloadwarp = "disabled"\n' > "$O"; rm -f "$V"
c64_vice_defaults "$O" "$V"
check "$(tr '\n' '|' < "$O")" 'vice_drive_true_emulation = "enabled"|vice_drive_sound_emulation = "20%"|vice_autoloadwarp = "disabled"|' "existing stock-valued options remain untouched"
printf 'vice_drive_sound_emulation = "20%%"\n' > "$O"; rm -f "$V"
c64_vice_defaults "$O" "$V"
check "$(tr '\n' '|' < "$O")" 'vice_drive_sound_emulation = "20%"|vice_autoloadwarp = "enabled"|' "a missing option is seeded without changing a present stock-valued option"
printf 'vice_drive_sound_emulation = "50%%"\nvice_autoloadwarp = "disk_mute"\nvice_resid_sampling = "fast"\n' > "$O"; rm -f "$V"
c64_vice_defaults "$O" "$V"
check "$(tr '\n' '|' < "$O")" 'vice_drive_sound_emulation = "50%"|vice_autoloadwarp = "disk_mute"|vice_resid_sampling = "fast"|' "custom VICE options remain intact"
sed -i 's/"fast"/"interpolation"/' "$O"; c64_resid_fast "$O" "$M"
check "$(grep resid "$O")" 'vice_resid_sampling = "interpolation"' "a later reSID choice is kept once seeded"
printf 'vice_drive_sound_emulation = "100%%"\nvice_autoloadwarp = "tape"\n' > "$O"
c64_vice_defaults "$O" "$V"
check "$(tr '\n' '|' < "$O")" 'vice_drive_sound_emulation = "100%"|vice_autoloadwarp = "tape"|' "repeat migration leaves later option changes alone"
test -f "$V" || fail "C64 VICE defaults marker written"

echo "run-retroarch: what a game cut short after RetroArch saved its settings left in retroarch.cfg is put back"
# run-retroarch whole, its paths on a made-up card, the helpers it runs as stand-ins; retroarch a stand-in that notes
# the save folder and state slot it runs with, saves its settings on exit as config_save_on_exit does (the appended
# lines into retroarch.cfg; RA_SET: a line changed in the game), and with RA_CUT kills the launcher before it can put
# anything back (the shutdown's wait up, the power gone)
RR=$T/rr; mkdir -p "$RR/data/banana" "$RR/data/roms/gba" "$RR/data/roms/snes" "$RR/run/banana" "$RR/lx" "$RR/lr" "$RR/etc" "$RR/bin"
cp "$R/system/rootfs/etc/banana/settings.conf" "$R/system/rootfs/etc/banana/retroarch.cfg" "$RR/etc/"
: > "$RR/lr/gpsp_libretro.so"; : > "$RR/lr/snes9x_libretro.so"; : > "$RR/data/roms/gba/Zelda.gba"; : > "$RR/data/roms/snes/Mario.sfc"
echo 'ra_frontend = retroarch' > "$RR/data/banana/settings.conf"
for s in ra-secrets saves-flat gba-seed ra-coreopts board; do printf '#!/bin/sh\nexit 0\n' > "$RR/lx/$s"; done
printf '#!/bin/sh\necho "${2:-off}"\n' > "$RR/lx/shader-look"
printf 'one_panel_dark() { :; }\none_panel_restore() { :; }\n' > "$RR/lx/one-panel"
cat > "$RR/bin/retroarch" <<'EOF'
#!/bin/sh
while [ $# -gt 0 ]; do case $1 in --config) C=$2; shift ;; --appendconfig) A=$2; shift ;; esac; shift; done
all() { cat "$C"; echo "$A" | tr '|' '\n' | while read -r f; do [ -f "$f" ] && cat "$f"; done; }
v() { all | sed -n "s/^$1 = \"\(.*\)\"/\1/p" | tail -n 1; }
echo "$(v savefile_directory) $(v state_slot)" > "$RA_SEEN"
{ all; printf '%s' "$RA_SET"; } | awk -F' = ' 'NF > 1 { if (!($1 in v)) k[n++] = $1; v[$1] = $0 } END { for (i = 0; i < n; i++) print v[k[i]] }' > "$C.ra" && mv "$C.ra" "$C"
# the cut: rr kills the launcher on this marker, as a shutdown's KILL does, while the sleep keeps this process alive
# (never a pid guessed here: $PPID is the caller's shell when a shell in between execs)
[ -n "$RA_CUT" ] && { : > "$RA_CUT_MARK"; sleep 1; }
exit 0
EOF
chmod +x "$RR/lx/"* "$RR/bin/retroarch"
sed -e "s|/data/|$RR/data/|g" -e "s|/run/banana|$RR/run/banana|g" -e "s|/usr/libexec/banana|$RR/lx|g" \
    -e "s|/usr/lib/libretro|$RR/lr|g" -e "s|/etc/banana|$RR/etc|g" "$L/run-retroarch" > "$RR/run-retroarch"
# rr <system> <core> <rom>: one game as banana-ui starts it (no game panel); prints the save folder and slot it ran with.
# With RA_CUT the stand-in retroarch leaves a marker and the launcher, the pid this shell started, is killed before it
# can put anything back
rr() { rm -f "$RR/seen" "$RR/cut"
    BANANA_SYSTEM=$1 BANANA_ROM=$RR/data/roms/$1/$3 RA_SEEN=$RR/seen RA_CUT_MARK=$RR/cut PATH="$RR/bin:$PATH" \
        sh "$RR/run-retroarch" "$2" "$RR/data/roms/$1/$3" >/dev/null 2>&1 &
    rlp=$!
    if [ -n "$RA_CUT" ]; then
        ( while [ ! -e "$RR/cut" ]; do sleep 0.05; done; kill -KILL $rlp 2>/dev/null ) & rkw=$!
    fi
    wait $rlp
    if [ -n "$rkw" ]; then kill $rkw 2>/dev/null; wait $rkw 2>/dev/null; rkw=; fi
    sed "s|$RR||g" "$RR/seen" 2>/dev/null; }
rcfg() { sed -n "s/^$1 = \"\(.*\)\"/\1/p" "$RR/data/retroarch/retroarch.cfg" | tail -n 1 | sed "s|$RR||g"; }
rr snes snes9x Mario.sfc >/dev/null
check "$(rr gba gpsp Zelda.gba | cut -d' ' -f1) $(rcfg savefile_directory)" "/data/saves/gba /data/saves" "a GBA game: saves/gba while it runs, saves/ back after"
RA_CUT=1 rr gba gpsp Zelda.gba >/dev/null
check "$(rcfg savefile_directory)" "/data/saves/gba" "(a GBA game cut short leaves saves/gba in retroarch.cfg)"
check "$(rr snes snes9x Mario.sfc | cut -d' ' -f1) $(rcfg savefile_directory)" "/data/saves /data/saves" "the next game, another system's: its saves in saves/ again"
rr gba gpsp Zelda.gba >/dev/null
check "$(rr snes snes9x Mario.sfc | cut -d' ' -f1)" "/data/saves" "... and after the next GBA game too (it put back saves/, not saves/gba)"
check "$(ls -A "$RR/data/retroarch" | grep -c 'savefile')" "0" "nothing kept after a whole run"
sed -i '/^savefile_directory = /d' "$RR/data/retroarch/retroarch.cfg"; echo "savefile_directory = \"$RR/data/mine\"" >> "$RR/data/retroarch/retroarch.cfg"
RA_CUT=1 rr gba gpsp Zelda.gba >/dev/null
check "$(rr snes snes9x Mario.sfc | cut -d' ' -f1)" "/data/mine" "a save folder of the user's own is the one put back"
sed -i '/^savefile_directory = /d' "$RR/data/retroarch/retroarch.cfg"; echo "savefile_directory = \"$RR/data/saves/gba\"" >> "$RR/data/retroarch/retroarch.cfg"
check "$(rr snes snes9x Mario.sfc | cut -d' ' -f1)" "/data/saves" "a card cut short before this (saves/gba, nothing kept): saves/ back"
# Power off after sleeping: bananad turns RetroArch's slot down to -1 (its automatic one) to save the resume state
sed -i '/^state_slot = /d' "$RR/data/retroarch/retroarch.cfg"; echo 'state_slot = "3"' >> "$RR/data/retroarch/retroarch.cfg"
rr snes snes9x Mario.sfc >/dev/null
RA_SET='state_slot = "-1"' rr snes snes9x Mario.sfc >/dev/null
check "$(rcfg state_slot)" "3" "the automatic slot of bananad's save: the slot 3 from before back after a whole run"
RA_SET='state_slot = "-1"' RA_CUT=1 rr snes snes9x Mario.sfc >/dev/null
check "$(rcfg state_slot)" "-1" "(a run cut short after that save leaves -1 in retroarch.cfg)"
check "$(rr snes snes9x Mario.sfc | cut -d' ' -f2) $(rcfg state_slot)" "3 3" "the next game runs with slot 3 again, and keeps it"
RA_SET='state_slot = "5"' rr snes snes9x Mario.sfc >/dev/null
rr snes snes9x Mario.sfc >/dev/null
RA_SET='state_slot = "-1"' RA_CUT=1 rr snes snes9x Mario.sfc >/dev/null
check "$(rr snes snes9x Mario.sfc | cut -d' ' -f2)" "5" "a slot picked in RetroArch since is the one put back"
rm -f "$RR/data/retroarch/.banana-state-slot"; sed -i 's/^state_slot = .*/state_slot = "-1"/' "$RR/data/retroarch/retroarch.cfg"
check "$(rr snes snes9x Mario.sfc | cut -d' ' -f2)" "0" "a card left at -1 before this (no slot kept): 0, RetroArch's first"
echo "run-ps1: three swapchain images for PCSX-ReARMed (R111); the two the other systems get stay"
# run-ps1 with its paths in a made-up root; run-retroarch is a stand-in that says it was handed over to
P1="$T/ps1"; mkdir -p "$P1/lib" "$P1/bin" "$P1/root/config/PCSX-ReARMed" "$P1/root/config/Snes9x"
: > "$P1/lib/pcsx_rearmed_libretro.so"
printf '#!/bin/sh\necho "run-retroarch $*"\n' > "$P1/bin/run-retroarch"; chmod +x "$P1/bin/run-retroarch"
printf 'video_max_swapchain_images = "2"\n' > "$P1/root/config/Snes9x/Snes9x.cfg"
sed -e "s|/usr/lib/libretro/|$P1/lib/|g" -e "s|/data/retroarch|$P1/root|g" -e "s|/usr/libexec/banana/|$P1/bin/|g" "$L/run-ps1" > "$P1/run-ps1"
PCfg="$P1/root/config/PCSX-ReARMed/PCSX-ReARMed.cfg"
psxrun() { sh "$P1/run-ps1" "$P1/game.chd" 2>/dev/null; }
check "$(psxrun)" "run-retroarch pcsx_rearmed $P1/game.chd" "run-ps1 still hands the game to run-retroarch"
check "$(sed -n 's/^video_max_swapchain_images = //p' "$PCfg")" '"3"' "the PS1 core's override: three images"
check "$(grep -c '^video_max_swapchain_images = ' "$PCfg")" "1" "...once, not again at a second start"
rm -f "$P1/root/.banana-psx-swapchain-1"; sed -i '/^ *video_max_swapchain_images *=/d' "$PCfg"
psxrun >/dev/null
check "$(sed -n 's/^video_max_swapchain_images = //p' "$PCfg")" '"3"' "a card from before this: three, its PS1 defaults already written"
check "$(sed -n 's/^video_max_swapchain_images = //p' "$P1/root/config/Snes9x/Snes9x.cfg")" '"2"' "a non-PS1 core's override: still two"
check "$(sed -n 's/^video_max_swapchain_images = //p' "$R/system/rootfs/etc/banana/retroarch.cfg")" '"2"' "retroarch.cfg, every other system's: still two"
sed -i 's/^video_max_swapchain_images = "3"/video_max_swapchain_images = "2"/' "$PCfg"
psxrun >/dev/null
check "$(sed -n 's/^video_max_swapchain_images = //p' "$PCfg")" '"2"' "a value saved from RetroArch's menu afterwards is kept"
echo "systems.conf: a clock floor for every system whose emulator sleeps on RetroArch's page flips (FinalBurn Neo, PS1)"
# with V-Sync and two swapchain images RetroArch sleeps on every flip; plain schedutil ("balanced") dropped the cores
# to 408-600 MHz in that sleep and frames missed their refresh, so these need "steady" (the floor) or "performance"
floorless=$(awk 'function flush() { if ((run ~ / fbneo / || run ~ /run-ps1/) && perf != "steady" && perf != "performance") print id }
    /^\[/ { flush(); id = $0; run = ""; perf = "" } /^run *=/ { run = $0 } /^perf *=/ { perf = $3 } END { flush() }' \
    "$R/system/rootfs/etc/banana/systems.conf")
check "$floorless" "" "no FinalBurn Neo or PS1 system on a profile without the floor"
check "$(grep -c '^run = .* fbneo \|^run = .*run-ps1' "$R/system/rootfs/etc/banana/systems.conf")" "6" "...of the six there are (arcade, Neo Geo, CPS-1, CPS-2, CPS-3, PS1)"
echo "run-bananafront: the panel at the game's rate for the C64 on the RG DS Plus only"
fn "$L/run-bananafront" match_rate
printf 'Anbernic RG DS Plus\0' > "$T/model-plus"; printf 'Anbernic RG DS\0' > "$T/model-rgds"
check "$(match_rate c64 "$T/model-plus")/$(match_rate c64 "$T/model-rgds")/$(match_rate nes "$T/model-plus")/$(match_rate c64 "$T/none")" "1///" "c64 on the Plus: 1; the RG DS, another system, no model: none"
echo "board: the model this image booted, for a universal card too"
printf 'universal\n' > "$T/board-universal"; printf 'rgds\n' > "$T/board-rgds"
printf 'console=ttyS2 banana.board=rgds-plus root=/dev/mmcblk0p5\n' > "$T/cmdline-plus"
B=$L/board
check "$(BANANA_BOARD=rgds-plus sh "$B" "$T/none" "$T/none" "$T/none")" "rgds-plus" "BANANA_BOARD wins (the tests' override)"
check "$(BANANA_BOARD= sh "$B" "$T/none" "$T/none" "$T/none")" "" "...including an explicit empty one"
check "$(sh "$B" "$T/board-rgds" "$T/model-plus" "$T/none")" "rgds" "a one-board image says rgds, even with another model file"
check "$(sh "$B" "$T/board-universal" "$T/model-plus" "$T/none")" "rgds-plus" "a universal image: the Plus's device-tree model"
check "$(sh "$B" "$T/board-universal" "$T/model-rgds" "$T/none")" "rgds" "...and the original's"
check "$(sh "$B" "$T/board-universal" "$T/none" "$T/cmdline-plus")" "rgds-plus" "no model: banana.board= on the command line"
check "$(sh "$B" "$T/board-universal" "$T/none" "$T/none")" "" "neither: nothing, so callers keep the safe two-stick default"
echo "mod_BananaOS.txt: the RG DS's right stick, not the Plus's phantom one (#337, #344)"
# PortMaster's get_controls as its control.txt has it (2026.10.03): the GUID's lines of the database into the file
# SDL and gptokeyb read (SDL_GAMECONTROLLERCONFIG_FILE), and that file's text in sdl_controllerconfig
PM=$T/pm; mkdir -p "$PM"
PAD='190000004b4800000111000000010000,retrogame_joypad,a:b1,b:b0,back:b8,dpdown:b14,dpleft:b15,dpright:b16,dpup:b13,leftshoulder:b4,leftstick:b11,lefttrigger:b6,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b12,righttrigger:b7,rightx:a2,righty:a3,start:b9,x:b2,y:b3,platform:Linux,'
ONE='190000004b4800000111000000010000,retrogame_joypad,a:b1,b:b0,back:b8,dpdown:b14,dpleft:b15,dpright:b16,dpup:b13,leftshoulder:b4,leftstick:b11,lefttrigger:b6,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b12,righttrigger:b7,start:b9,x:b2,y:b3,platform:Linux,'
OTHER='03000000091200000031000011010000,OpenSimHardware OSH PB Controller,a:b0,b:b1,leftx:a0,lefty:a1,rightx:a2,righty:a3,platform:Linux,'
printf '%s\n%s\n' "$OTHER" "$PAD" > "$PM/gamecontrollerdb.txt"
cat > "$PM/control.txt" <<EOF
SDLDBUSERFILE=$PM/gamecontrollerdb.txt
get_controls() {
  DEVICE="\${1}"; param_device="\${2}"
  export SDL_GAMECONTROLLERCONFIG_FILE="$PM/out.txt"
  if [[ ! -z \${DEVICE} ]]; then grep "\${SDLDBUSERFILE}" -e "\${DEVICE}" > $PM/out.txt; else cp "$PM/gamecontrollerdb.txt" $PM/out.txt; fi
  sdl_controllerconfig="\$(< "\${SDL_GAMECONTROLLERCONFIG_FILE}")"
}
EOF
MOD=$R/system/rootfs/usr/share/banana/portmaster/mod_BananaOS.txt
# a port's script: control.txt, the mod, get_controls with this board; prints the name given, the file's lines, sdl_controllerconfig
pm() { BANANA_BOARD=$1 bash -c '. "$1/control.txt"; . "$2"; get_controls; printf "%s|%s|%s" "$param_device" "$(grep -c . "$SDL_GAMECONTROLLERCONFIG_FILE")" "$sdl_controllerconfig"' pm "$PM" "$MOD"; }
check "$(pm rgds)" "rgds|1|$PAD" "the original RG DS keeps rightx/righty (ABS_RX/RY: its real right stick), in the variable ports export"
check "$(cat "$PM/out.txt")" "$PAD" "...and in the file SDL, PortMaster's menu and gptokeyb read"
check "$(pm rgds-plus)" "rgds|1|$ONE" "the RG DS Plus loses rightx/righty (its empty multiplexer inputs)"
check "$(cat "$PM/out.txt")" "$ONE" "...and the file has no right stick either"
pm rgds-plus >/dev/null
check "$(cat "$PM/out.txt")" "$ONE" "a second get_controls on the Plus changes nothing"
check "$(pm unknown)" "rgds|1|$PAD" "an unknown board keeps the right stick: the safe failure for a real one"
check "$(pm '')" "rgds|1|$PAD" "no board file at all also keeps it"
# a database without the pad's line: the board's full line put in, not nothing
printf '%s\n' "$OTHER" > "$PM/gamecontrollerdb.txt"
check "$(pm rgds)" "rgds|1|$PAD" "no line for the pad on the RG DS: its two-stick line put in"
check "$(pm rgds-plus)" "rgds|1|$ONE" "no line for the pad on the Plus: its one-stick line put in"
printf '%s\n' "$OTHER" > "$PM/gamecontrollerdb.txt"
check "$(pm unknown)" "rgds|1|$PAD" "no line for the pad on an unknown board: the two-stick line"
check "$(cat "$PM/gamecontrollerdb.txt")" "$OTHER" "the database itself is left alone"

echo "ssh: dropbear's pid file is believed only while it names a dropbear"
SS=$T/ssh; mkdir -p "$SS/run" "$SS/bin"
R0=$R D0=$D A0=$A    # (R is this tree elsewhere in this file)
D=$SS/data R=$SS/run/ssh A=$SS/run/sftp PID=$SS/run/dropbear.pid MODE=$SS/run/dropbear.mode
fn "$L/ssh" running
# a dropbear that died, its pid now another program's (here a sleep)
sleep 30 & other=$!
echo "$other" > "$PID"
check "$(running && echo running || echo gone)" "gone" "a pid file naming another program: no server running"
# ...which a change (SSH switched off, the share's SFTP off) used to kill as the old server
echo r > "$MODE"
( fn "$L/ssh" sync; sync )
check "$(kill -0 "$other" 2>/dev/null && echo alive)" "alive" "...and that program is left alone"
kill "$other" 2>/dev/null
# a dropbear (a program by that name) in the pid file: running
cp "$(sleepbin)" "$SS/bin/dropbear"
"$SS/bin/dropbear" 30 & db=$!
for i in 1 2 3 4 5 6 7 8 9 10; do [ "$(cat /proc/$db/comm 2>/dev/null)" = dropbear ] && break; sleep 0.1; done
echo "$db" > "$PID"
check "$(running && echo running || echo gone)" "running" "the pid file's dropbear: running"
kill "$db" 2>/dev/null
: > "$PID"
check "$(running && echo running || echo gone)" "gone" "an empty pid file: none"
R=$R0 D=$D0 A=$A0; unset PID MODE

echo "run-retroarch: the RG DS's right stick, the Plus and N64 without it"
fn "$L/run-retroarch" joypad_dir
check "$(joypad_dir rgds nes)" "/usr/share/libretro/autoconfig" "the RG DS's pad profile has its right stick"
check "$(joypad_dir rgds-plus nes)" "/usr/share/libretro/autoconfig-one-stick" "the Plus's profile leaves the empty axes unbound"
check "$(joypad_dir rgds n64)" "/usr/share/libretro/autoconfig-one-stick" "N64 keeps its C buttons on R2 + A/B/X/Y"
check "$(joypad_dir unknown nes)" "/usr/share/libretro/autoconfig" "an unknown board keeps the right stick"
JP=$R/buildroot/package/retroarch/retrogame_joypad.cfg
check "$(grep '^input_r_[xy]_.*_axis' "$JP" | tr '\n' ' ')" 'input_r_x_minus_axis = "-2" input_r_x_plus_axis = "+2" input_r_y_minus_axis = "-3" input_r_y_plus_axis = "+3" ' "the RG DS's bind has ABS_RX/RY on the right-stick axes"
check "$(sed -e '/^input_r_x_/d' -e '/^input_r_y_/d' "$JP" | grep -c '^input_r_[xy]_.*_axis')" "0" "the generated Plus/N64 profile has no right axes"
check "$(sed -e '/^input_r_x_/d' -e '/^input_r_y_/d' "$JP" | grep -c '^input_l_[xy]_')" "4" "...and keeps the left stick"

echo "run-3ds: a kit's game starts even when BananaOS's program or the launcher's form doesn't fit (0.6.0)"
# run-3ds with its program folders on a made-up card; the programs are stand-ins that say who ran and how it ended
P3=$T/3ds; K3="$P3/roms/Pocket Native"; ID3=0004000000055D00
mkdir -p "$P3/builtin" "$K3/pocket-native/games/$ID3" "$P3/data/cache"
: > "$K3/pocket-native/games/$ID3/title.so"
printf '#!/bin/sh\necho builtin >> "%s/ran"\n[ -n "$BUILTIN_OLD" ] && { echo "could not load title.so, it was built for version 8 of the interface, this is 7, interpreting everything"; exec sleep 30; }\n[ -n "$BUILTIN_PLAY" ] && exec sleep 30\nexit ${BUILTIN_EXIT:-0}\n' "$P3" > "$P3/builtin/pocket-native"
printf '#!/bin/sh\necho kit >> "%s/ran"; exit 0\n' "$P3" > "$K3/pocket-native/pocket-native"
chmod +x "$P3/builtin/pocket-native" "$K3/pocket-native/pocket-native"
sed -e "s|/data/store/apps/pocketnative|$P3/store|g" -e "s|/usr/share/pocket-native|$P3/builtin|g" -e "s|/data/cache/|$P3/data/cache/|g" \
    -e "s|/data/home|$P3|g" "$L/run-3ds" > "$P3/run-3ds"
check "$(grep -c "$P3" "$P3/run-3ds")" "9" "(the test's copy of run-3ds has the made-up card's paths)"
r3() { rm -f "$P3/ran"; sh "$P3/run-3ds" "$1" >/dev/null 2>&1; echo "$?:$(tr '\n' ' ' < "$P3/ran" 2>/dev/null)"; }
printf '#!/bin/sh\nexec "$(dirname "$0")/pocket-native/run.sh" %s\n' "$ID3" > "$K3/Game.sh"
check "$(r3 "$K3/Game.sh")" "0:builtin " "the kit's launcher: BananaOS's program, as before"
# upstream Store binary (no titles/ or power.sh in store dir): falls back to kit's titles/ and built-in power.sh
mkdir -p "$P3/store" "$K3/pocket-native/titles"
printf '#!/bin/sh\necho "store|$POCKET_NATIVE_TITLES|$POCKET_NATIVE_POWER" >> "%s/ran"; exit 0\n' "$P3" > "$P3/store/pocket-native"
printf '#!/bin/sh\necho "power:$1" >> "%s/ran"\n' "$P3" > "$P3/builtin/power.sh"
chmod +x "$P3/store/pocket-native" "$P3/builtin/power.sh"
check "$(r3 "$K3/Game.sh")" "0:store|$K3/pocket-native/titles|$P3/builtin/power.sh power:normal " "upstream Store binary falls back to kit titles/ and built-in power.sh"
rm -rf "$P3/store" "$P3/builtin/power.sh" "$K3/pocket-native/titles"
mv "$P3/builtin" "$P3/builtin.away"
check "$(r3 "$K3/Game.sh")" "0:kit " "no program in BananaOS (the RG DS before 0.6.0): the kit's own, from a folder with a space in its name"
mv "$P3/builtin.away" "$P3/builtin"
check "$(BUILTIN_EXIT=1 r3 "$K3/Game.sh")" "0:builtin kit " "BananaOS's program stops at the start: the kit's own program runs the game"
T3=$(date +%s)
check "$(BUILTIN_OLD=1 r3 "$K3/Game.sh")" "0:builtin kit " "BananaOS's program older than the kit's game goes on interpreting (#386): stopped, the kit's own runs it"
check "$(( $(date +%s) - T3 < 10 ))" "1" "... within the first seconds, not when the game ends"
check "$(grep -c 'of the interface' "$K3/pocket-native/games/$ID3/data/log-builtin.txt")" "1" "... BananaOS's program's log kept (log-builtin.txt)"
# a quit from outside within the first seconds (TERM to the launcher, as a shutdown or bananad sends it)
r3q() { rm -f "$P3/ran"; BUILTIN_PLAY=1 sh "$P3/run-3ds" "$K3/Game.sh" >/dev/null 2>&1 & q=$!; sleep 1; kill -TERM $q; wait $q
    echo "$?:$(tr '\n' ' ' < "$P3/ran" 2>/dev/null)"; }
check "$(r3q)" "143:builtin " "a shutdown's TERM in the first 10 s ends the game: not started again with the kit's program"
printf '#!/bin/sh\necho launcher >> "%s/ran"\n' "$P3" > "$K3/Other.sh"
check "$(r3 "$K3/Other.sh")" "0:launcher " "a launcher run-3ds doesn't read: run as the kit wrote it, as the ports folder does"
printf '#!/bin/sh\necho launcher >> "%s/ran"\nexec "$(dirname "$0")/pocket-native/run.sh" 0004000000099900\n' "$P3" > "$K3/Gone.sh"
check "$(r3 "$K3/Gone.sh" | cut -d: -f2)" "launcher " "a game not in the kit's games folder: its launcher as it is too"

echo "run-store-app: an app that ends with Mali's driver loaded gets Panfrost back for the menu (EasyPSP, 0.6.0)"
SA=$T/sapp; mkdir -p "$SA/bin" "$SA/mod" "$SA/app"
printf '#!/bin/sh\necho "rmmod $*" >> "%s/log"; rmdir "%s/mod/$1"\n' "$SA" "$SA" > "$SA/bin/rmmod"
printf '#!/bin/sh\necho "modprobe $*" >> "%s/log"; mkdir "%s/mod/$1"\n' "$SA" "$SA" > "$SA/bin/modprobe"
chmod +x "$SA/bin/rmmod" "$SA/bin/modprobe"
sa() { rm -f "$SA/log"; printf '%s\n' "$1" > "$SA/app/App.sh"
    PATH="$SA/bin:$PATH" BANANA_SYS_MODULE="$SA/mod" sh "$L/run-store-app" "$SA/app/App.sh" >/dev/null 2>&1
    echo "$(tr '\n' ' ' 2>/dev/null < "$SA/log")|$(LC_ALL=C ls "$SA/mod" | tr '\n' ' ')"; }
mkdir -p "$SA/mod/panfrost"
check "$(sa 'exit 0')" "|panfrost " "an app that leaves Panfrost alone: nothing done"
check "$(sa "rmdir '$SA/mod/panfrost'; mkdir '$SA/mod/mali_kbase'")" "rmmod mali_kbase modprobe panfrost |panfrost " "an app gone with Mali's driver loaded: Panfrost back"
check "$(sa "rmdir '$SA/mod/panfrost'; mkdir '$SA/mod/mali_kbase'; rmdir '$SA/mod/mali_kbase'; mkdir '$SA/mod/panfrost'")" "|panfrost " "an app that swapped back itself: nothing done"

echo "run-store-app: noswap guard is scoped to BananaBrowser, blocks .banana_swapfile writes, and cleans stale swapfiles safely"
NS=$T/noswap; UD=$NS/data/roms/ports/BananaBrowser/userdata
mkdir -p "$UD" "$NS/app"
printf 'keep=1\n' > "$UD/settings.ini"
printf 'stale' > "$UD/.banana_swapfile"
# 1) Non-BananaBrowser Store app: PATH untouched, BananaBrowser stale swapfile untouched
cat > "$NS/app/OtherApp.sh" << EOF
#!/bin/sh
case ":\$PATH:" in
    *:"$NSB":*|*:"$NSB/":*) exit 30 ;;
esac
exit 0
EOF
BANANA_SYS_MODULE="$SA/mod" BANANA_DATA="$NS/data" BANANA_PROC_SWAPS="$NS/no-swaps" BANANA_NOSWAP_BIN="$NSB" \
    sh "$L/run-store-app" "$NS/app/OtherApp.sh" >/dev/null 2>&1
check "$?:$([ -f "$UD/.banana_swapfile" ] && echo present || echo gone)" \
    "0:present" "noswap kernel: non-BananaBrowser Store app gets untouched PATH and does not touch BananaBrowser userdata"
# 2) BananaBrowser on kernel without /proc/swaps (including trailing slash on BANANA_NOSWAP_BIN):
#    stale swapfile removed before launch, fallocate/dd to .banana_swapfile blocked,
#    similarly named foo.banana_swapfile and normal dd still work without recursion, unrelated userdata untouched.
cat > "$NS/app/BananaBrowser.sh" << EOF
#!/bin/sh
[ ! -e "$UD/.banana_swapfile" ] || exit 10
fallocate -l 1M "$UD/.banana_swapfile" 2>/dev/null && exit 11
dd if=/dev/zero of="$UD/.banana_swapfile" bs=1K count=4 2>/dev/null && exit 12
dd if=/dev/zero of="$UD/foo.banana_swapfile" bs=1K count=1 2>/dev/null || exit 14
dd if=/dev/zero of="$UD/normal.bin" bs=1K count=1 2>/dev/null || exit 13
exit 0
EOF
BANANA_SYS_MODULE="$SA/mod" BANANA_DATA="$NS/data" BANANA_PROC_SWAPS="$NS/no-swaps" BANANA_NOSWAP_BIN="$NSB/" \
    sh "$L/run-store-app" "$NS/app/BananaBrowser.sh" >/dev/null 2>&1
check "$?:$([ -e "$UD/.banana_swapfile" ] && echo present || echo gone):$([ -s "$UD/normal.bin" ] && echo ok || echo bad):$([ -s "$UD/foo.banana_swapfile" ] && echo ok || echo bad):$(cat "$UD/settings.ini")" \
    "0:gone:ok:ok:keep=1" "noswap kernel: BananaBrowser stale swapfile cleared, exact .banana_swapfile blocked, trailing-slash PATH safe"
rm -f "$UD/normal.bin" "$UD/foo.banana_swapfile"
# 3) Interrupted BananaBrowser launch leaving a swapfile behind: post-exit cleanup removes only .banana_swapfile
mkdir -p "$NS/kill"
cat > "$NS/kill/BananaBrowser.sh" << EOF
#!/bin/sh
printf 'partial' > "$UD/.banana_swapfile"
kill -KILL \$\$
EOF
BANANA_SYS_MODULE="$SA/mod" BANANA_DATA="$NS/data" BANANA_PROC_SWAPS="$NS/no-swaps" BANANA_NOSWAP_BIN="$NSB" \
    sh "$L/run-store-app" "$NS/kill/BananaBrowser.sh" >/dev/null 2>&1
check "$([ -e "$UD/.banana_swapfile" ] && echo present || echo gone):$(cat "$UD/settings.ini")" \
    "gone:keep=1" "noswap kernel: post-exit cleanup clears stale swapfile after SIGKILL without touching userdata"
# 4) Symlink named .banana_swapfile or symlinked parent dir is never followed/removed
ln -s "$UD/settings.ini" "$UD/.banana_swapfile"
mkdir -p "$NS/noop"
printf '#!/bin/sh\nexit 0\n' > "$NS/noop/BananaBrowser.sh"
BANANA_SYS_MODULE="$SA/mod" BANANA_DATA="$NS/data" BANANA_PROC_SWAPS="$NS/no-swaps" BANANA_NOSWAP_BIN="$NSB" \
    sh "$L/run-store-app" "$NS/noop/BananaBrowser.sh" >/dev/null 2>&1
check "$([ -L "$UD/.banana_swapfile" ] && echo link || echo gone):$(cat "$UD/settings.ini")" \
    "link:keep=1" "noswap kernel: symlink named .banana_swapfile is not followed or deleted"
rm -f "$UD/.banana_swapfile"
NS_VICTIM=$NS/victim
mkdir -p "$NS_VICTIM" "$NS/data2/roms/ports/BananaBrowser"
printf 'keep-victim\n' > "$NS_VICTIM/.banana_swapfile"
ln -s "$NS_VICTIM" "$NS/data2/roms/ports/BananaBrowser/userdata"
BANANA_SYS_MODULE="$SA/mod" BANANA_DATA="$NS/data2" BANANA_PROC_SWAPS="$NS/no-swaps" BANANA_NOSWAP_BIN="$NSB" \
    sh "$L/run-store-app" "$NS/noop/BananaBrowser.sh" >/dev/null 2>&1
check "$(cat "$NS_VICTIM/.banana_swapfile" 2>/dev/null || echo gone)" \
    "keep-victim" "noswap kernel: symlinked parent directory is not traversed for swapfile deletion"
# 5) Kernel WITH /proc/swaps: zero interference, dd creates .banana_swapfile and run-store-app leaves it alone
printf 'Filename\tType\tSize\tUsed\tPriority\n' > "$NS/swaps"
mkdir -p "$NS/withswap"
cat > "$NS/withswap/BananaBrowser.sh" << EOF
#!/bin/sh
dd if=/dev/zero of="$UD/.banana_swapfile" bs=1K count=4 2>/dev/null || exit 20
exit 0
EOF
BANANA_SYS_MODULE="$SA/mod" BANANA_DATA="$NS/data" BANANA_PROC_SWAPS="$NS/swaps" BANANA_NOSWAP_BIN="$NSB" \
    sh "$L/run-store-app" "$NS/withswap/BananaBrowser.sh" >/dev/null 2>&1
check "$?:$([ -s "$UD/.banana_swapfile" ] && echo present || echo gone)" \
    "0:present" "swap-enabled kernel: no interference with swapfile creation"
rm -f "$UD/.banana_swapfile"
echo "run-pokedaisy: both panels for a PokeDaisy with a second screen, the top one alone for one without (#370)"
# run-pokedaisy itself on a made-up card (its /data/ there, a one-panel that says what it was asked), with a stand-in
# pokedaisy-linux that writes down what SDL and PokeDaisy would get
PD=$T/pd; mkdir -p "$PD/data" "$PD/app"
printf 'one_panel_dark() { echo "dark $1" >> "%s/log"; }\none_panel_restore() { echo restore >> "%s/log"; }\n' \
    "$PD" "$PD" > "$PD/one-panel"
# (the image's own build, /usr/lib/pokedaisy, is $PD/lib: there only when a check puts it there)
sed -e "s|/usr/libexec/banana/one-panel|$PD/one-panel|" -e "s|/data/|$PD/data/|g" -e "s|/usr/lib/pokedaisy|$PD/lib|g" \
    "$L/run-pokedaisy" > "$PD/run-pokedaisy"
check "$(grep -c "$PD" "$PD/run-pokedaisy")" "$(grep -c '/data/\|one-panel$\|/usr/lib/pokedaisy' "$L/run-pokedaisy")" \
    "(the test's copy of run-pokedaisy has the made-up card's paths)"
# stand <folder> <a line in its pokedaisy-linux>: a stand-in that writes down what SDL and PokeDaisy would get (video
# driver, panels, second screen, its own folder); it reads the second screen's name without spelling it
stand() { mkdir -p "$1"
    { echo '#!/bin/sh'; echo "# $2"
      echo 'S=$(env | sed -n "s/^POCKET_SEC[A-Z_]*=//p")'
      echo "echo \"\${SDL_VIDEODRIVER:-kmsdrm} \${SDL_BANANA_PANELS:--} \${S:--} \${0%/*}\" >> '$PD/log'"; } > "$1/pokedaisy-linux"
    chmod +x "$1/pokedaisy-linux"; }
# pd <a line in the release's pokedaisy-linux> [what the launcher is given]: what the stand-in in $PD/app got and what
# the panels were asked, the launcher's exit first, the folders as app and lib
pd() { rm -f "$PD/log"; stand "$PD/app" "$1"
    (unset SDL_VIDEODRIVER SDL_BANANA_PANELS POCKET_SECOND_SCREEN; sh "$PD/run-pokedaisy" "${2-$PD/app}")
    echo "$?:$(tr '\n' ',' < "$PD/log" | sed "s|$PD/||g")"; }
check "$(pd 'PokeDaisy 1.7.0')" "0:dark top,kmsdrm - - app,restore," \
    "a release without a second screen (the Store's 1.7.0): the top panel, the bottom dark, as before"
check "$(pd 'POCKET_SECOND_SCREEN=below|right')" "0:offscreen stack below app,restore," \
    "a release with it: one window over both panels, stacked, the companion below, no panel dark"
# the image's own build (buildroot/package/pokedaisy), with the second screen
stand "$PD/lib" 'PokeDaisy 1.7.0, POCKET_SECOND_SCREEN=below|right'
check "$(pd 'PokeDaisy 1.7.0')" "0:offscreen stack below lib,restore," \
    "the image has its own: the Store's 1.7.0 entry runs the image's, on both panels"
check "$(pd 'PokeDaisy 1.7.0' "$PD/share/PokeDaisy.app")" "0:offscreen stack below lib,restore," \
    "... and so does its tile (its PokeDaisy.app, not a folder)"
check "$(pd 'PokeDaisy 1.7.0' '')" "0:offscreen stack below lib,restore," "... and nothing given"
check "$(pd 'PokeDaisy 1.8.0, POCKET_SECOND_SCREEN=below|right')" "0:offscreen stack below app,restore," \
    "a release from the Store that has the second screen itself (a newer one): the Store's"
rm -r "$PD/lib"
eval "$(grep '^two_screens() {' "$L/run-pokedaisy")"
check "$(two_screens "$T/none" && echo yes || echo no)" "no" "no pokedaisy-linux at all: not two screens"

echo "shader-look: Shader's look per system, Display appropriate by the system's display in systems.conf (#273)"
SL=$T/sl; mkdir -p "$SL/data/banana" "$SL/run"
# look <ra_shader> <system> [merged list]: the look shader-look gives, against the image's own systems.conf and
# settings.conf (BANANA_ETC) and a made-up card
look() { printf 'ra_shader = %s\n' "$1" > "$SL/data/banana/settings.conf"
    BANANA_ROOT=$SL/data BANANA_ETC=$R/system/rootfs/etc/banana BANANA_SYSTEMS=${3:-$SL/run/none} sh "$L/shader-look" "$2"; }
check "$(look lcd snes) $(look crt gba) $(look sharp nes) $(look off gb)" "lcd crt sharp off" "one look for every system, as before"
check "$(look auto gba) $(look auto gbc) $(look auto gb)" "lcd lcd lcd" "Display appropriate: the Game Boys get the LCD"
check "$(look auto nes) $(look auto snes) $(look auto megadrive) $(look auto psx) $(look auto n64)" "crt crt crt crt crt" "... the consoles the CRT"
check "$(look auto pico-8) $(look auto nosuch) $(look auto '')" "off off off" "... a system with no display (or none) nothing"
check "$(look bogus snes)" "off" "a value Settings doesn't have: off"
: > "$SL/data/banana/settings.conf"
check "$(BANANA_ROOT=$SL/data BANANA_ETC=$R/system/rootfs/etc/banana BANANA_SYSTEMS=$SL/run/none sh "$L/shader-look" gba)" "off" "no line on the card: the template's off"
# the merged list the menu writes, with a card's [system] changes: its display wins, read as banana-ui reads it
printf '[gba]\ndisplay = handheld\n\n[ PCEngine ]\n  DISPLAY =  Console \n\n[snes]\ndisplay = console\ndisplay = handheld\n' > "$SL/run/systems.conf"
check "$(look auto pcengine "$SL/run/systems.conf") $(look auto snes "$SL/run/systems.conf")" "crt lcd" "a card's own system and display (any case, spaces, the later line)"
check "$(look auto megadrive "$SL/run/systems.conf")" "off" "the merged list is the one read: a system it leaves without display gets none"

echo "rcK: a game still running 6 s after SIGTERM is killed before the card is unmounted (#477)"
# the wait and kill step of rcK on its own (no game.pid: only the by-name path), with stand-ins for pidof, killall and
# sleep: "stuck" keeps the programs listed until a KILL; "polite" lets them go on the first TERM; "ticks" counts the waits
RK=$T/rcK; mkdir -p "$RK/bin"
sed -n '/^\[ -n "\$G" \] && kill -TERM -/,/^fi$/p' "$R/system/rootfs/etc/init.d/rcK" | sed 's,/dev/kmsg,/dev/null,' > "$RK/step.sh"
check "$(grep -c 'killall -KILL' "$RK/step.sh")" "1" "(the test itself: rcK's step is found, with its kill)"
printf '#!/bin/sh\n[ -e "$RK/alive" ] && echo "${RK_PID:-4001}"\n' > "$RK/bin/pidof"
printf '#!/bin/sh\necho "$*" >> "$RK/calls"\ncase $1 in -KILL) rm -f "$RK/alive" ;; esac\n' > "$RK/bin/killall"
printf '#!/bin/sh\necho t >> "$RK/ticks"\n[ -e "$RK/after" ] && [ "$(wc -l < "$RK/ticks")" -ge "$(cat "$RK/after")" ] && rm -f "$RK/alive"\nexit 0\n' > "$RK/bin/sleep"
chmod +x "$RK/bin/pidof" "$RK/bin/killall" "$RK/bin/sleep"
rk() { rm -f "$RK/calls" "$RK/ticks" "$RK/stuck" "$RK/alive" "$RK/after"; : > "$RK/alive"; [ "$1" = stuck ] && : > "$RK/stuck"
    [ "$1" = slow ] && { : > "$RK/stuck"; echo "$2" > "$RK/after"; }
    # (the programs found by name get kill, a function here: it says what went where, and lets them go on a TERM)
    RK=$RK PATH="$RK/bin:$PATH" sh -c 'G=; kill() { echo "kill $*" >> "$RK/calls"; [ "$1" = -TERM ] && [ ! -e "$RK/stuck" ] && rm -f "$RK/alive"; return 0; }
        sleep() { "$RK/bin/sleep" "$@"; }; . "$RK/step.sh"'; tr '\n' ';' < "$RK/calls" | sed 's/banana-ui retroarch drastic//g' | tr -s ' '; }
check "$(rk stuck)" "-TERM banana-ui banana-sync;kill -TERM 4001;-KILL ;" "a game ignoring SIGTERM is killed (and the sync, which has its own 10 s, is not)"
check "$(cat "$RK/ticks" 2>/dev/null | wc -l | tr -d ' ')" "61" "...after the 6 s of waiting (60 tenths), and a last 0.2 s for the card to be let go"
check "$(rk polite)" "-TERM banana-ui banana-sync;kill -TERM 4001;" "a game that goes on SIGTERM is not killed"
check "$(cat "$RK/ticks" 2>/dev/null | wc -l | tr -d ' ')" "0" "...and nothing is waited for once it is gone"
# SuperDrastic's save: it goes on its own 5 s after the TERM (50 tenths), so no KILL, and the wait ends as it goes, not at
# the 6 s; one still there at 6 s (a hang) is killed, the wait having run its whole 60 tenths
check "$(rk slow 50)" "-TERM banana-ui banana-sync;kill -TERM 4001;" "a game saving for 5 s and then going is not killed"
check "$(cat "$RK/ticks" 2>/dev/null | wc -l | tr -d ' ')" "50" "...and the shutdown goes on the moment it has gone, not at 6 s"
check "$(rk slow 59)" "-TERM banana-ui banana-sync;kill -TERM 4001;" "a game going just inside the 6 s is not killed"
check "$(rk slow 70)" "-TERM banana-ui banana-sync;kill -TERM 4001;-KILL ;" "a game still there at 6 s is killed"
check "$(cat "$RK/ticks" 2>/dev/null | wc -l | tr -d ' ')" "61" "...after the whole 6 s"
# a game outside those names (a port, PPSSPP, BananaDS) is only known by its process group, G, from game.pid: still
# there (kill -0 says yes) with no program by those names left, it gets the KILL to the group; gone, it gets nothing
rm -f "$RK/calls" "$RK/ticks" "$RK/alive"
RK=$RK PATH="$RK/bin:$PATH" sh -c 'G=4242; kill() { echo "kill $*" >> "$RK/calls"; return 0; }; sleep() { "$RK/bin/sleep" "$@"; }; . "$RK/step.sh"'
check "$(grep -c '^kill -KILL -4242$' "$RK/calls")" "1" "a game known by its process group only, still running, is killed through the group"
rm -f "$RK/calls" "$RK/ticks" "$RK/alive"
RK=$RK PATH="$RK/bin:$PATH" sh -c 'G=4242; kill() { echo "kill $*" >> "$RK/calls"; return 1; }; sleep() { "$RK/bin/sleep" "$@"; }; . "$RK/step.sh"'
check "$(grep -c 'KILL' "$RK/calls")" "0" "...and one that has already gone is left alone"
# the game's own programs are not TERMed a second time by name (#477): SuperDrastic's launcher answers each TERM with
# a SIGUSR1 to DraStic, and the second quits it at once, mid-save. One in the group game.pid names (G) got the
# group's TERM; one outside it (a menu's DraStic, say) gets its own
setsid sleep 30 & ING=$!; sleep 30 & OUTG=$!; sleep 0.2
rm -f "$RK/calls" "$RK/ticks" "$RK/alive"; : > "$RK/alive"
RK=$RK RK_PID="$ING $OUTG" PATH="$RK/bin:$PATH" sh -c 'G='$ING'; kill() { echo "kill $*" >> "$RK/calls"; [ "$1" = -0 ] && return 1; return 0; }; sleep() { "$RK/bin/sleep" "$@"; }; . "$RK/step.sh"'
check "$(grep -c "^kill -TERM -$ING\$" "$RK/calls") $(grep -c "^kill -TERM $OUTG\$" "$RK/calls") $(grep -c "^kill -TERM $ING\$" "$RK/calls")" "1 1 0" "the group got its TERM, the one outside it got its own, the one in it got no second"
kill $ING $OUTG 2>/dev/null; wait 2>/dev/null
# the shutdown's deadlines agree (#477): bananad waits for the game's launcher as long as rcK does (so rcK's KILL never
# comes before bananad has told nds-saves, and a game bananad gave up on is already killed when rcK looks), and that
# is longer than the 5 s run-drastic's launcher holds back its second TERM
bd=$(sed -n 's/.*for (int i = 0; i < \([0-9]*\) && kill(game, 0) == 0; i++) usleep(100000);.*/\1/p' "$R/system/bananad/bananad.c")
rc=$(sed -n 's/^while \[ \$i -lt \([0-9]*\) \]; do$/\1/p' "$R/system/rootfs/etc/init.d/rcK" | head -1)
hold=$(sed -n "s/.*trap 'sleep \([0-9]*\); kill -TERM.*/\1/p" "$L/run-drastic" | head -1)
check "$bd" "$rc" "bananad's wait for the game is rcK's (tenths of a second)"
[ -n "$hold" ] && [ $((hold * 10)) -lt "${bd:-0}" ]; check "$?" "0" "...and longer than the launcher's hold of $hold s"

echo "launchers: the wait after a trap ends when wait says the game is not a child (bash 5.3's kill -0 spin)"
# each launcher's loop on its own, with kill and wait as functions: kill -0 answers yes for the first 1000 asks (a pid
# bash 5.3 still lets kill see after wait has collected it), wait answers 127; a loop that doesn't stop on that spins
# until the 1000th ask. The status variable (S, R or RC) holds the first wait's, which the loop must not overwrite.
for l in run-3ds run-bananafront run-drastic run-easy run-gw run-pokedaisy run-port run-psp run-retroarch run-store-app; do
    loop=$(grep -h '^[[:space:]]*while kill -0 \$[A-Z]* 2>/dev/null; do wait' "$L/$l" | head -1)
    [ -n "$loop" ] || { check "no loop" "a loop in $l" "(the test itself: $l's wait loop is found)"; continue; }
    sv=$(echo "$loop" | sed 's/.*[; ]\([A-Z]*\)=\$W; done.*/\1/')
    got=$( n=0 S=7 R=7 RC=7 P=1 PID=1 C=1
        kill() { n=$((n + 1)); [ $n -lt 1000 ]; }
        wait() { return 127; }
        eval "$loop"; eval "echo \$n \$$sv" )
    check "$got" "1 7" "$l: a wait saying 127 ends the loop after one kill -0, the game's status kept"
    got=$( n=0 S=7 R=7 RC=7 P=1 PID=1 C=1
        kill() { n=$((n + 1)); [ $n -lt 3 ]; }
        wait() { return 9; }
        eval "$loop"; eval "echo \$n \$$sv" )
    check "$got" "3 9" "$l: a real status from a later wait is kept, the loop going on while the game runs"
done

echo "run-easy: a Dreamcast or PSP game starts in EasyCast / EasyPSP on the card, and Panfrost is back afterwards"
# run-easy itself against a made-up card, kernel module folder and backlights; python3, curl, rmmod, modprobe and the
# emulator are stand-ins first on PATH that write what they were asked into $EZ/log
EZ=$T/easy; mkdir -p "$EZ/bin" "$EZ/data" "$EZ/run" "$EZ/mod/panfrost" "$EZ/bl/backlight0" "$EZ/bl/backlight1"
echo 0 > "$EZ/bl/backlight0/bl_power"; echo 0 > "$EZ/bl/backlight1/bl_power"
cat > "$EZ/bin/python3" <<EOF2
#!/bin/sh
echo "python3 \$* async=\${EASYCAST_ASYNC_PRESENT:-}" >> "$EZ/log"
[ -f "$EZ/py-does" ] && . "$EZ/py-does"
exit \$(cat "$EZ/py-status" 2>/dev/null || echo 0)
EOF2
cat > "$EZ/bin/rmmod" <<EOF2
#!/bin/sh
echo "rmmod \$*" >> "$EZ/log"; rmdir "$EZ/mod/\$1"
EOF2
cat > "$EZ/bin/modprobe" <<EOF2
#!/bin/sh
echo "modprobe \$*" >> "$EZ/log"; mkdir "$EZ/mod/\$1"
EOF2
cat > "$EZ/bin/curl" <<EOF2
#!/bin/sh
echo "curl \$*" >> "$EZ/log"
[ -f "$EZ/installer" ] || exit 6
while [ \$# -gt 1 ]; do [ "\$1" = -o ] && cp "$EZ/installer" "\$2"; shift; done
EOF2
chmod +x "$EZ/bin/"*
easy() { PATH="$EZ/bin:$PATH" RUN_EASY_DATA="$EZ/data" RUN_EASY_RUN="$EZ/run" RUN_EASY_MODULES="$EZ/mod" RUN_EASY_BACKLIGHT="$EZ/bl" \
    RUN_EASY_BOARD="${EZBOARD-rgds-plus}" RUN_EASY_URL=https://example.invalid sh "$L/run-easy" "$@" 2>"$EZ/err"; echo $?; }
ezlog() { tr '\n' '|' < "$EZ/log" 2>/dev/null; : > "$EZ/log"; }
: > "$EZ/log"
check "$(easy nothing /g.chd)" "2" "a name that is neither: refused"
check "$(EZBOARD=rgds easy easycast /g.chd) [$(ezlog)]" "1 []" "on the RG DS: not started, nothing fetched (the RG DS Plus only)"
check "$(EZBOARD= easy easypsp /g.iso) [$(ezlog)]" "1 []" "a handheld U-Boot didn't name: neither"
printf '#!/bin/sh\necho "psp $*" >> "%s/log"\n' "$EZ" > "$EZ/psp"; chmod +x "$EZ/psp"
check "$(RUN_EASY_PSP=$EZ/psp EZBOARD=rgds easy easypsp /g.iso) [$(ezlog)]" "0 [psp /g.iso|]" "on the RG DS: a PSP game in the image's PPSSPP (run-psp)"
check "$(RUN_EASY_PSP=/nonexistent EZBOARD=rgds easy easypsp /g.iso) [$(ezlog)]" "1 []" "on the RG DS with no PPSSPP: not started"
# installed: current's version, else previous'
mkdir -p "$EZ/data/easycast/runtime/0.2.8" "$EZ/data/easycast/runtime/0.2.7"
: > "$EZ/data/easycast/runtime/0.2.8/run.py"; : > "$EZ/data/easycast/runtime/0.2.7/run.py"
echo 0.2.8 > "$EZ/data/easycast/current"; echo 0.2.7 > "$EZ/data/easycast/previous"
check "$(easy easycast "/roms/dreamcast/A Game (USA).chd") [$(ezlog)]" "0 [python3 $EZ/data/easycast/runtime/0.2.8/run.py /roms/dreamcast/A Game (USA).chd async=1|]" "EasyCast: its current version's run.py with the game, and its tile's EASYCAST_ASYNC_PRESENT"
rm "$EZ/data/easycast/runtime/0.2.8/run.py"
check "$(easy easycast /g.chd) [$(ezlog)]" "0 [python3 $EZ/data/easycast/runtime/0.2.7/run.py /g.chd async=1|]" "current's version gone: the previous one"
echo ../../x > "$EZ/data/easycast/current"; mkdir -p "$EZ/data/x"; : > "$EZ/data/x/run.py"
check "$(easy easycast /g.chd) [$(ezlog)]" "0 [python3 $EZ/data/easycast/runtime/0.2.7/run.py /g.chd async=1|]" "a current that names a path: not followed"
echo 7 > "$EZ/py-status"
check "$(easy easycast /g.chd)" "7" "the emulator's exit status is run-easy's"; : > "$EZ/log"; rm "$EZ/py-status"
# the drivers afterwards
echo "rmdir '$EZ/mod/panfrost'; mkdir '$EZ/mod/mali_kbase'; echo 4 > '$EZ/bl/backlight0/bl_power'" > "$EZ/py-does"
check "$(easy easycast /g.chd) [$(ezlog)] $(ls "$EZ/mod") $(cat "$EZ/bl/backlight0/bl_power")$(cat "$EZ/bl/backlight1/bl_power")" \
    "0 [python3 $EZ/data/easycast/runtime/0.2.7/run.py /g.chd async=1|rmmod mali_kbase|modprobe panfrost|] panfrost 00" \
    "a run.py that ended with the Mali module in and a panel dark: the module out, Panfrost back, the panel lit"
rm "$EZ/py-does"
check "$(easy easycast /g.chd) [$(ezlog)]" "0 [python3 $EZ/data/easycast/runtime/0.2.7/run.py /g.chd async=1|]" "a game that ended as it should: no module touched"
# a TERM (the menu's quit, a shutdown) goes to the emulator, not to run.py: run.py lives to put Panfrost back
cp "$(sleepbin)" "$EZ/bin/PPSSPPSDL"
mkdir -p "$EZ/data/easypsp/runtime/0.0.1"; : > "$EZ/data/easypsp/runtime/0.0.1/run.py"; echo 0.0.1 > "$EZ/data/easypsp/current"
echo "rmdir '$EZ/mod/panfrost'; mkdir '$EZ/mod/mali_kbase'; '$EZ/bin/PPSSPPSDL' 30; echo \"emulator ended \$?\" >> '$EZ/log'; rmdir '$EZ/mod/mali_kbase'; mkdir '$EZ/mod/panfrost'" > "$EZ/py-does"
( PATH="$EZ/bin:$PATH" RUN_EASY_DATA="$EZ/data" RUN_EASY_RUN="$EZ/run" RUN_EASY_MODULES="$EZ/mod" RUN_EASY_BACKLIGHT="$EZ/bl" \
    RUN_EASY_BOARD=rgds-plus sh "$L/run-easy" easypsp /g.iso 2>"$EZ/err" & echo $! > "$EZ/pid"; wait )  &
for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do [ -d "$EZ/mod/mali_kbase" ] && break; sleep 0.1; done
t0=$(date +%s); kill -TERM "$(cat "$EZ/pid")"; wait
check "$([ $(( $(date +%s) - t0 )) -lt 10 ] && echo soon) [$(ezlog)] $(ls "$EZ/mod")" \
    "soon [python3 $EZ/data/easypsp/runtime/0.0.1/run.py /g.iso async=|emulator ended 143|] panfrost" \
    "EasyPSP, a TERM while the game runs: the emulator ends, run.py goes on and puts Panfrost back itself"
rm "$EZ/py-does"
# not on the card: its installer from the latest release, run, then the game
rm -rf "$EZ/data/easypsp"
check "$(easy easypsp /g.iso) [$(ezlog | sed 's/curl .* -o [^ ]* /curl /')] $(ls "$EZ/run" | wc -l | tr -d ' ')" \
    "1 [curl https://example.invalid/easypsp/releases/latest/download/Install-EasyPSP.sh|] 0" "not installed and no network: not started, nothing left in /run"
printf '<html>Not Found</html>\n' > "$EZ/installer"
check "$(easy easypsp /g.iso) $(ls "$EZ/run" | wc -l | tr -d ' ')" "1 0" "a page instead of the installer: not run"; : > "$EZ/log"
printf '#!/bin/sh\necho "installer ran" >> "%s/log"\n' "$EZ" > "$EZ/installer"
check "$(easy easypsp /g.iso) $(ls "$EZ/run" | wc -l | tr -d ' ')" "1 0" "an installer that installed nothing: no game started"; : > "$EZ/log"
printf '#!/bin/sh\necho "installer ran" >> "%s/log"\nmkdir -p "%s/data/easypsp/runtime/0.0.1"; : > "%s/data/easypsp/runtime/0.0.1/run.py"; echo 0.0.1 > "%s/data/easypsp/current"\n' "$EZ" "$EZ" "$EZ" "$EZ" > "$EZ/installer"
check "$(easy easypsp /g.iso) [$(ezlog | sed 's/curl .* -o [^ ]* /curl /')] $(ls "$EZ/run" | wc -l | tr -d ' ')" \
    "0 [curl https://example.invalid/easypsp/releases/latest/download/Install-EasyPSP.sh|installer ran|python3 $EZ/data/easypsp/runtime/0.0.1/run.py /g.iso async=|] 0" \
    "not installed: the installer fetched and run, then the game in what it installed"
# a TERM while the installer runs (the menu's quit, a shutdown): the installer ends with it, no game is started
rm -rf "$EZ/data/easypsp"; : > "$EZ/log"
printf '#!/bin/sh\necho "installer ran" >> "%s/log"\nsleep 30\necho "installer went on" >> "%s/log"\n' "$EZ" "$EZ" > "$EZ/installer"
( PATH="$EZ/bin:$PATH" RUN_EASY_DATA="$EZ/data" RUN_EASY_RUN="$EZ/run" RUN_EASY_MODULES="$EZ/mod" RUN_EASY_BACKLIGHT="$EZ/bl" \
    RUN_EASY_BOARD=rgds-plus RUN_EASY_URL=https://example.invalid sh "$L/run-easy" easypsp /g.iso 2>"$EZ/err" & echo $! > "$EZ/pid"; wait $!; echo $? > "$EZ/rc" )  &
for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do grep -q "installer ran" "$EZ/log" 2>/dev/null && break; sleep 0.1; done
t0=$(date +%s); kill -TERM "$(cat "$EZ/pid")"; wait; sleep 0.3
check "$(cat "$EZ/rc") $([ $(( $(date +%s) - t0 )) -lt 10 ] && echo soon) [$(ezlog | sed 's/curl .* -o [^ ]* /curl /')] $(ls "$EZ/run" | wc -l | tr -d ' ') $(ps -eo args | grep -c "[s]h $EZ/run/Install-EasyPSP.sh")" \
    "1 soon [curl https://example.invalid/easypsp/releases/latest/download/Install-EasyPSP.sh|installer ran|] 0 0" \
    "a TERM while the installer runs: the installer ended, its file gone from /run, no game started"
# the shelf
SC=$R/system/rootfs/etc/banana/systems.conf
sysrun() { sed -n "/^\[$1\]/,/^\[/{s/^run = //p}" "$SC"; }
check "$(sysrun psp) / $(sysrun dreamcast)" "/usr/libexec/banana/run-easy easypsp %ROM% / /usr/libexec/banana/run-easy easycast %ROM%" "systems.conf: the PSP's games to EasyPSP, the Dreamcast's to EasyCast"

echo "launchers-test: $passed passed, $failed failed"
[ $failed = 0 ]
