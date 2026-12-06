#!/bin/sh
# Regression tests for /usr/libexec/banana/wifi concurrent up/down synchronization.
# Run standalone inside a mount namespace (e.g. `unshare -U -r -m sh system/tests/wifi-lock-test.sh`
# or `sudo unshare -m sh system/tests/wifi-lock-test.sh`), or invoked by sleep-test.d/wifi-down-lock.sh.
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
WIFI=${WIFI:-"$HERE/../rootfs/usr/libexec/banana/wifi"}

pass=0
fail=0
ok() { pass=$((pass + 1)); echo "  ok: $1"; }
bad() { fail=$((fail + 1)); echo "  FAIL: $1"; }

W=$(mktemp -d)
cleanup() {
    for p in $(cat /run/stub/wpa 2>/dev/null); do kill "$p" 2>/dev/null || true; done
    rm -rf "$W"
}
trap cleanup EXIT

mount -t tmpfs none /run
mkdir -p /run/banana /run/wpa_supplicant /run/stub
mount -t tmpfs none /sys/class/net

S="$W/bin"
mkdir -p "$S"

make_stubs() {
    delay=$1
    cat > "$S/wpa_supplicant" <<EOF
#!/bin/sh
pf=
while [ \$# -gt 0 ]; do [ "\$1" = -P ] && pf=\$2; shift; done
[ "$delay" != 0 ] && sleep $delay
exec sleep 1000 &
p=\$!
echo "\$p" > "\$pf"
echo "\$p" >> /run/stub/wpa
EOF
    cat > "$S/pidof" <<'EOF'
#!/bin/sh
[ "${1:-}" = -s ] && shift
[ "${1:-}" = wpa_supplicant ] || exit 1
o=
for p in $(cat /run/stub/wpa 2>/dev/null); do
    kill -0 "$p" 2>/dev/null && o="$o $p"
done
[ -n "$o" ] && echo "$o"
EOF
    cat > "$S/killall" <<'EOF'
#!/bin/sh
[ "${1:-}" = -9 ] && shift
for p in $(cat /run/stub/wpa 2>/dev/null); do
    kill "$p" 2>/dev/null || true
done
exit 0
EOF
    cat > "$S/wpa_cli" <<'EOF'
#!/bin/sh
case "$*" in
*ping*)
    for p in $(cat /run/stub/wpa 2>/dev/null); do
        kill -0 "$p" 2>/dev/null && { echo PONG; exit 0; }
    done
    exit 1
    ;;
esac
exit 0
EOF
    printf '#!/bin/sh\nexit 0\n' > "$S/ip"
    chmod +x "$S"/*
}

reset_state() {
    for p in $(cat /run/stub/wpa 2>/dev/null); do kill "$p" 2>/dev/null || true; done
    rm -f /run/stub/wpa /run/banana/wpa.pid /run/banana/wpa_cli.pid /run/banana/wifi-down-req /run/banana/wifi.lock
}

export PATH="$S:$PATH"

echo "wifi-lock 1. wifi down cancels an in-progress wifi up waiting on wlan0"
reset_state
rmdir /sys/class/net/wlan0 2>/dev/null || true
make_stubs 0
sh "$WIFI" up 2>"$W/err1" &
UP=$!
sleep 0.3
t0=$(date +%s)
sh "$WIFI" down 2>"$W/err1d"
t1=$(date +%s)
wait "$UP" || true
[ $((t1 - t0)) -le 2 ] && ok "down returned promptly ($((t1 - t0)) s) while up waited on wlan0" || bad "down took $((t1 - t0)) s"
[ ! -s "$W/err1d" ] && ok "no lock timeout warning when up aborted cleanly" || bad "unexpected stderr: $(cat "$W/err1d")"
[ ! -e /run/banana/wpa.pid ] && ok "wpa.pid absent" || bad "wpa.pid present"
[ ! -e /run/banana/wifi-down-req ] && ok "wifi-down-req cleaned up" || bad "wifi-down-req left behind"

echo "wifi-lock 2. concurrent wifi up (5 s wpa_supplicant) + wifi down leaves Wi-Fi down"
reset_state
mkdir -p /sys/class/net/wlan0
make_stubs 5
sh "$WIFI" up 2>"$W/err2" &
UP=$!
sleep 0.3
sh "$WIFI" down 2>"$W/err2d"
wait "$UP" || true
alive=$(pidof wpa_supplicant || true)
[ -z "$alive" ] && ok "wpa_supplicant not running after concurrent up (5 s) + down" || bad "wpa_supplicant leaked: $alive"
[ ! -e /run/banana/wpa.pid ] && ok "wpa.pid absent after concurrent up (5 s) + down" || bad "wpa.pid present"
[ ! -e /run/banana/wifi-down-req ] && ok "wifi-down-req cleaned up after synchronized down" || bad "wifi-down-req left behind"

echo "wifi-lock 3. hung wifi up (8 s > 6 s lock bound) + wifi down logs timeout, returns boundedly, and up still tears down"
reset_state
mkdir -p /sys/class/net/wlan0
make_stubs 8
sh "$WIFI" up 2>"$W/err3" &
UP=$!
sleep 0.3
t0=$(date +%s)
sh "$WIFI" down 2>"$W/err3d"
t1=$(date +%s)
[ $((t1 - t0)) -le 7 ] && ok "down returned within lock bound ($((t1 - t0)) s)" || bad "down blocked for $((t1 - t0)) s"
grep -q 'timed out waiting for wifi.lock' "$W/err3d" && ok "down logged lock timeout diagnostic" || bad "missing timeout diagnostic: $(cat "$W/err3d")"
wait "$UP" || true
alive=$(pidof wpa_supplicant || true)
[ -z "$alive" ] && ok "late-finishing up saw wifi-down-req and tore down wpa_supplicant" || bad "wpa_supplicant survived after timed-out down: $alive"
[ ! -e /run/banana/wpa.pid ] && ok "wpa.pid absent after late-finishing up" || bad "wpa.pid present after late-finishing up"

echo "wifi-lock 4. subsequent wifi up clears wifi-down-req and starts cleanly"
make_stubs 0
sh "$WIFI" up 2>"$W/err4"
alive=$(pidof wpa_supplicant || true)
[ -n "$alive" ] && ok "subsequent wifi up started wpa_supplicant" || bad "subsequent wifi up did not start wpa_supplicant"
[ -s /run/banana/wpa.pid ] && ok "subsequent wifi up wrote wpa.pid" || bad "wpa.pid missing after subsequent up"
[ ! -e /run/banana/wifi-down-req ] && ok "subsequent wifi up cleared wifi-down-req" || bad "wifi-down-req still present"
sh "$WIFI" down 2>/dev/null
alive=$(pidof wpa_supplicant || true)
[ -z "$alive" ] && ok "final wifi down cleaned up" || bad "final wifi down left: $alive"

echo "wifi-lock test: $pass passed, $fail failed"
[ "$fail" = 0 ]
