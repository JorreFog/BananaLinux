#!/bin/bash
# make-runtime.sh <pocket-native source at a release tag> <out dir>: Pocket Native's handheld program (no games) for
# BananaOS, built with BananaOS's own toolchain (output/rgds-plus/host: its glibc), as the zip the image's package and the
# Store's entry install: pocket-native/{pocket-native, power.sh, titles/, VERSION, licences}. Rust >= the source's
# rust-version (1.95 for 0.6.x) from rustup; Buildroot's own Rust is older, so the image takes this zip.
#   tools/pocket-native/make-runtime.sh ~/src-ext/pocket-native-up out/
set -euo pipefail
src=$(realpath "$1"); out=$(realpath -m "$2")
bl=$(cd "$(dirname "$0")/../.." && pwd)
tc=${BANANA_TOOLCHAIN:-$bl/output/rgds-plus/host/bin}
[ -x "$tc/aarch64-linux-gcc" ] || tc=$HOME/BananaLinux/output/rgds-plus/host/bin
ver=$(sed -n '/^\[workspace.package\]/,/^\[/{s/^version = "\(.*\)"/\1/p}' "$src/Cargo.toml")
[ -n "$ver" ] || { echo "no version in $src/Cargo.toml" >&2; exit 1; }
export PATH=$HOME/.cargo/bin:$PATH CARGO_TARGET_DIR=${CARGO_TARGET_DIR:-$out/target}
export CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_LINKER=$tc/aarch64-linux-gcc CC_aarch64_unknown_linux_gnu=$tc/aarch64-linux-gcc
(cd "$src" && cargo build --release --locked --target aarch64-unknown-linux-gnu -p pocket-native)
st=$out/stage; rm -rf "$st"; pn=$st/pocket-native; mkdir -p "$pn"
"$tc/aarch64-linux-strip" -o "$pn/pocket-native" "$CARGO_TARGET_DIR/aarch64-unknown-linux-gnu/release/pocket-native"
cp -r "$src/titles" "$pn/titles"
cp "$src/scripts/device/power.sh" "$src/LICENSE" "$src/CREDITS.md" "$src/assets/fonts/OFL.txt" "$pn/"
(cd "$src" && python3 -I tools/third_party.py "$pn/THIRD_PARTY_LICENSES.txt" >/dev/null)
printf '%s\n' "$ver" > "$pn/VERSION"
printf 'Pocket Native %s (github.com/whovian64/pocket-native, MIT), commit %s, built for BananaOS (aarch64, its glibc)\n' \
    "$ver" "$(git -C "$src" rev-parse HEAD)" > "$pn/SOURCE.txt"
chmod 755 "$pn/pocket-native" "$pn/power.sh"
zip=$out/pocket-native-bananaos-$ver-aarch64.zip; rm -f "$zip"
# (no zip on this PC: Python's zipfile, the Unix modes kept for the Store's unpacker)
python3 -I - "$st" "$zip" <<'PY'
import os, sys, zipfile
st, zp = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(zp, "w", zipfile.ZIP_DEFLATED) as z:
    for d, ds, fs in os.walk(st):
        ds.sort()
        for f in sorted(fs):
            p = os.path.join(d, f); a = os.path.relpath(p, st)
            i = zipfile.ZipInfo.from_file(p, a); i.compress_type = zipfile.ZIP_DEFLATED
            with open(p, "rb") as fh: z.writestr(i, fh.read())
PY
echo "$zip $(stat -c %s "$zip") $(sha256sum "$zip" | cut -d' ' -f1)"
