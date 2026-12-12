#!/bin/sh
# Focused test for systems.conf's pick (main.cpp pickRun):
# - pick takes, prints nothing, fails, is missing, names a menu page, or hangs (killed with its process group at 3 s)
# - no pick set runs none
# - devnull fd > 2 is not leaked to the pick child
# - integration with gbaRunFor() (#322): per-game choice and companion override take precedence over [gba] pick
HERE=$(cd "$(dirname "$0")/.." && pwd)
OWN=0
if [ -z "${OUT:-}" ]; then
    OUT=$(mktemp -d); trap 'rm -rf "$OUT"' EXIT; OWN=1
fi
FX=${FX:-$OUT/fixture}
if [ ! -d "$FX/roms" ]; then
    mkdir -p "$OUT"; "$HERE/tests/fixture.sh" "$FX" >/dev/null
fi
fail=0
PK=$OUT/pick; rm -rf "$PK"; mkdir -p "$PK"
pick() {
    awk -v cmd="$2" '{print} /^\[nds\]$/{print "pick = " cmd}' "$HERE/../system/rootfs/etc/banana/systems.conf" > "$PK/$1.conf"
    "$HERE/banana-ui" --headless "$PK/$1-" --size 640x480 --assets "$HERE/assets/rnds" --systems "$PK/$1.conf" \
        --roms "$FX/roms" --data "$FX/data" --script "home nds; wait 2400; press a; wait 2400; press right; wait 2400; press a; wait 3000; press a; wait 500" \
        2> "$PK/$1.log" || { echo "FAIL pick $1: banana-ui exited $?"; fail=1; }
}
pcheck() { grep -q "$2" "$PK/$1.log" || { echo "FAIL pick $1: no '$2' ($(grep -h 'pick (\|launch ' "$PK/$1.log" | head -2))"; fail=1; }; }
cat > "$PK/pick.sh" <<'EOF2'
# check no leaked /dev/null on fd > 2 (pickRun closes devnull > 2 after dup2 to 0)
for f in /proc/$$/fd/*; do
    n=${f##*/}
    [ "$n" -gt 2 ] 2>/dev/null || continue
    t=$(readlink "$f" 2>/dev/null) || continue
    [ "$t" = /dev/null ] && { echo "LEAKED_FD_$n"; exit 4; }
done
case "$1" in *Monkey*) [ "$BANANA_SYSTEM" = nds ] && [ "$BANANA_ROM" = "$1" ] && echo "  /data/myapp/play.sh $2 %ROM%  ";; esac
EOF2
pick takes "sh '$PK/pick.sh' %ROM% %SYSTEM%"
pcheck takes "launch [0-9]*: .*Monkey"; pcheck takes "pick (nds): /data/myapp/play.sh nds %ROM%$"
pick none "true"; pcheck none "pick (nds): nothing printed: the system's run line"
pick fails "echo /data/myapp/play.sh %ROM%; exit 3"; pcheck fails "pick (nds): exit 3: the system's run line"
pick missing "/no/such/pick %ROM%"; pcheck missing "pick (nds): exit 127: the system's run line"
pick page "echo banana:files"; pcheck page "pick (nds): banana:files is one of the menu's pages, not taken"
pick slow "sh -c 'sleep 30 & echo \$! > \"$PK/slow.pid\"; wait'; echo /data/myapp/play.sh"
pcheck slow "pick (nds): no answer in 3 s: the system's run line"
[ -s "$PK/slow.pid" ] || { echo "FAIL pick slow: slow child pid was not recorded"; fail=1; }
kill -0 "$(cat "$PK/slow.pid" 2>/dev/null)" 2>/dev/null && { echo "FAIL pick slow: what the pick started is still running"; kill -9 "$(cat "$PK/slow.pid")" 2>/dev/null; fail=1; }
pick nopick ""; grep -q "pick (" "$PK/nopick.log" && { echo "FAIL pick nopick: a pick ran with none set"; fail=1; }
grep -q "launch [0-9]*: " "$PK/nopick.log" || { echo "FAIL pick nopick: no launch"; fail=1; }

# gbaRunFor() (#322) + pickRun() integration on [gba]
if [ ! -f "$OUT/poke.gba" ]; then
    make -s -C "$HERE" tests/pokemon-test >/dev/null && "$HERE/tests/pokemon-test" "$OUT" >/dev/null 2>&1
fi
GR=$PK/gba; mkdir -p "$GR/data" "$GR/roms/gba" "$GR/gbads"
: > "$GR/gbads/launch.sh"
cp "$OUT/poke.gba" "$GR/roms/gba/A_Emerald.gba"
head -c 512 /dev/zero > "$GR/roms/gba/B_Other.gba"
cat > "$GR/gbads/banana-play.sh" <<'EOF3'
echo "/data/gbads/play.sh %ROM%"
EOF3
awk -v cmd="sh '$GR/gbads/banana-play.sh' --pick %ROM%" '{print} /^\[gba\]$/{print "pick = " cmd}' \
    "$HERE/../system/rootfs/etc/banana/systems.conf" > "$GR/systems.conf"
gpick() {
    "$HERE/banana-ui" --headless "$GR/$1-" --size 640x480 --assets "$HERE/assets/rnds" --systems "$GR/systems.conf" \
        --roms "$GR/roms" --data "$GR/data" --script "homeid gba; press a; wait 500; $2 press a; wait 3000; press a; wait 500" \
        2> "$GR/$1.log" || { echo "FAIL pick-gba $1: banana-ui exited $?"; fail=1; }
}
gpcheck() { grep -q "$2" "$GR/$1.log" || { echo "FAIL pick-gba $1: no '$2' ($(grep -h 'pick (\|gba:\|launch ' "$GR/$1.log" | head -3))"; fail=1; }; }
echo "pokemon_companion = on" > "$GR/data/settings.conf"
: > "$GR/data/gba-per-game.conf"
gpick comp ""
gpcheck comp "pick (gba): skipped (gba choice/companion: /usr/libexec/banana/run-retroarch gpsp %ROM%)"
echo "pokemon_companion = off" > "$GR/data/settings.conf"
gpick other "press right; wait 200; "
gpcheck other "pick (gba): /data/gbads/play.sh %ROM%"
echo "B_Other.gba = banana" > "$GR/data/gba-per-game.conf"
gpick banana "press right; wait 200; "
gpcheck banana "pick (gba): skipped (gba choice/companion: /usr/libexec/banana/run-retroarch gpsp %ROM%)"
echo "A_Emerald.gba = gbads" > "$GR/data/gba-per-game.conf"
gpick gbads ""
gpcheck gbads "pick (gba): skipped (gba choice/companion: banana-perf performance >/dev/null 2>&1; exec bash '$GR/gbads/launch.sh' %ROM%)"

[ $fail = 0 ] && echo "pick-test: all checks passed"
exit $fail
