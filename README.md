<p align="center">
  <img src="assets/egg.png" height="64" alt="">&nbsp;&nbsp;<img src="assets/wordmark.png" height="52" alt="Egg Island">
</p>
<p align="center">
  <a href="https://github.com/DavLink/egg-island/releases/latest"><img src="https://img.shields.io/github/v/release/DavLink/egg-island?label=version&color=dbeafe&labelColor=1e40af" alt="Latest version"></a>
</p>

**A PC port of the NES game *Adventure Island II*.** It plays exactly like the original and adds widescreen, a launcher with settings, save states, gamepad support and optional gameplay changes.

Egg Island is built by **static recompilation**: the game's 6502 code is translated into C and runs on a small NES hardware layer (CPU, MMC3, PPU, APU).

> **No game data is included.** This repository and the downloads contain no ROM, graphics, music, levels or game code. You need your own legally obtained *Adventure Island II* (NES, USA) ROM.

## Status

**Fully playable from start to finish:** all 8 islands, every boss and the ending, in the original 4:3 view and in widescreen.

## Download and play

1. Download `EggIsland-<version>-windows-x64.zip` from [Releases](../../releases) and unzip it anywhere.
2. Start **`EggIsland.exe`**.
3. The first time, choose your ROM, or drop it on the window. It's remembered in `egg_island.ini`.
4. Press **Play**. **Esc** pauses and opens the menu.

`EggIsland-NoMenu.exe` is a single-file alternative: no launcher, no gamepad, no other files needed.

### Linux

Download `EggIsland-<version>-linux-x64.AppImage` (one file: `chmod +x` it and run it) or `EggIsland-<version>-linux-x64.tar.gz` (extract it and run `./EggIsland`). Both have SDL2 built in and run on any 64-bit x86 distro with glibc 2.27 or newer (Ubuntu 18.04 / Debian 10 / Fedora 28 and later, Arch, Steam Deck, ...), on X11 or Wayland.

- Choose the ROM with **Choose…** (needs `zenity` or `kdialog`), by dropping it on the window, or with `./EggIsland path/to/rom.nes`.
- Settings are saved in `~/.local/share/EggIsland/`.

### macOS

Download `EggIsland-<version>-macos.zip`, unzip it and move **EggIsland.app** wherever you like. It runs on Apple Silicon and Intel Macs with macOS 10.13 or newer; nothing needs to be installed.

- The app is not signed by Apple, so the first time macOS blocks it: press Done, open **System Settings > Privacy & Security** and press **Open Anyway**. Or, in Terminal: `xattr -dr com.apple.quarantine /path/to/EggIsland.app`
- Settings are saved in `~/Library/Application Support/EggIsland/`. Updates from inside the app aren't available on macOS yet.

## Features

- **Faithful.** Gameplay is checked against a reference NES interpreter at every frame checkpoint. With the extras off, the game runs exactly as on the console.
- **Widescreen (F8): 16:10 (384×240) or Auto.** 16:10 shows 64 more pixels on each side, drawn from the level data; Auto follows the shape of the window (272 to 470 pixels wide), so a maximized window or a fullscreen has no bars. The maps fill the width too, with their sea and waves. Enemies and items spawn early enough to slide in, and the busier screens get extra CPU time, so nothing slows down.
- **Launcher and pause menu.** All the settings are in one place, they apply immediately and they're saved.
- **Save states.** F5 saves, F9 loads (RB / R3 on a gamepad).
- **Save files** (optional, Enhancements tab). Three games in the launcher, each saved by itself after every stage, with the island map, lives and play time. After a game over you keep the items and lives you had when you reached the island.
- **FPS counter** (optional, General tab or F6): frames shown per second, and frames per second the game itself keeps up with.
- **Rewind** (optional, General tab). Hold Backspace, or LB on a gamepad, to go back up to 20 seconds.
- **Fast forward.** Hold Tab to play at 4× speed, without sound.
- **No sprite flicker.** The original 8-sprites-per-line limit is off by default (F7 turns it back on).
- **Accurate sound.** NES-style mixing with the console's output filters.
- **Gamepad and key remapping.**

## Settings

The launcher and the Esc menu have the same tabs:

| Tab | What's there |
|---|---|
| **General** | Widescreen, window size (2×/3×/4×/fullscreen), pixel scaling (sharp/stretch/smooth), VSync, sound, volume, sprite flicker |
| **Enhancements** | Optional changes, all off by default: **Save files** (three autosaved games in the launcher, kinder game over), infinite energy, start with max lives (9, or 99 with large inventory), large inventory (up to 99 of each item and lives), start with 9 of each item. **Visit every stage:** the boss runs away on the island map until its stage is the last one left, so one run plays all 80 stages, and warp keys give a 1-up instead of skipping an island. **Skip the egg room:** go straight to the map, taking egg 1–8 or a random one. |
| **Updates** | "Search updates" checks the latest GitHub release, asks, then downloads and installs it (settings and save states are kept) and offers a restart. |
| **Fixes** | On by default: **No slowdown** (extra CPU time so busy scenes keep full speed) and **No sprite flicker** (no 8-sprites-per-line limit). Both are always on in widescreen. |
| **Controls** | Remap the NES buttons and every hotkey, on the keyboard and the gamepad |
| **About** | Credits, licenses and the Ko-fi link |

Settings are saved in `egg_island.cfg` (`egg_island.cfg.example` shows the format), next to the program on Windows and in `~/.local/share/EggIsland/` on Linux.

## Controls

| Key | Action |
|---|---|
| W A S D / arrows | D-pad |
| L | A (jump) |
| K | B (attack) |
| Enter | Start |
| Right Shift | Select |
| F5 / F9 | Save / load state |
| Backspace (hold) | Rewind, when turned on |
| Tab (hold) | Fast forward (4×) |
| F8 | Widescreen |
| F6 | FPS counter |
| F7 | Sprite flicker (original 8-per-line limit) |
| F11 | Fullscreen |
| F2 | Reset |
| Esc | Pause menu (NoMenu build: quit) |

**Gamepad:** D-pad or left stick; A or B = jump, X or Y = attack; Start; Back = Select; Guide, or Back + Start, opens the pause menu. These are fixed. The shoulder buttons and stick clicks (LB, RB, L3, R3) carry hotkeys: LB rewind (hold), RB save state, R3 load state.

**Remapping:** in the launcher's Controls tab you can change every key except Esc (pause), and give Save state, Load state, Rewind and Fast forward any of LB, RB, L3 or R3. Click a slot, then press the key or button; Esc clears the slot.

## Troubleshooting

Start `EggIsland.exe --debug` to write `egg_debug.log` next to it (on Linux: in `~/.local/share/EggIsland/`). F12 then saves the last frames as images in `egg_debug_frames/`. Attach both when you report a graphics or speed problem.

## Build from source

The source build recompiles the game's code from your ROM into native C. It needs Python 3 and [zig](https://ziglang.org) (`winget install zig.zig`).

```sh
python -I build.py path/to/your_rom.nes --get-sdl --verify
build/EggIsland.exe path/to/your_rom.nes
```

- `--get-sdl` downloads SDL2 once from the official libsdl-org release into `third_party/`.
- `--verify` runs the recompiled core and the reference interpreter side by side and compares them.
- `--release --version X.Y.Z` builds the downloadable zip without a ROM: interpreter front ends with no game code.
- On Linux and macOS the SDL front end builds with `sdl2-config`. For the launcher's text it downloads stb_truetype and the Noto Sans / DejaVu Sans fonts into `third_party/`.
- `linux/build_release.sh X.Y.Z` builds the Linux downloads (tar.gz and AppImage) in an Ubuntu 18.04 Docker container (`--release --linux` with a static SDL2), so they run on glibc 2.27 and newer. The `Linux release` GitHub workflow runs it and attaches both files when a release is published.

Everything generated from your ROM (`gen/`, `build/`, `out/`) stays on your machine and is ignored by git.

| Output | What it is |
|---|---|
| `build/EggIsland.exe` + `SDL2.dll` | Main front end: launcher, gamepad, fullscreen |
| `build/EggIsland-NoMenu.exe` | Plain Win32 front end, no dependencies |
| `build/headless_recomp.exe` / `headless.exe` | Recompiled core / reference interpreter without a window (testing) |
| `dist/EggIsland-X.Y.Z-windows-x64.zip` | Release build (`--release`) |
| `dist/EggIsland-X.Y.Z-linux-x64.tar.gz` / `.AppImage` | Linux release build (`linux/build_release.sh`) |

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
| `savefile.c` | Save files: autosave after each stage, the island's items and lives after a game over |
| `game_ram.h` | Names for the game RAM the port reads |
| `oracle.c` | Checks replacement routines against the original on a copy of the machine |
| `play_sdl.c`, `play_win32.c` | Front ends |
| `headless.c`, `coverage.py` | Testing: no window; both cores compared over every area and many special states |

## Credits

- **Egg Island** by DavLink.
- *Adventure Island II* was made by Hudson Soft (1991). Egg Island contains none of its code or data.
- [SDL2](https://www.libsdl.org/) (zlib license) and the DejaVu Sans font.

## License

Egg Island's own code is licensed under the **GNU GPL v3.0** (`LICENSE`). It grants no rights to *Adventure Island II* or any part of it.

## Legal

- Egg Island is an unofficial fan project, not affiliated with or endorsed by the owners of *Adventure Island II*.
- All trademarks belong to their respective owners. The game's name is used only to say which ROM the port needs.
- Please don't open issues or pull requests that contain ROM data or links to ROMs.
