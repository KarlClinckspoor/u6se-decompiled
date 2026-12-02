# SAVAGE.EXE in the port

The port starts as DOS does, with `SAVAGE.EXE`: the title, the introduction, the main menu, the
story so far, character creation (Intanya's questions) and the ending. It runs `GAME.EXE` in the
same process. `--game` starts with `GAME.EXE` directly, and a recording or a replay
(`--record`, `--dos-replay`) is always `GAME.EXE`'s alone. Ultima VI's port, which links `U.EXE`
and `END.EXE` beside its `GAME.EXE`, is the model (u6-decompiled's `docs/LESSONS_PORT.md`, 4).

## The pieces

- **Its C**, `SRC_S/` as the DOS build compiles it, with host branches (`#ifndef __TURBOC__`)
  where Turbo C and the host differ:
  - inline assembly: `LIB/screen.c`, `OSILIB/VMODE.C`;
  - near pointers declared as words: `main.c`'s and `title.c`'s `struct tSurface`, and
    `sprites.c`'s `DrawSprites`;
  - `TXTPRINT.C`'s `va_arg`;
  - `LIB/tmdrv.c`: the drivers' entries are the C drivers' functions;
  - `LIB/LZC.C`: near `malloc`'s buffers are the host's (the LZW decoder takes them by pointer).
- **Its names**: every public name it defines that `GAME.EXE`'s port does not share becomes
  `S_<name>` (`port/savage/srename.h`), and its BSS is one block in DOS's order
  (`port/savage/sbss.c`). Both come from `port/tools/gen_savage.py`. The build force-includes
  `port/savage/sport.h` on its sources. Not renamed: the library both programs link
  (`SRC/modules.txt`'s `../SRC_S/` lines: `music.c`, `LIB/HEAP.C`, ...), which is `GAME.EXE`'s
  port's, and every name that library uses.
- **Its drivers in C**:
  - `port/savage/tm.c`: TM.DRV entry 0, the VGA one (`port/tests/tm_diff.py`);
  - `port/savage/supertm.c`: SUPERTM.DRV entry 0, rotated and scaled shapes
    (`port/tests/supertm_diff.py`).

  Each is tested against the original driver run in Unicorn, call by call. Both draw into the DOS
  arena's A000:0000, which the platform shows.
- **Its assembly in C**: `port/savage/osilib/` (`docs/port/SAVAGE_OSILIB.md`,
  `port/tests/sosi_diff.py`).
- **The Turbo C library calls** `GAME.EXE` does not make: `port/savage/srun.c`. These are
  `kbhit`, `getch`, `setdisk`, `getdisk`, `harderr`, `ctrlbrk`, `sound`, `itoa`, ... and
  `execv`, plus the frame wait (70.086 Hz).

## One process, two programs

`port/sys/portmain.c`: an exec (`SAVAGE.EXE`'s `execv` of `GAME.EXE`; `GAME.EXE`'s `execl` of
`SAVAGE.EXE` without a character, and for the ending) jumps back to `main`. `main` runs the
program asked for with its command line. Each program starts as DOS loads it:

- a fresh DOS arena;
- farcoreleft() as DOS gives it: `GAME.EXE`'s 5A430h as measured, `SAVAGE.EXE`'s 87080h (it
  loads 2CC50h bytes less);
- its data, initialised and not, as it was before the first program ran:
  - **GAME.EXE's:** its whole DGROUP, kept over the replay dumps' table
    (`port/game/rpport.c`'s `se_dg_keep`): every global, the statics, the shared library's data,
    and the literals it writes into.
  - **SAVAGE.EXE's:** every variable its C files and its assembly's ports define, statics
    included (`port/savage/skeep.c`, compiled through `port/savage/keep/stu_*.c`; all three from
    `port/tools/gen_savage.py`).
  - **Both:** BSS zeroed, plus the shared library's module data and the port's C of its assembly
    (`music_program_data`, `lzc_program_data`, `heap_program_data`, and the resets of `ems.c`,
    `pit.c`, `dosfile.c`).

What stands for the machine stays as the program before left it: the EMM's pages, the interrupt
vectors and the AdLib chip. Every exec reaches the port's handler (`runtime/wou/dosint.c`), the
second and later ones too. `rp.py port-switch` checks two switches in one run (GAME.EXE →
SAVAGE.EXE → GAME.EXE). GAME.EXE's no-character exec leaves its EMS handle allocated, as in DOS,
so the GAME.EXE after it finds no free EMS and plays without music, as DOSBox-X's does.

## Checked

`python tools/se/rp.py port-chargen OUT` runs the port's character creation as `rp.py chargen`
runs DOS's:
- `[_chargen]`'s date and time (`--date`);
- its keys typed at SAVAGE.EXE's own kbhit polls (`--feed-dos`, KEYFEED.COM's mode dos);
- ended where SAVAGE.EXE runs GAME.EXE (`--exit-on-exec`).

The OBJLIST it writes is the DOS run's, byte for byte (`objlist_sha1` in
`tests/replay/sessions.toml`). The DOS gates are unchanged: `SAVAGE.EXE` and `GAME.EXE` are both
identical to the originals.

`python tools/se/rp.py savage-screens OUT --session NAME` compares the screens.
- **How:** it runs a SAVAGE.EXE session in DOSBox-X and in the port, with the same date, time
  and keys typed at the same polls (KEYFEED.COM's mode dos; the port's `--feed-dos`).
- **Frames:** at every key SAVAGE.EXE reads, before the key is given, the screen (A000:0000) and
  the DAC are appended to a file: KEYFEED.COM's dump in DOS, `--dump-screens` in the port.
- **Result:** the two files must be equal frame by frame (`tests/replay/sessions.toml`).

  | Session | What it covers | Frames identical to DOS |
  |---|---|---|
  | `_chargen` | character creation | 18 |
  | `_menu` | The Story So Far, the credits, ^Q | 14 |
  | `_ending` | the whole ending, Aiela's | 13 |
  | `_inprogress` | Create with a game in progress (the original's message whose `%s` has no argument: DOS prints nothing there, the port passes `""`) | 3 |

  This includes the dithered backgrounds made with the seeded random generator.
- **Found by it:** `main.c`'s `Credits` sums the credits' heights into a local it never clears
  (`total`). DOS starts from what the stack held, which is 0 on this path. The port had host
  junk there and scrolled no credits. `STACK_JUNK(0)` sets it on the host only.
- **Why not a replay build:** SAVAGE.EXE's inputs are its keys, the clock and a few DOS queries,
  which the key feed and `--date` pin. A replay build, with a DGROUP dump like GAME.EXE's, is
  still to do.

Seen headless, with screenshots:
- the ending, run as GAME.EXE runs it (`--game-args "VMA D105 B103 Y101 LA"`, keys from
  `--feed-dos`): every scene and text, then "CONGRATULATIONS", text mode, and the exit;
- GAME.EXE without a character (`--game` from the game folder's saved game): "You must first
  create a character", then SAVAGE.EXE X at its main menu.

Not yet: `SAVAGE.EXE`'s replay build (recording a live session's keys, and its data compared
beside its screens). The title and introduction, which run on time and on the music, are not
compared: they read no keys.
