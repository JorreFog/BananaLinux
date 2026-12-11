# sleep-test.sh scenario: the time away from the game (#338), for banana-ui's play time
# (sourced by sleep-test.sh, after its own: its helpers start, stop, ev, wake, asleep, ok and bad)
# /run/banana/away: "<seconds away in all> <since>" on CLOCK_MONOTONIC, since 0 when not away now. Away: the lid shut, or
# a sleep (dark on the charger, the hooks; a real suspend doesn't move the clock at all). banana-ui takes it off a game's
# time: on the charger with the lid shut the RG DS Plus stays awake and dark, and those hours counted as play.
away_total() { awk '{ print $1 }' /run/banana/away 2>/dev/null || true; }
away_since() { awk '{ print $2 }' /run/banana/away 2>/dev/null || true; }
# between <value> <low> <high>
between() { awk -v v="$1" -v a="$2" -v b="$3" 'BEGIN { exit !(v != "" && v + 0 >= a && v + 0 <= b) }'; }

echo "playtime-away 1. on the charger, the lid shut 2 s in a game: 2 s away; open, nothing more"
mkdir -p /sys/class/power_supply/charger
echo USB > /sys/class/power_supply/charger/type; echo 1 > /sys/class/power_supply/charger/online
setsid sleep 600 & PAG=$!; sleep 0.1; echo $PAG > /run/banana/game.pid
rm -f /run/banana/away
start
t0=$(away_total)
between "$t0" 0 0.2 && between "$(away_since)" 0 0 && ok "lid open at the start: nothing away ($t0)" || bad "at the start: '$(cat /run/banana/away 2>/dev/null)'"
echo 1 > /run/test/lid; ev $EV_SW $SW_LID 1; sleep 1
s=$(away_since)
between "$s" 0.001 1000000000 && ok "lid shut on the charger: away now (since $s)" || bad "not away with the lid shut: '$(cat /run/banana/away 2>/dev/null)'"
sleep 1
# (asleep on the charger since #295: a real suspend, which the lid's opening wakes; before, dark and awake)
asleep && ok "lid shut on the charger: asleep" || bad "not asleep on the charger with the lid shut"
echo 0 > /run/test/lid; wake; sleep 0.5
t=$(away_total)
between "$t" 1.7 3.2 && between "$(away_since)" 0 0 && ok "lid opened: $t s away in all, not away now" || bad "after the lid opened: '$(cat /run/banana/away 2>/dev/null)' (want about 2 s, since 0)"
sleep 1
[ -n "$t" ] && [ "$(away_total)" = "$t" ] && ok "lid open: no more away time" || bad "away time grew with the lid open: $(away_total)"
rm -rf /sys/class/power_supply/charger
stop

echo "playtime-away 2. lid sleep off: the lid shut 1 s, the game running on, is away all the same"
rm -f /run/banana/away
start "lid_sleep = no"
echo 1 > /run/test/lid; ev $EV_SW $SW_LID 1; sleep 1
echo 0 > /run/test/lid; ev $EV_SW $SW_LID 0; sleep 0.3
t=$(away_total)
between "$t" 0.8 1.6 && between "$(away_since)" 0 0 && ok "1 s with the lid shut: $t s away" || bad "lid sleep off: '$(cat /run/banana/away 2>/dev/null)'"
stop

echo "playtime-away 3. a power-button sleep with the lid open: away until the wake; a bananad started again keeps none"
rm -f /run/banana/away
start
ev $EV_KEY $KEY_POWER 1; ev $EV_KEY $KEY_POWER 0
asleep && ok "suspended" || bad "no suspend"
between "$(away_since)" 0.001 1000000000 && ok "away while asleep" || bad "not away while asleep: '$(cat /run/banana/away 2>/dev/null)'"
sleep 0.5; wake
t=$(away_total)
between "$t" 0.3 2 && between "$(away_since)" 0 0 && ok "awake: $t s away, not away now" || bad "after the wake: '$(cat /run/banana/away 2>/dev/null)'"
stop
start
# (a new bananad: the total starts again, and banana-ui then takes nothing off for that game, rather than too much)
between "$(away_since)" 0 0 && ok "a new bananad, lid open: not away" || bad "new bananad: '$(cat /run/banana/away 2>/dev/null)'"
stop
rm -f /run/banana/game.pid; kill $PAG 2>/dev/null || true
