#!/usr/bin/env python3
"""Checks that Top Gear 2 drives the same with smooth motion on and off.

Smooth motion runs the race's update every frame instead of every third. The original
scales most of the car's movement by the frames ($F8), but some of its arithmetic leaves a
fixed amount once an update, which smooth motion must spread over three. This runs the C
port at the original's pace (--race-frames 3) and with smooth motion (--race-frames 1) and
compares:

- the nitro's length (tests/inputs/topgear2/nitro.txt, $062C counting down);
- the drift through the first bend with no steering (first_race.txt, lateral $0204/$0206);
- a race driven by tg_headless's self-steering driver (TG_AUTOSTEER): the tyres squeal
  ($0670 skid flags) in both, and the first lap takes about as long.

  tools/tg2_smooth_pace.py --bin build/tg_headless --rom "Top Gear 2 (USA).sfc" --inputs tests/inputs/topgear2
"""

import argparse
import os
import subprocess
import sys


def run(args, rom, script, frames, race_frames, watch, env_extra=None):
    env = dict(os.environ)
    env.update({"TG_WATCH": ",".join(watch), "TG_WATCH_EVERY": "1"})
    env.update(env_extra or {})
    out = subprocess.run([args.bin, "--rom", rom, "--port", "native", "--race-frames", str(race_frames),
                          "--input", script, "--frames", str(frames)],
                         env=env, capture_output=True, text=True, check=True).stdout
    rows = {}
    for line in out.splitlines():
        p = line.split()
        if len(p) < 3 or p[0] != "frame" or "=" not in p[2]:
            continue
        rows[int(p[1])] = {k: int(v, 16) for k, v in (x.split("=") for x in p[2:])}
    return rows


def lateral(kv):
    hi = kv["0206"] - 0x10000 if kv["0206"] >= 0x8000 else kv["0206"]
    return hi * 0x10000 + kv["0204"]


def nitro_frames(rows):
    on = [f for f in sorted(rows) if f >= 2400 and rows[f]["062C"]]
    return on[-1] - on[0] + 1 if on else 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True)
    ap.add_argument("--rom", required=True)
    ap.add_argument("--inputs", required=True, help="tests/inputs/topgear2")
    args = ap.parse_args()
    failures = []

    nitro = {rf: nitro_frames(run(args, args.rom, os.path.join(args.inputs, "nitro.txt"), 3000, rf, ["062C"]))
             for rf in (3, 1)}
    print("nitro frames: original pace %d, smooth %d (the original: about 420-450)" % (nitro[3], nitro[1]))
    if nitro[3] < 380 or abs(nitro[1] - nitro[3]) > nitro[3] * 0.03:
        failures.append("nitro length")

    first = os.path.join(args.inputs, "first_race.txt")
    drift = {}
    for rf in (3, 1):
        rows = run(args, args.rom, first, 2190, rf, ["0204", "0206"])
        drift[rf] = lateral(rows[2184]) - lateral(rows[2160])
    print("drift in the first bend (frames 2160-2184): original pace %d, smooth %d" % (drift[3], drift[1]))
    if drift[3] >= 0 or abs(drift[1] - drift[3]) > abs(drift[3]) * 0.1:
        failures.append("drift in the bend")

    steer = {"TG_AUTOSTEER": "2000", "TG_AUTOSTEER_HOLD": "5"}
    for rf in (3, 1):
        rows = run(args, args.rom, first, 5000, rf, ["0204", "0206", "0670", "0660"], steer)
        start = min(f for f in rows if f > 1800 and rows[f]["0660"] == 1)
        lap = min((f for f in rows if f > start and rows[f]["0660"] == 2), default=None)
        skid = sum(1 for f in rows if f >= start and rows[f]["0670"] & 0x19)
        drift[rf] = (lap - start if lap else None, skid)
    print("self-steered first lap (frames, skidding frames): original pace %s, smooth %s" % (drift[3], drift[1]))
    (lap3, skid3), (lap1, skid1) = drift[3], drift[1]
    if not lap3 or not lap1 or abs(lap1 - lap3) > lap3 * 0.05:
        failures.append("lap time")
    if skid3 == 0 or skid1 < skid3 * 0.4:
        failures.append("tyres squealing")

    if failures:
        print("FAILED: " + ", ".join(failures))
        return 1
    print("ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
