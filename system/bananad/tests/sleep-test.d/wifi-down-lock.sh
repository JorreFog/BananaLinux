# sleep-test.sh scenario: run the standalone wifi concurrent up/down lock regression suite
# (sourced by sleep-test.sh; runs wifi-lock-test.sh in its own mount namespace so /run and /sys/class/net stay isolated)

if unshare -m env WIFI="$ROOTFS/usr/libexec/banana/wifi" sh "$HERE/../tests/wifi-lock-test.sh"; then
    ok "wifi-lock-test.sh passed"
else
    bad "wifi-lock-test.sh failed"
fi
