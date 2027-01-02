#include "game.h"
#include "apu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coverage.h"
#include "lockstep.h"
#include "snes.h"
#include "port/port.h"

struct TgGame {
  Snes* snes;
  uint8_t rom[TG_ROM_MAX];
  TgCoverage* coverage;
  FILE* trace;
  TgLockstep* lockstep;
  bool tg2;  // Top Gear 2
  bool tg3;  // Top Gear 3000
  bool tallRoad;   // Top Gear 2 / 3000: the tall road setting
  bool camSmooth;  // the camera smoothing setting
};

TgGame* tg_game_create(const TgRom* rom) {
  TgGame* game = calloc(1, sizeof(TgGame));
  if(game == NULL) return NULL;
  game->snes = snes_init();
  snes_setPixelFormat(game->snes, pixelFormatXRGB);
  memcpy(game->rom, rom->data, rom->size);
  tg_rom_size = (uint32_t) rom->size;
  tg_port_select_game(rom->game);
  memset(tg_port_reached, 0, sizeof tg_port_reached);
  game->tg2 = rom->game == TG_GAME_TOPGEAR2;
  game->snes->ppu->hudStay = game->tg2;
  bool tg3 = rom->game == TG_GAME_TOPGEAR3000;
  game->snes->ppu->hudLayer = tg3 ? 2 : 0;  // Top Gear 3000's HUD is on BG3
  game->snes->ppu->winEdge = tg3 ? 1 : 0;   // and it borders the screen with its windows
  game->snes->ppu->objGroundOrder = tg3;    // its objects carry their place in the list
  game->snes->ppu->hudLeft = tg3 ? 100 : 64;
  game->snes->ppu->hudRight = tg3 ? 152 : 160;
  game->tg3 = tg3;
  if(!snes_loadRom(game->snes, rom->data, (int) rom->size)) {
    tg_game_destroy(game);
    return NULL;
  }
  // Top Gear 3000's DSP-4 chip, done in C: no firmware needed (tg_game_set_dsp_firmware
  // swaps in the chip run from a dump).
  if(tg3) snes_useDsp4(game->snes);
  return game;
}

bool tg_game_set_dsp_firmware(TgGame* game, const uint8_t* data, size_t size) {
  return snes_setDspFirmware(game->snes, data, (int) size);
}

void tg_game_destroy(TgGame* game) {
  if(game == NULL) return;
  tg_lockstep_destroy(game->lockstep);
  if(game->snes) snes_free(game->snes);
  free(game);
}

void tg_game_reset(TgGame* game, bool hard) {
  snes_reset(game->snes, hard);
  tg_lockstep_reset(game->lockstep);
}

void tg_game_set_input(TgGame* game, int player, uint16_t buttons) {
  for(int i = 0; i < 12; i++) snes_setButtonState(game->snes, player, i, (buttons >> i) & 1);
}

bool tg_game_set_music_keep(TgGame* game, bool on) {
  if(!game->tg2) on = false;
  snes_setMusicKeep(game->snes, on);
  return on;
}

void tg_game_run_frame(TgGame* game) {
  snes_runFrame(game->snes);
}

void tg_game_get_pixels(TgGame* game, uint8_t* pixels) {
  snes_setPixels(game->snes, pixels);
}

void tg_game_get_samples(TgGame* game, int16_t* samples, int count) {
  snes_setSamples(game->snes, samples, count);
}

static uint8_t peek(TgGame* game, uint32_t adr) {
  int32_t off = tg_lorom_offset(adr);
  if(off >= 0) return game->rom[off];
  uint8_t bank = (uint8_t) (adr >> 16);
  if(bank == 0x7e || bank == 0x7f) return game->snes->ram[adr & 0x1ffff];
  if((bank & 0x40) == 0 && (adr & 0xffff) < 0x2000) return game->snes->ram[adr & 0x1fff];
  return 0;
}

static void traceOpcode(void* ctx, Cpu* cpu) {
  TgGame* game = ctx;
  uint32_t adr = ((uint32_t) cpu->k << 16) | cpu->pc;
  uint8_t bytes[4];
  for(int i = 0; i < 4; i++) bytes[i] = peek(game, (adr & 0xff0000) | ((adr + i) & 0xffff));
  if(game->coverage) tg_coverage_on_opcode(game->coverage, adr, bytes, cpu->mf, cpu->xf, cpu->e, cpu->db, cpu->dp);
  if(game->trace) {
    int len = tg_w65816_length(bytes[0], cpu->mf, cpu->xf);
    fprintf(game->trace, "%06X ", adr);
    for(int i = 0; i < 4; i++) fprintf(game->trace, i < len ? "%02X" : "  ", bytes[i]);
    fprintf(game->trace, " A=%04X X=%04X Y=%04X S=%04X D=%04X DB=%02X %c%c V=%d\n", cpu->a, cpu->x, cpu->y,
      cpu->sp, cpu->dp, cpu->db, cpu->mf ? 'm' : 'M', cpu->xf ? 'x' : 'X', game->snes->vPos);
  }
}

static void traceRead(void* ctx, uint32_t adr, uint8_t val) {
  TgGame* game = ctx;
  if(game->lockstep) tg_lockstep_on_read(game->lockstep, adr, val);
  if(game->lockstep && tg_lockstep_in_c(game->lockstep)) return;
  if(game->coverage) tg_coverage_on_read(game->coverage, adr);
}

static void traceWrite(void* ctx, uint32_t adr, uint8_t val) {
  TgGame* game = ctx;
  if(game->lockstep) tg_lockstep_on_write(game->lockstep, adr, val);
  if(game->trace) fprintf(game->trace, "  W %06X=%02X\n", adr, val);
}

static void hdmaWrite(void* ctx, uint8_t adr, uint8_t val) {
  TgGame* game = ctx;
  tg_lockstep_on_hdma_write(game->lockstep, adr, val);
}

static bool portCall(void* ctx, Cpu* cpu) {
  TgGame* game = ctx;
  return tg_lockstep_on_opcode(game->lockstep, cpu);
}

static void updateHooks(TgGame* game) {
  bool any = game->coverage || game->trace;
  game->snes->cpu->traceHook = any ? traceOpcode : NULL;
  game->snes->cpu->traceCtx = game;
  game->snes->readHook = game->coverage || game->lockstep ? traceRead : NULL;
  game->snes->writeHook = game->trace || game->lockstep ? traceWrite : NULL;
  game->snes->readHookCtx = game;
  game->snes->cpu->callHook = game->lockstep ? portCall : NULL;
  game->snes->hdmaWriteHook = game->lockstep ? hdmaWrite : NULL;
  game->snes->cpu->callCtx = game;
}

void tg_game_set_port_mode(TgGame* game, TgPortMode mode) {
  tg_lockstep_destroy(game->lockstep);
  game->lockstep = mode == TG_PORT_OFF ? NULL : tg_lockstep_create(game->snes, game->rom, mode);
  updateHooks(game);
}

int tg_game_port_report(TgGame* game, FILE* f) {
  return game->lockstep ? tg_lockstep_report(game->lockstep, f) : 0;
}

void tg_game_dump_ppu(TgGame* game, const char* path) {
  FILE* f = fopen(path, "wb");
  if(f == NULL) return;
  Ppu* ppu = game->snes->ppu;
  fwrite(ppu->vram, sizeof(ppu->vram), 1, f);
  fwrite(ppu->cgram, sizeof(ppu->cgram), 1, f);
  fwrite(ppu->oam, sizeof(ppu->oam), 1, f);
  fwrite(ppu->highOam, sizeof(ppu->highOam), 1, f);
  fclose(f);
}

static void updateRedraw(TgGame* game) {
  bool on = tg_port_full_view || tg_port_wide_margin > 0 || tg_port_interp || tg_port_tall_road;
  tg_port_race_frame = 0;
  game->snes->ppu->objGrounds = on ? tg_port_obj_grounds : NULL;
  game->snes->ppu->raceFrame = on ? &tg_port_race_frame : NULL;
  game->snes->ppu->wideMargin = tg_port_wide_margin;
  // Top Gear 2's tunnels say where their edges are on the wider screen (port2/windows.c).
  bool winWide = game->tg2 && tg_port_wide_margin > 0;
  game->snes->ppu->winWide = winWide ? tg_port_win_wide : NULL;
  game->snes->ppu->winKey = winWide ? tg_port_win_key : NULL;
}

void tg_game_set_full_view(TgGame* game, bool on) {
  tg_port_full_view = on;
  updateRedraw(game);
}

void tg_game_set_interp(TgGame* game, bool on) {
  Ppu* ppu = game->snes->ppu;
  if(on && !tg_port_interp) for(int i = 0; i < 0x2000; i++) tg_port_line_depth[i] = PPU_NOT_ENTRY;
  tg_port_interp = on;
  ppu->interp = on;
  ppu->objIdents = on ? tg_port_obj_idents : NULL;
  ppu->objAnchorXs = tg_port_obj_ax;
  ppu->objAnchorYs = tg_port_obj_ay;
  ppu->lineDepths = on && !game->tg2 && !game->tg3 ? tg_port_line_depth : NULL;  // Top Gear 2 and 3000: blended by scroll
  ppu->interpSpans = on && game->tg3;  // Top Gear 3000's pictures last two or three frames
  ppu->lineCams = tg_port_line_cam;
  updateRedraw(game);
}

bool tg_game_interp(TgGame* game, float t) { return ppu_interpCompose(game->snes->ppu, t); }

// Top Gear: the full view's road. Top Gear 2 and 3000 (their 1-player view is already the
// whole screen): the road between the car and the horizon is drawn twice as tall, as if from
// a higher camera; the sky and scenery move up with the horizon, the HUD and car stay.
static void updateFlags(TgGame* game);

// Top Gear 2 and 3000 compose their 1-player race frames again (port2/nmi.c, port3/road.c)
// for the tall road, and for camera smoothing too (with the road at its own height).
static void updateTall(TgGame* game) {
  Ppu* ppu = game->snes->ppu;
  ppu->tallScale = game->tallRoad ? 2.0f : 1.0f;
  bool on = game->tallRoad || game->camSmooth;
  if(on == tg_port_tall_road) return;
  tg_port_tall_road = on;
  // Where each game's road starts on level ground, and the line its car stands on.
  ppu->tallRow = (int16_t) (game->tg3 ? 171 : 164);
  ppu->tallAnchor = (int16_t) (game->tg3 ? 211 : 215);
  updateRedraw(game);
  updateFlags(game);
}

void tg_game_set_tall_road(TgGame* game, bool on) {
  Ppu* ppu = game->snes->ppu;
  if(!game->tg2 && !game->tg3) {
    ppu->roadScale = on ? 2.0f : 0;
    return;
  }
  game->tallRoad = on;
  updateTall(game);
}

// Camera smoothing: hills move the horizon gently (ppu_full.c). In Top Gear it works in the
// full view, in Top Gear 2 and 3000 in 1-player races.
void tg_game_set_camera_smoothing(TgGame* game, bool on) {
  game->snes->ppu->camSmooth = on;
  game->camSmooth = on;
  if(game->tg2 || game->tg3) updateTall(game);
}
void tg_game_set_rival_view(TgGame* game, bool on) { game->snes->ppu->rivalView = on; }
void tg_game_set_hud_layout(TgGame* game, bool mapTop, bool speedBottom) {
  game->snes->ppu->hudMapTop = mapTop;
  game->snes->ppu->hudSpeedBottom = speedBottom;
}

void tg_game_progress(TgGame* game, uint8_t open[3]) {
  for(int i = 0; i < 3; i++) open[i] = (uint8_t) (game->snes->ram[0x1F0A + i * 2] & 7);
}

void tg_game_unlock(TgGame* game, const uint8_t open[3]) {
  for(int i = 0; i < 3; i++) {
    uint8_t* p = &game->snes->ram[0x1F0A + i * 2];
    if(p[1] != 0 || p[0] > 7) continue;  // not set up yet
    if(open[i] > p[0]) p[0] = open[i];
  }
}

static void updateFlags(TgGame* game) {
  game->snes->ppu->objFlags = tg_port_ghost || tg_port_wide_margin > 0 || tg_port_tall_road ? tg_port_obj_flags : NULL;
}

void tg_game_set_ghost(TgGame* game, bool on) {
  tg_port_ghost = on;
  updateFlags(game);
}

void tg_game_set_infinite_fuel(TgGame* game, bool on) {
  (void) game;
  tg_port_infinite_fuel = on;
}

void tg_game_set_analog_steer(TgGame* game, int player, int value) {
  (void) game;
  if(player < 1 || player > 2) return;
  if(value < -TG_ANALOG_FULL) value = -TG_ANALOG_FULL;
  if(value > TG_ANALOG_FULL) value = TG_ANALOG_FULL;
  tg_port_analog_steer[player - 1] = (int16_t) value;
}

void tg_game_set_best_times(TgGame* game, bool on) {
  (void) game;
  tg_port_best_times = on;
}

bool tg_game_best_times_changed(TgGame* game) {
  (void) game;
  bool c = tg_port_best_changed;
  tg_port_best_changed = false;
  return c;
}

// File: text, one "course frames" line per course with a time.
bool tg_game_save_best_times(TgGame* game, const char* path) {
  (void) game;
  FILE* f = fopen(path, "w");
  if(f == NULL) return false;
  fputs("# Top Gear: best race time on each course (course number, then frames at 60 a second)\n", f);
  for(int c = 0; c < TG_BEST_COURSES; c++)
    if(tg_port_best[c] != 0) fprintf(f, "%d %u\n", c, (unsigned) tg_port_best[c]);
  return fclose(f) == 0;
}

bool tg_game_load_best_times(TgGame* game, const char* path) {
  (void) game;
  FILE* f = fopen(path, "r");
  if(f == NULL) return false;
  char line[128];
  while(fgets(line, sizeof(line), f)) {
    int c;
    unsigned t;
    if(line[0] == '#' || sscanf(line, "%d %u", &c, &t) != 2) continue;
    if(c >= 0 && c < TG_BEST_COURSES && t > 0 && t < 0x8000) tg_port_best[c] = (uint16_t) t;
  }
  fclose(f);
  return true;
}

bool tg_game_ghosts_changed(TgGame* game) {
  (void) game;
  bool c = tg_port_ghosts_changed;
  tg_port_ghosts_changed = false;
  return c;
}

// File: "TGGHOST2", then per course with a lap: course byte, lap time word, sample count
// word, samples (5 little-endian words each; "TGGHOST1" files have 4, no section).
bool tg_game_save_ghosts(TgGame* game, const char* path) {
  (void) game;
  FILE* f = fopen(path, "wb");
  if(f == NULL) return false;
  fwrite("TGGHOST2", 1, 8, f);
  for(int c = 0; c < TG_GHOST_COURSES; c++) {
    const TgGhostLap* l = &tg_port_ghosts[c];
    if(l->count == 0) continue;
    uint8_t h[5] = {(uint8_t) c, (uint8_t) l->time, (uint8_t) (l->time >> 8), (uint8_t) l->count, (uint8_t) (l->count >> 8)};
    fwrite(h, 1, 5, f);
    for(int i = 0; i < l->count; i++) {
      const TgGhostSample* s = &l->samples[i];
      uint16_t w[5] = {s->time, s->pos, s->side, s->kind, s->pos_hi};
      for(int k = 0; k < 5; k++) {
        uint8_t b[2] = {(uint8_t) w[k], (uint8_t) (w[k] >> 8)};
        fwrite(b, 1, 2, f);
      }
    }
  }
  return fclose(f) == 0;
}

bool tg_game_load_ghosts(TgGame* game, const char* path) {
  (void) game;
  FILE* f = fopen(path, "rb");
  if(f == NULL) return false;
  char magic[8];
  bool ok = fread(magic, 1, 8, f) == 8 && memcmp(magic, "TGGHOST", 7) == 0 && (magic[7] == '1' || magic[7] == '2');
  int words = ok && magic[7] == '2' ? 5 : 4;
  uint8_t h[5];
  while(ok && fread(h, 1, 5, f) == 5) {
    int c = h[0], count = h[3] | h[4] << 8;
    if(c >= TG_GHOST_COURSES || count > TG_GHOST_SAMPLES) { ok = false; break; }
    TgGhostLap* l = &tg_port_ghosts[c];
    l->time = (uint16_t) (h[1] | h[2] << 8);
    for(int i = 0; i < count && ok; i++) {
      uint8_t b[10] = {0};
      ok = fread(b, 1, (size_t) words * 2, f) == (size_t) words * 2;
      l->samples[i] = (TgGhostSample) {(uint16_t) (b[0] | b[1] << 8), (uint16_t) (b[2] | b[3] << 8),
                                       (uint16_t) (b[4] | b[5] << 8), (uint16_t) (b[6] | b[7] << 8),
                                       (uint16_t) (b[8] | b[9] << 8)};
    }
    l->count = ok ? count : 0;
  }
  fclose(f);
  return ok;
}

void tg_game_set_side_by_side(TgGame* game, bool on) {
  (void) game;
  tg_port_side_by_side = on;
}

void tg_game_set_wide(TgGame* game, int margin) {
  if(margin < 0) margin = 0;
  if(margin > PPU_WIDE_MAX) margin = PPU_WIDE_MAX;
  tg_port_wide_margin = margin;
  updateRedraw(game);
  updateFlags(game);
}

int tg_game_wide_margin(const TgGame* game) {
  (void) game;
  return tg_port_wide_margin;
}

const uint32_t* tg_game_wide_pixels(TgGame* game) {
  return tg_port_wide_margin > 0 ? game->snes->ppu->wideBuffer : NULL;
}

void tg_game_set_coverage(TgGame* game, TgCoverage* cov) {
  game->coverage = cov;
  updateHooks(game);
}

void tg_game_set_trace(TgGame* game, void* file) {
  game->trace = file;
  updateHooks(game);
}

const uint8_t* tg_game_wram(const TgGame* game) {
  return game->snes->ram;
}

const uint8_t* tg_game_aram(const TgGame* game) {
  return game->snes->apu->ram;
}

uint32_t tg_game_frame_count(const TgGame* game) {
  return game->snes->frames;
}

void tg_game_dump_lines(TgGame* game, FILE* out) { ppu_fullDump(game->snes->ppu, out); }
