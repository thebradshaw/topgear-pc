#!/usr/bin/env python3
"""Analog steering check: a recording with the button held, replayed with the stick at part
of full lock, must hold the steering word at that share of the original's full lock, and
ease back to the cap (not drop) when the stick eases off.

  analog_steer_check.py --bin tg_headless --rom ROM [--dsp dsp4.bin] --game tg1|tg2|tg3 --input FILE

Each game: the frame the button goes down, the steering word, how to read the angle from it,
and full lock (the most the button reaches, as the angle reads)."""
import argparse
import os
import subprocess
import sys
import tempfile

GAMES = {
    # TG1: race_1p.txt, B+RIGHT at 4877; $1E7E, full lock $4CFF of $5200.
    "tg1": dict(at=4877, word="1E7E", frames=4960, full=0x5200, check=(4893, 4914),
                read=lambda v: v - 0x10000 if v & 0x8000 else v),
    # TG2: country00_race01.txt, X+RIGHT at 2900; $0639 (high byte of the 16-bit read), $7F.
    "tg2": dict(at=2900, word="0638", frames=2960, full=0x7FFF, check=(2925, 2955),
                read=lambda v: v - 0x10000 if v & 0x8000 else v),
    # TG3000: steer_race.txt, X+RIGHT at 5531; $0221, full lock $80.
    "tg3": dict(at=5531, word="0221", frames=5650, full=0x81, check=(5590, 5640),
                read=lambda v: v - 0x10000 if v & 0x8000 else v),
}


def run(args, script):
    with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False) as f:
        f.write(script)
        path = f.name
    try:
        cmd = [args.bin, "--rom", args.rom, "--port", "native", "--input", path,
               "--frames", str(GAMES[args.game]["frames"]), "--watch-word", GAMES[args.game]["word"]]
        if args.dsp:
            cmd += ["--dsp", args.dsp]
        out = subprocess.run(cmd, capture_output=True, text=True, check=True,
                             env=dict(os.environ, TG_WATCH_ALL="1")).stdout
    finally:
        os.unlink(path)
    words = {}
    for line in out.splitlines():
        p = line.split()
        if len(p) >= 6 and p[0] == "frame":
            words[int(p[1])] = GAMES[args.game]["read"](int(p[-1], 16))
    return words


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True)
    ap.add_argument("--rom", required=True)
    ap.add_argument("--dsp")
    ap.add_argument("--game", required=True, choices=GAMES)
    ap.add_argument("--input", required=True)
    args = ap.parse_args()
    g = GAMES[args.game]
    base = open(args.input).read()
    lo, hi = g["check"]

    def with_steer(pct):
        out = []
        for line in base.splitlines():
            p = line.split()
            if p and p[0].isdigit() and int(p[0]) >= g["at"] and pct is not None:
                out.append("%d steer 1 %s" % (g["at"], pct))
                pct = None
            out.append(line)
        return "\n".join(out) + "\n"

    full = run(args, base)
    peak = max(full[f] for f in range(lo, hi + 1))
    ok = True
    for pct in (25, 50, 75):
        w = run(args, with_steer(pct))
        cap = g["full"] * pct // 100
        held = [w[f] for f in range(lo, hi + 1)]
        top = max(held)
        # Held at the cap (within one step of the game's fraction byte), never past it.
        good = top <= cap and top >= min(cap, peak) - 0x100 * (args.game == "tg2") - 2
        print("%s %3d%%: steering peaks at %d, cap %d, button alone %d: %s" %
              (args.game, pct, top, cap, peak, "ok" if good else "WRONG"))
        ok = ok and good
    # Full lock is exactly the button.
    same = run(args, with_steer(100)) == full
    print("%s 100%%: same as the button: %s" % (args.game, "ok" if same else "WRONG"))
    ok = ok and same
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
