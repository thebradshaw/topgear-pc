// Top Gear 3000: the race loop's wait for the next frame (bank $02, in the 1-player loop).
//
// After the race's logic the original waits ($02:8653) for the NMI to take the last frame's
// picture (bit 0 of $B8), then builds the next one and runs the logic for the frames that
// went by meanwhile ($BA, into $1E9E). It usually manages every third frame. Run in C the
// rest takes no time, so the race would move every frame: this wait also lets
// tg_port_race_frames go by (3, the original's usual pace; 2 with smooth motion), as the
// C race loops of the other two games do.

#include "../port/port.h"

uint8_t tg3_race_flags = 1;  // the PPU flags of this race's frames (road.c)

// The NMI sends the dashboard's numbers (bit 2 of $B8) only in a vblank with no picture.
// At the original's pace there are free ones; with smooth motion in a 2-player race (a
// picture every 2 frames, one view a vblank since Tg3TopViewWait2P) there are none, and the
// speed, time and lap would never change. So then every other update waits for them too
// (one frame more): the race moves 2.5 frames an update instead of 3.
static bool dashboard2P(void) {
  static bool turn;
  if(tg_port_race_frames >= 3 || !(ram16(0x00B8) & 4)) return true;
  if(!turn) {
    turn = true;
    return true;
  }
  if(ram16(0x00B8) & 5) return false;  // the top picture, then the numbers
  turn = false;
  return true;
}

// Top Gear 3000's own code doesn't allow for a step of one frame (its timer and some of its
// tables start at two), so smooth motion here is every second frame.
static void pace(TgRegs* r, uint16_t bit, uint16_t resume) {
  uint16_t frames = (uint16_t) (tg_port_race_frames < 2 ? 2 : tg_port_race_frames);
  for(;;) {
    // Widescreen and high frame rate: every frame shown while the race waits is a race
    // frame too (the picture built before the wait keeps its PPU_NEW_PICTURE).
    if(tg_port_wide_margin || tg_port_interp || tg_port_tall_road) tg_port_race_frame |= tg3_race_flags;
    uint16_t b8 = ram16(0x00B8);
    if(!(b8 & bit) && ram16(0x00BA) >= frames && (bit != 2 || dashboard2P())) {
      b8 = ram16(0x00B8);
      r->a = bit;
      r->z = true;  // BIT $B8
      r->n = (b8 & 0x8000) != 0;
      r->v = (b8 & 0x4000) != 0;
      break;
    }
    tg_port_wait();
  }
  uint8_t k = tg_port_set_bank(0);
  tg_port_set_bank(k);
  tg_port_leave((uint32_t) k << 16 | resume);
}

void Tg3RacePace(TgRegs* r) { pace(r, 1, 0x865B); }

// $02:8C48: the same in the 2-player loop, which waits for the bottom half's picture (bit 1).
void Tg3RacePace2P(TgRegs* r) { pace(r, 2, 0x8C50); }

// $02:8C37: in the 2-player loop, after the bottom view's picture is marked ready (bit 1),
// the wait for the NMI to take the last top one (bit 0) before the top view is built. The
// original takes so long building the top view that the NMI always sends the bottom
// picture on its own first; in C the top one would be ready by the same vblank, and both
// views' uploads (some 6 KB of scenery tiles) don't fit in one: the top lines of the next
// picture were drawn before its colours and sprites arrived, a flicker every race update.
// So this also waits for the bottom picture to go.
void Tg3TopViewWait2P(TgRegs* r) {
  for(;;) {
    if(tg_port_wide_margin || tg_port_interp) tg_port_race_frame |= tg3_race_flags;
    uint16_t b8 = ram16(0x00B8);
    if(!(b8 & 3)) {
      r->a = 1;
      r->z = true;  // BIT $B8
      r->n = (b8 & 0x8000) != 0;
      r->v = (b8 & 0x4000) != 0;
      break;
    }
    tg_port_wait();
  }
  uint8_t k = tg_port_set_bank(0);
  tg_port_set_bank(k);
  tg_port_leave((uint32_t) k << 16 | 0x8C3F);
}

// The pause loops: between looks at the pads each pass waits for one more frame (LDA #$0001,
// JSR $841E). No picture is built meanwhile and the race's last one stays, so these are race
// frames too: without that, a wider picture went back to 4:3 for as long as the pause lasted.
static void paused(TgRegs* r, uint16_t resume) {
  uint16_t until = (uint16_t) (ram16(0x0024) + 1);
  while(ram16(0x0024) != until) {
    if(tg_port_wide_margin || tg_port_interp || tg_port_tall_road) tg_port_race_frame |= tg3_race_flags;
    tg_port_wait();
  }
  r->a = until;
  r->n = false;
  r->z = r->c = true;  // CMP $0024
  uint8_t k = tg_port_set_bank(0);
  tg_port_set_bank(k);
  tg_port_leave((uint32_t) k << 16 | resume);
}

// $02:8894, while it says PAUSED, and $02:88CD, while it says L+R TO QUIT.
void Tg3PausedWait(TgRegs* r) { paused(r, 0x889A); }
void Tg3PausedQuitWait(TgRegs* r) { paused(r, 0x88D3); }

// $02:8EA9 and $02:8EF0: the same in the 2-player loop.
void Tg3PausedWait2P(TgRegs* r) { paused(r, 0x8EAF); }
void Tg3PausedQuitWait2P(TgRegs* r) { paused(r, 0x8EF6); }
