// Runs the game without a window, for tests and investigation.
//
//   tg_headless --rom <file> [--frames N] [--input script.txt]
//               [--screenshot out.ppm] [--shots-every N --shots-dir DIR [--shots-from F]]
//               [--expect-wram HEX] [--expect-frame HEX] [--coverage FILE] [--dump-wram FILE]
//               [--trace-frame N [--trace-count K] --trace-out FILE] [--port off|verify|native]
//               [--frame-hashes FILE] [--race-frames N] [--ghosts FILE] [--best-times FILE] [--interp-steps K]
//
// Prints the SHA-256 of work RAM and of the final frame so runs can be compared.
// With --expect-*, exits non-zero when a hash differs (used by the regression tests).
// With --coverage, adds this run's code/data coverage to FILE (created if missing).
// With --port verify, every call to a translated routine is checked against the original
// (see src/lockstep.h); any mismatch makes the run fail.
// With --frame-hashes, writes a 64-bit hash of every frame's picture, one line per frame,
// for comparing runs whose timing differs (tools/shift_compare.py).
// --race-frames sets the video frames per race update when the race loop runs in C
// (native mode); the default is 3, the original's pace without its slowdown.
// --interp-steps turns on high frame rate and, with --shots-every, also writes each shot's
// in-between pictures from the frame before (frameNNNNNN_k.ppm, k of K of the way).
// --auto-save turns on Top Gear 2's auto-save and prints the password it keeps; --password2
// gives it a kept password to start with.
// --ghosts loads ghost-car races from FILE and saves them back if a better race is driven.
// --best-times turns on the course preview's own best times, loaded from FILE and saved back
// when a better race is driven.

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coverage.h"
#include "game.h"
#include "port/port.h"
#include "input_script.h"
#include "rom.h"
#include "sha256.h"

static TgGame* g_game;

static void writePpm(const char* path, const uint8_t* xrgb) {
  // Writes the visible 256x224 picture (every other pixel of the 512x448 area), or the
  // wide picture in widescreen.
  const uint32_t* wide = tg_game_wide_pixels(g_game);
  int w = 256 + 2 * tg_game_wide_margin(g_game);
  FILE* f = fopen(path, "wb");
  if(f == NULL) {
    fprintf(stderr, "cannot write %s\n", path);
    return;
  }
  if(wide) {
    fprintf(f, "P6\n%d 224\n255\n", w);
    for(int i = 0; i < w * 224; i++) {
      uint8_t rgb[3] = {(uint8_t) (wide[i] >> 16), (uint8_t) (wide[i] >> 8), (uint8_t) wide[i]};
      fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    return;
  }
  fprintf(f, "P6\n256 224\n255\n");
  for(int y = 0; y < 224; y++) {
    for(int x = 0; x < 256; x++) {
      const uint8_t* p = xrgb + ((16 + y * 2) * TG_FB_WIDTH + x * 2) * 4;
      uint8_t rgb[3] = {p[2], p[1], p[0]};
      fwrite(rgb, 1, 3, f);
    }
  }
  fclose(f);
}

// Prints the hash; returns false if expected is set and differs.
static bool checkHash(const char* label, const uint8_t* data, size_t len, const char* expected) {
  uint8_t d[32];
  char hex[65];
  tg_sha256(data, len, d);
  for(int i = 0; i < 32; i++) sprintf(hex + i * 2, "%02x", d[i]);
  bool ok = expected == NULL || strcmp(hex, expected) == 0;
  printf("%s %s%s\n", label, hex, ok ? "" : "  MISMATCH");
  if(!ok) printf("%s expected %s\n", label, expected);
  return ok;
}

int main(int argc, char** argv) {
  const char* romPath = NULL;
  const char* dspPath = NULL;  // DSP-4 firmware, for Top Gear 3000
  const char* inputPath = NULL;
  const char* screenshot = NULL;
  const char* shotsDir = NULL;
  const char* expectWram = NULL;
  const char* expectFrame = NULL;
  const char* coveragePath = NULL;
  const char* dumpWram = NULL;
  long watchWord = -1;  // print this WRAM word once a second
  const char* frameHashes = NULL;
  const char* ghostsPath = NULL;
  const char* bestPath = NULL;
  int interpSteps = 0;
  const char* traceOut = NULL;
  long traceFrame = -1;
  long traceCount = 1;
  FILE* trace = NULL;
  long frames = 600;
  long shotsEvery = 0;
  long shotsFrom = 0;
  const char* dumpPpu = NULL;
  TgPortMode portMode = TG_PORT_OFF;
  long nativeFrom = -1;  // switch to the C code from this frame (to look at enhancements in a recording made with the original)
  for(int i = 1; i < argc; i++) {
    const char* next = i + 1 < argc ? argv[i + 1] : NULL;
    if(strcmp(argv[i], "--rom") == 0 && next) romPath = argv[++i];
    else if(strcmp(argv[i], "--frames") == 0 && next) frames = strtol(argv[++i], NULL, 10);
    else if(strcmp(argv[i], "--input") == 0 && next) inputPath = argv[++i];
    else if(strcmp(argv[i], "--screenshot") == 0 && next) screenshot = argv[++i];
    else if(strcmp(argv[i], "--shots-every") == 0 && next) shotsEvery = strtol(argv[++i], NULL, 10);
    else if(strcmp(argv[i], "--shots-dir") == 0 && next) shotsDir = argv[++i];
    else if(strcmp(argv[i], "--dump-ppu") == 0 && next) dumpPpu = argv[++i];
    else if(strcmp(argv[i], "--shots-from") == 0 && next) shotsFrom = strtol(argv[++i], NULL, 10);
    else if(strcmp(argv[i], "--expect-wram") == 0 && next) expectWram = argv[++i];
    else if(strcmp(argv[i], "--expect-frame") == 0 && next) expectFrame = argv[++i];
    else if(strcmp(argv[i], "--coverage") == 0 && next) coveragePath = argv[++i];
    else if(strcmp(argv[i], "--dump-wram") == 0 && next) dumpWram = argv[++i];
    else if(strcmp(argv[i], "--watch-word") == 0 && next) watchWord = strtol(argv[++i], NULL, 16);
    else if(strcmp(argv[i], "--frame-hashes") == 0 && next) frameHashes = argv[++i];
    else if(strcmp(argv[i], "--ghosts") == 0 && next) ghostsPath = argv[++i];
    else if(strcmp(argv[i], "--best-times") == 0 && next) bestPath = argv[++i];
    else if(strcmp(argv[i], "--auto-save") == 0) tg2_autosave = true;
    else if(strcmp(argv[i], "--password2") == 0 && next) {  // the kept password, as 44 hex digits
      const char* hex = argv[++i];
      for(int k = 0; k < TG2_PASSWORD_LETTERS && hex[k * 2] && hex[k * 2 + 1]; k++) {
        char two[3] = {hex[k * 2], hex[k * 2 + 1], 0};
        tg2_saved_password[k] = (uint8_t) strtol(two, NULL, 16);
      }
    }
    else if(strcmp(argv[i], "--interp-steps") == 0 && next) interpSteps = (int) strtol(argv[++i], NULL, 10);
    else if(strcmp(argv[i], "--dsp") == 0 && next) dspPath = argv[++i];
    else if(strcmp(argv[i], "--race-frames") == 0 && next) tg_port_race_frames = (int) strtol(argv[++i], NULL, 10);
    else if(strcmp(argv[i], "--trace-frame") == 0 && next) traceFrame = strtol(argv[++i], NULL, 10);
    else if(strcmp(argv[i], "--trace-out") == 0 && next) traceOut = argv[++i];
    else if(strcmp(argv[i], "--trace-count") == 0 && next) traceCount = strtol(argv[++i], NULL, 10);
    else if(strcmp(argv[i], "--port") == 0 && next && strcmp(next, "off") == 0) { portMode = TG_PORT_OFF; i++; }
    else if(strcmp(argv[i], "--port") == 0 && next && strcmp(next, "verify") == 0) { portMode = TG_PORT_VERIFY; i++; }
    else if(strcmp(argv[i], "--port") == 0 && next && strcmp(next, "native") == 0) { portMode = TG_PORT_NATIVE; i++; }
    else if(strcmp(argv[i], "--native-from") == 0 && next) { nativeFrom = atol(next); i++; }
    else {
      fprintf(stderr, "usage: %s --rom <file> [--frames N] [--input script] [--screenshot out.ppm] [--shots-every N --shots-dir DIR [--shots-from F]] [--expect-wram HEX] [--expect-frame HEX] [--coverage FILE] [--dump-wram FILE] [--watch-word HEX] [--trace-frame N [--trace-count K] --trace-out FILE] [--port off|verify|native] [--native-from F] [--frame-hashes FILE] [--race-frames N] [--ghosts FILE] [--best-times FILE] [--interp-steps K]\n", argv[0]);
      return 2;
    }
  }
  if(romPath == NULL) {
    fprintf(stderr, "--rom is required\n");
    return 2;
  }

  TgRom rom;
  TgRomStatus status = tg_rom_load_any(romPath, &rom);
  if(status != TG_ROM_OK) {
    fprintf(stderr, "%s: %s\n", romPath, tg_rom_status_message(status));
    return 1;
  }
  TgInputScript script = {0};
  if(inputPath) {
    char error[256];
    if(!tg_input_script_load(inputPath, &script, error, sizeof(error))) {
      fprintf(stderr, "%s\n", error);
      return 1;
    }
  }

  TgGame* game = tg_game_create(&rom);

  g_game = game;
  if(dspPath != NULL) {
    static uint8_t fw[8192];
    FILE* f = fopen(dspPath, "rb");
    size_t n = f ? fread(fw, 1, sizeof(fw), f) : 0;
    if(f) fclose(f);
    if(game == NULL || !tg_game_set_dsp_firmware(game, fw, n)) {
      fprintf(stderr, "%s: not a DSP firmware file (8192 bytes)\n", dspPath);
      return 1;
    }
  }
  if(ghostsPath != NULL) tg_game_load_ghosts(game, ghostsPath);
  if(bestPath != NULL) {
    tg_game_load_best_times(game, bestPath);
    tg_game_set_best_times(game, true);
  }
  if(interpSteps > 0) tg_game_set_interp(game, true);
  if(game == NULL) {
    fprintf(stderr, "failed to start game\n");
    return 1;
  }
  TgCoverage* coverage = NULL;
  if(coveragePath) {
    coverage = malloc(sizeof(TgCoverage));
    tg_coverage_load(coverage, coveragePath);
    tg_game_set_coverage(game, coverage);
  }
  tg_game_set_port_mode(game, portMode);
  if(getenv("TG_MUSIC_KEEP")) tg_game_set_music_keep(game, true);  // the music-under-effects option
  FILE* wav = getenv("TG_AUDIO") ? fopen(getenv("TG_AUDIO"), "wb") : NULL;  // raw 16-bit stereo, 534 samples a frame
  int raceFrames = tg_port_race_frames;
  uint8_t* pixels = calloc(TG_FB_WIDTH * TG_FB_HEIGHT, 4);
  FILE* hashes = frameHashes ? fopen(frameHashes, "w") : NULL;
  for(long frame = 0; frame < frames; frame++) {
    tg_input_script_advance(&script, (uint32_t) frame);
    if(frame == nativeFrom) tg_game_set_port_mode(game, TG_PORT_NATIVE);
    if(script.resetPending) {
      tg_game_reset(game, false);
      script.resetPending = false;
    }
    for(int i = 0; i < script.pokeCount; i++) ((uint8_t*) tg_game_wram(game))[script.pokeAdr[i]] = script.pokeVal[i];
    script.pokeCount = 0;
    if(script.unlockPending) {
      uint8_t open[3] = {script.unlock & 15, (script.unlock >> 4) & 15, (script.unlock >> 8) & 15};
      tg_game_unlock(game, open);
      script.unlockPending = false;
    }
    tg_port_race_frames = script.smooth ? 1 : raceFrames;
    if(script.fullview != tg_port_full_view) tg_game_set_full_view(game, script.fullview);
    tg_game_set_tall_road(game, script.tallRoad);
    tg_game_set_rival_view(game, script.rivalView);
    tg_game_set_camera_smoothing(game, script.camSmooth);
    tg_game_set_hud_layout(game, script.mapTop, script.speedBottom);
    if(script.wide != tg_port_wide_margin) tg_game_set_wide(game, script.wide);
    if(script.sideBySide != tg_port_side_by_side) tg_game_set_side_by_side(game, script.sideBySide);
    if(script.ghost != tg_port_ghost) tg_game_set_ghost(game, script.ghost);
    tg_game_set_infinite_fuel(game, script.infiniteFuel);
    tg_game_set_analog_steer(game, 1, script.steer[1]);
    tg_game_set_analog_steer(game, 2, script.steer[2]);
    {
      // TG_AUTOSTEER=F (Top Gear 2, for measuring handling): from frame F, player 1 steers
      // to keep the car near the middle of the road (bang-bang with a dead band, looking at
      // the lateral position $0206:$0204 and its change).
      static int32_t lastLat;
      static uint16_t held;
      uint16_t pad = script.state[1];
      long every = getenv("TG_AUTOSTEER_HOLD") ? atol(getenv("TG_AUTOSTEER_HOLD")) : 1;
      if(getenv("TG_AUTOSTEER") && frame >= atol(getenv("TG_AUTOSTEER")) && frame % every) {
        pad = (uint16_t) ((pad & ~(TG_BTN_LEFT | TG_BTN_RIGHT)) | held);
      } else if(getenv("TG_AUTOSTEER") && frame >= atol(getenv("TG_AUTOSTEER"))) {
        const uint8_t* w = tg_game_wram(game);
        int32_t lat = (int32_t) ((uint32_t) (w[0x0206] | w[0x0207] << 8) << 16 | (w[0x0204] | w[0x0205] << 8));
        int32_t vel = (lat - lastLat) / (int32_t) every;
        lastLat = lat;
        int32_t aim = lat / 64 + vel / 2;  // in units of 1/1024 of the half road
        double band = getenv("TG_AUTOSTEER_BAND") ? atof(getenv("TG_AUTOSTEER_BAND")) : 0.1;
        pad &= (uint16_t) ~(TG_BTN_LEFT | TG_BTN_RIGHT);
        if(aim > (int32_t) (band * 1024)) pad |= getenv("TG_AUTOSTEER_FLIP") ? TG_BTN_RIGHT : TG_BTN_LEFT;
        else if(aim < -(int32_t) (band * 1024)) pad |= getenv("TG_AUTOSTEER_FLIP") ? TG_BTN_LEFT : TG_BTN_RIGHT;
        held = pad & (TG_BTN_LEFT | TG_BTN_RIGHT);
      }
      tg_game_set_input(game, 1, pad);
    }
    tg_game_set_input(game, 2, script.state[2]);
    if(frame == traceFrame && traceOut) {
      trace = fopen(traceOut, "w");
      tg_game_set_trace(game, trace);
    }
    if(trace) fprintf(trace, "# frame %ld\n", frame);
    if(getenv("TG_POKE")) {
      // TG_POKE=frame:addr:word,...: write WRAM words before those frames (for tests).
      for(const char* c = getenv("TG_POKE"); *c;) {
        char* end;
        long f = strtol(c, &end, 10), a = 0, v = 0;
        if(*end == ':') a = strtol(end + 1, &end, 16);
        if(*end == ':') v = strtol(end + 1, &end, 16);
        if(f == frame) {
          uint8_t* w = (uint8_t*) tg_game_wram(game);
          w[a & 0x1FFFF] = (uint8_t) v;
          w[(a + 1) & 0x1FFFF] = (uint8_t) (v >> 8);
        }
        if(*end != ',') break;
        c = end + 1;
      }
    }
    {
      // TG_DSP_FRAME=N: every byte to and from the DSP-4 in frame N, on stderr.
      extern int necdsp_trace;
      const char* t = getenv("TG_DSP_FRAME");
      if(t) necdsp_trace = frame == atol(t);
    }
    tg_game_run_frame(game);
    if(wav) { int16_t a[534 * 2]; tg_game_get_samples(game, a, 534); fwrite(a, 2, 534 * 2, wav); }
    if(watchWord >= 0 && (getenv("TG_WATCH_ALL") || frame % 60 == 0)) {
      const uint8_t* w = tg_game_wram(game);
      printf("frame %ld word %04lX = %04X\n", frame, watchWord, w[watchWord & 0x1FFFF] | w[(watchWord + 1) & 0x1FFFF] << 8);
    }
    if(getenv("TG_WATCH") && frame % (getenv("TG_WATCH_EVERY") ? atol(getenv("TG_WATCH_EVERY")) : 60) == 0) {  // TG_WATCH=1ECE,FAD3: these WRAM words once a second (TG_WATCH_EVERY=n: every n frames)
      const uint8_t* w = tg_game_wram(game);
      printf("frame %ld", frame);
      for(const char* c = getenv("TG_WATCH"); *c;) {
        char* end;
        long a = strtol(c, &end, 16);
        if(end == c) break;
        printf(" %04lX=%04X", a, w[a & 0x1FFFF] | w[(a + 1) & 0x1FFFF] << 8);
        c = *end ? end + 1 : end;
      }
      printf("\n");
    }
    if(trace && frame == traceFrame + traceCount - 1) {
      tg_game_set_trace(game, NULL);
      fclose(trace);
      trace = NULL;
    }
    if(hashes) {
      tg_game_get_pixels(game, pixels);
      uint64_t h = 0xcbf29ce484222325ull;  // FNV-1a
      for(size_t j = 0; j < (size_t) TG_FB_WIDTH * TG_FB_HEIGHT * 4; j++) h = (h ^ pixels[j]) * 0x100000001b3ull;
      fprintf(hashes, "%016llx\n", (unsigned long long) h);
    }
    if(shotsEvery > 0 && shotsDir && frame + 1 >= shotsFrom && (frame + 1) % shotsEvery == 0) {
      char path[1024];
      snprintf(path, sizeof(path), "%s/frame%06ld.ppm", shotsDir, frame + 1);
      tg_game_get_pixels(game, pixels);
      writePpm(path, pixels);
      for(int k = 1; k < interpSteps; k++) {
        if(!tg_game_interp(game, (float) k / interpSteps)) break;
        snprintf(path, sizeof(path), "%s/frame%06ld_%d.ppm", shotsDir, frame + 1, k);
        tg_game_get_pixels(game, pixels);
        writePpm(path, pixels);
      }
    }
  }
  if(hashes) fclose(hashes);
  if(wav) fclose(wav);
  tg_game_get_pixels(game, pixels);
  if(screenshot) writePpm(screenshot, pixels);
  if(getenv("TG_PPU_DUMP")) tg_game_dump_lines(game, stdout);
  if(dumpPpu) tg_game_dump_ppu(game, dumpPpu);
  if(getenv("TG_ARAM_DUMP")) {  // the sound chip's RAM at the end
    FILE* f = fopen(getenv("TG_ARAM_DUMP"), "wb");
    if(f) { fwrite(tg_game_aram(game), 1, 0x10000, f); fclose(f); }
  }
  if(dumpWram) {
    FILE* f = fopen(dumpWram, "wb");
    if(f == NULL || fwrite(tg_game_wram(game), 1, 0x20000, f) != 0x20000) fprintf(stderr, "cannot write %s\n", dumpWram);
    if(f) fclose(f);
  }

  printf("frames %ld\n", frames);
  bool ok = checkHash("wram", tg_game_wram(game), 0x20000, expectWram);
  ok &= checkHash("frame", pixels, (size_t) TG_FB_WIDTH * TG_FB_HEIGHT * 4, expectFrame);
  if(portMode != TG_PORT_OFF && tg_game_port_report(game, stdout) > 0) ok = false;

  if(coverage) {
    if(!tg_coverage_save(coverage, coveragePath)) {
      fprintf(stderr, "cannot write %s\n", coveragePath);
      ok = false;
    }
    free(coverage);
  }
  free(pixels);
  if(ghostsPath != NULL && tg_game_ghosts_changed(game)) tg_game_save_ghosts(game, ghostsPath);
  if(bestPath != NULL && tg_game_best_times_changed(game)) tg_game_save_best_times(game, bestPath);
  if(tg2_password_changed) {  // --auto-save: the Top Gear 2 password it kept
    printf("auto-save password:");
    for(int i = 0; i < TG2_PASSWORD_LETTERS; i++) printf(" %02x", tg2_saved_password[i]);
    printf("\n");
  }
  tg_game_destroy(game);
  tg_input_script_free(&script);
  tg_rom_free(&rom);
  return ok ? 0 : 1;
}
