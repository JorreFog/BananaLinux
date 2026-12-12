#!/bin/sh
# A Banana card image booted in QEMU: the whole system from the kernel to the menu, with no handheld. The VM is
# QEMU's "virt" machine with the card on a PCI SDHCI (so it is mmcblk0, as on the RG DS: the first boot makes the
# data partition on it), two 640x480 panels on a virtio GPU, a virtio keyboard and tablet for the buttons and the
# touchscreen, and the serial console carrying the boot's progress and the menu's log (banana.console=1).
#
#   tools/qemu-boot.sh <banana-*.img[.gz]> [out dir]       the boot test (below); exit 0 when everything passed
#   tools/qemu-boot.sh <banana-*.img[.gz]> --interactive   a window with the two panels: arrows, Enter = A,
#                                                          Backspace = B, X, Y, PgUp/PgDn = L/R, S = Start, Tab = Select
#
# The test: a first boot (the data partition made, the menu on both panels, screenshots, a shutdown from the
# settings), a game copied onto the card, a second boot (the library, the game started and ended, the menu back,
# a shutdown), then the card's logs/boot.txt. Needs qemu-system-aarch64, qemu-img, mtools, python3, sfdisk and
# root (or sudo; without either, udisks: udisksctl) for mounting the card's exFAT partition. QEMU runs the ARM
# code by translation: a boot takes a minute or two on a PC.
set -e
IMG=$1; OUT=${2:-qemu-out}
[ -n "$IMG" ] && [ -f "$IMG" ] || { echo "usage: $0 <banana-*.img[.gz]> [out dir | --interactive]" >&2; exit 2; }
HERE=$(cd "$(dirname "$0")/.." && pwd)
MODE=test; [ "$OUT" = --interactive ] && { MODE=interactive; OUT=qemu-out; }
. "$HERE/tools/qemu-lib.sh"
# an update package made from the system on the card itself (version qemu-test), as the build makes them
make_update() {    # make_update <dir>
    U=$1/banana-$BOARD-qemu-test.update; rm -rf "$U"; mkdir -p "$U"
    mcopy -n -o -i "$CARD@@$BOOT_AT" ::/a/Image "$U/Image"
    DTBS=; for d in $(mdir -i "$CARD@@$BOOT_AT" -b ::/a/ | grep -i '\.dtb$'); do
        d=${d##*/}; DTBS="$DTBS $d"; mcopy -n -o -i "$CARD@@$BOOT_AT" "::/a/$d" "$U/$d"
    done
    # the squashfs out of slot a, its size from its superblock (bytes_used, 8 bytes at offset 40)
    off=$(part_offset 2)
    size=$(python3 -c "import struct, sys; f = open(sys.argv[1], 'rb'); f.seek($off + 40); print(struct.unpack('<Q', f.read(8))[0])" "$CARD")
    dd if="$CARD" of="$U/rootfs.squashfs" bs=1M iflag=skip_bytes,count_bytes skip=$off count=$size status=none
    printf '1\n' > "$U/boot-confirm"    # the system in slot a has one: the update is a trial
    echo qemu-test > "$U/VERSION"; echo "$BOARD" > "$U/board"
    (cd "$U" && sha256sum Image $DTBS rootfs.squashfs boot-confirm > sha256sums)
    tar -C "$1" -cf "$U.tar" "$(basename "$U")"; rm -rf "$U"
    ls -la "$U.tar" | awk '{print $5, $9}'
}

if [ $MODE = interactive ]; then
    run_qemu -display gtk -serial stdio
    exit $?
fi

# measuring, over the VM's SSH: what the system costs from inside: memory, the menu's and bananad's own, how idle the
# CPUs are
measure() {     # measure <name>: the VM's resources, into $OUT/resources-<name>.txt and the log
    wait_ssh "$1" || return 1
    vm 'sh -s' > "$OUT/resources-$1.txt" <<'VM'
echo "--- memory (kB): total, used by everything, available, free, cached"
awk '/^MemTotal/{t=$2} /^MemAvailable/{a=$2} /^MemFree/{f=$2} /^Cached/{c=$2} END{printf "total %d  used %d  available %d  free %d  cached %d\n", t, t-a, a, f, c}' /proc/meminfo
echo "--- each program's own memory (RSS, kB)"
for p in /proc/[0-9]*; do n=$(cat $p/comm 2>/dev/null); r=$(awk '/^VmRSS/{print $2}' $p/status 2>/dev/null); [ -n "$r" ] && printf '%8d %s\n' "$r" "$n"; done | sort -rn | head -n 8
echo "--- the CPUs over 5 s: idle share"
read c u n s i rest < /proc/stat; sleep 5; read c u2 n2 s2 i2 rest < /proc/stat
echo "idle $(( (i2 - i) * 100 / ((u2 + n2 + s2 + i2) - (u + n + s + i)) ))%  (user+nice+sys $(( (u2 + n2 + s2) - (u + n + s) )) ticks, idle $(( i2 - i )) ticks)"
echo "--- the root, the modules, uptime"
df -h / | tail -n 1 | awk '{print "root " $2 " (" $3 " used)"}'
cut -d' ' -f1,2 /proc/modules | tr '\n' ' '; echo
awk '{print "uptime " $1 " s"}' /proc/uptime
VM
    sed 's/^/    /' "$OUT/resources-$1.txt"
}

# ---- the test ------------------------------------------------------------------------------------------------

echo "1. the first boot: the data partition made, the menu, a shutdown"
boot first
grep -q "rcS: data partition ready" "$OUT/serial.log" && ok "the data partition was made and mounted" || bad "no data partition"
grep -q "panels 640x480" "$OUT/serial.log" && ok "both panels opened at 640x480" || bad "the panels didn't open"
grep -q "banana-ui: first-time setup" "$OUT/serial.log" && ok "the first-time setup opened" || bad "no first-time setup on the first boot"
finish_setup first
key s; sleep 1; shot first-settings; key backspace; sleep 0.5
shutdown_from_settings first
add_game() {    # a DS game and a GBA one, so both launchers run (DraStic's and RetroArch's); SSH for measuring
    enable_ssh
    mkdir -p "$DATA/roms/nds" "$DATA/roms/gba"
    head -c 65536 /dev/zero > "$DATA/roms/nds/Boot Test.nds"
    head -c 65536 /dev/zero > "$DATA/roms/gba/Boot Test Advance.gba"
    ls "$DATA/banana/" | tr '\n' ' '; echo
    [ -f "$DATA/banana/README.txt" ] && ok "the card has its folders and README" || bad "no README on the card"
    [ -f "$DATA/banana/setup-done" ] && ok "the setup is remembered on the card" || bad "no setup-done on the card"
}
with_data add_game

echo "2. the second boot: the library, a DS game and a GBA game started and ended, the menu back, a shutdown"
boot second
grep -q "rcS: data partition ready" "$OUT/serial.log" && ok "the data partition mounted again" || bad "no data partition the second time"
grep -q "banana-ui: first-time setup" "$OUT/serial.log" && bad "the first-time setup opened again" || ok "no setup the second time"
sleep 5; measure second-menu
HAVE_BANANADS=0; vm test -x /usr/bin/bananads 2>/dev/null && HAVE_BANANADS=1
key ret; sleep 1; shot second-library
grep -q "Boot Test" "$OUT/serial.log" || true
key ret            # the ready screen: the cartridge goes in and the game starts
wait_for "starting nds" 30 "the game was started (run-nds)"
# DraStic keeps running even on the empty test ROM (it used to exit only because it was never copied onto the card).
# The VM's keyboard isn't the pad SuperDrastic's F + Start reads, so the game is stopped as a shutdown stops it: a TERM
# to it (SuperDrastic's runner saves a resume state first, within 5 s)
sleep 10; shot second-game
vm 'read G _ < /run/banana/game.pid; kill -TERM $G' || true
wait_for "game ended" 60 "a TERM ended the DS game and the menu took the panels back"
sleep 2; shot second-after-game
# the GBA shelf (RetroArch's launcher): home, the next system, its library, its game
key backspace right ret; sleep 1; shot second-gba
key ret
wait_for "starting gba" 30 "the GBA game was started (run-retroarch)"
for i in $(seq 120); do [ "$(grep -c 'game ended' "$OUT/serial.log")" -ge 2 ] && break; sleep 0.5; done
[ "$(grep -c 'game ended' "$OUT/serial.log")" -ge 2 ] && ok "the GBA game ended and the menu came back" || bad "the GBA game didn't end within 60 s"
sleep 2
shutdown_from_settings second

# BananaDS, when the image has it: a DS homebrew ROM (tools/test-roms/ds2dtest.nds, the 2D engines' test from
# BananaDS's tests/ds2dtest) as the only DS game, the emulator chosen in the settings, started from the menu: both
# screens on both panels through its KMS frontend, then F + Start quits it (with its resume state) and the menu comes
# back. In QEMU the virtio GPU's planes can't scale, so the frames are scaled by the CPU (logged as such).
ROM=$HERE/tools/test-roms/ds2dtest.nds
if [ $HAVE_BANANADS = 1 ] && [ -f "$ROM" ]; then
    echo "2b. BananaDS: a DS game from the menu on both panels by KMS, F + Start to quit"
    prep_bananads() {
        rm -f "$DATA/roms/nds/"*.nds
        cp "$ROM" "$DATA/roms/nds/BananaDS Test.nds"
        sed -i '/^nds_emulator/d; /^quick_resume/d' "$DATA/banana/settings.conf" 2>/dev/null || true
        # Quick resume (off by default) on, so quitting writes the resume state checked below
        printf 'nds_emulator = bananads\nquick_resume = on\n' >> "$DATA/banana/settings.conf"
        echo "BANANADS_KMS_STATS=30" > "$DATA/banana/bananads.env"
    }
    with_data prep_bananads
    boot bananads
    # the row starts on Recently played (the DS and GBA games of the second boot), the DS next
    key right ret; sleep 1
    key ret
    wait_for "starting nds" 30 "the DS game was started (run-nds, BananaDS chosen)"
    sleep 20; shot bananads-game
    measure bananads-game
    grep -q " bananads$" "$OUT/resources-bananads-game.txt" && ok "BananaDS is running" || bad "no bananads process during the game"
    key f1-s
    wait_for "game ended" 60 "F + Start quit BananaDS and the menu took the panels back"
    sleep 2; shot bananads-after
    shutdown_from_settings bananads
    check_bananads() {
        L=$DATA/banana/logs/bananads/bananads.log
        echo "--- logs/bananads/bananads.log"; grep "^\[kms\]\|^\[cpugov\]\|BananaDS" "$L" 2>/dev/null | head -n 12 | sed 's/^/    /'
        grep -q "\[kms\] .* top, .* bottom" "$L" 2>/dev/null && ok "BananaDS opened both panels" || bad "BananaDS didn't open the panels"
        grep -q "\[kms\] .* frames shown in" "$L" 2>/dev/null && ok "BananaDS put frames on the panels" || bad "no frames shown by BananaDS"
        ls "$DATA/states/nds/"*resume* > /dev/null 2>&1 && ok "BananaDS wrote its resume state on quitting" || bad "no resume state after quitting"
    }
    with_data check_bananads
else
    echo "2b. BananaDS: not in this image (or no test ROM): skipped"
fi

echo "3. an update: the package applied from the settings, the next boot runs the other slot"
add_update() { mkdir -p "$DATA/banana/updates"; make_update "$DATA/banana/updates"; }
with_data add_update
boot third
grep -q "rcS: slot a booted" "$OUT/serial.log" && ok "the third boot ran slot a" || bad "the third boot didn't say it ran slot a"
# Start > System (L from the first group) > Updates (its third row since System was reorganised: Language,
# Time zone, Updates) > the package, then its confirmation (the rest as on main)
key s pgup ret down down ret ret; sleep 1; shot third-updates; key up ret ret
wait_for "written to slot b" 300 "the update was written to slot b and checked"
sleep 2; shot third-updated
key ret            # Restart
for i in $(seq 120); do kill -0 $QEMU 2>/dev/null || break; sleep 0.5; done
kill -0 $QEMU 2>/dev/null && { bad "no restart after the update"; kill $QEMU; } || ok "restarted after the update"
wait $QEMU 2>/dev/null || true
boot fourth
grep -q "rcS: slot b booted" "$OUT/serial.log" && ok "the fourth boot ran slot b: the update" || bad "the fourth boot didn't say it ran slot b"
shot fourth-menu
if mtype -i "$CARD@@$BOOT_AT" ::/trial >/dev/null 2>&1; then
    bad "the fourth boot's menu didn't confirm the update (trial still on the card)"
else
    ok "the fourth boot's menu confirmed the update (trial cleared)"
fi
# Start > System > Updates (its third row since System was reorganised) > Previous version (Up: its last row) >
# A twice: back to slot a from the next boot
key s pgup ret down down ret up ret ret
for i in $(seq 120); do kill -0 $QEMU 2>/dev/null || break; sleep 0.5; done
kill -0 $QEMU 2>/dev/null && { bad "no restart from Previous version"; kill $QEMU; } || ok "restarted from Previous version"
wait $QEMU 2>/dev/null || true
boot fifth
grep -q "rcS: slot a booted" "$OUT/serial.log" && ok "the fifth boot ran slot a again: the version before the update" || bad "the fifth boot didn't say it ran slot a"
if mtype -i "$CARD@@$BOOT_AT" ::/trial >/dev/null 2>&1; then
    bad "the fifth boot's menu didn't confirm the version before the update (trial still on the card)"
else
    ok "the fifth boot's menu confirmed the version before the update (trial cleared)"
fi
shutdown_from_settings fifth
show_logs() {
    echo "--- the card's logs/boot.txt"; cat "$DATA/banana/logs/boot.txt" 2>/dev/null || true
    [ -f "$DATA/banana/logs/boot.txt" ] && ok "logs/boot.txt written" || bad "no logs/boot.txt"
    for f in boot-progress.txt boot-progress.1.txt; do
        [ -s "$DATA/banana/logs/$f" ] && ok "logs/$f written" || bad "no logs/$f"
    done
    grep -q "boot complete: the menu is up" "$DATA/banana/logs/boot-progress.txt" 2>/dev/null &&
        ok "logs/boot-progress.txt says the menu came up" || bad "logs/boot-progress.txt doesn't say the menu came up"
    ls "$DATA/banana/logs/" | tr '\n' ' '; echo
    echo "--- logs/updates.log"; cat "$DATA/banana/logs/updates.log" 2>/dev/null || echo "(none)"
}
with_data show_logs
echo "qemu boot test: $pass passed, $fail failed ($OUT)"
[ $fail = 0 ]
