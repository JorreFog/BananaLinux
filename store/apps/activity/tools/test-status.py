#!/usr/bin/env python3
"""Regression test for #367: the battery percentage ran into the battery icon in Activity's status row.

"100%" is wider than "27%" and started at a fixed x, so its last glyph reached the battery box. The box now sits
past the widest percentage. Renders with --smoke at a made-up battery charge and checks where the ink of the "100%"
and "7%" ends: it must leave a clear gap before the box.

    python3 -I tools/test-status.py ./activity-host

Renders into a temp dir and reads the top screen's PPM; exit 0 = pass, 1 = fail.
"""
import os
import subprocess
import sys
import tempfile

W, H = 640, 480
INK = (0xF1, 0xED, 0xE2)  # C_INK, the ink of the status row
TEXT_X0 = 44  # where the percentage starts
BOX_X = 90  # the battery box's left edge
TEXT_Y0, TEXT_Y1 = 18, 42
GAP = 2  # clear pixels the text must leave before the box (the box is at 90, "100%" ends at 87)


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    parts = data.split(b"\n", 3)
    w, h = (int(v) for v in parts[1].split())
    return w, h, parts[3]


def rendered_ink(binary, tmp, pct):
    root = os.path.join(tmp, "card-%d" % pct)
    os.makedirs(os.path.join(root, "banana"), exist_ok=True)
    prefix = os.path.join(root, "shot")
    subprocess.run([binary, "--root", root, "--smoke", prefix, "--view", "library", "--power", str(pct),
                    "--size", "%dx%d" % (W, H)], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    w, _, px = read_ppm(prefix + "-top.ppm")
    xs = []
    for y in range(TEXT_Y0, TEXT_Y1):
        for x in range(TEXT_X0, BOX_X):
            o = (y * w + x) * 3
            if tuple(px[o:o + 3]) == INK:
                xs.append(x)
    return xs


def main():
    binary = os.path.abspath(sys.argv[1])
    fails = 0
    with tempfile.TemporaryDirectory() as tmp:
        for pct in (100, 7):
            xs = rendered_ink(binary, tmp, pct)
            if not xs:
                print("FAIL %d%%: no ink where the percentage should be" % pct)
                fails += 1
            elif max(xs) > BOX_X - GAP:
                print("FAIL %d%%: the percentage ends at x=%d, with no clear space before the box at %d"
                      % (pct, max(xs), BOX_X))
                fails += 1
            else:
                print("ok   %d%%: the percentage ends at x=%d, %d pixels before the box at %d"
                      % (pct, max(xs), BOX_X - max(xs), BOX_X))
    print("PASS" if not fails else "FAILED (%d)" % fails)
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
