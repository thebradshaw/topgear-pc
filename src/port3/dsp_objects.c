// Top Gear 3000: sending race objects to the DSP-4 chip (bank $02) and collecting the
// sprite pieces it sends back.
//
// The DSP-4 projects each object (a car, a roadside sign) for the view: the CPU writes the
// object's position and its shape (a list of pieces from the ROM), and the chip answers with
// the screen position and tile of each piece that shows, two words at a time, which are
// collected in the sprite buffer at $1574. The chip's data register is $8000 and its status
// register $C000 in the data bank the callers set ($30-$3F).

#include "../port/port.h"

static uint16_t dp(const TgRegs* r, uint8_t o) { return ram16((uint16_t) (r->d + o)); }
static void dp_set(const TgRegs* r, uint8_t o, uint16_t v) { ram16_set((uint16_t) (r->d + o), v); }

static uint32_t g_dr;  // the chip's data register in the caller's data bank

static void dsp_put(uint16_t v) { tg_bus_write16(g_dr, v); }
static uint16_t dsp_get(void) { return (uint16_t) (tg_bus_read8(g_dr) | tg_bus_read8(g_dr + 1) << 8); }
// The original waits for the chip's request bit (status bit 15) before reading.
static void dsp_wait(void) {
  while(!(tg_bus_read8(g_dr + 0x4001) & 0x80)) {}
}

// Writes a word to the sprite buffer through the data bank (low RAM).
static void buf_set(uint8_t db, uint16_t y, uint16_t v) { tg_bus_write16((uint32_t) db << 16 | (uint16_t) (0x1574 + y), v); }

// Widescreen: the pieces of each object get one value in the PPU's ground table, which
// marks them as an object's rather than the HUD's. The PPU draws higher values in front, so
// they count down the list, which the game sends nearest first: the list's own order.
// High frame rate: they also get the object's identity (tg3_obj_ident, set by the sender:
// 0 for none) and its first piece's place, for the PPU to move them between pictures.
int tg3_obj_order;
uint16_t tg3_obj_ident;
bool tg3_obj_ghost;  // the ghost car's pieces: drawn see-through (scenery_loop.c)
static bool g_flat;  // the object lies flat on the road (Tg3SendObjectFlat): tall road stretches it with the road
bool tg3_obj_lifted;  // the object floats above the next one sent, its shadow (scenery.c)
static uint16_t g_first, g_anchor;
static bool g_anchored;
static void piece_line(uint16_t y, uint16_t pos) {
  (void) y;
  if(!g_anchored) g_anchor = pos, g_anchored = true;
}
static void object_lines(uint16_t end) {
  uint16_t ident = tg3_obj_ident;
  tg3_obj_ident = 0;
  if(end == g_first) return;
  for(uint16_t y = g_first; y != end && y < 0x640; y = (uint16_t) (y + 4)) {
    uint16_t a = (0x1576 + y) & 0x1FFF;
    tg_port_obj_grounds[a] = (int16_t) tg3_obj_order;
    tg_port_obj_idents[a] = ident;
    tg_port_obj_ax[a] = (int16_t) (g_anchor & 0xFF);
    tg_port_obj_ay[a] = (int16_t) (g_anchor >> 8);
    tg_port_obj_flags[a] = (uint8_t) ((tg3_obj_ghost ? 1 : 0) | (g_flat ? 8 : 0) | (tg3_obj_lifted ? 16 : 0));  // PPU_OBJ_GHOST, _FLAT, _LIFTED
  }
  tg3_obj_order--;
}

// One run of the shape list: each entry (three words) is sent, and the pieces the chip
// answers with are collected until it sends 0. A zero entry ends the run. Returns false
// when the buffer filled up (at the limit in $1A): the rest of the answer is read and
// dropped.
static bool send_run(TgRegs* r, uint32_t list, uint16_t* x, uint16_t* y) {
  uint16_t w = tg_read16(list + *x);
  dsp_put(w);
  while(w != 0) {
    dsp_put(tg_read16(list + (uint16_t) (*x + 2)));
    dsp_put(tg_read16(list + (uint16_t) (*x + 4)));
    dsp_wait();
    while(dsp_get() != 0) {
      *y = (uint16_t) (*y + 2);
      uint16_t pos = dsp_get();
      buf_set(r->db, *y, pos);
      piece_line(*y, pos);
      *y = (uint16_t) (*y + 2);
      buf_set(r->db, *y, dsp_get());
      if(*y == dp(r, 0x1A)) return false;
      dsp_wait();
    }
    r->v = *x < 0x8000 && (uint16_t) (*x + 6) >= 0x8000;  // TXA; CLC; ADC #6
    *x = (uint16_t) (*x + 6);
    w = tg_read16(list + *x);
    dsp_put(w);
  }
  return true;
}

// Drains what the chip still has to say after the buffer filled.
static void drain(void) {
  for(;;) {
    dsp_wait();
    if(dsp_get() == 0) return;
    dsp_get();
    dsp_get();
  }
}

// The two runs of a shape (the near pieces, then the far ones), from the list at
// list + X; the pieces go after Y ($84) in the buffer. Carry set: the buffer is full.
static void send_shape(TgRegs* r, uint32_t list) {
  g_dr = (uint32_t) r->db << 16 | 0x8000;
  uint16_t x = r->x, y = dp(r, 0x84);
  g_first = y;
  g_anchored = false;
  if(!send_run(r, list, &x, &y)) {
    drain();
    dsp_put(0);
    dsp_put(0);
    r->c = true;
  } else {
    x = (uint16_t) (x + 2);
    if(!send_run(r, list, &x, &y)) {
      drain();
      dsp_put(0);
      r->c = true;
    } else {
      r->c = false;
    }
  }
  dp_set(r, 0x84, y);
  if(tg_port_wide_margin || tg_port_interp || tg_port_ghost || tg_port_tall_road) object_lines(y);
  else tg3_obj_ident = 0;
  r->x = x;
  r->y = y;
  r->a = 0;
  r->n = false;
  r->z = true;
}

// $02:DDBF: a shape from the list in bank $7F (X: its offset there).
void Tg3SendShapeRam(TgRegs* r) { send_shape(r, 0x7F0000); }

// $02:DEA8: the same for a shape from the ROM (bank $86).
void Tg3SendShapeRom(TgRegs* r) { send_shape(r, 0x860000); }

// An object: four words from its slot ($14) in the tables at $7E:35EC-39EC, the view
// offsets ($20, $22), its flags, then its shape (frame $24's entry, through the object's
// model table).
static void send_object(TgRegs* r, uint32_t t0, uint32_t t1, uint32_t t2, uint32_t t3, uint16_t flags) {
  uint16_t x = dp(r, 0x14);
  g_dr = (uint32_t) r->db << 16 | 0x8000;
  dsp_put(tg_read16(t0 + x));
  dsp_put(tg_read16(t1 + x));
  dsp_put(tg_read16(t2 + x));
  dsp_put(tg_read16(t3 + x));
  dsp_put(dp(r, 0x20));
  dsp_put(dp(r, 0x22));
  dsp_put(flags);
  uint16_t frame = dp(r, 0x24);
  uint16_t base = tg_read16(0x7E6591 + tg_read16(0x860000 + frame));
  tg_push16(base);
  uint16_t model = tg_read16(0x848000 + tg_read16(0x7E39EC + x));
  uint16_t i = (uint16_t) (model + frame);
  base = tg_pull16();
  r->c = false;
  r->x = adc16(r, base, tg_read16(0x860002 + i));
  // A piece of scenery: its record in the track's list and its side offset.
  tg3_obj_ident = (uint16_t) (0x8000 | ((dp(r, 0x1C) * 31u + dp(r, 0x20)) & 0x7FFF));
  send_shape(r, 0x7F0000);
}

// $02:D934: an object standing on the road.
void Tg3SendObject(TgRegs* r) {
  send_object(r, 0x7E386C, 0x7E38EC, 0x7E35EC, 0x7E37EC, dp(r, 0x26) | dp(r, 0x3A));
}

// $02:D988: the same object flat on the road (flag $1000), placed by the road's own height.
void Tg3SendObjectFlat(TgRegs* r) {
  g_flat = true;
  send_object(r, 0x7E386C, 0x7E38EC, 0x7E366C, 0x7E386C, dp(r, 0x26) | 0x1000);
  g_flat = false;
}
