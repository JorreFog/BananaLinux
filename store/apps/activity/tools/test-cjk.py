#!/usr/bin/env python3
"""Regression test for #405: CJK game names and the translated labels.

1. A CJK game name draws its glyphs from the CJK font, not as "?" (the baked Pixelify has none).
2. A Latin name draws the same with and without that font (the fallback is only for glyphs the baked font lacks).
3. With the language zh-cn the labels that have a translation in ui/assets/lang/zh-cn.tsv draw translated, and
   English draws as before.

    python3 -I tools/test-cjk.py ./activity-host ../../../ui/assets/rnds

Renders with --smoke into a temp dir and compares pixels; exit 0 = pass, 1 = fail.
"""
import os
import subprocess
import sys
import tempfile
import time

W, H = 640, 480


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    parts = data.split(b"\n", 3)
    return parts[3]


def render(binary, tmp, name, title, assets, lang=""):
    root = os.path.join(tmp, name)
    os.makedirs(os.path.join(root, "banana"), exist_ok=True)
    now = int(time.time())
    with open(os.path.join(root, "banana", "playstats.tsv"), "w", encoding="utf-8") as f:
        f.write("nds/%s.nds\t3\t3600\t%d\t-1\t0\n" % (title, now - 3600))
    if lang:
        with open(os.path.join(root, "banana", "settings.conf"), "w", encoding="utf-8") as f:
            f.write("language=%s\n" % lang)
    prefix = os.path.join(root, "shot")
    env = dict(os.environ, BANANA_ASSETS=assets)
    subprocess.run([binary, "--root", root, "--smoke", prefix, "--view", "library", "--period", "all",
                    "--size", "%dx%d" % (W, H)], check=True, stdout=subprocess.DEVNULL, env=env)
    return read_ppm(prefix + "-top.ppm"), read_ppm(prefix + "-bottom.ppm")


def main():
    binary = os.path.abspath(sys.argv[1])
    assets = os.path.abspath(sys.argv[2])
    none = os.path.join(assets, "no-such-dir")
    fails = 0

    def check(ok, msg):
        nonlocal fails
        print(("ok   " if ok else "FAIL ") + msg)
        if not ok:
            fails += 1

    with tempfile.TemporaryDirectory() as tmp:
        cjk = render(binary, tmp, "cjk", "ポケモン 黒", assets)
        cjk_off = render(binary, tmp, "cjk-off", "ポケモン 黒", none)
        q = render(binary, tmp, "q", "???? ?", none)
        check(cjk_off[1] == q[1], "without the CJK font a CJK name still draws as '?' (the old way)")
        check(cjk[1] != cjk_off[1], "a CJK name draws glyphs, not '?'")
        # (the glyphs are ink: the screen differs from the one with the name's characters blank)
        blank = render(binary, tmp, "blank", "      ", assets)
        check(cjk[1] != blank[1], "a CJK name leaves ink on the screen")

        lat = render(binary, tmp, "lat", "Pokémon Platinum", assets)
        lat_off = render(binary, tmp, "lat-off", "Pokémon Platinum", none)
        check(lat == lat_off, "a Latin name draws the same with the CJK font there")

        zh = render(binary, tmp, "zh", "Tetris", assets, "zh-cn")
        zh_off = render(binary, tmp, "zh-off", "Tetris", none, "zh-cn")
        en = render(binary, tmp, "en", "Tetris", assets)
        check(zh[0] != en[0], "the top bar's title is translated under zh-cn")
        check(zh_off == en, "no translation files: English, as before")
    print("PASS" if not fails else "FAILED (%d)" % fails)
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
