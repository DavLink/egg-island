EGG ISLAND {VERSION}
====================

A PC port of the NES game Adventure Island II.

You need your own Adventure Island II (NES, USA) ROM file. It is NOT included,
and this download contains no game code or data: the programs read your ROM
when they start and run the game's code from it.


HOW TO PLAY
-----------
1. Unzip this folder anywhere.
2. Start EggIsland.exe. It opens on a launcher with the settings
   (widescreen, window size, sound, key remapping, ...).
   EggIsland-NoMenu.exe is a single-file version with no menu and no
   gamepad support; it needs no other files.
3. The first time, choose your ROM file (or drop it on the window).
   Egg Island remembers it in egg_island.ini, next to the programs.
4. Press Play. Esc pauses the game and opens the menu again.


CONTROLS
--------
  W A S D / arrows   D-pad
  K                  A (jump)
  L                  B (attack)
  Enter              Start
  Right Shift        Select
  F5 / F9            Save / load state (saved next to your ROM)
  F8                 Widescreen on/off (384x240)
  F7                 Sprite flicker on/off (the original 8-per-line limit)
  F11                Fullscreen (EggIsland.exe)
  F2                 Reset
  Esc                Pause menu (EggIsland-NoMenu.exe: quit)

Gamepad (EggIsland.exe): D-pad or left stick, A/B = jump, X/Y = attack,
Start, Back = Select. Guide, or Back + Start, opens the pause menu.

To change the keys, use the Controls tab in the launcher. Settings are saved
in egg_island.cfg.


WIDESCREEN
----------
F8 shows more of the level on both sides. Enemies and items appear early
enough to slide in from the sides, and the busier screens get extra CPU time
so they don't slow down. With widescreen off the game runs exactly as on
the console.


LEGAL
-----
Egg Island is an unofficial fan project. It is not affiliated with, endorsed
by, or connected to the owners of Adventure Island II. All trademarks belong
to their respective owners.

Egg Island's own code is licensed under the GNU GPL version 3 (LICENSE.txt).
SDL2 is included under the zlib license (SDL2-LICENSE.txt).
