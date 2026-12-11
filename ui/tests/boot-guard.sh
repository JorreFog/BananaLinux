#!/bin/bash
# The boot guard (#90, #91) against made-up cards: /boot with extlinux.conf and the two slots, /run/banana with the
# running slot, /data with its logs. Every case gets its own tree (BOOTGUARD_ROOT); the restart is a script that
# records how it was asked for (BOOTGUARD_REBOOT), so nothing here reboots or touches the host's files.
# a shell that exports coreutils as functions (some CI sandboxes do) would shadow the fake mv below; the image's
# busybox ash has no such functions, and neither does CI's sh
unset -f mv 2>/dev/null || :
HERE=$(cd "$(dirname "$0")/.." && pwd)
GUARD=$HERE/../system/rootfs/usr/libexec/banana/boot-guard
OUT=${OUT:-$HERE/tests/out}/boot-guard
fails=0
bad() { echo "FAIL boot-guard: $*"; fails=$((fails + 1)); }

card() {   # card <case>: slot a running, both slots with a kernel, an update's marker in both, logs and pstore
    F=$OUT/$1; rm -rf "${F:?}"
    mkdir -p "$F"/{boot/extlinux,boot/a,boot/b,run/banana,data/banana/logs,proc,sys/fs/pstore,dev,bin}
    sed 's/@DTB@/rk3568-anbernic-rg-ds-plus/g' "$HERE/../buildroot/board/rgds/extlinux.conf.in" > "$F/boot/extlinux/extlinux.conf"
    grep -q '^DEFAULT a$' "$F/boot/extlinux/extlinux.conf" || sed -i 's/^DEFAULT .*/DEFAULT a/' "$F/boot/extlinux/extlinux.conf"
    for s in a b; do
        echo "kernel-$s" > "$F/boot/$s/Image"
        echo "dtb-$s" > "$F/boot/$s/rk3568-anbernic-rg-ds-plus.dtb"
        printf '1\n' > "$F/boot/$s/boot-confirm"
    done
    echo a > "$F/run/banana/slot"
    printf '#!/bin/sh\necho "$1" >> %s/rebooted\n' "$F" > "$F/reboot"; chmod +x "$F/reboot"
}
onb() {    # onb <case>: the trial slot b is the one running now, as after an update (extlinux's DEFAULT b)
    echo b > "$OUT/$1/run/banana/slot"
    sed -i 's/^DEFAULT .*/DEFAULT b/' "$OUT/$1/boot/extlinux/extlinux.conf"
}
run() {    # run <case> early|progress: the guard in that tree, its restart recorded in <case>/rebooted
    F=$OUT/$1; shift
    env PATH="$F/bin:$PATH" BOOTGUARD_ROOT="$F" BOOTGUARD_WAIT="${WAIT:-2}" BOOTGUARD_REBOOT="$F/reboot" \
        BOOTGUARD_CHARGE_MAX="${CHARGE_MAX:-21600}" \
        sh "$GUARD" "$@" >/dev/null 2>&1
}
trial() { cat "$OUT/$1/boot/trial" 2>/dev/null; }
dflt() { sed -n 's/^DEFAULT *//p' "$OUT/$1/boot/extlinux/extlinux.conf" | head -n 1; }
wait_gone() {   # wait_gone <file>
    i=0; while [ -e "$1" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done; [ ! -e "$1" ]
}
wait_line() {   # wait_line <file> <text>
    i=0; while [ $i -lt 50 ]; do grep -q "$2" "$1" 2>/dev/null && return 0; sleep 0.1; i=$((i + 1)); done; return 1
}

# 1. no trial: nothing happens, no restart
card none; run none early
[ -e "$OUT/none/rebooted" ] && bad "none: a boot without a trial restarted"
[ -e "$OUT/none/run/banana/boot-times" ] && bad "none: a boot without a trial wrote a guard line"

# 2. a trial file that can't be read (a cut-off write) or names the same slot twice: ignored and removed, no rollback
card junk; printf 'b\n' > "$OUT/junk/boot/trial"
run junk early
[ -e "$OUT/junk/boot/trial" ] && bad "junk: a trial file that doesn't name two slots was kept"
[ -e "$OUT/junk/rebooted" ] && bad "junk: a broken trial file restarted the device"
grep -q "ignoring a trial file that doesn't name two slots" "$OUT/junk/run/banana/boot-times" ||
    bad "junk: the guard didn't say it ignored the file"
card same; printf 'a a 0\n' > "$OUT/same/boot/trial"
run same early
[ -e "$OUT/same/boot/trial" ] && bad "same: a trial for the slot it is already on was kept"
[ -e "$OUT/same/rebooted" ] && bad "same: a trial for the slot it is already on restarted the device"

# 3. the other slot running (DEFAULT changed by hand, or the trial's own rollback): the trial is stale and goes
card other; onb other; printf 'a b 0\n' > "$OUT/other/boot/trial"
run other early
[ -e "$OUT/other/boot/trial" ] && bad "other: another slot's trial was kept"
[ -e "$OUT/other/rebooted" ] && bad "other: another slot's trial restarted the device"

# 4. a first start: the start is recorded, and the menu coming up keeps the slot and clears the trial
card keep; onb keep; printf 'b a 0\n' > "$OUT/keep/boot/trial"
run keep early
[ "$(trial keep)" = "b a 1" ] || bad "keep: the first start recorded '$(trial keep)', not 'b a 1'"
grep -q "slot b on trial: back to slot a if the menu isn't up in 2 s" "$OUT/keep/run/banana/boot-times" ||
    bad "keep: the guard didn't say what it is waiting for"
touch "$OUT/keep/run/banana/boot-ok"
run keep wait b a
[ -e "$OUT/keep/boot/trial" ] && bad "keep: the menu came up but the trial stayed"
grep -q "slot b started: kept" "$OUT/keep/run/banana/boot-times" || bad "keep: the guard didn't record that the menu came up"
[ -e "$OUT/keep/rebooted" ] && bad "keep: a system that reached its menu was rolled back"
[ -e "$OUT/keep/boot/rolled-back" ] && bad "keep: a system that reached its menu got a rollback note"

# 5. a switch of slots made while the trial waits (the trial now names another slot): boot-ok doesn't clear that one
card changed; onb changed; printf 'b a 0\n' > "$OUT/changed/boot/trial"
run changed early
printf 'a b 1\n' > "$OUT/changed/boot/trial"
touch "$OUT/changed/run/banana/boot-ok"
run changed wait b a
grep -q "slot b started: kept (the trial mark changed)" "$OUT/changed/run/banana/boot-times" ||
    bad "changed: the guard didn't notice the trial was replaced"
[ "$(trial changed)" = "a b 1" ] || bad "changed: the newer trial was cleared by the older start: '$(trial changed)'"
[ -e "$OUT/changed/rebooted" ] && bad "changed: a switch made during the wait was undone"

# 5b. the trial is cleared while the wait runs (a switch, or the next start's early pass): the wait doesn't roll back
card cleared; onb cleared; printf 'b a 0\n' > "$OUT/cleared/boot/trial"
run cleared early
rm -f "$OUT/cleared/boot/trial"
WAIT=1 run cleared wait b a
[ "$(dflt cleared)" = b ] || bad "cleared: a cleared trial was rolled back"
[ -e "$OUT/cleared/rebooted" ] && bad "cleared: the device restarted for a trial that was already gone"

# 6. a trial slot's starts are used up (two boots never reached the menu): it goes back at once, and the next boot
# of the known-good slot has no trial (no rollback loop)
card roll; onb roll; printf 'b a 2\n' > "$OUT/roll/boot/trial"
run roll early
[ -e "$OUT/roll/boot/trial" ] && bad "roll: the trial was kept after the rollback"
[ "$(dflt roll)" = a ] || bad "roll: after the rollback the default is $(dflt roll), not a"
grep -q '^DEFAULT a$' "$OUT/roll/boot/extlinux/extlinux.conf" || bad "roll: extlinux.conf doesn't say DEFAULT a"
grep -q "slot b didn't start" "$OUT/roll/boot/rolled-back" || bad "roll: no rollback note"
grep -q "slot b didn't start" "$OUT/roll/data/banana/logs/updates.log" || bad "roll: updates.log has no rollback line"
[ "$(cat "$OUT/roll/rebooted")" = now ] || bad "roll: the restart was '$(cat "$OUT/roll/rebooted" 2>/dev/null)', not now"
echo a > "$OUT/roll/run/banana/slot"; : > "$OUT/roll/rebooted"
run roll early
[ -e "$OUT/roll/boot/trial" ] && bad "roll: the next boot of the known-good slot started on trial"
[ -s "$OUT/roll/rebooted" ] && bad "roll: the known-good slot was rolled back again (loop)"

# 7. a start count above the limit is the same: rolled back, no extra grace
card third; onb third; printf 'b a 9\n' > "$OUT/third/boot/trial"
run third early
[ -e "$OUT/third/boot/trial" ] && bad "third: the trial was kept at its last start"
[ "$(dflt third)" = a ] || bad "third: the default is $(dflt third), not a"

# 8. the known-good slot can't be used: don't touch the running slot, say why, and don't restart into nothing
card noimage; onb noimage; printf 'b a 2\n' > "$OUT/noimage/boot/trial"
rm -f "$OUT/noimage/boot/a/Image"
run noimage early
[ "$(dflt noimage)" = b ] || bad "noimage: extlinux moved to a slot with no kernel"
[ "$(trial noimage)" = "b a 2" ] || bad "noimage: the trial was cleared though the rollback didn't happen"
[ -e "$OUT/noimage/rebooted" ] && bad "noimage: the device restarted into a slot with no kernel"
grep -q "slot a has no kernel" "$OUT/noimage/boot/rollback-failed" || bad "noimage: no note saying why"
card nolabel; onb nolabel; printf 'b a 2\n' > "$OUT/nolabel/boot/trial"
sed -i '/^LABEL a$/d' "$OUT/nolabel/boot/extlinux/extlinux.conf"
run nolabel early
[ "$(dflt nolabel)" = b ] || bad "nolabel: extlinux moved to a slot with no label"
[ -e "$OUT/nolabel/rebooted" ] && bad "nolabel: the device restarted into a slot with no label"
grep -q "slot a has no extlinux label" "$OUT/nolabel/boot/rollback-failed" || bad "nolabel: no note saying why"
card badroot; onb badroot; printf 'b a 2\n' > "$OUT/badroot/boot/trial"
# the a label's root points at b (a hand-edited or corrupted file): rolling back to it would boot b's root
sed -i '/^LABEL a$/,/^LABEL b$/ s/banana-root-a/banana-root-b/' "$OUT/badroot/boot/extlinux/extlinux.conf"
run badroot early
[ "$(dflt badroot)" = b ] || bad "badroot: extlinux moved to a label whose root is another slot"
[ "$(trial badroot)" = "b a 2" ] || bad "badroot: the trial was cleared though the rollback was refused"
[ -e "$OUT/badroot/rebooted" ] && bad "badroot: the device restarted into a corrupt label"
grep -q "the new extlinux.conf is not right" "$OUT/badroot/boot/rollback-failed" ||
    bad "badroot: no note saying the label's root is wrong"
card nodtb; onb nodtb; printf 'b a 2\n' > "$OUT/nodtb/boot/trial"
rm -f "$OUT/nodtb/boot/a/rk3568-anbernic-rg-ds-plus.dtb"
run nodtb early
[ "$(dflt nodtb)" = b ] || bad "nodtb: extlinux moved to a slot with no device tree"
[ "$(trial nodtb)" = "b a 2" ] || bad "nodtb: the trial was cleared though the rollback was refused"
[ -e "$OUT/nodtb/rebooted" ] && bad "nodtb: the device restarted into a slot with no device tree"
grep -q "slot a has no device tree" "$OUT/nodtb/boot/rollback-failed" || bad "nodtb: no note saying why"
card fddir; onb fddir; printf 'b a 2\n' > "$OUT/fddir/boot/trial"
sed -i -e 's|^  FDT /a/.*|  FDTDIR /a/|' -e 's|^  FDT /b/.*|  FDTDIR /b/|' \
    "$OUT/fddir/boot/extlinux/extlinux.conf"
run fddir early
[ "$(dflt fddir)" = a ] || bad "fddir: the rollback to a universal card's slot didn't happen"
[ -e "$OUT/fddir/rebooted" ] || bad "fddir: the device didn't restart after the rollback"
card emptydir; onb emptydir; printf 'b a 2\n' > "$OUT/emptydir/boot/trial"
sed -i -e 's|^  FDT /a/.*|  FDTDIR /a/|' -e 's|^  FDT /b/.*|  FDTDIR /b/|' \
    "$OUT/emptydir/boot/extlinux/extlinux.conf"
rm -f "$OUT/emptydir/boot/a"/*.dtb
run emptydir early
[ "$(dflt emptydir)" = b ] || bad "emptydir: extlinux moved to a directory with no device tree"
[ "$(trial emptydir)" = "b a 2" ] || bad "emptydir: the trial was cleared though the rollback was refused"
grep -q "slot a has no device tree" "$OUT/emptydir/boot/rollback-failed" || bad "emptydir: no note saying why"

# 9. the rollback's extlinux.conf write is cut off: the old one stays, the trial stays, and the note says why
card exfail; onb exfail; printf 'b a 2\n' > "$OUT/exfail/boot/trial"
printf '#!/bin/sh\nfor a; do case "$a" in */extlinux.conf) exit 1;; esac; done\nexec /bin/mv "$@"\n' > "$OUT/exfail/bin/mv"
chmod +x "$OUT/exfail/bin/mv"
# a dash or busybox sh takes the fake on PATH; a bash built around coreutils as builtins takes an exported function
mv() { for a; do case "$a" in */extlinux.conf) return 1;; esac; done; command mv "$@"; }
export -f mv
run exfail early
unset -f mv
[ "$(dflt exfail)" = b ] || bad "exfail: a cut-off rollback changed the default to $(dflt exfail)"
[ "$(trial exfail)" = "b a 2" ] || bad "exfail: a cut-off rollback cleared the trial"
[ -e "$OUT/exfail/rebooted" ] && bad "exfail: the device restarted with a cut-off extlinux.conf"
grep -q "can't replace the old one" "$OUT/exfail/boot/rollback-failed" || bad "exfail: no note saying why"

# 10. no menu in the wait: a clean restart back to the known-good slot, and the trial gone
card timeout; onb timeout; printf 'b a 0\n' > "$OUT/timeout/boot/trial"
run timeout early
WAIT=1 run timeout wait b a
[ "$(cat "$OUT/timeout/rebooted" 2>/dev/null)" = clean ] || bad "timeout: no clean restart after the wait"
[ "$(dflt timeout)" = a ] || bad "timeout: the default is $(dflt timeout), not a"
[ -e "$OUT/timeout/boot/trial" ] && bad "timeout: the trial stayed after the rollback"
grep -q "no menu after 1 s" "$OUT/timeout/boot/rolled-back" || bad "timeout: the note doesn't say the menu didn't come up"

# 11. one missed start is allowed: starts 1/2 only record the next start, no rollback; the second missed one is the
# one that goes back (starts 2, case 7)
card missed; onb missed; printf 'b a 1\n' > "$OUT/missed/boot/trial"
run missed early
[ "$(trial missed)" = "b a 2" ] || bad "missed: the start after one miss recorded '$(trial missed)', not 'b a 2'"
[ -e "$OUT/missed/rebooted" ] && bad "missed: one missed start rolled the system back"
touch "$OUT/missed/run/banana/boot-ok"
run missed wait b a
[ -e "$OUT/missed/boot/trial" ] && bad "missed: the trial stayed after the menu came up"
card nonnum; onb nonnum; printf 'b a x\n' > "$OUT/nonnum/boot/trial"
run nonnum early
[ "$(trial nonnum)" = "b a 1" ] || bad "nonnum: a start count that isn't a number became '$(trial nonnum)', not 1"
touch "$OUT/nonnum/run/banana/boot-ok"
run nonnum wait b a
[ -e "$OUT/nonnum/boot/trial" ] && bad "nonnum: the trial stayed after the menu came up"

# 12. the start can't be recorded (the boot partition refused the write): say so, keep waiting, and still roll back
# when the menu doesn't come
card badwrite; onb badwrite; printf 'b a 0\n' > "$OUT/badwrite/boot/trial"
mkdir -p "$OUT/badwrite/boot/trial.new"
run badwrite early
grep -q "can't record the start of slot b" "$OUT/badwrite/run/banana/boot-times" || bad "badwrite: the guard didn't say the start wasn't recorded"
[ "$(trial badwrite)" = "b a 0" ] || bad "badwrite: the trial changed though the start couldn't be recorded"
WAIT=1 run badwrite wait b a
[ "$(cat "$OUT/badwrite/rebooted" 2>/dev/null)" = clean ] || bad "badwrite: no restart after the wait without a menu"
[ "$(dflt badwrite)" = a ] || bad "badwrite: the default is $(dflt badwrite), not a"

# 13. the breadcrumbs: the boot before is kept in .1, pstore records are named, and the file says the menu is up
card progress
echo "rcS: started 0.42 s" > "$OUT/progress/run/banana/boot-times"
echo "the boot before" > "$OUT/progress/data/banana/logs/boot-progress.txt"
touch "$OUT/progress/sys/fs/pstore/dmesg-0"
touch "$OUT/progress/run/banana/boot-ok"
run progress progress
wait_line "$OUT/progress/data/banana/logs/boot-progress.txt" "boot complete: the menu is up" ||
    bad "progress: the breadcrumbs don't say the menu is up"
grep -q "the last reset's pstore: dmesg-0" "$OUT/progress/data/banana/logs/boot-progress.txt" ||
    bad "progress: the pstore record isn't named"
grep -q "rcS: started 0.42 s" "$OUT/progress/data/banana/logs/boot-progress.txt" ||
    bad "progress: the boot's milestones aren't in the breadcrumbs"
[ "$(cat "$OUT/progress/data/banana/logs/boot-progress.1.txt" 2>/dev/null)" = "the boot before" ] ||
    bad "progress: the boot before wasn't kept in boot-progress.1.txt"

# 14. charging while off (#295's bananad --charge, rcS holds run/banana/charging): a system on trial isn't timed while
# it charges, and the wait goes on once the charge mode is over
card charging; onb charging; printf 'b a 0\n' > "$OUT/charging/boot/trial"
run charging early
: > "$OUT/charging/run/banana/charging"
WAIT=1 CHARGE_MAX=60 run charging wait b a &
cw=$!
sleep 2.5
[ -e "$OUT/charging/rebooted" ] && bad "charging: a system on trial was rolled back while it charged"
rm -f "$OUT/charging/run/banana/charging"; touch "$OUT/charging/run/banana/boot-ok"
wait $cw
[ -e "$OUT/charging/rebooted" ] && bad "charging: the menu came up after the charge but the system was rolled back"
[ -e "$OUT/charging/boot/trial" ] && bad "charging: the menu came up after the charge but the trial stayed"
# ...but a charge mode that never ends is still a start that hangs: rolled back once CHARGE_MAX is used up
card chargehang; onb chargehang; printf 'b a 0\n' > "$OUT/chargehang/boot/trial"
run chargehang early
: > "$OUT/chargehang/run/banana/charging"
WAIT=1 CHARGE_MAX=1 run chargehang wait b a
[ "$(cat "$OUT/chargehang/rebooted" 2>/dev/null)" = clean ] || bad "chargehang: a charge mode that never ended wasn't rolled back"
# a charge that ends with the handheld off: that start isn't counted (two of them rolled a good system back)
card chargeoff; onb chargeoff; printf 'b a 0\n' > "$OUT/chargeoff/boot/trial"
run chargeoff early; run chargeoff charged-off
[ "$(trial chargeoff)" = "b a 0" ] || bad "chargeoff: a start for charging that ended off counted: '$(trial chargeoff)'"
run chargeoff early; run chargeoff charged-off; run chargeoff early
[ -e "$OUT/chargeoff/rebooted" ] && bad "chargeoff: starts for charging rolled the system back"
[ "$(trial chargeoff)" = "b a 1" ] || bad "chargeoff: after two charges the next start recorded '$(trial chargeoff)', not 'b a 1'"
card chargeother; printf 'b a 1\n' > "$OUT/chargeother/boot/trial"
run chargeother charged-off
[ "$(trial chargeother)" = "b a 1" ] || bad "chargeother: another slot's trial was changed: '$(trial chargeother)'"

[ $fails = 0 ] && echo "boot-guard: all passed"
exit $((fails > 0))
