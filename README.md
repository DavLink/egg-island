# Egg Island

Egg Island is a PC port of the NES game *Adventure Island II*, built by **static recompilation**. At build time a recompiler translates the game's 6502 code, read from **your own ROM file**, into C. The C runs on a small NES hardware layer (CPU, MMC3, PPU, APU) and compiles into a native Windows (or SDL2) program.

**This repository contains no game data.** There is no ROM, no graphics, no music, no level data and no code taken from the game. You need your own legally obtained *Adventure Island II* (NES, USA) ROM. Everything generated from it (`gen/`, `build/`, `out/`) stays on your machine and is ignored by git.

## Download and play

1. Download `EggIsland-<version>-windows-x64.zip` from the Releases page and unzip it anywhere.
2. Start `egg_island_sdl.exe` (gamepad, fullscreen, key remapping) or `egg_island.exe` (no extra files).
3. The first time, pick your ROM. It is remembered in `egg_island.ini` next to the programs.

The release contains no game code. The programs read the 6502 code from your ROM when they start and run it on the port's NES interpreter, the same interpreter the recompiled build is verified against, so gameplay is identical. It is built without any ROM present (`python -I build.py --release --version X.Y.Z`).

## Features

- **Exact gameplay:** the recompiled code is checked against a reference interpreter at every frame checkpoint.
- **Accurate audio:** NES-style mixing with the console's output filters.
- **Save states:** F5 saves, F9 loads.
- **Optional widescreen (F8, 384×240):** the sides are drawn from the level data. Objects spawn early enough to slide in from the sides, the edges of the original picture are cleaned up, and extra CPU time keeps the busier screens from slowing down. With widescreen off the game runs exactly as on the console.
- **Option to remove the 8-sprites-per-line flicker:** F7.
- **Gamepad support and key remapping:** SDL build.

## Build from source

The source build recompiles the game's code from your ROM into native code. Needs Python 3 and [zig](https://ziglang.org) (`winget install zig.zig`).

```sh
python -I build.py path/to/your_rom.nes --get-sdl --verify
```

- `--get-sdl` downloads the SDL2 development package once from the official libsdl-org release into `third_party/`.
- `--verify` runs the recompiled core and the reference interpreter side by side and compares them.
- On Linux and macOS the SDL front end builds with `sdl2-config`.

**What gets built:**

| Executable | What it is |
|---|---|
| `build/egg_island_sdl.exe` + `SDL2.dll` | Main front end: gamepad, key config, fullscreen |
| `build/egg_island.exe` | Plain Win32 front end, no dependencies. Without a ROM argument it asks for the file. |
| `dist/EggIsland-X.Y.Z-windows-x64.zip` | With `--release`: the distributable interpreter build, made without a ROM |
| `build/headless_recomp.exe` | Recompiled core without a window (testing) |
| `build/headless.exe` | Reference interpreter (testing) |

```sh
build/egg_island_sdl.exe path/to/your_rom.nes
```

## Controls

| Key | Action |
|---|---|
| W A S D (or arrows) | D-pad |
| K | A (jump) |
| L | B (attack) |
| Enter | Start |
| Right Shift | Select |
| F5 / F9 | Save / load state |
| F7 | Toggle the original 8-sprites-per-line limit |
| F8 | Widescreen |
| F11 | Fullscreen (SDL build) |
| F2 | Reset |
| Esc | Quit |

- **Gamepad (SDL build):** D-pad or left stick; A/B = jump, X/Y = attack; Start; Back = Select.
- **Remapping keys:** copy `egg_island.cfg.example` to `egg_island.cfg`.

## How it works

| File | Role |
|---|---|
| `recomp.py` | Traces the game's code (with `dis6502.py` and `build_disasm.py`) and writes one C function per bank. Code it can't reach falls back to the interpreter one instruction at a time. |
| `cpu.c`, `nes.c`, `apu.c` | The NES hardware layer: interpreter, memory map and MMC3, scanline PPU, APU |
| `widescreen.c` | Draws the extra columns line by line from the level data, with the live palettes and tile banks |
| `ws_patches.txt`, `ws_hooks.c` | Widescreen adjustments by address (applied by both the recompiled code and the interpreter): wider spawn and despawn distances, the fruit reveal point, and object recording for the side areas. They only change a few numbers or call the game's own routines. |
| `oracle.c` | Infrastructure for checking replacement routines against the original on a copy of the machine |
| `coverage.py` | Runs every area and many special states on both cores and compares them |
| `play_win32.c`, `play_sdl.c`, `headless.c` | Front ends |

## License

Egg Island's own code is licensed under the **GNU General Public License v3.0** (`LICENSE`). The license covers only the port's code. It grants no rights to *Adventure Island II* or to any part of it.

## Legal

- Egg Island is an unofficial fan project. It is not affiliated with, endorsed by, or connected to the owners of *Adventure Island II*.
- All trademarks belong to their respective owners. The game's name is used only to say which ROM the port needs.
- No copyrighted game content is included or distributed. Please don't open issues or pull requests that contain ROM data or links to ROMs.
