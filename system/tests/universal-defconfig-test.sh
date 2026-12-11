#!/bin/sh
# The universal card is the RG DS's and the RG DS Plus's images on one card: every package both handhelds' defconfigs
# turn on has to be on in banana_universal_defconfig too. Pocket Native went into both in 0.6.0 and was left out of the
# universal one, whose 3DS shelf then had only a kit's own program to fall back on. The universal image may have more
# than either (both device trees' firmware), so only what is missing from it is a failure.
#   sh system/tests/universal-defconfig-test.sh
cd "$(dirname "$0")/../.." || exit 1
C=buildroot/configs
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
on() {
    grep -E '^BR2_PACKAGE_[A-Z0-9_]+=y$' "$C/$1" | sort -u
}
on banana_rgds_defconfig > "$T/rgds"
on banana_rgds_plus_defconfig > "$T/plus"
on banana_universal_defconfig > "$T/universal"
[ -s "$T/rgds" ] && [ -s "$T/plus" ] && [ -s "$T/universal" ] || { echo "FAIL: a defconfig turns no package on"; exit 1; }
comm -12 "$T/rgds" "$T/plus" > "$T/both"
missing=$(comm -23 "$T/both" "$T/universal")
if [ -n "$missing" ]; then
    echo "FAIL: on for both handhelds, missing from banana_universal_defconfig:"
    echo "$missing" | sed 's/^/  /'
    exit 1
fi
echo "ok: banana_universal_defconfig has the $(wc -l < "$T/both" | tr -d ' ') packages both handhelds have"
