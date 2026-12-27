<h1 align="center">Top Gear PC</h1>

<p align="center">Faithful PC decomps of the SNES racers Top Gear (1992), Top Gear 2 (1993) and Top Gear 3000 (1995), with optional widescreen, smooth motion, ghost cars and more.<br>Made by Vibe Slop Studios.</p>

<p align="center">
  <a href="https://github.com/thebradshaw/topgear-pc/releases/latest/download/topgear-pc-windows-x64.zip"><img alt="Download for Windows" src="https://img.shields.io/badge/Download-Windows%20(x64)-e8562a?style=for-the-badge&logo=windows&logoColor=white" height="44"></a>
  &nbsp;
  <a href="https://github.com/thebradshaw/topgear-pc/releases/latest/download/topgear-pc-linux-x64.tar.gz"><img alt="Download for Linux (experimental)" src="https://img.shields.io/badge/Download-Linux%20(experimental)-555555?style=for-the-badge&logo=linux&logoColor=white" height="44"></a>
</p>
<p align="center"><a href="https://quiverlauncher.com/apps/top-gear-top-gear-for-windows"><img alt="Top Gear PC is available on Quiver Launcher" src="docs/quiver-launcher.png" height="56"></a></p>
<p align="center"><a href="https://github.com/thebradshaw/topgear-pc/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/thebradshaw/topgear-pc?label=latest%20release&style=flat-square"></a></p>

<p align="center"><img alt="Widescreen with the full-screen 1-player view, on the starting grid" src="docs/screenshots/grid-widescreen.png" width="820"></p>

**To play:** download, unzip, run `topgear-launcher`, choose your ROMs, set the options and press Start. Each game has its own page in the launcher, and you only need the ROMs for the games you want to play.

**You need your own ROMs.** No ROMs are in this repository or its downloads: each game's graphics, sound and music come from your own copy. The games' code is rewritten in C here and runs only alongside unmodified USA ROMs:

| Game | File | Size | SHA-256 |
|---|---|---|---|
| Top Gear | `Top Gear (USA).sfc` | 524,288 bytes | `ca9889f17f184b3d99a2eaaa82af73e366f03ed00313fdd369e5e023b208e788` |
| Top Gear 2 | `Top Gear 2 (USA).sfc` | 1,048,576 bytes | `76b2702c4be8b668c1017f2817c280283c275eaa41535bf6ffa2b8d2220b68c6` |
| Top Gear 3000 | `Top Gear 3000 (USA).sfc` | 1,048,576 bytes | `6be49983976564f1fd9eff2f14f5bb41d3a0ff48573e39318088ecce286aca62` |
| Optional: Top Gear 3000's DSP-4 chip firmware | `dsp4.bin` | 8,192 bytes | `752d03b2d74441e430b7f713001fa241f8bbcfc1a0d890ed4143f174dbe031da` |

A 512-byte copier header on a ROM is removed automatically. Top Gear 3000's cartridge has a DSP-4 chip, which is built in (done in C), so its ROM is enough. If you have that chip's firmware, dumped from your own cartridge, the chip runs from it instead.

A fan project, not affiliated with or endorsed by Kemco, Gremlin Graphics, Gremlin Interactive or Nintendo. Top Gear is a trademark of its owners.

The downloads above are always the latest release; older ones are on the [releases page](../../releases). The Linux build is new and untested on real machines, so it may not be stable.

| | |
|---|---|
| ![The game in a window on Windows, widescreen and full view on](docs/screenshots/window.png) | ![The launcher: a page for each game, its files and options, then Start](docs/screenshots/launcher.png) |
| Widescreen and full view, in a window | The launcher |

![Widescreen on the open road](docs/screenshots/road-widescreen.png)

| | |
|---|---|
| ![Top Gear 2 in widescreen](docs/screenshots/topgear2-widescreen.png) | ![Top Gear 3000 in widescreen, at the start](docs/screenshots/topgear3000-widescreen.png) |
| Top Gear 2, widescreen | Top Gear 3000, widescreen |

<p align="center"><a href="https://buymeacoffee.com/chrisbradshaw"><img alt="Buy me a coffee" src="docs/coffee.svg" width="400"></a></p>

## Status

Version 2.0. All three games run as translated C: their races, menus and screens. Only the hardware handshakes (start-up, the sound program's upload, the interrupt entry points) and the SNES sound chip stay on the embedded reference emulator ([LakeSnes](https://github.com/angelo-wf/LakeSnes), MIT), which also checks the C code call by call against the original. Top Gear 3000's DSP-4 chip is done in C as well.

The C races drop the original's slowdown and loading pauses: a race updates every three frames, the original's normal pace, and loads at once. Run `topgear.exe --original` to play the game's own code throughout, slowdown included (the extras are off that way).

## Playing

Open `topgear-launcher.exe`, choose your ROM, set the options and press Start. The launcher has a page for each game (Top Gear, Top Gear 2 and Top Gear 3000). Any of those files chosen or dropped on the window is recognised and goes to its game's page, and files sitting next to the launcher or in a `roms` folder beside it are found on their own, whatever they are called (they are recognised by their SHA-256 checksum, so the file picker is only needed for ROMs kept elsewhere). It works with a mouse, the keyboard or a gamepad (D-pad to choose, A to change, L/R to switch games, Start to play), remembers the files, and keeps the options in the same `settings.txt` as the game, so the options menu (Tab) in the game still changes them. Each page shows only the options that game supports. The launcher speaks English or Brazilian Portuguese: click the US or Brazilian flag at the top right (or press Y on a gamepad, or L on the keyboard). The choice is remembered, and the first time it follows your computer's language.

You can also skip the launcher: put `Top Gear (USA).sfc` next to `topgear.exe` or in its `roms` folder, or drag a ROM onto `topgear.exe` (or give its path on the command line). Top Gear 3000 uses a `dsp4.bin` next to the ROM or `topgear.exe` (or given with `--dsp <file>`) if there is one, else the built-in chip.

| Action | Keyboard | Gamepad |
|---|---|---|
| D-pad | Arrow keys | D-pad or left stick |
| B / A / Y / X | Z / X / A / S | South / East / West / North |
| L / R | Q / W | Shoulders or triggers |
| Start / Select | Enter / Right Shift | Start / Back |

The first gamepad is player 1 and the second is player 2 (the options menu can swap them). Player 2 can also use the keyboard once you give them keys in the options menu. Controls are kept in `controls.txt` next to `topgear.exe` (written with these defaults on first run).

| Key | Function |
|---|---|
| Tab (or a gamepad's guide button) | Options menu: every option below, controls for both players on the keyboard and for gamepads (press the new key or button), swapping which gamepad is player 1, colours as a TV showed them instead of exact (also `--tv-colour`), VSync (waits for the display's refresh so pictures never tear; on by default, `--no-vsync` turns it off; the game runs at the same speed either way), reset and quit. The game waits while it is open |
| F11 or Alt+Enter | Fullscreen |
| Esc | Leave fullscreen |
| F2 | Aspect: 4:3 TV or 8:7 square pixels |
| F3 | Integer scaling |
| F4 | Display filter: sharp pixels, sharp-bilinear (smooth edges without uneven pixels) or scanlines (also `--filter sharp-bilinear` or `--filter scanlines`) |
| F5 | Reset |
| Backspace (hold), or a gamepad's right stick click | Fast forward: the game runs 4 times as fast while held, sound included (it skips rather than going high-pitched). The speed (2x, 3x, 4x, 6x or 8x) is in the options menu (Tab); the key and button can be changed there too, or in `controls.txt` (`FAST key ...`, `FAST pad ...`). Recordings and replays are unaffected |
| F6 | Smooth motion: the race updates every frame instead of every third (every second frame in Top Gear 3000, whose own code can't go faster) (off by default; also `--smooth`) |
| Shift+F6 | High frame rate: on a 120 Hz or faster display, extra pictures are drawn between the game's frames, so the road, cars and roadside objects move smoothly at the display's rate (the game itself still runs at 60 frames a second). Turns on smooth motion too. With VSync on it draws one picture per refresh; with VSync off, as many as it can. Top Gear only (off by default; also `--high-fps`) |
| F8 | Controller rumble when your car hits something and when nitro fires (off by default; also `--rumble`) |
| F9 | Full-screen view (Top Gear; the sequels' 1-player view is already full screen): in 1-player races your view fills the whole screen instead of sharing it with the computer's. The horizon stays low and the road flat, as in the original. Press F9 again for a tall road that fills more of the screen, again for the rival view (your view over the top three quarters and your computer rival's below it, with its speed and position), and again to turn it off (off by default; also `--full-view`, `--tall-road`, `--rival-view`). The same road height is used by side by side. In the options menu (Tab) you can put the map at the top or bottom left, and the speedometer and timer at the top or bottom right (`--map-top`, `--speed-bottom`) |
| F10 | Widescreen: races are drawn as wide as the window (up to 21:9), with the road, scenery and roadside objects carrying on past the original edges and the HUD moved out to the sides; menus get black borders. In a window it also switches the window between 16:9 and 4:3 (off by default; also `--wide`) |
| F12 | Side by side (Top Gear and Top Gear 2): in 2-player races with widescreen on, the two views sit next to each other, each the full height of the screen, instead of one above the other (off by default; also `--side-by-side`) |
| Shift+F1 | Auto-save (Top Gear and Top Gear 2; Top Gear 3000's cartridge saves the game itself): in Top Gear the countries you have reached at each skill level are remembered, and in Top Gear 2 your last password is, so you don't need passwords after restarting (off by default; also `--auto-save`). Kept in `progress.txt` and `password2.txt` in the settings folder |
| Tab menu | Keep music whole (Top Gear 2): in the original, sound effects take over voices of the music, which drop out until their next note. This runs a second copy of the sound chip that plays only the music and mixes the effects in from the real one, so the music plays on under them (off by default; also `--keep-music`) |
| Tab menu | Camera smoothing (all three games): on hilly tracks the horizon moves gently, by about half as much, instead of jumping a few rows at a time. Your car stays where it is; the road ahead is drawn a little taller or shorter to fit. In Top Gear it works in the full-screen view (most noticeable with the tall road); in Top Gear 2 and 3000, in 1-player races, with or without the tall road. Not available with `--original` (off by default; also `--smooth-camera`) |
| Tab menu | Analog steering (all three games): the car turns by as much as you turn the wheel or push a gamepad's left stick, instead of the original's all-or-nothing left and right. Pushed all the way, it steers exactly like the button. Not available with `--original` (off by default; also `--analog-steer`) |
| Tab menu | Racing wheel (experimental, all three games): a Logitech G29 through DirectInput, or a similar wheel, drives player 1. See below (off by default; also `--wheel`) |
| Tab menu | Infinite fuel (cheat, all three games): your car never uses fuel, so you never have to stop in the pits. The tank stays as full as it started, and computer cars use fuel as usual. Not available with `--original` (off by default; also `--infinite-fuel`) |
| F1 | Ghost car: in 1-player races, your best finished race on each course is replayed as a see-through car you can race against. Best races are saved as `ghosts.bin`, `ghosts2.bin` and `ghosts3.bin` (one for each game) next to `topgear.exe` as soon as you set one (off by default; also `--ghost`) |
| Tab menu | Your best times (Top Gear): the LAP RECORD on the course preview shows your own best finishing time on that course instead of the game's fixed record, or NONE if you haven't finished a race there yet. Times from every race you finish (either player in 2-player races) count, with the option on or off, and so does your best ghost race. Kept in `best-times.txt` next to `topgear.exe`. Not available with `--original` (off by default; also `--best-times`) |

Your choices for these keys are remembered between sessions in `settings.txt` next to `topgear.exe`.

**Portable:** everything the launcher and game write (`settings.txt`, `launcher.txt`, `progress.txt`, `password2.txt`, ghosts, `best-times.txt`, `controls.txt`, `wheel.txt`, `recordings/`) stays in the game folder, so the folder can be copied to another PC or a USB stick as is. ROMs inside the folder are remembered by relative path. Files an older version left in `%APPDATA%\topgear-pc\Top Gear` are moved over the first time. Only if the game folder can't be written to (for example under Program Files) does it fall back to that AppData folder.

### Racing wheel (experimental)

Turn on *Racing wheel* in the launcher (or the Tab menu) to play with a Logitech G29 (DirectInput) or a similar wheel. It is written to work with a G29 but **has not been tried on a real wheel yet**, so expect rough edges and please report how it goes.

- The SNES games only know buttons, so the wheel presses LEFT or RIGHT for a share of the time that grows with how far you turn it (full lock holds it down). With *Analog steering* on, the wheel's angle goes straight to the game's own steering instead, so a quarter turn holds a quarter of full lock. The pedals hold the game's accelerate and brake buttons once pressed past a point, the paddles change gear (Top Gear 3000: choose the item) and R2 or L2 fire the nitro (Top Gear 3000: use the item). These follow whatever control type you choose in the game.
- The wheel's D-pad, cross (B), circle (A), square (Y), triangle (X), Share (Select) and Options (Start) work as SNES buttons, so you can get through the menus without the keyboard. The PS button opens the options menu.
- *Racing wheel set-up* in the Tab menu shows what the wheel reads and finds the steering axis, each pedal and the buttons for you: choose one and turn, press or push it. It also sets how far the wheel turns for full lock, the dead zone, how far the pedals go down before they count and the strength of the centring spring (the G29 has no spring of its own when a game uses force feedback; the spring and rumble need Logitech G HUB installed). Rumble (F8) knocks the wheel too.
- The set-up is kept in `wheel.txt` next to `topgear.exe`; delete it to get the defaults back. Combined pedals (one axis for both) work once the set-up page has found them.

## Recordings

Each session writes to `recordings/` next to `topgear.exe`:

- `session-<date>.txt`: every button change from power-on. Replaying one reproduces the session exactly (`tg_headless --input <file>`, or `topgear --replay <file>`), so recordings become regression tests.
- `coverage.tgcov`: which parts of the ROM ran or were read, accumulated across sessions. It guides the disassembly.

Run with `--no-record` to turn this off. Sessions played with `--original` can be checked call by call (`tg_headless --port verify`), so they make the best test recordings.

## Disassembly

`tools/disasm.py` turns your ROM into ca65 assembly, using the recorded coverage (`disasm/coverage.tgcov`, and `disasm/topgear2/` and `disasm/topgear3000/` for the sequels) to tell code from data and to know the register widths each instruction ran with. Names and comments live in `disasm/symbols.txt`. The generated assembly comes from your ROM, so it stays local and is never committed. `tools/check_disasm.py` reassembles it and checks the ROM comes out byte-identical; with `TG_TEST_ROM` set this runs as the `disasm_roundtrip` test (needs Python 3 and cc65).

## Building

Needs CMake 3.20+. SDL3 is downloaded and linked statically, so `topgear.exe` has no DLL dependencies.

Windows (Visual Studio 2022 or newer, run from a Developer Command Prompt):

```
cmake -S . -B build -A x64
cmake --build build --config Release
```

Cross-compiling for Windows from Linux (MinGW-w64):

```
cmake -S . -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake
cmake --build build-win
```

## Tests

`ctest --test-dir build` runs the ROM-free tests. Pass your ROMs (and, optionally, Top Gear 3000's firmware) to enable the ROM tests: recorded races, menus and attract-mode runs whose RAM and picture hashes are pinned, played through the C code and checked against the original:

```
cmake -S . -B build -DTG_TEST_ROM="C:/path/to/Top Gear (USA).sfc" -DTG2_TEST_ROM="C:/path/to/Top Gear 2 (USA).sfc" -DTG3_TEST_ROM="C:/path/to/Top Gear 3000 (USA).sfc" -DTG3_TEST_DSP="C:/path/to/dsp4.bin"
ctest --test-dir build -C Release --output-on-failure
```

`tg_headless` runs the game without a window, with optional scripted input (`tools/tg_headless.c` explains the format), screenshots and hash checks.

## Layout

| Path | Contents |
|---|---|
| `src/game.c` | The game as the frontend sees it |
| `src/port/`, `src/port2/`, `src/port3/` | The translated C of Top Gear, Top Gear 2 and Top Gear 3000 |
| `src/lockstep.c` | Runs the C code in place of the original's routines and checks it call by call |
| `src/launcher.c` | The launcher |
| `src/main.c` | SDL3 frontend: window, fullscreen, scaling, input, audio |
| `src/wheel.c` | Racing wheel (experimental): steering, pedals and paddles into each game's buttons |
| `src/rom.c` | Loads and verifies your ROM |
| `third_party/lakesnes` | Reference emulator (MIT, see its LICENSE.txt; the rest of the code is GPL v3, see LICENSE) |
| `src/coverage.c` | Execution and data coverage of the original ROM |
| `tools/tg_headless.c` | Headless runner for tests and investigation |
| `tools/covstat.py` | Summarises a coverage file |
| `tools/disasm.py` | Coverage-driven disassembler (ca65 output) |
| `tools/covmerge.py` | Merges coverage files, e.g. from your play sessions |
| `tests/inputs/` | Input recordings replayed by the regression tests |
| `disasm/` | Symbols and accumulated coverage (no ROM content) |
| `tests/` | Tests |

## License

Top Gear PC's own code, tools, notes and test recordings are free software under the [GNU General Public License, version 3](LICENSE) (GPL-3.0-only). You may share and change them under its terms; anything you distribute that is built from them must also be under GPL v3, with its source available.

Not covered by the GPL:

- **The games themselves.** Top Gear, Top Gear 2 and Top Gear 3000, their ROMs, graphics, music, sound, text and names, and the DSP-4 chip firmware belong to their owners. None of them are in this repository or its downloads, and nothing here grants any rights to them. You need your own copies.
- **Artwork taken from the games or their boxes**: the launcher logos (`assets/logo.bmp`, `assets/logo2.bmp`, `assets/logo3.bmp`), the launcher icon (`assets/launcher-icon.ico`) and the screenshots in `docs/screenshots/`. They are included only to identify the games, and stay the property of their owners.
- **Bundled third-party code**, which keeps its own licence (all GPL v3 compatible):
  - [LakeSnes](https://github.com/angelo-wf/LakeSnes) in `third_party/lakesnes`: MIT, see its `LICENSE.txt`.
  - [SDL3](https://libsdl.org), downloaded at build time and linked into the programs: zlib licence.

The release downloads carry the GPL in `LICENSE.txt` and the third-party licences in `licenses/`.
