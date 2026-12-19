// Top Gear 3000's DSP-4, done in C (see dsp4.h).
//
// The chip is a NEC uPD77C25: two 16-bit accumulators A and B with sign/zero/carry flags, a
// 16x16 multiplier (K*L, read back as M:N, the product shifted left one), temporaries TR and
// TRB, a 256-word data memory addressed through DP, a pointer RP into a constant table, and
// one 16-bit data register DR that the game reads and writes a byte at a time. The game
// sends a command word, then the words that command takes, and reads the results back;
// whenever the chip wants the next transfer it raises RQM in its status register and waits.
//
// The code below is written as the chip's commands, each one a sequence of steps on that
// state. A command can stop in the middle to wait for the game (WAIT), so the work runs as
// a resumable routine: `resume` and a small call stack say where to carry on, and every value
// that lives across a wait is in the Dsp4 struct (which is what makes it saveable).

#include "dsp4.h"

#include <string.h>

enum { RQM = 0x8000, DRS = 0x1000 };

// ---- arithmetic, with the flags the chip keeps ----

static uint16_t setFlags(Dsp4Flags* f, uint16_t r, bool c) {
  f->s = r >> 15;
  f->z = r == 0;
  f->c = c;
  return r;
}
static uint16_t add(Dsp4Flags* f, uint16_t q, uint16_t p) { uint16_t r = q + p; return setFlags(f, r, r < q); }
static uint16_t adc(Dsp4Flags* f, uint16_t q, uint16_t p, bool c) { uint16_t r = q + p + c; return setFlags(f, r, r < q); }
static uint16_t sub(Dsp4Flags* f, uint16_t q, uint16_t p) { uint16_t r = q - p; return setFlags(f, r, r > q); }
static uint16_t inc(Dsp4Flags* f, uint16_t q) { uint16_t r = q + 1; return setFlags(f, r, r < q); }
static uint16_t dec(Dsp4Flags* f, uint16_t q) { uint16_t r = q - 1; return setFlags(f, r, r > q); }
static uint16_t and(Dsp4Flags* f, uint16_t q, uint16_t p) { return setFlags(f, q & p, false); }
static uint16_t or(Dsp4Flags* f, uint16_t q, uint16_t p) { return setFlags(f, q | p, false); }
static uint16_t xor(Dsp4Flags* f, uint16_t q, uint16_t p) { return setFlags(f, q ^ p, false); }
static uint16_t not(Dsp4Flags* f, uint16_t q) { return setFlags(f, ~q, false); }
static uint16_t shr1(Dsp4Flags* f, uint16_t q) { return setFlags(f, (q >> 1) | (q & 0x8000), q & 1); }
// The bit shifted in is the other accumulator's carry.
static uint16_t shl1(Dsp4Flags* f, uint16_t q, bool c) { return setFlags(f, (uint16_t) (q << 1 | c), q >> 15); }
static uint16_t shl2(Dsp4Flags* f, uint16_t q) { return setFlags(f, (uint16_t) (q << 2 | 3), false); }
static uint16_t shl4(Dsp4Flags* f, uint16_t q) { return setFlags(f, (uint16_t) (q << 4 | 15), false); }
static uint16_t xchg(Dsp4Flags* f, uint16_t q) { return setFlags(f, (uint16_t) (q << 8 | q >> 8), false); }

// The product of K and L as the chip gives it: M is the high word, N the low, of K*L*2.
static uint16_t mulM(const Dsp4* d) { return (uint16_t) (((int32_t) (int16_t) d->k * (int16_t) d->l) >> 15); }
static uint16_t mulN(const Dsp4* d) { return (uint16_t) ((uint32_t) ((int32_t) (int16_t) d->k * (int16_t) d->l) << 1); }

// The chip's constant table: reciprocals 0x4000/n for n = 1 to 90, then the three 5-bit
// colour channel masks of a SNES colour.
static uint16_t rom(uint16_t i) {
  i &= 0x3ff;
  if(i >= 1 && i <= 90) return (uint16_t) (0x4000 / i);
  if(i == 91) return 0x7c00;
  if(i == 92) return 0x03e0;
  if(i == 93) return 0x001f;
  return 0;
}

// DP's low four bits count on their own, wrapping inside the row of 16.
static uint8_t dpInc(uint8_t dp) { return (uint8_t) ((dp & 0xf0) | ((dp + 1) & 0x0f)); }

#define A d->a
#define B d->b
#define K d->k
#define L d->l
#define TR d->tr
#define TRB d->trb
#define RP d->rp
#define DP d->dp
#define FA d->fa
#define FB d->fb
#define RAM d->ram
#define M mulM(d)
#define N mulN(d)
// n more of the chip's instructions run (see WAIT below).
#define COST(n) (d->busy += (n))

// ---- routines that never wait ----

// Sprite line budgets. RAM 0x00-0x77 holds a byte per screen line (the high byte of each
// word for the even line, the low byte for the odd one) counting the sprite room left on it.
// Takes `size` off the lines a sprite covers, starting at the line in B: 16 lines (two units
// each) for the big sprites, 8 lines (one unit each) for the small ones. Returns with A's
// carry set if a line had no room.
static void fail(Dsp4* d) {
  COST(2);
  A = 1;
  A = shr1(&FA, A);
}

static void reserve(Dsp4* d, bool big) {
  uint16_t half = big ? 0x0200 : 0x0100, full = big ? 0x0202 : 0x0101;
  int last = big ? 8 : 4;  // the closing word; full words are 1 to last - 1
  int pos;
  TRB = B;
  B = shr1(&FB, B);
  COST(2);
  if(FB.c) {
    // Odd first line: the low byte of the first word on its own.
    COST(1);
    if(!FB.s) {
      TR = half;
      DP = (uint8_t) B;
      A = RAM[DP];
      A = xchg(&FA, A);
      A = sub(&FA, A, TR);
      COST(6);
      if(FA.s) {
        fail(d);
        return;
      }
      A = xchg(&FA, A);
      B = inc(&FB, B);
      RAM[DP] = A;
      COST(2);
    } else {
      // Above the screen: start at the first line that's on it (TR is left as it was).
      for(pos = 1;; pos++) {
        B = inc(&FB, B);
        COST(2);
        if(!FB.s) goto have;
        if(pos == last) {
          fail(d);
          return;
        }
      }
    }
  }
  TR = full;
  COST(2);
  if(!FB.s) {
    pos = 1;
  } else {
    for(pos = 2;; pos++) {
      B = inc(&FB, B);
      COST(2);
      if(!FB.s) break;
      if(pos == last) {
        if(!big) {
          B = inc(&FB, B);
          COST(1);
        }
        fail(d);
        return;
      }
    }
  }
have:
  for(; pos < last; pos++) {
    DP = (uint8_t) B;
    A = RAM[DP];
    A = sub(&FA, A, TR);
    COST(4);
    if(FA.s) goto undo;
    uint16_t t = A;
    A = xchg(&FA, A);
    K = t;
    COST(2);
    if(FA.s) goto undo;
    B = inc(&FB, B);
    RAM[DP] = K;
    COST(1);
  }
  // The closing word: whole if the sprite started on an even line, else its high byte.
  DP = (uint8_t) B;
  A = TRB;
  A = shr1(&FA, A);
  COST(4);
  if(!FA.c) {
    A = RAM[DP];
    A = sub(&FA, A, TR);
    uint16_t t = A;
    A = xchg(&FA, A);
    K = t;
    COST(4);
    if(FA.c) goto undo;
    RAM[DP] = K;
    COST(1);
    return;
  }
  TR = half;
  A = RAM[DP];
  A = sub(&FA, A, TR);
  TR = full;
  COST(5);
  if(FA.s) goto undo;
  {
    uint16_t t = A;
    A = shl2(&FA, A);
    RAM[DP] = t;
  }
  COST(1);
  return;
undo:
  // Gives back what was taken from the earlier words (the chip only does this while the
  // index is negative, so in practice it doesn't).
  for(; pos > 1; pos--) {
    B = dec(&FB, B);
    COST(2);
    if(!FB.s) {
      fail(d);
      return;
    }
    DP = (uint8_t) B;
    A = RAM[DP];
    A = add(&FA, A, TR);
    RAM[DP] = A;
    COST(4);
  }
  B = dec(&FB, B);
  A = TRB;
  COST(2);
  if(!FB.s) {
    fail(d);
    return;
  }
  A = shr1(&FA, A);
  COST(2);
  if(!FA.c) {
    fail(d);
    return;
  }
  TR = 2;
  DP = (uint8_t) B;
  A = RAM[DP];
  A = add(&FA, A, TR);
  RAM[DP] = A;
  COST(5);
  fail(d);
}

// Adds the sprite's two bits (x bit 8 and size) to the OAM high table it builds at RAM
// 0xf0-0xff: RAM 0xee points at the word being filled, RAM 0xef holds the two-bit mask of
// the next slot in it.
static void highBits(Dsp4* d, bool big) {
  TR = 0x0100;
  TRB = big ? 0xaaaa : 0x0000;
  A = and(&FA, A, TR);
  COST(4);
  if(!FA.z) {
    TRB = big ? 0xffff : 0x5555;
    COST(big ? 1 : 2);
  }
  A = TRB;
  A = and(&FA, A, RAM[0xef]);
  B = RAM[0xef];
  B = shl1(&FB, B, FA.c);
  DP = (uint8_t) RAM[0xee];
  A = or(&FA, A, RAM[DP]);
  B = shl1(&FB, B, FA.c);
  RAM[DP] = A;
  COST(7);
  if(!FB.c) {
    RAM[0xef] = B;
    COST(2);
    return;
  }
  COST(4);
  B = shl2(&FB, B);
  A = RAM[0xee];
  A = inc(&FA, A);
  RAM[0xef] = B;
  RAM[0xee] = A;
}

// One step along a road edge for command 8: j picks the edge (0-3). Advances the 32-bit
// position RAM 0x6j:0x5j by the slope RAM 0x1j times 1/RAM 0x3j, then gives (in A and RAM
// 0x9j) the position plus the offset RAM 0xej, held between RAM 0x8j and RAM 0x7j.
static void edgeStep(Dsp4* d, int j) {
  RP = RAM[0x30 + j] & 0x3ff;
  K = RAM[0x10 + j];
  L = rom(RP);
  A = RAM[0x50 + j];
  A = add(&FA, A, N);
  B = RAM[0x60 + j];
  B = adc(&FB, B, M, FA.c);
  RAM[0x50 + j] = A;
  RAM[0x60 + j] = B;
  B = add(&FB, B, RAM[0xe0 + j]);
  uint16_t t = B;
  B = sub(&FB, B, RAM[0x70 + j]);
  A = t;
  COST(9);
  if(!FB.s) {
    A = RAM[0x70 + j];
    COST(3);
  } else {
    A = sub(&FA, A, RAM[0x80 + j]);
    if(FA.s) A = RAM[0x80 + j];
    else A = add(&FA, A, RAM[0x80 + j]);
    COST(4);
  }
  RAM[0x90 + j] = A;
}

// Command 8: starts the next segment of the four edges from where the last one ended.
static void edgesRestart(Dsp4* d) {
  COST(13);
  for(int j = 0; j < 4; j++) {
    A = RAM[0x20 + j];
    uint16_t t = A;
    A = sub(&FA, A, t);
    RAM[0x60 + j] = t;
    RAM[0x50 + j] = A;
  }
}

// Command 8: clips edge X (0x10/0x12 left, 0x11/0x13 right) against its limit.
static void edgeLimitLeft(Dsp4* d, uint8_t x) {
  A = 0;
  A = add(&FA, A, RAM[x]);
  COST(3);
  if(!FA.s) goto out;
  A = RAM[x ^ 0x70];
  A = add(&FA, A, RAM[x ^ 0xf0]);
  uint16_t t = A;
  A = sub(&FA, A, RAM[x ^ 0x90]);
  B = t;
  COST(4);
  if(FA.s) goto out;
  t = B;
  B = sub(&FB, B, t);
  RAM[x ^ 0x90] = t;
  COST(1);
  return;
out:
  B = sub(&FB, B, B);
  COST(1);
}

static void edgeLimitRight(Dsp4* d, uint8_t x) {
  A = 0;
  A = add(&FA, A, RAM[x]);
  COST(3);
  if(FA.s) goto out;
  A = RAM[x ^ 0x70];
  A = add(&FA, A, RAM[x ^ 0xf0]);
  uint16_t t = A;
  A = sub(&FA, A, RAM[x ^ 0x60]);
  B = t;
  COST(4);
  if(!FA.s) goto out;
  t = B;
  B = sub(&FB, B, t);
  RAM[x ^ 0x60] = t;
  COST(1);
  return;
out:
  B = sub(&FB, B, B);
  COST(1);
}

// ---- the chip's work, resumable ----

// COST(n): n more of the chip's instructions run (the time each transfer takes is theirs).
// DRW and DRR, where the chip raises RQM, close the count to being ready (k1); WAIT closes
// the count after it (k2), and its own wait loop is the first instruction once the game is
// back.
#define READY() ((d->sr & RQM) ? 0 : (d->k1 = d->busy, d->busy = 0), d->sr |= RQM)
#define DRW(v) (d->dr = (uint16_t) (v), READY())  // puts a word out (or asks for one)
#define DRR() (READY(), d->dr)                    // takes the word in and asks for the next
#define DRNF() (d->dr)                                              // looks at the word without asking
// Each of these must be on its own line: they use the line number as their resume point.
#define WAIT() do { if(d->sr & RQM) { d->k2 = d->busy; d->resume = __LINE__; return; case __LINE__: d->busy = 1; } else COST(1); } while(0)
#define CALL(f) do { d->stack[d->sp++ & 7] = __LINE__; goto f; case __LINE__:; } while(0)
#define RET() do { d->resume = d->stack[--d->sp & 7]; goto resume; } while(0)

static void run(Dsp4* d) {
  uint16_t t;
resume:
  switch(d->resume) {
  case 0:
top:
  d->sp = 0;
  COST(1);
  DRW(0xffff);
  WAIT();
  A = DRNF();
  t = A;
  A = shr1(&FA, A);
  A = shr1(&FA, A);
  A = shr1(&FA, A);
  A = shr1(&FA, A);
  COST(9);  // and a test of each bit on the way to its command
  if(FA.z) {
    COST(2);
    switch(t) {
      case 0x0: goto multiply;
      case 0x1: goto road;
      case 0x2: goto version;
      case 0x3: goto lines33;
      case 0x4: goto sprites4;
      case 0x5: goto highClear;
      case 0x6: goto highOut;
      case 0x7: goto road7;
      case 0x8: goto edges;
      case 0x9: goto sprites;
      case 0xa: goto colours;
      case 0xb: goto sprite8;
      case 0xc: goto sprite16;
      case 0xd: goto roadD;
      case 0xe: goto lines16;
      case 0xf: goto roadF;
    }
  }
  COST(1);
  switch(t & 0xf) {
    case 0x0: goto road10;
    case 0x1: goto nibbles;
    case 0x2: goto ramTest;
    case 0x3: goto romOut;
    case 0x4: goto size;
  }
  if((t & 0xf) != 0xf) COST(1);
  goto top;

  // ---- 0: signed 16x16 multiply, 32-bit result low word first ----
multiply:
  COST(1);
  DRW(0);
  A = 0;
  COST(1);
  WAIT();
  COST(1);
  K = DRR();
  TR = 0x8000;
  TRB = 0x7fff;
  COST(2);
  WAIT();
  COST(1);
  L = DRR();
  t = A;
  A = add(&FA, A, M);
  B = t;
  A = shr1(&FA, A);
  B = add(&FB, B, N);
  B = shr1(&FB, B);
  B = and(&FB, B, TRB);
  COST(6);
  if(FA.c) {
    B = or(&FB, B, TR);
    COST(1);
  }
  COST(1);
  DRW(B);
  WAIT();
  COST(1);
  DRW(A);
  WAIT();
  COST(1);
  goto top;

  // ---- 2: answers 1 ----
version:
  COST(1);
  DRW(1);
  WAIT();
  COST(1);
  goto top;

  // ---- 3 and 0xe: line budgets for a frame (33 or 16 units on every line) ----
lines33:
  TR = 0x2121;
  goto lines;
lines16:
  TR = 0x1010;
lines:
  B = 0;
  A = 0x78;
  COST(3);
  do {
    A = dec(&FA, A);
    DP = (uint8_t) B;
    B = inc(&FB, B);
    RAM[DP] = TR;
    COST(3);
  } while(!FA.z);
  COST(1);
  goto top;

  // ---- 5: clears the OAM high table ----
highClear:
  B = 0;
  COST(2);
  for(DP = 0xf0;;) {
    RAM[DP] = B;
    DP = dpInc(DP);
    COST(2);
    if((DP & 0xf) == 0) break;
  }
  A = 0xf0;
  B = shl2(&FB, B);
  RAM[0xee] = A;
  RAM[0xef] = B;
  COST(5);
  goto top;

  // ---- 6: sends the OAM high table ----
highOut:
  DP = 0xf0;
  COST(1);
  do {
    COST(1);
    DRW(RAM[DP]);
    DP = dpInc(DP);
    WAIT();
    COST(1);
  } while(DP & 0xf);
  COST(1);
  goto top;

  // ---- 0x11: four nibbles, each from a word times 0x2aa ----
nibbles:
  COST(1);
  DRW(0);
  K = 0x02aa;
  RP = 0;
  B = 0;
  DP = 0;
  TR = 0xfff0;
  TRB = 0x000f;
  COST(7);
  CALL(nibble);
  COST(1);
  CALL(nibble);
  COST(1);
  CALL(nibble);
  COST(1);
  CALL(nibble);
  COST(1);
  DRW(B);
  WAIT();
  COST(1);
  goto top;
nibble:
  WAIT();
  COST(1);
  L = DRR();
  B = shl4(&FB, B);
  A = rom(RP);
  B = and(&FB, B, TR);
  A = add(&FA, A, M);
  A = and(&FA, A, TRB);
  B = or(&FB, B, A);
  COST(5);
  RET();

  // ---- 0x13: sends the constant table ----
romOut:
  B = 0x0400;
  A = 0;
  COST(2);
  do {
    RP = A & 0x3ff;
    A = inc(&FA, A);
    B = dec(&FB, B);
    COST(2);
    DRW(rom(RP));
    WAIT();
    COST(1);
  } while(!FB.z);
  COST(1);
  goto top;

  // ---- 0x14: answers 0x0400 ----
size:
  COST(1);
  DRW(0x0400);
  WAIT();
  COST(1);
  goto top;

  // ---- 0x12: memory test (it ends with 0 for a good memory) ----
ramTest:
  B = 0x5555;
  COST(1);
ramPass:
  A = 0x00ff;
  COST(1);
  do {
    B = not(&FB, B);
    DP = (uint8_t) A;
    A = dec(&FA, A);
    RAM[DP] = B;
    COST(3);
  } while(!FA.s);
  A = 0x00ff;
  COST(1);
  WAIT();
  do {
    B = not(&FB, B);
    DP = (uint8_t) A;
    t = B;
    B = xor(&FB, B, RAM[DP]);
    TRB = t;
    COST(3);
    if(!FB.z) goto ramBad;
    A = dec(&FA, A);
    B = TRB;
    COST(2);
  } while(!FA.s);
  B = not(&FB, B);
  COST(2);
  if(FB.s) goto ramPass;
  COST(1);
  DRW(0);
  WAIT();
  COST(1);
  goto top;
ramBad:
  A = 0x1000;
  A = and(&FA, A, TRB);
  A = or(&FA, A, DP);
  TRB = 0x1100;
  COST(4);
  do {
    B = shr1(&FB, B);
    TR = A;
    A = add(&FA, A, TRB);
    COST(3);
  } while(!FB.c);
  A = 0xe000;
  A = or(&FA, A, TR);
  COST(3);
  DRW(A);
  WAIT();
  COST(1);
  goto top;

  // ---- 0xa: four colour blends ----
colours:
  COST(1);
  DRW(0);
  K = 0x0180;
  COST(2);
  WAIT();
  COST(1);
  RAM[0x02] = DRR();
  DP = 0;
  COST(2);
  CALL(colourNibbles);
  DP = 1;
  COST(1);
  CALL(colourNibbles);
  K = RAM[0x02];
  DP = 0x11;
  COST(2);
  for(;;) {
    // Each of the four: from RAM 0x(i)0 towards RAM 0x(i)1 by the amount.
    A = RAM[DP];
    A = sub(&FA, A, RAM[DP - 1]);
    B = RAM[DP - 1];
    L = A;
    B = add(&FB, B, M);
    COST(5);
    DRW(B);
    DP += 0x10;
    if(DP == 0x51) break;
    COST(1);
    WAIT();
    COST(1);
  }
  WAIT();
  COST(1);
  goto top;
colourNibbles:
  // Splits a word into four 4-bit values, each scaled: RAM 0x1x to 0x4x.
  A = 0xf000;
  RAM[DP] = A;
  COST(2);
  WAIT();
  COST(1);
  B = DRR();
  COST(16);
  t = B; B = and(&FB, B, RAM[DP]); A = t;
  t = B; B = sub(&FB, B, t); L = t;
  B = add(&FB, B, M);
  A = shl4(&FA, A); RAM[DP | 0x10] = B;
  t = A; A = and(&FA, A, RAM[DP]); B = t;
  t = A; A = sub(&FA, A, t); L = t;
  A = add(&FA, A, M);
  B = shl4(&FB, B); RAM[DP | 0x20] = A;
  t = B; B = and(&FB, B, RAM[DP]); A = t;
  t = B; B = sub(&FB, B, t); L = t;
  B = add(&FB, B, M);
  A = shl4(&FA, A); RAM[DP | 0x30] = B;
  t = A; A = and(&FA, A, RAM[DP]); B = t;
  t = A; A = sub(&FA, A, t); L = t;
  A = add(&FA, A, M);
  B = shl4(&FB, B); RAM[DP | 0x40] = A;
  RET();

  // ---- 0xb and 0xc: one small (8 lines) or big (16 lines) sprite ----
sprite8:
  COST(1);
  CALL(spriteIn);
  COST(1);
  reserve(d, false);
  COST(1);
  if(FA.c) goto spriteNone;
  A = RAM[0xc8];
  COST(3);
  highBits(d, false);
  DP = 0xc9;
  COST(2);
  CALL(spriteOut);
  COST(1);
  goto top;
sprite16:
  COST(1);
  CALL(spriteIn);
  COST(1);
  reserve(d, true);
  COST(1);
  if(FA.c) goto spriteNone;
  A = RAM[0xc8];
  COST(3);
  highBits(d, true);
  DP = 0xc9;
  COST(2);
  CALL(spriteOut);
  COST(1);
  goto top;
spriteNone:
  COST(1);
  DRW(0);
  WAIT();
  COST(1);
  goto top;
spriteIn:
  COST(1);
  DRW(0);
  COST(1);
  WAIT();
  COST(1);
  RAM[0xc8] = DRR();
  B = 0;
  COST(1);
  WAIT();
  COST(1);
  t = DRR();
  B = add(&FB, B, t);
  RAM[0xc9] = t;
  WAIT();
  COST(1);
  RAM[0xb9] = DRNF();
  RET();
spriteOut:
  // DP is the sprite's y (x is just below it, its tile and attributes 0x70 lower): sends
  // 1, then the OAM x/y word, then the tile word.
  A = 0x00ff;
  t = A; A = and(&FA, A, RAM[DP]); TR = t;
  t = A; A = xchg(&FA, A); TRB = t;
  B = RAM[(uint8_t) (DP - 1)];
  B = and(&FB, B, TR);
  B = or(&FB, B, A);
  COST(7);
  DRW(1);
  WAIT();
  COST(1);
  DRW(B);
  WAIT();
  A = shl2(&FA, A);
  COST(1);
  DRW(RAM[DP ^ 0x70]);
  WAIT();
  COST(1);
  RET();

  // ---- 9 and 4: the objects on the road, each made of sprite pieces ----
sprites:
  COST(1);
  DRW(0);
  COST(1);
  WAIT();
  COST(1);
  RAM[0x78] = DRR();
  WAIT();
  COST(1);
  RAM[0x79] = DRR();
  WAIT();
  COST(1);
  RAM[0xb8] = DRR();
  A = RAM[0xb8];
  COST(1);
  WAIT();
  COST(1);
  RAM[0x88] = DRR();
  WAIT();
  COST(1);
  RAM[0x98] = DRR();
  WAIT();
  COST(1);
  RAM[0x89] = DRR();
  WAIT();
  COST(1);
  RAM[0x99] = DRR();
spritesNext:
  COST(1);
  WAIT();
  COST(1);
  A = DRR();
  A = add(&FA, A, RAM[0x79]);
  t = A; A = sub(&FA, A, RAM[0x99]); TR = t;
  COST(3);
  if(FA.s) {
    RAM[0x99] = TR;
    COST(1);
  }
  t = A; A = sub(&FA, A, t);
  COST(1);
  WAIT();
  COST(1);
  t = DRR(); A = add(&FA, A, t); K = t;
  COST(1);
  if(FA.s) goto spritesSpecial;
  COST(1);
  if(FA.z) goto spritesNext;
  A = 0;
  COST(1);
  WAIT();
  COST(1);
  A = sub(&FA, A, DRR());
  WAIT();
  COST(1);
  RAM[0xa9] = DRR();
  WAIT();
  COST(1);
  L = DRR();
  A = add(&FA, A, M);
  A = add(&FA, A, RAM[0x78]);
  t = A; A = sub(&FA, A, t); RAM[0xa8] = t;
  COST(3);
  WAIT();
  COST(1);
  A = add(&FA, A, RAM[0xa9]); L = DRR();
  A = add(&FA, A, M);
  A = add(&FA, A, RAM[0x79]);
  t = A; A = sub(&FA, A, t); RAM[0xa9] = t;
  COST(3);
  WAIT();
  COST(1);
  RAM[0xba] = DRR();
  COST(1);
  CALL(pieces);
  A = 0;
  COST(2);
  goto spritesNext;
spritesSpecial:
  B = and(&FB, B, TRB);
  A = shl1(&FA, A, FB.c);
  COST(3);
  if(FA.z) goto top;
  A = shl1(&FA, A, FB.c);
  COST(2);
  if(FA.c) {
    A = shl1(&FA, A, FB.c);
    COST(FA.z ? 5 : 4);
    goto top;
  }
  A = shl1(&FA, A, FB.c);
  COST(2);
  if(FA.c) {
    COST(FA.z ? 3 : 2);
    goto top;
  }
  // An object given by its ends on the road rather than by a scale.
  TR = 0x7f80;
  COST(2);
  WAIT();
  COST(1);
  B = DRR();
  B = shr1(&FB, B);
  B = and(&FB, B, TR);
  t = B; B = sub(&FB, B, t); K = t;
  COST(3);
  WAIT();
  COST(1);
  A = DRR();
  WAIT();
  COST(1);
  t = DRR(); A = sub(&FA, A, t); RAM[0xa9] = t;
  B = add(&FB, B, RAM[0xa9]); L = A;
  B = add(&FB, B, M);
  t = B; B = sub(&FB, B, t); RAM[0xa9] = t;
  COST(3);
  WAIT();
  COST(1);
  A = DRR();
  WAIT();
  COST(1);
  t = DRR(); A = sub(&FA, A, t); RAM[0xa8] = t;
  B = sub(&FB, B, RAM[0xa8]); L = A;
  B = sub(&FB, B, M);
  COST(2);
  WAIT();
  COST(1);
  K = DRR();
  WAIT();
  COST(2);
  B = add(&FB, B, DRNF());
  DRW(B);
  WAIT();
  COST(2);
  t = B; B = sub(&FB, B, t); L = t;
  B = add(&FB, B, M); DRW(A);
  B = add(&FB, B, RAM[0x78]);
  t = B; B = sub(&FB, B, t); RAM[0xa8] = t;
  A = RAM[0xa9];
  COST(3);
  WAIT();
  COST(1);
  A = add(&FA, A, DRR());
  L = A;
  B = add(&FB, B, M);
  B = add(&FB, B, RAM[0x79]);
  t = B; B = sub(&FB, B, t); RAM[0xa9] = t;
  COST(4);
  WAIT();
  COST(1);
  RAM[0xba] = DRR();
  COST(1);
  CALL(pieces);
  A = 0;
  COST(2);
  goto spritesNext;

sprites4:
  COST(1);
  DRW(0);
  COST(1);
  WAIT();
  COST(1);
  RAM[0x78] = DRR();
  WAIT();
  COST(1);
  RAM[0x79] = DRR();
  WAIT();
  COST(1);
  RAM[0xb8] = DRR();
  A = RAM[0xb8];
  COST(1);
  WAIT();
  COST(1);
  RAM[0x88] = DRR();
  WAIT();
  COST(1);
  RAM[0x98] = DRR();
  WAIT();
  COST(1);
  RAM[0x89] = DRR();
  WAIT();
  COST(1);
  RAM[0x99] = DRR();
sprites4Next:
  COST(1);
  WAIT();
  A = DRNF();
  A = add(&FA, A, RAM[0x79]);
  t = A; A = sub(&FA, A, RAM[0x99]); TR = t;
  COST(4);
  if(FA.s) {
    RAM[0x99] = TR;
    COST(1);
  }
  COST(2);
  RAM[0xa9] = DRR();
  WAIT();
  COST(1);
  A = DRR();
  t = A; A = and(&FA, A, t); K = t;
  COST(2);
  if(FA.s) {
    COST(1);
    goto top;
  }
  COST(1);
  if(FA.z) goto sprites4Next;
  A = 0;
  COST(1);
  WAIT();
  COST(1);
  A = sub(&FA, A, DRR());
  WAIT();
  COST(1);
  L = DRR();
  A = add(&FA, A, M);
  A = add(&FA, A, RAM[0x78]);
  t = A; A = sub(&FA, A, t); RAM[0xa8] = t;
  COST(3);
  WAIT();
  COST(1);
  A = add(&FA, A, RAM[0xa9]); L = DRR();
  A = add(&FA, A, M);
  A = add(&FA, A, RAM[0x79]);
  t = A; A = sub(&FA, A, t); RAM[0xa9] = t;
  COST(3);
  WAIT();
  COST(1);
  RAM[0xba] = DRR();
  COST(1);
  CALL(pieces);
  COST(1);
  goto sprites4Next;

pieces:
  // An object's pieces: first a list of big ones, then a list of small ones, each ended by
  // a zero. Each piece: tile, then y and x relative to the object. It answers 1 and the OAM
  // words if the piece is on screen and has room, else 0, then 0 again.
  A = 0;
  COST(1);
  WAIT();
  COST(1);
  t = DRR(); A = add(&FA, A, t); RAM[0xb9] = t;
  COST(1);
  if(FA.z) {
    COST(1);
    goto piecesSmall;
  }
  A = add(&FA, A, RAM[0xba]);
  RAM[0xb9] = A;
  COST(3);
  CALL(pieceAt);
  TRB = 0x000f;
  A = RAM[0xc8];
  t = A; A = sub(&FA, A, RAM[0x98]); TR = t;
  COST(5);
  if(!FA.z) {
    COST(1);
    if(!FA.s) goto pieceSkip;
  }
  A = add(&FA, A, TRB);
  A = TR;
  A = sub(&FA, A, RAM[0x88]);
  COST(5);
  if(FA.s) {
    A = add(&FA, A, TRB);
    COST(2);
    if(FA.s) goto pieceSkip;
  }
  A = RAM[0xc9];
  t = A; A = sub(&FA, A, RAM[0x99]); TR = t;
  COST(4);
  if(!FA.z) {
    COST(1);
    if(!FA.s) goto pieceSkip;
  }
  A = add(&FA, A, TRB);
  COST(2);
  if(!FA.s) {
    // Reaches the line where the next part of the screen starts: drawn there too, from
    // RAM 0xca/0xcb (tile 0xee).
    A = RAM[0x99];
    B = RAM[0xc8];
    RAM[0xca] = B;
    RAM[0xcb] = A;
    A = 0x00ee;
    RAM[0xbb] = A;
    COST(8);
    CALL(pieceBigLower);
    COST(1);
    if(FA.c) goto pieceSkip;
    COST(1);
  }
  A = TR;
  A = sub(&FA, A, RAM[0x89]);
  COST(3);
  if(FA.s) {
    A = add(&FA, A, TRB);
    COST(2);
    if(FA.s) goto pieceSkip;
  }
  B = RAM[0xc9];
  COST(3);
  reserve(d, true);
  COST(1);
  if(FA.c) goto pieceSkip;
  A = RAM[0xc8];
  COST(3);
  highBits(d, true);
  DP = 0xc9;
  COST(2);
  CALL(spriteOut);
pieceSkip:
  COST(1);
  DRW(0);
  WAIT();
  COST(1);
  DRW(0);
  COST(2);
  goto pieces;

piecesSmall:
  A = 0;
  COST(1);
  WAIT();
  COST(1);
  t = DRR(); A = add(&FA, A, t); RAM[0xb9] = t;
  COST(1);
  if(FA.z) {
    COST(1);
    RET();
  }
  A = add(&FA, A, RAM[0xba]);
  RAM[0xb9] = A;
  COST(3);
  CALL(pieceAt);
  TRB = 0x0007;
  A = RAM[0xc8];
  t = A; A = sub(&FA, A, RAM[0x98]); TR = t;
  COST(5);
  if(!FA.z) {
    COST(1);
    if(!FA.s) goto pieceSmallSkip;
  }
  A = add(&FA, A, TRB);
  A = TR;
  A = sub(&FA, A, RAM[0x88]);
  COST(5);
  if(FA.s) {
    A = add(&FA, A, TRB);
    COST(2);
    if(FA.s) goto pieceSmallSkip;
  }
  A = RAM[0xc9];
  t = A; A = sub(&FA, A, RAM[0x99]); TR = t;
  COST(4);
  if(!FA.z) {
    COST(1);
    if(!FA.s) goto pieceSmallSkip;
  }
  A = add(&FA, A, TRB);
  COST(2);
  if(!FA.s) {
    A = RAM[0x99];
    B = RAM[0xc8];
    RAM[0xca] = B;
    RAM[0xcb] = A;
    A = 0x00ee;
    RAM[0xbb] = A;
    COST(8);
    CALL(pieceSmallLower);
    COST(1);
    if(FA.c) goto pieceSmallSkip;
    COST(1);
  }
  A = TR;
  A = sub(&FA, A, RAM[0x89]);
  COST(3);
  if(FA.s) {
    A = add(&FA, A, TRB);
    COST(2);
    if(FA.s) goto pieceSmallSkip;
  }
  B = RAM[0xc9];
  COST(3);
  reserve(d, false);
  COST(1);
  if(FA.c) goto pieceSmallSkip;
  A = RAM[0xc8];
  COST(3);
  highBits(d, false);
  DP = 0xc9;
  COST(2);
  CALL(spriteOut);
pieceSmallSkip:
  COST(1);
  DRW(0);
  WAIT();
  COST(1);
  DRW(0);
  COST(2);
  goto piecesSmall;

pieceBigLower:
  B = RAM[0xcb];
  COST(2);
  reserve(d, true);
  COST(1);
  if(FA.c) {
    COST(1);
    RET();
  }
  A = RAM[0xca];
  COST(3);
  highBits(d, true);
  DP = 0xcb;
  COST(2);
  CALL(spriteOut);
  COST(1);
  RET();
pieceSmallLower:
  B = RAM[0xcb];
  COST(2);
  reserve(d, false);
  COST(1);
  if(FA.c) {
    COST(1);
    RET();
  }
  A = RAM[0xca];
  COST(3);
  highBits(d, false);
  DP = 0xcb;
  COST(2);
  CALL(spriteOut);
  COST(1);
  RET();
pieceAt:
  // y = RAM 0xa9 + the word, x = RAM 0xa8 + the next.
  A = RAM[0xa9];
  COST(1);
  WAIT();
  COST(1);
  A = add(&FA, A, DRR());
  RAM[0xc9] = A;
  A = RAM[0xa8];
  COST(2);
  WAIT();
  A = add(&FA, A, DRNF());
  t = A; A = sub(&FA, A, t); RAM[0xc8] = t;
  COST(2);
  RET();

  // ---- 1, 0xd, 0xf (and 7, 0x10): the road, line by line ----
  // RAM 0x12 is the colour to fade the road to (0x8000 for none).
roadF:
  COST(1);
  CALL(fadeColour);
  COST(1);
  goto roadParams;
road:
  RAM[0x12] = A = 0x8000;
  COST(3);
roadParams:
  COST(1);
  CALL(roadIn);
  d->mode = 1;
  goto roadFirst;
roadD:
  RAM[0x12] = A = 0x8000;
  COST(4);
  CALL(roadIn);
  d->mode = 0xd;
  goto roadFirst;
road7:
  RAM[0x12] = A = 0x8000;
  COST(3);
  goto road7In;
road10:
  COST(1);
  CALL(fadeColour);
  COST(1);
road7In:
  COST(1);
  DRW(0);
  COST(1);
  WAIT();
  COST(1);
  RAM[0x00] = DRR();
  WAIT();
  COST(1);
  RAM[0x70] = DRR();
  RAM[0x10] = DRNF();
  COST(1);
  WAIT();
  COST(1);
  RAM[0x20] = DRR();
  WAIT();
  COST(1);
  RAM[0xa1] = DRR();
  WAIT();
  COST(1);
  RAM[0x31] = DRR();
  WAIT();
  COST(1);
  RAM[0x50] = DRR();
  WAIT();
  COST(1);
  RAM[0x01] = DRR();
  WAIT();
  COST(1);
  RAM[0x71] = DRR();
  RAM[0x11] = DRNF();
  A = DRNF();
  COST(2);
  WAIT();
  COST(1);
  A = add(&FA, A, DRR());
  t = A; A = sub(&FA, A, t); RAM[0x41] = t;
  COST(1);
  WAIT();
  COST(1);
  B = shl2(&FB, B); RAM[0x81] = DRR();
  WAIT();
  COST(1);
  t = DRR(); A = add(&FA, A, t); RAM[0xa0] = t;
  A = shl1(&FA, A, FB.c);
  t = A; A = sub(&FA, A, t); RAM[0x21] = t;
  COST(2);
  d->mode = 7;
road7Segment:
  A = 0;
  COST(1);
  WAIT();
  COST(1);
  t = DRR(); A = add(&FA, A, t); K = t;
  COST(1);
  if(FA.s) goto road7End;
  TR = 0xff00;
  TRB = 0x00ff;
  COST(3);
  WAIT();
  COST(1);
  A = DRR();
  WAIT();
  COST(1);
  L = DRR();
  A = add(&FA, A, M);
  RAM[0x70] = A;
  COST(3);
  WAIT();
  COST(1);
  A = DRR();
  WAIT();
  COST(1);
  L = DRR();
  A = add(&FA, A, M);
  RAM[0x71] = A;
  COST(3);
  WAIT();
  COST(3);
  RAM[0xb0] = DRNF();
  B = RAM[0x71];
  DRW(B);
  A = shl2(&FA, A); A = RAM[0x41];
  RAM[0x91] = A;
  t = B; B = sub(&FB, B, RAM[0x11]); RAM[0x11] = t;
  B = shl1(&FB, B, FA.c);
  t = B; B = sub(&FB, B, t); RAM[0x61] = t;
  COST(5);
  WAIT();
  COST(9);
  A = shl2(&FA, A); L = RAM[0xa0];
  B = add(&FB, B, M);
  B = shl1(&FB, B, FA.c);
  t = B; B = sub(&FB, B, RAM[0x21]); RAM[0x21] = t;
  t = B; B = sub(&FB, B, t); RAM[0x60] = t;
  A = RAM[0x31];
  RAM[0x90] = A;
  B = RAM[0x70];
  DRW(B);
  A = RAM[0x10];
  A = sub(&FA, A, B); RAM[0x10] = B;
  COST(2);
  WAIT();
  goto roadLines;
road7End:
  A = dec(&FA, A);
  COST(2);
  if(!FA.s) goto top;
  WAIT();
  COST(1);
  goto top;

roadIn:
  COST(1);
  DRW(0);
  COST(1);
  WAIT();
  COST(1);
  RAM[0x00] = DRR();
  WAIT();
  COST(1);
  RAM[0x70] = DRR();
  RAM[0x10] = DRNF();
  COST(1);
  WAIT();
  COST(1);
  RAM[0x20] = DRR();
  WAIT();
  COST(1);
  RAM[0xa1] = DRR();
  WAIT();
  COST(1);
  RAM[0x31] = DRR();
  WAIT();
  COST(1);
  RAM[0x50] = DRR();
  WAIT();
  COST(1);
  RAM[0x01] = DRR();
  WAIT();
  COST(1);
  RAM[0x71] = DRR();
  RAM[0x11] = DRNF();
  A = DRNF();
  COST(2);
  WAIT();
  COST(1);
  A = add(&FA, A, DRR());
  t = A; A = sub(&FA, A, t); RAM[0x41] = t;
  COST(1);
  WAIT();
  COST(1);
  B = shl2(&FB, B); RAM[0x81] = DRR();
  WAIT();
  COST(1);
  t = DRR(); A = add(&FA, A, t); RAM[0xa0] = t;
  A = shl1(&FA, A, FB.c);
  t = A; A = sub(&FA, A, t); RAM[0x21] = t;
  COST(2);
  WAIT();
  COST(1);
  RAM[0x02] = DRR();
  WAIT();
  COST(1);
  RAM[0x72] = DRR();
  WAIT();
  COST(1);
  RAM[0x03] = DRR();
  WAIT();
  COST(1);
  RAM[0x73] = DRR();
  RET();

roadFirst:
  A = 0;
  COST(1);
  WAIT();
  COST(1);
  t = DRR(); A = add(&FA, A, t); K = t;
  COST(1);
  if(FA.s) {
    COST(1);
    goto top;
  }
  TR = 0xff00;
  TRB = 0x00ff;
  DP = 0;
  COST(4);
  CALL(addByte);
  DP = 1;
  COST(2);
  if(d->mode == 0xd) goto roadFirstD;
  CALL(addLong);
  COST(1);
  goto roadSegment;
roadFirstD:
  CALL(addByte);
  COST(1);
  goto roadSegment;
roadNext:
  A = 0;
  COST(1);
  WAIT();
  COST(1);
  t = DRR(); A = add(&FA, A, t); K = t;
  COST(1);
  if(FA.s) goto roadEnd;
  COST(16);
  // Steps the two 32-bit positions on by their 32-bit deltas.
  A = RAM[0x02];
  B = RAM[0x72];
  A = add(&FA, A, RAM[0x00]);
  B = adc(&FB, B, RAM[0x70], FA.c);
  RAM[0x00] = A;
  RAM[0x70] = B;
  A = RAM[0x03];
  B = RAM[0x73];
  A = add(&FA, A, RAM[0x01]);
  B = adc(&FB, B, RAM[0x71], FA.c);
  RAM[0x01] = A;
  RAM[0x71] = B;
roadSegment:
  TR = 0xff00;
  TRB = 0x00ff;
  DP = 2;
  COST(4);
  CALL(addByte);
  DP = 3;
  COST(2);
  CALL(addByte);
  COST(1);
  WAIT();
  COST(3);
  RAM[0xb0] = DRNF();
  B = RAM[0x71];
  DRW(B);
  t = B; B = sub(&FB, B, t); L = t;
  B = add(&FB, B, M);
  COST(2);
  WAIT();
  COST(1);
  DRW(B);
  A = shl2(&FA, A); A = RAM[0x41];
  RAM[0x91] = A;
  t = B; B = sub(&FB, B, RAM[0x11]); RAM[0x11] = t;
  B = shl1(&FB, B, FA.c);
  t = B; B = sub(&FB, B, t); RAM[0x61] = t;
  COST(5);
  WAIT();
  COST(8);
  A = shl2(&FA, A); L = RAM[0xa0];
  B = add(&FB, B, M);
  B = shl1(&FB, B, FA.c);
  t = B; B = sub(&FB, B, RAM[0x21]); RAM[0x21] = t;
  t = B; B = sub(&FB, B, t); RAM[0x60] = t;
  A = RAM[0x31];
  RAM[0x90] = A;
  DRW(RAM[0x70]);
  L = RAM[0x70];
  B = add(&FB, B, M);
  COST(2);
  WAIT();
  COST(1);
  DRW(B);
  A = RAM[0x10];
  A = sub(&FA, A, M); RAM[0x10] = B;
  COST(2);
  WAIT();
roadLines:
  // The lines this segment covers on screen, if any.
  COST(1);
  if(FA.s) goto roadClipped;
  COST(1);
  if(FA.z) goto roadClipped;
  TR = A;
  A = RAM[0x20];
  A = sub(&FA, A, B);
  COST(4);
  if(FA.s) goto roadClipped;
  COST(1);
  if(FA.z) goto roadClipped;
  RAM[0x20] = B;
  B = sub(&FB, B, RAM[0xa1]);
  COST(3);
  if(FB.s) {
    A = add(&FA, A, B);
    COST(2);
    if(FA.s) goto roadClipped;
    COST(1);
    if(FA.z) goto roadClipped;
  }
  COST(1);
  DRW(A);
  WAIT();
  B = RAM[0x12];
  B = or(&FB, B, B);
  COST(3);
  if(!FB.s) {
    COST(1);
    CALL(fadeColours);
    COST(1);
  }
  RAM[0x51] = A;
  A = sub(&FA, A, TR);
  RP = TR & 0x3ff;
  K = A;
  L = rom(RP);
  COST(4);
  if(!FA.z) {
    // Lines hidden above: step the edges past them.
    RAM[0x80] = A;
    COST(1);
    do {
      K = RAM[0x60];
      A = RAM[0x30];
      A = add(&FA, A, N);
      B = RAM[0x31];
      B = adc(&FB, B, M, FA.c);
      RAM[0x30] = A;
      RAM[0x31] = B;
      K = RAM[0x61];
      A = RAM[0x40];
      A = add(&FA, A, N);
      B = RAM[0x41];
      B = adc(&FB, B, M, FA.c);
      RAM[0x40] = A;
      RAM[0x41] = B;
      A = RAM[0x80];
      A = inc(&FA, A);
      RAM[0x80] = A;
      COST(14);
    } while(!FA.z);
  }
  TR = 0xff80;
  TRB = 0x0400;
  COST(2);
  do {
    // One line: its number, the left edge, the right edge (held to -128..896).
    B = 0xfffc;
    B = add(&FB, B, RAM[0x81]);
    COST(3);
    DRW(RAM[0x81]);
    RAM[0x81] = B;
    COST(1);
    WAIT();
    A = RAM[0x31];
    A = add(&FA, A, RAM[0xb0]);
    A = sub(&FA, A, RAM[0x50]);
    B = RAM[0x50];
    B = dec(&FB, B);
    COST(4);
    DRW(A);
    RAM[0x50] = B;
    COST(1);
    WAIT();
    K = RAM[0x60];
    A = RAM[0x30];
    A = add(&FA, A, N);
    B = RAM[0x31];
    B = adc(&FB, B, M, FA.c);
    RAM[0x30] = A;
    RAM[0x31] = B;
    A = RAM[0x41];
    A = sub(&FA, A, TR);
    COST(8);
    if(FA.s) {
      COST(1);
      DRW(0xff80);
      COST(2);
    } else {
      A = sub(&FA, A, TRB);
      COST(3);
      if(FA.s) {
        DRW(RAM[0x41]);
      } else {
        DRW(0x0380);
        COST(2);
      }
    }
    WAIT();
    K = RAM[0x61];
    A = RAM[0x40];
    A = add(&FA, A, N);
    B = RAM[0x41];
    B = adc(&FB, B, M, FA.c);
    RAM[0x40] = A;
    t = B; B = sub(&FB, B, t); RAM[0x41] = t;
    A = RAM[0x51];
    A = dec(&FA, A);
    RAM[0x51] = A;
    COST(9);
  } while(!FA.z);
  A = RAM[0x60];
  A = shr1(&FA, A);
  A = add(&FA, A, RAM[0x90]);
  RAM[0x31] = A;
  A = RAM[0x61];
  A = shr1(&FA, A);
  A = add(&FA, A, RAM[0x91]);
  RAM[0x41] = A;
  A = 0x8000;
  RAM[0x30] = A;
  RAM[0x40] = A;
  COST(12);
  DRW(0x8000);
  goto roadContinue;
roadClipped:
  A = RAM[0x61];
  A = shr1(&FA, A);
  A = add(&FA, A, RAM[0x41]);
  RAM[0x41] = A;
  A = RAM[0x60];
  A = shr1(&FA, A);
  A = add(&FA, A, RAM[0x31]);
  RAM[0x31] = A;
  COST(10);
  DRW(0);
  WAIT();
  COST(1);
  DRW(0x8000);
roadContinue:
  COST(1);
  if(d->mode == 7) goto road7Segment;
  goto roadNext;
roadEnd:
  // 0x8000 ends the road; 0x8001 and below change the positions first.
  A = dec(&FA, A);
  COST(2);
  if(!FA.s) {
    COST(1);
    goto top;
  }
  A = dec(&FA, A);
  COST(2);
  if(FA.s) {
    COST(2 * (uint32_t) (uint16_t) (A - 0x7fff));
    A = 0x7fff;  // (the chip counts down to here)
    FA.s = FA.z = FA.c = false;
    COST(1);
    WAIT();
    COST(1);
    K = DRR();
    WAIT();
    COST(1);
    A = DRR();
    t = A; A = add(&FA, A, RAM[0x70]); L = t;
    RAM[0x70] = A;
    A = RAM[0x10];
    A = add(&FA, A, M);
    RAM[0x10] = A;
    A = RAM[0x40];
    A = add(&FA, A, M);
    RAM[0x40] = A;
    A = RAM[0x72];
    COST(10);
    WAIT();
    COST(1);
    A = add(&FA, A, DRR());
    t = A; A = sub(&FA, A, t); RAM[0x72] = t;
    RAM[0x02] = A;
    COST(3);
    goto roadNext;
  }
  COST(1);
  WAIT();
  COST(1);
  K = DRR();
  WAIT();
  COST(1);
  A = DRR();
  t = A; A = add(&FA, A, RAM[0x71]); L = t;
  RAM[0x71] = A;
  A = RAM[0x11];
  A = add(&FA, A, M);
  RAM[0x11] = A;
  A = RAM[0x41];
  A = add(&FA, A, M);
  RAM[0x41] = A;
  A = RAM[0x73];
  COST(10);
  WAIT();
  COST(1);
  A = add(&FA, A, DRR());
  t = A; A = sub(&FA, A, t); RAM[0x73] = t;
  RAM[0x03] = A;
  COST(3);
  goto roadNext;

addByte:
  // Adds a signed byte-scaled word (word << 8) to the 32-bit RAM 0x70+DP:DP.
  WAIT();
  COST(1);
  A = DRR();
  t = A; A = xchg(&FA, A); B = t;
  A = and(&FA, A, TR);
  B = and(&FB, B, TR);
  COST(4);
  if(FB.s) {
    B = or(&FB, B, TRB);
    COST(1);
  }
  B = xchg(&FB, B);
  A = add(&FA, A, RAM[DP]);
  RAM[DP] = A;
  B = adc(&FB, B, RAM[DP ^ 0x70], FA.c);
  RAM[DP ^ 0x70] = B;
  COST(5);
  RET();
addLong:
  // Adds a 32-bit value, low word first, to RAM 0x71:0x01.
  WAIT();
  COST(1);
  A = DRR();
  A = add(&FA, A, RAM[0x01]);
  RAM[0x01] = A;
  COST(2);
  WAIT();
  COST(1);
  B = DRR();
  B = adc(&FB, B, RAM[0x71], FA.c);
  RAM[0x71] = B;
  COST(2);
  RET();

fadeColour:
  // The colour to fade to, split into its channels at RAM 0x12-0x14.
  COST(1);
  DRW(0);
  COST(1);
  WAIT();
  COST(8);
  A = 0x801f;
  A = and(&FA, A, DRNF());
  RAM[0x12] = A;
  A = 0x03e0;
  A = and(&FA, A, DRNF());
  RAM[0x13] = A;
  A = 0x7c00;
  A = and(&FA, A, DRR());
  RAM[0x14] = A;
  COST(1);
  RET();
fadeColours:
  // Four colours faded towards it, each by its own amount.
  RAM[0x22] = A;
  RAM[0x23] = TR;
  TR = 4;
  COST(4);
  do {
    COST(1);
    DRW(0);
    WAIT();
    COST(1);
    K = DRR();
    WAIT();
    COST(14);
    TRB = 0;
    RP = 0x5d;
    B = DRNF();
    B = and(&FB, B, rom(RP));
    B = sub(&FB, B, RAM[0x12]); A = RAM[0x12];
    L = B;
    A = add(&FA, A, M); B = DRNF();
    A = and(&FA, A, rom(RP)); RP = (RP - 1) & 0x3ff;
    A = or(&FA, A, TRB);
    TRB = A;
    B = and(&FB, B, rom(RP));
    B = sub(&FB, B, RAM[0x13]); A = RAM[0x13];
    L = B;
    A = add(&FA, A, M); B = DRR();
    A = and(&FA, A, rom(RP)); RP = (RP - 1) & 0x3ff;
    A = or(&FA, A, TRB);
    TRB = A;
    B = and(&FB, B, rom(RP));
    B = sub(&FB, B, RAM[0x14]); A = RAM[0x14];
    L = B;
    A = add(&FA, A, M);
    A = and(&FA, A, rom(RP)); RP = (RP - 1) & 0x3ff;
    A = or(&FA, A, TRB);
    COST(10);
    DRW(A);
    WAIT();
    A = TR;
    A = dec(&FA, A);
    TR = A;
    COST(4);
  } while(!FA.z);
  A = RAM[0x22];
  TR = RAM[0x23];
  COST(3);
  RET();

  // ---- 8: the four edges of a road that splits (the line by line pairs) ----
edges:
  COST(1);
  DRW(0);
  DP = 0x70;
  COST(2);
  CALL(in4);
  DP = 0x80;
  COST(2);
  CALL(in4);
  DP = 0xc0;
  COST(2);
  CALL(in4);
  DP = 0xd0;
  COST(2);
  CALL(in4);
  DP = 0xe0;
  COST(2);
  CALL(in4);
  DP = 0xb0;
  COST(2);
  CALL(in4);
  DP = 0xf0;
  COST(2);
  CALL(in4);
  DP = 0xa0;
  COST(2);
  CALL(in4);
  B = 0;
  RAM[0x09] = B;
  COST(5);
  WAIT();
  COST(1);
  RAM[0x05] = DRR();
  WAIT();
  COST(1);
  RAM[0x06] = DRR();
  WAIT();
  COST(1);
  RAM[0x07] = DRR();
  WAIT();
  COST(1);
  RAM[0x08] = DRR();
  COST(1);
  CALL(edgesLine);
  K = RAM[0x04];
  DP = 0x20;
  COST(4);
  CALL(edgeIn);
  COST(1);
  CALL(edgeIn);
  COST(1);
  CALL(edgeIn);
  COST(1);
  CALL(edgeInLast);
  COST(1);
  edgesRestart(d);
  A = 0;
  RAM[0x10] = A;
  RAM[0x11] = A;
  COST(6);
  edgeStep(d, 0);
  TR = A;
  COST(2);
  edgeStep(d, 1);
  A = xchg(&FA, A);
  A = or(&FA, A, TR);
  COST(3);
  DRW(A);
  WAIT();
  COST(1);
  DRW(0x8000);
  COST(1);
  edgesRestart(d);
  A = 0;
  RAM[0x00] = A;
  RAM[0x01] = A;
  RAM[0x02] = A;
  RAM[0x03] = A;
  COST(8);
edgesNext:
  COST(1);
  CALL(edgesLine);
  COST(1);
  if(FA.s) goto edgesEnd;
  A = RAM[0x41];
  A = sub(&FA, A, RAM[0x42]);
  COST(4);
  if(FA.z) goto edgesSame;
  DP = 0x20;
  COST(2);
  CALL(edgeIn);
  COST(1);
  CALL(edgeIn);
  COST(1);
  CALL(edgeIn);
  COST(1);
  CALL(edgeInLast);
  A = 0;
  A = add(&FA, A, RAM[0x10]);
  COST(4);
  if(FA.s) {
    t = A; A = sub(&FA, A, t);
    A = add(&FA, A, RAM[0x02]);
    COST(3);
    if(FA.z) {
      A = RAM[0xb0];
      B = 0xfffc;
      A = and(&FA, A, B);
      RAM[0x02] = A;
      COST(5);
    }
  }
  A = 0;
  A = add(&FA, A, RAM[0x11]);
  COST(4);
  if(!FA.s) {
    COST(1);
    if(!FA.z) {
      t = A; A = sub(&FA, A, t);
      A = add(&FA, A, RAM[0x03]);
      COST(3);
      if(FA.z) {
        A = RAM[0xb1];
        B = 0xfffc;
        A = and(&FA, A, B);
        RAM[0x03] = A;
        COST(5);
      }
    }
  }
  COST(2);
  edgeLimitLeft(d, 0x12);
  COST(2);
  edgeLimitRight(d, 0x13);
  B = add(&FB, B, RAM[0x09]);
  COST(3);
  if(FB.z) {
    B = add(&FB, B, RAM[0x30]);
    COST(3);
    if(FB.s) goto edgesSplit;
    COST(1);
    if(FB.z) goto edgesSplit;
    RAM[0x09] = B;
    COST(2);
  }
  COST(2);
  edgeLimitLeft(d, 0x10);
  COST(2);
  edgeLimitRight(d, 0x11);
  A = RAM[0xf2];
  RAM[0xf1] = A;
  RAM[0xf0] = A;
  COST(4);
edgesSplit:
  DP = 0x30;
  COST(2);
  CALL(edgesFirstPair);
  DP = 0x32;
  COST(2);
  CALL(edgesPair);
  COST(1);
  goto edgesStep;
edgesSame:
  DP = 0x20;
  COST(2);
  CALL(edgeIn);
  COST(1);
  CALL(edgeIn);
  COST(1);
  CALL(edgeIn);
  COST(1);
  CALL(edgeInLast);
  DP = 0x30;
  COST(2);
  CALL(edgesPair);
  DP = 0x32;
  COST(2);
  CALL(edgesPair);
edgesStep:
  COST(1);
  edgesRestart(d);
  COST(1);
  DRW(0x8000);
  COST(1);
  goto edgesNext;
edgesEnd:
  COST(2);
  DRW(RAM[0x09]);
  WAIT();
  COST(1);
  goto top;

in4:
  B = 4;
  COST(1);
  do {
    WAIT();
    COST(1);
    B = dec(&FB, B);
    RAM[DP] = DRR();
    DP = dpInc(DP);
    COST(1);
  } while(!FB.z);
  COST(1);
  RET();
edgesLine:
  // The next line's scale (negative ends), then two pairs of offsets.
  A = 0;
  COST(2);
  WAIT();
  COST(1);
  t = DRR(); A = add(&FA, A, t); RAM[0x04] = t;
  COST(1);
  if(FA.s) {
    COST(1);
    RET();
  }
  K = A;
  B = 0;
  COST(2);
  WAIT();
  COST(1);
  B = sub(&FB, B, DRR());
  t = B; B = sub(&FB, B, t); RAM[0xa4] = t;
  COST(1);
  WAIT();
  COST(1);
  RAM[0xa5] = DRR();
  WAIT();
  COST(1);
  B = sub(&FB, B, DRR());
  t = B; B = sub(&FB, B, t); RAM[0xa6] = t;
  COST(1);
  WAIT();
  COST(1);
  RAM[0xa7] = DRR();
  RET();
edgeIn:
  // Edge DP (0x20-0x23): its new position from the scale times the word, and how far it
  // moved; RAM 0xc0+ and 0xd0+ say where its two terms come from.
  TR = DP;
  DP = (uint8_t) RAM[DP ^ 0xe0];
  A = 0;
  COST(3);
  WAIT();
  COST(1);
  A = add(&FA, A, RAM[DP]); L = DRR();
  goto edgeInRest;
edgeInLast:
  TR = DP;
  DP = (uint8_t) RAM[DP ^ 0xe0];
  A = 0;
  COST(3);
  WAIT();
  A = add(&FA, A, RAM[DP]); L = DRNF();
  COST(2);
edgeInRest:
  COST(9);
  A = add(&FA, A, M); DP = (uint8_t) TR;
  t = A; A = sub(&FA, A, RAM[DP]); RAM[DP] = t;
  DP ^= 0x30;
  A = shl1(&FA, A, FB.c);
  t = A; A = sub(&FA, A, t); RAM[DP] = t;
  DP ^= 0x50;
  TR = DP;
  DP ^= 0x90;
  DP = (uint8_t) RAM[DP];
  A = add(&FA, A, RAM[DP]); DP = (uint8_t) TR;
  t = A; A = sub(&FA, A, RAM[DP]); RAM[DP] = t;
  DP ^= 0x70;
  RAM[DP] = A;
  DP = dpInc(DP) ^ 0x10;
  RET();

edgesPair:
  // Edges DP & 0xf and the next: the lines down to where they meet, two edges per line.
  A = 0;
  A = sub(&FA, A, RAM[DP]);
  COST(3);
  if(FA.s) goto edgesNone;
edgesPairFrom:
  COST(1);
  if(FA.z) goto edgesNone;
  RAM[DP] = A;
  RAM[DP + 1] = A;
  t = A; A = add(&FA, A, RAM[DP ^ 0x70]); TR = t;
  A = sub(&FA, A, RAM[DP ^ 0xc0]);
  COST(5);
  if(FA.z) goto edgesPairShow;
  B = TR;
  B = sub(&FB, B, A); TRB = A;
  COST(3);
  if(FB.s) goto edgesNone;
  COST(1);
  if(FB.z) goto edgesNone;
  TR = B;
  COST(1);
  do {
    COST(1);
    edgeStep(d, DP & 0xf);
    COST(1);
    edgeStep(d, (DP & 0xf) + 1);
    A = TRB;
    A = dec(&FA, A);
    TRB = A;
    COST(4);
  } while(!FA.z);
  COST(1);
edgesPairShow:
  A = RAM[DP ^ 0x70];
  RAM[DP ^ 0xc0] = A;
  A = sub(&FA, A, RAM[DP ^ 0x90]);
  COST(4);
  if(FA.s) {
    A = add(&FA, A, TR);
    COST(2);
    if(FA.s) goto edgesNone;
    COST(1);
    if(FA.z) goto edgesNone;
    TR = A;
    COST(1);
  }
  COST(1);
  DRW(TR);
  do {
    A = RAM[DP ^ 0x80];
    A = sub(&FA, A, RAM[DP ^ 0x30]);
    COST(5);
    if(FA.c) {
      A = 0;
      RAM[DP ^ 0xb0] = A;
      COST(2);
    } else {
      COST(1);
    }
    COST(1);
    edgeStep(d, DP & 0xf);
    t = A; A = sub(&FA, A, t); TRB = t;
    COST(1);
    WAIT();
    COST(1);
    A = add(&FA, A, RAM[DP ^ 0x80]); DRW(RAM[DP ^ 0x80]);
    B = 4;
    A = sub(&FA, A, B);
    RAM[DP ^ 0x80] = A;
    RAM[(DP ^ 0x80) + 1] = A;
    COST(4);
    A = RAM[(DP + 1) ^ 0x80];
    A = sub(&FA, A, RAM[(DP + 1) ^ 0x30]);
    COST(5);
    if(FA.c) {
      A = 0x00ff;
      RAM[(DP + 1) ^ 0x40] = A;
      COST(2);
    } else {
      COST(1);
    }
    COST(1);
    edgeStep(d, (DP & 0xf) + 1);
    A = xchg(&FA, A);
    A = or(&FA, A, TRB);
    COST(2);
    WAIT();
    COST(1);
    DRW(A);
    A = TR;
    A = dec(&FA, A);
    TR = A;
    COST(4);
  } while(!FA.z);
  WAIT();
  COST(1);
  RET();
edgesNone:
  COST(1);
  DRW(0);
  COST(1);
  WAIT();
  COST(1);
  RET();

edgesFirstPair:
  // As edgesPair, for the first pair (DP 0x30) when the road has just split.
  A = 0;
  A = sub(&FA, A, RAM[0x30]);
  COST(3);
  if(!FA.s) goto edgesPairFrom;
  TR = RAM[0x30];
  A = RAM[0x40];
  A = sub(&FA, A, RAM[0xf0]);
  COST(5);
  if(!FA.s) {
    B = TR;
    B = sub(&FB, B, A);
    COST(3);
    if(FB.s) goto edgesNone;
    COST(1);
    if(FB.z) goto edgesNone;
    TR = B;
    COST(1);
  }
  A = RAM[0x40];
  A = sub(&FA, A, TR);
  A = sub(&FA, A, RAM[0xa0]);
  A = dec(&FA, A);
  COST(5);
  if(FA.s) {
    TRB = A;
    A = add(&FA, A, TR);
    COST(3);
    if(FA.s) goto edgesNone;
    COST(1);
    if(FA.z) goto edgesNone;
    TR = A;
    COST(1);
    do {
      COST(1);
      edgeStep(d, 0);
      COST(1);
      edgeStep(d, 1);
      A = TRB;
      A = inc(&FA, A);
      TRB = A;
      COST(4);
    } while(!FA.z);
  }
  COST(1);
  DRW(TR);
  do {
    COST(1);
    edgeStep(d, 0);
    t = A; A = sub(&FA, A, t); TRB = t;
    COST(1);
    WAIT();
    A = 6;
    A = add(&FA, A, RAM[0xb0]);
    COST(3);
    DRW(A);
    B = 2;
    A = sub(&FA, A, B);
    RAM[0xb0] = A;
    RAM[0xb1] = A;
    COST(5);
    edgeStep(d, 1);
    A = xchg(&FA, A);
    A = or(&FA, A, TRB);
    COST(2);
    WAIT();
    COST(1);
    DRW(A);
    A = TR;
    A = dec(&FA, A);
    TR = A;
    COST(4);
  } while(!FA.z);
  WAIT();
  COST(1);
  RET();
  }
}

// The chip's clock: it runs at 7.6 MHz, one instruction per cycle, against the SNES's
// 21.477 MHz master clock (the same arithmetic as necdsp_catchUp, so both chips keep time
// alike).
#define DSP_HZ 7600000ull
#define MASTER_HZ 21477273ull

static void catchUp(Dsp4* d, uint64_t now) {
  // Never more than a frame behind (after a long gap the chip is idle waiting anyway).
  if(now > d->cycles + 400000) d->cycles = now - 400000;
  if(now <= d->cycles) return;
  uint64_t have = (now - d->cycles) * DSP_HZ;
  if(have >= d->frac + MASTER_HZ) {
    uint64_t n = (have - d->frac) / MASTER_HZ;
    d->steps += n;
    d->frac += n * MASTER_HZ;
  }
  d->cycles += d->frac / DSP_HZ;
  d->frac %= DSP_HZ;
}

// After a transfer: the work is done at once, and the chip is ready (and stops) when it
// would be. If it was still finishing the last stretch, it carries on from where that ends.
static void transfer(Dsp4* d) {
  run(d);
  uint64_t start = d->steps > d->waitAt ? d->steps : d->waitAt;
  d->readyAt = start + d->k1;
  d->waitAt = d->readyAt + d->k2;
}

void dsp4_reset(Dsp4* d, uint64_t now) {
  memset(d, 0, sizeof(*d));
  d->rp = 0x3ff;
  d->cycles = now;
  run(d);
  d->readyAt = d->k1;
  d->waitAt = d->k1 + d->k2;
}

void dsp4_sync(Dsp4* d, uint64_t now) {
  catchUp(d, now);
  if(d->readyAt > d->steps) d->readyAt = d->steps;
  if(d->waitAt > d->steps) d->waitAt = d->steps;
}

uint8_t dsp4_readSr(Dsp4* d, uint64_t now) {
  catchUp(d, now);
  uint8_t sr = (uint8_t) (d->sr >> 8);
  return d->steps < d->readyAt ? sr & ~(RQM >> 8) : sr;
}

uint8_t dsp4_readDr(Dsp4* d, uint64_t now) {
  catchUp(d, now);
  if(!(d->sr & DRS)) {
    d->sr |= DRS;
    return (uint8_t) d->dr;
  }
  d->sr &= ~(RQM | DRS);
  uint8_t hi = (uint8_t) (d->dr >> 8);
  transfer(d);
  return hi;
}

void dsp4_writeDr(Dsp4* d, uint8_t val, uint64_t now) {
  catchUp(d, now);
  if(!(d->sr & DRS)) {
    d->sr |= DRS;
    d->dr = (d->dr & 0xff00) | val;
    return;
  }
  d->sr &= ~(RQM | DRS);
  d->dr = (uint16_t) (val << 8) | (d->dr & 0xff);
  transfer(d);
}
