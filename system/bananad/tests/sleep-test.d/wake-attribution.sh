# sleep-test.sh scenario: wake attribution and dark-while-charging suspend timing
# (sourced by sleep-test.sh, after its own: its helpers start, stop, ev, wake, asleep, ok and bad)

echo "wake-attribution 1. open-lid sleep woken without KEY_POWER attributes wake to 'other', not 'lid opened' or 'power button'"
L0=$(wc -l < /data/banana/logs/sleep.log 2>/dev/null || echo 0)
echo 0 > /run/test/lid
start
ev $EV_KEY $KEY_POWER 1; ev $EV_KEY $KEY_POWER 0
asleep && ok "suspended on power button with lid open" || bad "no suspend on power button"
wake; sleep 0.2
SLOG=$(tail -n +$((L0 + 1)) /data/banana/logs/sleep.log)
printf '%s\n' "$SLOG" | grep -q 'awake (other)' && ok "wake without KEY_POWER attributed to 'other'" || bad "expected 'awake (other)', got: $(printf '%s\n' "$SLOG" | grep 'awake' | tail -n 1)"
if printf '%s\n' "$SLOG" | grep -qE 'awake \((lid opened|power button)\)'; then
    bad "falsely claimed specific wake source without evidence: $(printf '%s\n' "$SLOG" | grep 'awake' | tail -n 1)"
else
    ok "did not falsely claim 'lid opened' or 'power button'"
fi
stop

echo "wake-attribution 2. open-lid sleep woken with KEY_POWER attributes wake to 'power button'"
L0=$(wc -l < /data/banana/logs/sleep.log 2>/dev/null || echo 0)
echo 0 > /run/test/lid
start
ev $EV_KEY $KEY_POWER 1; ev $EV_KEY $KEY_POWER 0
asleep && ok "suspended on power button with lid open" || bad "no suspend on power button"
ev $EV_KEY $KEY_POWER 1; ev $EV_KEY $KEY_POWER 0
wake; sleep 0.2
SLOG=$(tail -n +$((L0 + 1)) /data/banana/logs/sleep.log)
printf '%s\n' "$SLOG" | grep -q 'awake (power button)' && ok "wake with KEY_POWER attributed to 'power button'" || bad "expected 'awake (power button)', got: $(printf '%s\n' "$SLOG" | grep 'awake' | tail -n 1)"
stop

echo "wake-attribution 3. lid-closed sleep woken by opening lid still attributes wake to 'lid opened'"
L0=$(wc -l < /data/banana/logs/sleep.log 2>/dev/null || echo 0)
start
echo 1 > /run/test/lid; ev $EV_SW $SW_LID 1
asleep && ok "suspended on lid close" || bad "no suspend on lid close"
echo 0 > /run/test/lid; wake; sleep 0.2
SLOG=$(tail -n +$((L0 + 1)) /data/banana/logs/sleep.log)
printf '%s\n' "$SLOG" | grep -q 'awake (lid opened)' && ok "lid-open wake attributed to 'lid opened'" || bad "expected 'awake (lid opened)', got: $(printf '%s\n' "$SLOG" | grep 'awake' | tail -n 1)"
stop

echo "wake-attribution 4. unplugging after dark-while-charging does not include dark wait in 'ms to suspend'"
L0=$(wc -l < /data/banana/logs/sleep.log 2>/dev/null || echo 0)
mkdir -p /sys/class/power_supply/charger
echo USB > /sys/class/power_supply/charger/type; echo 1 > /sys/class/power_supply/charger/online
start
echo 1 > /run/test/lid; ev $EV_SW $SW_LID 1
sleep 1.6
echo 0 > /sys/class/power_supply/charger/online
asleep && ok "suspended after unplugging charger" || bad "no suspend after unplugging"
echo 0 > /run/test/lid; wake; sleep 0.2
SLOG=$(tail -n +$((L0 + 1)) /data/banana/logs/sleep.log)
ms=$(printf '%s\n' "$SLOG" | sed -n 's/.*: \([0-9][0-9]*\) ms to suspend.*/\1/p' | tail -n 1)
if [ -n "$ms" ] && [ "$ms" -lt 1000 ]; then
    ok "ms to suspend excludes dark-while-charging time (${ms} ms)"
else
    bad "ms to suspend included dark-while-charging time (${ms:-missing} ms): $(printf '%s\n' "$SLOG" | grep 'to suspend' | tail -n 1)"
fi
rm -rf /sys/class/power_supply/charger
stop

echo "wake-attribution 5. pre-suspend KEY_POWER during pre hooks is drained and does not misattribute a later non-button wake"
L0=$(wc -l < /data/banana/logs/sleep.log 2>/dev/null || echo 0)
cat > /etc/banana/sleep.d/99-test-pre-power <<'EOF'
#!/bin/sh
[ "$1" = pre ] || exit 0
python3 -c '
import struct
with open("/dev/input/event0", "wb", buffering=0) as f:
    for v in (1, 0):
        f.write(struct.pack("@llHHi", 0, 0, 1, 116, v))
        f.write(struct.pack("@llHHi", 0, 0, 0, 0, 0))
'
EOF
chmod +x /etc/banana/sleep.d/99-test-pre-power
echo 0 > /run/test/lid
start
ev $EV_KEY $KEY_POWER 1; ev $EV_KEY $KEY_POWER 0
asleep && ok "suspended after pre-hook injected KEY_POWER" || bad "no suspend with pre-hook KEY_POWER"
wake; sleep 0.2
rm -f /etc/banana/sleep.d/99-test-pre-power
SLOG=$(tail -n +$((L0 + 1)) /data/banana/logs/sleep.log)
printf '%s\n' "$SLOG" | grep -q 'awake (other)' && ok "pre-suspend KEY_POWER drained before suspend; non-button wake attributed to 'other'" || bad "expected 'awake (other)', got: $(printf '%s\n' "$SLOG" | grep 'awake' | tail -n 1)"
stop
