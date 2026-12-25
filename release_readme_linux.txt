EGG ISLAND {VERSION} (LINUX)
============================

A PC port of the NES game Adventure Island II.

You need your own Adventure Island II (NES, USA) ROM file. It is NOT included,
and this download contains no game code or data: the program reads your ROM
when it starts and runs the game's code from it.


HOW TO PLAY
-----------
There are two downloads with the same program:

  EggIsland-{VERSION}-linux-x64.AppImage   one file: make it executable
                                           (chmod +x, or Properties >
                                           Permissions) and double-click it.
  EggIsland-{VERSION}-linux-x64.tar.gz     a folder: extract it anywhere and
                                           start ./EggIsland inside it.

Then:
1. The launcher opens with the settings (widescreen, window size, sound,
   key remapping, ...).
2. The first time, choose your ROM (Choose... opens a file dialog if zenity
   or kdialog is installed), or drop the ROM file on the window, or pass it
   on the command line:  ./EggIsland path/to/rom.nes
3. Press Play. Esc pauses the game and opens the menu again.

It runs on any 64-bit x86 Linux with glibc 2.27 or newer (Ubuntu 18.04,
Debian 10, Fedora 28 and anything newer, Arch, Mint, Steam Deck, ...),
under X11 or Wayland (through XWayland). SDL2 is built in: nothing needs to
be installed. Musl-based distros (Alpine) are not supported.

If the AppImage doesn't start because FUSE is missing, run it with
--appimage-extract-and-run, or use the tar.gz.


WHERE THINGS ARE SAVED
----------------------
  ~/.local/share/EggIsland/egg_island.cfg   settings and keys
  ~/.local/share/EggIsland/egg_island.ini   the ROM you chose
  next to your ROM                          save states (F5 / F9), save files

An egg_island.cfg in the folder you start it from is used instead, if there
is one (or --config FILE).


CONTROLS
--------
  W A S D / arrows   D-pad
  L                  A (jump)
  K                  B (attack)
  Enter              Start
  Right Shift        Select
  F5 / F9            Save / load state
  F8                 Widescreen on/off (384x240)
  F6                 FPS counter on/off (picture fps and game fps)
  F7                 Sprite flicker on/off (the original 8-per-line limit; off by default)
  F11                Fullscreen
  F2                 Reset
  Esc                Pause menu

Gamepad: D-pad or left stick, A/B = jump, X/Y = attack, Start, Back = Select
(fixed). LB rewind (hold), RB save state, R3 load state. Guide, or Back +
Start, always pauses.

To change keys (all but Esc) and to give hotkeys LB, RB, L3 or R3, use the
Controls tab in the launcher; Esc clears a slot.


ENHANCEMENTS AND FIXES
----------------------
The launcher's Enhancements tab has optional changes to the game. They are all
off by default, so the game plays as the original:
  Infinite energy    the time bars don't drain (hits still cost energy)
  Infinite lives     you never lose a life
  Large inventory    up to 99 of each item and lives instead of 9
  Start with 9       9 of each item on a new game and after a game over

It also has "Visit every stage": when the island map heads for
the boss while other stages are left, the boss runs to another stage. You
fight it on the last stage of each island, so one run plays all 80 stages.
Keys that would warp you to another island give a 1-up instead.

And "Skip the egg room": after a stage you go straight to the island
map, taking the egg you chose (1-8, or random). The eggs are shuffled each
time, so you get that position's points or 1-up, and the egg still decides
which way the map goes next.

The Fixes tab lifts the NES's limits, and both are on by default:
  No slowdown        extra CPU time, so busy scenes keep full speed
  No sprite flicker  all sprites on every line (F7 switches it in game)
Widescreen always uses both.


SAVE FILES
----------
"Save files" in the Enhancements tab (off by default) puts three games in
the launcher instead of Play Game. Each one saves by itself after every
stage (next to the ROM: .save1, .save2, .save3) and shows the island, lives,
date and play time. Click an empty one for a new game. The "..." button has
Undo (back to the save before) and Delete. After a game over you get back the
items and lives you had when you reached the island (at least 3 lives).
Save files are separate from the F5 save state: loading a save state or
resetting stops the autosave for that game.


IF THE GAME CLOSES SUDDENLY
---------------------------
While you play, the game keeps a session file next to the ROM (.session),
updated every 10 seconds. After a crash, a closed window or a power cut, the
launcher offers "Resume last session". Exit game in the pause menu ends the
game and removes it. Your F5 save state is separate and never touched.


UPDATES
-------
"Search updates" in the launcher checks for a newer version on GitHub. If it
finds one, it asks before downloading anything, then installs it in the
program's folder (your settings and save states are kept) and offers to
restart. It uses curl and tar, which Windows 10 (1803 or newer) includes and
most Linux systems have.


TROUBLESHOOTING
---------------
Start it with --debug to write egg_debug.log in ~/.local/share/EggIsland/.
F12 then saves the last frames as images in egg_debug_frames there. Send
both when reporting a graphics or speed problem.


WIDESCREEN
----------
F8 shows more of the level on both sides. Enemies and items appear early
enough to slide in from the sides, and the busier screens get extra CPU time
so they don't slow down. With widescreen off the game runs exactly as on
the console.


CREDITS
-------
Egg Island by DavLink. Adventure Island II was made by Hudson Soft (1991).
Support: https://ko-fi.com/davlink


LEGAL
-----
Egg Island is an unofficial fan project. It is not affiliated with, endorsed
by, or connected to the owners of Adventure Island II. All trademarks belong
to their respective owners.

Egg Island's own code is licensed under the GNU GPL version 3 (LICENSE.txt).
Built in: SDL2 under the zlib license (SDL2-LICENSE.txt), the Noto Sans fonts
under the SIL Open Font License (NotoSans-LICENSE.txt) and DejaVu Sans under
its free license (DejaVuSans-LICENSE.txt).
