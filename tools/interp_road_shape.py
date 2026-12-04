#!/usr/bin/env python3
"""Checks that high frame rate's in-between pictures keep the road's shape.

Runs a recording with --interp-steps 2 and, for each frame, compares the halfway picture
with the frames either side: on every row of the top view where the road's left and right
edges (its first and last asphalt pixels) barely move between the two frames, the halfway
picture's edges must lie between them. A road drawn with the width of a nearer row bends
its edges outward near the bottom of the view, outside both frames.

  tools/interp_road_shape.py --bin build/tg_headless --rom ROM --input tests/inputs/race_1p.txt \
      --from 6000 --frames 6400
"""

import argparse
import os
import subprocess
import sys
import tempfile

ASPHALT = {(41, 66, 66), (66, 82, 82)}
FIRST_ROW, LAST_ROW = 30, 108  # the top view's road
SLACK = 2  # pixels of rounding allowed
MAX_BAD_ROWS = 8  # rows per picture allowed outside (a car passing can cover the edge)


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    # "P6\n<w> <h>\n255\n" then the pixels (which may start with whitespace bytes).
    header = data.split(b"\n", 3)
    w, h = (int(v) for v in header[1].split())
    return w, h, header[3]


def edges(path):
    w, h, px = read_ppm(path)
    out = {}
    for y in range(FIRST_ROW, LAST_ROW):
        row = px[y * w * 3:(y + 1) * w * 3]
        xs = [x for x in range(w) if (row[x * 3], row[x * 3 + 1], row[x * 3 + 2]) in ASPHALT]
        if len(xs) >= 6 and xs[0] > 0 and xs[-1] < w - 1:
            out[y] = (xs[0], xs[-1])
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True)
    ap.add_argument("--rom", required=True)
    ap.add_argument("--input", required=True)
    ap.add_argument("--from", dest="start", type=int, required=True)
    ap.add_argument("--frames", type=int, required=True)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as d:
        subprocess.run([args.bin, "--rom", args.rom, "--port", "native", "--frames", str(args.frames),
                        "--input", args.input, "--interp-steps", "2", "--shots-every", "1",
                        "--shots-dir", d, "--shots-from", str(args.start)],
                       check=True, stdout=subprocess.DEVNULL)
        checked = 0
        failed = []
        for n in range(args.start + 1, args.frames + 1):
            prev, cur, mid = (os.path.join(d, f"frame{n - 1:06d}.ppm"), os.path.join(d, f"frame{n:06d}.ppm"),
                              os.path.join(d, f"frame{n:06d}_1.ppm"))
            if not (os.path.exists(prev) and os.path.exists(cur) and os.path.exists(mid)):
                continue
            ep, ec, em = edges(prev), edges(cur), edges(mid)
            bad = 0
            for y in ec:
                if y not in ep or y not in em:
                    continue
                for side in (0, 1):
                    a, b, m = ep[y][side], ec[y][side], em[y][side]
                    if abs(a - b) > 4:
                        continue  # a stripe or a car: not a steady edge
                    if m < min(a, b) - SLACK or m > max(a, b) + SLACK:
                        bad += 1
            checked += 1
            if bad > MAX_BAD_ROWS:
                failed.append((n, bad))
        print(f"{checked} in-between pictures checked, {len(failed)} with the road bent")
        for n, bad in failed[:10]:
            print(f"  frame {n}: {bad} edge rows outside the frames either side")
        if checked == 0:
            print("no pictures to check")
            return 1
        return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
