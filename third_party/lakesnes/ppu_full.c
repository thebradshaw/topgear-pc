
// Top Gear port enhancements (not part of LakeSnes): race frames redrawn wider than the
// SNES screen (widescreen), or with the 1-player view over the whole screen instead of the
// top half, the computer's view below it hidden.
//
// The game draws the frame as usual. While it does, the PPU's state for each line is kept,
// and at the start of vblank the screen is drawn again from those lines.
//
// Widescreen: each line is drawn wider, from left - margin to 256 + margin. The road and
// scenery are scrolled backgrounds and carry on past the old edges; the game's sprite
// builder keeps objects up to the new edges (sprites.c). The HUD's left and right parts
// move out to the new edges. Other screens are drawn in the middle with black borders.
//
// Full-screen view, from the top view's lines (1-108):
// - The road is stretched from 76 lines to 152 below a fixed line, as if seen from a
//   higher camera. Each output line gets the road row and curve offset between the two
//   lines it falls between, so the road gets new detail rather than doubled lines.
// - The sky and scenery above the horizon keep their size and move down with it; above
//   the original top of the view, the sky's colour carries on.
// - The HUD's top rows stay at the top and the rest moves to the bottom of the screen.
// - Sprites move down with the ground line their object stands on (the game's sprite
//   builder records it), so they keep their size and stay on the road.
//
// Tall road (Top Gear 2 and 3000, PPU_TALL_ROAD): their 1-player view already fills the
// screen. The road from the player's car (ppu->tallAnchor, which stays put) up to where it
// starts on level ground (ppu->tallRow) is drawn twice as tall, as if from a higher camera;
// road beyond that (a hill ahead) keeps its height, and the nearest road, below the car,
// goes off the bottom of the screen. The sky and scenery above the horizon keep their size and
// move up with it (the top of the sky goes off the screen); the HUD stays where it is, and
// sprites move with the ground line their object stands on.
//
// Camera smoothing (ppu->camSmooth, full view and tall road): on hills the game moves the
// horizon up and down in steps of a few rows each update, and the taller road makes those
// steps bigger. With smoothing, the horizon goes on the screen part way between its level
// place and where the game puts it (CAM_KEEP), and eases there over a few frames
// (CAM_EASE). The player's car stays put: the road between it and the horizon is drawn a
// little shorter or taller to fit, and the sky and scenery move with the horizon.
//
// Rival view (the full view with ppu->rivalView): the player's view fills the top three
// quarters of the screen, and the computer rival's view (the bottom view) is kept in the
// quarter below it, with of its HUD only the speed and position. Both keep the original's
// road angle: the player's view has more sky above it, the rival's is cut from the top.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <math.h>

#include "ppu.h"
#include "snes.h"

#define SCREEN_LINES 224
#define VIEW_LINES 108   // lines 1-108 (pixel rows 0-107) are the top view
#define VIEW_TOP 4       // its first row; the rows above are a black border
#define VIEW_STEP 112    // the bottom view is this many rows lower
#define ROAD_ROW 31      // the road below this row is drawn f->scale times taller, ending at
                         // the bottom of the screen: 1.3 keeps the horizon low and the road
                         // flat as in the original; 2 (tall road) fills the screen with road
#define CAM_KEEP 0.5f    // camera smoothing: how much of the horizon's climb and fall is kept ...
#define CAM_EASE 0.15f   // ... and how much of the way there it moves each frame
#define TALL_CAM_JUMP 40  // tall road camera smoothing: a sky edge this far from the last isn't followed ...
#define TALL_CAM_GAP 16   // ... the sky is moved down at most this far ...
#define TALL_CAM_LEVEL 0.01f  // ... and the edge's level-ground place follows its average this fast
#define TALL_SKY_FIRST 8  // the sky edge is looked for from this row down
#define HILL_ROWS 24     // the gap above the view closes as the horizon climbs this far
#define SKY_ROWS 40      // the most rows of scenery carried on above the view
#define HUD_SPLIT 47     // full view: parts of the HUD centred below this row ...
#define HUD_MOVE 116     // ... move down this far, and so do the race messages (f->hudMove:
                         // the view's last row to the bottom of the part of the screen it fills)
#define RIVAL_TOP 168    // rival view: the rival's view fills the rows from here down (a
                         // quarter of the screen), the player's the rows above, less ...
#define RIVAL_GAP 2      // ... a dark gap this tall between them
                         // Both views keep the original's road angle (scale 1): the
                         // player's has more sky above, the rival's is cut from the top
                         // (its sky and the far road) so its car stays whole.
#define RIVAL_SPEED_ROW 15  // the speedometer's box: from this row of the view ...
#define RIVAL_SPEED_X 184   // ... and this column (its bar is above and left of it) ...
#define RIVAL_SPEED_TOP 3   // ... goes to this row of the rival's quarter
#define HUD_LEFT ppu->hudLeft    // widescreen: parts of the HUD centred left of this move left ...
#define HUD_RIGHT ppu->hudRight  // ... and from this one on, right (64 and 160; Top Gear 3000 100, 152)
#define HUD_NEAR 8       // a small part this close under or over a side part, within its width, goes with it
#define HUD_GAP 6        // HUD pixels this close together are one part (a word, the map)
#define HUD_PARTS 4096

typedef struct PpuFullView {
  bool got[SCREEN_LINES];
  int horizon;     // the first row of road, this frame
  int outHorizon;  // where it is on the screen
  int off;         // the view's first row: 0 for the top view, VIEW_STEP for the bottom one
  int outTop, outBottom;  // the screen rows it fills (all of them, but for the rival view)
  int hudMove;     // how far the HUD's low parts move down: the view's last row to outBottom
  bool rival;      // composing the rival's view of the rival view
  float scale;     // how much taller the road is drawn
  float outRoad;   // where ROAD_ROW is on the screen
  int skyRows;     // how many rows of scenery carry on above the top of the view
  bool skyFill;    // above those rows: plain sky of skyColour[view]
  bool haveSkyColour[2];
  uint16_t skyColour[2];  // the view's plain sky, when its scenery art draws one
  // Each view's top row from the last frame that had sky there, for when a hill brings
  // the road up to the top of the view (the full view shows more above it).
  uint8_t* skyState[2];
  int skyBg3Row[2];
  float hillGap[2];  // how open the gap above each view is (0-1), last frame
  // Camera smoothing: where each view's horizon (and the tall road's) was on the screen.
  float cam[2], tallCam;
  bool haveCam[2], haveTallCam;
  int tallCamH;      // the tall road's sky edge the smoothing last followed ...
  float tallCamS;    // ... how much taller it drew the near road ...
  float tallCamLevel;  // ... and where the edge goes on average
  int camIdle;       // frames since the last race frame
  bool interpolating;
  // Tall road: this frame's horizon (the first road row), where it goes on the screen, the
  // rows of road drawn taller (from the bottom) and how much taller.
  bool tall;
  int tallH, tallOutH;
  float tallA, tallD0, tallS;
  // The HUD's parts, moved: for each screen pixel, the game's pixel (ppu.h hudLine), each
  // row's BG1 scroll, and how far each HUD sprite moves (by view).
  int32_t hudSrc[SCREEN_LINES * PPU_LINE_BUF];
  uint16_t hudH[SCREEN_LINES], hudV[SCREEN_LINES];
  int16_t objDx[2][128], objDy[2][128];
  uint8_t* lines;  // SCREEN_LINES copies of the line state
  uint8_t* live;
  // VRAM as the top view was drawn: the bottom view's car art goes into the same place
  // afterwards. Swapped in while the top view is redrawn (vramLive keeps the rest).
  uint16_t vramTop[0x8000];
  uint16_t vramLive[0x8000];
  bool haveVramTop, vramIsTop;
  // High frame rate: the line states of the last two race frames, and the in-between ones.
  uint8_t* cur;
  uint8_t* prev;
  uint8_t* blend;
  bool haveCur, havePrev;
  uint8_t curFlags;  // how the last race frame was composed
  int curMargin;
  int phase, span;  // interpSpans: frames since the picture changed, and how long the last one lasted
} PpuFullView;

// The part of the PPU that decides how a line looks, apart from VRAM.
static size_t stateStart(void) { return offsetof(Ppu, cgram); }
static size_t stateSize(void) { return offsetof(Ppu, hCount) - offsetof(Ppu, cgram); }

static void loadState(Ppu* ppu, const uint8_t* src) {
  memcpy((uint8_t*) ppu + stateStart(), src, stateSize());
}

static const uint8_t* lineState(PpuFullView* f, int row) {
  if(row < 0) row = 0;
  if(row >= SCREEN_LINES) row = SCREEN_LINES - 1;
  return f->lines + (size_t) row * stateSize();
}

static const Ppu* asPpu(const uint8_t* state) { return (const Ppu*) (state - stateStart()); }

void ppu_fullCapture(Ppu* ppu, int line) {
  int row = line - 1;
  if(row < 0 || row >= SCREEN_LINES) return;
  PpuFullView* f = ppu->full;
  if(f == NULL) {
    f = calloc(1, sizeof(PpuFullView));
    if(f == NULL) return;
    f->lines = malloc(SCREEN_LINES * stateSize());
    f->live = malloc(stateSize());
    if(f->lines == NULL || f->live == NULL) {
      free(f->lines);
      free(f->live);
      free(f);
      return;
    }
    ppu->full = f;
  }
  memcpy(f->lines + (size_t) row * stateSize(), (uint8_t*) ppu + stateStart(), stateSize());
  f->got[row] = true;
  if(row == VIEW_LINES - 1) {
    memcpy(f->vramTop, ppu->vram, sizeof(f->vramTop));
    f->haveVramTop = true;
  }
}

static int bg3Row(PpuFullView* f, int row) {
  return (asPpu(lineState(f, row))->bgLayer[2].vScroll + row + 1) & 0x3ff;
}

static int wrap10(int d) { return ((d + 512) & 0x3ff) - 512; }

// Tall road: where row src goes on the screen, and the other way round.
// The player's car's line (f->tallA) stays where it is; the road below it goes off the
// bottom of the screen.
static float tallMap(PpuFullView* f, float src) {
  float a = f->tallA;
  if(src < f->tallH) return src + (f->tallOutH - f->tallH);
  float d = a - src;
  return a - (d <= f->tallD0 ? d * f->tallS : f->tallD0 * f->tallS + (d - f->tallD0));
}

static float tallUnmap(PpuFullView* f, int y) {
  float a = f->tallA;
  if(y < f->tallOutH) return (float) (y - (f->tallOutH - f->tallH));
  float e = a - y;
  return a - (e <= f->tallD0 * f->tallS ? e / f->tallS : f->tallD0 + (e - f->tallD0 * f->tallS));
}

// Where a row of the view goes, from the top of the rows it fills (f->outTop).
static float mapRow(PpuFullView* f, float row) {
  if(f->tall) return tallMap(f, row);
  if(row >= f->horizon) return f->outRoad + (row - ROAD_ROW) * f->scale;
  return row + (f->outHorizon - f->horizon);
}

// Where a row of the screen as the game drew it goes (in the view being composed).
int ppu_fullMapRow(Ppu* ppu, int row) {
  return ppu->full->outTop + (int) floorf(mapRow(ppu->full, (float) (row - ppu->full->off)) + 0.5f);
}

int ppu_fullViewOff(Ppu* ppu) { return ppu->full ? ppu->full->off : 0; }

// The HUD's parts. BG1 pixels close together (HUD_GAP) are one part, and so is a HUD
// sprite with what it touches, so a word, the map with its dots, or the pit-stop car stays
// whole. Widescreen moves each part out to the side its middle is on; the full view moves
// the parts centred low in the view (and the race messages in the middle) to the bottom
// of the screen, and the map to just above the gear.
typedef struct HudBox { int16_t x0, x1, y0, y1; } HudBox;

static int hudRoot(int* p, int i) {
  while(p[i] != i) i = p[i] = p[p[i]];
  return i;
}

static void hudJoin(int* p, int a, int b) {
  a = hudRoot(p, a);
  b = hudRoot(p, b);
  if(a != b) p[a] = b;
}

// Joins a sprite to a part (or two sprites), unless that would put two parts with HUD art
// into one: a sprite between two of them (a car bumping into the speedometer's corner, say)
// must not tie the speedometer to the player's car in the middle, or it would stay there.
static void hudJoinApart(int* p, bool* bg, int a, int b) {
  a = hudRoot(p, a);
  b = hudRoot(p, b);
  if(a == b || (bg[a] && bg[b])) return;
  p[a] = b;
  bg[b] = bg[b] || bg[a];
}

static bool boxesNear(const HudBox* a, const HudBox* b, int gx, int gy) {
  return a->x0 <= b->x1 + gx && b->x0 <= a->x1 + gx && a->y0 <= b->y1 + gy && b->y0 <= a->y1 + gy;
}

// A sprite's 9-bit x from 256 up is either off the left edge or, on a wide line, on the
// right. The race's objects say which (PPU_OBJ_LEFT); for others (the car in the pits),
// a sprite goes on the side nearer the sprites next to it in OAM, else on the left as on
// the SNES. Marks the left ones in the line states of rows first..last (ppu: the loaded
// middle row).
static void leftOrRight(Ppu* ppu, PpuFullView* f, int first, int last) {
  for(int i = 0; i < 128; i++) {
    if(ppu->objGround[i] != PPU_NO_GROUND || (ppu->objFlag[i] & PPU_OBJ_LEFT)) continue;
    if(!((ppu->highOam[i >> 2] >> ((i & 3) * 2)) & 1)) continue;
    int low = ppu->oam[i * 2] & 0xff, oy = ppu->oam[i * 2] >> 8;
    bool left = true;
    for(int d = 1; d <= 2; d++) {
      int k = -1;
      for(int s = -1; s <= 1 && k < 0; s += 2) {
        int j = i + s * d;
        if(j < 0 || j >= 128 || ((ppu->highOam[j >> 2] >> ((j & 3) * 2)) & 1)) continue;
        int jy = ppu->oam[j * 2] >> 8;
        if(jy >= 224 || (jy - oy > 64 || oy - jy > 64)) continue;
        k = j;
      }
      if(k < 0) continue;
      int nx = ppu->oam[k * 2] & 0xff;
      left = abs((low - 256) - nx) <= abs((low + 256) - nx);
      break;
    }
    if(!left) continue;
    ppu->objFlag[i] |= PPU_OBJ_LEFT;
    for(int r = first; r <= last; r++) ((Ppu*) (f->lines + (size_t) r * stateSize() - stateStart()))->objFlag[i] |= PPU_OBJ_LEFT;
  }
}

// Lays out the HUD of the rows first..last (one view): fills f->hudSrc for the screen rows
// they go to, f->hudH/V for them, and the view's sprite moves. m: how far the sides move
// out; full: the full view (the rows go to the whole screen).
static void layoutHud(Ppu* ppu, PpuFullView* f, int first, int last, int m, bool full, int view) {
  static HudBox box[HUD_PARTS + 128];
  static int parent[HUD_PARTS + 128];
  static bool bgSet[HUD_PARTS + 128];
  static int rowStart[SCREEN_LINES + 1];
  static uint8_t opaque[SCREEN_LINES][256];
  static int16_t dx[HUD_PARTS + 128], dy[HUD_PARTS + 128];
  int n = 0, rows = last - first + 1;
  int outFirst = full ? f->outTop : first, outLast = full ? f->outBottom : last;
  for(int y = outFirst; y <= outLast; y++) {
    int32_t* out = f->hudSrc + (size_t) y * PPU_LINE_BUF;
    for(int x = 0; x < PPU_LINE_BUF; x++) out[x] = -1;
  }
  for(int k = 0; k < rows; k++) {
    int r = first + k;
    rowStart[k] = n;
    loadState(ppu, lineState(f, r));
    int hl = ppu->hudLayer;
    f->hudH[r] = ppu->bgLayer[hl].hScroll;
    f->hudV[r] = ppu->bgLayer[hl].vScroll;
    bool on = ppu->layer[hl].mainScreenEnabled, all = on;
    for(int x = 0; x < 256; x++) {
      opaque[k][x] = on && ppu_bgOpaque(ppu, hl, x, r + 1);
      all = all && opaque[k][x];
    }
    if(all && m != 0 && !full) {
      // Solid all the way across (a border): carried on to the edges.
      int32_t* out = f->hudSrc + (size_t) r * PPU_LINE_BUF;
      for(int x = -m; x < 256 + m; x++) out[PPU_OBJX(x)] = r << 9 | (x < 0 ? 0 : x > 255 ? 255 : x);
      memset(opaque[k], 0, 256);
      continue;
    }
    for(int x = 0; x < 256;) {
      if(!opaque[k][x]) { x++; continue; }
      int x0 = x, x1 = x;
      while(x < 256 && (opaque[k][x] || x - x1 <= HUD_GAP)) {
        if(opaque[k][x]) x1 = x;
        x++;
      }
      if(n == HUD_PARTS) break;
      box[n] = (HudBox) {(int16_t) x0, (int16_t) x1, (int16_t) r, (int16_t) r};
      parent[n] = n;
      for(int j = k >= 2 ? rowStart[k - 2] : 0; j < rowStart[k]; j++) if(boxesNear(&box[j], &box[n], HUD_GAP, 2)) hudJoin(parent, j, n);
      n++;
    }
  }
  rowStart[rows] = n;
  for(int i = 0; i < n; i++) bgSet[i] = true;
  // HUD sprites, as the view's middle row has them.
  loadState(ppu, lineState(f, (first + last) / 2));
  if(m != 0) leftOrRight(ppu, f, first, last);
  // A big picture made of sprites (the car in the pits) is kept apart from the HUD it
  // passes over, or the map and speedometer would move with it and it with them.
  int sprite[128];
  static HudBox sbox[128];
  int sp[128];
  bool sOn[128];
  for(int i = 0; i < 128; i++) {
    sp[i] = i;
    sOn[i] = false;
    if(ppu->objGround[i] != PPU_NO_GROUND) continue;
    int size = ppu_objSize(ppu, i);
    int oy = ppu->oam[i * 2] >> 8;
    if(oy >= 224) oy -= 256;
    int x = ppu->oam[i * 2] & 0xff;
    if((ppu->highOam[i >> 2] >> ((i & 3) * 2)) & 1) x -= 256;
    sbox[i] = (HudBox) {(int16_t) x, (int16_t) (x + size - 1), (int16_t) (oy - 1), (int16_t) (oy + size - 2)};
    if(sbox[i].y1 < first || sbox[i].y0 > last || sbox[i].x1 < -64 || sbox[i].x0 > 255) continue;
    sOn[i] = true;
    for(int j = 0; j < i; j++) if(sOn[j] && boxesNear(&sbox[j], &sbox[i], 1, 1)) hudJoin(sp, j, i);
  }
  bool bigSprite[128];
  {
    HudBox ext[128];
    bool got[128] = {false};
    for(int i = 0; i < 128; i++) {
      if(!sOn[i]) continue;
      int r = hudRoot(sp, i);
      if(!got[r]) { ext[r] = sbox[i]; got[r] = true; continue; }
      if(sbox[i].x0 < ext[r].x0) ext[r].x0 = sbox[i].x0;
      if(sbox[i].x1 > ext[r].x1) ext[r].x1 = sbox[i].x1;
      if(sbox[i].y0 < ext[r].y0) ext[r].y0 = sbox[i].y0;
      if(sbox[i].y1 > ext[r].y1) ext[r].y1 = sbox[i].y1;
    }
    for(int i = 0; i < 128; i++) {
      bigSprite[i] = false;
      if(!sOn[i]) continue;
      const HudBox* e = &ext[hudRoot(sp, i)];
      bigSprite[i] = e->x1 - e->x0 >= 32 && e->y1 - e->y0 >= 32;
    }
  }
  for(int i = 0; i < 128; i++) {
    sprite[i] = -1;
    if(ppu->objGround[i] != PPU_NO_GROUND) continue;
    int size = ppu_objSize(ppu, i);
    int oy = ppu->oam[i * 2] >> 8;
    if(oy >= 224) oy -= 256;
    int x = ppu->oam[i * 2] & 0xff;
    if((ppu->highOam[i >> 2] >> ((i & 3) * 2)) & 1) x -= 256;
    HudBox b = {(int16_t) x, (int16_t) (x + size - 1), (int16_t) (oy - 1), (int16_t) (oy + size - 2)};
    if(b.y1 < first || b.y0 > last || b.x1 < 0 || b.x0 > 255) continue;
    int id = n + i;
    box[id] = b;
    parent[id] = id;
    bgSet[id] = false;
    sprite[i] = id;
    if(!bigSprite[i]) for(int j = 0; j < n; j++) if(boxesNear(&box[j], &b, 1, 1)) hudJoinApart(parent, bgSet, j, id);
    for(int j = 0; j < i; j++) if(sprite[j] >= 0 && bigSprite[j] == bigSprite[i] && boxesNear(&box[sprite[j]], &b, 1, 1)) hudJoinApart(parent, bgSet, sprite[j], id);
  }
  // Each part's extent, at its root.
  static HudBox part[HUD_PARTS + 128];
  static bool isRoot[HUD_PARTS + 128], hasBg[HUD_PARTS + 128];
  static HudBox bgPart[HUD_PARTS + 128];  // the extent of its HUD art alone
  int total = n + 128;
  for(int i = 0; i < total; i++) isRoot[i] = hasBg[i] = false;
  for(int i = 0; i < total; i++) {
    if(i >= n && sprite[i - n] < 0) continue;
    int p = hudRoot(parent, i);
    if(i < n) {
      if(!hasBg[p]) bgPart[p] = box[i];
      else {
        if(box[i].x0 < bgPart[p].x0) bgPart[p].x0 = box[i].x0;
        if(box[i].x1 > bgPart[p].x1) bgPart[p].x1 = box[i].x1;
      }
      hasBg[p] = true;
    }
    if(!isRoot[p]) { part[p] = box[i]; isRoot[p] = true; continue; }
    HudBox* q = &part[p];
    if(box[i].x0 < q->x0) q->x0 = box[i].x0;
    if(box[i].x1 > q->x1) q->x1 = box[i].x1;
    if(box[i].y0 < q->y0) q->y0 = box[i].y0;
    if(box[i].y1 > q->y1) q->y1 = box[i].y1;
  }
  int map = -1, lowLeft = SCREEN_LINES, speedBox = -1;
  for(int p = 0; p < total; p++) {
    if(!isRoot[p]) continue;
    const HudBox* q = &part[p];
    // Which side a part goes to is decided by its HUD art, not by sprites beside it.
    int cx = hasBg[p] ? (bgPart[p].x0 + bgPart[p].x1) / 2 : (q->x0 + q->x1) / 2;
    int cy = (q->y0 + q->y1) / 2 - f->off, h = q->y1 - q->y0 + 1;
    dx[p] = (int16_t) (cx < HUD_LEFT ? -m : cx >= HUD_RIGHT ? m : 0);
    dy[p] = 0;
    // Sprites with no HUD art under them (race messages, the car in the pits) stay in the
    // middle; big ones are a picture and don't move at all.
    if(!hasBg[p]) {
      dx[p] = 0;
      if(q->x1 - q->x0 >= 40 || h >= 40) continue;
    }
    if(f->tall) {
      // Tall road: the HUD stays, but Top Gear 2's car (in the HUD layer) moves with the
      // road row under it.
      if(ppu->hudStay && hasBg[p] && cx >= HUD_LEFT && cx < HUD_RIGHT && q->x1 - q->x0 >= 32 && h >= 16 && h <= 60) {
        int bottom = q->y1;
        dy[p] = (int16_t) ((int) floorf(tallMap(f, (float) bottom) + 0.5f) - bottom);
      }
      continue;
    }
    if(!full || h > 60) continue;  // a picture (the pits), not part of the HUD
    if(q->x1 - q->x0 >= 200 && h <= 8) { dy[p] = 2 * SCREEN_LINES; continue; }  // the view's border: not shown
    if(ppu->hudStay) {
      // Top Gear 2 draws the player's car in the HUD layer, in the middle: it moves down
      // with the road row under it; the rest of the HUD stays where it is.
      if(hasBg[p] && cx >= HUD_LEFT && cx < HUD_RIGHT && q->x1 - q->x0 >= 32 && h >= 16) {
        int bottom = q->y1 - f->off;
        dy[p] = (int16_t) ((int) floorf(mapRow(f, (float) bottom) + 0.5f) - bottom);
      }
      continue;
    }
    if(f->rival) {
      // The rival's view keeps only the speed (the box of the speedometer, the top right
      // part, without its bar) at the top and the position (a short part low on the right)
      // at the bottom.
      int top = q->y0 - f->off;
      if(hasBg[p] && cx >= HUD_RIGHT && top < VIEW_TOP + 8) {
        speedBox = p;
        dy[p] = RIVAL_SPEED_TOP - RIVAL_SPEED_ROW;
      } else if(hasBg[p] && cx >= HUD_RIGHT && cy >= HUD_SPLIT && h < 20) dy[p] = (int16_t) f->hudMove;
      else dy[p] = 2 * SCREEN_LINES;
      continue;
    }
    if(cx >= HUD_LEFT && cx < HUD_RIGHT) dy[p] = (int16_t) f->hudMove;
    else if(cy >= HUD_SPLIT) dy[p] = (int16_t) f->hudMove;
    if(cx < HUD_LEFT && dy[p] == 0 && h >= 16 && (map < 0 || h > part[map].y1 - part[map].y0 + 1)) map = p;
    if(cx < HUD_LEFT && dy[p] == f->hudMove && q->y0 - f->off < lowLeft) lowLeft = q->y0 - f->off;
  }
  if(map >= 0 && lowLeft < SCREEN_LINES && !ppu->hudMapTop) dy[map] = (int16_t) (lowLeft + f->hudMove - 6 - (part[map].y1 - f->off));
  if(m != 0) {
    // A small piece of HUD art that lies under (or over) a side part, within its width and a
    // few lines from it, goes with it: Top Gear 2's "MPH" under the speedometer joins it only
    // through the gear bar below, and when that bar is short (after a bump) "MPH" would be on
    // its own, centred just inside the middle, and stay there.
    for(int p = 0; p < total; p++) {
      if(!isRoot[p] || !hasBg[p] || dx[p] != 0) continue;
      const HudBox* q = &part[p];
      for(int o = 0; o < total; o++) {
        if(!isRoot[o] || !hasBg[o] || dx[o] == 0) continue;
        const HudBox* a = &part[o];
        if(bgPart[p].x0 < bgPart[o].x0 || bgPart[p].x1 > bgPart[o].x1) continue;
        if(q->y0 > a->y1 + HUD_NEAR || a->y0 > q->y1 + HUD_NEAR) continue;
        dx[p] = dx[o];
        dy[p] = dy[o];
        break;
      }
    }
  }
  if(full && ppu->hudSpeedBottom && !f->rival) {
    // The speedometer and timer (the right's top parts) go to the bottom right; the
    // position and fuel gauge move up to make room for them.
    int t0 = SCREEN_LINES, t1 = -1, b1 = -1;
    for(int p = 0; p < total; p++) {
      if(!isRoot[p] || dx[p] <= 0 && (part[p].x0 + part[p].x1) / 2 < HUD_RIGHT) continue;
      if(part[p].y1 - part[p].y0 + 1 > 60 || dy[p] > SCREEN_LINES) continue;
      int y0 = part[p].y0 - f->off, y1 = part[p].y1 - f->off;
      if(dy[p] == 0) { if(y0 < t0) t0 = y0; if(y1 > t1) t1 = y1; }
      else if(y1 + dy[p] > b1) b1 = y1 + dy[p];
    }
    if(t1 >= 0 && b1 >= 0) {
      int h = t1 - t0 + 1;
      for(int p = 0; p < total; p++) {
        if(!isRoot[p] || dx[p] <= 0 && (part[p].x0 + part[p].x1) / 2 < HUD_RIGHT) continue;
        if(part[p].y1 - part[p].y0 + 1 > 60 || dy[p] > SCREEN_LINES) continue;
        if(dy[p] == 0) dy[p] = (int16_t) (b1 - t1);
        else dy[p] = (int16_t) (dy[p] - h - 2);
      }
    }
  }
  // The pixels to their new places.
  for(int k = 0; k < rows; k++) {
    int r = first + k;
    for(int j = rowStart[k]; j < rowStart[k + 1]; j++) {
      int p = hudRoot(parent, j);
      if(p == speedBox && r - f->off < RIVAL_SPEED_ROW) continue;
      int y = (full ? r - f->off + f->outTop : r) + dy[p];
      if(y < outFirst || y > outLast) continue;
      int32_t* out = f->hudSrc + (size_t) y * PPU_LINE_BUF;
      for(int x = box[j].x0; x <= box[j].x1; x++) {
        int ox = x + dx[p];
        if(p == speedBox && x < RIVAL_SPEED_X) continue;
        if(opaque[k][x] && ox >= -PPU_WIDE_MAX && ox < 256 + PPU_WIDE_MAX) out[PPU_OBJX(ox)] = r << 9 | x;
      }
    }
  }
  for(int i = 0; i < 128; i++) {
    int p = sprite[i] >= 0 ? hudRoot(parent, sprite[i]) : -1;
    f->objDx[view][i] = p >= 0 ? dx[p] : 0;
    f->objDy[view][i] = p >= 0 ? dy[p] : 0;
  }
}

// The HUD for screen row y, of view 0 (top) or 1.
static void setHudLine(Ppu* ppu, PpuFullView* f, int y, int view) {
  ppu->hudLine = f->hudSrc + (size_t) y * PPU_LINE_BUF;
  ppu->hudRowH = f->hudH;
  ppu->hudRowV = f->hudV;
  memcpy(ppu->objHudDx, f->objDx[view], sizeof(ppu->objHudDx));
}

static void composeLine(Ppu* ppu, PpuFullView* f, int y) {
  float src;
  int ly = y - f->outTop;  // the row in the part of the screen the view fills
  bool road = ly >= f->outHorizon;
  if(road) src = ROAD_ROW + (ly - f->outRoad) / f->scale;
  else src = (float) (ly - (f->outHorizon - f->horizon));
  int a = (int) floorf(src);
  float t = src - a;
  if(a >= VIEW_LINES - 1) {
    a = VIEW_LINES - 1;
    t = 0;
  }
  int sky = a;  // the row the sky above the view repeats
  if(a < VIEW_TOP) a = VIEW_TOP;
  int use = road && t >= 0.5f ? a + 1 : a;
  // Rows of the view from here on.
  int o = f->off;
  a += o;
  sky += o;
  use += o;
  loadState(ppu, lineState(f, use));
  // The road: its row of art and its curve, between the two rows.
  BgLayer* bg3 = &ppu->bgLayer[2];
  int view = o != 0;
  bool crest = !road && sky < o + VIEW_TOP && f->skyState[view] && bg3Row(f, o + VIEW_TOP) != f->skyBg3Row[view];
  if(crest) {
    // A hill: the road reaches the top of the view, so above it is sky. The sky row as it
    // last was, with this frame's sprites.
    const Ppu* cur = asPpu(lineState(f, use));
    loadState(ppu, f->skyState[view]);
    memcpy(ppu->oam, cur->oam, sizeof(ppu->oam));
    memcpy(ppu->highOam, cur->highOam, sizeof(ppu->highOam));
    memcpy(ppu->objGround, cur->objGround, sizeof(ppu->objGround));
    memcpy(ppu->objFlag, cur->objFlag, sizeof(ppu->objFlag));
    memcpy(ppu->objIdent, cur->objIdent, sizeof(ppu->objIdent));
    ppu->objSize = cur->objSize;
    ppu->objTileAdr1 = cur->objTileAdr1;
    ppu->objTileAdr2 = cur->objTileAdr2;
    bg3->vScroll = (uint16_t) ((f->skyBg3Row[view] - (y + 1)) & 0x3ff);
    ppu->layer[1].mainScreenEnabled = false;
    ppu->layer[1].subScreenEnabled = false;
  } else if(road && t > 0) {
    const Ppu* pa = asPpu(lineState(f, a));
    const Ppu* pb = asPpu(lineState(f, a + 1));
    int ra = bg3Row(f, a), rb = bg3Row(f, a + 1);
    int d = wrap10(rb - ra);
    if(d >= -16 && d <= 16) {
      int row = ra + (int) floorf(d * t + 0.5f);
      int ha = pa->bgLayer[2].hScroll, hb = pb->bgLayer[2].hScroll;
      bg3->hScroll = (uint16_t) ((ha + (int) floorf(wrap10(hb - ha) * t + 0.5f)) & 0x3ff);
      bg3->vScroll = (uint16_t) ((row - (y + 1)) & 0x3ff);
    } else {
      bg3->vScroll = (uint16_t) ((bg3Row(f, use) - (y + 1)) & 0x3ff);
    }
  } else {
    bg3->vScroll = (uint16_t) ((bg3Row(f, use) - (y + 1)) & 0x3ff);
  }
  // The scenery: the source row, or above the view the rows above it.
  BgLayer* bg2 = &ppu->bgLayer[1];
  int row2 = road ? use : sky;
  if(!crest) bg2->vScroll = (uint16_t) ((asPpu(lineState(f, use))->bgLayer[1].vScroll + row2 - y) & 0x3ff);
  if(!crest && !road && sky < o + VIEW_TOP && o + VIEW_TOP - sky > f->skyRows) {
    ppu->layer[1].mainScreenEnabled = false;
    ppu->layer[1].subScreenEnabled = false;
    if(f->skyFill) {
      // Plain sky: its colour, not the road layer's behind the scenery.
      ppu->layer[2].mainScreenEnabled = false;
      ppu->layer[2].subScreenEnabled = false;
      ppu->cgram[0] = f->skyColour[view];
    }
  }
  setHudLine(ppu, f, y, o != 0);
  // Sprites move with the ground under their object; the HUD's with the HUD.
  for(int i = 0; i < 128; i++) {
    int oy = ppu->oam[i * 2] >> 8;
    int g = ppu->objGround[i];
    int shift = 0;
    if(g != PPU_NO_GROUND) {
      shift = ppu_fullMapRow(ppu, g) - g;
      if(oy >= 224) oy -= 256;  // the part above the top of the view
    } else if(oy < 224) {
      shift = f->objDy[o != 0][i] + f->outTop - o;
    }
    ppu->objShift[i] = (int16_t) shift;
    if(shift) {
      int ny = oy + shift;
      ppu->oam[i * 2] = (uint16_t) ((ppu->oam[i * 2] & 0xff) | ((ny < 224 ? ny & 0xff : 0xf0) << 8));
    }
  }
  ppu_runLine(ppu, y + 1);
  ppu->hudLine = NULL;
}

// Camera smoothing: where the horizon goes on the screen this frame, given its place on
// level ground and where the game's picture has it (raw). In between pictures of the high
// frame rate it stays where the last race frame left it.
static float smoothCam(PpuFullView* f, float* cam, bool* have, float level, float raw) {
  float target = level + (raw - level) * CAM_KEEP;
  if(!*have) {
    *cam = target;
    *have = true;
  }
  if(f->interpolating) return *cam;
  *cam += (target - *cam) * CAM_EASE;
  return *cam;
}

// The view composed from here on, into screen rows top..bottom with its road drawn scale
// times as tall, and its horizon: the first row where the road's rows start to change.
// crop: the road never changes height, and the view is cut from the top when it doesn't fit.
static void setView(Ppu* ppu, PpuFullView* f, int off, int top, int bottom, float scale, bool crop) {
  f->off = off;
  f->outTop = top;
  f->outBottom = bottom;
  int last = bottom - top;  // the last row, from the top of those rows
  f->hudMove = last - (VIEW_LINES - 1);
  f->scale = scale;
  f->outRoad = last - (VIEW_LINES - 1 - ROAD_ROW) * f->scale;
  float level = f->outRoad;  // the horizon's place on level ground
  f->horizon = VIEW_LINES - 1;
  for(int row = VIEW_TOP + 2; row < VIEW_LINES; row++) {
    if(bg3Row(f, off + row) != bg3Row(f, off + row - 1)) {
      f->horizon = row;
      break;
    }
  }
  int view = off != 0;
  // Sky: a long run of the same road-layer row above the road.
  if(f->horizon >= VIEW_TOP + 20) {
    if(f->skyState[view] == NULL) f->skyState[view] = malloc(stateSize());
    if(f->skyState[view]) {
      memcpy(f->skyState[view], lineState(f, off + VIEW_TOP), stateSize());
      f->skyBg3Row[view] = bg3Row(f, off + VIEW_TOP);
    }
  }
  // Over a hill the road can reach the top of the view: those top rows are road too.
  if(f->skyState[view] && bg3Row(f, off + VIEW_TOP) != f->skyBg3Row[view]) f->horizon = VIEW_TOP;
  // Above the horizon the sky and scenery keep their size. On level ground that leaves a gap
  // above the view's top row, filled with more sky and scenery; as the horizon climbs (up
  // or down a hill) the gap closes and the road is drawn taller, so nothing has to be made
  // up: by HILL_ROWS above its level place, the top of the view is the top of the screen.
  // The gap opens again slowly, so a bump in the road doesn't flash the sky.
  float t = (float) (f->horizon - (ROAD_ROW - HILL_ROWS)) / HILL_ROWS;
  if(t < 0) t = 0;
  if(t > 1) t = 1;
  if(t > f->hillGap[view] + 0.04f) t = f->hillGap[view] + 0.04f;
  if(!f->interpolating) f->hillGap[view] = t;
  if(t < 1 && !crop) {
    float gap = f->outRoad - (ROAD_ROW - VIEW_TOP);  // on level ground
    float sky = gap * t + (f->horizon - VIEW_TOP);
    f->scale = (last - sky) / (VIEW_LINES - 1 - f->horizon);
    f->outRoad = last - (VIEW_LINES - 1 - ROAD_ROW) * f->scale;
  }
  if(ppu->camSmooth && !crop && f->horizon < VIEW_LINES - 1) {
    // The road from the horizon to the bottom of the view fills the rows below where the
    // smoothed horizon goes (drawn between half and four times as tall as the game drew it).
    int rows = VIEW_LINES - 1 - f->horizon;
    float raw = f->outRoad + (f->horizon - ROAD_ROW) * f->scale;
    float c = smoothCam(f, &f->cam[view], &f->haveCam[view], level, raw);
    if(c < last - rows * 4.0f) c = last - rows * 4.0f;
    if(c > last - rows * 0.5f) c = last - rows * 0.5f;
    f->scale = (last - c) / rows;
    f->outRoad = last - (VIEW_LINES - 1 - ROAD_ROW) * f->scale;
  }
  f->outHorizon = (int) floorf(f->outRoad + (f->horizon - ROAD_ROW) * f->scale + 0.5f);
  // The scenery (mountains, buildings) that the top of the view cut off carries on above
  // it, up to its first empty row.
  f->skyRows = 0;
  f->skyFill = false;
  loadState(ppu, lineState(f, off + VIEW_TOP));
  bool plainFound = false, emptyFound = false;
  for(int d = 1; d <= SKY_ROWS; d++) {
    // Scenery has sky between its shapes: stop at an empty row. A row of one colour all
    // the way across is plain sky (Top Gear 2's 2-player views draw their sky as scenery
    // art, with no empty row): that colour fills the rows from there up.
    int line = off + VIEW_TOP + 1 - d;
    int first = ppu_bgPixel(ppu, 1, 0, line), count = 0;
    bool plain = first != 0;
    for(int x = 0; x < 256; x++) {
      int c = ppu_bgPixel(ppu, 1, x, line);
      count += c != 0;
      plain = plain && c != 0 && ppu->cgram[c] == ppu->cgram[first];
    }
    if(count == 0) {
      emptyFound = true;
      break;
    }
    if(plain) {
      plainFound = true;
      f->skyColour[view] = ppu->cgram[first];
      break;
    }
    f->skyRows = d;
  }
  if(emptyFound) f->haveSkyColour[view] = false;
  if(plainFound) f->haveSkyColour[view] = true;
  else if(!emptyFound && f->haveSkyColour[view]) {
    // No plain row in reach, in a view whose sky is plain: a near object (the start banner)
    // reaches the top of the view, and the art above it is not meant to be seen.
    f->skyRows = 0;
  }
  f->skyFill = f->haveSkyColour[view] && !emptyFound;
}

// Another screen in widescreen: the picture in the middle, black at the sides.
static void pillarbox(Ppu* ppu) {
  int m = ppu->wideMargin, w = 256 + 2 * m;
  for(int y = 0; y < SCREEN_LINES; y++) {
    uint32_t* out = ppu->wideBuffer + (size_t) y * w;
    const uint8_t* row = &ppu->pixelBuffer[(y + (ppu->evenFrame ? 0 : 239)) * 2048];
    for(int x = 0; x < m; x++) out[x] = out[w - 1 - x] = 0;
    for(int x = 0; x < 256; x++) {
      const uint8_t* p = row + x * 8 + 4 + ppu->pixelOutputFormat;
      out[m + x] = (uint32_t) p[2] << 16 | (uint32_t) p[1] << 8 | p[0];
    }
  }
}

static void composeFrame(Ppu* ppu, PpuFullView* f, uint8_t flags, int m);

// High frame rate: keeps this race frame's line states, and the last one's. With
// interpSpans, only frames where the game's picture changed count: the frames in between
// show the same picture again.
static void keepFrame(Ppu* ppu, PpuFullView* f, uint8_t flags, int m) {
  size_t size = SCREEN_LINES * stateSize();
  if(ppu->interpSpans) {
    if(!(flags & PPU_NEW_PICTURE) && f->haveCur) {
      if(f->phase < 8) f->phase++;
      return;
    }
    f->span = f->haveCur ? f->phase + 1 : 1;
    f->phase = 0;
    flags &= (uint8_t) ~PPU_NEW_PICTURE;
  }
  if(f->cur == NULL) {
    f->cur = malloc(size);
    f->prev = malloc(size);
    f->blend = malloc(size);
    if(f->cur == NULL || f->prev == NULL || f->blend == NULL) {
      free(f->cur);
      free(f->prev);
      free(f->blend);
      f->cur = f->prev = f->blend = NULL;
      return;
    }
  }
  uint8_t* t = f->prev;
  f->prev = f->cur;
  f->cur = t;
  memcpy(f->cur, f->lines, size);
  f->havePrev = f->haveCur && f->curFlags == flags && f->curMargin == m;
  f->haveCur = true;
  f->curFlags = flags;
  f->curMargin = m;
}

static Ppu* blendRow(PpuFullView* f, int row) { return (Ppu*) (f->blend + (size_t) row * stateSize() - stateStart()); }
static const Ppu* rowOf(const uint8_t* lines, int row) { return asPpu(lines + (size_t) row * stateSize()); }

static float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static uint16_t lerpScroll(int a, int b, float t) { return (uint16_t) ((a + (int) floorf(wrap10(b - a) * t + 0.5f)) & 0x3ff); }
// The scenery's sideways scroll between two frames. Its picture repeats every tilemap width
// (256 or 512 pixels), and the game wraps the scroll there, so it moves the short way round.
static uint16_t lerpScenery(const BgLayer* p, const BgLayer* c, float t) {
  int w = c->tilemapWider ? 512 : 256;
  int d = (c->hScroll - p->hScroll) & (w - 1);
  if(d >= w / 2) d -= w;
  return (uint16_t) ((p->hScroll + (int) floorf(d * t + 0.5f)) & 0x3ff);
}

// In the rows first..last of a frame, the fractional row where the road is depth d ahead
// (depth grows up the screen), or -1 when no road row is that far. Clamped to the nearest
// road row below.
static float rowAtDepth(const uint8_t* lines, int first, int last, float d) {
  int below = -1;  // the lowest road row
  for(int y = last; y >= first; y--) {
    int dy = rowOf(lines, y)->lineDepth;
    if(dy == PPU_NO_DEPTH) continue;
    if(below < 0) {
      below = y;
      if(d <= dy) return (float) y;
      continue;
    }
    int dn = rowOf(lines, y + 1)->lineDepth;
    if(dn != PPU_NO_DEPTH && d >= dn && d <= dy) return dy == dn ? (float) y : y + 1 - (d - dn) / (float) (dy - dn);
  }
  return -1;
}

// The rows of one view for t of a frame after the last: each road row shows the row of
// the last frame that will be at its depth by then, its sideways scroll between the two
// frames; the sky and scenery scroll between the two frames.
static void blendView(PpuFullView* f, int first, int last, float t) {
  // How far the camera moved (track units).
  int moved = 0;
  for(int y = last; y >= first; y--) {
    const Ppu* c = rowOf(f->cur, y);
    const Ppu* p = rowOf(f->prev, y);
    if(c->lineDepth == PPU_NO_DEPTH || p->lineDepth == PPU_NO_DEPTH) continue;
    moved = (int16_t) (c->lineCam - p->lineCam);
    break;
  }
  if(moved < -0x80 || moved > 0x80) moved = 0;  // over the line, or a restart
  for(int y = first; y <= last; y++) {
    Ppu* b = blendRow(f, y);
    const Ppu* c = rowOf(f->cur, y);
    const Ppu* p = rowOf(f->prev, y);
    if(c->lineDepth == PPU_NO_DEPTH) {
      b->bgLayer[1].hScroll = lerpScenery(&p->bgLayer[1], &c->bgLayer[1], t);
      b->bgLayer[1].vScroll = lerpScroll(p->bgLayer[1].vScroll, c->bgLayer[1].vScroll, t);
      continue;
    }
    float d = c->lineDepth;
    float sc = rowAtDepth(f->cur, first, last, d - (1 - t) * moved * 8);
    if(sc < 0) continue;
    int a = (int) floorf(sc);
    float u = sc - a;
    if(a >= last) {
      a = last;
      u = 0;
    }
    int use = u >= 0.5f ? a + 1 : a;
    memcpy(f->blend + (size_t) y * stateSize(), f->cur + (size_t) use * stateSize(), stateSize());
    b = blendRow(f, y);
    // The road's shape on this row: its row of art (how wide the road is this far ahead)
    // and its sideways scroll (the bends, and where the car is across the road) belong to
    // the screen row, not to the stretch of track it shows: from one frame to the next
    // they hardly change. So they go between this row in the two frames, and only the
    // stripes and colours above come from the row showing the same stretch of track.
    // (Taking the shape from that row too drew the road as wide as a nearer row, and bent
    // its edges where those rows run out at the bottom of the view.)
    int rc = (c->bgLayer[2].vScroll + y + 1) & 0x3ff;
    int row = rc;
    uint16_t hs = c->bgLayer[2].hScroll;
    if(p->lineDepth != PPU_NO_DEPTH) {
      int rp = (p->bgLayer[2].vScroll + y + 1) & 0x3ff;
      int dr = wrap10(rc - rp);
      if(dr >= -16 && dr <= 16) row = rp + (int) floorf(dr * t + 0.5f);
      else if(t < 0.5f) row = rp;  // a hill's crest: the nearer frame's row
      hs = lerpScroll(p->bgLayer[2].hScroll, c->bgLayer[2].hScroll, t);
    }
    b->bgLayer[2].vScroll = (uint16_t) ((row - (y + 1)) & 0x3ff);
    b->bgLayer[2].hScroll = hs;
    // Keep the HUD and the scenery of the row itself.
    b->bgLayer[0] = c->bgLayer[0];
    b->bgLayer[1].hScroll = lerpScenery(&p->bgLayer[1], &c->bgLayer[1], t);
    b->bgLayer[1].vScroll = c->bgLayer[1].vScroll;
  }
}

// Top Gear 2 (no road depths recorded): every background row's scroll goes between the
// two frames. A road row's art row (vScroll + row) moves smoothly down the screen as the
// camera drives on, so at a fixed screen row it moves a short way between frames; where it
// jumps (a hill, the next segment's art) the nearer frame's row is kept as it is.
static void blendLerp(PpuFullView* f, int first, int last, float t, int hudLayer) {
  for(int y = first; y <= last; y++) {
    Ppu* b = blendRow(f, y);
    const Ppu* c = rowOf(f->cur, y);
    const Ppu* p = rowOf(f->prev, y);
    if(c->mode != p->mode) continue;
    for(int l = 0; l < 4; l++) {
      if(l == hudLayer) continue;  // the HUD's layer stays put
      const BgLayer* pl = &p->bgLayer[l];
      const BgLayer* cl = &c->bgLayer[l];
      int dv = wrap10(cl->vScroll - pl->vScroll);
      int w = cl->tilemapWider ? 512 : 256;
      int dh = (cl->hScroll - pl->hScroll) & (w - 1);
      if(dh >= w / 2) dh -= w;
      if(dv < -16 || dv > 16 || dh < -48 || dh > 48) {
        if(t < 0.5f) b->bgLayer[l] = *pl;
        continue;
      }
      b->bgLayer[l].vScroll = (uint16_t) ((pl->vScroll + (int) floorf(dv * t + 0.5f)) & 0x3ff);
      b->bgLayer[l].hScroll = (uint16_t) ((pl->hScroll + (int) floorf(dh * t + 0.5f)) & 0x3ff);
    }
  }
}

// Moves each object back toward where it was in the last frame: (1 - t) of the way. Uses
// the objects of one row, c in this frame and p in the last.
static void blendObjects(const Ppu* c, const Ppu* p, float t, int16_t dx[128], int16_t dy[128]) {
  for(int i = 0; i < 128; i++) {
    dx[i] = dy[i] = 0;
    uint16_t id = c->objIdent[i];
    if(id == 0) continue;
    // The object's first sprite in each frame.
    int k = 0, j = 0;
    while(c->objIdent[k] != id) k++;
    while(j < 128 && p->objIdent[j] != id) j++;
    if(j == 128) continue;
    int mx = c->objAnchorX[k] - p->objAnchorX[j], my = c->objAnchorY[k] - p->objAnchorY[j];
    if(mx < -64 || mx > 64 || my < -64 || my > 64) continue;
    dx[i] = (int16_t) -floorf((1 - t) * mx + 0.5f);
    dy[i] = (int16_t) -floorf((1 - t) * my + 0.5f);
  }
}

// Whether two rows have the same objects in the same places.
static bool sameObjects(const Ppu* a, const Ppu* b) {
  return memcmp(a->objIdent, b->objIdent, sizeof(a->objIdent)) == 0 &&
         memcmp(a->objAnchorX, b->objAnchorX, sizeof(a->objAnchorX)) == 0 &&
         memcmp(a->objAnchorY, b->objAnchorY, sizeof(a->objAnchorY)) == 0;
}

static void moveObjects(Ppu* b, const int16_t dx[128], const int16_t dy[128]) {
  for(int i = 0; i < 128; i++) {
    if(dx[i] == 0 && dy[i] == 0) continue;
    int x = (b->oam[i * 2] & 0xff) | ((b->highOam[i >> 2] >> ((i & 3) * 2)) & 1) << 8;
    int y = b->oam[i * 2] >> 8;
    if(y >= 224 + 16 && y < 256) continue;  // hidden
    x = (x + dx[i]) & 0x1ff;
    y = (y + dy[i]) & 0xff;
    b->oam[i * 2] = (uint16_t) ((x & 0xff) | y << 8);
    uint8_t bit = (uint8_t) (1 << ((i & 3) * 2));
    b->highOam[i >> 2] = (uint8_t) ((b->highOam[i >> 2] & ~bit) | (x & 0x100 ? bit : 0));
    if(b->objGround[i] != PPU_NO_GROUND) b->objGround[i] = (int16_t) (b->objGround[i] + dy[i]);
  }
}

bool ppu_interpCompose(Ppu* ppu, float t) {
  PpuFullView* f = ppu->full;
  if(f == NULL || !f->haveCur || !f->havePrev || f->blend == NULL) return false;
  if(ppu->interpSpans && f->span > 0) t = (f->phase + t) / f->span;
  if(t < 0) t = 0;
  if(t > 1) t = 1;
  memcpy(f->blend, f->cur, SCREEN_LINES * stateSize());
  if(ppu->lineDepths == NULL) {
    blendLerp(f, 0, SCREEN_LINES - 1, t, ppu->hudLayer);
  } else {
    blendView(f, VIEW_TOP, VIEW_LINES - 1, t);
    blendView(f, VIEW_STEP + VIEW_TOP, VIEW_STEP + VIEW_LINES - 1, t);
  }
  // Each view has its own objects (in 2 players the race loads the other view's OAM part
  // way down the screen), so an object's movement comes from the objects of its own rows:
  // worked out again wherever the objects change.
  int16_t dx[128], dy[128];
  const Ppu* lastC = NULL;
  const Ppu* lastP = NULL;
  for(int y = 0; y < SCREEN_LINES; y++) {
    const Ppu* c = rowOf(f->cur, y);
    const Ppu* p = rowOf(f->prev, y);
    if(lastC == NULL || !sameObjects(c, lastC) || !sameObjects(p, lastP)) {
      blendObjects(c, p, t, dx, dy);
      lastC = c;
      lastP = p;
    }
    moveObjects(blendRow(f, y), dx, dy);
  }
  uint8_t* lines = f->lines;
  f->lines = f->blend;
  f->interpolating = true;
  composeFrame(ppu, f, f->curFlags, f->curMargin);
  f->interpolating = false;
  f->lines = lines;
  return true;
}

// Draws from the VRAM of the top view (top) or of the end of the frame.
static void useVram(Ppu* ppu, PpuFullView* f, bool top) {
  if(!f->haveVramTop || top == f->vramIsTop) return;
  if(top) {
    memcpy(f->vramLive, ppu->vram, sizeof(f->vramLive));
    memcpy(ppu->vram, f->vramTop, sizeof(f->vramTop));
  } else {
    memcpy(ppu->vram, f->vramLive, sizeof(f->vramLive));
  }
  f->vramIsTop = top;
}

// How much taller the full view draws the road.
static float roadScale(Ppu* ppu) { return ppu->roadScale > 0 ? ppu->roadScale : 1.3f; }

// The line state of row src drawn at screen row y, as it is (sprites moved with it).
static void copyLine(Ppu* ppu, PpuFullView* f, int src, int y) {
  loadState(ppu, lineState(f, src));
  for(int i = 0; i < 128; i++) {
    int oy = ppu->oam[i * 2] >> 8;
    if(oy >= 224) continue;  // hidden, or partly above the top
    int ny = oy + y - src;
    ppu->objShift[i] = (int16_t) (y - src);
    ppu->oam[i * 2] = (uint16_t) ((ppu->oam[i * 2] & 0xff) | ((ny >= 0 && ny < 224 ? ny : 0xf0) << 8));
  }
  ppu_runLine(ppu, y + 1);
}

// The rival view: the player's view over the top three quarters, the rival's below.
static void composeRival(Ppu* ppu, PpuFullView* f, uint8_t flags, int m) {
  int w = 256 + 2 * m;
  ppu->lineLeft = (int16_t) -m;
  ppu->lineRight = (int16_t) (256 + m);
  ppu->hudMargin = (int16_t) m;
  // The player: as the full view, in fewer rows, with the original's road angle.
  useVram(ppu, f, true);
  f->rival = false;
  setView(ppu, f, 0, 0, RIVAL_TOP - RIVAL_GAP - 1, 1.0f, false);
  layoutHud(ppu, f, VIEW_TOP, VIEW_LINES - 1, m, true, 0);
  for(int y = 0; y < RIVAL_TOP - RIVAL_GAP; y++) {
    ppu->lineOut = m > 0 ? ppu->wideBuffer + (size_t) y * w : NULL;
    composeLine(ppu, f, y);
  }
  // The gap: dark.
  for(int y = RIVAL_TOP - RIVAL_GAP; y < RIVAL_TOP; y++) {
    ppu->lineOut = m > 0 ? ppu->wideBuffer + (size_t) y * w : NULL;
    loadState(ppu, lineState(f, VIEW_LINES));
    ppu->forcedBlank = true;
    ppu_runLine(ppu, y + 1);
  }
  // The rival.
  useVram(ppu, f, false);
  if(flags & PPU_PIT_BOTTOM) {
    // In the pits: the middle of the pit scene as it is.
    int from = VIEW_STEP + VIEW_TOP + (VIEW_LINES - VIEW_TOP - (SCREEN_LINES - RIVAL_TOP)) / 2;
    for(int y = RIVAL_TOP; y < SCREEN_LINES; y++) {
      ppu->lineOut = m > 0 ? ppu->wideBuffer + (size_t) y * w : NULL;
      copyLine(ppu, f, from + y - RIVAL_TOP, y);
      if(m > 0) {
        uint32_t* out = ppu->lineOut;
        for(int x = 0; x < m; x++) out[x] = out[w - 1 - x] = 0;
      }
    }
  } else {
    f->rival = true;
    setView(ppu, f, VIEW_STEP, RIVAL_TOP, SCREEN_LINES - 1, 1.0f, true);
    layoutHud(ppu, f, VIEW_STEP + VIEW_TOP, VIEW_STEP + VIEW_LINES - 1, m, true, 1);
    for(int y = RIVAL_TOP; y < SCREEN_LINES; y++) {
      ppu->lineOut = m > 0 ? ppu->wideBuffer + (size_t) y * w : NULL;
      composeLine(ppu, f, y);
    }
    f->rival = false;
  }
  f->off = 0;
  f->outTop = 0;
  f->outBottom = SCREEN_LINES - 1;
  ppu->fullComposing = false;
  ppu->lineLeft = 0;
  ppu->lineRight = 256;
  ppu->hudMargin = 0;
  ppu->lineOut = NULL;
  useVram(ppu, f, false);
  loadState(ppu, f->live);
}

// Tall road: a BG layer's row of art on screen row r, as the game drew it.
static int bgRow(PpuFullView* f, int l, int r) {
  return (asPpu(lineState(f, r))->bgLayer[l].vScroll + r + 1) & 0x3ff;
}

// Whether row r's backgrounds (but the HUD's) are scrolled differently from the row above:
// every row of the road is, the sky and scenery above it are drawn as they are.
static bool tallScrollChanges(Ppu* ppu, PpuFullView* f, int r) {
  const Ppu* a = asPpu(lineState(f, r - 1));
  const Ppu* b = asPpu(lineState(f, r));
  for(int l = 0; l < 3; l++) {
    if(l == ppu->hudLayer) continue;
    if(a->bgLayer[l].hScroll != b->bgLayer[l].hScroll || a->bgLayer[l].vScroll != b->bgLayer[l].vScroll) return true;
  }
  return false;
}

// Camera smoothing in the tall road: the sky's lower edge, or 0 if there is none. The game
// draws the sky by showing one row of a background's art again and again (its colours
// change by line); the edge is the first row, from TALL_SKY_FIRST down, where such a
// background shows another row. Backgrounds drawn as they are up there don't count.
static int tallSkyEdge(Ppu* ppu, PpuFullView* f) {
  bool sky[3];
  bool any = false;
  for(int l = 0; l < 3; l++) {
    int r = bgRow(f, l, TALL_SKY_FIRST);
    sky[l] = l != ppu->hudLayer && bgRow(f, l, TALL_SKY_FIRST + 1) == r && bgRow(f, l, TALL_SKY_FIRST + 2) == r;
    any = any || sky[l];
  }
  if(!any) return 0;
  for(int r = TALL_SKY_FIRST + 3; r < SCREEN_LINES; r++) {
    for(int l = 0; l < 3; l++) {
      if(sky[l] && bgRow(f, l, r) != bgRow(f, l, r - 1)) return r;
    }
  }
  return 0;
}

// Tall road (Top Gear 2 and 3000's 1-player race): see the top of the file.
static void composeTall(Ppu* ppu, PpuFullView* f, int m) {
  int last = SCREEN_LINES - 1;
  // The horizon: the road is the rows up from the bottom that each scroll differently
  // (a row or two the same doesn't end it; nor do the last few rows, which Top Gear 3000
  // scrolls as the one above).
  int h = last, same = 0;
  bool found = false;
  for(int r = last; r > 0; r--) {
    if(tallScrollChanges(ppu, f, r)) {
      found = true;
      same = 0;
      h = r;
    } else if(found && ++same == 3) {
      break;
    }
  }
  f->tall = true;
  f->tallH = h;
  f->tallS = ppu->tallScale > 0 ? ppu->tallScale : 2.0f;
  f->tallA = ppu->tallAnchor;
  f->tallD0 = (float) (ppu->tallAnchor - ppu->tallRow);
  f->tallOutH = 0;
  float raw = tallMap(f, (float) h);
  if(ppu->camSmooth) {
    // Camera smoothing. The horizon the road finds above jumps between a crest and the
    // road beyond it, and rain or snow (no scenery) can take it to the top: the camera
    // follows the sky's lower edge instead, the first row down from the top where the
    // backgrounds stop repeating one row of sky. The near road (from the car up to where
    // level road starts, or to the horizon if nearer) is drawn taller or shorter, from
    // half to twice its usual height, so that edge goes where the smoothed camera has it;
    // the far road, the scenery and the sky move with it.
    int edge = tallSkyEdge(ppu, f);
    float s0 = f->tallS;
    float d = f->tallA - h;
    float near = d > f->tallD0 ? f->tallD0 : d;  // rows of road the height change applies to
    float sc = f->haveTallCam ? f->tallCamS : s0;
    if(edge > 0 && near >= 8 && (!f->haveTallCam || abs(edge - f->tallCamH) <= TALL_CAM_JUMP)) {
      float onScreen = edge + near * (1 - s0);  // where the game's picture puts it
      if(!f->haveTallCam) f->tallCamLevel = onScreen;
      // Its place on level ground: where it has been on average lately.
      if(!f->interpolating) f->tallCamLevel += (onScreen - f->tallCamLevel) * TALL_CAM_LEVEL;
      float c = smoothCam(f, &f->tallCam, &f->haveTallCam, f->tallCamLevel, onScreen);
      if(c > edge + TALL_CAM_GAP) c = (float) (edge + TALL_CAM_GAP);  // little sky to make up above the game's
      sc = 1 - (c - edge) / near;
      if(sc < s0 * 0.5f) sc = s0 * 0.5f;
      if(sc > s0 * 2.0f) sc = s0 * 2.0f;
      if(!f->interpolating) {
        f->tallCamH = edge;
        f->tallCamS = sc;
      }
    }
    f->tallS = sc;
    raw = tallMap(f, (float) h);
  }
  f->tallOutH = (int) floorf(raw + 0.5f);
  f->off = 0;
  f->outTop = 0;
  f->outBottom = last;
  // The HUD keeps its place (widescreen moves its sides out).
  useVram(ppu, f, true);
  layoutHud(ppu, f, 0, VIEW_STEP - 1, m, false, 0);
  useVram(ppu, f, false);
  layoutHud(ppu, f, VIEW_STEP, last, m, false, 1);
  // Where each object's sprites move: with the line it stands on. Top Gear 3000 gives its
  // objects their place in its list: the line is the bottom of that object's lowest sprite.
  int16_t shift[128];
  {
    loadState(ppu, lineState(f, last));
    const Ppu* s = ppu;
    int ground[128];
    for(int i = 0; i < 128; i++) {
      ground[i] = PPU_NO_GROUND;
      int g = s->objGround[i];
      if(g == PPU_NO_GROUND) continue;
      if(!ppu->objGroundOrder) {
        ground[i] = g;
        continue;
      }
      int oy = s->oam[i * 2] >> 8;
      if(oy >= 224) oy -= 256;
      ground[i] = oy + ppu_objSize(ppu, i);
    }
    if(ppu->objGroundOrder) {
      // Behind a hill, the object's part below the crest is covered: a cover sprite (behind
      // the backgrounds, priority 0) earlier in the list hides it, and the road shows
      // there. Such an object is seen over the crest, so it moves with the cover's top.
      int low[128];
      for(int i = 0; i < 128; i++) {
        low[i] = ground[i];
        if(ground[i] == PPU_NO_GROUND) continue;
        int cover = PPU_NO_GROUND;
        for(int j = 0; j < 128; j++) {
          if(ground[j] == PPU_NO_GROUND || s->objGround[j] != s->objGround[i]) continue;
          if(ground[j] > low[i]) low[i] = ground[j];
          if(((s->oam[j * 2 + 1] >> 12) & 3) == 0) {
            int top = ground[j] - ppu_objSize(ppu, j);
            if(cover == PPU_NO_GROUND || top < cover) cover = top;
          }
        }
        if(cover != PPU_NO_GROUND) low[i] = cover;
      }
      memcpy(ground, low, sizeof(ground));
      // A floating object (a pickup bobbing over the road) stands where its shadow, the
      // next object in the list, does: its own lowest line is in the air.
      for(int i = 0; i < 128; i++) {
        if(ground[i] == PPU_NO_GROUND || !(s->objFlag[i] & PPU_OBJ_LIFTED)) continue;
        for(int j = 0; j < 128; j++) {
          if(ground[j] != PPU_NO_GROUND && s->objGround[j] == s->objGround[i] - 1 && !(s->objFlag[j] & PPU_OBJ_LIFTED)) {
            low[i] = ground[j];
            break;
          }
        }
      }
      memcpy(ground, low, sizeof(ground));
    }
    for(int i = 0; i < 128; i++) {
      if(ground[i] == PPU_NO_GROUND) shift[i] = PPU_NO_GROUND;
      else shift[i] = (int16_t) ((int) floorf(tallMap(f, (float) ground[i]) + 0.5f) - ground[i]);
    }
  }
  ppu->lineLeft = (int16_t) -m;
  ppu->lineRight = (int16_t) (256 + m);
  ppu->hudMargin = (int16_t) m;
  for(int y = 0; y <= last; y++) {
    ppu->lineOut = m > 0 ? ppu->wideBuffer + (size_t) y * (256 + 2 * m) : NULL;
    bool road = y >= f->tallOutH;
    float src = tallUnmap(f, y);
    int a = (int) floorf(src);
    float t = src - a;
    int above = a < 0 ? a : 0;  // camera smoothing can move the sky down: rows above the game's
    if(a < 0) a = 0, t = 0;
    if(a >= last) a = last, t = 0;
    int use = road && t >= 0.5f ? a + 1 : a;
    useVram(ppu, f, use < VIEW_STEP);
    loadState(ppu, lineState(f, use));
    // The backgrounds show the source row; on the road, its art row and curve go between
    // the two rows it falls between, so the taller road gets new detail.
    for(int l = 0; l < 3; l++) {
      if(l == ppu->hudLayer) continue;
      BgLayer* bg = &ppu->bgLayer[l];
      int row = bgRow(f, l, use);
      // Above the game's top row each background carries on as it goes there: the sky's
      // one row again, art drawn as it is (rain, snow) further up.
      if(above) row = bgRow(f, l, 0) + (bgRow(f, l, 1) - bgRow(f, l, 0)) * above;
      if(road && t > 0) {
        int ra = bgRow(f, l, a), rb = bgRow(f, l, a + 1);
        int d = wrap10(rb - ra);
        if(d >= -16 && d <= 16) {
          row = ra + (int) floorf(d * t + 0.5f);
          int ha = asPpu(lineState(f, a))->bgLayer[l].hScroll, hb = asPpu(lineState(f, a + 1))->bgLayer[l].hScroll;
          bg->hScroll = (uint16_t) ((ha + (int) floorf(wrap10(hb - ha) * t + 0.5f)) & 0x3ff);
        }
      }
      bg->vScroll = (uint16_t) ((row - (y + 1)) & 0x3ff);
    }
    setHudLine(ppu, f, y, y >= VIEW_STEP);
    for(int i = 0; i < 128; i++) {
      int oy = ppu->oam[i * 2] >> 8;
      int sh;
      if(shift[i] != PPU_NO_GROUND && (ppu->objFlag[i] & PPU_OBJ_FLAT)) {
        // Lying flat on the road: stretched with it, each line showing the object's
        // line as the road's source row has it.
        sh = y - use;
        if(oy >= 224) oy -= 256;
      } else if(shift[i] != PPU_NO_GROUND) {
        sh = shift[i];
        if(oy >= 224) oy -= 256;  // partly above the top
      } else if(oy < 224) {
        sh = f->objDy[y >= VIEW_STEP][i];
      } else {
        sh = 0;
      }
      ppu->objShift[i] = (int16_t) sh;
      if(sh) {
        int ny = oy + sh;
        ppu->oam[i * 2] = (uint16_t) ((ppu->oam[i * 2] & 0xff) | ((ny < 224 ? ny & 0xff : 0xf0) << 8));
      }
    }
    ppu_runLine(ppu, y + 1);
    ppu->hudLine = NULL;
  }
  f->tall = false;
  ppu->lineLeft = 0;
  ppu->lineRight = 256;
  ppu->hudMargin = 0;
  ppu->lineOut = NULL;
}

// Redraws the screen from the line states in f->lines.
static void composeFrame(Ppu* ppu, PpuFullView* f, uint8_t flags, int m) {
  bool side = (flags & PPU_SIDE_BY_SIDE) && m > 0;
  bool full = (flags & PPU_FULL_VIEW) || side;
  memcpy(f->live, (uint8_t*) ppu + stateStart(), stateSize());
  ppu->fullComposing = true;
  if(side) {
    // Each view full height in half the width, showing the middle of its picture, with its
    // HUD's sides moved in to its edges.
    int w = 256 + 2 * m, half = w / 2;
    ppu->lineLeft = (int16_t) (128 - half / 2);
    ppu->lineRight = (int16_t) (ppu->lineLeft + half);
    ppu->hudMargin = (int16_t) (half / 2 - 128);
    for(int v = 0; v < 2; v++) {
      useVram(ppu, f, v == 0);
      setView(ppu, f, v * VIEW_STEP, 0, SCREEN_LINES - 1, roadScale(ppu), false);
      layoutHud(ppu, f, v * VIEW_STEP + VIEW_TOP, v * VIEW_STEP + VIEW_LINES - 1, ppu->hudMargin, true, v);
      for(int y = 0; y < SCREEN_LINES; y++) {
        ppu->lineOut = ppu->wideBuffer + (size_t) y * w + v * (w - half);
        composeLine(ppu, f, y);
      }
    }
    for(int y = 0; y < SCREEN_LINES; y++) {  // a dark line between them
      uint32_t* out = ppu->wideBuffer + (size_t) y * w;
      out[half - 1] = out[w - half] = 0;
    }
    f->off = 0;
    useVram(ppu, f, false);
    ppu->fullComposing = false;
    ppu->lineLeft = 0;
    ppu->lineRight = 256;
    ppu->hudMargin = 0;
    ppu->lineOut = NULL;
    loadState(ppu, f->live);
    return;
  }
  if(full && ppu->rivalView) {
    composeRival(ppu, f, flags, m);
    return;
  }
  if((flags & PPU_TALL_ROAD) && ppu->tallRow > 0 && !full) {
    composeTall(ppu, f, m);
    ppu->fullComposing = false;
    useVram(ppu, f, false);
    loadState(ppu, f->live);
    return;
  }
  if(full) {
    useVram(ppu, f, true);
    setView(ppu, f, 0, 0, SCREEN_LINES - 1, roadScale(ppu), false);
    layoutHud(ppu, f, VIEW_TOP, VIEW_LINES - 1, m, true, 0);
  } else if(m > 0) {
    useVram(ppu, f, true);
    layoutHud(ppu, f, 0, VIEW_STEP - 1, m, false, 0);
    useVram(ppu, f, false);
    layoutHud(ppu, f, VIEW_STEP, SCREEN_LINES - 1, m, false, 1);
  }
  ppu->lineLeft = (int16_t) -m;
  ppu->lineRight = (int16_t) (256 + m);
  ppu->hudMargin = (int16_t) m;
  for(int y = 0; y < SCREEN_LINES; y++) {
    ppu->lineOut = m > 0 ? ppu->wideBuffer + (size_t) y * (256 + 2 * m) : NULL;
    useVram(ppu, f, full || y < VIEW_STEP);
    if(full) {
      composeLine(ppu, f, y);
    } else {
      loadState(ppu, lineState(f, y));
      memset(ppu->objShift, 0, sizeof(ppu->objShift));
      if(m > 0) setHudLine(ppu, f, y, y >= VIEW_STEP);
      ppu_runLine(ppu, y + 1);
      if(m > 0 && (flags & (y < VIEW_STEP ? PPU_PIT_TOP : PPU_PIT_BOTTOM))) {
        // The pit scene is scrolled art (the car too): past its sides there is only the HUD.
        uint32_t* out = ppu->lineOut;
        for(int x = -m; x < 256 + m; x++) {
          if(x == 0) x = 256;
          if(ppu->hudLine[PPU_OBJX(x)] < 0) out[x + m] = 0;
        }
      }
      ppu->hudLine = NULL;
    }
  }
  ppu->fullComposing = false;
  ppu->lineLeft = 0;
  ppu->lineRight = 256;
  ppu->hudMargin = 0;
  ppu->lineOut = NULL;
  useVram(ppu, f, false);
  loadState(ppu, f->live);
}

void ppu_fullCompose(Ppu* ppu) {
  PpuFullView* f = ppu->full;
  uint8_t flags = ppu->fullArmed;
  ppu->fullArmed = *ppu->raceFrame;
  *ppu->raceFrame = 0;
  int m = ppu->wideMargin;
  if(m > PPU_WIDE_MAX) m = PPU_WIDE_MAX;
  if(m > 0 && ppu->wideBuffer == NULL) {
    ppu->wideBuffer = calloc((size_t) PPU_LINE_BUF * SCREEN_LINES, sizeof(uint32_t));
    if(ppu->wideBuffer == NULL) return;
  }
  bool all = f != NULL && (flags & PPU_RACE_FRAME);
  int need = (flags & PPU_FULL_VIEW) && m == 0 && !ppu->rivalView ? VIEW_LINES : SCREEN_LINES;
  for(int i = 0; all && i < need; i++) all = f->got[i];
  bool got[SCREEN_LINES] = {false};
  if(f != NULL) {
    memcpy(got, f->got, sizeof(got));
    memset(f->got, 0, sizeof(f->got));
  }
  if(!all && ppu->fullSkipDraw && f != NULL && (flags & PPU_RACE_FRAME)) {
    // This frame's lines were left undrawn, but it can't be redrawn: draw the lines that
    // were kept as they were.
    memcpy(f->live, (uint8_t*) ppu + stateStart(), stateSize());
    ppu->fullComposing = true;
    for(int y = 0; y < SCREEN_LINES; y++) {
      if(!got[y]) continue;
      loadState(ppu, lineState(f, y));
      ppu_runLine(ppu, y + 1);
    }
    ppu->fullComposing = false;
    loadState(ppu, f->live);
  }
  ppu->fullSkipDraw = all;
  if(!all) {
    if(f != NULL) {
      f->haveCur = f->havePrev = false;
      // Camera smoothing starts afresh after a while away from the race (not for a frame
      // or two the game skips).
      if(f->camIdle < 30) f->camIdle++;
      else f->haveCam[0] = f->haveCam[1] = f->haveTallCam = false;
    }
    if(m > 0) pillarbox(ppu);
    return;
  }
  f->camIdle = 0;
  if(ppu->interp) keepFrame(ppu, f, flags, m);
  composeFrame(ppu, f, flags, m);
}

// Debugging: each line's layer setup in the last race frame (env TG_PPU_DUMP).
void ppu_fullDump(Ppu* ppu, FILE* out) {
  PpuFullView* f = ppu->full;
  if(f == NULL) return;
  for(int y = 0; y < SCREEN_LINES; y++) {
    const Ppu* p = asPpu(lineState(f, y));
    fprintf(out, "%3d m%d main", y, p->mode);
    for(int l = 0; l < 5; l++) fprintf(out, "%c", p->layer[l].mainScreenEnabled ? '0' + l : '.');
    fprintf(out, " sub");
    for(int l = 0; l < 5; l++) fprintf(out, "%c", p->layer[l].subScreenEnabled ? '0' + l : '.');
    fprintf(out, " win");
    for(int l = 0; l < 6; l++) fprintf(out, "%c", p->layer[l < 5 ? l : 4].mainScreenWindowed && l < 5 ? 'w' : '.');
    fprintf(out, " w1 %3d-%3d w2 %3d-%3d", p->window1left, p->window1right, p->window2left, p->window2right);
    for(int l = 0; l < 6; l++) {
      const WindowLayer* w = &p->windowLayer[l];
      fprintf(out, " %c%c%c%c%d", w->window1enabled ? 'A' : '-', w->window1inversed ? 'i' : '-', w->window2enabled ? 'B' : '-', w->window2inversed ? 'i' : '-', w->maskLogic);
    }
    fprintf(out, " clip%d pm%d", p->clipMode, p->preventMathMode);
    for(int l = 0; l < 3; l++) fprintf(out, " bg%d %03x/%03x map%04x%c%c", l + 1, p->bgLayer[l].hScroll, p->bgLayer[l].vScroll, p->bgLayer[l].tilemapAdr, p->bgLayer[l].tilemapWider ? 'W' : '-', p->bgLayer[l].tilemapHigher ? 'H' : '-');
    fprintf(out, "\n");
  }
}
