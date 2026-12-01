# Snatch/r/unner: Director's Cut

A native Android engine for the 1994 Sega CD adventure, played from **your own disc image**.

This project is an engine reimplementation and static-recompilation toolchain. It contains
no game data: no code, text, pictures, music or voices from the original disc. Without your
own legally dumped disc there is no game.

## Ground rules for contributors

- Never commit disc images, extracted files, disassembly dumps, or C++ generated from the
  game's code. `.gitignore` blocks the common cases; check `git status` before every commit.
- Config files may hold addresses, function names and notes, never copied bytes.
- No original logos, fonts or artwork. UI art is drawn for this project.

## Status

Phase 1 (groundwork): the disc reader. It opens a CUE sheet (one BIN for the whole disc, or
one BIN per track as redump sets ship) or a CHD image, reads the data track's ISO9660 file system and the
Sega CD system area, and checks that the disc is the supported US release (product code
T-95035).

Phase 2 (in progress): the machine. Both 68000s run on [Moira](https://github.com/dirkwhoffmann/Moira)
(MIT, v3.0) with the main and sub memory maps, the gate array between them (communication
registers, Word RAM hand-over, sub interrupts and timer), the VDP's registers, memory, DMA and
interrupt timing, and a stand-in BIOS written for this project: the BIOS entry points the game
calls (CD reads with CDC DMA, CD audio commands, backup RAM, V-blank wait, the main CPU's V-int
setup) are answered by our own code, so no BIOS file is needed. The app draws the picture,
plays the sound (the YM2612 through [ymfm](https://github.com/aaronsgiles/ymfm), BSD-3-Clause;
the RF5C164 PCM chip; CD audio tracks) and takes touch input. Back pauses the game and shows a
report of what the machine is doing.

Menus: tapping a row of a list menu (one drawn with a highlight bar, like the command menu) moves
the highlight there with Up/Down presses, watching the picture after each, then presses A. With no
menu on screen a tap presses A.

Shooting scenes: the app emulates a Konami Justifier light gun in port 2, so tapping the picture
aims and shoots there. A tap off the picture, or with a second finger, shoots off the screen
(reload). The gun can be switched off in the Back menu. Saved games (the console's backup RAM)
are stored in the app's own storage and come back on the next start.

Save states: the Back menu can save and load a snapshot of the whole machine, and the app keeps
two autosaves (every 2 minutes of play). States leave the in-game saves alone. The Back report
also lists what each CPU has been reading lately and the PCM channel settings, to find what the
game is waiting for when it seems stuck.

## Android

The app in `android/` builds the same C++ core with the NDK. Each CI run uploads a debug APK named
after its version (`snatchrunner-v0.1.N-debug.apk`, N = the CI run number) under the run's Artifacts. Install it on an arm64 phone, tap
*Choose disc folder*, and pick the folder that holds your `.cue` and `.bin` files. The app
reads them in place through Android's file picker and reports what it finds.

Debug APKs are signed with the fixed key in `android/keystore/debug.keystore`, so a newer
build installs over an older one. That key is public and only for debug builds.

To build it yourself you need Android Studio or the Android SDK with NDK and CMake:

```
cd android && ./gradlew assembleDebug
```

## Building the desktop tools

Clone with submodules (`git clone --recursive`, or `git submodule update --init` afterwards).

```
cmake -S . -B build
cmake --build build
ctest --test-dir build        # unit tests run on synthetic images, no game data needed
```

Inspect your own disc (prints tracks, header fields and the file list; writes nothing):

```
build/snr-disc "path/to/your disc.cue"   # or .chd
```

## Not affiliated

This is a fan project. It is not affiliated with or endorsed by the original publisher.
All trademarks belong to their owners.
