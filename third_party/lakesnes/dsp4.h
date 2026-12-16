// Top Gear 3000's DSP-4 cartridge chip, done in C so the game runs without a dump of the
// chip's firmware. Not part of LakeSnes upstream; from TP4Droid.
//
// It keeps the chip's own working state (its 256-word data memory, accumulators, flags and
// so on) and answers the game word for word as the chip does, taking as long as the chip
// does: it counts the chip's instructions for each answer and keeps the chip's clock, so
// the game's code waiting on it sees the same timing. Top Gear 3000's tests give the same
// RAM and pictures with it as with the chip run from its firmware (necdsp.c).
#ifndef DSP4_H
#define DSP4_H

#include <stdbool.h>
#include <stdint.h>

typedef struct Dsp4Flags {
  bool s, z, c;  // sign, zero, carry of the last operation on that accumulator
} Dsp4Flags;

typedef struct Dsp4 {
  uint16_t ram[256];
  uint16_t a, b, k, l, tr, trb, rp, dr, sr;
  uint8_t dp;
  Dsp4Flags fa, fb;
  // Where the work stopped to wait for the game, and the routines it was in.
  uint16_t resume;
  uint16_t stack[8];
  uint8_t sp;
  uint8_t mode;  // which road command is running (1, 0xd or 7)
  // How long the chip takes, in its instructions: busy counts as the work goes; k1 is how
  // many it took from the last transfer to being ready for the next, k2 how many more it ran
  // after that before stopping to wait.
  uint32_t busy, k1, k2;
  // The chip's clock, as necdsp.c keeps it: the SNES master cycles caught up to (and the
  // part of one past that), the instructions it has run by then, and the instruction counts
  // at which it is next ready (raises RQM) and stops to wait.
  uint64_t cycles, frac, steps, readyAt, waitAt;
} Dsp4;

// `now` is the SNES master cycle count at each access.
void dsp4_reset(Dsp4* d, uint64_t now);
uint8_t dsp4_readDr(Dsp4* d, uint64_t now);
uint8_t dsp4_readSr(Dsp4* d, uint64_t now);
void dsp4_writeDr(Dsp4* d, uint8_t val, uint64_t now);
// Lets the chip finish what it is doing at once, taking no time (as necdsp_runUntilReady,
// for the routines translated to C).
void dsp4_sync(Dsp4* d, uint64_t now);

#endif
