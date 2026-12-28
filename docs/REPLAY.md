# The replay DOS build

A build of GAME.EXE that records every value the game reads from outside (keys, the mouse, the
time of day that seeds the random generator, the DOS and drive queries, the CPU calibration, the
music player's marker) and can replay a recording, writing the game's state at each key to
`STATE.OUT`. Two DOS runs of one recording must agree; later the native port replays the same
recordings and must agree with DOS (u6-decompiled's `docs/PROVING_A_PORT.md` is the method,
`docs/PORTING_SE_MD.md` there the plan). The harness is Exhume's `runtime/replay/replay.c`; the
game's side is `SRC/rpgame.h` (the bindings and the dump's sections) and `SRC/hookgame.h` (the
hooks). Ultima VI's replay build is the model throughout.

## Commands

From the repository's root, in Git Bash on Windows or on Linux:

| | |
|---|---|
| `python tools/se/rp.py build` | build it into `build/dos/replay/GAME.EXE` (skipped when nothing changed; `--force`) |
| `python tools/se/rp.py chargen` | the character every run starts from: SAVAGE.EXE's character creation run by script (cached in `build/dos/stage/`) |
| `python tools/se/rp.py record OUT [--session NAME \| --keys "..."]` | record a session (default `smoke`) |
| `python tools/se/rp.py replay OUT/RECORD.OUT OUT2` | replay it |
| `python tools/se/rp.py check OUT [--session NAME \| --rec REC]` | record (or take REC), replay twice, compare the recording with the first replay and the two replays, and their saved games |
| `python tools/se/rp.py compare A B` | compare two dumps, masks applied |
| `python tools/se/rp.py show STATE [PNGDIR]` | list the dumps' checkpoints, write each one's screen as a PNG |
| `python tools/se/rp.py log REC` | what a recording holds |
| `python tools/se/rp.py port REC OUT` | replay a DOS recording in the native port and compare the two: dumps and saved games |
| `python tools/se/rp.py port-dgroup` | regenerate the port's DGROUP table and its masks from a port build (`port/tools/gen_dgroup.py`) |
| `python tools/se/rp.py savage-screens OUT [--session NAME]` | a SAVAGE.EXE session (`_chargen`, `_menu`, `_ending`) in DOS and in the port: the screen and the DAC at each key it reads, compared frame by frame (frames that differ go to OUT as PNGs) |
| `python tools/se/rp.py port-switch OUT` | two program switches in one run of the port: GAME.EXE without a character runs SAVAGE.EXE, whose character creation runs GAME.EXE again; the second switch must happen and the character be DOS's |
| `python tools/se/rp.py golden` | each session's golden from DOSBox-X (below, "Goldens") |
| `python tools/se/rp.py verify [OUT] [--variant V]` | every check against the goldens, no DOS needed |
| `python tools/se/rp.py port-chargen OUT` | SAVAGE.EXE's character creation in the port, as `chargen` runs it in DOS (the same date, time and keys, typed at SAVAGE.EXE's own polls); its OBJLIST must be DOS's, byte for byte |

`record` and `check` take `--args ARGS`, GAME.EXE's command line (a session's `args`; `N`: no
music card), kept beside the recording in `args.txt` for its replays, the port's too. They also take
`--setup SETUP` (a session's `setup`): changes to the character's saved game before the run, as
`tools/se/sesave.py` commands separated by `;`, or the names in `rp.py`'s `SETUPS`:
`"debug; teleport 408 620 0; give avatar 0x5d 3"`. `sesave.py`'s docstring lists its commands; run
by itself (`python3 tools/se/sesave.py STAGE COMMAND ...`) it also shows a saved game and its map.

Needs: Python 3.11+, DOSBox-X (`SE_DOSBOX_X`, `dosbox-x` on PATH, `tools/Dosbox-X`, or
`../u6-decompiled/tools/Dosbox-X`), the gate's toolchain, and your copy of the game in
`gamedata/SAVAGE` (or `SE_GAMEDATA`) as installed: CONFIG.SE VGA, mouse, AdLib (the masks are
AdLib's), and its SAVEGAME without a character.

## The build

`tools/se/rpbuild.py` stages GAME.EXE's sources as the gate does, then in one DOSBox session builds
the normal GAME.EXE (which must be the original) and the replay build: every C module again with
`-DREPLAY`, `OSILIB/MOUSERP.ASM` and `DELAYRP.ASM` in place of MOUSE.ASM and DELAY.ASM, Exhume's
`replay.c` with `-DREPLAY -DRP_FAR_STORAGE` (it keeps nothing in DGROUP), its `rpfar.asm` and
`OSILIB/STACKRP.ASM`. It compares the two maps: `_DATA`, `_BSS`, `_BSSEND` and every DGROUP public
must keep its offset, so that near pointers kept in the game's state are the real game's. If
anything moved, the build fails and leaves no GAME.EXE.

## The hooks

`SRC/hookgame.h`; each is the original tokens in the DOS build, which the gate proves:
- `KEY(a)`: console.c's and main.c's `KBD_GetKey`;
- `RECORD_VAR`: gettime's two words (the seed), OSI_lowInit's CpuSpeed and int 12h's memory size;
- `RECORDED16`: every value DISK_init reads from DOS and the BIOS, and every read of the music
  player's `musicMarker` (music.c: the game waits for a jingle to reach its marker, which the
  player's timer interrupt sets as the song plays, so the number of waits is an input);
- the mouse reset and polls, in `MOUSERP.ASM`;
- `HOOK_EXEC()` where GAME runs SAVAGE.EXE (no character, the ending): the session ends there.

- `RV_FARCORE`: LIB/HEAP.C's `farcoreleft()`, the DOS memory the conventional heap takes whole (it
  moves with the replay build's size; the port places the heap from it where DOS does).

Not recorded: what the expanded memory manager reports, which the port's emulated EMM gives as
this DOSBox-X configuration does (`runtime/wou/ems.c`).

## Running

Every run copies the game folder to a scratch C:, puts the replay build there as GAME.EXE and
`build/dos/stage/` (the character's saved game) over it, and runs DOSBox-X headless on
`tests/replay/dosbox-x.conf` with one batch: `[replay] dos_env` set in order, then

- **recording**: `tools/se/keyfeed.py`'s KEYFEED.COM loaded high (mode bios: each key offered after
  N of the game's own keyboard polls; a fixed date and time, so a fixed seed), then GAME.EXE. Every
  recording of a script is the same file;
- **replaying**: REPLAY.IN beside GAME.EXE, then GAME.EXE.

The configuration pins what the game reads from the machine: EMS, XMS and upper memory on
(the music needs EMS: music.c, "No EMS found; no music possible"), Ultima VI's memory layout
settings, and a fixed CPU speed with turbo.

### The character

`rp.py chargen` runs `SAVAGE.EXE X` (no title, no introduction) on a fresh copy of the game with
`[_chargen]`'s keys typed by KEYFEED.COM in mode dos (SAVAGE.EXE reads keys with Turbo C's kbhit
and getch): Create, the Awakening's prompts, the name "Avatar", B to the three questions, and
Journey onward, which runs GAME.EXE, here a stub that exits. The OBJLIST it leaves is checked
against `objlist_sha1`.

### The opening

The game starts in Intanya's hut, in his conversation, which first asks the copy-protection
question: with that character and KEYFEED's clock always page 22's, "What kind of cover does
Jimmy's notebook have?" (weatherproof, in the GOG release's "secret answers.txt"). A wrong answer
ends the game. Every session's keys start with the opening that answers it and leaves the
conversation (tests/replay/sessions.toml).

The port's `--date "YYYY-MM-DD[ HH:MM[:SS[.hh]]]"` fixes its clock the same way (time 12:00 when
left out): `--date 1990-01-01` is KEYFEED's clock, so a live run of the port asks page 22's
question too, and any other fixed time gives a run its own fixed seed.

## The dump

`SRC/rpgame.h` lists the sections: GSTA (the saved state) and HEAP (the conventional heap, every far
block of the game) once the game is set up; DATA and BSS (all of DGROUP's data) always; STAK, RAND,
NULL, CNTS; PAL and SCRN (the frame); SEGS (DGROUP's segment and the heap's, from which the compare
of DOS with the port counts the far pointers' segments). Not yet: the EMS pages.

## Masks

`exhume.toml`'s `[[replay.mask]]`, each with its reason: C0's start-up tick count; the music
player's state in DATA and BSS and STRAX.DRV's data in HEAP, which the player's timer interrupt
steps whenever it comes; the stack's low mark; and the two interrupt vectors KEYFEED.COM sets in
a recording.

The port against DOS adds cross masks (two DOS runs still compare these bytes): what
`port/tools/gen_dgroup.py --masks` generates (DGROUP's ranges the port has no counterpart for:
Turbo C's run-time data, string literals, the library assembly's own variables; and the near
pointers to string literals), and by hand the replay build's file handles, the DOS stack measure,
two stale DOS memory control blocks in the heap, Turbo C's environment strings in a buffer at the
first dump, and 41 bytes of the graphics driver's block written from outside the game.

## The port against DOS

`rp.py port REC OUT` runs the native port (`port/`, built with gcc, in WSL on Windows:
`~/seport-replay`; `SE_PORT` or `SE_PORT_WSL` name another) with `--dos-replay REC` and the
recording's GAME.EXE arguments, from a home folder staged as a DOS run's game folder (its SAVEGAME,
then the character's), and compares the two runs' dumps and saved games. The port writes DGROUP
in DOS's layout from its own globals (`port/game/dgroup_port.c`, generated), every pointer in
DOS's form, and lays its C graphics driver's state over the driver's block in HEAP.

`rp.py suite` checks every session at once against its DOS recording (`build/ck_NAME/rec`;
made with `rp.py check` when missing, or for all with `--dos`). Each is replayed in the port with
fixes off, which must be identical to DOS. Then it runs with the fix the session shows (its
`fix` in `sessions.toml`) and with `--fixes all`, which must differ from DOS; a session without
a fix must stay identical with `--fixes all`. The ending sessions must give their `ending`, then
`ending_fixed`. It prints a table and fails if any check does: 221 checks over 106 sessions.
(`verify` has 13 more: 7 of the enhancements and 6 of SAVAGE.EXE.)

The session `quest` is the whole game, from a new character to the ending (2141 checkpoints). Its
keys are in `tests/replay/quest.keys` (`keys_file` in `sessions.toml`), with notes on each part of
the story; the debug teleport skips 36 of the ways between places. Its dumps are 1.1 GB a run. The
port replays it in a few seconds, but comparing two sets of dumps takes about 5 minutes and 3 GB of
memory, twice in `suite` and at least once in `golden`. `--only` leaves it out.

A recording holds how much memory the game found free, which depends on the size of the replay DOS
build: when that build grows by a paragraph (a `STACK_JUNK_SET` is enough), an older recording
hangs in it until the time limit, and every session must be recorded again (`rp.py check`, then
`golden`). `[replay.segments]` in `exhume.toml` and `rp.py port-dgroup` must follow too.

### Goldens: the checks without DOS

Each session's DOS recording is committed as `tests/replay/NAME.rec`. A recording holds only the
game's inputs, no game data. What DOS made of it is committed as digests:
`tests/replay/golden/NAME/golden.json` (`tools/se/segolden.py`, over Exhume's `golden.py`). It
holds a 64-bit BLAKE2b of each dump section at each checkpoint, taken as the port is compared with
DOS (the masks, the far pointers' segments by the block they name), and a SHA-256 of each saved-game
file. SAVAGE.EXE's screen sessions get a digest of each frame, `golden/screens/NAME.json`.

- `python tools/se/rp.py golden [--only NAME ...]` makes them: each recording replayed twice in
  DOSBox-X, the two runs required identical, and once in the port, whose dumps must be as long as
  DOS's (two DOS runs that both stop at once are identical too). The words that hold far
  segments (`golden/segslots.json`) come from those DOS and port pairs.
- `python tools/se/rp.py verify [OUT] [--variant V] [--only NAME ...]` runs `suite`'s checks
  against the goldens, with no DOS: fixes off identical to the golden (and the right ending); the
  session's fix and `--fixes all` different from it; the four screen sessions; `port-chargen`
  and `port-switch`. A golden is stale, and fails, when its recording, its stage, the slots, or
  for a screen session its settings or SAVAGE.EXE, have changed since it was made.
- `python tools/se/rp.py enhanced [--only NAME ...]` makes the recordings and goldens of the
  sessions with `enhance` (docs/port/FIXES.md, "Enhancements"). DOS has no such run, so they are the
  port's: the session's keys typed as KEYFEED.COM types them (`--feed`), at DOS's clock, with the
  enhancements on (`--record`); then a replay, which must be identical to it. They go to
  `tests/replay/enhanced/NAME/session.rec` and `golden/enhanced/NAME/`. A recording is made at the
  game's own pace, about 40 s each: run several `--only` at once. Look at the screens afterwards
  (`rp.py show build/enhanced-work/NAME/rec/STATE.OUT PNGDIR`): the golden keeps whatever is there.
  `verify` checks them too, and that they differ from DOS's golden of the same keys. A session with
  `enhance_same` is its DOS recording with those enhancements on, which must stay DOS's run.
- `--variant` (on `port`, `suite`, `verify`, `port-chargen`, `port-switch`, `savage-screens`,
  `port-build`) picks the port's build: `linux-gcc` (default), `linux-clang`, `linux-asan` (gcc
  with AddressSanitizer), all three in WSL from Windows; `win-gcc` and `win-clang` with MSYS2;
  `mac-clang` on macOS. CI runs `verify` in each (`docs/port/PORT.md`, "CI").
  Two more are for Linux only, and not in CI. `linux-ubsan` (gcc's checks of null pointers and
  table bounds) ends a run at its first fault; `UBSAN_OPTIONS=halt_on_error=0` reports them all.
  `linux-cov` has coverage counters: `tools/se/coverage.py` replays every session with it and
  writes [COVERAGE.md](COVERAGE.md), what the sessions run and what they never reach.
- Every session stays identical to DOS in `linux-ubsan` (2026-12-27). It found three faults:
  `visible.c` indexed a 40x40 table through its first row, which a compiler may take as never past
  40. In Martian Dreams' port gcc -O3 did, and dropped squares; `AREA_SQ` now takes the whole table.
  And `objcmd.c` wrote the original's `Equipment[-1]` as an index (`FINDINGS.md`); `EQUIP_ENTRY` now
  names the variable. In the quest, `combat.c` read before a table at the end of the orchid's vine.
  A run's UBSan messages are in its `port.log`.
- A setup's stage is made once (`build/dos/stage-HASH`), so `verify --only NAME ...` can run in
  several processes at once, each with its own OUT.

What these comparisons caught in the port itself:
- **COMBAT_Missile** (`SRC/combat.c`) has no `return`. Turbo C leaves Missiles' result in AX,
  and the AI's line-of-fire test reads it. Compiled for the host, the function returned garbage:
  an NPC with a ranged weapon readied went another way than in DOS (found by `archer-ammo`, where
  Triolo carries a readied bow). The port now returns the value under `#ifndef __TURBOC__`.
  Melee fights never call the function, so `combat` did not show it.

`tools/se/missing_returns.py` looks for more of these. clang's `-Wreturn-type`, run with the
port's own compile commands, lists the functions that can end without a value (gcc gives no such
warning for implicit `int`). The script then finds the calls that use the value. Findings read
and found harmless go in its REVIEWED table. It found four more, now fixed. Each returns, on the
host only, what the disassembly shows DOS leaves in AX (`AX_RETURN` and `AX_KEEP`,
`SRC/seport.h`):
- **AddObj** (Ultima VI's CR-020), `SRC/object.c`: its last call's result, the new object, which
  `egg.c` and `objcmd.c` use.
- **DeleteObj**: OBJ_FixMapObjPtr's AX, which now returns it too. That is `z` for an object not
  on the map. Otherwise it is `relY` outside the area, the cache entry when it holds another
  object, or else the entry's byte offset. `SPELL_ReviveNPC` passes it to a healer's resurrect
  script (`OP_RESURRECT`) for a body of quality 10h or more.
- **PushBoulder**, `SRC/combat.c`: the result of its last IsCliffEdgeS, IsCliffEdgeE or
  BoulderMoveTo call. BoulderMoveTo reads it when a boulder lands on another.
- **OrchidLoseHP**: LoseHP returns its value, and `__DoHit` gives it to the attacker as
  experience. For a hit segment that lives on it is the segment's hit points left. For a type
  that is neither 124h nor 11Ah it is `y`. When a segment dies and the head lives, it is the
  last distance over 5 from the party. Within 5 tiles DOS returns whatever the graphics driver
  left in AX (DisplayTick, DrawMapWindow), which cannot be known; the port gives 0 there. That
  experience is a fault of the original; the opt-in fix SE-009, `orchid-xp`, gives none
  (docs/port/FIXES.md).

The Windows clang build (`--variant win-clang`) found one more class. GAME.EXE's C declares the
library SAVAGE.EXE shares with it (`SRC_S/LIB`, `SRC_S/music.c`) with `int16` parameters, as in
`LZC_load(char far *, int16 index, ...)`. The library defined them with `int`. Under Turbo C both
are 16 bits; on the host `int` is 32. The Windows x64 convention leaves a 16-bit argument's upper
bits undefined. gcc widens it at the call anyway, and so does clang for Linux, but clang for
Windows does not. So `LZC_load` got 226295840 for the portrait index 32, loaded nothing, and
every conversation showed the background without the face. Every other build was identical to
DOS. gcc's link-time optimisation lists every declaration that disagrees between files
(`-flto -Wlto-type-mismatch`). The library's definitions now take `int16` where GAME.EXE passes
one: LZC_load, LIB_entrySize, MEM_init, MEM_shutdown, MEM_alloc, MEM_largestFree, PlaySound,
FadeOutMusic, FadeToSong and SetNextSong. That is the same type under Turbo C, so both DOS
programs are unchanged. The mismatches left are the safe way round: a caller passing a wider
`int` (SAVAGE.EXE's declarations), a return value that is not used, or a port function that uses
only the argument's low bits.

### Videos

`rp.py port REC OUT --video FILE.mp4` also films the replay (the port's `--video`, through
ffmpeg on the side the port runs on; `SE_FFMPEG` names another). There is one frame for each
tick of the game's clock, 18.2 a second. Under replay that clock is virtual, so the same
recording always gives the same video. It counts the time the game's busy-loop delays would have
taken (they take none in a replay), plus 25 ms for each key poll (`SRC/console.c`'s key read):
on the map the game waits only by polling, and a recording's keys come 40 polls apart, one a
second. The polls' share is an approximation, for the video only. The frames show the game's
screen without the port's overlay, and the dumps are the same with or without `--video`.

The video has the music. While filming, the timer interrupt that plays it (int 8: the music
player, then STRAX.DRV's routine) runs from the video's clock instead of the host's
(`runtime/wou/pit.c`, `wou_timer_video`). Each time that clock advances, the timer ticks that fall
in the step run and the emulated OPL chip is rendered in step with them (`strax_video_render`), so
a note the game starts itself sounds at its own time and not at a frame's; ffmpeg joins the sound
to the pictures at the end. The game reads one value of the music, musicMarker, and a replay takes it
from the recording, so this changes nothing the game decides. With `--video` the port opens no
audio device.

`tools/se/fixvideos.py` makes the side-by-side video of each fix (`build/videos/SE-NNN-name.mp4`):
the fix off, as in DOS, on the left and on to the right, with the fix-off run's sound in the left
channel and the fix-on run's in the right. Its sources are the sessions' DOS recordings (made with
`rp.py check` when missing), SAVAGE.EXE's ending, for SE-002 GAME.EXE started without a
character, and for SE-010 SAVAGE.EXE's main menu, all three run live. In a live video a key that
SAVAGE.EXE reads with `getch` alone, as at the main menu, waits out the rest of its gap, 25 ms a
poll, so the screen it is typed at shows (`port/savage/srun.c`). Without `--video` it comes at
once, as KEYFEED.COM gives it. The sessions are cut after the opening conversation, which is the same in
all of them.

### Sound, DOS against the port

`tools/se/soundcmp.py run OUT NAME` runs a session in DOSBox-X in real time, recording its sound
and the AdLib's registers, and then in the port; `effects OUT` and `play OUT NAME...` compare the
two. The session `sfx` plays every effect with the debug key Alt+233, without music. The script's
header explains the figures. Results (2026-12-22): 33 of the 34 effects send the chip the same
registers and pitches. In the other, a sliding effect runs into the next one and has more steps in
the longer run; two DOS runs differ there too. In `combat` the 23 effect notes are the same, in
order, and the median 30 ms of sound is the same waveform (1.000), as it is in `smoke`'s music.
Effects made of noise match no better between two DOS runs. The port is 1.65 times as loud as
DOSBox-X throughout.

## Results

`smoke` (36 checkpoints), `walk` (80) and `save` (40, with the game's own save): the recording,
and two replays of it, identical at every checkpoint, and their saved games file for file. Two
recordings of one script are the same file.

The port against DOS: each of the three recordings (AdLib music on) replayed in the port,
identical to the DOS recording at every checkpoint, and the saved games file for file.
