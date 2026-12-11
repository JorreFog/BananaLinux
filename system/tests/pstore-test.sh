#!/bin/sh
# The crash records a reset can't take with it: ramoops keeps the kernel's last messages in RAM, rcS mounts pstore and
# boot-log copies the records to the card. This checks the config, both device trees and that copy against made-up
# pstore files; the crash itself (sysrq, then a reset) is a test on the handheld.
#   sh system/tests/pstore-test.sh
cd "$(dirname "$0")/../.." || exit 1
B=buildroot/board/rgds
X=system/rootfs/usr/libexec/banana
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
passed=0 failed=0
check() {
    if [ "$1" = "$2" ]; then
        passed=$((passed + 1)); echo "ok: $3"
    else
        failed=$((failed + 1)); echo "FAIL: $3: got '$1', want '$2'"
    fi
}
# the ramoops node, inside a reserved-memory node of the same file (the base rk356x-base.dtsi's is not in this tree)
in_reserved_memory() {
    awk '
        { o = gsub(/\{/, "{"); c = gsub(/\}/, "}") }
        /^[ \t]*reserved-memory[ \t]*\{/ { rm = 1; base = depth }
        rm && /^[ \t]*ramoops: ramoops@[0-9a-f]+ \{/ { hit = 1 }
        { depth += o - c }
        rm && depth <= base { rm = 0 }
        END { exit !hit }
    ' "$1"
}
node() {
    awk '/^[ \t]*ramoops: ramoops@[0-9a-f]+ \{/ { on = 1 } on { print } on && /^[ \t]*};/ { exit }' "$1"
}

echo "kernel: ramoops and its console, on the base's pstore (linux-banana.fragment)"
check "$(grep -c '^CONFIG_PSTORE_RAM=y$' $B/linux-banana.fragment)" 1 "CONFIG_PSTORE_RAM=y"
check "$(grep -c '^CONFIG_PSTORE_CONSOLE=y$' $B/linux-banana.fragment)" 1 "CONFIG_PSTORE_CONSOLE=y"
check "$(grep -c '^CONFIG_PSTORE=y$' $B/linux-rocknix.config)" 1 "the base config's CONFIG_PSTORE=y"

echo "device trees: the same region set aside for ramoops"
for d in rk3568-anbernic-rg-ds rk3568-anbernic-rg-ds-plus; do
    f=$B/dts/$d.dts
    check "$(in_reserved_memory "$f" && echo yes)" yes "$d: a ramoops node under reserved-memory"
    node "$f" > "$T/node"
    check "$(grep -c '^[[:space:]]*compatible = "ramoops";$' "$T/node")" 1 "$d: compatible"
    check "$(grep -c '^[[:space:]]*reg = <0x0 0x110000 0x0 0xe0000>;$' "$T/node")" 1 "$d: 0x110000, 896 KiB up to 0x1f0000"
    check "$(grep -c '^[[:space:]]*record-size = <0x20000>;$' "$T/node")" 1 "$d: 128 KiB records"
    check "$(grep -c '^[[:space:]]*console-size = <0x80000>;$' "$T/node")" 1 "$d: 512 KiB of console"
done

echo "pstore-copy: the last boot's records on the card, once, never over another"
P=$T/pstore L=$T/logs
mkdir -p "$P" "$T/bin"
# a sync that says what it saw: the copy must be durable before the record is erased, so the record is still
# in RAM when the sync runs (the erase follows it)
cat > "$T/bin/sync" <<'EOF'
#!/bin/sh
ls -A "$P" 2>/dev/null | wc -l > "$MARK"
EOF
chmod +x "$T/bin/sync"
MARK=$T/synced
PATH=$T/bin:$PATH
export PATH MARK P
printf 'console: the last boot\n' > "$P/console-ramoops-0"
printf 'dmesg: the panic\n' > "$P/dmesg-ramoops-0"
BANANA_PSTORE=$P BANANA_LOGS=$L BANANA_BOOT_ID=boot-1 sh $X/pstore-copy
check "$(cat "$L/pstore-boot-1/console-ramoops-0" 2>/dev/null)" "console: the last boot" "the console record, under its kernel name"
check "$(cat "$L/pstore-boot-1/dmesg-ramoops-0" 2>/dev/null)" "dmesg: the panic" "a dmesg record too"
check "$(ls -A "$P" | wc -l | tr -d ' ')" 0 "the records erased once copied"
_synced=$(cat "$MARK" 2>/dev/null)
case "$_synced" in ''|*[!0-9]*) _synced=0 ;; esac
check "$([ "$_synced" -gt 0 ] && echo synced)" synced "the copy reached the card before the record was erased"
# a copy that fails leaves the only copy where it is (the card, or a page-cache write, is not the record)
mkdir -p "$T/failbin"
printf '#!/bin/sh\nexit 1\n' > "$T/failbin/cp"
chmod +x "$T/failbin/cp"
printf 'console: the copy cannot land\n' > "$P/console-ramoops-0"
# (/bin/sh: this shell's `sh` may have a `cp` builtin, which the shim can't stand in for)
PATH="$T/failbin:$PATH" BANANA_PSTORE=$P BANANA_LOGS=$L BANANA_BOOT_ID=boot-fail /bin/sh $X/pstore-copy
check "$(cat "$P/console-ramoops-0" 2>/dev/null)" "console: the copy cannot land" "a failed copy keeps the pstore record"
rm -rf "$T/failbin" "$P/console-ramoops-0" "$L/pstore-boot-fail"
# the card is full: the copy half-written and failed, so the record stays and no half-copied file is left behind
mkdir -p "$T/fullbin"
printf '#!/bin/sh\nprintf half > "$2"\nexit 1\n' > "$T/fullbin/cp"
chmod +x "$T/fullbin/cp"
printf 'console: the card is full\n' > "$P/console-ramoops-0"
PATH="$T/fullbin:$PATH" BANANA_PSTORE=$P BANANA_LOGS=$L BANANA_BOOT_ID=boot-full /bin/sh $X/pstore-copy
check "$(cat "$P/console-ramoops-0" 2>/dev/null)" "console: the card is full" "a copy that fails half-way keeps the pstore record"
check "$(ls -A "$L/pstore-boot-full" 2>/dev/null | wc -l | tr -d ' ')" 0 "and leaves no half-copied file behind"
rm -rf "$T/fullbin" "$P/console-ramoops-0" "$L/pstore-boot-full"
# the copy written but the card doesn't take it (its flush fails): the record stays, for the next boot to copy again
mkdir -p "$T/flushbin"
printf '#!/bin/sh\n[ -z "$1" ] || exit 1\n' > "$T/flushbin/sync"
chmod +x "$T/flushbin/sync"
printf 'console: the flush fails\n' > "$P/console-ramoops-0"
PATH="$T/flushbin:$PATH" BANANA_PSTORE=$P BANANA_LOGS=$L BANANA_BOOT_ID=boot-flush /bin/sh $X/pstore-copy
check "$(cat "$P/console-ramoops-0" 2>/dev/null)" "console: the flush fails" "a copy whose flush fails keeps the pstore record"
check "$(ls -A "$L/pstore-boot-flush" 2>/dev/null | grep -c new)" 0 "and leaves no half-copied file behind"
rm -rf "$T/flushbin" "$P/console-ramoops-0" "$L/pstore-boot-flush"
# a same-named file already there: the newer record beside it, the older kept
printf 'console: later in the same boot\n' > "$P/console-ramoops-0"
BANANA_PSTORE=$P BANANA_LOGS=$L BANANA_BOOT_ID=boot-1 sh $X/pstore-copy
check "$(cat "$L/pstore-boot-1/console-ramoops-0" 2>/dev/null)" "console: the last boot" "an older copy untouched"
check "$(cat "$L/pstore-boot-1/console-ramoops-0.1" 2>/dev/null)" "console: later in the same boot" "the newer one beside it"
check "$(ls -A "$P" | wc -l | tr -d ' ')" 0 "and erased too"
# another boot id: another folder
printf 'console: the reboot\n' > "$P/console-ramoops-0"
BANANA_PSTORE=$P BANANA_LOGS=$L BANANA_BOOT_ID=boot-2 sh $X/pstore-copy
check "$(cat "$L/pstore-boot-2/console-ramoops-0" 2>/dev/null)" "console: the reboot" "a new boot's own folder"
check "$(cat "$L/pstore-boot-1/console-ramoops-0" 2>/dev/null)" "console: the last boot" "...and the first boot's stays"
# nothing in pstore: no folder for the boot
BANANA_PSTORE=$P BANANA_LOGS=$L BANANA_BOOT_ID=boot-3 sh $X/pstore-copy
check "$([ -e "$L/pstore-boot-3" ] && echo made)" "" "no folder for a boot with nothing to copy"
# a crash loop's folders: the last 10 boots kept, the oldest removed
touch -t 201901010000 "$L/pstore-boot-1"
touch -t 201906010000 "$L/pstore-boot-2"
for i in 3 4 5 6 7 8 9 10 11 12; do
    mkdir -p "$L/pstore-boot-$i"
    touch -t 2020010100$(printf '%02d' "$i") "$L/pstore-boot-$i"
done
printf 'console: after many boots\n' > "$P/console-ramoops-0"
BANANA_PSTORE=$P BANANA_LOGS=$L BANANA_BOOT_ID=boot-13 sh $X/pstore-copy
check "$(find "$L" -maxdepth 1 -type d -name 'pstore-*' | wc -l | tr -d ' ')" 10 "ten boot folders kept"
check "$([ -e "$L/pstore-boot-1" ] && echo kept)" "" "the oldest boot's folder removed"
check "$([ -e "$L/pstore-boot-13" ] && echo kept)" kept "the newest boot's folder kept"
# this boot's own folder is never one of the ones removed: the folders on the card are dated by the system's clock,
# and a clock that moved back leaves them in the future
L2=$T/logs2
mkdir -p "$L2"
for i in 1 2 3 4 5 6 7 8 9 10 11 12; do mkdir -p "$L2/pstore-old-$i"; done
touch -t 209901010000 "$L2"/pstore-old-*
printf 'console: the clock moved back\n' > "$P/console-ramoops-0"
BANANA_PSTORE=$P BANANA_LOGS=$L2 BANANA_BOOT_ID=boot-clock sh $X/pstore-copy
check "$([ -e "$L2/pstore-boot-clock" ] && echo kept)" kept "this boot's own folder kept, whatever the clock says"
check "$(find "$L2" -maxdepth 1 -type d -name 'pstore-*' | wc -l | tr -d ' ')" 10 "still ten folders"
# a keep count of zero still keeps this boot's own folder (the record just copied)
L3=$T/logs3
mkdir -p "$L3"
printf 'console: keep nothing else\n' > "$P/console-ramoops-0"
BANANA_PSTORE_KEEP=0 BANANA_PSTORE=$P BANANA_LOGS=$L3 BANANA_BOOT_ID=boot-zero sh $X/pstore-copy
check "$([ -e "$L3/pstore-boot-zero" ] && echo kept)" kept "this boot's own folder kept, a keep count of zero"
check "$(find "$L3" -maxdepth 1 -type d -name 'pstore-*' | wc -l | tr -d ' ')" 1 "and nothing else"
# a keep count that is not a number: the cap still runs (a broken count would leave the card to fill up)
L4=$T/logs4
mkdir -p "$L4"
for i in 1 2 3 4 5 6 7 8 9 10 11 12; do mkdir -p "$L4/pstore-old-$i"; done
printf 'console: a keep count of words\n' > "$P/console-ramoops-0"
BANANA_PSTORE_KEEP=words BANANA_PSTORE=$P BANANA_LOGS=$L4 BANANA_BOOT_ID=boot-words sh $X/pstore-copy
check "$(find "$L4" -maxdepth 1 -type d -name 'pstore-*' | wc -l | tr -d ' ')" 10 "a keep count of not a number keeps ten folders"
check "$([ -e "$L4/pstore-boot-words" ] && echo kept)" kept "and this boot's own folder"
rm -f "$P/console-ramoops-0"

echo "init: boot-log copies after mounting pstore, and not at shutdown"
check "$(grep -Fxc '[ "$1" = off ] || /usr/libexec/banana/pstore-copy' $X/boot-log)" 1 "boot-log copies at boot only"
m=$(grep -n 'mount -t pstore' system/rootfs/etc/init.d/rcS | cut -d: -f1)
b=$(grep -n 'sleep 20; .*boot-log' system/rootfs/etc/init.d/rcS | cut -d: -f1)
check "$([ -n "$m" ] && [ -n "$b" ] && [ "$m" -lt "$b" ] && echo yes)" yes "rcS mounts pstore before boot-log runs"

echo "pstore-test: $passed passed, $failed failed"
[ $failed = 0 ]
