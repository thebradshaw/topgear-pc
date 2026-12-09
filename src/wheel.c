// Racing wheel support (experimental): see wheel.h.

#include "wheel.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "game.h"

uint16_t tg_wheel_from_joypad(uint16_t mask) {
  // Race buttons only: B Y A X L R. START, SELECT and the D-pad never come from a pedal.
  if(mask == 0 || (mask & 0x3F0F)) return 0;
  for(int i = 0; i < 12; i++) {
    if(mask & (0x8000 >> i)) return (uint16_t) (1 << i);  // TG_BTN_* are in joypad order
  }
  return 0;
}

static uint16_t word(const uint8_t* wram, uint32_t a) { return (uint16_t) (wram[a] | wram[a + 1] << 8); }

void tg_wheel_game_buttons(TgGameId game, const uint8_t* wram, TgWheelGameButtons* out) {
  memset(out, 0, sizeof *out);
  if(wram == NULL) return;
  uint32_t gas, brake, up, down, nitro;
  switch(game) {
    case TG_GAME_TOPGEAR:  // player 1's buttons for the control type (src/port/drive.c kDrivers)
      gas = 0x1F76, brake = 0x1F78, up = 0x1F7A, down = 0x1F7C, nitro = 0x1F7E;
      break;
    case TG_GAME_TOPGEAR2:  // player 1's direct page $0600 (src/port2/drive.c)
      gas = 0x067E, brake = 0x0680, up = 0x067A, down = 0x067C, nitro = 0x0686;
      break;
    case TG_GAME_TOPGEAR3000:  // src/port3/player_setup.c: the paddles step the item choice
      gas = 0x039D, brake = 0x039F, up = 0x03A3, down = 0x03A5, nitro = 0x03A1;
      break;
    default:
      return;
  }
  out->gas = tg_wheel_from_joypad(word(wram, gas));
  out->brake = tg_wheel_from_joypad(word(wram, brake));
  out->shift_up = tg_wheel_from_joypad(word(wram, up));
  out->shift_down = tg_wheel_from_joypad(word(wram, down));
  out->nitro = tg_wheel_from_joypad(word(wram, nitro));
}

// --- Configuration (wheel.txt) ---------------------------------------------------------

static const char* kSnesNames[12] = {"B", "Y", "SELECT", "START", "UP", "DOWN", "LEFT", "RIGHT", "A", "X", "L", "R"};
static const char* kActNames[TG_WHEEL_ACT_COUNT] = {"none", "shift_up", "shift_down", "nitro", "gas", "brake", "menu"};

void tg_wheel_default_config(TgWheelConfig* c) {
  memset(c, 0, sizeof *c);
  // A Logitech G29 through DirectInput, with separate pedals: X is the wheel, then the
  // accelerator and the brake. If the pedals are elsewhere, the set-up page finds them.
  c->steer_axis = 0;
  c->gas_axis = 1;
  c->brake_axis = 2;
  // Logitech pedals read highest at rest and lowest floored through DirectInput.
  c->gas_dir = -1;
  c->brake_dir = -1;
  c->steer_dir = 1;
  c->steer_full = 25;  // a quarter of the wheel's turn each way: 112 degrees on a 900-degree wheel
  c->steer_dead = 2;
  c->pedal_point = 35;
  c->spring = 40;
  c->hat_dpad = true;
  // The G29's buttons as DirectInput numbers them.
  c->button_snes[0] = TG_BTN_B;    // cross
  c->button_snes[1] = TG_BTN_Y;    // square
  c->button_snes[2] = TG_BTN_A;    // circle
  c->button_snes[3] = TG_BTN_X;    // triangle
  c->button_act[4] = TG_WHEEL_ACT_SHIFT_UP;    // right paddle
  c->button_act[5] = TG_WHEEL_ACT_SHIFT_DOWN;  // left paddle
  c->button_act[6] = TG_WHEEL_ACT_NITRO;       // R2
  c->button_act[7] = TG_WHEEL_ACT_NITRO;       // L2
  c->button_snes[8] = TG_BTN_SELECT;  // share
  c->button_snes[9] = TG_BTN_START;   // options
  c->button_act[24] = TG_WHEEL_ACT_MENU;  // PS
}

static bool parseInt(const char* s, int* v) {
  char* end;
  long n = strtol(s, &end, 10);
  if(end == s) return false;
  *v = (int) n;
  return true;
}

int tg_wheel_parse_config(TgWheelConfig* c, const char* text) {
  int understood = 0;
  bool clearedButtons = false;
  while(text && *text) {
    const char* end = strchr(text, '\n');
    size_t n = end ? (size_t) (end - text) : strlen(text);
    char line[128];
    if(n >= sizeof line) n = sizeof line - 1;
    memcpy(line, text, n);
    line[n] = 0;
    text = end ? end + 1 : text + n;
    char key[32], a[32] = "", b[32] = "";
    if(line[0] == '#' || sscanf(line, "%31s %31s %31s", key, a, b) < 2) continue;
    int v = 0;
    if(!parseInt(a, &v) && strcmp(key, "hat") != 0) continue;
    int* axis = strcmp(key, "steer_axis") == 0 ? &c->steer_axis : strcmp(key, "gas_axis") == 0 ? &c->gas_axis
              : strcmp(key, "brake_axis") == 0 ? &c->brake_axis : NULL;
    int* pct = strcmp(key, "steer_full") == 0 ? &c->steer_full : strcmp(key, "steer_dead") == 0 ? &c->steer_dead
             : strcmp(key, "pedal_point") == 0 ? &c->pedal_point : strcmp(key, "spring") == 0 ? &c->spring : NULL;
    if(axis) {
      if(v < -1 || v >= TG_WHEEL_AXES) continue;
      *axis = v;
      int dir = b[0] == '+' ? 1 : b[0] == '-' ? -1 : 0;
      if(axis == &c->steer_axis) c->steer_dir = dir ? dir : 1;
      if(axis == &c->gas_axis) c->gas_dir = dir;
      if(axis == &c->brake_axis) c->brake_dir = dir;
    } else if(pct) {
      *pct = v < 0 ? 0 : v > 100 ? 100 : v;
    } else if(strcmp(key, "hat") == 0) {
      c->hat_dpad = strcmp(a, "dpad") == 0;
    } else if(strcmp(key, "button") == 0 && b[0]) {
      if(v < 0 || v >= TG_WHEEL_BUTTONS) continue;
      if(!clearedButtons) {  // a file with buttons in it replaces the default buttons
        memset(c->button_snes, 0, sizeof c->button_snes);
        memset(c->button_act, 0, sizeof c->button_act);
        clearedButtons = true;
      }
      bool found = false;
      for(int i = 0; i < 12 && !found; i++) {
        if(strcmp(b, kSnesNames[i]) == 0) { c->button_snes[v] |= (uint16_t) (1 << i); found = true; }
      }
      for(int i = 1; i < TG_WHEEL_ACT_COUNT && !found; i++) {
        if(strcmp(b, kActNames[i]) == 0) { c->button_act[v] = (uint8_t) i; found = true; }
      }
      if(!found) continue;
    } else {
      continue;
    }
    understood++;
  }
  if(c->steer_full < 1) c->steer_full = 1;
  if(c->steer_dead >= c->steer_full) c->steer_dead = c->steer_full - 1;
  if(c->pedal_point < 1) c->pedal_point = 1;
  return understood;
}

static const char* dirText(int d) { return d > 0 ? " +" : d < 0 ? " -" : ""; }

int tg_wheel_write_config(const TgWheelConfig* c, char* out, int size) {
  int n = 0;
#define PUT(...) do { int k = snprintf(out ? out + n : NULL, out && n < size ? (size_t) (size - n) : 0, __VA_ARGS__); if(k > 0) n += k; } while(0)
  PUT("# Racing wheel (experimental): made for a Logitech G29 through DirectInput; other\n"
      "# wheels may work. The options menu (Tab) has a set-up page that finds the axes and\n"
      "# writes this file. Delete it to get the defaults back.\n"
      "# <name>_axis N [+|-]: the axis number; + or - is the way the axis moves when you\n"
      "#   turn right or press the pedal (left out for a pedal: found from where it rests).\n"
      "#   -1: none. Gas and brake on one axis (combined pedals) work with + and - given.\n"
      "# steer_full: percent of the wheel's turn each way that is full lock.\n"
      "# steer_dead: percent around the centre that does nothing.\n"
      "# pedal_point: percent of a pedal's travel that presses it.\n"
      "# spring: centring spring strength in percent, 0 for none.\n"
      "# button N <what>: a SNES button (B Y SELECT START UP DOWN LEFT RIGHT A X L R) or\n"
      "#   shift_up, shift_down, nitro, gas, brake or menu (the options menu). The gear\n"
      "#   paddles, nitro, gas and brake press whatever the game's control type uses.\n"
      "# hat dpad: the wheel's D-pad is the SNES D-pad (hat none: unused).\n");
  PUT("steer_axis %d%s\n", c->steer_axis, c->steer_dir < 0 ? " -" : "");
  PUT("gas_axis %d%s\n", c->gas_axis, dirText(c->gas_dir));
  PUT("brake_axis %d%s\n", c->brake_axis, dirText(c->brake_dir));
  PUT("steer_full %d\nsteer_dead %d\npedal_point %d\nspring %d\n", c->steer_full, c->steer_dead, c->pedal_point, c->spring);
  PUT("hat %s\n", c->hat_dpad ? "dpad" : "none");
  for(int i = 0; i < TG_WHEEL_BUTTONS; i++) {
    for(int b = 0; b < 12; b++) if(c->button_snes[i] & (1 << b)) PUT("button %d %s\n", i, kSnesNames[b]);
    if(c->button_act[i] > 0 && c->button_act[i] < TG_WHEEL_ACT_COUNT) PUT("button %d %s\n", i, kActNames[c->button_act[i]]);
  }
#undef PUT
  return n;
}

// --- Reading the wheel -----------------------------------------------------------------

void tg_wheel_reset(TgWheelState* s) {
  memset(s, 0, sizeof *s);
  s->steer_acc = 0.25f;
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

float tg_wheel_steer(const TgWheelConfig* c, const TgWheelInput* in) {
  if(c->steer_axis < 0 || c->steer_axis >= in->axes) return 0;
  float s = in->axis[c->steer_axis] / 32768.0f * (c->steer_dir < 0 ? -1.0f : 1.0f);
  float a = s < 0 ? -s : s;
  float dead = c->steer_dead / 100.0f, full = c->steer_full / 100.0f;
  if(full <= dead) full = dead + 0.01f;
  float t = clampf((a - dead) / (full - dead), 0, 1);
  return s < 0 ? -t : t;
}

float tg_wheel_pedal(const TgWheelConfig* c, TgWheelState* s, const TgWheelInput* in, int axis, int dir) {
  (void) c;
  if(axis < 0 || axis >= in->axes || axis >= TG_WHEEL_AXES) return 0;
  int v = in->axis[axis];
  if(!s->rest_known[axis]) {
    // The first real reading is taken as the pedal at rest; exactly 0 is likely a device
    // that hasn't reported yet.
    if(v == 0) return 0;
    s->rest[axis] = (int16_t) v;
    s->rest_known[axis] = true;
  }
  int rest = s->rest[axis];
  if(dir == 0) {
    // A pedal rests at one end of its axis and is pressed towards the other.
    if(rest > 16000) dir = -1;
    else if(rest < -16000) dir = 1;
    else return 0;  // resting in the middle (combined pedals?) needs + or - in wheel.txt
  }
  if((v - rest) * dir <= 0) {
    // Further back than the rest seen so far: that's the real rest (a pedal held down at
    // the start corrects itself once let go). Not for combined pedals, which rest in the
    // middle and go back past it when the other pedal is pressed.
    if(rest > 16000 || rest < -16000) s->rest[axis] = (int16_t) v;
    return 0;
  }
  // Combined pedals rest in the middle: half the axis is each pedal's travel.
  float range = dir > 0 ? 32767.0f - rest : rest + 32768.0f;
  if(range < 1000) return 0;
  return clampf((float) (v - rest) * dir / range, 0, 1);
}

#define SLOT_FRAMES 3

uint16_t tg_wheel_frame(const TgWheelConfig* c, TgWheelState* s, const TgWheelInput* in,
                        const TgWheelGameButtons* game, bool* menu_open) {
  uint16_t b = 0;
  bool menu = false;
  for(int i = 0; i < TG_WHEEL_BUTTONS; i++) {
    if(!in->button[i]) continue;
    b |= c->button_snes[i];
    switch(c->button_act[i]) {
      case TG_WHEEL_ACT_SHIFT_UP: b |= game->shift_up; break;
      case TG_WHEEL_ACT_SHIFT_DOWN: b |= game->shift_down; break;
      case TG_WHEEL_ACT_NITRO: b |= game->nitro; break;
      case TG_WHEEL_ACT_GAS: b |= game->gas; break;
      case TG_WHEEL_ACT_BRAKE: b |= game->brake; break;
      case TG_WHEEL_ACT_MENU: menu = true; break;
      default: break;
    }
  }
  if(menu_open) *menu_open = menu && !s->menu_was_down;
  s->menu_was_down = menu;
  if(c->hat_dpad) {
    if(in->hat & 1) b |= TG_BTN_UP;
    if(in->hat & 2) b |= TG_BTN_RIGHT;
    if(in->hat & 4) b |= TG_BTN_DOWN;
    if(in->hat & 8) b |= TG_BTN_LEFT;
  }
  float point = c->pedal_point / 100.0f;
  if(tg_wheel_pedal(c, s, in, c->gas_axis, c->gas_dir) >= point) b |= game->gas;
  if(tg_wheel_pedal(c, s, in, c->brake_axis, c->brake_dir) >= point) b |= game->brake;

  float steer = tg_wheel_steer(c, in);
  uint16_t dir = steer < 0 ? TG_BTN_LEFT : steer > 0 ? TG_BTN_RIGHT : 0;
  if(c->analog) {
    // Analog steering: the button held, the angle to the game (full lock: exactly the button).
    int v = (int) (steer * 4096.0f + (steer < 0 ? -0.5f : 0.5f));
    if(dir && v == 0) v = steer < 0 ? -1 : 1;
    s->analog = (int16_t) v;
    s->steer_now = 0;
    s->slot_frames = 0;
    s->steer_acc = 0.25f;
    return b | dir;
  }
  s->analog = 0;
  // Steering: a share of 3-frame slots, spread evenly (a running total of what's owed).
  float share = steer < 0 ? -steer : steer;
  bool turned = dir != 0 && s->steer_now != 0 && s->steer_now != dir;
  if(dir == 0) {
    s->steer_acc = 0.25f;  // so a turn starts at once, even a small one
    s->steer_now = 0;
    s->slot_frames = 0;
  } else if(s->slot_frames <= 0 || turned || (s->steer_now == 0 && share >= 0.999f)) {
    if(turned) s->steer_acc = 0.25f;
    if(share >= 0.999f) {
      s->steer_acc = 0;
      s->steer_now = dir;
    } else {
      s->steer_acc += share;
      if(s->steer_acc >= 0.5f) {
        s->steer_acc -= 1.0f;
        s->steer_now = dir;
      } else {
        s->steer_now = 0;
      }
    }
    s->slot_frames = SLOT_FRAMES;
  }
  if(s->slot_frames > 0) s->slot_frames--;
  if(s->steer_now == dir) b |= dir;
  return b;
}
