# bananad's own shutdown under a DS game (power held): its wait for the game, and what it leaves for rcK (#477).
# Sourced by sleep-test.sh: its helpers and its init (POWEROFF is set by the SIGUSR2 bananad sends to it).

# the game as run-drastic's launcher runs it with its own 3D options: the emulator (a stand-in named drastic, which
# logs each TERM and then saves for 0.3 s) and a launcher around it that answers the group's TERM by holding for
# $2 seconds before it goes (the real one holds back its second TERM for 5)
nds_launcher() {   # nds_launcher <rom> <hold seconds>
    rm -f /run/test/drastic.log
    BANANA_ROM=$1 setsid sh -c '"$0" < /dev/null & P=$!; trap "sleep '"$2"'; kill -TERM $P 2>/dev/null" TERM
        while kill -0 $P 2>/dev/null; do wait $P; done' "$W/drastic" > /dev/null 2>&1 & GAME=$!
    sleep 0.3; echo $GAME > /run/banana/game.pid
}
# up to 9 s for bananad's SIGUSR2 to init
poweroff_slow() { for i in $(seq 90); do [ $POWEROFF = 1 ] && return 0; sleep 0.1; done; return 1; }
shutdown_held() { start "power_long_ms = 300"; t0=$(date +%s); ev $EV_KEY $KEY_POWER 1; sleep 0.6; ev $EV_KEY $KEY_POWER 0; }

echo "shutdown 1. a DS game whose launcher is still there 5.5 s after the TERM (the save done): waited for, then nds-saves told"
rm -f /run/test/nds-saves.log
nds_launcher "/data/roms/nds/Banana Kart DS.nds" 5.5
shutdown_held
poweroff_slow && ok "shut down after $(( $(date +%s) - t0 )) s" || bad "no shutdown"
[ "$(grep -c . /run/test/nds-saves.log 2>/dev/null)" = 1 ] && grep -qx "/data/roms/nds/Banana Kart DS.nds --played" /run/test/nds-saves.log \
    && ok "nds-saves told: the wait outlasted the launcher's hold" || bad "nds-saves: $(cat /run/test/nds-saves.log 2>/dev/null)"
[ "$(grep -c TERM /run/test/drastic.log)" = 1 ] && grep -qx saved /run/test/drastic.log && ok "the emulator got one TERM and saved" || bad "drastic: $(tr '\n' ' ' < /run/test/drastic.log)"
! kill -0 $GAME 2>/dev/null && ok "the launcher left on its own" || bad "the launcher was still there"
stop; POWEROFF=0; rm -f /run/banana/game.pid

echo "shutdown 2. a game that ignores SIGTERM: killed at 6 s by bananad (rcK has nothing left to TERM), nds-saves not told"
rm -f /run/test/nds-saves.log
BANANA_ROM="/data/roms/nds/Banana Kart DS.nds" setsid sh -c 'trap "" TERM; "$0" < /dev/null & while :; do sleep 0.1; done' "$W/drastic" > /dev/null 2>&1 & GAME=$!
sleep 0.3; echo $GAME > /run/banana/game.pid
shutdown_held
poweroff_slow && ok "shut down after $(( $(date +%s) - t0 )) s" || bad "no shutdown"
el=$(( $(date +%s) - t0 ))
[ $el -ge 6 ] && [ $el -le 8 ] && ok "after the 6 s, not before" || bad "shut down after $el s"
[ "$(gstate)" = Z ] || ! kill -0 $GAME 2>/dev/null && ok "the game is gone" || bad "the game is still there ($(gstate))"
[ ! -e /run/test/nds-saves.log ] && ok "no nds-saves for a game that was killed" || bad "nds-saves: $(cat /run/test/nds-saves.log)"
stop; POWEROFF=0; kill -9 -$GAME 2>/dev/null || true
setsid sleep 600 & GAME=$!; sleep 0.1; echo $GAME > /run/banana/game.pid
