#!/bin/sh
# The three defconfigs (the original RG DS, the RG DS Plus, and the universal image that carries both) have to ask for
# the same Banana apps. An app added to two of them is invisible until someone boots the third: bananatube was turned
# on for both boards and left out of the universal image, which is the one a card is usually made from (#192).
# Other packages may differ by board on purpose (the universal image's extra firmware), so only the apps are compared.
HERE=$(cd "$(dirname "$0")/../.." && pwd)
CONFIGS=$HERE/buildroot/configs
fails=0

apps() {
    grep -oE '^BR2_PACKAGE_(BANANA[A-Z0-9_]*|DRASTIC|SUPERDRASTIC)=y' "$CONFIGS/$1" | sort
}

TMP=$(mktemp -d) || exit 1
trap 'rm -rf "$TMP"' EXIT

for c in banana_rgds_defconfig banana_rgds_plus_defconfig banana_universal_defconfig; do
    [ -f "$CONFIGS/$c" ] || { echo "FAIL defconfigs: no buildroot/configs/$c"; fails=$((fails + 1)); }
done
[ $fails = 0 ] || exit $fails

apps banana_rgds_defconfig > "$TMP/ref"
[ -s "$TMP/ref" ] || { echo "FAIL defconfigs: banana_rgds_defconfig asks for no Banana app"; exit 1; }

for c in banana_rgds_plus_defconfig banana_universal_defconfig; do
    apps "$c" > "$TMP/this"
    if ! cmp -s "$TMP/ref" "$TMP/this"; then
        echo "FAIL defconfigs: $c asks for other Banana apps than banana_rgds_defconfig"
        echo "  missing from $c: $(comm -23 "$TMP/ref" "$TMP/this" | tr '\n' ' ')"
        echo "  only in $c: $(comm -13 "$TMP/ref" "$TMP/this" | tr '\n' ' ')"
        fails=$((fails + 1))
    fi
done

[ $fails = 0 ] && echo "defconfigs: all passed"
exit $fails
