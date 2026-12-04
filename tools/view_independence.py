#!/usr/bin/env python3
"""Checks that, with high frame rate on, player 2's view doesn't depend on player 1.

In a 2-player race the top view's objects are in OAM for the top of the screen and the
bottom view's for the rest. The in-between frames once moved every object by how far the
top view's object in the same OAM slot had moved, so player 2's car and the cars around it
shook whenever player 1 accelerated. This runs two recordings that differ only in player
1's input (tests/inputs/interp_2p_idle.txt and interp_2p_accel.txt) with --interp-steps 2
and requires player 2's view, in-between frames included, to be the same in both (the map
in its corner shows player 1 too, so it's left out). Exit 0 when they match.

  tools/view_independence.py --bin build/tg_headless --rom ROM --inputs tests/inputs
"""

import argparse
import os
import subprocess
import sys
import tempfile

FIRST, LAST = 5550, 5800  # player 2 is up to speed, player 1 sets off at 5600
VIEW2 = 112  # the bottom view's first pixel row
MAP = (48, 40)  # the map at the bottom view's top left: width, height


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    parts = data.split(maxsplit=4)
    if parts[0] != b"P6":
        raise ValueError(path + ": not a P6 picture")
    w, h = int(parts[1]), int(parts[2])
    return w, h, parts[4][: w * h * 3]


def view2(path):
    w, h, px = read_ppm(path)
    rows = []
    for y in range(VIEW2, h):
        row = bytearray(px[y * w * 3:(y + 1) * w * 3])
        if y - VIEW2 <= MAP[1]:
            row[: (MAP[0] + 1) * 3] = bytes((MAP[0] + 1) * 3)
        rows.append(bytes(row))
    return rows


def run(args, script, out):
    os.makedirs(out)
    cmd = [args.bin, "--rom", args.rom, "--port", "off", "--native-from", "5300",
           "--interp-steps", "2", "--input", script, "--frames", str(LAST),
           "--shots-every", "1", "--shots-from", str(FIRST), "--shots-dir", out]
    subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True)
    ap.add_argument("--rom", required=True)
    ap.add_argument("--inputs", required=True, help="the tests/inputs directory")
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        idle, accel = os.path.join(tmp, "idle"), os.path.join(tmp, "accel")
        run(args, os.path.join(args.inputs, "interp_2p_idle.txt"), idle)
        run(args, os.path.join(args.inputs, "interp_2p_accel.txt"), accel)
        names = sorted(n for n in os.listdir(idle) if n.endswith(".ppm"))
        between = sum(1 for n in names if "_" in n)
        if between == 0:
            print("no in-between frames were made")
            return 1
        bad = [n for n in names if view2(os.path.join(idle, n)) != view2(os.path.join(accel, n))]
        if bad:
            print("player 2's view changes with player 1's input in %d of %d pictures, first %s"
                  % (len(bad), len(names), bad[0]))
            return 1
        print("player 2's view is the same in all %d pictures (%d in-between)" % (len(names), between))
        return 0


if __name__ == "__main__":
    sys.exit(main())
