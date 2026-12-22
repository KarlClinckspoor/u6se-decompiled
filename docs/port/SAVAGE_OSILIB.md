# SAVAGE.EXE's own assembly library in the port

`SAVAGE.EXE` links assembly modules that `GAME.EXE` does not: most of its OSI library
(`SRC_S/OSILIB/*.ASM`), the event module (`SRC_S/events.asm`) and four modules of
`SRC_S/LIB` (KEYB, CALIBDRV, OSIWRITE, RANDOM). The port has them in C in
`port/savage/osilib/`, compiled like SAVAGE.EXE's own C (the runtime's `compat.h`
force-included, then the port's renaming header for SAVAGE's names: the files use the
original names). `sosi.h` declares everything.

| DOS source | port | contents |
|---|---|---|
| SHPCOUNT, SHPRECT, SHPSIZE, SHPMAXSZ | `shape.c` | SHP_count, SHP_rect, SHP_size, SHP_maxSize |
| OSIDATA, TXTJUST, TXTGOTO, TXTCWID, TXTBUFC, TXTCHAR, TXTSCRL, TXTCLRLN, TXTCOPY | `text.c` | the library's shared variables (D_2014-2033), TXT_puts and its line routines (D_2034-2048), TXT_gotoxy, TXT_charWidth, TXT_bufc, TXT_putc/putcAL/cr/newLine, TXT_scrollUp/scrollUp1, TXT_clearLine, TXT_copyLine |
| VIDPORT, VSYNC, VRETRACE, PALSET | `video.c` | VID_initPort, VID_waitRetrace, VID_inRetrace, PAL_setAll |
| MOUSDATA, MOUSEINI, MOUSESRV, MOUSESHO, MOUSEHID, MOUSERST, MOUSESAV, MOUSEDRW | `mouse.c` | the mouse's variables (D_209E-20C7), MOUSE_init/serve/show/hide/restoreBG/saveBG/clamp/draw |
| events.asm, MOUSEVT | `events.c` | the event module's data (D_2052-209D), its code segment's variables (`evtCode`), C_07D9_0021, every routine, EVT_get |
| LIB/KEYB.ASM | `keyb.c` | KeyboardInstall/Clear/ClearAll/Remove/SetCallback, `keyDown`, the int 9 handler as `KEYB_interrupt(scan)` |
| LIB/CALIBDRV.ASM | `calibdrv.c` | DrvCountLoop, DrvCalibTimerInt, DrvCalibrate (D_2418-2454) |
| LIB/RANDOM.ASM | `random.c` | Random, SeedRandom (randomSeed, D_2486) |
| LIB/OSIWRITE.ASM | `doswrite.c` | DOS_write |
| (the machine) | `hw.c` | the port's int 33h, retrace, vectors, BIOS keyboard, timer chip, DrvCalibrate's ticks |

The variables keep DOS's names and sizes, each with its DS offset in a comment; near
pointers are host pointers, far pointers host pointers too (into the DOS arena for far
memory). A far pointer that starts as DGROUP:0000 in DOS points at `sosi_dgroup0`, C0M's
four zero bytes, so that `*D_201A` reads 0 before TM.DRV is loaded, as in DOS.

## What SAVAGE.EXE's C reaches

TXT_gotoxy, TXT_charWidth, TXT_puts/putc/bufc (through TXTPRINT.C), and with them the
new line, scrolling and clearing; VID_waitRetrace, VID_initPort (VMODE.C), PAL_setAll; the
shape routines (through SHPEDGE.C, SHPHIGH.C); DOS_write, DrvCalibrate, Random,
SeedRandom; and the event module's Escape flag `C_07D9_0021` (title.c). Nothing calls
EvtInstall, KeyboardInstall or MOUSE_init: the mouse modules, KEYB and the rest of
events.asm never run in SAVAGE.EXE. They are ported all the same, routine for routine.

## Differences from U.EXE's library

TXTJUST is U.EXE's (u6-decompiled's `port/u/osilib/text.c`, from which `text.c` takes it),
made pascal. TXTCHAR is newer: no variables; whether a character fits is tested on the
cursor alone (`curX + D_2030 - 1 > right`, D_2030 never set: a character is never
moved to a new line for its width, only when the cursor is already past the window's
right + 1); a character whose line would end below the window's bottom is not drawn.
TXT_clearLine fills font-height lines (U.EXE: height + 1, through a rectangle fill);
scrolling copies lines through the driver (U.EXE: its own REP MOVSW, and a near call into
a far procedure that crashed). The mouse nests showing and hiding with a counter (D_2061),
as GAME.EXE's does, not U.EXE's.

## Quirks kept

* TXT_putcAL: a new line that scrolls the window (TXT_newLine keeps neither CX nor DX)
  leaves the window's right in CX and its left in DX, which then stand for the font's
  height and the character's width: the bottom test uses the right, and the driver gets
  the left as the width.
* MOUSE_init returns timerRate as it was (a POP takes SetTimerRate's argument back into
  AX over the number of buttons); MOUSE_serve's buttonM is the bit that changed;
  MOUSE_draw drops x's bit 15 with a mouse installed (SHL then SHR).
* EvtReadClock computes seconds * 60 + minutes * 3600 + hours * 3600.
* EvtPollMouse copies D_2061 into D_20A4's status (a 9-byte REP MOVSB).
* EvtQueue: a button event's cx loses its bit 15; a queue full loses its first event.
* EVT_get compares the queue's pointers signed, EvtQueue and EvtFind unsigned (the same
  while the queue is below DS:8000h, as Turbo C's near heap is).
* DrvCalibrate compares the first two samples nine times (the loop never advances).
* TXT_scrollUp(0) scrolls 65536 times; TXT_clearLine with a font height of 0 fills 65536
  lines; TXT_lineFull's 8-bit DIV can be a divide error (`dos_divide_error`).

Changed: a text window narrower than nothing (left > right + 1) loops for ever in DOS;
the port draws after the first new line that did not help (logged). TXT_puts on a line
that starts with a space after a 10, the cursor past the window's right, makes no progress
and prints the same empty line again, for ever unless centring moves the cursor until a
word fits; the port gives up after 128K such passes (logged) — the test finds these hangs
(about one string in a few hundred of its random windows) and checks that the C returns. The mouse routines
before MOUSE_init (D_20A2 0: DOS reads C0M's data as the mouse) do nothing (logged).
DOS_write with a segment 0 buffer retries for ever in DOS; the port ends the session, as
DOS_read does. Alt-X without an Alt-X callback (DOS jumps into DGROUP:0000) counts as a
callback returning 0.

## The machine (hw.c) and the hook points

The library reaches the hardware only through `sosi.h`'s `sosi_*` functions:

* **int 33h** (`sosi_int33`): the platform's mouse; reset gives FFFFh and 2 buttons when
  `plat_mouse_present`; AX=3 pumps and reads `plat_mouse_state` (x doubled, clamped);
  AX=4 is ignored (the host's pointer is not moved).
* **the retrace** (`sosi_vsync`): VID_waitRetrace waits for the start of the next frame of
  the 70.086 Hz grid; VID_inRetrace too, unless it comes in the same millisecond of the frame
  a VID_waitRetrace just ended in (as U.EXE's port, docs there). `sosi_vsync_poll` is the
  assembly's own loop on a port reader (the tests use it).
* **vectors** (`sosi_getvect`, `sosi_setvect`): `runtime/wou/pit.c`'s `wou_vectors`.
* **int 8**: EvtInstall hooks `EvtTimerHandler` through HookVector (`wou_vectors[8]`), which
  `wou_timer_pump` calls at the timer's rate; DrvCalibrate sets `DrvCalibTimerInt` there.
* **int 9**: the port's keyboard pump calls `KEYB_interrupt(scan)` for each make/break code
  (E0h before an extended key's) once `keybCode.installed`; the handler calls the key
  callback (EvtKeyCallback when the event module is installed). Not wired: SAVAGE.EXE
  never installs it.
* **int 16h** (`sosi_bioskey`): `plat_key_available`, `plat_key_get`.
* **ports 40h/43h** (`sosi_pit_divisor`): ignored; the port's int 8 rate is pit.c's
  `timerDivisor` (DrvCalibrate's 18.2 Hz while it counts is not followed).
* **DrvCalibrate's ticks** (`sosi_calib_poll`, after each driver call of DrvCountLoop):
  int 8 every `sosi_drv_calls_per_tick` = 2048 calls, so DrvCalibrate() = 8 on every host
  and every run: the least that keeps frame skipping off (`max(1, 2 - 8 / 8) == 1`), as on
  a fast machine of 1990. DrvCalibrate still waits TimerDelay(124000h) (half a second).
* **Ctrl-Alt-Del** (`sosi_reboot`): logged, the session ends.

## TM.DRV's entries

The library calls TM.DRV through the pointer variables `LIB/tmdrv.c` fills in, as the
assembly does. Stack-called ones take the C arguments in the order SAVAGE.EXE's C pushes
them (D_2B3A, D_3530: surface, saveBuf, x, y, shapes, index; D_2BC6: surface, x, y,
shapes, index; D_2B34, read a pixel: surface, x, y, returning it; D_2B8C, put a pixel:
surface, x, y, color — CALIBDRV pushes x and y as one long 0). The three register-called
ones take their registers as arguments in this order (`port/savage/tm.h`'s TM_02, TM_04,
TM_06):

| entry | arguments |
|---|---|
| drvPutChar (+02) | character (AX), text window (BX), font height (CX), width (DX), 2 * y (SI) |
| D_2020 (+04) copy a line | segment (ES), scanline table (SI), from y (BX), to y (DI), left (DX), right (CX) |
| D_2024 (+06) fill a line | segment (ES), scanline table (SI), y (BX), left (DX), right (CX), color (AL) |

The assembly assumes the driver keeps its registers (TXT_clearLine does not reload AL, DX,
SI, ES between two fills); a C driver does by construction.

## Tests

`port/tests/sosi_diff.py [--quick] [--seed N] [test...]` (run with WSL's
`~/.venvs/u6tests/bin/python`) builds the library with `port/tests/sosi_shim.c` and
SHPHIGH.C into a shared library and runs the original routines of SAVAGE.EXE
(gamedata/SAVAGE, relocated at 1000h, DS = SS = DGROUP) in unicorn on the same inputs.
Everything outside the library is a stand-in on both sides that logs its calls with their
arguments (pointers as DOS values): TM.DRV's entries, the callbacks, malloc/free, exit,
MEM_alloc/MEM_free, SetTimerRate, HookVector, UnhookAll, TimerDelay, the OSI error
handler, int 33h, the retrace reads (each read toggles bit 3; the reads counted), int 21h
2Ch/35h/25h/42h/40h, int 16h, int 10h 1012h, int 15h, the timer chip. After each call the
logs, the results, the library's DGROUP variables, the code segments' variables, the
structures, the event queue, buffers, palette and screen are compared. Groups: TEXT, SHAPE,
VIDEO, MOUSE, EVENTS, KEYB, CALIB, RANDOM, WRITE (the script's docstring lists the
routines). Not covered: real time (hw.c's waits), the port's int 9 and int 8 pumps, the
Tandy keyboard's int 15h beyond its carry flag.
