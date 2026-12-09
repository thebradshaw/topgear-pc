// Racing wheel support (experimental): turns a wheel's steering angle and pedals into the
// SNES buttons each game expects. No SDL here, so it is unit tested (tests/test_core.c);
// src/main.c opens the wheel (a Logitech G29 or similar DirectInput wheel) and feeds it in.
//
// The SNES games only know buttons, so:
// - steering past the dead zone presses LEFT or RIGHT for a share of the time that grows
//   with the angle (full lock and beyond: held all the time). The share is decided for
//   3-frame slots, the original race's update rate, so every race update sees a fair sample.
//   With analog steering on, the button is held instead and the angle goes to the game;
// - each pedal past its press point holds the game's own accelerate or brake button;
// - the gear paddles and the nitro button press the game's own buttons for those.
//
// "The game's own buttons" are read from RAM (each game keeps the buttons of the control
// type the player chose), so the wheel follows whatever control type is picked. Outside
// races, where those words can hold anything, a pedal or paddle presses nothing unless the
// word looks like a race button (a face or shoulder button, never START, SELECT or the D-pad);
// the wheel's own buttons and D-pad work the menus.

#ifndef TG_WHEEL_H
#define TG_WHEEL_H

#include <stdbool.h>
#include <stdint.h>

#include "rom.h"

// What a wheel button can do, besides pressing a SNES button.
typedef enum {
  TG_WHEEL_ACT_NONE,
  TG_WHEEL_ACT_SHIFT_UP,    // the game's shift-up button (Top Gear 3000: next item)
  TG_WHEEL_ACT_SHIFT_DOWN,  // the game's shift-down button (Top Gear 3000: previous item)
  TG_WHEEL_ACT_NITRO,       // the game's nitro button (Top Gear 3000: fire / use the item)
  TG_WHEEL_ACT_GAS,
  TG_WHEEL_ACT_BRAKE,
  TG_WHEEL_ACT_MENU,        // opens the options menu (the frontend handles it)
  TG_WHEEL_ACT_COUNT
} TgWheelAction;

// The buttons (TG_BTN_* masks) a game uses for each action right now; 0 when it has none
// (automatic gears have no shift buttons).
typedef struct {
  uint16_t gas, brake, shift_up, shift_down, nitro;
} TgWheelGameButtons;

void tg_wheel_game_buttons(TgGameId game, const uint8_t* wram, TgWheelGameButtons* out);

// A SNES joypad register mask (B = $8000 ... R = $0010, as the games keep them) as a
// TG_BTN_* mask with only its first button; 0 when it isn't a joypad mask.
uint16_t tg_wheel_from_joypad(uint16_t mask);

#define TG_WHEEL_BUTTONS 32
#define TG_WHEEL_AXES 8

typedef struct {
  int steer_axis, gas_axis, brake_axis;   // axis numbers; -1 for none
  int gas_dir, brake_dir;                 // +1 / -1: the way the pedal moves when pressed; 0: find out
  int steer_dir;                          // +1: turning right raises the axis; -1 reversed
  int steer_full;                         // percent of the axis's half range that is full lock (1-100)
  int steer_dead;                         // percent of the half range ignored around the centre
  int pedal_point;                        // percent of a pedal's travel that presses it
  int spring;                             // centring spring strength, percent (0: off)
  uint16_t button_snes[TG_WHEEL_BUTTONS]; // TG_BTN_* each wheel button presses
  uint8_t button_act[TG_WHEEL_BUTTONS];   // TgWheelAction each wheel button does
  bool hat_dpad;                          // the wheel's D-pad works as the SNES D-pad
  bool analog;                            // analog steering (not in wheel.txt; the frontend's option)
} TgWheelConfig;

void tg_wheel_default_config(TgWheelConfig* c);
// Reads wheel.txt lines over c (unknown lines are skipped); returns the lines understood.
int tg_wheel_parse_config(TgWheelConfig* c, const char* text);
// Writes c as wheel.txt text (with comments); returns the length, or would-be length.
int tg_wheel_write_config(const TgWheelConfig* c, char* out, int size);

typedef struct {
  int16_t axis[TG_WHEEL_AXES];
  int axes;
  bool button[TG_WHEEL_BUTTONS];
  uint8_t hat;  // SDL_HAT_* bits: 1 up, 2 right, 4 down, 8 left
} TgWheelInput;

typedef struct {
  float steer_acc;           // what's owed of the steering share
  int slot_frames;           // frames left in this slot
  uint16_t steer_now;        // LEFT, RIGHT or 0 for this slot
  int16_t rest[TG_WHEEL_AXES];  // pedals: the value at rest, once known
  bool rest_known[TG_WHEEL_AXES];
  bool menu_was_down;
  int16_t analog;            // analog steering: the angle, -4096 .. 4096 (0: centred)
} TgWheelState;

void tg_wheel_reset(TgWheelState* s);

// Steering as -1 (full left) .. +1 (full right), after the dead zone and full lock.
float tg_wheel_steer(const TgWheelConfig* c, const TgWheelInput* in);
// A pedal's travel 0 (up) .. 1 (floored).
float tg_wheel_pedal(const TgWheelConfig* c, TgWheelState* s, const TgWheelInput* in, int axis, int dir);

// This frame's SNES buttons (TG_BTN_*) from the wheel. menu_open is set when the wheel's
// menu button went down this frame. With c->analog, steering instead holds LEFT or RIGHT
// whenever the wheel is past the dead zone, and s->analog is the angle for the games'
// analog steering (game.h tg_game_set_analog_steer).
uint16_t tg_wheel_frame(const TgWheelConfig* c, TgWheelState* s, const TgWheelInput* in,
                        const TgWheelGameButtons* game, bool* menu_open);

#endif
