EGG ISLAND {VERSION} (MACOS)
============================

A PC port of the NES game Adventure Island II.

You need your own Adventure Island II (NES, USA) ROM file. It is NOT included,
and this download contains no game code or data: the program reads your ROM
when it starts and runs the game's code from it.


HOW TO PLAY
-----------
1. Unzip the download and move EggIsland.app wherever you like.
2. The app is not signed by Apple, so the first time macOS blocks it
   ("Apple could not verify..."). Press Done, then open System Settings >
   Privacy & Security, scroll down and press "Open Anyway". Or, in Terminal:
       xattr -dr com.apple.quarantine /path/to/EggIsland.app
   (On macOS 14 and older, right-click EggIsland.app > Open > Open also works.)
3. The launcher opens with the settings (widescreen, window size, sound,
   key remapping, ...). Choose your ROM (Choose... opens a file dialog) or
   drop the ROM file on the window, then press Play. Esc pauses the game
   and opens the menu again.

It runs on macOS 10.13 or newer, on Apple Silicon and Intel Macs. SDL2 is
built in: nothing needs to be installed. Updates are not offered from
inside the app on macOS yet.


WHERE THINGS ARE SAVED
----------------------
  ~/Library/Application Support/EggIsland/egg_island.cfg   settings and keys
  next to your ROM                                         save states
