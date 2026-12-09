# sleep-test.sh scenario: a suspend that fails its first try and succeeds on a retry
# (sourced by sleep-test.sh, after its own: its helpers start, stop, ev, wake, asleep, ok and bad)

echo "retry-cycles 1. a failed try that succeeds on retry logs one sleep and does not count as 'slept again'"
# (PR #101: cycles++ used to run before the failed-try branch, so a single sleep that retried once finished with
# cycles == 2 and logged ", slept again with the lid shut". Guarding the initial sleep line with cycles == 0 &&
# failures == 0 also prevents a duplicate "to suspend" line on the retry.)
L0=$(wc -l < /data/banana/logs/sleep.log 2>/dev/null || echo 0)
rm -f /sys/power/state; mkdir /sys/power/state
start
echo 1 > /run/test/lid; ev $EV_SW $SW_LID 1
# wait for the first try to fail (bananad sleeps 200 ms before retrying), then restore /sys/power/state as a FIFO
i=0
while [ $i -lt 200 ]; do
    tail -n +$((L0 + 1)) /data/banana/logs/sleep.log 2>/dev/null | grep -q 'trying the safer way' && break
    sleep 0.01
    i=$((i + 1))
done
rmdir /sys/power/state && mkfifo /sys/power/state
asleep && ok "succeeded on the retry" || bad "retry did not suspend"
echo 0 > /run/test/lid; wake; sleep 0.2
SLOG=$(tail -n +$((L0 + 1)) /data/banana/logs/sleep.log)
printf '%s\n' "$SLOG" | grep -q 'trying the safer way' && ok "first try failed and retried" || bad "no retry logged"
n=$(printf '%s\n' "$SLOG" | grep -c 'to suspend' || true)
[ "$n" = 1 ] && ok "one 'to suspend' line for the retried sleep" || bad "expected 1 'to suspend' line, got $n"
printf '%s\n' "$SLOG" | grep -q 'awake (lid opened)' && ok "woke cleanly after retry" || bad "no wake logged: $(printf '%s\n' "$SLOG" | tail -n 2 | tr '\n' '|')"
if printf '%s\n' "$SLOG" | grep -q 'slept again with the lid shut'; then
    bad "failed try falsely counted as 'slept again with the lid shut': $(printf '%s\n' "$SLOG" | grep 'awake' | tail -n 1)"
else
    ok "failed try not counted as 'slept again with the lid shut'"
fi
stop
