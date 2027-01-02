// Windows (and desktop) frontend: window, fullscreen, scaling, keyboard, gamepads, audio.
//
// Every session is recorded to recordings/ next to the executable: the inputs (which
// replay exactly, for regression tests) and which parts of the ROM ran (for the
// disassembly). Command line: topgear [rom] [--no-record] [--replay file.txt]

#include <stdio.h>
#include <string.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "coverage.h"
#include "game.h"
#include "input_script.h"
#include "port/port.h"
#include "rom.h"
#include "paths.h"
#include "sha256.h"
#include "wheel.h"

#define SNES_W 256
#define SNES_H 224
// NTSC SNES: 21.477272 MHz master clock / (1364 * 262 clocks per frame).
#define FRAME_NS (1000000000.0 * 1364.0 * 262.0 / 21477272.0)
#define AUDIO_RATE 48000

typedef enum { ASPECT_4_3, ASPECT_8_7, ASPECT_COUNT } AspectMode;
static const char* aspectNames[] = {"4:3 (TV)", "8:7 (square pixels)"};
// Display filters (F4): sharp pixels, sharp-bilinear (pixels scaled up by a whole number,
// then smoothly to the window, so they stay crisp without uneven widths), or scanlines.
typedef enum { FILTER_SHARP, FILTER_SMOOTH, FILTER_SCANLINES, FILTER_COUNT } FilterMode;
static const char* filterNames[] = {"sharp", "sharp-bilinear", "scanlines"};

static struct {
  SDL_Window* window;
  SDL_Renderer* renderer;
  SDL_Texture* texture;
  SDL_AudioStream* audio;
  SDL_Gamepad* pads[2];
  TgGame* game;
  bool fullscreen;
  bool integerScale;
  AspectMode aspect;
  FilterMode filter;
  bool rumble;  // controller rumble in races (F8, --rumble)
  // Racing wheel (experimental, --wheel): a Logitech G29 or similar through DirectInput,
  // read as a joystick (it isn't a gamepad) and turned into player 1's buttons by src/wheel.c.
  bool wheelOn;
  SDL_Joystick* wheel;
  SDL_Haptic* wheelHaptic;
  int wheelSpring;  // the centring spring effect, or -1
  bool wheelRumble;  // the haptic device can rumble
  TgWheelConfig wheelCfg;
  TgWheelState wheelState;
  char wheelPath[2048];  // wheel.txt next to topgear.exe
  bool keepMusic;  // Top Gear 2: the music plays on under the sound effects (--keep-music)
  bool keepMusicOk;  // ...and it's this game
  bool tvColour;  // colours as a TV showed them (a CRT's deeper gamma, a little more saturation) rather than exact
  SDL_Texture* upscaled;  // sharp-bilinear's intermediate picture
  int upscaledFactor, upscaledW;
  SDL_Texture* wideTexture;  // the widescreen picture, wideTextureW x 224
  int wideTextureW;
  uint16_t keys[3];  // keyboard state per player
  uint32_t frame;  // frames run since power-on
  // recording
  FILE* record;
  uint16_t recorded[3];
  bool resetRequested;
  TgCoverage* coverage;
  char coveragePath[2400];
  // replay
  TgInputScript replay;
  bool replaying;
  bool original;  // the game's own code throughout (--original)
  TgGameId gameId;  // which of the three games the ROM is
  bool plain;  // no Top Gear 1 extras: --original, or Top Gear 2 / 3000 (not there yet)
  bool smoothOk;  // smooth motion: the C port runs the race
  bool highFpsOk;  // high frame rate: Top Gear only (Chris dropped it for 2 and 3000: VSync and smooth motion are enough)
  bool extrasOk;  // auto-save, side by side (TG1, TG2 so far)
  bool ghostOk;  // the ghost car: the C ports
  bool wideOk;  // widescreen works: the C ports (not with --original)
  bool smooth;  // enhancement: race logic every frame instead of every third (F6, --smooth)
  bool recordedSmooth;
  bool highFps;  // enhancement: in-between frames at the display's rate (Shift+F6, --high-fps)
  bool vsync;  // wait for the display's refresh before showing a picture (Tab menu, --no-vsync); on by default
  bool vsyncNow;  // what the renderer was last set to
  int fastSpeed;  // fast forward: frames run per frame of time while FAST is held (Tab menu)
  bool fullView;  // enhancement: 1-player races fill the whole screen (F9, --full-view)
  bool recordedFullView;
  bool tallRoad;  // full view with the road twice as tall, filling the screen (F9 again, --tall-road)
  bool recordedTallRoad;
  bool tallRoad2;  // Top Gear 2 and 3000: the 1-player road drawn twice as tall (F9, --tall-road)
  bool rivalView;  // full view keeping the computer rival's view in the bottom quarter (F9, --rival-view)
  bool recordedRivalView;
  bool mapTop;  // full view: the map at the top left instead of above the gear
  bool camSmooth;  // hills move the horizon gently (Tab menu, --smooth-camera); full view / 1P races
  bool speedBottom;  // full view: the speedometer and timer at the bottom right
  bool wide;  // enhancement: races drawn as wide as the window (F10, --wide)
  bool sideBySide;  // enhancement: 2-player widescreen views side by side (F12, --side-by-side)
  bool recordedSideBySide;
  bool ghost;  // enhancement: race against your best race on each course (F1, --ghost)
  bool recordedGhost;
  bool infiniteFuel;  // cheat: the players' cars never use fuel (Tab menu, --infinite-fuel)
  bool recordedInfiniteFuel;
  // Analog steering (Tab menu, --analog-steer): the wheel's angle or a gamepad's left stick
  // turns by as much as it's pushed, not the original's all-or-nothing LEFT/RIGHT.
  bool analogSteer;
  int16_t analog[3];  // this frame's angle for players 1 and 2 (-4096 .. 4096, 0: none)
  int16_t recordedAnalog[3];
  char ghostPath[2400];  // where the best races are kept; empty when there is nowhere
  bool bestTimes;  // enhancement: the course preview shows your own best times (Tab menu, --best-times)
  char bestTimesPath[2400];  // where they are kept (Top Gear only); empty when there is nowhere
  bool autoSave;  // enhancement: countries reached are remembered between sessions (Shift+F1, --auto-save)
  uint8_t saved[3];  // the countries open at each skill level, as saved
  char progressPath[2400];
  char password2Path[2400];  // Top Gear 2 auto-save: the last country's password
  char settingsPath[2400];  // the options, remembered between sessions
  int recordedWide;
} app;

// Top Gear 1 first; Top Gear 2 and 3000 run too when they are the ROM found (or given).
static const char* defaultRomNames[] = {"Top Gear (USA).sfc", "Top Gear (USA).smc", "topgear.sfc",
                                        "Top Gear 2 (USA).sfc", "Top Gear 3000 (USA).sfc"};

static bool findRom(const char* romArg, TgRom* rom, char* message, size_t messageSize) {
  if(romArg) {
    TgRomStatus status = tg_rom_load_any(romArg, rom);
    if(status == TG_ROM_OK) return true;
    snprintf(message, messageSize, "%s\n\n%s\n\nSHA-256 of your file:\n%s", romArg, tg_rom_status_message(status), rom->sha256);
    return false;
  }
  const char* base = SDL_GetBasePath();
  // Next to the program, then in its roms folder.
  for(size_t i = 0; i < 2 * SDL_arraysize(defaultRomNames); i++) {
    char path[2048];
    snprintf(path, sizeof(path), "%s%s%s", base ? base : "", i < SDL_arraysize(defaultRomNames) ? "" : "roms/",
             defaultRomNames[i % SDL_arraysize(defaultRomNames)]);
    TgRomStatus status = tg_rom_load_any(path, rom);
    if(status == TG_ROM_OK) return true;
    if(status != TG_ROM_NOT_FOUND) {
      snprintf(message, messageSize, "%s\n\n%s\n\nSHA-256 of your file:\n%s", path, tg_rom_status_message(status), rom->sha256);
      return false;
    }
  }
  snprintf(message, messageSize,
    "Top Gear needs your own copy of the game.\n\n"
    "Open topgear-launcher.exe and choose your Top Gear (USA) ROM,\n"
    "or put it next to topgear.exe named \"Top Gear (USA).sfc\",\n"
    "or drag the ROM file onto topgear.exe.\n\n"
    "Expected SHA-256:\n" TG_ROM_SHA256);
  return false;
}

// Top Gear 3000's DSP-4 firmware (optional, the chip is also done in C): the file given with --dsp, else dsp4.bin next to the ROM given, or next to the program.
static void loadDspFirmware(const char* romArg, const char* dspArg) {
  char paths[4][2048];
  int n = 0;
  if(dspArg) snprintf(paths[n++], sizeof(paths[0]), "%s", dspArg);
  if(romArg) {
    const char* slash = strrchr(romArg, '/');
    const char* back = strrchr(romArg, '\\');
    if(back && (!slash || back > slash)) slash = back;
    int len = slash ? (int) (slash - romArg + 1) : 0;
    snprintf(paths[n++], sizeof(paths[0]), "%.*sdsp4.bin", len, romArg);
  }
  const char* base = SDL_GetBasePath();
  snprintf(paths[n++], sizeof(paths[0]), "%sdsp4.bin", base ? base : "");
  snprintf(paths[n++], sizeof(paths[0]), "%sroms/dsp4.bin", base ? base : "");
  for(int i = 0; i < n; i++) {
    size_t size = 0;
    void* data = SDL_LoadFile(paths[i], &size);
    if(data == NULL) continue;
    bool ok = tg_game_set_dsp_firmware(app.game, data, size);
    SDL_free(data);
    if(ok) return;
  }
}

// Controls: controls.txt next to topgear.exe maps keys and gamepad buttons to SNES
// buttons (written with the defaults when missing).
// FAST is not a SNES button: held, the game runs faster (the frontend's own, never sent to
// the game or written to recordings).
#define BUTTON_COUNT 13
#define BTN_FAST (1 << 12)
static const char* kButtonNames[BUTTON_COUNT] = {"B", "Y", "SELECT", "START", "UP", "DOWN", "LEFT", "RIGHT", "A", "X", "L", "R", "FAST"};

typedef struct Binding {
  bool pad;
  int code;  // SDL_Keycode, or SDL_GamepadButton
  uint16_t button;
  int player;  // keys: 1 or 2 (gamepads: each pad is its own player)
} Binding;

static Binding bindings[96];
static int bindingCount;

static const char* kDefaultControls =
  "# Top Gear controls: one binding per line, <SNES button> key <key name> or\n"
  "# <SNES button> pad <gamepad button>. A button can have several bindings.\n"
  "# SNES buttons: B Y SELECT START UP DOWN LEFT RIGHT A X L R\n"
  "# Key names as SDL writes them (Z, Return, Right Shift, Keypad Enter, Space, ...).\n"
  "# FAST is fast forward: held, the game runs several times faster (speed in the Tab menu).\n"
  "# Gamepad buttons by position: a (bottom) b (right) x (left) y (top) back start\n"
  "# leftshoulder rightshoulder dpup dpdown dpleft dpright. The left stick steers and the\n"
  "# triggers work as L and R. Start a line with P2 for player 2's keys (P2 B key N).\n"
  "# Delete this file to get the defaults back.\n"
  "UP key Up\nDOWN key Down\nLEFT key Left\nRIGHT key Right\n"
  "B key Z\nA key X\nY key A\nX key S\nL key Q\nR key W\n"
  "START key Return\nSTART key Keypad Enter\nSELECT key Right Shift\n"
  "B pad a\nA pad b\nY pad x\nX pad y\nL pad leftshoulder\nR pad rightshoulder\n"
  "START pad start\nSELECT pad back\nUP pad dpup\nDOWN pad dpdown\nLEFT pad dpleft\nRIGHT pad dpright\n"
  "FAST key Backspace\nFAST pad rightstick\n";

static void parseControls(const char* text) {
  bindingCount = 0;
  while(*text) {
    const char* end = strchr(text, '\n');
    size_t n = end ? (size_t) (end - text) : strlen(text);
    char line[128];
    if(n >= sizeof(line)) n = sizeof(line) - 1;
    memcpy(line, text, n);
    line[n] = 0;
    text += end ? n + 1 : n;
    while(n > 0 && (line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
    char name[16], device[8];
    int used = 0;
    const char* start = line;
    int player = 1;
    if(SDL_strncasecmp(start, "P2 ", 3) == 0) {
      player = 2;
      start += 3;
    }
    if(line[0] == '#' || sscanf(start, "%15s %7s %n", name, device, &used) < 2 || used == 0) continue;
    const char* what = start + used;
    int b = -1;
    for(int i = 0; i < BUTTON_COUNT; i++) if(SDL_strcasecmp(name, kButtonNames[i]) == 0) b = i;
    if(b < 0 || bindingCount == SDL_arraysize(bindings)) continue;
    Binding bind = {false, 0, (uint16_t) (1 << b), player};
    if(SDL_strcasecmp(device, "key") == 0) {
      bind.code = (int) SDL_GetKeyFromName(what);
      if(bind.code == SDLK_UNKNOWN) continue;
    } else if(SDL_strcasecmp(device, "pad") == 0) {
      bind.pad = true;
      bind.code = SDL_GetGamepadButtonFromString(what);
      if(bind.code == SDL_GAMEPAD_BUTTON_INVALID) continue;
    } else {
      continue;
    }
    bindings[bindingCount++] = bind;
  }
}

static void loadControls(void) {
  char path[2048];
  if(!tg_data_path(path, sizeof(path), "controls.txt")) { parseControls(kDefaultControls); return; }
  size_t size;
  char* text = SDL_LoadFile(path, &size);
  if(text) {
    parseControls(text);
    SDL_free(text);
    if(bindingCount > 0) {
      // A controls.txt from before fast forward: its default key and button join it.
      bool fast = false;
      for(int i = 0; i < bindingCount; i++) if(bindings[i].button == BTN_FAST) fast = true;
      if(!fast && bindingCount + 2 <= (int) SDL_arraysize(bindings)) {
        bindings[bindingCount++] = (Binding) {false, (int) SDLK_BACKSPACE, BTN_FAST, 1};
        bindings[bindingCount++] = (Binding) {true, SDL_GAMEPAD_BUTTON_RIGHT_STICK, BTN_FAST, 1};
      }
      return;
    }
  } else {
    SDL_SaveFile(path, kDefaultControls, strlen(kDefaultControls));
  }
  parseControls(kDefaultControls);
}

static uint16_t keyToButton(SDL_Keycode key, int player) {
  uint16_t b = 0;
  for(int i = 0; i < bindingCount; i++) if(!bindings[i].pad && bindings[i].player == player && bindings[i].code == (int) key) b |= bindings[i].button;
  return b;
}

// Analog steering from a gamepad's left stick: -4096 .. 4096, 0 inside the dead zone. A
// gentle curve (power 1.5) gives finer control near the middle; the stick's outer edge is
// full lock, exactly the original's button.
static int16_t padAnalog(SDL_Gamepad* pad) {
  if(pad == NULL) return 0;
  float x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
  float a = SDL_fabsf(x);
  const float dead = 0.15f, full = 0.92f;
  if(a <= dead) return 0;
  float t = (a - dead) / (full - dead);
  if(t > 1) t = 1;
  t = t * SDL_sqrtf(t);
  int v = (int) (t * 4096.0f + 0.5f);
  if(v < 1) v = 1;
  return (int16_t) (x < 0 ? -v : v);
}

static uint16_t padButtons(SDL_Gamepad* pad) {
  if(pad == NULL) return 0;
  uint16_t b = 0;
  for(int i = 0; i < bindingCount; i++) {
    if(bindings[i].pad && SDL_GetGamepadButton(pad, (SDL_GamepadButton) bindings[i].code)) b |= bindings[i].button;
  }
  const Sint16 dead = 16000;
  Sint16 x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
  Sint16 y = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
  if(app.analogSteer && padAnalog(pad) != 0) {
    // Analog steering: held from the stick's small dead zone on (the angle goes to the game).
    b |= padAnalog(pad) < 0 ? TG_BTN_LEFT : TG_BTN_RIGHT;
  } else if(!app.analogSteer) {
    if(x < -dead) b |= TG_BTN_LEFT;
    if(x > dead) b |= TG_BTN_RIGHT;
  }
  if(y < -dead) b |= TG_BTN_UP;
  if(y > dead) b |= TG_BTN_DOWN;
  // Triggers double as shoulder buttons.
  if(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > dead) b |= TG_BTN_L;
  if(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > dead) b |= TG_BTN_R;
  return b;
}

static bool isWheel(SDL_JoystickID id);

static void openPad(SDL_JoystickID id) {
  if(app.wheelOn && isWheel(id)) return;  // the wheel is read on its own (src/wheel.c)
  for(int i = 0; i < 2; i++) {
    if(app.pads[i] == NULL) {
      app.pads[i] = SDL_OpenGamepad(id);
      return;
    }
  }
}

static void closePad(SDL_JoystickID id) {
  for(int i = 0; i < 2; i++) {
    if(app.pads[i] && SDL_GetGamepadID(app.pads[i]) == id) {
      SDL_CloseGamepad(app.pads[i]);
      app.pads[i] = NULL;
    }
  }
}

// --- Racing wheel (experimental) ------------------------------------------------------

// Wheels SDL knows (by type, or Logitech's wheel product numbers), or a name that says so.
static bool isWheel(SDL_JoystickID id) {
  if(SDL_GetJoystickTypeForID(id) == SDL_JOYSTICK_TYPE_WHEEL) return true;
  static const Uint16 kLogitech[] = {0xC24F, 0xC260, 0xC262, 0xC266, 0xC267, 0xC26D, 0xC26E, 0xC294, 0xC298, 0xC299, 0xC29A, 0xC29B, 0xCA03};
  if(SDL_GetJoystickVendorForID(id) == 0x046D) {
    Uint16 product = SDL_GetJoystickProductForID(id);
    for(size_t i = 0; i < SDL_arraysize(kLogitech); i++) if(product == kLogitech[i]) return true;
  }
  const char* name = SDL_GetJoystickNameForID(id);
  return name && (SDL_strcasestr(name, "wheel") || SDL_strcasestr(name, "G29") || SDL_strcasestr(name, "G920") || SDL_strcasestr(name, "G923"));
}

static void saveWheelConfig(void) {
  if(!app.wheelPath[0]) return;
  int n = tg_wheel_write_config(&app.wheelCfg, NULL, 0);
  char* text = SDL_malloc((size_t) n + 1);
  if(text == NULL) return;
  tg_wheel_write_config(&app.wheelCfg, text, n + 1);
  SDL_SaveFile(app.wheelPath, text, (size_t) n);
  SDL_free(text);
}

static void loadWheelConfig(void) {
  tg_wheel_default_config(&app.wheelCfg);
  tg_data_path(app.wheelPath, sizeof(app.wheelPath), "wheel.txt");
  char* text = SDL_LoadFile(app.wheelPath, NULL);
  if(text) {
    tg_wheel_parse_config(&app.wheelCfg, text);
    SDL_free(text);
  }
}

// The centring spring: G29s have none of their own, so without it the wheel hangs loose.
static void setWheelSpring(void) {
  if(app.wheelHaptic == NULL) return;
  if(app.wheelSpring >= 0) {
    SDL_DestroyHapticEffect(app.wheelHaptic, app.wheelSpring);
    app.wheelSpring = -1;
  }
  int pct = app.wheelCfg.spring;
  Uint32 features = SDL_GetHapticFeatures(app.wheelHaptic);
  if(features & SDL_HAPTIC_AUTOCENTER) SDL_SetHapticAutocenter(app.wheelHaptic, 0);
  if(pct <= 0) return;
  if(features & SDL_HAPTIC_SPRING) {
    SDL_HapticEffect e;
    SDL_zero(e);
    e.type = SDL_HAPTIC_SPRING;
    e.condition.direction.type = SDL_HAPTIC_CARTESIAN;
    e.condition.direction.dir[0] = 1;
    e.condition.length = SDL_HAPTIC_INFINITY;
    for(int i = 0; i < 3; i++) {
      e.condition.right_sat[i] = e.condition.left_sat[i] = (Uint16) (0xFFFF * pct / 100);
      e.condition.right_coeff[i] = e.condition.left_coeff[i] = (Sint16) (0x7FFF * pct / 100);
    }
    app.wheelSpring = SDL_CreateHapticEffect(app.wheelHaptic, &e);
    if(app.wheelSpring >= 0) SDL_RunHapticEffect(app.wheelHaptic, app.wheelSpring, 1);
  } else if(features & SDL_HAPTIC_AUTOCENTER) {
    SDL_SetHapticAutocenter(app.wheelHaptic, pct);
  }
}

static void closeWheel(void) {
  if(app.wheelHaptic) {
    SDL_StopHapticEffects(app.wheelHaptic);
    SDL_CloseHaptic(app.wheelHaptic);
    app.wheelHaptic = NULL;
  }
  if(app.wheel) SDL_CloseJoystick(app.wheel);
  app.wheel = NULL;
  app.wheelSpring = -1;
}

static void openWheel(SDL_JoystickID id) {
  if(!app.wheelOn || app.wheel || !isWheel(id)) return;
  app.wheel = SDL_OpenJoystick(id);
  if(app.wheel == NULL) return;
  tg_wheel_reset(&app.wheelState);
  app.wheelSpring = -1;
  app.wheelRumble = false;
  if(SDL_InitSubSystem(SDL_INIT_HAPTIC)) {
    app.wheelHaptic = SDL_OpenHapticFromJoystick(app.wheel);
    if(app.wheelHaptic) {
      setWheelSpring();
      app.wheelRumble = SDL_InitHapticRumble(app.wheelHaptic);
    }
  }
}

// Turning the option on or off while playing.
static void setWheelOn(bool on) {
  app.wheelOn = on;
  if(!on) {
    closeWheel();
    return;
  }
  int n = 0;
  SDL_JoystickID* ids = SDL_GetJoysticks(&n);
  for(int i = 0; ids && i < n && app.wheel == NULL; i++) {
    if(!isWheel(ids[i])) continue;
    // A wheel SDL also took for a gamepad would steer twice.
    for(int p = 0; p < 2; p++) {
      if(app.pads[p] && SDL_GetGamepadID(app.pads[p]) == ids[i]) {
        SDL_CloseGamepad(app.pads[p]);
        app.pads[p] = NULL;
      }
    }
    openWheel(ids[i]);
  }
  SDL_free(ids);
}

static void readWheel(TgWheelInput* in) {
  SDL_zerop(in);
  if(app.wheel == NULL) return;
  in->axes = SDL_min(SDL_GetNumJoystickAxes(app.wheel), TG_WHEEL_AXES);
  for(int i = 0; i < in->axes; i++) in->axis[i] = SDL_GetJoystickAxis(app.wheel, i);
  int buttons = SDL_min(SDL_GetNumJoystickButtons(app.wheel), TG_WHEEL_BUTTONS);
  for(int i = 0; i < buttons; i++) in->button[i] = SDL_GetJoystickButton(app.wheel, i);
  if(SDL_GetNumJoystickHats(app.wheel) > 0) in->hat = SDL_GetJoystickHat(app.wheel, 0);
}

static void openMenu(void);

// For trying the wheel code without a wheel: TG_VIRTUAL_WHEEL=1 plugs in a pretend G29 that
// sways left and right, floors the gas for 5 seconds out of every 10 and presses its PS
// button at 20 seconds (the recording in recordings/ shows the buttons that came of it).
static SDL_JoystickID virtualWheel;

static void attachVirtualWheel(void) {
  if(!SDL_getenv("TG_VIRTUAL_WHEEL")) return;
  SDL_VirtualJoystickDesc desc;
  SDL_INIT_INTERFACE(&desc);
  desc.type = SDL_JOYSTICK_TYPE_WHEEL;
  desc.vendor_id = 0x046D;
  desc.product_id = 0xC24F;
  desc.naxes = 3;
  desc.nbuttons = 25;
  desc.nhats = 1;
  desc.name = "Virtual G29";
  virtualWheel = SDL_AttachVirtualJoystick(&desc);
}

static void driveVirtualWheel(void) {
  if(!virtualWheel || app.wheel == NULL || SDL_GetJoystickID(app.wheel) != virtualWheel) return;
  uint32_t f = app.frame;
  SDL_SetJoystickVirtualAxis(app.wheel, 0, (Sint16) (SDL_sin(f / 90.0) * 16000));
  SDL_SetJoystickVirtualAxis(app.wheel, 1, f % 600 < 300 ? -32768 : 32767);
  SDL_SetJoystickVirtualAxis(app.wheel, 2, 32767);
  SDL_SetJoystickVirtualButton(app.wheel, 24, f == 1200);
  SDL_UpdateJoysticks();
}

// Player 1's buttons from the wheel this frame.
static uint16_t wheelButtons(void) {
  if(app.wheel == NULL) return 0;
  driveVirtualWheel();
  TgWheelInput in;
  readWheel(&in);
  TgWheelGameButtons game;
  tg_wheel_game_buttons(app.gameId, tg_game_wram(app.game), &game);
  bool menuPressed = false;
  app.wheelCfg.analog = app.analogSteer;
  uint16_t b = tg_wheel_frame(&app.wheelCfg, &app.wheelState, &in, &game, &menuPressed);
  if(menuPressed) openMenu();
  return b;
}

// The options are remembered in settings.txt in the settings folder, one "name 0|1" per line.
typedef struct {
  const char* name;
  bool* value;
} Setting;

static const Setting kSettings[] = {
  {"fullscreen", &app.fullscreen}, {"integer_scale", &app.integerScale}, {"rumble", &app.rumble}, {"keep_music", &app.keepMusic},
  {"smooth", &app.smooth}, {"full_view", &app.fullView},
  {"tall_road", &app.tallRoad}, {"tall_road2", &app.tallRoad2}, {"rival_view", &app.rivalView}, {"map_top", &app.mapTop}, {"camera_smoothing", &app.camSmooth}, {"speed_bottom", &app.speedBottom}, {"wide", &app.wide}, {"side_by_side", &app.sideBySide},
  {"ghost", &app.ghost}, {"auto_save", &app.autoSave}, {"high_fps", &app.highFps}, {"tv_colour", &app.tvColour},
  {"vsync", &app.vsync}, {"wheel", &app.wheelOn}, {"infinite_fuel", &app.infiniteFuel},
  {"analog_steer", &app.analogSteer}, {"best_times", &app.bestTimes},
};

static const int kFastSpeeds[] = {2, 3, 4, 6, 8};
#define FAST_SPEED_COUNT ((int) SDL_arraysize(kFastSpeeds))

static int clampFastSpeed(int v) { return v < 2 ? 2 : v > 8 ? 8 : v; }

// The first key bound to FAST, for the Tab menu.
static const char* fastKeyName(void) {
  for(int i = 0; i < bindingCount; i++) if(!bindings[i].pad && bindings[i].button == BTN_FAST) return SDL_GetKeyName((SDL_Keycode) bindings[i].code);
  return "FAST";
}

static void loadSettings(void) {
  char* text = SDL_LoadFile(app.settingsPath, NULL);
  if(text == NULL) return;
  for(char* line = text; line && *line; ) {
    char* next = strchr(line, '\n');
    if(next) *next++ = 0;
    char name[32];
    int value;
    if(sscanf(line, "%31s %d", name, &value) == 2) {
      for(size_t i = 0; i < SDL_arraysize(kSettings); i++) if(strcmp(name, kSettings[i].name) == 0) *kSettings[i].value = value != 0;
      if(strcmp(name, "aspect") == 0 && value >= 0 && value < ASPECT_COUNT) app.aspect = (AspectMode) value;
      if(strcmp(name, "filter") == 0 && value >= 0 && value < FILTER_COUNT) app.filter = (FilterMode) value;
      if(strcmp(name, "fast_forward") == 0) app.fastSpeed = clampFastSpeed(value);
    }
    line = next;
  }
  SDL_free(text);
}

static void saveSettings(void) {
  if(!app.settingsPath[0] || app.replaying) return;
  FILE* f = fopen(app.settingsPath, "w");
  if(f == NULL) return;
  fprintf(f, "aspect %d\nfilter %d\nfast_forward %d\n", (int) app.aspect, (int) app.filter, app.fastSpeed);
  for(size_t i = 0; i < SDL_arraysize(kSettings); i++) fprintf(f, "%s %d\n", kSettings[i].name, *kSettings[i].value ? 1 : 0);
  fclose(f);
}

static void saveProgress(void) {
  FILE* f = app.progressPath[0] ? fopen(app.progressPath, "w") : NULL;
  if(f == NULL) return;
  fprintf(f, "%d %d %d\n", app.saved[0], app.saved[1], app.saved[2]);
  fclose(f);
}

// Top Gear 2: the password as 22 two-digit hex letter codes.
static void savePassword2(void) {
  FILE* f = app.password2Path[0] ? fopen(app.password2Path, "w") : NULL;
  if(f == NULL) return;
  for(int i = 0; i < TG2_PASSWORD_LETTERS; i++) fprintf(f, "%02x", tg2_saved_password[i]);
  fprintf(f, "\n");
  fclose(f);
}

static void loadPassword2(void) {
  char* text = app.password2Path[0] ? SDL_LoadFile(app.password2Path, NULL) : NULL;
  if(text == NULL) return;
  uint8_t letters[TG2_PASSWORD_LETTERS];
  bool ok = true;
  for(int i = 0; i < TG2_PASSWORD_LETTERS && ok; i++) {
    unsigned v;
    ok = sscanf(text + i * 2, "%2x", &v) == 1 && v >= 0x20 && v < 0x80;
    letters[i] = (uint8_t) v;
  }
  if(ok) memcpy(tg2_saved_password, letters, sizeof letters);
  SDL_free(text);
}

static void loadProgress(void) {
  char* text = app.progressPath[0] ? SDL_LoadFile(app.progressPath, NULL) : NULL;
  if(text == NULL) return;
  int a, b, c;
  if(sscanf(text, "%d %d %d", &a, &b, &c) == 3) {
    app.saved[0] = (uint8_t) (a & 7);
    app.saved[1] = (uint8_t) (b & 7);
    app.saved[2] = (uint8_t) (c & 7);
  }
  SDL_free(text);
}

// The tall road setting of the game being played (Top Gear's is part of its full view).
static bool* tallSetting(void) { return app.gameId == TG_GAME_TOPGEAR ? &app.tallRoad : &app.tallRoad2; }

static void updateTitle(void) {
  saveSettings();
  char title[192];
  snprintf(title, sizeof(title), "%s  |  %s, %s%s%s%s%s", tg_games[app.gameId].name, aspectNames[app.aspect], filterNames[app.filter],
           app.integerScale ? ", integer scale" : "",
           app.smooth && app.smoothOk ? ", smooth motion" : "",
           app.fullView && !app.plain ? (app.rivalView ? ", full-screen view with rival" : app.tallRoad ? ", full-screen view (tall road)" : ", full-screen view") : "", app.rumble ? ", rumble" : "");
  if(app.wide && app.wideOk) SDL_strlcat(title, ", widescreen", sizeof(title));
  if(app.tallRoad2 && app.plain && app.wideOk) SDL_strlcat(title, ", tall road", sizeof(title));
  if(app.sideBySide && app.extrasOk) SDL_strlcat(title, ", side by side", sizeof(title));
  if(app.ghost && app.ghostOk) SDL_strlcat(title, ", ghost car", sizeof(title));
  if(app.bestTimes && app.wideOk && app.gameId == TG_GAME_TOPGEAR) SDL_strlcat(title, ", your best times", sizeof(title));
  if(app.infiniteFuel && app.wideOk) SDL_strlcat(title, ", infinite fuel", sizeof(title));
  if(app.keepMusic && app.keepMusicOk) SDL_strlcat(title, ", music kept whole", sizeof(title));
  if(app.autoSave && app.extrasOk) SDL_strlcat(title, ", auto-save", sizeof(title));
  if(app.highFps && app.highFpsOk) SDL_strlcat(title, ", high frame rate", sizeof(title));
  SDL_SetWindowTitle(app.window, title);
}

static bool menuOpen(void);
static void drawMenu(void);

static void present(void) {
  int outW, outH;
  SDL_GetCurrentRenderOutputSize(app.renderer, &outW, &outH);
  // Picture size in output pixels before scaling: 256x224 (or wider) with the chosen pixel
  // aspect.
  int margin = tg_port_wide_margin;
  bool wide = margin > 0 && app.wideTexture && app.wideTextureW == SNES_W + 2 * margin;
  int srcW = wide ? app.wideTextureW : SNES_W;
  SDL_Texture* tex = wide ? app.wideTexture : app.texture;
  double picW = (app.aspect == ASPECT_4_3 ? SNES_H * 4.0 / 3.0 / SNES_W : 1.0) * srcW;
  double picH = SNES_H;
  double scale = SDL_min(outW / picW, outH / picH);
  if(app.integerScale && scale >= 1.0) scale = SDL_floor(scale);
  SDL_FRect dst;
  dst.w = (float) (picW * scale);
  dst.h = (float) (picH * scale);
  dst.x = (float) SDL_floor((outW - dst.w) / 2);
  dst.y = (float) SDL_floor((outH - dst.h) / 2);
  // The framebuffer is 512x480 with 2x2 pixels; the 224 visible lines start at y=16.
  SDL_FRect src = {0, 16, TG_FB_WIDTH, SNES_H * 2};
  if(wide) src = (SDL_FRect) {0, 0, (float) srcW, SNES_H};
  SDL_SetRenderDrawColor(app.renderer, 0, 0, 0, 255);
  SDL_RenderClear(app.renderer);
  if(app.filter == FILTER_SMOOTH) {
    int k = (int) SDL_ceil(SDL_max(dst.w / srcW, dst.h / SNES_H));
    if(k < 1) k = 1;
    if(k > 8) k = 8;
    if(app.upscaled == NULL || app.upscaledFactor != k || app.upscaledW != srcW) {
      if(app.upscaled) SDL_DestroyTexture(app.upscaled);
      app.upscaled = SDL_CreateTexture(app.renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_TARGET, srcW * k, SNES_H * k);
      if(app.upscaled) SDL_SetTextureScaleMode(app.upscaled, SDL_SCALEMODE_LINEAR);
      app.upscaledFactor = k;
      app.upscaledW = srcW;
    }
    if(app.upscaled) {
      SDL_SetRenderTarget(app.renderer, app.upscaled);
      SDL_RenderTexture(app.renderer, tex, &src, NULL);
      SDL_SetRenderTarget(app.renderer, NULL);
      SDL_RenderTexture(app.renderer, app.upscaled, NULL, &dst);
    } else {
      SDL_RenderTexture(app.renderer, tex, &src, &dst);
    }
  } else {
    SDL_RenderTexture(app.renderer, tex, &src, &dst);
  }
  if(app.filter == FILTER_SCANLINES && dst.h >= SNES_H * 2) {
    // Darken the lower part of every line, as the gaps between a CRT's scanlines.
    float line = dst.h / SNES_H;
    SDL_SetRenderDrawBlendMode(app.renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(app.renderer, 0, 0, 0, 96);
    for(int y = 0; y < SNES_H; y++) {
      SDL_FRect r = {dst.x, dst.y + line * y + line * 0.6f, dst.w, line * 0.4f};
      SDL_RenderFillRect(app.renderer, &r);
    }
    SDL_SetRenderDrawBlendMode(app.renderer, SDL_BLENDMODE_NONE);
  }
  if(menuOpen()) drawMenu();
  SDL_RenderPresent(app.renderer);
}

static void startRecording(void) {
  char dir[2048];
  if(!tg_data_path(dir, sizeof(dir), "recordings") || !SDL_CreateDirectory(dir)) return;
  SDL_Time now;
  SDL_DateTime t;
  SDL_GetCurrentTime(&now);
  SDL_TimeToDateTime(now, &t, true);
  char path[2300];
  snprintf(path, sizeof(path), "%s/session-%04d%02d%02d-%02d%02d%02d.txt", dir, t.year, t.month, t.day, t.hour, t.minute, t.second);
  app.record = fopen(path, "w");
  if(app.record) {
    fprintf(app.record, "# Top Gear input recording from power-on. Replay: tg_headless --input <this file>\n");
    fprintf(app.record, "# ROM SHA-256 %s\n", TG_ROM_SHA256);
    fprintf(app.record, app.original ? "# Played with the original code (--original)\n"
                                     : "# Played with the C race code: replay with tg_headless --port native\n");
  }
  snprintf(app.coveragePath, sizeof(app.coveragePath), "%s/coverage.tgcov", dir);
  app.coverage = SDL_malloc(sizeof(TgCoverage));
  if(app.coverage) {
    tg_coverage_load(app.coverage, app.coveragePath);
    tg_game_set_coverage(app.game, app.coverage);
  }
}

static void stopRecording(void) {
  if(app.record) {
    uint8_t d[32];
    tg_sha256(tg_game_wram(app.game), 0x20000, d);
    fprintf(app.record, "# end frame %u wram ", app.frame);
    for(int i = 0; i < 32; i++) fprintf(app.record, "%02x", d[i]);
    fprintf(app.record, "\n");
    fclose(app.record);
    app.record = NULL;
  }
  if(app.coverage) {
    tg_game_set_coverage(app.game, NULL);
    tg_coverage_save(app.coverage, app.coveragePath);
    SDL_free(app.coverage);
    app.coverage = NULL;
  }
}

// Controller rumble in races: a knock when a car bumps something ($1EF5/$1EF6 bit 7) and
// a long light rumble when its nitro fires ($1E6C/$1E6E bit 15). Pad 1 drives the first
// car, pad 2 the second. Top Gear 2 and 3000 count them in their C ports.
static void rumble(void) {
  static uint32_t lastIrqs;
  static uint8_t lastBump[2], lastNitro[2];
  bool inRace = tg_port_race_irqs != lastIrqs;
  lastIrqs = tg_port_race_irqs;
  const uint8_t* ram = tg_game_wram(app.game);
  bool tg2 = app.gameId != TG_GAME_TOPGEAR;
  static uint32_t lastBumps[2], lastNitros[2];
  for(int p = 0; p < 2; p++) {
    uint8_t bump, nitro;
    bool demo;
    if(tg2) {
      // The C ports count each player's knocks and nitro bursts; Top Gear 2's $FF1A: the demo.
      bump = tg2_rumble_bump[p] != lastBumps[p];
      nitro = tg2_rumble_nitro[p] != lastNitros[p];
      lastBumps[p] = tg2_rumble_bump[p];
      lastNitros[p] = tg2_rumble_nitro[p];
      demo = app.gameId == TG_GAME_TOPGEAR2 && (ram[0xFF1A] | ram[0xFF1B]) != 0;
    } else {
      bump = inRace ? ram[0x1EF5 + p] & 0x80 : 0;
      nitro = inRace ? ram[0x1E6D + 2 * p] & 0x80 : 0;
      demo = ram[0x1FF6] != 0;
    }
    if(app.rumble && app.pads[p] && !demo) {  // not in the attract demo
      if(bump && !lastBump[p]) SDL_RumbleGamepad(app.pads[p], 0xC000, 0xFFFF, 200);
      else if(nitro && !lastNitro[p]) SDL_RumbleGamepad(app.pads[p], 0x3000, 0x8000, 800);
    }
    if(app.rumble && p == 0 && app.wheelRumble && !demo) {  // the wheel is player 1
      if(bump && !lastBump[p]) SDL_PlayHapticRumble(app.wheelHaptic, 0.75f, 200);
      else if(nitro && !lastNitro[p]) SDL_PlayHapticRumble(app.wheelHaptic, 0.25f, 400);
    }
    lastBump[p] = bump;
    lastNitro[p] = nitro;
  }
}

// Widescreen: the margin that makes the picture as wide as the window.
static int wantedMargin(void) {
  if(!app.wide || !app.wideOk) return 0;
  int outW, outH;
  if(!SDL_GetCurrentRenderOutputSize(app.renderer, &outW, &outH) || outH <= 0) return 0;
  double pixel = app.aspect == ASPECT_4_3 ? SNES_H * 4.0 / 3.0 / SNES_W : 1.0;
  int m = (int) SDL_floor(((double) outW / outH * SNES_H / pixel - SNES_W) / 2);
  return m < 0 ? 0 : m > 96 ? 96 : m;
}

// The game's picture into the textures.
// TV colours: a CRT's gamma (about 2.5 against a PC screen's 2.2) and 10% more saturation.
static void tvColours(uint32_t* p, size_t n) {
  static uint8_t lut[256];
  static bool ready;
  if(!ready) {
    for(int i = 0; i < 256; i++) lut[i] = (uint8_t) SDL_lroundf(255.0f * SDL_powf(i / 255.0f, 2.5f / 2.2f));
    ready = true;
  }
  // Neighbouring pixels are usually the same colour (each game pixel is two wide), so the last
  // answer is kept.
  uint32_t lastIn = 0, lastOut = 0;
  bool have = false;
  for(size_t i = 0; i < n; i++) {
    if(have && p[i] == lastIn) {
      p[i] = lastOut;
      continue;
    }
    lastIn = p[i];
    int r = lut[(p[i] >> 16) & 0xff], g = lut[(p[i] >> 8) & 0xff], b = lut[p[i] & 0xff];
    int y = (r * 77 + g * 150 + b * 29) >> 8;
    r = y + (r - y) * 11 / 10;
    g = y + (g - y) * 11 / 10;
    b = y + (b - y) * 11 / 10;
    r = r < 0 ? 0 : r > 255 ? 255 : r;
    g = g < 0 ? 0 : g > 255 ? 255 : g;
    b = b < 0 ? 0 : b > 255 ? 255 : b;
    p[i] = lastOut = (uint32_t) (r << 16 | g << 8 | b);
    have = true;
  }
}

static void uploadPicture(void) {
  if(app.tvColour) {
    // Converted in ordinary memory: reading back from a locked texture can be very slow, as
    // the driver may hand out memory that's only quick to write.
    static uint32_t tv[TG_FB_WIDTH * TG_FB_HEIGHT];
    tg_game_get_pixels(app.game, (uint8_t*) tv);
    tvColours(tv, SDL_arraysize(tv));
    SDL_UpdateTexture(app.texture, NULL, tv, TG_FB_WIDTH * 4);
  } else {
    void* pixels;
    int pitch;
    if(SDL_LockTexture(app.texture, NULL, &pixels, &pitch)) {
      tg_game_get_pixels(app.game, pixels);
      SDL_UnlockTexture(app.texture);
    }
  }
  const uint32_t* wide = tg_game_wide_pixels(app.game);
  static uint32_t wideTv[(SNES_W + 2 * 96) * SNES_H];
  if(wide && app.tvColour) {
    size_t n = (size_t) (SNES_W + 2 * tg_port_wide_margin) * SNES_H;
    if(n <= SDL_arraysize(wideTv)) {
      memcpy(wideTv, wide, n * 4);
      tvColours(wideTv, n);
      wide = wideTv;
    }
  }
  if(wide) {
    int w = SNES_W + 2 * tg_port_wide_margin;
    if(app.wideTexture == NULL || app.wideTextureW != w) {
      if(app.wideTexture) SDL_DestroyTexture(app.wideTexture);
      app.wideTexture = SDL_CreateTexture(app.renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, w, SNES_H);
      if(app.wideTexture) SDL_SetTextureScaleMode(app.wideTexture, SDL_SCALEMODE_NEAREST);
      app.wideTextureW = w;
    }
    if(app.wideTexture) SDL_UpdateTexture(app.wideTexture, NULL, wide, w * 4);
  }
}

static void runFrame(int samples) {
  uint16_t input[3] = {0, (app.keys[1] | padButtons(app.pads[0]) | wheelButtons()) & ~BTN_FAST, (app.keys[2] | padButtons(app.pads[1])) & ~BTN_FAST};
  // Analog steering: player 1's wheel (when turned) or first gamepad, player 2's gamepad.
  app.analog[1] = app.analog[2] = 0;
  if(app.analogSteer && app.wideOk) {
    app.analog[1] = app.wheel && app.wheelState.analog ? app.wheelState.analog : padAnalog(app.pads[0]);
    app.analog[2] = padAnalog(app.pads[1]);
    for(int p = 1; p <= 2; p++) {
      // A stick held one way while the keys press the other: the keys win.
      uint16_t want = app.analog[p] < 0 ? TG_BTN_LEFT : TG_BTN_RIGHT;
      if(app.analog[p] && (input[p] & (TG_BTN_LEFT | TG_BTN_RIGHT)) != want) app.analog[p] = 0;
    }
  }
  bool reset = app.resetRequested;
  app.resetRequested = false;
  if(app.replaying) {
    tg_input_script_advance(&app.replay, app.frame);
    input[1] = app.replay.state[1];
    input[2] = app.replay.state[2];
    app.analog[1] = app.replay.steer[1];
    app.analog[2] = app.replay.steer[2];
    reset = app.replay.resetPending;
    app.replay.resetPending = false;
    if(app.replay.smooth != app.smooth) { app.smooth = app.replay.smooth; updateTitle(); }
    if(app.replay.fullview != app.fullView) { app.fullView = app.replay.fullview; updateTitle(); }
    if(app.replay.tallRoad != *tallSetting()) { *tallSetting() = app.replay.tallRoad; updateTitle(); }
    if(app.replay.rivalView != app.rivalView) { app.rivalView = app.replay.rivalView; updateTitle(); }
    if((app.replay.wide > 0) != app.wide) { app.wide = app.replay.wide > 0; updateTitle(); }
    if(app.replay.sideBySide != app.sideBySide) { app.sideBySide = app.replay.sideBySide; updateTitle(); }
    if(app.replay.ghost != app.ghost) { app.ghost = app.replay.ghost; updateTitle(); }
    if(app.replay.infiniteFuel != app.infiniteFuel) { app.infiniteFuel = app.replay.infiniteFuel; updateTitle(); }
  }
  // Smooth motion runs the race logic every frame; the original updates it every third
  // frame (its pace is scaled by the frames elapsed, so the race takes the same time).
  tg_port_race_frames = app.smooth && app.smoothOk ? 1 : 3;
  int margin = app.replaying ? app.replay.wide : wantedMargin();
  if(app.gameId == TG_GAME_TOPGEAR) {
    if(app.fullView != tg_port_full_view) tg_game_set_full_view(app.game, app.fullView);
    tg_game_set_tall_road(app.game, app.tallRoad);
    tg_game_set_rival_view(app.game, app.rivalView);
    tg_game_set_camera_smoothing(app.game, app.camSmooth);
    tg_game_set_hud_layout(app.game, app.mapTop, app.speedBottom);
    if(margin != tg_port_wide_margin) tg_game_set_wide(app.game, margin);
    if(app.sideBySide != tg_port_side_by_side) tg_game_set_side_by_side(app.game, app.sideBySide);
    if(app.ghost != tg_port_ghost) tg_game_set_ghost(app.game, app.ghost);
    if(app.highFps != tg_port_interp) tg_game_set_interp(app.game, app.highFps);
    tg_game_set_best_times(app.game, app.bestTimes && app.wideOk);
  } else if(app.wideOk) {
    if(margin != tg_port_wide_margin) tg_game_set_wide(app.game, margin);
    tg_game_set_tall_road(app.game, app.tallRoad2);
    tg_game_set_camera_smoothing(app.game, app.camSmooth);
    if(app.ghost != tg_port_ghost) tg_game_set_ghost(app.game, app.ghost);
  }
  if(app.gameId == TG_GAME_TOPGEAR2 && app.wideOk) {
    if(app.sideBySide != tg_port_side_by_side) tg_game_set_side_by_side(app.game, app.sideBySide);
  }
  tg_game_set_infinite_fuel(app.game, app.infiniteFuel && app.wideOk);
  tg_game_set_analog_steer(app.game, 1, app.analog[1]);
  tg_game_set_analog_steer(app.game, 2, app.analog[2]);
  tg2_autosave = app.autoSave && !app.replaying && app.gameId == TG_GAME_TOPGEAR2 && !app.original;
  if(app.record) {
    if(reset) fprintf(app.record, "%u reset\n", app.frame);
    if(app.smooth != app.recordedSmooth) {
      fprintf(app.record, "%u smooth %s\n", app.frame, app.smooth ? "on" : "off");
      app.recordedSmooth = app.smooth;
    }
    if(app.fullView != app.recordedFullView) {
      fprintf(app.record, "%u fullview %s\n", app.frame, app.fullView ? "on" : "off");
      app.recordedFullView = app.fullView;
    }
    if(*tallSetting() != app.recordedTallRoad) {
      fprintf(app.record, "%u tallroad %s\n", app.frame, *tallSetting() ? "on" : "off");
      app.recordedTallRoad = *tallSetting();
    }
    if(app.rivalView != app.recordedRivalView) {
      fprintf(app.record, "%u rivalview %s\n", app.frame, app.rivalView ? "on" : "off");
      app.recordedRivalView = app.rivalView;
    }
    if(margin != app.recordedWide) {
      fprintf(app.record, "%u wide %d\n", app.frame, margin);
      app.recordedWide = margin;
    }
    if(app.sideBySide != app.recordedSideBySide) {
      fprintf(app.record, "%u sidebyside %s\n", app.frame, app.sideBySide ? "on" : "off");
      app.recordedSideBySide = app.sideBySide;
    }
    if(app.ghost != app.recordedGhost) {
      fprintf(app.record, "%u ghost %s\n", app.frame, app.ghost ? "on" : "off");
      app.recordedGhost = app.ghost;
    }
    if(app.infiniteFuel != app.recordedInfiniteFuel) {
      fprintf(app.record, "%u fuel %s\n", app.frame, app.infiniteFuel ? "on" : "off");
      app.recordedInfiniteFuel = app.infiniteFuel;
    }
    for(int p = 1; p <= 2; p++) {
      if(app.analog[p] != app.recordedAnalog[p]) {
        // A percent with two decimals reads back as exactly this value.
        fprintf(app.record, "%u steer %d %.2f\n", app.frame, p, app.analog[p] * 100.0 / 4096);
        app.recordedAnalog[p] = app.analog[p];
      }
      if(input[p] != app.recorded[p] || (app.frame == 0 && p == 1)) {
        char names[96];
        tg_format_buttons(input[p], names, sizeof(names));
        fprintf(app.record, "%u %d %s\n", app.frame, p, names);
        app.recorded[p] = input[p];
      }
    }
  }
  if(reset) tg_game_reset(app.game, false);
  if(app.replaying && app.replay.unlockPending) {
    uint16_t u = app.replay.unlock;
    uint8_t open[3] = {u & 15, (u >> 4) & 15, (u >> 8) & 15};
    tg_game_unlock(app.game, open);
    app.replay.unlockPending = false;
  }
  if(app.autoSave && !app.replaying && app.gameId == TG_GAME_TOPGEAR) {
    // Countries reached in earlier sessions are opened again (after power-on clears them).
    uint8_t open[3];
    tg_game_progress(app.game, open);
    if(open[0] < app.saved[0] || open[1] < app.saved[1] || open[2] < app.saved[2]) {
      tg_game_unlock(app.game, app.saved);
      uint8_t now[3];
      tg_game_progress(app.game, now);
      if(app.record && memcmp(now, open, 3) != 0) fprintf(app.record, "%u unlock %d %d %d\n", app.frame, app.saved[0], app.saved[1], app.saved[2]);
    }
  }
  tg_game_set_input(app.game, 1, input[1]);
  tg_game_set_input(app.game, 2, input[2]);
  tg_game_run_frame(app.game);
  app.frame++;
  // A new best race is saved straight away (not while replaying someone's recording).
  if(app.ghostOk && tg_game_ghosts_changed(app.game) && !app.replaying && app.ghostPath[0]) tg_game_save_ghosts(app.game, app.ghostPath);
  if(tg_game_best_times_changed(app.game) && app.wideOk && !app.replaying && app.bestTimesPath[0])
    tg_game_save_best_times(app.game, app.bestTimesPath);
  if(app.autoSave && !app.replaying && app.gameId == TG_GAME_TOPGEAR) {
    uint8_t open[3];
    tg_game_progress(app.game, open);
    bool more = false;
    for(int i = 0; i < 3; i++) {
      // A country just won counts once its password is on screen: the game itself only
      // opens it ($1F0A) after the first race there.
      if(tg_port_reached[i] > open[i]) open[i] = tg_port_reached[i];
      if(open[i] > app.saved[i]) {
        app.saved[i] = open[i];
        more = true;
      }
    }
    if(more) saveProgress();
  }
  if(tg2_password_changed) {
    tg2_password_changed = false;
    savePassword2();
  }
  rumble();

  uploadPicture();

  if(!app.audio || samples < 0) return;  // fast forward: only one frame in each step is heard
  // Keep about three frames of sound queued. The game's clock and the sound card's never
  // quite agree, so rather than let the queue run dry (gaps) or drop a frame when it gets
  // long (a jump), each frame's sound is made up to 0.5% longer or shorter: too little to
  // hear. A queue that ran dry (after a stall, or the options menu) is first topped up with
  // silence, so it doesn't run dry again straight away.
  static int16_t buffer[2048 * 2];
  const int target = 3 * 800;
  int queued = SDL_GetAudioStreamQueued(app.audio) / 4;
  if(queued < 0) queued = 0;
  if(queued < 400) {
    static const int16_t silence[2048 * 2];
    SDL_PutAudioStreamData(app.audio, silence, (target - 800 - queued) * 4);
    queued = target - 800;
  }
  if(queued > 8 * 800) return;  // far behind (the sound card stopped?): don't add more
  int nudge = (target - queued) / 32;
  int most = samples / 200 + 1;
  if(nudge > most) nudge = most;
  if(nudge < -most) nudge = -most;
  samples += nudge;
  tg_game_get_samples(app.game, buffer, samples);
  SDL_PutAudioStreamData(app.audio, buffer, samples * 4);
}


// ---------------------------------------------------------------------------------------
// The options menu (Tab, or a gamepad's guide button): every option, the controls and the
// gamepad order in one place. The game waits while it is open.

typedef enum {
  MI_RESUME, MI_ASPECT, MI_FILTER, MI_INTEGER, MI_FULLSCREEN, MI_WIDE, MI_FULLVIEW, MI_MAPPOS, MI_SPEEDPOS, MI_CAMERA, MI_SIDE,
  MI_COLOUR, MI_VSYNC, MI_FAST, MI_SMOOTH, MI_HIGHFPS, MI_GHOST, MI_BEST, MI_FUEL, MI_AUTOSAVE, MI_RUMBLE, MI_MUSIC, MI_ANALOG, MI_WHEEL, MI_WHEELSET, MI_SWAP, MI_KEYS,
  MI_KEYS2, MI_PADS, MI_RESET, MI_QUIT, MI_COUNT
} MenuItem;

static struct {
  bool open;
  int page;    // 0 options, 1 player 1's keys, 2 gamepad controls, 3 player 2's keys, 4 racing wheel
  int sel;
  int binding; // controls page: the SNES button waiting for a key or gamepad button, or -1
  bool quit;
  int learn;   // wheel page: the item waiting for the wheel to move or a button, or -1
  TgWheelInput learnFrom;  // the wheel when learning started
  uint16_t wheelHeld;  // the wheel's SNES buttons last time, to move through the menu
} menu = {false, 0, 0, -1, false, -1};

// The racing wheel page.
enum {
  WI_NAME, WI_STEER, WI_GAS, WI_BRAKE, WI_FULL, WI_DEAD, WI_POINT, WI_SPRING, WI_UP, WI_DOWN, WI_NITRO, WI_BACK, WI_COUNT
};

// The pointer is no use to the game, so fullscreen hides it and keeps it inside the
// window (it can't wander onto another monitor). In a window it stays visible and free.
static void applyFullscreen(void) {
  SDL_SetWindowFullscreen(app.window, app.fullscreen);
  SDL_SetWindowMouseGrab(app.window, app.fullscreen);
  if(app.fullscreen) SDL_HideCursor();
  else SDL_ShowCursor();
}

static void setFullscreen(bool on) {
  app.fullscreen = on;
  applyFullscreen();
  saveSettings();
}

static void setWide(bool on) {
  app.wide = on;
  if(!app.fullscreen) {
    // A window gets the shape of the picture: 16:9 for widescreen, else 4:3.
    int w, h;
    SDL_GetWindowSize(app.window, &w, &h);
    SDL_SetWindowSize(app.window, on ? h * 16 / 9 : h * 4 / 3, h);
  }
  updateTitle();
}

// Off, then full view with the original's low horizon, then with a tall road, then with
// the rival's view kept in the bottom quarter. Top Gear 2 and 3000 already fill the
// screen: there it turns the tall road on and off.
static void stepFullView(void) {
  if(app.gameId != TG_GAME_TOPGEAR) {
    if(app.wideOk) app.tallRoad2 = !app.tallRoad2;
    updateTitle();
    return;
  }
  if(!app.fullView) app.fullView = true;
  else if(app.rivalView) app.fullView = app.tallRoad = app.rivalView = false;
  else if(!app.tallRoad) app.tallRoad = true;
  else {
    app.tallRoad = false;
    app.rivalView = true;
  }
  updateTitle();
}

static void setHighFps(bool on) {
  // In-between frames need the race to move every frame: smooth motion comes on too.
  app.highFps = on;
  if(on && !app.replaying) app.smooth = true;
  updateTitle();
}

static void setSmooth(bool on) {
  app.smooth = on;
  if(!on) app.highFps = false;
  updateTitle();
}

// The names of a SNES button's keyboard (player's) or gamepad bindings.
static void bindingNames(int button, bool pad, int player, char* out, size_t size) {
  out[0] = 0;
  for(int i = 0; i < bindingCount; i++) {
    if(bindings[i].pad != pad || bindings[i].button != (uint16_t) (1 << button)) continue;
    if(!pad && bindings[i].player != player) continue;
    const char* name = pad ? SDL_GetGamepadStringForButton((SDL_GamepadButton) bindings[i].code) : SDL_GetKeyName((SDL_Keycode) bindings[i].code);
    if(out[0]) SDL_strlcat(out, ", ", size);
    SDL_strlcat(out, name ? name : "?", size);
  }
  if(!out[0]) SDL_strlcpy(out, "-", size);
}

static void saveControls(void) {
  char path[2048];
  if(!tg_data_path(path, sizeof(path), "controls.txt")) return;
  FILE* f = fopen(path, "w");
  if(f == NULL) return;
  // The comment lines of the defaults, then the bindings.
  for(const char* t = kDefaultControls; *t == '#'; ) {
    const char* end = strchr(t, '\n');
    fwrite(t, 1, (size_t) (end - t + 1), f);
    t = end + 1;
  }
  for(int i = 0; i < bindingCount; i++) {
    int b = 0;
    while(b < BUTTON_COUNT - 1 && bindings[i].button != (uint16_t) (1 << b)) b++;
    if(bindings[i].pad) fprintf(f, "%s pad %s\n", kButtonNames[b], SDL_GetGamepadStringForButton((SDL_GamepadButton) bindings[i].code));
    else fprintf(f, "%s%s key %s\n", bindings[i].player == 2 ? "P2 " : "", kButtonNames[b], SDL_GetKeyName((SDL_Keycode) bindings[i].code));
  }
  fclose(f);
}

// Replaces a SNES button's keyboard (player's) or gamepad bindings with code.
static void rebind(int button, bool pad, int player, int code) {
  int n = 0;
  for(int i = 0; i < bindingCount; i++) {
    bool same = bindings[i].pad == pad && (pad || bindings[i].player == player);
    if(same && bindings[i].button == (uint16_t) (1 << button)) continue;
    if(bindings[i].pad == pad && bindings[i].code == code) continue;  // the key or button moves here
    bindings[n++] = bindings[i];
  }
  bindingCount = n;
  if(bindingCount < (int) SDL_arraysize(bindings)) bindings[bindingCount++] = (Binding) {pad, code, (uint16_t) (1 << button), player};
  saveControls();
}

static const char* onOff(bool on) { return on ? "on" : "off"; }

static void menuItemText(int i, char* out, size_t size) {
  switch(i) {
    case MI_RESUME: snprintf(out, size, "Back to the game"); break;
    case MI_ASPECT: snprintf(out, size, "Aspect             %s", aspectNames[app.aspect]); break;
    case MI_FILTER: snprintf(out, size, "Display filter     %s", filterNames[app.filter]); break;
    case MI_INTEGER: snprintf(out, size, "Integer scaling    %s", onOff(app.integerScale)); break;
    case MI_FULLSCREEN: snprintf(out, size, "Fullscreen         %s", onOff(app.fullscreen)); break;
    case MI_WIDE: snprintf(out, size, "Widescreen         %s", onOff(app.wide)); break;
    case MI_FULLVIEW:
      if(app.gameId != TG_GAME_TOPGEAR) { snprintf(out, size, "Tall road          %s", app.wideOk ? onOff(app.tallRoad2) : "not with --original"); break; }
      snprintf(out, size, "Full-screen view   %s", !app.fullView ? "off" : app.rivalView ? "on, with rival" : app.tallRoad ? "on, tall road" : "on"); break;
    case MI_MAPPOS: snprintf(out, size, "  Map              %s", app.mapTop ? "top" : "bottom"); break;
    case MI_SPEEDPOS: snprintf(out, size, "  Speed and time   %s", app.speedBottom ? "bottom" : "top"); break;
    case MI_CAMERA: snprintf(out, size, "Camera smoothing   %s", app.wideOk ? onOff(app.camSmooth) : "not with --original"); break;
    case MI_SIDE: snprintf(out, size, "2P side by side    %s", onOff(app.sideBySide)); break;
    case MI_SMOOTH: snprintf(out, size, "Smooth motion      %s", onOff(app.smooth)); break;
    case MI_HIGHFPS: snprintf(out, size, "High frame rate    %s", app.highFpsOk ? onOff(app.highFps) : "Top Gear only"); break;
    case MI_VSYNC: snprintf(out, size, "VSync              %s", onOff(app.vsync)); break;
    case MI_FAST: snprintf(out, size, "Fast forward       %dx (hold %s)", app.fastSpeed, fastKeyName()); break;
    case MI_GHOST: snprintf(out, size, "Ghost car          %s", onOff(app.ghost)); break;
    case MI_BEST: snprintf(out, size, "Your best times    %s", app.gameId != TG_GAME_TOPGEAR ? "Top Gear only" : app.wideOk ? onOff(app.bestTimes) : "not with --original"); break;
    case MI_FUEL: snprintf(out, size, "Infinite fuel      %s", app.wideOk ? onOff(app.infiniteFuel) : "not with --original"); break;
    case MI_AUTOSAVE: snprintf(out, size, "Auto-save          %s", onOff(app.autoSave)); break;
    case MI_COLOUR: snprintf(out, size, "Colours            %s", app.tvColour ? "as on a TV" : "exact"); break;
    case MI_RUMBLE: snprintf(out, size, "Rumble             %s", onOff(app.rumble)); break;
    case MI_MUSIC: snprintf(out, size, "Keep music whole   %s", app.keepMusicOk ? onOff(app.keepMusic) : "Top Gear 2 only"); break;
    case MI_ANALOG: snprintf(out, size, "Analog steering    %s", app.wideOk ? onOff(app.analogSteer) : "not with --original"); break;
    case MI_WHEEL: snprintf(out, size, "Racing wheel       %s", app.wheelOn ? (app.wheel ? "on (experimental)" : "on, none found") : "off (experimental)"); break;
    case MI_WHEELSET: snprintf(out, size, "Racing wheel set-up..."); break;
    case MI_SWAP: snprintf(out, size, "Swap gamepads      P1: %s", app.pads[0] ? SDL_GetGamepadName(app.pads[0]) : "none"); break;
    case MI_KEYS: snprintf(out, size, "Player 1 keys..."); break;
    case MI_KEYS2: snprintf(out, size, "Player 2 keys..."); break;
    case MI_PADS: snprintf(out, size, "Gamepad controls..."); break;
    case MI_RESET: snprintf(out, size, "Reset the game"); break;
    case MI_QUIT: snprintf(out, size, "Quit"); break;
  }
}

static int menuCount(void) { return menu.page == 0 ? MI_COUNT : menu.page == 4 ? WI_COUNT : BUTTON_COUNT + 1; }

// The wheel button that does an action (the first), or -1.
static int wheelActButton(TgWheelAction act) {
  for(int i = 0; i < TG_WHEEL_BUTTONS; i++) if(app.wheelCfg.button_act[i] == act) return i;
  return -1;
}

static void axisText(int axis, int dir, char* out, size_t size) {
  if(axis < 0) snprintf(out, size, "none");
  else snprintf(out, size, "axis %d%s", axis, dir > 0 ? " +" : dir < 0 ? " -" : "");
}

static void wheelItemText(int i, char* out, size_t size) {
  const TgWheelConfig* c = &app.wheelCfg;
  TgWheelInput in;
  readWheel(&in);
  char a[32];
  bool learning = menu.learn == i;
  switch(i) {
    case WI_NAME: snprintf(out, size, "Wheel: %s", app.wheel ? SDL_GetJoystickName(app.wheel) : app.wheelOn ? "none found" : "turn the racing wheel on first"); break;
    case WI_STEER: {
      float st = tg_wheel_steer(c, &in);
      axisText(c->steer_axis, c->steer_dir, a, sizeof a);
      if(learning) snprintf(out, size, "Steering           turn the wheel right (Esc: cancel)");
      else snprintf(out, size, "Steering           %-10s %+4d%%", a, (int) SDL_lroundf(st * 100));
      break;
    }
    case WI_GAS: case WI_BRAKE: {
      bool gas = i == WI_GAS;
      int axis = gas ? c->gas_axis : c->brake_axis, dir = gas ? c->gas_dir : c->brake_dir;
      float t = tg_wheel_pedal(c, &app.wheelState, &in, axis, dir);
      axisText(axis, dir, a, sizeof a);
      if(learning) snprintf(out, size, "%s floor the pedal (Esc: cancel)", gas ? "Gas pedal         " : "Brake pedal       ");
      else snprintf(out, size, "%s %-10s %3d%%", gas ? "Gas pedal         " : "Brake pedal       ", a, (int) SDL_lroundf(t * 100));
      break;
    }
    case WI_FULL: snprintf(out, size, "  Full lock at     %d%% of the turn", c->steer_full); break;
    case WI_DEAD: snprintf(out, size, "  Dead zone        %d%%", c->steer_dead); break;
    case WI_POINT: snprintf(out, size, "  Pedals press at  %d%%", c->pedal_point); break;
    case WI_SPRING: snprintf(out, size, "  Centring spring  %d%%%s", c->spring, app.wheel && !app.wheelHaptic ? " (no force feedback)" : ""); break;
    case WI_UP: case WI_DOWN: case WI_NITRO: {
      TgWheelAction act = i == WI_UP ? TG_WHEEL_ACT_SHIFT_UP : i == WI_DOWN ? TG_WHEEL_ACT_SHIFT_DOWN : TG_WHEEL_ACT_NITRO;
      const char* name = i == WI_UP ? (app.gameId == TG_GAME_TOPGEAR3000 ? "Next item         " : "Shift up          ")
                       : i == WI_DOWN ? (app.gameId == TG_GAME_TOPGEAR3000 ? "Previous item     " : "Shift down        ")
                       : (app.gameId == TG_GAME_TOPGEAR3000 ? "Fire / use item   " : "Nitro             ");
      int b = wheelActButton(act);
      if(learning) snprintf(out, size, "%s press a wheel button (Esc: cancel)", name);
      else if(b < 0) snprintf(out, size, "%s none", name);
      else snprintf(out, size, "%s button %d%s", name, b, in.button[b] ? "  (pressed)" : "");
      break;
    }
    case WI_BACK: snprintf(out, size, "Back"); break;
  }
}

// Left/right on the wheel page's numbers.
static void wheelAdjust(int i, int dir) {
  TgWheelConfig* c = &app.wheelCfg;
  int* v = i == WI_FULL ? &c->steer_full : i == WI_DEAD ? &c->steer_dead : i == WI_POINT ? &c->pedal_point : i == WI_SPRING ? &c->spring : NULL;
  if(v == NULL) return;
  int step = i == WI_DEAD ? 1 : 5;
  int lo = i == WI_SPRING ? 0 : i == WI_DEAD ? 0 : 5, hi = i == WI_DEAD ? 20 : 100;
  *v = SDL_clamp(*v + dir * step, lo, hi);
  if(c->steer_dead >= c->steer_full) c->steer_dead = c->steer_full - 1;
  if(i == WI_SPRING) setWheelSpring();
  saveWheelConfig();
}

// Learning an axis or button: what moved furthest, or the first new button.
static void wheelLearnPoll(void) {
  if(menu.learn < 0 || app.wheel == NULL) return;
  TgWheelInput in;
  readWheel(&in);
  TgWheelConfig* c = &app.wheelCfg;
  if(menu.learn == WI_STEER || menu.learn == WI_GAS || menu.learn == WI_BRAKE) {
    int best = -1, bestMove = 0;
    for(int i = 0; i < in.axes; i++) {
      int move = SDL_abs((int) in.axis[i] - menu.learnFrom.axis[i]);
      if(move > bestMove) { best = i; bestMove = move; }
    }
    // Steering: an eighth of the axis (about 110 degrees on a 900-degree wheel); pedals: most of their travel.
    int need = menu.learn == WI_STEER ? 8192 : 24000;
    if(best < 0 || bestMove < need) return;
    int dir = in.axis[best] > menu.learnFrom.axis[best] ? 1 : -1;
    if(menu.learn == WI_STEER) { c->steer_axis = best; c->steer_dir = dir; }
    else if(menu.learn == WI_GAS) { c->gas_axis = best; c->gas_dir = dir; }
    else { c->brake_axis = best; c->brake_dir = dir; }
    if(menu.learn != WI_STEER) {  // where the pedal rested
      app.wheelState.rest[best] = menu.learnFrom.axis[best];
      app.wheelState.rest_known[best] = true;
    }
  } else {
    int pressed = -1;
    for(int i = 0; i < TG_WHEEL_BUTTONS && pressed < 0; i++) if(in.button[i] && !menu.learnFrom.button[i]) pressed = i;
    if(pressed < 0) return;
    TgWheelAction act = menu.learn == WI_UP ? TG_WHEEL_ACT_SHIFT_UP : menu.learn == WI_DOWN ? TG_WHEEL_ACT_SHIFT_DOWN : TG_WHEEL_ACT_NITRO;
    for(int i = 0; i < TG_WHEEL_BUTTONS; i++) if(c->button_act[i] == act) c->button_act[i] = TG_WHEEL_ACT_NONE;
    c->button_act[pressed] = (uint8_t) act;
    c->button_snes[pressed] = 0;  // only that, from now on
  }
  menu.learn = -1;
  saveWheelConfig();
}

static void menuBack(void);

// Changes the selected item (dir: -1 left, +1 right or select).
static void menuActivate(int dir) {
  if(menu.page == 4) {
    if(menu.sel == WI_BACK) menuBack();
    else if(menu.sel >= WI_FULL && menu.sel <= WI_SPRING) wheelAdjust(menu.sel, dir < 0 ? -1 : 1);
    else if(menu.sel != WI_NAME && app.wheel) {
      menu.learn = menu.sel;
      readWheel(&menu.learnFrom);
    }
    return;
  }
  if(menu.page != 0) {
    if(menu.sel == BUTTON_COUNT) {
      menuBack();
    } else {
      menu.binding = menu.sel;
    }
    return;
  }
  bool locked = app.replaying;  // a replay sets the options that change the race
  switch(menu.sel) {
    case MI_RESUME: menu.open = false; break;
    case MI_ASPECT: app.aspect = (app.aspect + 1) % ASPECT_COUNT; updateTitle(); break;
    case MI_FILTER: app.filter = (FilterMode) ((app.filter + (dir < 0 ? FILTER_COUNT - 1 : 1)) % FILTER_COUNT); updateTitle(); break;
    case MI_INTEGER: app.integerScale = !app.integerScale; updateTitle(); break;
    case MI_FULLSCREEN: setFullscreen(!app.fullscreen); break;
    case MI_WIDE: if(!locked) setWide(!app.wide); break;
    case MI_FULLVIEW: if(!locked) stepFullView(); break;
    case MI_MAPPOS: app.mapTop = !app.mapTop; saveSettings(); break;
    case MI_SPEEDPOS: app.speedBottom = !app.speedBottom; saveSettings(); break;
    case MI_CAMERA: if(app.wideOk) { app.camSmooth = !app.camSmooth; updateTitle(); } break;
    case MI_SIDE: if(!locked) { app.sideBySide = !app.sideBySide; updateTitle(); } break;
    case MI_SMOOTH: if(!locked) setSmooth(!app.smooth); break;
    case MI_HIGHFPS: if(app.highFpsOk) setHighFps(!app.highFps); break;
    case MI_VSYNC: app.vsync = !app.vsync; saveSettings(); break;
    case MI_FAST: {
      int i = 0;
      while(i < FAST_SPEED_COUNT - 1 && kFastSpeeds[i] != app.fastSpeed) i++;
      app.fastSpeed = kFastSpeeds[(i + (dir < 0 ? FAST_SPEED_COUNT - 1 : 1)) % FAST_SPEED_COUNT];
      saveSettings();
      break;
    }
    case MI_GHOST: if(!locked) { app.ghost = !app.ghost; updateTitle(); } break;
    case MI_BEST: if(!locked && app.wideOk && app.gameId == TG_GAME_TOPGEAR) { app.bestTimes = !app.bestTimes; updateTitle(); } break;
    case MI_FUEL: if(!locked && app.wideOk) { app.infiniteFuel = !app.infiniteFuel; updateTitle(); } break;
    case MI_AUTOSAVE: app.autoSave = !app.autoSave; updateTitle(); break;
    case MI_RUMBLE: app.rumble = !app.rumble; updateTitle(); break;
    case MI_ANALOG: if(app.wideOk) { app.analogSteer = !app.analogSteer; saveSettings(); } break;
    case MI_WHEEL: setWheelOn(!app.wheelOn); saveSettings(); break;
    case MI_WHEELSET: menu.page = 4; menu.sel = WI_NAME; menu.learn = -1; break;
    case MI_MUSIC:
      if(app.keepMusicOk) {
        app.keepMusic = !app.keepMusic;
        tg_game_set_music_keep(app.game, app.keepMusic);
        updateTitle();
      }
      break;
    case MI_COLOUR: app.tvColour = !app.tvColour; uploadPicture(); updateTitle(); break;
    case MI_SWAP: {
      SDL_Gamepad* t = app.pads[0];
      app.pads[0] = app.pads[1];
      app.pads[1] = t;
      break;
    }
    case MI_KEYS: menu.page = 1; menu.sel = 0; break;
    case MI_KEYS2: menu.page = 3; menu.sel = 0; break;
    case MI_PADS: menu.page = 2; menu.sel = 0; break;
    case MI_RESET: app.resetRequested = true; menu.open = false; break;
    case MI_QUIT: menu.quit = true; break;
  }
}

static void menuBack(void) {
  if(menu.learn >= 0) menu.learn = -1;
  else if(menu.page == 4) {
    menu.page = 0;
    menu.sel = MI_WHEELSET;
  } else if(menu.binding >= 0) menu.binding = -1;
  else if(menu.page != 0) {
    menu.sel = menu.page == 1 ? MI_KEYS : menu.page == 3 ? MI_KEYS2 : MI_PADS;
    menu.page = 0;
  } else menu.open = false;
}

static void menuMove(int d) {
  int n = menuCount();
  menu.sel = (menu.sel + d + n) % n;
}

static void openMenu(void) {
  menu.open = true;
  menu.page = 0;
  menu.sel = MI_RESUME;
  menu.binding = -1;
  menu.learn = -1;
  menu.wheelHeld = 0xFFFF;  // buttons held as it opens don't count
  app.keys[1] = app.keys[2] = 0;
}

// A key while the menu is open.
static void menuKey(SDL_Keycode key) {
  if(menu.learn >= 0) {
    if(key == SDLK_ESCAPE || key == SDLK_BACKSPACE) menu.learn = -1;
    return;
  }
  if(menu.binding >= 0) {
    if(key == SDLK_ESCAPE) menu.binding = -1;
    else if(menu.page == 1 || menu.page == 3) {
      rebind(menu.binding, false, menu.page == 3 ? 2 : 1, (int) key);
      menu.binding = -1;
    }
    return;
  }
  switch(key) {
    case SDLK_UP: menuMove(-1); break;
    case SDLK_DOWN: menuMove(1); break;
    case SDLK_LEFT: if(menu.page == 0 || menu.page == 4) menuActivate(-1); break;
    case SDLK_RIGHT: case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: menuActivate(1); break;
    case SDLK_ESCAPE: case SDLK_BACKSPACE: menuBack(); break;
    case SDLK_TAB: menu.open = false; break;
    default: break;
  }
}

static void menuPadButton(SDL_GamepadButton b) {
  if(menu.learn >= 0) {
    if(b == SDL_GAMEPAD_BUTTON_EAST) menu.learn = -1;
    return;
  }
  if(menu.binding >= 0) {
    if(menu.page == 2 && b != SDL_GAMEPAD_BUTTON_GUIDE) {
      rebind(menu.binding, true, 1, (int) b);
      menu.binding = -1;
    }
    return;
  }
  switch(b) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: menuMove(-1); break;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: menuMove(1); break;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: if(menu.page == 0 || menu.page == 4) menuActivate(-1); break;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: case SDL_GAMEPAD_BUTTON_SOUTH: menuActivate(1); break;
    case SDL_GAMEPAD_BUTTON_EAST: menuBack(); break;
    case SDL_GAMEPAD_BUTTON_GUIDE: case SDL_GAMEPAD_BUTTON_START: menu.open = false; break;
    default: break;
  }
}

static bool menuOpen(void) { return menu.open; }

// The wheel works the menu too: its D-pad moves, B (cross) chooses, A (circle) goes back, and
// its menu button closes it. While it learns an axis or button, it only learns.
static void menuWheelPoll(void) {
  if(app.wheel == NULL) return;
  if(menu.learn >= 0) {
    wheelLearnPoll();
    menu.wheelHeld = 0xFFFF;
    return;
  }
  TgWheelInput in;
  readWheel(&in);
  uint16_t now = 0;
  for(int i = 0; i < TG_WHEEL_BUTTONS; i++) if(in.button[i]) now |= app.wheelCfg.button_snes[i] | (app.wheelCfg.button_act[i] == TG_WHEEL_ACT_MENU ? TG_BTN_START : 0);
  if(app.wheelCfg.hat_dpad) {
    if(in.hat & 1) now |= TG_BTN_UP;
    if(in.hat & 2) now |= TG_BTN_RIGHT;
    if(in.hat & 4) now |= TG_BTN_DOWN;
    if(in.hat & 8) now |= TG_BTN_LEFT;
  }
  uint16_t down = now & ~menu.wheelHeld;
  menu.wheelHeld = now;
  if(down & TG_BTN_UP) menuMove(-1);
  else if(down & TG_BTN_DOWN) menuMove(1);
  else if(down & TG_BTN_LEFT) { if(menu.page == 0 || menu.page == 4) menuActivate(-1); }
  else if(down & (TG_BTN_RIGHT | TG_BTN_B)) menuActivate(1);
  else if(down & TG_BTN_A) menuBack();
  else if(down & TG_BTN_START) menu.open = false;
}

static void drawMenu(void) {
  int outW, outH;
  SDL_GetCurrentRenderOutputSize(app.renderer, &outW, &outH);
  int lines = menuCount() + 4;
  float scale = SDL_max(1.0f, SDL_floorf(SDL_min(outH / (lines * 12.0f + 16), outW / 400.0f)));
  SDL_SetRenderScale(app.renderer, scale, scale);
  float w = outW / scale, h = outH / scale;
  SDL_SetRenderDrawBlendMode(app.renderer, SDL_BLENDMODE_BLEND);
  SDL_SetRenderDrawColor(app.renderer, 0, 0, 0, 200);
  SDL_FRect box = {0, 0, w, h};
  SDL_RenderFillRect(app.renderer, &box);
  float x = SDL_max(8.0f, (w - 50 * 8) / 2), y = SDL_max(8.0f, (h - lines * 12) / 2);
  const char* title = menu.page == 4 ? "RACING WHEEL (EXPERIMENTAL)" : menu.page == 0 ? "OPTIONS" : menu.page == 1 ? "PLAYER 1 KEYS" : menu.page == 3 ? "PLAYER 2 KEYS" : "GAMEPAD CONTROLS (BOTH PADS)";
  SDL_SetRenderDrawColor(app.renderer, 255, 210, 80, 255);
  SDL_RenderDebugText(app.renderer, x, y, title);
  y += 20;
  for(int i = 0; i < menuCount(); i++) {
    char text[160];
    if(menu.page == 0) {
      menuItemText(i, text, sizeof(text));
    } else if(menu.page == 4) {
      wheelItemText(i, text, sizeof(text));
    } else if(i == BUTTON_COUNT) {
      snprintf(text, sizeof(text), "Back");
    } else {
      char names[96];
      bindingNames(i, menu.page == 2, menu.page == 3 ? 2 : 1, names, sizeof(names));
      snprintf(text, sizeof(text), "%-7s %s", kButtonNames[i], menu.binding == i ? (menu.page != 2 ? "press a key (Esc: cancel)" : "press a button") : names);
    }
    bool sel = i == menu.sel;
    SDL_SetRenderDrawColor(app.renderer, sel ? 255 : 200, sel ? 255 : 200, sel ? 255 : 200, 255);
    SDL_RenderDebugText(app.renderer, x, y, sel ? ">" : " ");
    SDL_RenderDebugText(app.renderer, x + 16, y, text);
    y += 12;
  }
  y += 8;
  SDL_SetRenderDrawColor(app.renderer, 150, 150, 150, 255);
  SDL_RenderDebugText(app.renderer, x, y, menu.page == 0 ? "Up/Down choose, Enter or Left/Right change, Tab closes"
                                          : menu.page == 4 ? "Enter: learn it, Left/Right: change, Esc: back"
                                                           : "Enter: change, Esc: back");
  SDL_SetRenderDrawBlendMode(app.renderer, SDL_BLENDMODE_NONE);
  SDL_SetRenderScale(app.renderer, 1, 1);
}

// Fast forward is held: a FAST key or gamepad button.
static bool fastHeld(void) {
  if(menu.open) return false;
  uint16_t b = app.keys[1] | app.keys[2];
  for(int i = 0; i < bindingCount; i++) {
    if(!bindings[i].pad || bindings[i].button != BTN_FAST) continue;
    for(int p = 0; p < 2; p++) if(app.pads[p] && SDL_GetGamepadButton(app.pads[p], (SDL_GamepadButton) bindings[i].code)) b |= BTN_FAST;
  }
  return (b & BTN_FAST) != 0;
}

int main(int argc, char** argv) {
  SDL_SetAppMetadata("Top Gear", "0.1", "topgear-pc");
  if(!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Top Gear", SDL_GetError(), NULL);
    return 1;
  }

  // Remembered options first; the command line can turn more on.
  app.aspect = ASPECT_4_3;
  app.vsync = true;
  app.fastSpeed = 4;
  // Portable: kept next to topgear.exe (see paths.h).
  if(tg_data_dir()[0]) {
    tg_data_path(app.settingsPath, sizeof(app.settingsPath), "settings.txt");
    tg_data_path(app.progressPath, sizeof(app.progressPath), "progress.txt");
    tg_data_path(app.password2Path, sizeof(app.password2Path), "password2.txt");
    loadSettings();
    loadProgress();
    loadPassword2();
  }
  const char* romArg = NULL;
  const char* replayPath = NULL;
  const char* dspArg = NULL;
  bool record = true;
  bool original = false;
  for(int i = 1; i < argc; i++) {
    if(strcmp(argv[i], "--no-record") == 0) record = false;
    else if(strcmp(argv[i], "--original") == 0) original = true;
    else if(strcmp(argv[i], "--smooth") == 0) app.smooth = true;
    else if(strcmp(argv[i], "--rumble") == 0) app.rumble = true;
    else if(strcmp(argv[i], "--wheel") == 0) app.wheelOn = true;
    else if(strcmp(argv[i], "--keep-music") == 0) app.keepMusic = true;
    else if(strcmp(argv[i], "--smooth-scaling") == 0) {}  // removed; still accepted
    else if(strcmp(argv[i], "--full-view") == 0) app.fullView = true;
    else if(strcmp(argv[i], "--tall-road") == 0) app.tallRoad = app.tallRoad2 = true;
    else if(strcmp(argv[i], "--rival-view") == 0) app.rivalView = true;
    else if(strcmp(argv[i], "--map-top") == 0) app.mapTop = true;
    else if(strcmp(argv[i], "--smooth-camera") == 0) app.camSmooth = true;
    else if(strcmp(argv[i], "--speed-bottom") == 0) app.speedBottom = true;
    else if(strcmp(argv[i], "--wide") == 0) app.wide = true;
    else if(strcmp(argv[i], "--side-by-side") == 0) app.sideBySide = true;
    else if(strcmp(argv[i], "--ghost") == 0) app.ghost = true;
    else if(strcmp(argv[i], "--best-times") == 0) app.bestTimes = true;
    else if(strcmp(argv[i], "--infinite-fuel") == 0) app.infiniteFuel = true;
    else if(strcmp(argv[i], "--analog-steer") == 0) app.analogSteer = true;
    else if(strcmp(argv[i], "--auto-save") == 0) app.autoSave = true;
    else if(strcmp(argv[i], "--tv-colour") == 0) app.tvColour = true;
    else if(strcmp(argv[i], "--high-fps") == 0) app.highFps = app.smooth = true;
    else if(strcmp(argv[i], "--vsync") == 0) app.vsync = true;
    else if(strcmp(argv[i], "--no-vsync") == 0) app.vsync = false;
    else if(strcmp(argv[i], "--filter") == 0 && i + 1 < argc) {
      i++;
      for(int f = 0; f < FILTER_COUNT; f++) if(strcmp(argv[i], filterNames[f]) == 0) app.filter = f;
    }
    else if(strcmp(argv[i], "--replay") == 0 && i + 1 < argc) replayPath = argv[++i];
    else if(strcmp(argv[i], "--dsp") == 0 && i + 1 < argc) dspArg = argv[++i];
    else romArg = argv[i];
  }

  TgRom rom;
  char message[4096];
  if(!findRom(romArg, &rom, message, sizeof(message))) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Top Gear", message, NULL);
    SDL_Quit();
    return 1;
  }
  app.game = tg_game_create(&rom);
  if(app.game == NULL) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Top Gear", "Failed to start the game.", NULL);
    return 1;
  }
  if(rom.game == TG_GAME_TOPGEAR3000) loadDspFirmware(romArg, dspArg);
  // The translated C code runs the races; --original runs the game's own code throughout,
  // with its slowdown and loading pauses (recordings made that way can be checked call by
  // call: tg_headless --port verify).
  app.original = original;
  app.gameId = rom.game;
  app.plain = original || rom.game != TG_GAME_TOPGEAR;
  app.wideOk = !original;
  app.smoothOk = app.wideOk;
  app.highFpsOk = app.smoothOk && rom.game == TG_GAME_TOPGEAR;
  // Top Gear 3000 has no auto-save (its cartridge keeps the game) or side by side yet.
  app.extrasOk = app.wideOk && rom.game != TG_GAME_TOPGEAR3000;
  app.ghostOk = app.wideOk;
  // Sound only, so it's fine with recordings and --original alike.
  app.keepMusicOk = rom.game == TG_GAME_TOPGEAR2;
  tg_game_set_music_keep(app.game, app.keepMusic && app.keepMusicOk);
  // Top Gear 3000's C port is under way: its translated routines run, the rest is the original.
  tg_game_set_port_mode(app.game, original ? TG_PORT_OFF : TG_PORT_NATIVE);

  if(replayPath) {
    if(!tg_input_script_load(replayPath, &app.replay, message, sizeof(message))) {
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Top Gear", message, NULL);
      return 1;
    }
    app.replaying = true;
    record = false;
  }
  if(record) startRecording();
  // Ghost cars: the best race on each course, kept with the settings.
  // One file per game: Top Gear 2's courses are numbered differently.
  if(tg_data_path(app.ghostPath, sizeof(app.ghostPath),
                  app.gameId == TG_GAME_TOPGEAR2 ? "ghosts2.bin" : app.gameId == TG_GAME_TOPGEAR3000 ? "ghosts3.bin" : "ghosts.bin")) {
    if(app.ghostOk) tg_game_load_ghosts(app.game, app.ghostPath);
  }
  // Best times: Top Gear only (the sequels' preview screens have no record).
  if(app.gameId == TG_GAME_TOPGEAR && tg_data_path(app.bestTimesPath, sizeof(app.bestTimesPath), "best-times.txt")) {
    if(app.wideOk) tg_game_load_best_times(app.game, app.bestTimesPath);
  }

  loadControls();
  loadWheelConfig();
  app.wheelSpring = -1;
  attachVirtualWheel();
  if(!SDL_CreateWindowAndRenderer("Top Gear", app.wide ? 1366 : 1024, 768, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY, &app.window, &app.renderer)) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Top Gear", SDL_GetError(), NULL);
    return 1;
  }
  SDL_SetWindowMinimumSize(app.window, SNES_W, SNES_H);
  applyFullscreen();
  app.texture = SDL_CreateTexture(app.renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, TG_FB_WIDTH, TG_FB_HEIGHT);
  SDL_SetTextureScaleMode(app.texture, SDL_SCALEMODE_NEAREST);
  updateTitle();

  SDL_AudioSpec spec = {SDL_AUDIO_S16, 2, AUDIO_RATE};
  app.audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
  if(app.audio) SDL_ResumeAudioStreamDevice(app.audio);

  Uint64 next = SDL_GetTicksNS();
  double sampleAcc = 0;
  bool running = true;
  while(running) {
    SDL_Event e;
    while(SDL_PollEvent(&e)) {
      switch(e.type) {
        case SDL_EVENT_QUIT: running = false; break;
        case SDL_EVENT_GAMEPAD_ADDED: openPad(e.gdevice.which); break;
        case SDL_EVENT_GAMEPAD_REMOVED: closePad(e.gdevice.which); break;
        case SDL_EVENT_JOYSTICK_ADDED: openWheel(e.jdevice.which); break;
        case SDL_EVENT_JOYSTICK_REMOVED:
          if(app.wheel && SDL_GetJoystickID(app.wheel) == e.jdevice.which) closeWheel();
          break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
          if(menu.open) menuPadButton((SDL_GamepadButton) e.gbutton.button);
          else if(e.gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE) openMenu();
          break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP: {
          bool down = e.type == SDL_EVENT_KEY_DOWN;
          if(menu.open) {
            if(down) menuKey(e.key.key);
            break;
          }
          if(down && !e.key.repeat && e.key.key == SDLK_TAB) {
            openMenu();
            break;
          }
          if(down && !e.key.repeat) {
            if(e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT))) {
              setFullscreen(!app.fullscreen);
              break;
            }
            if(e.key.key == SDLK_ESCAPE && app.fullscreen) {
              setFullscreen(false);
              break;
            }
            if(e.key.key == SDLK_F2) { app.aspect = (app.aspect + 1) % ASPECT_COUNT; updateTitle(); break; }
            if(e.key.key == SDLK_F3) { app.integerScale = !app.integerScale; updateTitle(); break; }
            if(e.key.key == SDLK_F4) { app.filter = (app.filter + 1) % FILTER_COUNT; updateTitle(); break; }
            if(e.key.key == SDLK_F5) { app.resetRequested = true; break; }
            if(e.key.key == SDLK_F6 && (e.key.mod & SDL_KMOD_SHIFT) && app.highFpsOk) {
              // In-between frames need the race to move every frame: smooth motion comes on too.
              app.highFps = !app.highFps;
              if(app.highFps && !app.replaying) app.smooth = true;
              updateTitle();
              break;
            }
            if(e.key.key == SDLK_F6 && !app.replaying) {
              app.smooth = !app.smooth;
              if(!app.smooth) app.highFps = false;
              updateTitle();
              break;
            }
            if(e.key.key == SDLK_F8) { app.rumble = !app.rumble; updateTitle(); break; }
            if(e.key.key == SDLK_F9 && !app.replaying) {
              stepFullView();
              break;
            }
            if(e.key.key == SDLK_F12 && !app.replaying) { app.sideBySide = !app.sideBySide; updateTitle(); break; }
            if(e.key.key == SDLK_F1 && (e.key.mod & SDL_KMOD_SHIFT)) { app.autoSave = !app.autoSave; updateTitle(); break; }
            if(e.key.key == SDLK_F1 && !app.replaying) { app.ghost = !app.ghost; updateTitle(); break; }
            if(e.key.key == SDLK_F10 && !app.replaying) {
              app.wide = !app.wide;
              if(!app.fullscreen) {
                // A window gets the shape of the picture: 16:9 for widescreen, else 4:3.
                int w, h;
                SDL_GetWindowSize(app.window, &w, &h);
                SDL_SetWindowSize(app.window, app.wide ? h * 16 / 9 : h * 4 / 3, h);
              }
              updateTitle();
              break;
            }
          }
          for(int p = 1; p <= 2; p++) {
            uint16_t button = keyToButton(e.key.key, p);
            if(button && !(e.key.mod & SDL_KMOD_ALT)) {
              if(down) app.keys[p] |= button;
              else app.keys[p] &= ~button;
            }
          }
          break;
        }
      }
    }

    if(menu.quit) break;
    if(app.vsync != app.vsyncNow) {
      // VSync only changes when pictures are shown; the game keeps its own 60 Hz clock below.
      SDL_SetRenderVSync(app.renderer, app.vsync ? 1 : 0);
      app.vsyncNow = app.vsync;
    }
    Uint64 now = SDL_GetTicksNS();
    if(menu.open) {
      // The game waits; the picture stays, with the menu over it.
      menuWheelPoll();
      present();
      if(!app.vsyncNow) SDL_DelayPrecise((Uint64) FRAME_NS);
      next = SDL_GetTicksNS();
      continue;
    }
    if(now - next > (Uint64) (FRAME_NS * 8) && now > next) next = now;  // resync after a stall
    bool highFps = app.highFps && app.highFpsOk;
    if(fastHeld()) {
      // Fast forward: each frame of time runs several frames of the game; the sound of the
      // last of them is played, at its own pitch (so it skips rather than squeaks).
      // Pictures are those of whole frames (no in-between pictures).
      if(now >= next) {
        for(int k = 0; k < 4 && now >= next; k++) {
          sampleAcc += AUDIO_RATE * FRAME_NS / 1e9;
          int samples = (int) sampleAcc;
          sampleAcc -= samples;
          for(int f = 1; f < app.fastSpeed; f++) runFrame(-1);
          runFrame(samples);
          next += (Uint64) FRAME_NS;
          now = SDL_GetTicksNS();
        }
        present();
      } else {
        SDL_DelayPrecise(next - now);
      }
    } else if(highFps) {
      // A picture every refresh of the display (with vsync), or as fast as they can be drawn.
      // Every frame due runs, so the game keeps its pace when pictures take longer than a
      // frame to draw.
      for(int k = 0; k < 4 && now >= next; k++) {
        sampleAcc += AUDIO_RATE * FRAME_NS / 1e9;
        int samples = (int) sampleAcc;
        sampleAcc -= samples;
        runFrame(samples);
        next += (Uint64) FRAME_NS;
        now = SDL_GetTicksNS();
      }
      // The picture between the last two frames, as far on as the time since the last.
      double t = 1.0 - (double) (next > now ? next - now : 0) / FRAME_NS;
      if(tg_game_interp(app.game, (float) t)) uploadPicture();
      present();
    } else if(now >= next) {
      // As above: frames that are late run before the next picture.
      for(int k = 0; k < 4 && now >= next; k++) {
        sampleAcc += AUDIO_RATE * FRAME_NS / 1e9;
        int samples = (int) sampleAcc;
        sampleAcc -= samples;
        runFrame(samples);
        next += (Uint64) FRAME_NS;
        now = SDL_GetTicksNS();
      }
      present();
    } else {
      SDL_DelayPrecise(next - now);
    }
  }

  stopRecording();
  tg_input_script_free(&app.replay);
  tg_game_destroy(app.game);
  tg_rom_free(&rom);
  for(int i = 0; i < 2; i++) if(app.pads[i]) SDL_CloseGamepad(app.pads[i]);
  closeWheel();
  if(app.audio) SDL_DestroyAudioStream(app.audio);
  SDL_DestroyTexture(app.texture);
  SDL_DestroyRenderer(app.renderer);
  SDL_DestroyWindow(app.window);
  SDL_Quit();
  return 0;
}
