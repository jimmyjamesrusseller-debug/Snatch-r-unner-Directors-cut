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
one BIN per track as redump sets ship), reads the data track's ISO9660 file system and the
Sega CD system area, and checks that the disc is the supported US release (product code
T-95035). CHD support and the resource-pack decompressor come next.

## Building

```
cmake -S . -B build
cmake --build build
ctest --test-dir build        # unit tests run on synthetic images, no game data needed
```

Inspect your own disc (prints tracks, header fields and the file list; writes nothing):

```
build/snr-disc "path/to/your disc.cue"
```

## Not affiliated

This is a fan project. It is not affiliated with or endorsed by the original publisher.
All trademarks belong to their owners.
