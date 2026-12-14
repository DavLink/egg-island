EGG ISLAND {VERSION}
====================

A PC port of the NES game Adventure Island II.

You need your own Adventure Island II (NES, USA) ROM file. It is NOT included,
and this download contains no game code or data: the programs read your ROM
when they start and run the game's code from it.


HOW TO PLAY
-----------
1. Unzip this folder anywhere.
2. Start egg_island_sdl.exe (recommended: gamepad, fullscreen, key remapping)
   or egg_island.exe (simpler, needs no extra files).
3. The first time, pick your ROM file in the dialog that opens.
   Egg Island remembers it in egg_island.ini, next to the programs.
   You can also drag the ROM onto either program.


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
  F11                Fullscreen (egg_island_sdl.exe)
  F2                 Reset
  Esc                Quit

Gamepad (egg_island_sdl.exe): D-pad or left stick, A/B = jump, X/Y = attack,
Start, Back = Select.

To change the keys, copy egg_island.cfg.example to egg_island.cfg and edit it.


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
