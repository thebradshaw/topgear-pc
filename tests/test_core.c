// Core tests. Without arguments they need no ROM; with --rom they boot the game.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coverage.h"
#include "game.h"
#include "input_script.h"
#include "rom.h"
#include "sha256.h"
#include "wheel.h"
#include "port/port.h"

static int failures = 0;

#define CHECK(cond) do { \
  if(!(cond)) { fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while(0)

static void hex(const uint8_t* d, char* out) {
  for(int i = 0; i < 32; i++) sprintf(out + i * 2, "%02x", d[i]);
}

static void testSha256(void) {
  uint8_t d[32];
  char h[65];
  tg_sha256((const uint8_t*) "", 0, d);
  hex(d, h);
  CHECK(strcmp(h, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0);
  tg_sha256((const uint8_t*) "abc", 3, d);
  hex(d, h);
  CHECK(strcmp(h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);
  const char* s = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
  tg_sha256((const uint8_t*) s, strlen(s), d);
  hex(d, h);
  CHECK(strcmp(h, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1") == 0);
}

static void testButtons(void) {
  uint16_t b;
  CHECK(tg_parse_buttons("-", &b) && b == 0);
  CHECK(tg_parse_buttons("start", &b) && b == TG_BTN_START);
  CHECK(tg_parse_buttons("B+RIGHT+R", &b) && b == (TG_BTN_B | TG_BTN_RIGHT | TG_BTN_R));
  CHECK(!tg_parse_buttons("TURBO", &b));
  char text[96];
  tg_format_buttons(TG_BTN_B | TG_BTN_RIGHT, text, sizeof(text));
  CHECK(strcmp(text, "B+RIGHT") == 0);
  tg_format_buttons(0, text, sizeof(text));
  CHECK(strcmp(text, "-") == 0);
}

static void testLengths(void) {
  CHECK(tg_w65816_length(0xa9, true, true) == 2);   // LDA #imm8
  CHECK(tg_w65816_length(0xa9, false, true) == 3);  // LDA #imm16
  CHECK(tg_w65816_length(0xa2, true, false) == 3);  // LDX #imm16
  CHECK(tg_w65816_length(0x22, true, true) == 4);   // JSL long
  CHECK(tg_w65816_length(0x0b, true, true) == 1);   // PHD
  CHECK(tg_w65816_length(0xc2, false, false) == 2); // REP
  CHECK(tg_lorom_offset(0x008000) == 0);
  CHECK(tg_lorom_offset(0x80ffff) == 0x7fff);
  CHECK(tg_lorom_offset(0x0f8000) == 0x78000);
  CHECK(tg_lorom_offset(0x7e8000) == -1);
  CHECK(tg_lorom_offset(0x001000) == -1);
}

static void testBoot(const char* romPath) {
  TgRom rom;
  TgRomStatus status = tg_rom_load(romPath, &rom);
  CHECK(status == TG_ROM_OK);
  if(status != TG_ROM_OK) return;
  TgGame* game = tg_game_create(&rom);
  CHECK(game != NULL);
  if(game == NULL) return;
  for(int i = 0; i < 300; i++) tg_game_run_frame(game);
  CHECK(tg_game_frame_count(game) >= 300);
  uint8_t* pixels = calloc(TG_FB_WIDTH * TG_FB_HEIGHT, 4);
  tg_game_get_pixels(game, pixels);
  int lit = 0;
  for(int i = 0; i < TG_FB_WIDTH * TG_FB_HEIGHT; i++) lit += (pixels[i * 4] | pixels[i * 4 + 1] | pixels[i * 4 + 2]) != 0;
  CHECK(lit > 1000);  // something is on screen after 5 seconds
  free(pixels);
  tg_game_destroy(game);
  tg_rom_free(&rom);
}


// Racing wheel: the game's buttons from RAM, steering shares, pedals and wheel.txt.
static void testWheel(void) {
  CHECK(tg_wheel_from_joypad(0x0040) == TG_BTN_X);
  CHECK(tg_wheel_from_joypad(0x4000) == TG_BTN_Y);
  CHECK(tg_wheel_from_joypad(0xC000) == TG_BTN_B);
  CHECK(tg_wheel_from_joypad(0x0010) == TG_BTN_R);
  CHECK(tg_wheel_from_joypad(0x1000) == 0);  // START never
  CHECK(tg_wheel_from_joypad(0x0200) == 0);  // nor the D-pad
  CHECK(tg_wheel_from_joypad(0x0041) == 0);  // nor junk

  static uint8_t wram[0x20000];
  wram[0x1F76] = 0x40;  // Top Gear: accelerate X, brake Y, nitro A, automatic gears
  wram[0x1F79] = 0x40;
  wram[0x1F7E] = 0x80;
  TgWheelGameButtons g;
  tg_wheel_game_buttons(TG_GAME_TOPGEAR, wram, &g);
  CHECK(g.gas == TG_BTN_X && g.brake == TG_BTN_Y && g.nitro == TG_BTN_A && g.shift_up == 0 && g.shift_down == 0);

  TgWheelConfig c;
  tg_wheel_default_config(&c);
  TgWheelState s;
  tg_wheel_reset(&s);
  TgWheelInput in;
  memset(&in, 0, sizeof in);
  in.axes = 4;
  in.axis[1] = in.axis[2] = 32767;  // pedals up (G29: they rest at the top)
  // Straight ahead: no steering, no pedals.
  CHECK(tg_wheel_frame(&c, &s, &in, &g, NULL) == 0);
  // Gas floored, brake half way (35% presses it).
  in.axis[1] = -32768;
  in.axis[2] = 0;
  CHECK(tg_wheel_frame(&c, &s, &in, &g, NULL) == (TG_BTN_X | TG_BTN_Y));
  in.axis[1] = in.axis[2] = 32767;
  // Full lock right: RIGHT every frame.
  in.axis[0] = 32767;
  for(int i = 0; i < 9; i++) CHECK(tg_wheel_frame(&c, &s, &in, &g, NULL) == TG_BTN_RIGHT);
  // Half lock left: LEFT about half the frames, in whole 3-frame slots.
  in.axis[0] = (int16_t) (-32768 * (0.02 + 0.23 * 0.5));
  int on = 0, frames = 300;
  for(int i = 0; i < frames; i++) {
    uint16_t b = tg_wheel_frame(&c, &s, &in, &g, NULL);
    CHECK((b & TG_BTN_RIGHT) == 0);
    if(b & TG_BTN_LEFT) on++;
  }
  CHECK(on > frames * 4 / 10 && on < frames * 6 / 10);
  // Every 3-frame slot is all on or all off, so a race update every third frame samples fairly.
  tg_wheel_reset(&s);
  in.axis[0] = (int16_t) (32767 * (0.02 + 0.23 * 0.3));
  int sampled = 0;
  for(int i = 0; i < 300; i++) {
    uint16_t b = tg_wheel_frame(&c, &s, &in, &g, NULL);
    if(i % 3 == 1 && (b & TG_BTN_RIGHT)) sampled++;
  }
  CHECK(sampled > 100 * 2 / 10 && sampled < 100 * 4 / 10);
  // Inside the dead zone: nothing.
  in.axis[0] = 300;
  CHECK(tg_wheel_frame(&c, &s, &in, &g, NULL) == 0);
  in.axis[0] = 0;
  // Paddles press the game's shift buttons (none with automatic gears), R2 nitro, PS the menu.
  in.button[6] = true;
  in.button[24] = true;
  bool menu = false;
  CHECK(tg_wheel_frame(&c, &s, &in, &g, &menu) == TG_BTN_A && menu);
  CHECK(tg_wheel_frame(&c, &s, &in, &g, &menu) == TG_BTN_A && !menu);  // once per press
  in.button[6] = in.button[24] = false;
  in.hat = 4;
  CHECK(tg_wheel_frame(&c, &s, &in, &g, NULL) == TG_BTN_DOWN);
  in.hat = 0;

  // Analog steering: the direction held every frame from just past the dead zone, the angle out.
  c.analog = true;
  tg_wheel_reset(&s);
  in.axis[0] = (int16_t) (-32768 * (0.02 + 0.23 * 0.5));
  for(int i = 0; i < 6; i++) CHECK(tg_wheel_frame(&c, &s, &in, &g, NULL) == TG_BTN_LEFT);
  CHECK(s.analog < -1900 && s.analog > -2200);
  in.axis[0] = 32767;
  CHECK(tg_wheel_frame(&c, &s, &in, &g, NULL) == TG_BTN_RIGHT && s.analog == 4096);
  in.axis[0] = 300;
  CHECK(tg_wheel_frame(&c, &s, &in, &g, NULL) == 0 && s.analog == 0);
  in.axis[0] = 0;
  c.analog = false;

  // Combined pedals: one axis resting in the middle, gas one way and brake the other.
  CHECK(tg_wheel_parse_config(&c, "gas_axis 1 -\nbrake_axis 1 +\n") == 2);
  tg_wheel_reset(&s);
  in.axis[1] = 5;
  CHECK(tg_wheel_frame(&c, &s, &in, &g, NULL) == 0);
  in.axis[1] = -30000;
  CHECK(tg_wheel_frame(&c, &s, &in, &g, NULL) == TG_BTN_X);
  in.axis[1] = 30000;
  CHECK(tg_wheel_frame(&c, &s, &in, &g, NULL) == TG_BTN_Y);

  // wheel.txt round trip.
  c.steer_dir = -1;
  c.spring = 0;
  c.button_snes[11] = TG_BTN_L;
  char text[4096];
  int n = tg_wheel_write_config(&c, text, sizeof text);
  CHECK(n > 0 && n < (int) sizeof text);
  TgWheelConfig back;
  tg_wheel_default_config(&back);
  CHECK(tg_wheel_parse_config(&back, text) > 10);
  CHECK(memcmp(&back, &c, sizeof c) == 0);
}

// Analog steering's cap: the stick's share of full lock, eased off at the original's rate.
static void testAnalogLimit(void) {
  tg_port_analog_steer[0] = 0;
  CHECK(tg_port_analog_limit(0, 0x4CFF, 0x4000, 0x5200) == 0x4CFF);  // no stick: untouched
  tg_port_analog_steer[0] = 2048;                                      // half right
  CHECK(tg_port_analog_limit(0, 0x1C00, 0x0E00, 0x5200) == 0x1C00);  // under the cap
  CHECK(tg_port_analog_limit(0, 0x3000, 0x0E00, 0x5200) == 0x2900);  // stops at the cap
  CHECK(tg_port_analog_limit(0, 0x4D00, 0x4800, 0x5200) == 0x4800);  // eases back like letting go
  CHECK(tg_port_analog_limit(0, -0x3000, -0x2000, 0x5200) == -0x3000);  // turning over: untouched
  tg_port_analog_steer[0] = -1024;                                     // a quarter left
  CHECK(tg_port_analog_limit(0, -0x3000, -0x0800, 0x5200) == -0x1480);
  tg_port_analog_steer[0] = 4096;                                      // full lock: the button
  CHECK(tg_port_analog_limit(0, 0x4CFF, 0, 0x5200) == 0x4CFF);
  tg_port_analog_steer[0] = 2048;
  CHECK(tg_port_analog_scale(0, 0x100) == 0x80);
  tg_port_analog_steer[0] = 0;
  CHECK(tg_port_analog_scale(0, 0x100) == 0x100);
}

int main(int argc, char** argv) {
  testSha256();
  testButtons();
  testWheel();
  testAnalogLimit();
  testLengths();
  if(argc == 3 && strcmp(argv[1], "--rom") == 0) testBoot(argv[2]);
  if(failures) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  printf("all checks passed\n");
  return 0;
}
