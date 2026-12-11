# Engine breakdown: The Savage Empire (MS-DOS, Origin 1990, GOG release)

How the two programs SAVAGE.EXE and GAME.EXE work as software: the build, boot and the hand-offs
between the two programs, the main loop and its timing, memory, the world, rendering, input,
sound, files and the saved game, the conversation interpreter, the AI, the random numbers and
the platform details. The source is the C and assembly in `SRC_S/` (SAVAGE.EXE and the library
both programs share) and `SRC/` (GAME.EXE), which rebuild both executables byte for byte
([../README.md](../README.md), [../SRC_S/DECOMP.md](../SRC_S/DECOMP.md),
[../SRC/DECOMP.md](../SRC/DECOMP.md)).

The rules of the game (formulas, odds, quest flags) are in [MECHANICS.md](MECHANICS.md) and are
linked, not repeated. The differences with Ultima VI are listed in section 17 and in [FINDINGS.md](FINDINGS.md),
the layout of both executables in [MAP.md](MAP.md), and what the decompilation taught (compiler,
link, method) in [WRITEUP.md](WRITEUP.md) and [GAME_NOTES.md](GAME_NOTES.md).

**Nothing in this document was checked in the running game.** The docs on this branch record no
play-testing: the only DOSBox use they describe is compiling modules for comparison
([WRITEUP.md](WRITEUP.md) "How the work was organised"). The separate `portable` branch, not
merged into master, documents a native port and replays of recorded sessions of the DOS program
(its `docs/port/FIXES.md` and `docs/REPLAY.md`). Where this document mentions a fault that branch
reproduced, it says so. Everything else here is read from the source.

Conventions:
- A citation is `file` `Function` with its original address `C_SSSS_OOOO` (frame and offset in
  the load image, as in the `/*C_SSSS_OOOO*/` comment before each definition). A data address is
  a DS offset, `D_XXXX` or `DS 27E8`. Files without a folder are in `SRC/`; SAVAGE.EXE's are
  written `SRC_S/...`.
- Many variables still carry their address names (`D_6EFC`); the defining file's comment gives a
  name (TalkFlags). This document uses the name and gives the address once.
- **(inferred)** marks a conclusion drawn from the code but not stated in it or in the
  repository's docs. **(outside knowledge)** marks a claim that rests on facts outside the
  repository; it is rare.
- Hex numbers are written `0x..` as in the C sources, or with four digits for addresses.

---

## 1. Program structure & build

### Two programs

| Program | Size | Role | Sources |
|---|---|---|---|
| `SAVAGE.EXE` | 76,400 bytes, 699 relocations | the program the player starts: configuration, title, introduction, main menu, the story so far, character creation (Intanya's questions), the endgame; runs GAME.EXE | `SRC_S/` (70 entries in `SRC_S/modules.txt`) |
| `GAME.EXE` | 270,016 bytes, 3,240 relocations | the game | `SRC/` (53 entries in `SRC/modules.txt`) |
| `INSTALL.EXE` | | installer | not decompiled ([../README.md](../README.md)) |

Sizes and relocation counts are from [MAP.md](MAP.md). The two programs pass control to each
other with `execv`/`execl`, never returning (section 2).

### Toolchain

| Step | Tool | Evidence |
|---|---|---|
| C compiler | Turbo C++ 1.00, medium model, 8086; game modules `-d -mm -p -c -Z -O` (pascal), several with `-y` (line numbers); SAVAGE.EXE's program cdecl, its library `-G` | [../SRC/DECOMP.md](../SRC/DECOMP.md) "Rules of the sources", the `/* flags: */` first line of each C file |
| Assembler | TASM originally; MASM 3.0 `/Mx` reproduces the bytes | [../SRC_S/DECOMP.md](../SRC_S/DECOMP.md) "Rules of the sources" |
| Run-time library | Turbo C++ 1.00 `CM.LIB` with 1.01's `FARHEAP`, `NEARHEAP`, `FINDFIRS` appended (`CMSE.LIB`) | [MAP.md](MAP.md) "Toolchain" |
| Linker | TLINK 3.0 with `/i` | [WRITEUP.md](WRITEUP.md) "What the link needed" |
| Driver | `tools/se/sebuild.py --target savage` or `game`, `tools/se/secmp.py` per module | [../README.md](../README.md) "Building" |

How the compiler was identified, and the code-shape rules that decided how each line of C had to
be written, are in [WRITEUP.md](WRITEUP.md) and [GAME_NOTES.md](GAME_NOTES.md). They matter here
only because the sources keep Origin's shapes: duplicated statements, dead `else { x = x; }`
branches and odd declaration orders are there to reproduce the bytes.

### GAME.EXE's module map

GAME.EXE has Ultima VI's module order and names ([../SRC/DECOMP.md](../SRC/DECOMP.md); frames
from `SRC/modules.txt`):

| Frame | Module | Role |
|---|---|---|
| 0000 | C0M + `OSILIB/OSI_FILE.ASM` + CMSE.LIB | start-up, Origin's file routines (in C0M's `_TEXT`), run-time library |
| 0268 | `main.c` | `main`, configuration, memory set-up, palette, graphics data |
| 0359 | `gameloop.c` | `GameLoop`, the world clock `PassTime`, per-frame display |
| 05D0 | `console.c` | text windows, keyboard and mouse to commands, load/save |
| 08CB | `map.c` | map chunks, the 40x40 area, party moves between places |
| 09DA | `visible.c` | line of sight and light |
| 0A5D | `object.c` | the object table, area files, display stacks |
| 0E13 | `status.c` | status panel, inventory, weights, Ready/Unready |
| 0F79, 0F8D | `talk.c`, `talkdr.c` | conversation entry points and interpreter |
| 11FF | `spell.c` | Invoke (magic) |
| 130F | `npctrack.c` | movement, pathfinding, schedules, AI dispatch, turn scheduler |
| 1810 | `combat.c` | combat, derived attributes, combat AI |
| 1DBD | `objcmd.c` | cut scenes, Look/Get/Drop/Move/Use and the use handlers |
| 2667 | `egg.c` | creature generation |
| 2701 | `music.c` | the game's side of music and sound effects |
| 276B | `gfx.c` | graphics driver loading, missiles, sky bar, portraits, peer map, midgame pictures |
| 29D1 | `OSILIB/KBD.ASM` | BIOS keyboard |
| 29D8 | `rest.c` | Rest and the level-up dream |
| 2A81 | `disk.c` | floppy disks and drives |
| 2ABF-2B57 | `OSILIB/` | mouse, low-level DOS, delay, random numbers |
| 2B5C-2F30 | `../SRC_S/music.c`, `../SRC_S/LIB/` | Savage Empire's library: MIDI and sound effects, EMS and conventional heaps, LZW and `.lzc` libraries, DOS file I/O, timer, calibration |
| 2F43, 2F65 | `monsdata.c`, `msgs.c` | far data: monster class tables, messages |

Data-only modules: `gamestat.c` (the saved game-state block, DS 27E8-286C) and `PARTYTOP.ASM`
(DS 08A2). The link details (far data compiled huge model with class `FAR_DATA`, `SEGORDER.ASM`,
`BSS.ASM`) are in [../SRC/DECOMP.md](../SRC/DECOMP.md).

### SAVAGE.EXE's module map

`SRC_S/main.c` (frame 034C) holds the whole front end: drives and disks, the critical-error
handler, `.lzc` loading, configuration, `main`, title, introduction, menu, story, character
creation and the endgame. `title.c` (0636) is the animated title, `sprites.c` (071C) its
sparkles, `events.asm` (07D9) a timer/keyboard/mouse event library of which only Alt-X and Escape
are used. Frames 0731-08E2 are a newer version of Ultima VI's OSI library (shapes, text, video
mode, mouse, palette fades), 08E4 is `music.c` and 0AA0-0D23 the library shared with GAME.EXE.
The last three modules load the graphics drivers `TM.DRV` and `SUPERTM.DRV` and make drawing
surfaces (`SRC_S/LIB/tmdrv.c`, `screen.c`, `surface.c`). See `SRC_S/modules.txt` and
[MAP.md](MAP.md).

### The shared library

The library at GAME frames 2D17-2F30 is the same code as SAVAGE frames 0AA0-0D11, compiled once
by Origin and linked into both ([MAP.md](MAP.md) gives the frame pairs). The repository keeps one
source, `SRC_S/LIB/`, and GAME.EXE builds from it; `tools/se/shared.py` pairs the uninitialised
data, which sit at different addresses ([WRITEUP.md](WRITEUP.md) "Working with Ultima VI's
source"). GAME.EXE therefore has two file layers: Ultima VI's `OSI_open`/`OSI_read` in
`OSILIB/OSI_FILE.ASM`, used by the game modules, and the library's `DOS_open`/`DOS_read`
(`SRC_S/LIB/OSI*.ASM`), used by the `.lzc` loader and the music code (section 9).

---

## 2. Boot & initialization

### SAVAGE.EXE `main` (`SRC_S/main.c` C_034C_09F7)

| Step | What it does |
|---|---|
| 1 | Keeps `argv` for GAME.EXE, turns Ctrl-Break checking off and installs `Quit` as the Ctrl-Break handler (`setcbrk(0)`, `ctrlbrk(Quit)`) |
| 2 | `MEM_init(8)`: conventional heap and EMS (section 13) |
| 3 | Seeds `SeedRandom` with the second word of `gettime`, then draws that many `Random(0, 2)` (section 14) |
| 4 | Defaults: `soundCard = 3`, music off (`D_353E = 0`) |
| 5 | `FindDrives`; reads 6 bytes of `config.se`, then each command-line argument, through `ParseConfig` (C_034C_0865) |
| 6 | `LoadSuperTM(adapter)`: loads `TM.DRV` and `SUPERTM.DRV` (`SRC_S/LIB/tmdrv.c`); exits on failure |
| 7 | Loads `savage.pal` (three palettes), sets mode 13h (VGA), 0Dh (EGA) or 9 (Tandy), makes the screen and back-buffer surfaces, loads `savage.fnt` and the "insert disk" box (`create.lzc` 7) |
| 8 | `InitSound("savage.tim")`, `LoadMusic` (three songs of `music.lzc` into EMS); measures the machine with `DrvCalibrate` to choose frame skipping (`D_2BA2`) |
| 9 | If D, B or Y was given: `Endgame`. Else unless X: title (`PlayTitle`, `SRC_S/title.c` C_0636_0C6D), `Intro`, then `CheckSavedGame` and `MainMenu` |

`ParseConfig` letters: V/E/T adapter, M/K mouse or keyboard, N/P/A/R music (P counts as none
here), X skip the introduction, LA/LT the ending, D/B/Y with digits the time the game took. SAVAGE
numbers the adapters 0 VGA, 1 EGA, 3 Tandy (`D_2B68`).

`CheckSavedGame` (C_034C_2720) reads `savegame\objlist` whole (0x1D73 bytes) twice:
`GameInProgress` tests byte 0x1912 bit 0, which is flag 0 of NPC 0x21 (Intanya) in GAME.EXE's
layout, and `CharacterCreated` tests byte 0x1D72, GAME.EXE's `AvatarPortrait`. The main menu
(`MainMenu` C_034C_1577) offers "Journey onward" only when a character exists. `SaveCharacter`
(C_034C_25BC) writes the new character into the same file at fixed offsets: strength,
dexterity, intelligence, hit points (`2*STR + INT`), movement points, name, and sets bit 0 of
seven NPCs' talk flags (section 18, item 1, on one group of offsets that does not fit GAME.EXE's
layout).

"Journey onward" calls `StartGame` (C_034C_0540): fade out, insert disk 1, shut the sound and
memory down, text mode, `execv("GAME.EXE", argv)`. GAME.EXE gets SAVAGE.EXE's own arguments.

### GAME.EXE `main` (`main.c` C_0268_0813)

| Step | What it does |
|---|---|
| 1 | Seeds the random numbers from the time (`OSI_randomize`, then `now[1]` calls of `OSI_rand(0, 2)`); `MEM_init(8)` |
| 2 | Reads `config.se` and the arguments through `cfg_parse` (C_0268_073D): `$` driver option, V/E/T adapter (0, 1, 2 here), M/K, N/A/R/P music |
| 3 | Allocates the `.lzc` work area (0x3500 bytes, `D_3EB6`, also the library's `lzcWorkArea`) |
| 4 | `DISK_init` (drives), `OSI_lowInit` (int 24h and 23h handlers, CPU speed, `OSILIB/LOW.ASM`), installs `FileErrorHandler` (C_0268_0128) as the OSI error handler |
| 5 | Builds the scanline tables of the screen surface (`D_3268`) and the map surface (`D_9CE4`) for the mouse code |
| 6 | Mouse: save area, pointer shapes from `secursor.ptr`, `MOUSE_INIT` |
| 7 | `InitGraphicsDriver` (`gfx.c` C_276B_0005), `LoadPalette` (`sepal` on VGA), font (`system.lzc` entry 3); `ConsoleReady = 1` from here on, so file errors can be shown |
| 8 | Text windows, `ShowMainScreen` (`screen.lzc`), `MUS_InitDriver` (songs to EMS, `savage.tim`) |
| 9 | The fixed far tables (section 4) and ScratchBuf (0x7900 bytes) |
| 10 | `OBJ_InitLists`, then `InitGraphicsData` (C_0268_01D2): every remaining byte of conventional memory goes to the graphics driver, then `animdata` and `tileflag` are read |
| 11 | `MAP_InitChunkCache`, `GAME_Load` (`console.c` C_05D0_047A) |
| 12 | With no character (`AvatarPortrait == 0`): "You must first create a character.", then `execl("savage.exe", ..., cfg, "X")` |
| 13 | Mouse on, the area's song, `GameLoop` |
| 14 | On return: song 0, `OBJ_DeleteTmpBlocks`, shut the driver, sound and memory down, `exit(0)` |

Step 12 runs SAVAGE.EXE without `MEM_shutdown`, unlike the endgame's exec. The `portable`
branch's FIXES.md (SE-002) reports that the EMS pages stay taken, so the GAME.EXE started after
character creation finds no EMS and plays without music.

### The three hand-offs

| From | To | Where | Arguments |
|---|---|---|---|
| SAVAGE.EXE menu | GAME.EXE | `SRC_S/main.c` `StartGame` C_034C_0540 | SAVAGE.EXE's own `argv` |
| GAME.EXE, no character | SAVAGE.EXE | `main.c` `main` | the configuration string (`BuildConfigString` C_0268_0708) and "X" |
| GAME.EXE, last cut scene | SAVAGE.EXE | `objcmd.c` `Cutscene5` C_1DBD_077E | configuration, `D`/`B`/`Y` with the day, month and year, `LA` or `LT` by flag 5 of NPC 2 or NPC 0x33 |

`Cutscene5` deletes the temporary area files and does not save (its comment, and
[FINDINGS.md](FINDINGS.md)). Both GAME.EXE execs sit in an endless loop, so a failed exec retries
for ever **(inferred)**. `BuildConfigString` writes the music letter from `MusicAdapterLetters`
indexed by `MusicAdapter`, which is 1 for both AdLib and Roland, so only `n` or `a` come out (the
comment at DS 00E1 says so); a Roland configuration comes back to SAVAGE.EXE as AdLib
**(inferred)**.

---

## 3. Main loop & timing

### `GameLoop` (`gameloop.c` C_0359_1A65)

On entry: if flag 0 of NPC 0x21 is clear (new game), Intanya's conversation runs and the date is
set to 1/1/0; then `InitNPCTracker`, `PassTime(0)`, `VIS_UpdateView`, the map is faded in and the
prompt printed. Each pass of the loop:

1. `RefreshStatus`, then `CON_getch` (the wait for input, below).
2. Letter keys become command codes and start a target selection (A, T, L, G, D, M, U, R; Ctrl-S
   is save, B combat mode). `0`-`9` switch to party or solo mode.
3. The command runs. Get, Drop, Move, Use, Talk and Look wait for a second `CON_getch` that must
   return 0x8E ("target chosen"), then call `CmdGet`, `CmdDrop`, `CmdMove`, `CmdUse`,
   `TALK_talkTo` or `CmdLook` (`objcmd.c`). Attack calls `COMBAT_attack`, Rest `REST_Command`,
   a direction 0x80 `PartyAdvance`.
4. End of turn, unless the command was exit (0x12D): a pending "disk full" choice (restore or
   save), then `RunNPCTurns` (`npctrack.c` C_130F_4C0F), a combat outcome song, the prompt.

The loop ends only on 0x12D (Ctrl-E, Ctrl-Q or Alt-X, confirmed with Y). The debug keys (Alt
combinations 0xD5-0xFC) work only when flag 6 of NPC 1 is set; see [MECHANICS.md](MECHANICS.md)
"Debug keys". The command codes are listed in `console.c`'s header comment.

### The turn scheduler

`RunNPCTurns` gives every actor (objects 0-0xFF) on the party's level inside the 40x40 area
turns in proportion to its dexterity, until it is the turn of a character in mode 2 (commanded).
When no actor has points left, everyone gets its dexterity again and `PassTime(1)` runs. The
scheduling rule is in [MECHANICS.md](MECHANICS.md) "Movement points and turns". As software it is
a loop over 256 entries per pick, calling `NPC_TakeTurn` and `FlushViewIfDirty` after each actor,
and `SetActive` to hand control to whichever party member's turn it is.

### What drives time

Game time is not tied to the real clock. It advances only through `PassTime(minutes)` (C_0359_11B6):

| Caller | Minutes |
|---|---|
| `RunNPCTurns`, each new round of points | 1 |
| `CheckGatesAndEntrances` (C_130F_2404), each step of the leader | 1 |
| `COMBAT_breakOff` (C_1810_023B) | 1 |
| `REST_Command` (C_29D8_050B), each step of a rest | 20 |
| cut scenes in `objcmd.c` | up to the next hour, or 60 |
| debug key 0xD7 | 60 |
| `GAME_Restore`, `GameLoop`, `map.c` moves | 0 (refresh only) |

`PassTime` runs the per-minute work (spell timers, the explosive's fuse, torches, status effects,
poison, terrain), the calendar (60 minutes, 24 hours, 28 days, 12 months), `UpdateSchedules` once
per hour passed, the sky tile, and the ambient light; any change of light rebuilds the view.
The rules are in [MECHANICS.md](MECHANICS.md) "The clock and the calendar".

### The wait for input and real time

All real-time activity happens while the game waits for a key. `CON_getch` (`console.c`
C_05D0_22C8) calls `CON_ReadCommand` (C_05D0_1B11), which polls the keyboard and the mouse
through `CON_prompt` (C_05D0_0E2D). Each poll that finds no key draws one frame of the animated
cursor and then either:

- with `AnimateAtPrompt` set: `DisplayTick` (C_0359_0CD4: rebuild the view if dirty; when
  `MapAnimEnabled`, animate the tiles and some creatures and redraw the map window; shake the
  screen at random, more often the nearer the party is to (0x9D, 0x89) of level 3, once flag 2
  of NPC 1 is set) and `PaletteAnimation` (C_0268_0574), with no delay;
- otherwise: `PaletteAnimation` on VGA and `TimerDelay(150000)`.

So the animation rate while animating is set by how long a frame takes to draw, not by a timer
**(inferred)**; whether the graphics driver waits for the vertical retrace is not visible in the
repository (section 18). Conversations, cut scenes and disk prompts clear `AnimateAtPrompt`.
The music jingles that wait for the song's marker (`MUS_CombatSong` C_2701_04D7 and its
siblings) loop up to 100 times on `DisplayTick` plus `TimerDelay(150000)`.

The only fixed-rate clock is the timer interrupt, reprogrammed by `InitSound` to 60 Hz (7,680 Hz
for sound card 3) for the music (section 8). `OSI_lowInit` measures `CpuSpeed` on int 1Ch
(`OSILIB/LOW.ASM` `measureCpuSpeed`), but no C code reads it and `OSI_delay` has no caller in
the C sources **(inferred** from a search of `SRC/`**)**.

In SAVAGE.EXE, `Wait` (C_034C_0662) uses `TimerDelay(ms * 2383)` and `DrvCalibrate`
(`SRC_S/LIB/CALIB.ASM`, counted on the timer interrupt) chooses the title's speed (`TitleSpeed`
C_0636_0C29) and frame skipping.

---

## 4. Core data structures & memory layout

### GAME.EXE's data segment

From [../SRC/DECOMP.md](../SRC/DECOMP.md) "The data segment":

| DS | What |
|---|---|
| 0000-00A7 | C0M's data |
| 00A8-2B34 | the game modules' initialised data, in link order |
| 27E8-286C | (inside the above) `gamestat.c`, the block saved whole |
| 2B34-2BE6 | the OSI assembly's data, the random seed at 2BE2 |
| 2BE6-3268 | Savage Empire's library and CMSE.LIB data |
| 3268-EEB2 | the game's uninitialised data (`BSS.ASM`, zeros in the file) |
| EEB2-EFDC | CMSE.LIB's uninitialised data |
| EFE0-F060 | start-up stack segment; the game's stack is at the top of DGROUP |

### The object table

Every object is an index into parallel arrays (`object.c` header):

| Array | DS | Per object | Contents |
|---|---|---|---|
| `ObjStatus` | 329C | 1 byte | flags; bits 0x18 say where the object is (0 map, 8 in a container, 0x10 in an inventory, 0x18 equipped) |
| `ObjPos` | 78E4 | 3 bytes | packed x (10 bits), y (10 bits), z (4 bits), or the holder |
| `ObjShapeType` | 9CFA | word | type, frame << 10 |
| `Amount` | 54F0 | word | quantity, quality << 8 |
| `Link` | C17C | word | next object in the single list |

The arrays have 0xC00 entries **(inferred** from the gap to the next variable in each case:
`ObjStatus` 329C to `Mouse` 3E9C, `ObjPos` 78E4 to `MapSurface` 9CE4**)**. Numbers 0-0xFF are
actors (0xC0-0xFF temporary monster slots with their own free list), 0x100 is the list head,
0x101-0xBFF ordinary objects. One list starting at `Link[0x100]` chains every loaded object, map
objects sorted by (y, x) and each holder's contents after it. `MapObjPtr` (D_D98C, 40x40 words)
caches the first object of each square of the area.

Actors have more arrays of 0x100 entries: `NPCStatus` (D_6CF0), strength, dexterity,
intelligence (D_53E8, D_4606, D_7644), experience (D_51E4, words), hit points (D_6DF4), level
(far, D_4EEC), `NPCMode` (far, D_4706), `NPCComMode` (far, D_53E4), `MovePts` (D_44FA),
`OrigShapeType` (far, D_B53E), talk flags (`TalkFlags` D_6EFC and the far D_3298), `NPCFlag`
(far, D_4602) and others. All of them go into the saved game (section 9).

### Fixed far blocks

`main` allocates these once, zeroed, with `__MemAlloc` (C_0268_000B), which exits if memory is
short:

| Block | Size | Use |
|---|---|---|
| TerrainType, TileFlag, BaseTile, TileFlag2 | 0x800 each | tile properties (`tileflag`) and the first tile of each object type (`basetile`) |
| TypeWeight | 0x400 | weight of each type |
| Schedule | 3000 | NPC schedules (`schedule`) |
| eleven 0x100-byte tables, one 0x200 | | per-actor data listed above |
| ChunkIndexBuf (D_BAFA) | 0x600 | chunk indexes of the loaded map window |
| ScratchBuf (D_50F6) | 0x7900 | see below |

ScratchBuf is several buffers at once: the 176x176 back buffer of the map view (main.c's
comment), the driver's work buffer (`GrInfo->pWorkBuf`), the area file being read or written
(`object.c`'s `BLK_*` macros), the conversation script (`TalkBuf` D_6EF8 is the same pointer), the
pathfinder's bucket queue (`npctrack.c` header) and, from offset 0x36B0, `look.lzc`
(`GetTileString` C_0A5D_39F8). The users take turns, and the map is redrawn after each
**(inferred)**.

### The game-state block

`gamestat.c` (DS 27E8-2869) holds the clock, the active member, `MapX`/`MapY`/`MapZ`, spell
timers, the explosive's fuse, path slots, `InCombat`, `SoloMember`, `AvatarPortrait` and Ultima
VI leftovers (moonstones, moons, karma). It is read and written as one block from `IsOnQuest` to
`GameStateEnd`, so its order cannot change (the file's comment). Its fields are described in
[MECHANICS.md](MECHANICS.md) "The saved game".

---

## 5. World representation

### Ground tiles

`map.c`'s header describes two files on disk 8:

- `chunks`: blocks of 8x8 tiles, 64 bytes each, numbered by a 12-bit index.
- `map`: chunk indexes packed two per three bytes. The surface (z 0) is 1024x1024 tiles, cut
  into 8x8 superchunks of 16x16 chunks (0x180 bytes each, file offset `id * 0x180`). The
  underground levels are 32x32 chunks (256x256 tiles, 0x600 bytes) at `0x6000 + (z - 1) * 0x600`.

`MAP_LoadChunkIndexes` (C_08CB_00D0) keeps a 2x2 window of surface superchunks in ChunkIndexBuf
and moves it only as far as needed; the world wraps at 8 superchunks. An underground level is
read whole. Coordinates wrap with mask 0x3FF on the surface and 0xFF underground
(`MapCoordMask`, `RunNPCTurns`).

`MAP_BuildArea` (C_08CB_02FA) keeps a 40x40-tile area (`AreaTiles` D_470A), aligned on chunks,
with its origin at `(MapX - 16) & 0x3F8`. When the origin changes it copies 5x5 chunks into it
from a cache of 16 chunks (D_B6FA, LRU per the header), re-places actors that are missing from
`MapObjPtr`, drops far-away temporary objects (`OBJ_PurgeFarLocals`) and hatches the eggs of the
area (`EGG_hatchArea`, `egg.c` C_2667_08E0). The 11x11 view is a window into this area
(`ViewX`, `ViewY`).

### Objects on disk

Objects are kept in memory only for the 2x2 outdoor areas of 128x128 tiles around the party, or
for the current underground level (`object.c` header; `LoadNewRegions` C_0A5D_3083). The rest
lives in `savegame\objblkXY` files: X and Y are letters 'A' + column and 'A' + row of the 8x8
outdoor areas, and underground level z uses the letter 'A' + z - 1 followed by
`i` (`OBJ_UnloadDungeon` C_0A5D_2EC0). A file is a word count then 8 bytes per object: status, packed position,
shape, amount; at most 0x800 objects are read (`OBJ_LoadArea` C_0A5D_2CFD). On reading, the
objects get free numbers and are linked into the list (`__ObjectsDeserialize` C_0A5D_2AE0).

An area left behind is written to `objblkXY.tmp` (`OBJ_WriteBlockFile` C_0A5D_261B) and flagged
in `ObjBlkTmpPending` (64 outdoor areas and 5 levels). Saving renames every pending `.tmp` over
its real file (`OBJ_CommitBlocks` C_0A5D_32CC); restoring or quitting deletes them
(`OBJ_DeleteTmpBlocks` C_0A5D_25CC). The real files therefore change only on save
**(inferred)**. On a full disk the player chooses Save or Restore (`DISK_full`), and
`OBJ_WriteBlockFile` either stops writing or commits everything and asks for a save
(`DiskFullChoice = 'G'`), which `GameLoop` runs at the end of the turn.

The `portable` branch's FIXES.md (SE-008) reports that objects that do not fit in the table
(2,815 ordinary slots) are dropped when an area loads, and the next save writes the area without
them.

### Places and moves between them

`map.c` moves the whole party: gathering on the leader (`PartyEnter` C_08CB_0564, members taken
off the map to z 6), spreading out (`PartyExit`), `PartyTeleport` (C_08CB_07FE), entrances and
teleporters (`GoThroughEntrance`, `GoThroughTeleporter`) and waking after defeat
(`PartyResurrect` C_08CB_0C73). Each ends in `MAP_LoadAround` (C_08CB_053A): object regions,
chunk indexes, the area. The rules of entrances and death are in [MECHANICS.md](MECHANICS.md).

---

## 6. Rendering

### The graphics driver

GAME.EXE does not draw pixels itself (except palette registers). `InitGraphicsDriver` loads entry
0, 1 or 2 of `system.lzc` (VGA, EGA, Tandy; entry 3 is the font, which an adapter 4 would also
load) into paragraph-aligned memory and calls its entry 0 with the video mode from
`GrDriverParam` (0x13, 0x0D, 9) plus the `$` option. It fills the driver's state block (`GrInfo`
D_ED0C, `struct tGr` in `main.c`) with callbacks: `DISK_confirm`, `LoadFileGr`, `OSI_open`,
`OSI_read`, `OSI_close`. Every later call goes through `GrDriver` (D_ED10): the offset part of
the far pointer is set to the entry and the pointer called (`GR_*` macros, defined in each module):

| Entry | Macro | Use (from the call sites) |
|---|---|---|
| 0x00 | `GR_INIT` | start the driver, returns its state block |
| 0x03 | `GR_SHUTDOWN` | back to text mode |
| 0x06, 0x09, 0x12 | `GR_SET_COLOR`, `GR_PUT_PIXEL`, `GR_FILL_RECT` | primitives |
| 0x15 | `GR_SCROLL_RECT_Y` | scroll a text window |
| 0x1E | `GR_PUT_CHAR` | a character |
| 0x24, 0x27 | `GR_INIT_PALETTE`, `GR_CYCLE_PALETTE` | palette on EGA/Tandy |
| 0x2A | `GR_INIT_MEMORY` | give the driver its memory |
| 0x2D, 0x42 | `GR_PUT_TILE_SCREEN`, `GR_PUT_TILE` | a 16x16 tile to the screen, or to the back buffer |
| 0x30 | `GR_DRAW_BITMAP` | a full picture (`screen.lzc`) |
| 0x33, 0x36, 0x39 | `GR_DEFINE_SPRITE`, `GR_DRAW_SPRITE`, `GR_SAVE_SPRITE_BG` | missiles |
| 0x45, 0x48 | `GR_COPY_TO_SCREEN`, `GR_FADE_TO_SCREEN` | back buffer to screen |
| 0x4B | `GR_SET_ANIM_FRAME` | make a tile number show another tile's picture |

The drivers themselves are data files and are not decompiled; the table's third column is read
from how the game calls them. The tile graphics live in the driver's memory: `InitGraphicsData`
gives it all conventional memory left minus 16 bytes, and prints "Insufficient memory. See your
Ref Card." if the driver reports none. Debug key 0xFC shows the kilobytes it got.

`main.c` also builds scanline tables for CGA and Hercules (adapters 3 and 4), but `cfg_parse`
only sets 0-2, so that code is unreachable **(inferred)**; it is Ultima VI's (`GrAdapter`'s
comment).

### The screen

| Region | Where | Code |
|---|---|---|
| map window | screen x 8-167, y 16-159, copied from the back buffer | `DrawMapWindow` C_0359_0B23 |
| sky bar | the strip above the map, y 0-15 | `DrawSkyBar` C_276B_1756: sun or moon by the time of day, a cave ceiling underground, frame tiles from 0x160, a middle ornament at x 64-95 (0x177/0x178 in combat) |
| status panel | text window 1, columns 23-38, rows 1-13 | `status.c`, `RefreshStatus` |
| messages | text window 3, columns 23-38, rows 16-23 | `CON_printf` |
| conversation | text window 2, columns 2-19, rows 3-18, over the map | `TalkDriver` |

Text windows are 8x8-character rectangles (`struct tClipInfo`) with flags for word wrap,
centring, capitalisation, runes, "more" paging and scrolling; `CON_putch` (C_05D0_2B58)
interprets the escapes of messages and scripts (`console.c` header). The main screen frame is
`screen.lzc` entry 0, drawn once.

### Drawing the map

1. `VIS_UpdateView` (`visible.c` C_09DA_0327) flags what each object near the party does to sight
   and light, then flood-fills from the party and from every visible light source
   (`VIS_FloodFill`), and builds the 11x11 tile view (`Tile_11x11` D_C08A): unseen squares get
   tile 0xFF, dark ones 0x1BC, and walls seen from one side get a variant showing only their
   visible faces.
2. `ShowObjects` (`object.c` C_0A5D_3577) builds a display stack per view cell (`Obj_11x11`,
   `CellObjTile`, `CellObjNext`), with outlines for invisible or protected actors, the parts of
   multi-tile creatures, and darkness on badly lit cells.
3. `DrawMapWindow` puts each cell's tile and stack into the back buffer, adds the target cursor
   (tile 0x17C direction, 0x17D target) and the mouse pointer, then copies or fades the window to
   the screen.

`VisibilityDirty` defers step 1 to the next `DisplayTick` or `FlushViewIfDirty`.

### Animation and palette

Animated tiles come from `animdata` (up to 32 entries: tile, first frame, mask, shift);
`AnimateTilesAndActors` (C_0359_0030) computes each frame from a frame counter and sets it with
`GR_SET_ANIM_FRAME`, so every copy of a tile animates together. The same routine turns the
pointer of an object of type 0x10B and plays idle animations of some creatures. On VGA,
`PaletteAnimation` writes the DAC directly (ports 3C8h/3C9h): colour 0xFF pulses between grey
levels 12 and 19 (through int 10h), two groups of eight colours (0xE0-0xE7, 0xE8-0xEF) rotate one
step per call and three groups of four (0xF0-0xFB) one step every second call; EGA and Tandy delegate to
`GR_CYCLE_PALETTE`. `PassTime` also sets the picture of one tile (`BaseTile[0x92] + 3`) from the time
of day with `GR_SET_ANIM_FRAME` and redraws the sky bar.

### Effects

`gfx.c` draws missiles as up to 16 sprites moving on Bresenham lines in the back buffer, with a
dirty rectangle copied to the screen (`Missiles` C_276B_0390); explosions, webs and hail build on
it. It also has the screen shake, portraits (`DrawPortrait` C_276B_1953: a face from
`faces.lzc` over a background from `bkgrnd.lzc` chosen by place and time), the paper doll, the
peer map (`PeerMap` C_276B_2008) and the midgame picture sequences (`ShowMidgame` C_276B_245A,
`MIDGAMEn.LZC`).

### SAVAGE.EXE

SAVAGE.EXE draws through `TM.DRV` and `SUPERTM.DRV`, loaded from `.lzc`-style libraries by video
kind, and calls their entry points through far function pointers (`D_3516` clear, `D_2BC6` draw a
shape, `D_2BBA` copy a surface, `D_34FE` dissolve: `SRC_S/main.c` declarations). It works on two
surfaces, the screen and a back buffer, and fades with the OSI library's `FADE_in`/`FADE_out` on
VGA. Mode numbers for each adapter are in `SRC_S/drvdata.c`.

---

## 7. Input

### Keyboard

`KBD_GetKey` (`OSILIB/KBD.ASM` 29D1:000E) reads the BIOS keyboard (int 16h). With a non-zero
argument it empties the buffer and keeps only the last key. It returns ASCII, or 0x100 + the scan
code for extended keys, and maps the numeric keypad, keypad minus and plus, and backspace to
scan-code form. There is no keyboard interrupt handler in GAME.EXE.

`CON_ReadCommand` (C_05D0_1B11) turns keys and mouse clicks into command codes: direction keys to
0x80 plus a direction, Alt+letter to a default command, and, depending on `SelectMode` (0 none,
1 target cursor on the map, 2 slot cursor in the equipment view), Enter, Space, Escape, Tab and
the digits. It also handles the status view hot keys. `CON_getch` then runs the status-panel
commands itself (views, next and previous member, containers, Ready, Unready) and returns only
commands for `GameLoop`. Line input for conversations is `CON_gets` (C_05D0_2494).

### Mouse

The mouse is polled, not interrupt driven: `MOUSE_SERVE` (`OSILIB/MOUSE.ASM`, int 33h) is called
from the prompt, the disk prompt, rest and the music jingles (21 call sites in five modules of
`SRC/`). The pointer is
drawn by the game: `MOUSE_DRAW` and `MOUSE_SAVE_BG` go through the graphics driver, and over the
map it is drawn into the back buffer so that the next copy keeps it. `mkMouseDir` (C_05D0_1011)
turns the pointer position into a direction. With a default command set (Alt plus a command
letter), picking a square while aiming freely runs that command (code 0xA9, `CON_ReadCommand`).

### SAVAGE.EXE

SAVAGE.EXE uses Turbo C's `getch`/`kbhit` (`GetKey` C_034C_0627, extended keys as 0x100 + scan
code) and its own `events.asm` only for Alt-X and the Escape flag. Ctrl-Break calls `Quit`.

---

## 8. Sound & music

### The library: `SRC_S/music.c` (GAME frame 2B5C)

Savage Empire's music code plays standard MIDI files (MThd/MTrk, formats 0-2, up to 32 tracks)
with Origin's 0xFE loop events, and sound effects as sequences of 8-byte steps on MIDI channels
2-9, borrowed from the music and given back (the file's header). Its parts:

- `LoadSoundDriver` (C_08E4_14D2) loads entry `soundCard - 1` of `strax.drv` and of the timbre
  library (`savage.tim`), and takes ten entry points from the driver's header.
- `InitSound` (C_08E4_164A) sends AdLib-specific set-up calls for card 2, sets the timer to 60 Hz
  (7,680 Hz for card 3) with `SetTimerRate` (`SRC_S/LIB/PIT.ASM`) and hooks int 8.
- `SoundTimer` (C_08E4_12B3), the interrupt handler, steps the fade, plays the MIDI events due
  (mapping the song's EMS pages in and out around it), starts the queued next song and steps the
  sound effects (`SfxTick`), then chains to the previous handler. `PIT.ASM`'s handler calls the
  BIOS tick at about 18.2 Hz.
- `PlaySound`, `StopSound`, `FadeOutMusic`, `PlaySong`, `FadeToSong`, `SetNextSong`.

`soundCard` is 1 Roland, 2 AdLib, 3 a third driver, 0 none (`SRC/music.c` header).

### The game's side: `music.c` (frame 2701)

`MUS_InitDriver` (C_2701_000A) loads the 18 songs of `music.lzc` into EMS only (`MEM_alloc(size,
4)`), printing "No EMS found; no music possible." without it, then calls `InitSound`. Songs are
chosen by place and event (`MUS_PlayAreaSong` C_2701_01F1: level 3, underground, combat, or one of
two overland songs at random). Jingles wait for the song's marker (`musicMarker`) before queuing
the next song. `MUS_PlaySfx` (C_2701_0648) plays one of 34 effects. Ctrl-Z toggles `SoundFlag`.
The list of songs by use is in the header of `music.c`.

The configuration letter P differs between the programs: SAVAGE.EXE's `ParseConfig` treats it as
no music, GAME.EXE's `cfg_parse` sets `soundCard = 3` with `SoundFlag` on but `MusicAdapter` off.

### SAVAGE.EXE

`LoadMusic` (C_034C_0592) loads three songs into EMS (`music.lzc` 0x12, 0 and 0x13). The title
plays its song, but `MainMenu` and `Endgame` start the menu song only when `D_353E == -1`, and
`main` only sets it to 0 or 1, so the menu and the ending are silent **(inferred** from the code;
the `portable` branch's FIXES.md, SE-010, reports the same**)**.

---

## 9. File I/O, data formats & saving

### Two file layers

| Layer | Routines | Errors | Used by |
|---|---|---|---|
| Ultima VI's OSI file assembly, `OSILIB/OSI_FILE.ASM` | `OSI_open`, `OSI_read`, `OSI_write`, `OSI_create`, `OSI_delete`, `OSI_rename`, `OSI_copy`, `OSI_fileSize` | `OSI_ErrorHandler`, set to `FileErrorHandler` | the game modules |
| Savage Empire's library, `SRC_S/LIB/OSI*.ASM` | `DOS_open`, `DOS_read`, `DOS_write`, `DOS_seek` | `osiError`, `osiErrorHandler` | `.lzc` libraries, music, SAVAGE.EXE |

`OSI_read(fd, pos, n, buf)` with `pos = -1` reads on from the current position, which the
loaders use to read consecutive tables. `FileErrorHandler` (C_0268_0128) ignores short reads and
deleting a missing file, reports a short write as "disk full", and otherwise prints the DOS
error and waits for a key: Ctrl-C or Escape give up, any other key retries. The library's
`DOS_read`/`DOS_write` map EMS pointers (segment C000h and up) into the page frame first.

### `.lzc` libraries

A library starts with its total length (a long), then one long per entry: the offset, with the
entry's type in the high byte (1 = LZW compressed); the first offset gives the entry count
(`SRC_S/LIB/LIBOPEN.C` header). A compressed entry starts with its uncompressed length.
`LZC_load` (`SRC_S/LIB/LZC.C`) decompresses with Origin's LZW, the same as Ultima VI's: 9-12 bit
codes, 256 clear, 257 end, a 0x3000-byte dictionary plus an input buffer (`SRC_S/LIB/LZW.ASM`).
`tools/se/lzw.py` reimplements it for the dialogue exporter.

### Files read by GAME.EXE

| File | Disk | Read by | Contents |
|---|---|---|---|
| `config.se` | | `main` | 6 configuration letters |
| `system.lzc` | 4 | `InitGraphicsDriver`, `main` | graphics drivers 0-2, font 3 |
| `sepal` | 1 | `LoadPalette` | VGA palette, 0x300 bytes |
| `screen.lzc` | 1 | `ShowMainScreen` | the main screen frame |
| `secursor.ptr` | | `main` | mouse pointer shapes |
| `animdata` | 1 | `InitGraphicsData` | animated tiles |
| `tileflag` | 1 | `InitGraphicsData` | terrain flags, tile flags, type weights, tile flags 2 |
| `schedule`, `basetile` | 1 | `GAME_Load` | NPC schedules, first tile of each type |
| `map`, `chunks` | 8 | `map.c` | ground tiles (section 5) |
| `savegame\objlist` | 8 | `GAME_Load`, SAVAGE.EXE | actors and game state |
| `savegame\objblkXY[.tmp]` | 8 | `object.c` | objects of an area |
| `talk.lzc` | 4 | `LoadConversation`, `HasConversation` | conversation scripts |
| `look.lzc` | | `GetTileString` | names of tiles and objects |
| `faces.lzc`, `bkgrnd.lzc` | | `gfx.c` | portraits and their backgrounds |
| `MIDGAMEn.LZC` | | `ShowMidgame` | cut-scene pictures and texts |
| `music.lzc`, `savage.tim`, `strax.drv` | 7, 5 | `music.c`, library | songs, timbres, sound driver |

Disk numbers are the `DISK_confirm` arguments at the call sites; blank means the call site does
not select one.

### The saved game

`savegame\objlist` (0x1D73 bytes) is the actors' arrays and the game-state block written in a
fixed order by `GAME_Save` (`console.c` C_05D0_08B7) and read back by `GAME_Load` (C_05D0_047A).
The offsets are tabulated in [MECHANICS.md](MECHANICS.md) "The saved game". `MovePts` is written
twice. Before writing, `GAME_Save` puts party members aboard a vehicle back on the map and
commits the area files (section 5). There is one save slot. After a save, `GameLoop` calls
`GAME_Restore` (C_05D0_03A2), which reloads everything from disk.

`GAME_Load` also reads `schedule` and `basetile`, rebuilds the NPC links (`OBJ_RelinkNPCs`),
copies the saved `IsOnQuest` into script variable `#Q`, and places the map on the active member.

### Disks

`disk.c` keeps Ultima VI's eight disk numbers and maps them to three floppies ("DISK 1" to
"DISK 3", `DiskNames` DS 2A64). A disk is recognised by a file `se.<n>` in the current directory
of a drive (`DISK_IsInDrive` C_2A81_000A); `DISK_ScanDrive` registers every disk whose marker is
on the same drive, so a hard-disk install answers every request at once and never prompts.
Several markers must therefore sit on each floppy **(inferred)**. `DISK_confirm` (C_2A81_0098)
asks for the disk and searches every removable drive; numbers 100, 101 and 102 stand for 3, 3
and 4. SAVAGE.EXE has its own copy of the same logic (`IsDiskIn`, `SelectDiskDrive`, `InsertDisk`
in `SRC_S/main.c`).

---

## 10. Conversation

Scripts are entries of `talk.lzc`, chosen by `LoadConversation` (`gfx.c` C_276B_1BFC): NPC *n*
below 0x40 uses entry *n* - 2, NPCs 0x40-0x97 share entries 0x3E-0x48 eight to an entry, NPCs
0x98-0xBF have none, and monster slots 0xC0-0xFF have entries 0x49-0x4C for four creature types.
The script goes into `TalkBuf` (ScratchBuf).

`talkdr.c` is Ultima VI's interpreter with changes (its header): a byte stream where bytes below
0x80 are text and the rest opcodes; expressions in postfix order evaluated on a small stack of
longs by `parse_factor` (C_0F8D_0543); integer and string variables `#0`-`#Z` and `$0`-`$Z`
(`VarInt` D_B5FA, `VarStr` D_B66E); 16 flags per NPC split between `TalkFlags` (bits 0-7) and the
far D_3298 (bits 8-15). `TalkDriver` (C_0F8D_20C8) checks whether the target can talk, loads the
script, takes the name up to `OP_DESC` as `$N`, shows the portrait, prints "You see" and the
description, runs the main section, then loops: input (`OP_ASKTOP` and the `OP_GET*` forms) and
keyword blocks matched by `TALK_MatchKeywords` (C_0F8D_1FA8). The new opcode 0xD1 runs scripted
events in the engine (`TALK_Event` C_0F8D_15A2). `TALK_initTalk` (`talk.c` C_0F79_000E) sets the
predefined variables.

The script format, opcode table, variables, flags and every event are documented in
[MECHANICS.md](MECHANICS.md) "Conversations and quest progression"; `tools/se/dialogue_export.py`
disassembles all 68 non-empty scripts into [../dialogue.json](../dialogue.json).

---

## 11. AI, schedules & pathfinding

`npctrack.c` holds the movement and AI of every actor (its header):

- **Passability.** `CanMoveTo` (C_130F_0265) serves the party, NPCs and creatures, including 2x2
  bodies, creatures made of several objects and tile edge flags that open one side of an
  impassable tile. `UpdateMoveFrame` turns all parts of a creature together.
- **AI dispatch.** `NPC_TakeTurn` (C_130F_4121) switches on `NPCMode`: combat modes call the
  `COMBAT_AI_*` routines of `combat.c` (assault, range, berserk, retreat, like, unfriendly,
  immobile, tangle), schedule modes call path following (`__DoOnPath`), wandering
  (`WanderRandomly`) or loitering (`LoiterNear`). Creatures with `ObjStatus & 0x80` are berserk
  whatever their mode. An actor that spent no points loses 10.
- **Schedules.** `UpdateSchedules` (C_130F_4F1B), once per game hour, picks each scheduled NPC's
  (0x02-0x97) entry for the hour and day of the week from `Schedule` (5-byte entries: time byte,
  action, position; per-NPC ranges from `SchedPointer`) and sets mode 0x81 (find path).
  `StartScheduleAction` begins the scheduled action on arrival; `TeleportToSchedule` moves NPCs
  that are off the area.
- **Pathfinding.** `PTH_FindPath` (C_130F_32AD) runs a bidirectional uniform-cost search on the
  40x40 area with a bucket queue in ScratchBuf; at most 8 paths are stored run-length encoded in
  path slots. `PTH_SearchPaths` (C_130F_4847), once per turn, runs at most three searches and three
  teleports. A goal or NPC outside the area is handled by teleporting or by searching toward the
  area's edge.
- **Party movement.** `PartyAdvance` (C_130F_24C3) moves the leader; `MoveFollowers` keeps the
  others in formation; `Board`/`Unboard` handle vehicles (the vehicle is actor 0, and
  `IN_VEHICLE` means `Active == PartySize`).

Actors outside the 40x40 area do not act; scheduled walkers there are teleported or re-pathed
(`RunNPCTurns`). The behaviour of each mode is in [MECHANICS.md](MECHANICS.md) "NPC schedules" and
"Combat AI".

---

## 12. Rules-engine implementation

The rules are plain C spread over the modules, with no data-driven rule tables beyond a few far
arrays:

| Rules | Where |
|---|---|
| attack, damage, armour, death, experience, explosives, boulders, multi-part creatures | `combat.c` (`COMBAT_attack` C_1810_3B65, `__TryHit`, `__DoHit`, `LoseHP` C_1810_289B, `COMBAT_Kill` C_1810_25AD) |
| monster classes | `monsdata.c`, far segment 2F43: `MonsterTypes` and byte tables of 48 for strength, dexterity, intelligence, armour, damage, hit points, alignment, plus `MonsterFlags`; indexed by `GetMonsterClass` (`egg.c` C_2667_004F) + 1 |
| creature generation | `egg.c` (`EGG_generate` C_2667_015D) |
| magic | `spell.c` (`SPELL_Invoke` C_11FF_0F07, `SPELL_Execute` C_11FF_0D96) |
| object use, get, drop, move, look | `objcmd.c` |
| weight, equipment slots, Ready | `status.c` (`GetWeight` C_0E13_05A6, `STAT_Ready` C_0E13_12D4) |
| time, status effects, terrain | `gameloop.c` (`PassTime`, `TerrainDamage` C_0359_0DA8) |
| rest and levels | `rest.c` (`REST_Command`, `REST_LevelUp` C_29D8_01F8) |
| quest state | talk flags, set by scripts and a few engine routines (section 10) |

Object, tile and NPC numbers are written as numbers in the code, with comments where known,
because Ultima VI's constants do not apply ([../SRC/DECOMP.md](../SRC/DECOMP.md) "Where to start
from"). Far messages are in `msgs.c` (segment 2F65). The rules themselves are in
[MECHANICS.md](MECHANICS.md).

---

## 13. Memory management & overlays

There are no overlays: GAME.EXE is one 270 KB image (code 195,168 bytes, [MAP.md](MAP.md)).
Memory beyond DGROUP comes from Savage Empire's library (`SRC_S/LIB/MEMORY.C`), which joins two
heaps:

| Heap | Source | Notes |
|---|---|---|
| conventional | `SRC_S/LIB/HEAP.C`: one block from `farmalloc`, handed out in blocks; a block table of 8-byte entries grows down from the top; addresses are linear (20-bit longs) | flags 1 word, 2 paragraph alignment, 0x10 fixed, 0x20 from the top; on a 624 KB machine the heap stops at 98000h and what was above is moved up to 9C000h and back at the end |
| EMS | `SRC_S/LIB/EMS*.ASM`: every free page of the expanded memory manager; blocks with a 4-byte header that never cross a 16 KB page | "virtual" far pointers with segment C000h + logical page, mapped by `EMS_map` |

`MEM_init(8)` sets up both. `MEM_alloc(size, flags)` uses EMS first with flag 4, otherwise the
conventional heap, and the other one too with flag 8. GAME.EXE uses flag 4 only for the songs;
everything else is conventional. After `InitGraphicsData` hands the rest of conventional memory to
the driver, GAME.EXE allocates nothing more: the far tables and ScratchBuf are fixed, and big
temporary data share ScratchBuf (section 4).

DGROUP holds about 47 KB of uninitialised game data (DS 3268-EEB2), the stack is placed at its
top, and the start-up code clears nothing because `_BSSEND` comes before `_BSS`
([../SRC/DECOMP.md](../SRC/DECOMP.md)). The file stores the uninitialised data as zeros (`TLINK
/i`), so they start at zero anyway ([WRITEUP.md](WRITEUP.md) "What the link needed").

---

## 14. Random number generator

GAME.EXE: `OSILIB/RAND.ASM`. The 32-bit seed (DS 2BE2 low, 2BE4 high) is multiplied by 65,539 mod
2^32 (`randStep` 2B57:0002, as three times the seed plus the low word shifted up 16).
`OSI_rand(lo, hi)` (2B57:001F) takes the high word modulo `hi - lo + 1` and adds `lo`, swapping
the bounds if needed, so both ends are included. `OSI_randomize` (2B57:0044) sets the low word to
its argument with bit 0 forced on, and leaves the high word. Ultima VI's second routine
(`OSI_timeSeed`) is gone (the file's comment).

Seeding: `main` passes the second word of Turbo C's `gettime` result, then calls `OSI_rand(0, 2)`
that many times. That word holds the hundredths and the seconds **(outside knowledge** of Turbo
C's `struct time`**)**. The seed is not saved, so restoring a game does not restore the random
sequence **(inferred)**.

SAVAGE.EXE: `SRC_S/LIB/RANDOM.ASM` has the same generator ("seed * 3 + (low word << 16)"), seeded
the same way in `SRC_S/main.c` `main`.

Every rule's roll is `OSI_rand(lo, hi)`; [MECHANICS.md](MECHANICS.md) writes "1 in 26" for
`OSI_rand(0, 25) == 0`.

---

## 15. Copy protection & platform specifics

**No copy-protection code was found** in either program: no disk-signature check, no manual
look-up question and no checksum test **(inferred** from reading the module list and the
sources; the repository's docs mention none**)**. Intanya's six questions in SAVAGE.EXE choose the
character's attributes (`questions` at DS 0564, `RaiseVirtue`).

Platform details the code depends on:

- **DOS services.** int 21h for files and drives, int 24h and 23h replaced by `OSI_lowInit` (the
  critical-error handler only sets a flag; Ctrl-C is ignored), int 11h for the equipment list
  (`DISK_init`), int 12h for memory size, int 10h for modes and the VGA DAC.
- **Hardware.** Direct writes to the VGA DAC ports (`PaletteAnimation`), timer channel 0
  reprogrammed and read back (`PIT.ASM`), int 8 hooked for music, int 1Ch for the speed
  measurement.
- **Adapters.** VGA/MCGA, EGA and Tandy in both programs (their numbering differs: Tandy is 2 in
  GAME.EXE, 3 in SAVAGE.EXE); mouse optional (int 33h); AdLib or Roland through `strax.drv`.
- **Floppies.** Eight logical disks on three floppies, found by marker files (section 9).
- **Exit paths.** Both programs restore text mode and give the timer and vectors back
  (`ShutdownSound`, `UnhookAll`); GAME.EXE's `__MemAlloc` and `InitGraphicsDriver` exit to DOS
  with code 1 when memory is short.

---

## 16. Lineage

GAME.EXE is Ultima VI's engine, changed. `tools/se/u6match.py` paired every function with its
closest Ultima VI function by instruction sequence ([WRITEUP.md](WRITEUP.md) "Working with
Ultima VI's source"):

| Closeness to U6 | Functions | Code |
|---|---|---|
| 0.85 or more | 71 | 5.8 KB |
| 0.5 to 0.85 | 223 | 62 KB |
| below 0.5, or none | 166 | 97 KB |

`SRC/u6map.txt` holds the pairing; [MAP.md](MAP.md) gives each module's similarity (from 0.33 for
`egg` to 0.86 for `disk`, 1.00 for the keyboard routine).

What carries over, from the code: the module order and names; the object table and its
parallel arrays; the chunk and superchunk map; the 40x40 area and 11x11 view; the conversation
interpreter; the OSI file, mouse, keyboard and random-number assembly; the game-state block with
Ultima VI's moonstones, moons, karma and the `SpeakGargish` variable (reused as a "solid avatar"
debug toggle, debug key 0xDE).

What is new: Savage Empire's library (EMS, MIDI music through `strax.drv`, `.lzc` libraries); the
separate front end SAVAGE.EXE with character creation and the endgame; 3 floppies instead of 8;
opcode 0xD1 and the scripted events; multi-tile and segmented creatures; the 4x4 inventory;
Invoke in place of the spellbook; the dream level-up. [FINDINGS.md](FINDINGS.md) lists the
differences point by point.

Several comments name functions after Martian Dreams' counterparts (`npctrack.c` "BargeCanMove",
`object.c` "OBJ_IsOnScreen", `combat.c` "COMBAT_PickRangedWeapon", and the `portable` branch's
FIXES.md cites MARTIAN.EXE for SE-010). So the code is also close to the next game on the same
engine, but the repository does not contain Martian Dreams' code **(inferred)**.

SAVAGE.EXE's OSI library is a newer version of Ultima VI's `U.EXE` library: frames 0756 and 078E
are `TXTJUST` and `TXTPRINT` ([../SRC_S/DECOMP.md](../SRC_S/DECOMP.md) "The modules"). Origin
moved from Turbo C 2.0 (Ultima VI) to Turbo C++ 1.00 in between ([WRITEUP.md](WRITEUP.md)
"Finding the compiler").

---

## 17. How the engine differs from Ultima VI

Section 16 gives the lineage in numbers and in outline. This section lists the differences as
software, subsystem by subsystem, with the code on both sides. Each Ultima VI citation is a
`file:Function` in the readable Ultima VI decompilation,
[u6-decompiled](https://github.com/KarlClinckspoor/u6-decompiled); each Savage Empire citation is
a `file:Function` in this repository (files without a folder are in `SRC/`, as elsewhere in
this document). Both sides were read in the code unless a row says "(from DOCNAME)", which marks a
fact taken from that document only; **(inferred)** marks a conclusion. The rules a player sees
(stats, combat, magic, rest, death) are compared in [MECHANICS.md](MECHANICS.md) "How the rules
differ from Ultima VI".

### Programs and build

| | Ultima VI (`u6-decompiled`) | Savage Empire (this repository) |
|---|---|---|
| Programs | four: `ULTIMA6.EXE` (launcher, not decompiled), `U.EXE` (menu, introduction, character creation), `GAME.EXE`, `END.EXE` (the ending) (from u6-decompiled docs/ENGINE.md section 1) | two: `SAVAGE.EXE` (configuration, title, introduction, menu, character creation and the ending) and `GAME.EXE` (section 1) |
| GAME.EXE with no character | runs `ultima6.exe` (`SRC/main.c:main`) | runs `savage.exe` with "X" (`main.c:main`) |
| GAME.EXE at the end | runs `end.exe` with the years, months and days since 4/7/161 (`SRC/main.c:LaunchEndGame`) | runs `savage.exe` with the date and "LA" or "LT" (`objcmd.c:Cutscene5`), which plays the ending (`SRC_S/main.c:Endgame`) |
| Starting the game | `U.EXE` runs `game.exe` (`SRC_U/credits.c:StartGame`) | `SAVAGE.EXE` runs `GAME.EXE` with its own arguments (`SRC_S/main.c:StartGame`) |
| New character | `U.EXE` writes it into `savegame\objlist` (`SRC_U/chargen.c:WriteNewCharacter`) | `SAVAGE.EXE` asks Intanya's questions and writes it into the same file (`SRC_S/main.c:CreateCharacter`, `SaveCharacter`) |
| Compiler | Turbo C 2.0 (from u6-decompiled docs/ENGINE.md "Build chain") | Turbo C++ 1.00, with three heap and directory modules of 1.01's library (from [FINDINGS.md](FINDINGS.md) "Build") |
| OSI assembly | `DELAY`, `DELAY2`, `INFLATE`, `KBD`, `LOW`, `MOUSE`, `OSI_FILE`, `RAND` and five PC speaker modules `SOUND1`-`SOUND5` (`SRC/OSILIB/`) | `DELAY`, `KBD`, `LOW`, `MOUSE`, `OSI_FILE`, `RAND` only (`SRC/OSILIB/`); a far call within a segment is assembled as `push cs` and a near call (from [FINDINGS.md](FINDINGS.md) "Build") |
| Origin's library | none beyond the OSI assembly | `SRC_S/LIB/`: conventional and EMS heaps, LZW and `.lzc` libraries, DOS file I/O, timer, calibration, linked into both programs (section 1); the LZW decoder moves there from the OSI assembly (`LZW.ASM`) |
| Size | 525 functions in GAME.EXE (from u6-decompiled docs/ENGINE.md section 1) | 460 GAME.EXE functions compared with Ultima VI's by `u6match.py`: 71 close copies, 223 related, 166 with little or no match (section 16) |

### Memory

| | Ultima VI | Savage Empire |
|---|---|---|
| Far memory | one `farmalloc` block; `__MemAlloc` moves a base pointer and never frees; no EMS (`SRC/main.c:__MemAlloc`) | `__MemAlloc` asks the library's `MEM_alloc` (`main.c:__MemAlloc`), which joins a conventional heap and EMS (`SRC_S/LIB/MEMORY.C`, section 13) |
| EMS | not used | used for the songs only (`music.c:MUS_InitDriver` loads them with `MEM_alloc(size, 4)`), and needed for music: "No EMS found; no music possible." |
| Conversation buffer | its own 0x2800-byte block (`SRC/main.c:main`), shared with the current song (`SRC/music.c:MUS_PlaySong` loads the song into `TalkBuf`) | `TalkBuf` is ScratchBuf (`main.c:main` sets `D_6EF8` to ScratchBuf), and the songs are elsewhere, in EMS |
| Object table | 0xC00 entries, temporary monsters in slots 0xE0-0xFF (`SRC/object.c` header) | the same table, temporary monsters in 0xC0-0xFF (`object.c` header) |

### World and map format

Unchanged: the `map` and `chunks` files, the 1024x1024 surface held as a 2x2 window of
superchunks, the 40x40 area and the 11x11 view (`SRC/map.c:MAP_BuildArea` on both sides), and
the area files `objblkXY` with their `.tmp` copies committed only on save
(`SRC/object.c:OBJ_CommitBlocks` on both sides, with `ObjBlkTmpPending` still sized 8x8 + 5 in
`object.c`). What changed is what lives in the world (types, levels, story objects), not how it
is stored.

### Rendering

| | Ultima VI | Savage Empire |
|---|---|---|
| Driver files | `U6MCGA.DRV`, `U6EGA.DRV`, `U6TANDY.DRV`, `U6CGA.DRV`, the last also for Hercules (`SRC/gfx.c:InitGraphicsDriver`) | entries 0-2 of `system.lzc`: VGA, EGA, Tandy (`gfx.c:InitGraphicsDriver`); the configuration letters are V, E and T only (`main.c:cfg_parse`), though some of Ultima VI's CGA and Hercules branches remain in `main.c` |
| Driver entries | includes `GR_ANIMATE_TILES` (0x3F) and `GR_CODEX_EFFECT` (0x4E) (`SRC/gr.h`) | neither name appears anywhere in this repository's sources |
| Portraits | `portrait.a/.b/.z` (`SRC/gfx.c:DrawPortrait`) | a face from `faces.lzc` over a background from `bkgrnd.lzc`, chosen by place and time of day (`gfx.c:DrawPortrait`, `PortraitBg`) |
| Cut scenes | none in GAME.EXE | picture and text sequences from `MIDGAMEn.LZC` (`gfx.c:ShowMidgame`) |
| Frame pacing at the prompt | `OSI_delay(1)` on the int 1Ch counter when not animating, and at the end of `MUS_PlayAmbient` (`SRC/console.c:CON_prompt`, `SRC/music.c:MUS_PlayAmbient`) | `TimerDelay(150000)` when not animating, and nothing when animating; no C code calls `OSI_delay` (`console.c:CON_prompt`; section 3) |

### Sound and music

| | Ultima VI | Savage Empire |
|---|---|---|
| Sound effects | the PC speaker, through the OSI sound routines (`SRC/music.c:MUS_PlaySfx` calls `OSI_sound`) | MIDI channels of the sound card, through the library's `PlaySound` (`music.c:MUS_PlaySfx`) |
| Music | six drivers `U6ADLIB.DRV` ... `U6INNOVA.DRV` and twelve `.m` songs, one loaded at a time (`SRC/music.c:MUS_InitDriver`, `MUS_PlaySong`) | `STRAX.DRV` (Roland, AdLib, a third card) playing standard MIDI files; 18 songs of `music.lzc` loaded into EMS at start (`SRC_S/music.c:LoadSoundDriver`, `InitSound`; `music.c:MUS_InitDriver`) |
| Ambient sounds | up to four nearby sources (clocks, fountains, fire ...) each display tick (`SRC/music.c:MUS_PlayAmbient`) | no such code: `MUS_PlayAmbient` does not exist (`music.c`) |
| Timer | the music driver reprograms the PIT while a song plays (from u6-decompiled docs/ENGINE.md section 8) | `InitSound` sets the PIT to 60 Hz for the whole session and hooks int 8 (`SRC_S/music.c:InitSound`, section 8) |

### Files and disks

| Purpose | Ultima VI | Savage Empire |
|---|---|---|
| Configuration | `config.u6` (`SRC/main.c:main`) | `config.se` (`main.c:main`) |
| Palette | `u6pal` (`SRC/main.c:LoadPalette`) | `sepal` (`main.c:LoadPalette`) |
| Conversations | `converse.a`, `converse.b` (`SRC/gfx.c:LoadConversation`) | `talk.lzc` (`gfx.c:LoadConversation`, `HasConversation`) |
| Tile names | `look.lzd`, read with `LoadFile` (`SRC/object.c:GetTileString`) | `look.lzc`, read with `LZC_load` (`object.c:GetTileString`) |
| Books | `BOOK.DAT` (`SRC/objcmd.c:PrintBookText`) | none |
| Compressed files | one LZW file per resource, `LoadFile` with `INFLATE` (`SRC/main.c:LoadFile`) | `.lzc` libraries of entries, `LZC_load` (`SRC_S/LIB/LZC.C`), with the same LZW coding (section 9) |
| Disks | eight floppies, each marked by `u6.<n>` (`SRC/disk.c`, `DiskNames`, `DiskIdFile`) | three floppies marked by `se.<n>`; Ultima VI's eight disk numbers kept and mapped onto them, plus 100-102 (`disk.c:DISK_confirm`, `DiskNames`, `DiskIdFile`) |

### Saved game

`savegame\objlist` keeps Ultima VI's order with three changes (`SRC/console.c:GAME_Load` on both
sides):

| Position | Ultima VI | Savage Empire |
|---|---|---|
| after `NPCMode` | `NPCComMode`, `MAGIC`, `MovePts` | `D_3298` (talk flags 8-15), `NPCComMode`, `MovePts`, `MovePts` again (the same array read twice) |
| file size | 0x1C73 bytes (from u6-decompiled docs/ENGINE.md section 9) | 0x1D73 bytes (`SRC_S/main.c:CheckSavedGame`) |

The game-state block at the end is the same 0x82 bytes with the same layout and Ultima VI's
variable names (`SRC/gamestat.c`, DS 2C4A-2CCC, against `gamestat.c`, DS 27E8-286A); only the
initial date and some meanings differ (`SpeakGargish` is a debug toggle, `KARMA` and the moons
are unused; [MECHANICS.md](MECHANICS.md) "The saved game").

### Conversation VM

| | Ultima VI | Savage Empire |
|---|---|---|
| New opcode | | 0xD1 `OP_EVENT`, scripted events in the engine (`talkdr.c:execute_op` calls `TALK_Event`) |
| Opcodes emptied | | `OP_REST` (0x9E), `OP_GETHORSE` (0x9C) and `OP_SHOW_INVENTORY` (0xBE) do nothing; in Ultima VI they put the party to sleep and heal it, mount a horse, and show an inventory (`SRC/talkdr.c:execute_op` against `talkdr.c:execute_op`) |
| Opcodes dropped | `OP_ADDKARMA` (0xC4), `OP_SUBKARMA` (0xC5) (`SRC/talkdr.c:execute_op`) | no case; they would fall to "Unknown command." (`talkdr.c:execute_op`) |
| Flags | `SET`/`CLR`/`TST` on 8 bits of `TalkFlags` (`SRC/talkdr.c:execute_op`) | 16 bits: 8-15 in the far array `D_3298` (`talkdr.c:execute_op`) |
| Targets | NPCs, shrines and statues; a shrine's or statue's quality picks its script (`SRC/talk.c:TALK_talkTo`, `SRC/talkdr.c:TalkDriver`) | actors 0-0xFF only (`talk.c:TALK_talkTo`) |
| Script lookup | NPC 0-0x62 in `converse.a`, the rest in `converse.b` (`SRC/gfx.c:LoadConversation`) | NPC n < 0x40 is entry n - 2; 0x40-0x97 share entries eight to one; four creature types of the monster slots have entries 0x49-0x4C (`gfx.c:LoadConversation`) |
| Text escapes | includes `&` (Gargish), `<` and `>` (runes) (`SRC/console.c:CON_putch`) | without those three (`console.c:CON_putch`) |

The interpreter itself (byte stream, postfix expressions on a stack of ten longs, `VarInt` and
`VarStr`, keyword matching) is Ultima VI's (`talkdr.c:parse_factor`, `TalkDriver` on both
sides).

### AI

| | Ultima VI | Savage Empire |
|---|---|---|
| Combat geometry | each scheduling pass computes the party and enemy centres, the axis and the flank members (`SRC/npctrack.c:ComputeCombatGeometry`), used by the FRONT, REAR and FLANK modes | no such pass and no such modes; a new RANGE mode (`combat.c:COMBAT_AI_Range`) |
| Dispatch | on `NPCMode` (`SRC/npctrack.c:NPC_TakeTurn`) | on `NPCMode`, except that an actor with `ObjStatus & 0x80` ("wild") is berserk whatever its mode (`npctrack.c:NPC_TakeTurn`) |
| Schedules | NPCs 2-0xDF (`SRC/npctrack.c:UpdateSchedules`) | NPCs 2-0x97, and an NPC with the wait flag (bit 7 of `D_3298`) stays put (`npctrack.c:UpdateSchedules`) |
| Large creatures | serpent bodies and creature parts (`SRC/object.c:OBJ_MoveSerpentBody`, `OBJ_MoveCreatureParts`) | two- and three-tile creatures and others, each with its own facing rule (`npctrack.c:IsTwoTileCreature`, `IsThreeTileCreature`, `IsTyrannosaurus`; `object.c:OBJ_MoveCreatureParts`) |

Path finding is the same design on both sides: a uniform-cost search over the 40x40 area, run
from both ends, with 8 path slots and at most three searches per turn (`SRC/npctrack.c:PTH_FindPath`
and `PTH_SearchPaths` in each repository).

### Random numbers

The generator is the same (`OSILIB/RAND.ASM` on both sides: the seed times 65,539). Seeding
changed: Ultima VI calls `OSI_randomize(OSI_timeSeed())` (`SRC/main.c:main`); Savage Empire calls
`OSI_randomize` with the second word of `gettime`'s result and then draws that many numbers, and
`OSI_timeSeed` is gone (`main.c:main`; section 14).

### What stayed the same

Briefly: the module order and names, the object table and its single linked list, the main loop
and its command dispatch, the turn scheduler, `PassTime` as the only clock, the 11x11 view with
its flood-filled light, the graphics driver interface with callbacks into the game, the OSI file
layer and its error handler, the area files and the save-by-rename scheme, and the absence of
overlays and of copy protection (sections 3 to 15, and the matching sections of
u6-decompiled docs/ENGINE.md).

---

## 18. Open questions / unverified

1. **SAVAGE.EXE writes the clock at the wrong offsets?** `SaveCharacter` (`SRC_S/main.c`
   C_034C_25BC) writes 0, 8, 1, 1, 0, 0 at `objlist` bytes 0x1D13-0x1D18. By `GAME_Load`'s layout
   ([MECHANICS.md](MECHANICS.md) "The saved game": block at 0x1CF1) these are block +0x22 to
   +0x27, `VanishedShape` (0x0800), `HourlyUnused`, `CaughtFish`, `DrunkCounter`, `MustRingBell`,
   not the clock at +0x02 to +0x07 that the values look like (0:00, 8 o'clock, day 1, month 1,
   year 0) **(inferred)**. Its other offsets (attributes at 0x901-0xB01, name at 0xF00, flags at
   0x18F3, `AvatarPortrait` at 0x1D72) do fit. `GameLoop` sets the date anyway on the first
   conversation; whether the hour is affected depends on the `objlist` shipped with the game,
   which is not in the repository. Also, `GAME_Load` reads `MovePts` twice into the same array
   (`objlist` 0x14F1 and 0x15F1), so the second copy wins; `SaveCharacter` writes only the first
   (0x14F2), so the movement points it sets would be replaced on loading **(inferred)**.
2. **`TimerDelay`'s unit.** `SRC_S/LIB/PIT.ASM` says it counts timer steps at 1,193,182 a second;
   the callers' comments (`SRC/console.c`, `SRC/music.c`, `SRC_S/main.c`) say "2383 per
   millisecond", and `Wait` uses `ms * 2383`. In mode 3 the counter steps by two **(outside
   knowledge)**, which would reconcile them; check the latch arithmetic in `_TimerDelay`.
3. **Frame pacing.** With `AnimateAtPrompt` set, `CON_prompt` draws frames with no delay of its
   own. Whether the graphics drivers wait for the retrace in `GR_COPY_TO_SCREEN` is unknown: the
   drivers in `system.lzc`, `TM.DRV`, `SUPERTM.DRV` and `strax.drv` are not decompiled, and the
   `GR_*` entry meanings in section 6 are read from call sites only.
4. **Configuration letters round-trip.** `BuildConfigString` can only write `n` or `a` for music,
   so Roland becomes AdLib when GAME.EXE runs SAVAGE.EXE (section 2); and P means "no music" to
   SAVAGE.EXE but `soundCard = 3` to GAME.EXE (section 8). What driver 3 of `strax.drv` is, is not
   stated anywhere.
5. **Segment alignment, docs disagree.** [MAP.md](MAP.md) "Toolchain" says "Turbo C++ code
   segments are word aligned (TLINK pads with a zero byte)"; [WRITEUP.md](WRITEUP.md) "Layout and
   calls" and [../SRC_S/DECOMP.md](../SRC_S/DECOMP.md) say C code segments are byte aligned and
   assembly segments word aligned.
6. **Module counts, docs disagree.** [../SRC_S/DECOMP.md](../SRC_S/DECOMP.md) ("All 69 modules")
   and [MAP.md](MAP.md) ("69 modules") against [WRITEUP.md](WRITEUP.md) (70) and the 70 entries of
   `SRC_S/modules.txt`, which include the data-only `drvdata.c`, `OSIDATA.ASM` and `MOUSDATA.ASM`.
7. **Memory left on the no-character exec.** `main` runs SAVAGE.EXE without `MEM_shutdown`
   (section 2). The `portable` branch reports the lost EMS; on master this is read, not run.
8. **`SEGORDER.ASM`.** How Origin's link put `_BSSEND` before `_BSS` in GAME.EXE only is not known
   ([../SRC/DECOMP.md](../SRC/DECOMP.md)).
9. **Dead adapter code.** CGA and Hercules scanline tables in `main` and the `adapter == 4` case
   of `InitGraphicsDriver`, which would load the font as a driver, look unreachable because
   `cfg_parse` sets only adapters 0-2 **(inferred)**.
10. **ScratchBuf sharing.** The map back buffer, area files, scripts, the pathfinder and
    `look.lzc` all use ScratchBuf. No case was traced where one overwrites another while it is
    still needed **(inferred** safe, not checked**)**.
11. **Status line possibly stale.** [../SRC/DECOMP.md](../SRC/DECOMP.md) "Status (2026-11-02)"
    says about 950 of 1,220 functions and variables have names. A later commit ("Progress card
    regenerated: every function of both programs has a name") says every function now has one;
    many variables still carry address names, so the figure is dated rather than wrong.
    (`docs/progress.json` counts matched functions, 751 of 751, not names.)
