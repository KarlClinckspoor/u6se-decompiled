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
  character (`--menu`: the title this time). A saved game without one always goes back to the menu,
  as `GAME.EXE` does in DOS. With "Show this at start" on, or `--settings`, the settings screen
  opens first, and closing it goes on.
- **The ending** plays as in DOS, when the game runs `SAVAGE.EXE` for it, then the port exits.
- **Music**: the AdLib music, through STRAX.DRV's AdLib driver in C (`runtime/wou/strax.c`) on an
  emulated OPL chip (Nuked OPL3). The game needs expanded memory for its music, and the port
  provides it, as a DOS machine with EMS does.
- **Saving and loading** are the game's own: Ctrl+S saves (it asks first). Quitting or closing
  the window does not save.
- **Back to previous save** (F11's Game tab). The game writes a save file by file over the one before, so a
  crash, a power cut or a full disk in the middle leaves files of two saves, in DOS too. Before each save
  the port therefore copies the complete save that is there to `backups/last-save.tar` in the home folder.
  There is one such copy: it is replaced only by another complete save, never by half of one. The row
  shows when that save was made, and asks before it goes back. The port then starts again from it. What you
  did since is lost, but the saved game it replaces is moved to `backups/SAVEGAME-DATE/`.
  After a save that was cut short, the settings screen opens by itself on that row: at the next start, or
  at once when the disk was full. Close it to play on with the saved game as it is; if you then save, the
  copy also stays as `backups/last-save-DATE.tar`. By hand: any archive program opens the `.tar`; its
  `SAVEGAME` folder goes in the home folder, in place of the one there.
- **Your own keys** (F11's Game tab, Keys). A list of the game's commands, each with its key. Choose one, press
  Enter, then the new key. If another command has that key, the two are swapped; if none has it, the
  command's old key does nothing. Delete gives a command its original key again, "Original keys" gives them all.
  Your keys count only where the game waits for a command: names and conversations, yes/no questions,
  "more" prompts and menus keep the original ones. While a command waits for its target, its key again confirms
  the target, as in the original; Enter and the command's original letter do too. A key that already does
  something there goes on doing that, so confirm with Enter or the original letter: the directions, Space, Tab,
  digits, F1 to F10, `*` `/` `+` `-` `` ` `` `~`, Alt with a command's letter, and Y and N.
  F11, Alt+Enter, Alt+F4 and Esc cannot be given to a command. Recordings hold the original keys, so a replay does
  not depend on yours. The changes are the `keys=` line of the settings file.
- **Known limit: typed text assumes a US keyboard.** On another layout, letters come out right, but some punctuation
  is wrong or missing.
- **F11**: the settings screen, in the title and menu too. The game is paused while it is open.
  Display and Sound changes take effect at once; a row that waits for the next start says so.
  - Display: fullscreen (also Alt+Enter), window scale, 4:3 aspect, whole-number scaling; the port's version.
  - Sound: the sound effects and their volume; the music and its volume.
  - Game: the map animation limit (below), the game folder, recording on/off, the Hero's journey on/off, "Open in Cartographer"
    (below), the main menu at start, Keys and Back to previous save (above), and New game: it moves your saved game to `backups/` in the
    home folder and starts from the title, with the game folder's own saved game.
  - Replay: the newest ten recordings; Enter plays one (below).
  - Fixes and Enhance: each fix and each enhancement on or off (below).

  To start over, use New game, or the main menu's Create New Character, as in DOS.

## Map animation

**Map animation limit** (`map-limit=` in `seport.cfg`, the Game tab): on the map the game draws a picture, looks for a key and
starts again, with no wait of its own, so its water, lights and people move as fast as the machine draws. In the port that
is 7 or 8 pictures a second in a window: the game looks at the mouse at each of the map's 121 tiles, and the port rests a
millisecond at each (hundreds a second with no mouse, as in a run with no window). Off, the default, leaves that as it is.
At 10 to 70 the port draws that many a second, evenly, if the PC can. A key or a click never waits for the next picture.

Idle pictures draw from the game's random numbers, as in DOS, where a faster PC or a longer wait gives other dice rolls.
The creatures of object type 0x149 also take their steps by counting pictures (`D_020C` and `D_020E` in
`SRC/gameloop.c`), so they walk faster at a higher setting, as they did on a faster PC.
Recordings are not affected: a session played at any setting, or with the setting changed on the way, replays the same.

The code is in `runtime/wou/kbd.c` (`osi_set_map_limit`).

There is no Game speed row, as in the other two ports: `GAME.EXE` waits a fixed time only at a text prompt with the
map still (`SRC/console.c`) and for a jingle to reach its mark (`SRC/music.c`), which must not be cut short.

## Fixes of the original's faults

The port can fix 13 faults of the original game. They are **off by default**, and off the port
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
| `fishing-water` | A fishing pole only works with deep water to the north-west or south-east, not on the other six sides. |
| `container-spill` | When a bag goes away with a filled bag inside, what came after the filled one is lost. |
| `shop-wrap` | Asking a trader for thousands of something wraps the price around: 13,108 pinde for 4 flax. |

What each one does, how it is built and how it is tested: [FIXES.md](FIXES.md).

## Enhancements

Six changes to how the original plays, also **off by default**: the settings screen's Enhance tab,
`--enhance all` or `--enhance NAME,NAME`, or `enhance=` in `seport.cfg`. `--fixes all` does not
turn them on. All but the last are Ultima VI's port's.

| Name | What it does |
|---|---|
| `grouped-finds` | Searching a body or a container lists identical items once: "ladles (3x)". |
| `look-tile` | Look also lists everything on the square: "Here: scissors, ladles (2x) and 4 corn." |
| `get-list` | Get on a square with several things: the arrow keys choose which, Enter takes it, Esc gives up. |
| `get-to-bag` | Get puts the item in the bag open in the inventory view, not beside it. |
| `bump-doors` | Walking into a closed door opens it (not the doors of the story). |
| `click-use` | Clicking an item that can't be readied uses it, if it has a use: food is eaten. |

## Recordings and the Hero's journey

Every `GAME.EXE` session is recorded (unless turned off), as in Ultima VI's port:
`recordings/YYYYMMDD-HHMMSS/` in the home folder holds `RECORD.OUT` (the inputs), `stage/` (the
saved game the session started from) and `args.txt`. With "Hero's journey" on (the settings
screen's Game tab; `journey=` in `seport.cfg`; on by default), it also holds `journey.jsonl`:
where the party was on every turn, for drawing the journey on a map (Ultima Cartographer does),
and every recording is kept. With it off, the newest five are kept, and those that have a log.

The log's first line names the fields and the build (a hash of the program). Each other line is
one entry, with the same fields as Ultima VI's log:

    [turn, event, x, y, z, time, type, party, rng]
    [14,"turn",272,70,0,"0000-01-01 08:00",310,2,1349494707]

- `event`: `turn` (a turn ended), `start`, `new` (in place of `start`, a new game, once its opening
  conversation is over), `save`, `restore`, `teleport` (the new place, after a floor plate or a cut
  scene), `level` (the new place, after a cave, stairs or a rope), `death` (the Avatar fell: the
  view's centre), `resurrect` (a week later, in Intanya's hut; a `teleport` comes before it),
  `ending`.
- `x`, `y`, `z`: the raft's place when aboard; in combat the Avatar's; otherwise that of the
  member the player leads with. `z` is 0 in the Valley and 1 to 5 beneath. `type`: that object's
  type (237 for the raft).
- `time`: the game's year, month (1 to 12) and day (1 to 28). A new game starts on `0000-01-01`.
- `party`: how many are in it. `rng`: the random generator's state, which two different runs do
  not share for long.

What differs from Ultima VI's log: there is no `moongate`, `redgate` or `orb`; `new` tells a new
game apart; and a save is one `save`, though this game loads the saved game again right after it.

**Open in Cartographer** (the settings screen's Game tab) opens
[Ultima Cartographer](https://karlclinckspoor.github.io/UltimaCartographer/) in the browser on this
game's map, with the journey of the whole playthrough: the logs of every session since the last new
game, the one being played included. The port joins them in a small page, `cartographer.html` in the
home folder, which packs them into the address after its `#`, a part browsers do not send to the
server: the log stays on this computer. (`runtime/ui/cartographer.c`; the site's side is its
`docs/journey.md`, "A log in a link".) About 100,000 turns fit; a longer journey is to be opened on
the site by hand, and the page says so. A browser that may not read the home folder (a snap's, when
that folder is a hidden one) cannot show the page.

**To watch a recording**, choose it in the settings screen's Replay tab, or start with
`se --replay NAME`. The port starts again and plays it from the saved game it began with, in a
temporary folder, so your own saved game is not touched; it has the fixes and enhancements it was
played with. During it, F11's Replay tab sets the speed (1, 2, 4, 8 times, or as fast as possible)
and has **Take over**: the replay stops and you play on from that moment. What you save after that
is kept in `backups/SAVEGAME-takeover-...` when you leave, apart from your own game.

Any recording gives its journey later, also one made with the journey off. Copy its `stage/` as
`SAVEGAME` into an empty folder HOME, and give what `args.txt` holds, if anything, as `--game-args`:

    se --home HOME --dos-replay REC/RECORD.OUT --hidden --journey FILE

A replay of a recording that has a `journey.jsonl` beside it is checked against it, entry by
entry. The log (`seport.log`, and stderr) says that it matches, or the first turn where it
differs, and the port then exits with code 3. A recording is only sure to replay exactly on the
build that made it.

The hooks are `HOOK_JOURNEY` in `SRC/hookgame.h`, nothing in the DOS builds, and
`port/game/journey.c`, which only reads the game's variables, so the log does not change a game
or its replay.

## Options

    --data DIR          the game folder (remembered)
    --home DIR          where settings and saved games go
    --game              start with GAME.EXE (a saved game with a character), not SAVAGE.EXE
    --menu              start with the title and menu, also with "Main menu at start" off
    --settings          open the settings screen before the game starts
    --fixes LIST        fix the original's faults: all, none, or names (--fixes list); off by default
    --enhance LIST      the enhancements: all, none, or names (--enhance list); off by default
    --replay NAME       watch a recording of recordings/ (--speed N: 1, 2, 4, 8, or 0 for full speed)
    --no-recording      do not record this time
    --journey FILE      write the Hero's journey to FILE, of a replay too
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
- **110 recorded sessions** of `GAME.EXE` (walking, looking, getting, dropping, moving, readying,
  throwing, resting, using things of every kind, the raft and the turtle, combat, the creatures
  and how they behave, grenades, trees and boulders, conversations, the paths people take, Triolo's
  spells, crafting, the inventory, saving, a long run across the map, the endgame,
  the whole quest from start to end, and one session for each fault a fix corrects and for each
  enhancement) were
  recorded in DOS. Each replays in the port with the same game state, memory, screen and
  saved games as in DOS, at every step. A few masked ranges the port has no counterpart for,
  such as Turbo C's run-time data, are left out of the comparison.
- **The enhancements**: DOS has no such run, so each session of theirs is also recorded in the port
  with the enhancement on, and later builds must still play that recording to the same state.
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
- Fixes for the smaller faults Ultima VI's code review found that this game shares:
  [FIXES.md](FIXES.md) lists them.
