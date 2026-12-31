Version 1.1 of the native port of *Worlds of Ultima: The Savage Empire*, for Windows, Linux and macOS (Apple Silicon). It runs the decompiled `GAME.EXE` and `SAVAGE.EXE` sources on SDL2: the whole game, from the title and the introduction to the ending, with its AdLib music.

You need your own copy of The Savage Empire (the GOG version works). The port reads the game's files from that folder and never writes there. Start it with `--data <game folder>` once (in the GOG release, the `SAVAGE` folder) and it remembers the folder. On Windows it asks for the folder if it can't find the game.

**New in 1.1**
- Every game session is recorded, in `recordings` in the port's home folder (`README.md` says where that is). A recording holds the inputs and the saved game the session started from, and replays in the port. Turn it off in the settings screen (F11, Game tab) or, for one session, with `--no-recording`.
- The Hero's journey: each recording also has a log of where the party was on every turn (`journey.jsonl`), for drawing the journey on a map. With it on, as it is by default, every recording is kept; with it off, only the newest five and those that have a log.

**Corrected in 1.1, where the port differed from DOS**
- Timed waits lasted half as long as in DOS.
- Three cave exits and two ropes led to the wrong place, near the map's corner.
- Talking to Paxaptamac with feathers could crash the port.
- Notes the game itself starts, outside the music, sound at their own time, not at the music timer's last tick.
- Things used from the ground, throwing from a stack, putting a stack in a bag, blocked people on their way somewhere, and where creatures throw grenades: the original reads or writes past its tables there, and the port now does as DOS does. Where DOS would overwrite one of its own pointers, the port leaves that write out.

**Proved equal to DOS**
- 99 sessions recorded in the original DOS program (19 in version 1.0) replay in the port with the same game state, memory, screen and saved games, at every step. One is the whole quest, from a new game to the ending. The others cover walking, getting, dropping, moving and using things, equipment, throwing, resting, combat and the creatures, conversations, the paths people take, Triolo's spells, crafting, the inventory, saving, a long run across the map, the three endings, and one session for each fault a fix corrects. A few masked ranges the port has no counterpart for (Turbo C's runtime data, for one) are left out of the comparison.
- `SAVAGE.EXE`: character creation writes the same character as DOS, byte for byte, and the menu's pages, character creation and the ending show DOS's screens, frame by frame.
- Checked on every change on Linux (gcc, clang, and gcc with AddressSanitizer), Windows (gcc, clang) and macOS. The DOS programs still rebuild byte for byte from the same sources.

**Fixes of the original's faults, optional and off by default**

Ten faults of the original game, each shown in a recorded DOS session. Turn them on in the settings screen's **Fixes** tab (F11), with `--fixes all`, or with `fixes=all` in `seport.cfg`. Off, the port plays exactly as DOS.
- Choosing Tristia over Aiela still gives Aiela's ending.
- After creating a character from the game, the game has no music.
- A grenade's fuse blows up whatever object took its place.
- A stack weighing exactly 25.5 stones can't be picked up.
- Dismissing a companion in combat gives the turn to the wrong member.
- An archer without arrows (or a rifleman without bullets) stands still, turn after turn.
- Objects are lost for good when an area loads with the object table full.
- Hitting a carnivorous orchid without killing it gives experience.
- The main menu, character creation and the ending have no music.
- The inventory scroll's hang (it can't happen in Savage Empire; the fix is kept for safety).

**What's in it**
- The game, the title, the introduction, the main menu, character creation and the ending.
- The AdLib music through an emulated OPL chip (Nuked OPL3), and the sound effects.
- F11 opens a settings screen over the game (display, sound, game folder, fixes). The game is paused while it's open.
- `--video FILE` films a session as an .mp4, with its music (needs ffmpeg).

**Known limits**
- Not ported: sound cards other than the AdLib, video modes other than VGA.
- Typed text (names, conversations) assumes a US keyboard: on another layout some punctuation comes out wrong or missing.
- A recording is only sure to replay exactly on the version of the port that made it.
- The macOS build is for Apple Silicon only, and is not signed by a registered developer (see below).

**Downloads**
- `seport-windows-x64.zip`: `se.exe` with `SDL2.dll`. Unzip and run `se.exe`.
- `seport-linux-x64.tar.gz`: `se`, built on Ubuntu 22.04. It needs glibc 2.35 or newer and SDL2 (`sudo apt install libsdl2-2.0-0`).
- `seport-macos-arm64.tar.gz`: `se` with `libSDL2-2.0.0.dylib`. macOS refuses an unsigned download at first: after unpacking, run `xattr -dr com.apple.quarantine seport-macos-arm64` in Terminal, then `./seport-macos-arm64/se --data "/path/to/SAVAGE"`.

`README.md` inside each archive has the options, keys and details. The OPL emulator is Nuked OPL3 (LGPL 2.1); SDL2 is under the zlib license. Each archive includes the licenses of what it ships.
