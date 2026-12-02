# The Savage Empire, native port (branch `portable`)

*Worlds of Ultima: The Savage Empire* (Origin Systems, 1990) for Windows, Linux and macOS, on SDL2.
The port compiles the game's own decompiled C: `GAME.EXE`'s (`SRC/`) and `SAVAGE.EXE`'s
(`SRC_S/`: the title, the introduction, the main menu, character creation and the ending). These
are the same files that still build byte-identical programs for DOS. The DOS pieces they need are
rewritten in C under `port/`: the OSI assembly, the VGA and title graphics drivers, the AdLib
music driver STRAX.DRV, DOS's files, memory and expanded memory. On top of the game there is a
settings screen (F11).

You need your own copy of The Savage Empire (the GOG version works). The port reads the game's
files from its folder and never writes there.

## Downloads

Ready-made builds are on the repository's Releases page:
- `seport-windows-x64.zip`: `se.exe` with `SDL2.dll`. Unzip it and run `se.exe`. If the port
  cannot find the game, it asks for the folder.
- `seport-linux-x64.tar.gz`: `se`, built on Ubuntu 22.04. It needs glibc 2.35 or newer and SDL2
  (`sudo apt install libsdl2-2.0-0`).
- `seport-macos-arm64.tar.gz`: `se` with `libSDL2-2.0.0.dylib`, for Apple Silicon, macOS 11 and
  later. The download is not signed by a registered developer, so macOS refuses to start it at
  first. In Terminal, in the folder you unpacked it in:

      xattr -dr com.apple.quarantine seport-macos-arm64
      ./seport-macos-arm64/se --data "/path/to/The Savage Empire/SAVAGE"

  (or allow it under System Settings, Privacy & Security, "Open Anyway", once for `se` and once
  for `libSDL2-2.0.0.dylib`).

## Playing

`se --data FOLDER` the first time: the folder with `GAME.EXE`, `SAVAGE.EXE`, `MAPTILES.VGA`, ...
(in the GOG release, the `SAVAGE` folder inside the game's folder). The port remembers it. Without
`--data` it also looks in `SE_DATA`, the current folder, the folder of the executable, and the
usual GOG folders on Windows.

- **Home folder**: the settings (`seport.cfg`), your saved game (`SAVEGAME/`) and the port's log
  (`seport.log`). It is `%APPDATA%\seport` on Windows, `~/.local/share/seport` on Linux and
  `~/Library/Application Support/seport` on macOS; `--home DIR` chooses another. The game's
  writes go there, and files it has not written are read from the game folder, so the first
  start uses the game's own saved game, as installed.
- **The start**: as in DOS, the port starts with `SAVAGE.EXE`: the title and the introduction
  (a key skips them), then the main menu (The Story So Far, Create New Character, About The
  Savage Empire, Journey Onward). A new character goes on to the game. With the setting "Main menu at
  start" off, or `--game`, the port goes straight to the game when the saved game has a
  character. A saved game without one always goes back to the menu, as `GAME.EXE` does in DOS.
- **The ending** plays as in DOS, when the game runs `SAVAGE.EXE` for it, then the port exits.
- **Music**: the AdLib music, through STRAX.DRV's AdLib driver in C (`runtime/wou/strax.c`) on an
  emulated OPL chip (Nuked OPL3). The game needs expanded memory for its music, and the port
  provides it, as a DOS machine with EMS does.
- **Saving and loading** are the game's own: Ctrl+S saves (it asks first). Quitting or closing
  the window does not save.
- **F11**: the settings screen. The game is paused while it is open.
  - Display: fullscreen (also Alt+Enter), window scale, 4:3 aspect, whole-number scaling.
  - Sound: the sound effects and their volume; the music and its volume.
  - Game: the game folder, the main menu at start.
  - Fixes: each fix on or off (below).

  To start over, use the main menu's Create New Character, as in DOS.

## Fixes of the original's faults

The port can fix ten faults of the original game. They are **off by default**, and off the port
plays exactly as DOS does. Turn them on in the settings screen's Fixes tab (F11), with
`--fixes all` or `--fixes NAME,NAME`, or with `fixes=` in `seport.cfg`; `se --fixes list` lists
them. The choice applies from the next start.

| Name | What it fixes |
|---|---|
| `tristia-ending` | Choosing Tristia when Aiela already calls the Avatar her mate still gives Aiela's ending. |
| `ems-release` | After creating a character from the game ("You must first create a character"), the game has no music. |
| `explosive-fuse` | A grenade's or device's fuse blows up whatever object took the explosive's place. |
| `inventory-scroll` | Scrolling an inventory past its end could hang (it cannot happen in Savage Empire; kept for safety). |
| `weight-255` | A stack or container weighing exactly 25.5 stones counts as immovable. |
| `dismiss-active` | Dismissing a companion in combat gives the turn to the wrong member. |
| `archer-ammo` | An NPC with a bow, rifle, blowgun or atlatl and no ammunition stands still, turn after turn. |
| `full-object-table` | Objects are lost for good when an area loads with the object table full. |
| `orchid-xp` | Hitting a carnivorous orchid without killing it gives experience. |
| `menu-music` | The main menu, character creation and the ending are silent. |

What each one does, how it is built and how it is tested: [FIXES.md](FIXES.md).

## Options

    --data DIR          the game folder (remembered)
    --home DIR          where settings and saved games go
    --game              start with GAME.EXE (a saved game with a character), not SAVAGE.EXE
    --fixes LIST        fix the original's faults: all, none, or names (--fixes list); off by default
    --scale N, --fullscreen, --no-aspect, --no-integer, --no-audio
    --screenshot FILE   write the screen as a BMP when the game ends
    --video FILE        the session as an .mp4 with its music (needs ffmpeg, or SE_FFMPEG)
    --help              every option, the test ones too

## Building it yourself

The port lives on the `portable` branch, with two submodules:

    git clone --recursive -b portable https://github.com/KarlClinckspoor/u6se-decompiled
    cd u6se-decompiled

Linux, and Windows' WSL (Debian/Ubuntu: `sudo apt install cmake ninja-build clang libsdl2-dev`):

    cmake -S port -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    ./build/se --data "/path/to/SAVAGE"

macOS (Xcode's command line tools, and Homebrew: `brew install cmake ninja sdl2`): the same
commands.

Windows, with MSYS2 (MINGW64 shell: `pacman -S mingw-w64-x86_64-{gcc,cmake,ninja,SDL2}`): the
same commands, then copy `SDL2.dll` from MSYS2's `mingw64/bin` next to `build/se.exe`.
MSVC's own compiler does not take the game's C89; MinGW and clang do. Cross-compiling from Linux:
[BUILD.md](BUILD.md).

## How it is checked

The port is proved equal to the original DOS program, not just tested by playing:
- **19 recorded sessions** of `GAME.EXE` (walking, combat, Triolo's spells, crafting, the
  inventory, saving, a long run across the map, the endgame, and one session for each fault a
  fix corrects) were recorded in DOS. Each replays in the port with the same game state, memory,
  screen and saved games as in DOS, at every step. A few masked ranges the port has no
  counterpart for, such as Turbo C's run-time data, are left out of the comparison.
- **SAVAGE.EXE**: character creation writes DOS's character byte for byte, and the menu's pages,
  character creation and the whole ending are DOS's screens, frame by frame.
- **Builds**: the checks run on Linux (gcc, clang, and gcc with AddressSanitizer), Windows (gcc,
  clang) and macOS (`.github/workflows/accuracy.yml`), and both DOS programs still rebuild byte
  for byte from the same sources.

`python tools/se/rp.py verify` runs the checks against the stored DOS results
(`tests/replay/golden/`), with no DOS needed; `docs/REPLAY.md` describes the method and the tools.

## CI

`.github/workflows/accuracy.yml` has three jobs:
- **build**: the port on Ubuntu (gcc, clang) and macOS. It needs no data, so forks' pull
  requests run it too.
- **gate**: `tools/se/sebuild.py` for both programs on Ubuntu, with snap DOSBox-X.
- **verify**: `rp.py verify` on Linux gcc, Linux clang, Linux with AddressSanitizer, macOS, and
  Windows gcc and clang.

The game is never in this repository. `gate` and `verify` take it from an encrypted bundle, as
Ultima VI's CI does (exhume/docs/ci-bundle.md):
- **The bundle:** `sh tools/se/makebundle.sh` writes `~/se-ci-assets.tar.gz.age`: your copy of
  the game, the original toolchain and the character every session starts from, with
  SHA256SUMS, encrypted with age to the CI's public key. Commit that one file to the private
  repository `KarlClinckspoor/u6port_testing`.
- **The two secrets of this repository:** `SE_ASSETS_DEPLOY_KEY`, a read-only deploy key of the
  storage repository, and `SE_ASSETS_AGE_KEY`, the age secret key. Without them only `build` runs.
- **On the runner:** `tools/se/ci-fetch.sh` clones the storage repository with the deploy key,
  trusting only the SSH host keys GitHub publishes, and deletes the key. Then
  `tools/se/ci-assets.sh` decrypts the bundle, checks every file against SHA256SUMS, and puts
  each where the tools expect it.

`.github/workflows/port-release.yml` ("port builds") makes the downloads: Linux (Ubuntu 22.04,
clang), Windows (MinGW, cross-compiled) and macOS (Apple Silicon, SDL2 built from source and
shipped beside `se`). A `port-v*` tag publishes them as a release, with
[port/RELEASE_NOTES.md](../../port/RELEASE_NOTES.md) as its text.

## Not in this version

- Sound cards other than the AdLib, and video modes other than VGA.
- Recording every session (Ultima VI's port keeps a "black box" of each one); the port records
  only test sessions (`--record`).
- The faults of medium and low severity found by Ultima VI's code review, not yet checked
  against Savage Empire's code.
