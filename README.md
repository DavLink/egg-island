<p align="center"><img src="egg.svg" width="128" alt="Egg Island"></p>

# Egg Island

[![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-support-FF5E5B?logo=ko-fi&logoColor=white)](https://ko-fi.com/davlink)

**A PC port of the NES game *Adventure Island II*.** It plays exactly like the original and adds widescreen, a launcher with settings, save states, gamepad support and optional gameplay changes.

Egg Island is built by **static recompilation**: the game's 6502 code is translated into C and runs on a small NES hardware layer (CPU, MMC3, PPU, APU).

> **No game data is included.** This repository and the downloads contain no ROM, graphics, music, levels or game code. You need your own legally obtained *Adventure Island II* (NES, USA) ROM.

## Download and play

1. Download `EggIsland-<version>-windows-x64.zip` from [Releases](../../releases) and unzip it anywhere.
2. Start **`EggIsland.exe`**.
3. The first time, choose your ROM, or drop it on the window. It's remembered in `egg_island.ini`.
4. Press **Play**. **Esc** pauses and opens the menu.

`EggIsland-NoMenu.exe` is a single-file alternative: no launcher, no gamepad, no other files needed.

## Features

- **Faithful.** Gameplay is checked against a reference NES interpreter at every frame checkpoint. With the extras off, the game runs exactly as on the console.
- **Widescreen (F8, 384×240).** It shows 64 more pixels on each side, drawn from the level data. Enemies and items spawn early enough to slide in, and the busier screens get extra CPU time, so nothing slows down.
- **Launcher and pause menu.** All the settings are in one place, they apply immediately and they're saved.
- **Save states.** F5 saves, F9 loads.
- **No sprite flicker.** The original 8-sprites-per-line limit is off by default (F7 turns it back on).
- **Accurate sound.** NES-style mixing with the console's output filters.
- **Gamepad and key remapping.**

## Settings

The launcher and the Esc menu have the same tabs:

| Tab | What's there |
|---|---|
| **General** | Widescreen, window size (2×/3×/4×/fullscreen), pixel scaling (sharp/stretch/smooth), VSync, sound, volume, sprite flicker |
| **Gameplay** | Optional changes, all off by default: infinite energy, infinite lives, large inventory (up to 99 of each item), start with 9 of each item |
| **Experimental** | **Visit every stage:** the boss runs away on the island map until its stage is the last one left, so one run plays all 80 stages, and warp keys give a 1-up instead of skipping an island. **Skip the egg room:** go straight to the map, taking egg 1–8 or a random one. |
| **Controls** | Key remapping and hotkeys |

Settings are saved in `egg_island.cfg` (`egg_island.cfg.example` shows the format).

## Controls

| Key | Action |
|---|---|
| W A S D / arrows | D-pad |
| K | A (jump) |
| L | B (attack) |
| Enter | Start |
| Right Shift | Select |
| F5 / F9 | Save / load state |
| F8 | Widescreen |
| F7 | Sprite flicker (original 8-per-line limit) |
| F11 | Fullscreen |
| F2 | Reset |
| Esc | Pause menu (NoMenu build: quit) |

**Gamepad:** D-pad or left stick; A/B = jump, X/Y = attack; Start; Back = Select. Guide, or Back + Start, opens the pause menu.

## Troubleshooting

Start `EggIsland.exe --debug` to write `egg_debug.log` next to it. F12 then saves the last frames as images in `egg_debug_frames/`. Attach both when you report a graphics or speed problem.

## Build from source

The source build recompiles the game's code from your ROM into native C. It needs Python 3 and [zig](https://ziglang.org) (`winget install zig.zig`).

```sh
python -I build.py path/to/your_rom.nes --get-sdl --verify
build/EggIsland.exe path/to/your_rom.nes
```

- `--get-sdl` downloads SDL2 once from the official libsdl-org release into `third_party/`.
- `--verify` runs the recompiled core and the reference interpreter side by side and compares them.
- `--release --version X.Y.Z` builds the downloadable zip without a ROM: interpreter front ends with no game code.
- On Linux and macOS the SDL front end builds with `sdl2-config`.

Everything generated from your ROM (`gen/`, `build/`, `out/`) stays on your machine and is ignored by git.

| Output | What it is |
|---|---|
| `build/EggIsland.exe` + `SDL2.dll` | Main front end: launcher, gamepad, fullscreen |
| `build/EggIsland-NoMenu.exe` | Plain Win32 front end, no dependencies |
| `build/headless_recomp.exe` / `headless.exe` | Recompiled core / reference interpreter without a window (testing) |
| `dist/EggIsland-X.Y.Z-windows-x64.zip` | Release build (`--release`) |

## How it works

| File | Role |
|---|---|
| `build.py` | Builds everything, from your ROM or (`--release`) without one |
| `recomp.py` | Traces the game's code (with `dis6502.py`, `build_disasm.py`, `symbols.txt`) and writes C. Code it can't reach falls back to the interpreter. |
| `nes.h`, `nes.c` | Machine state, memory map, MMC3, scanline PPU, frame loop, save states |
| `cpu.c`, `cpu_ops.h` | 6502 interpreter: the reference the recompiled code is checked against |
| `apu.c` | Sound |
| `widescreen.c` | The extra columns: drawn line by line from the level data, with objects, camera locks and section walls |
| `ws_patches.txt`, `ws_hooks.c` | Widescreen and gameplay options, applied by game address: changed operands and hooks into the game's own routines, used by both cores |
| `menu.c` | Launcher and pause menu |
| `game_ram.h` | Names for the game RAM the port reads |
| `oracle.c` | Checks replacement routines against the original on a copy of the machine |
| `play_sdl.c`, `play_win32.c` | Front ends |
| `headless.c`, `coverage.py` | Testing: no window; both cores compared over every area and many special states |

## Support

Egg Island is free. If you enjoy it, you can buy me a coffee on [Ko-fi](https://ko-fi.com/davlink).

## License

Egg Island's own code is licensed under the **GNU GPL v3.0** (`LICENSE`). It grants no rights to *Adventure Island II* or any part of it.

## Legal

- Egg Island is an unofficial fan project, not affiliated with or endorsed by the owners of *Adventure Island II*.
- All trademarks belong to their respective owners. The game's name is used only to say which ROM the port needs.
- Please don't open issues or pull requests that contain ROM data or links to ROMs.
