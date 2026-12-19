#ifndef TG_GAME_H
#define TG_GAME_H

#include <stdbool.h>
#include <stdint.h>

#include "rom.h"

// The game, as seen by a frontend. Today every frame runs the original ROM on the
// embedded reference emulator. As routines are translated to C, they take over here
// and the emulator remains as the fallback and as the lockstep referee.

#define TG_FB_WIDTH 512
#define TG_FB_HEIGHT 480

// SNES joypad bits, in the order the hardware shifts them out.
enum {
  TG_BTN_B = 1 << 0,
  TG_BTN_Y = 1 << 1,
  TG_BTN_SELECT = 1 << 2,
  TG_BTN_START = 1 << 3,
  TG_BTN_UP = 1 << 4,
  TG_BTN_DOWN = 1 << 5,
  TG_BTN_LEFT = 1 << 6,
  TG_BTN_RIGHT = 1 << 7,
  TG_BTN_A = 1 << 8,
  TG_BTN_X = 1 << 9,
  TG_BTN_L = 1 << 10,
  TG_BTN_R = 1 << 11,
};

typedef struct TgGame TgGame;

TgGame* tg_game_create(const TgRom* rom);
// The DSP-4 chip's firmware (8192 bytes), to run Top Gear 3000's chip from a dump instead of
// the one done in C. False if not valid.
bool tg_game_set_dsp_firmware(TgGame* game, const uint8_t* data, size_t size);
void tg_game_destroy(TgGame* game);
void tg_game_reset(TgGame* game, bool hard);

// player is 1 or 2; buttons is a mask of TG_BTN_*.
void tg_game_set_input(TgGame* game, int player, uint16_t buttons);
void tg_game_run_frame(TgGame* game);

// XRGB8888, TG_FB_WIDTH x TG_FB_HEIGHT (each SNES pixel is 2x2; 224 visible lines start at y=16).
void tg_game_get_pixels(TgGame* game, uint8_t* pixels);
// Interleaved stereo int16, count samples per channel.
void tg_game_get_samples(TgGame* game, int16_t* samples, int count);

// Starts recording execution coverage into cov (NULL stops). cov must outlive the game.
typedef struct TgCoverage TgCoverage;
void tg_game_set_coverage(TgGame* game, TgCoverage* cov);

// Writes an instruction-level trace (every instruction and every bus write) to f
// while set; NULL stops. Used to see what a routine reads and writes in one frame.
void tg_game_set_trace(TgGame* game, void* file);

// Whether translated routines (src/port) run, and whether each call is checked against
// the original. See lockstep.h.
#include <stdio.h>
#include "lockstep.h"
void tg_game_set_port_mode(TgGame* game, TgPortMode mode);
// The full-screen 1-player race view (an enhancement, off by default).
void tg_game_set_full_view(TgGame* game, bool on);
// Full view and side by side draw the road 1.3 times taller, with the horizon low as in the
// original; tall road draws it twice as tall, filling the screen.
void tg_game_set_tall_road(TgGame* game, bool on);
// Full view: the computer rival's view stays in the bottom quarter of the screen, the
// player's over the rest.
void tg_game_set_rival_view(TgGame* game, bool on);
void tg_game_set_camera_smoothing(TgGame* game, bool on);
// Full view: the map at the top left (else just above the gear), and the speedometer and
// timer at the bottom right under the position and fuel gauge (else at the top right).
void tg_game_set_hud_layout(TgGame* game, bool mapTop, bool speedBottom);
// High frame rate: keeps what is needed to draw in-between race frames; tg_game_interp
// then redraws the picture (pixels or wide pixels) t (0-1) of the way from the frame
// before the last to the last. False (picture unchanged) outside races.
void tg_game_set_interp(TgGame* game, bool on);
bool tg_game_interp(TgGame* game, float t);
// Auto-save: the countries open at each skill level (0-7), and opening them up to the
// given ones (never closing any).
void tg_game_progress(TgGame* game, uint8_t open[3]);
void tg_game_unlock(TgGame* game, const uint8_t open[3]);
// Widescreen (an enhancement, off by default): races are drawn margin pixels wider on each
// side (at most 96), other screens in the middle with black borders. The picture is then
// tg_game_wide_pixels: XRGB, (256 + 2 * margin) x 224, one pixel per SNES pixel (NULL
// before the first frame).
void tg_game_set_wide(TgGame* game, int margin);
// 2-player races in widescreen with the views side by side, each full height (an
// enhancement, off by default).
void tg_game_set_side_by_side(TgGame* game, bool on);
// Ghost car (an enhancement, off by default): the best lap on each course replayed as a
// see-through car in 1-player races. Best laps can be saved and loaded; changed reports
// (once) that a new best lap was recorded.
void tg_game_set_ghost(TgGame* game, bool on);
bool tg_game_ghosts_changed(TgGame* game);
bool tg_game_save_ghosts(TgGame* game, const char* path);
bool tg_game_load_ghosts(TgGame* game, const char* path);
// Best times (an enhancement, off by default, Top Gear only): the course preview's lap
// record shows the players' own best race on the course. Times are noted with it on or off;
// they can be saved and loaded, and changed reports (once) that a new best was noted.
void tg_game_set_best_times(TgGame* game, bool on);
bool tg_game_best_times_changed(TgGame* game);
bool tg_game_save_best_times(TgGame* game, const char* path);
bool tg_game_load_best_times(TgGame* game, const char* path);
int tg_game_wide_margin(const TgGame* game);
void tg_game_dump_lines(TgGame* game, FILE* out);  // debugging: last race frame, line by line
const uint32_t* tg_game_wide_pixels(TgGame* game);
// Debugging: VRAM, CGRAM and OAM to a file.
void tg_game_dump_ppu(TgGame* game, const char* path);
// Prints what the translated routines did; returns the number of mismatches found.
int tg_game_port_report(TgGame* game, FILE* f);

// Infinite fuel (a cheat, off by default, all three games): the players' cars never use
// fuel; the tank keeps what it held. Only the C port's race code has it (not --original).
void tg_game_set_infinite_fuel(TgGame* game, bool on);
// Analog steering (an enhancement, all three games): player 1 or 2's wheel or stick angle,
// -4096 (full left) .. 4096 (full right), 0 for none; hold LEFT or RIGHT with it. Only the
// C port's race code has it.
void tg_game_set_analog_steer(TgGame* game, int player, int value);

const uint8_t* tg_game_wram(const TgGame* game);  // 128 KiB
// Top Gear 2 only: keeps the music playing under the sound effects (a second, music-only
// copy of the sound chip). Returns whether it is on.
bool tg_game_set_music_keep(TgGame* game, bool on);
const uint8_t* tg_game_aram(const TgGame* game);  // the sound chip's 64 KiB
uint32_t tg_game_frame_count(const TgGame* game);

#endif
