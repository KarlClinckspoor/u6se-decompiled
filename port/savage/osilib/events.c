/* events.asm (segment 07D9): the timer tick (int 8) handler and its callbacks, the keyboard
 * callback (Escape, Alt-X, Ctrl-Alt-Del), the mouse, and a queue of input events; and
 * MOUSEVT.ASM's EVT_get, which takes the next one.
 *
 * SAVAGE.EXE's C reaches only the Escape flag C_07D9_0021 (title.c reads and writes it):
 * nothing installs the module (EvtInstall), so nothing else of it runs in SAVAGE.EXE. The rest
 * is here with the library, instruction by instruction.
 *
 * An event: 16 bytes of near memory: type (word; FFFFh: taken out), cx, dx, the ticks (long),
 * the buttons and keys word, the mouse x, y. Types: 1 a button released, 2 pressed (cx the
 * button, 1-3), 3 a key pressed, 4 released, 5 repeated (cx the scan code, dx D_208A),
 * 0Dh the mouse moved (cx, dx how far). The queue is a ring of near memory (malloc), its
 * pointers D_2096 (the first event), D_2098 (where the next goes), D_209A (the start), D_209C
 * (the last entry): near pointers, host pointers here. EVT_get compares them signed (JLE),
 * EvtQueue and EvtFind unsigned: the same while the queue is below DS:8000h, as Turbo C's
 * near heap is; the port compares host pointers.
 *
 * The interrupt handlers, for the port's pumps (no interrupts on the host):
 *   EvtTimerHandler: the int 8 vector EvtInstall sets (HookVector, runtime/wou/pit.c's
 *     wou_vectors[8]); wou_timer_pump calls it as the timer's rate has elapsed;
 *   EvtKeyCallback: the callback EvtInstall gives KeyboardSetCallback; KEYB_interrupt (keyb.c)
 *     calls it for each scan code the port's keyboard pump hands it.
 * The variables of the code segment (cv_0002-0028, 0293) are evtCode's fields.
 */
#include "sosi.h"
#include "plat.h"

#include <stdlib.h>
#include <string.h>

/* ==== the module's data (DS:2052-209D) ==== */

/*2052*/ uint8_t D_2052[8];          /* not referenced */
/*205A*/ int16 D_205A = 0;           /* the last mouse state: x */
/*205C*/ int16 D_205C = 0;           /*   y */
/*205E*/ uint8_t D_205E = 0;         /*   buttons (left: bit 0) */
/*205F*/ uint8_t D_205F = 0;         /*   (right: bit 1) */
/*2060*/ uint8_t D_2060 = 0;         /*   (middle: bit 2) */
/*2061*/ int16 D_2061 = 0;           /* the pointer is shown at 0, hidden below; -1 after EvtInstall */
/*2063*/ uint8_t D_2063 = 0;
/*2064*/ int16 D_2064 = 0;           /* the number of events in the queue */
/*2066*/ uint32 D_2066 = 0;          /* the time of day at EvtInstall (EvtReadClock) */
/*206A*/ uint32 D_206A = 0;          /* timer ticks (long) */
/*206E*/ uint32 D_206E = 0;          /* timer ticks (long) */
/*2072*/ uint16 D_2072 = 0;          /* key repeat: ticks before the first repeat */
/*2074*/ uint16 D_2074 = 0;          /*   ticks between repeats */
/*2076*/ uint32 D_2076 = 0;          /* double click: ticks (long) */
/*207A*/ uint16 D_207A = 0;
/*207C*/ uint16 D_207C = 0;
/*207E*/ uint16 D_207E = 0;          /* key repeat: 0 before the first repeat, then 1 */
/*2080*/ uint32 D_2080 = 0;          /* key repeat: the ticks at the last key event */
/*2084*/ uint32 D_2084 = 0;          /* the ticks at the last button press */
/*2088*/ int16 D_2088 = -1;          /* the last key (scan code) */
/*208A*/ int16 D_208A = -1;
/*208C*/ uint16 D_208C = 0;          /* what EvtInstall's init returned (1: no mouse) */
/*208E*/ uint16 D_208E = 0;          /* the last button pressed */
/*2090*/ uint16 D_2090 = 0;          /* the buttons (bits 1-3) */
/*2092*/ uint16 D_2092 = 0;          /* the last mouse buttons */
/*2094*/ uint16 D_2094 = 0;
/*2096*/ char *D_2096 = 0;           /* the queue: the first event */
/*2098*/ char *D_2098 = 0;           /*   where the next event goes */
/*209A*/ char *D_209A = 0;           /*   the buffer */
/*209C*/ char *D_209C = 0;           /*   its last entry */

/* 07D9:0021: nonzero when Escape (or, as title.c sets it, any key) was pressed */
unsigned char C_07D9_0021 = 0;

struct tEvtCode evtCode;

/* EvtNoCallback (07D9:002A) */
void EvtNoCallback(void)
{
}

/* EvtIret (07D9:0587): the "previous" timer handler until one is installed */
void EvtIret(void)
{
}

/* EvtDebugStub (07D9:05DC) */
void EvtDebugStub(void)
{
}

/* EvtDebugMark (07D9:03CE) */
void EvtDebugMark(void)
{
	EvtDebugStub();
	EvtDebugStub();
}

/* EvtReadClock (07D9:002B): D_2066 = int 21h 2Ch's seconds * 60 + minutes * 3600 + hours *
 * 3600 (so the assembly computes it) */
static void EvtReadClock(void)
{
	union REGS r;
	uint16 ch;

	r.x.ax = 0x2C21;
	intdos(&r, &r);
	D_2066 = (uint32)r.h.dh * 0x3C;
	D_2066 += (uint32)r.h.cl * 0xE10;
	for (ch = r.h.ch; ch; ch--)
		D_2066 += 0xE10;
}

/* EvtInstall (07D9:0067, pascal): init called (2: give up, uninstalled); a queue of nEvents
 * events allocated; the counters cleared, the callbacks EvtNoCallback; the mouse initialised
 * unless init returned 1; the rate, the timer handler (int 8) and the keyboard handler
 * installed. Returns 1, 2 when init gave up, 0 out of memory. */
int EvtInstall(int nEvents, int (*init)(void), int n)
{
	uint16 ax, size;
	char *p;

	EvtUninstall();
	EvtReadClock();
	ax = 1;
	if (init) {
		evtCode.tick = (void (*)(void))init;
		ax = (uint16)init();
		if (ax == 2) {
			evtCode.installed = 0;
			return 2;
		}
	}
	D_208C = ax;
	evtCode.cv_001A = 1;        /* DS */
	size = (uint16)((uint16)nEvents * 16);
	p = (char *)malloc(size);
	if (!p) {
		evtCode.installed = 0;
		return 0;
	}
	D_209A = D_2096 = D_2098 = p;
	D_209C = p + (uint16)(size - 16);
	D_206A = 0;
	D_2084 = 0;
	D_206E = 0;
	D_2064 = 0;
	D_2094 = 0;
	D_2092 = 0;
	D_207C = 0;
	evtCode.periodLeft = 0;
	evtCode.periodN = 5;
	D_20A4.installed = 0;
	evtCode.periodic = EvtNoCallback;
	evtCode.tick = EvtNoCallback;
	evtCode.oldTimer = EvtIret;
	evtCode.ticksLeft = 1;
	evtCode.ticksEach = 1;
	D_2088 = D_208A = D_2061 = -1;
	if (D_208C != 1)
		EvtMouseInit(D_20A4.shapes, n);
	EvtSetRate(1);
	HookVector(8, EvtTimerHandler, 0, &evtCode.chain);
	KeyboardInstall();
	KeyboardSetCallback(EvtKeyCallback);
	evtCode.installed = 1;
	return 1;
}

/* EvtUninstall (07D9:01A7): the queue freed, the vectors and the keyboard given back */
void EvtUninstall(void)
{
	if (evtCode.installed != 1)
		return;
	free(D_209A);
	UnhookAll();
	KeyboardRemove();
	evtCode.installed = 0;
}

/* EvtSetRate (07D9:01CB, pascal): with timerRate set, an update every timerRate / 60 ticks (at
 * least 1); else every r ticks, the timer at r * 60 Hz */
void EvtSetRate(int r)
{
	uint16 ax;

	if (timerRate != 0) {
		ax = (uint16)(timerRate / 0x3C);
		if (ax == 0)
			ax = 1;
		evtCode.ticksEach = ax;
		return;
	}
	evtCode.ticksEach = (uint16)r;
	SetTimerRate((int16)(uint16)((uint16)r * 0x3C));
	evtCode.ticksLeft = 1;
}

/* EvtMouseInit (07D9:0209, pascal): the pointer shapes; a background buffer as large as the
 * largest (+ 4 * SHP_height in EGA, mode 0Dh) from MEM_alloc(size, 10h); then MOUSE_init(D_20A4,
 * n) */
void EvtMouseInit(void *shapes, int n)
{
	uint32 size;
	void *buf;

	D_20A4.shapes = shapes;
	size = (uint32)SHP_maxSize((char *)shapes);
	if (vidMode == 0x0D)
		size += (uint16)((uint16)SHP_height((char *)shapes) << 2);
	buf = MEM_alloc((int32)size, 0x10);
	if (!buf)
		return;
	D_20A4.saveBuf = buf;
	MOUSE_init(&D_20A4, n);
}

/* EvtMouseFree (07D9:0275) */
void EvtMouseFree(void)
{
	MOUSE_hide();
	MEM_free(D_20A4.saveBuf);
	D_20A2->installed = 0;
}

/* EvtQueue (07D9:0294, AX type, CX, DX): an event at D_2098 (not of type 1 while noQueue; not
 * re-entered); a full queue loses its first event */
void EvtQueue(uint16 type, uint16 cx, uint16 dx)
{
	char *si;
	uint16 ax;

	if (evtCode.noQueue == 1 && type == 1)
		return;
	if (evtCode.inQueue == 1)
		return;
	evtCode.inQueue++;
	if ((int16)type < 3) {
		D_2094 &= 0xFFE0;
		D_2090 &= 0x000F;
		if (type == 2)
			D_2090 |= (uint16)(cx << 1);
		else
			D_2090 &= (uint16)~(uint16)(cx << 1);
		cx = (uint16)((uint16)(cx << 1) >> 1);
	} else if ((int16)type < 9) {
		D_2090 &= 0xFFE0;
		D_2094 &= 0x000F;
	} else if (type == 0x0D) {
		D_2094 &= 0xFFE0;
		D_2090 &= 0x000F;
	}
	si = D_2098;
	s_wr16(si, type);
	s_wr16(si + 6, (uint16)D_206A);
	s_wr16(si + 8, (uint16)(D_206A >> 16));
	D_2094 = (uint16)(D_2090 | D_2094);
	s_wr16(si + 0x0A, D_2094);
	s_wr16(si + 2, cx);
	s_wr16(si + 4, dx);
	s_wr16(si + 0x0C, (uint16)D_205A);
	s_wr16(si + 0x0E, (uint16)D_205C);
	if (type == 2) {
		uint32 t = (uint32)s_rd16(si + 6) | ((uint32)s_rd16(si + 8) << 16);
		if (dx == 3) {
			s_wr16(si + 0x0A, (uint16)(s_rd16(si + 0x0A) | 0x10));
		} else if ((uint32)(t - D_2084) < D_2076) {
			/* a double click: the button of the first click */
			s_wr16(si + 0x0A, (uint16)(s_rd16(si + 0x0A) | 0x10));
			s_wr16(si + 4, D_208E);
		}
		D_2084 = t;
		D_208E = cx;
	}
	si = D_2098;
	if (D_2064 != 0 && si == D_2096) {
		si += 16;
		if (si > D_209C)
			si = D_209A;
		D_2096 = D_2098 = si;
		D_2064--;
	} else {
		si += 16;
		if (si > D_209C)
			si = D_209A;
		D_2098 = si;
	}
	D_2064++;
	evtCode.inQueue--;
}

/* EvtPollMouse (07D9:03DF): with a mouse installed (and installed <= 3, signed), its state:
 * D_2090's bits 1-3 the buttons (bit 0 with any); a button that changed queued (released or
 * pressed); a move noted (D_20BE, D_20C4: how far; D_20C6 = 1); then, the pointer shown, the
 * state copied into D_20A4 (9 bytes: x, y, buttons, D_2061 as status) with the pointer hidden.
 * Returns 1 when something changed (0, or AX as the caller left it when no mouse: 0 here) */
int EvtPollMouse(void)
{
	struct tMouse *m = D_20A2;
	uint16 ax, bx = 0, cx, dx;
	uint16 savecx = 0, savedx = 0;
	union REGS r;
	int held;

	D_20C6 = 0;
	if (!m || m->installed == 0)
		return 0;
	if ((int8_t)m->installed > 3)
		return 0;
	r.x.ax = 3;
	r.x.bx = r.x.cx = r.x.dx = 0;
	sosi_int33(&r);
	bx = r.x.bx;
	cx = (uint16)(r.x.cx >> 1);
	dx = r.x.dx;
	D_2090 &= 0xFFF0;
	ax = bx;
	ax = (uint16)((ax & 0xFF00) | (uint8_t)(ax << 1));
	if ((uint8_t)ax != 0)
		ax |= 1;
	D_2090 |= ax;
	held = evtCode.noQueue == 1;
	if (held) {
		ax = bx;
		savedx = dx;
		savecx = cx;
	} else {
		ax = D_2092;
		D_2092 = bx;
		ax ^= bx;
		if (ax == 0)
			goto moved;
		D_205A = (int16)cx;
		D_205C = (int16)dx;
	}
	/* L_0435: each button whose bit is set in AL: released (1) or pressed (2) */
	{
		uint8_t al = (uint8_t)ax, ah = (uint8_t)(ax >> 8);

		if (al & 1)
			EvtQueue((uint16)((ah << 8) | (1 + (bx & 1))), 1, 0);
		al >>= 1;
		if (al & 1)
			EvtQueue((uint16)((ah << 8) | (1 + ((bx >> 1) & 1))), 2, 0);
		al >>= 1;
		if (al & 1)
			EvtQueue((uint16)((ah << 8) | (1 + ((bx >> 2) & 1))), 3, 0);
	}
	if (!held)
		goto state;
	cx = savecx;
	dx = savedx;
moved:
	if ((uint16)D_205A == cx && (uint16)D_205C == dx)
		return 0;
	D_20BE = (int16)(uint16)(cx - (uint16)D_205A);
	D_20C4 = (int16)(uint16)(dx - (uint16)D_205C);
	D_20C6 = 1;
	D_205A = (int16)cx;
	D_205C = (int16)dx;
state:
	D_205E = D_205F = D_2060 = (uint8_t)bx;
	if (D_2061 <= -1)
		return 0;
	if (s_far16(D_201A, 0) == 0 && s_far16(D_34F2, 0) == 0) {
		MOUSE_hide();
		D_20A4.posX = D_205A;
		D_20A4.posY = D_205C;
		D_20A4.buttonL = (char)D_205E;
		D_20A4.buttonR = (char)D_205F;
		D_20A4.buttonM = (char)D_2060;
		D_20A4.status = D_2061;
		MOUSE_show();
	}
	return 1;
}

/* EvtTimerHandler (07D9:0502): the previous handler (oldTimer); every ticksEach ticks (not
 * re-entered): unless noQueue, the mouse polled, the tick callback, and every periodN + 1
 * updates the periodic one (periodN 0: never); the tick counters up by one; then on to the
 * vector it replaced (chain) */
void EvtTimerHandler(void)
{
	if (evtCode.oldTimer)
		evtCode.oldTimer();
	if (evtCode.inHandler == 0 && --evtCode.ticksLeft == 0) {
		evtCode.inHandler++;
		evtCode.ticksLeft = evtCode.ticksEach;
		if (evtCode.noQueue != 1) {
			EvtPollMouse();
			evtCode.tick();
			if ((int16)--evtCode.periodLeft < 0) {
				evtCode.periodLeft = evtCode.periodN;
				if (evtCode.periodLeft)
					evtCode.periodic();
			}
		}
		D_206A++;
		D_206E++;
		evtCode.inHandler--;
	}
	if (evtCode.chain)
		evtCode.chain();
}

/* EvtCheckKeys (07D9:058C): Alt-X sets altXPressed; Ctrl-Alt-Del reboots; otherwise Escape sets
 * C_07D9_0021 */
void EvtCheckKeys(void)
{
	if (keyDown[0x38] == 1) {
		if (keyDown[0x2D] == 1) {
			evtCode.altXPressed = 1;
			return;
		}
		if (keyDown[0x53] == 1 && keyDown[0x1D] == 1)
			sosi_reboot();
	}
	if (keyDown[1] == 1)
		C_07D9_0021 = 1;
}

/* EvtFillScreen (07D9:05DD, AX): the first 640 words of A000:0000 */
void EvtFillScreen(uint16 ax)
{
	uint16 i;

	for (i = 0; i < 0x280; i++) {
		*dos_seg_ptr(0xA000, (uint16)(2 * i)) = (uint8_t)ax;
		*dos_seg_ptr(0xA000, (uint16)(2 * i + 1)) = (uint8_t)(ax >> 8);
	}
}

/* EvtKeyCallback (07D9:05F5, AL the scan code): unless noQueue, the key queued: a new one as
 * pressed (3) or released (4); the same one again pressed as repeated (5) once D_2072 ticks
 * (then D_2074 each) have passed since its last event (the low words compared), else nothing;
 * then EvtCheckKeys */
void EvtKeyCallback(int al)
{
	uint16 ax = (uint16)(uint8_t)al;

	if (evtCode.noQueue != 1) {
		if ((int16)ax == D_2088) {
			uint16 cx;
			if (ax & 0x80)
				goto check;
			cx = (uint16)(D_206A - D_2080);
			if (D_207E != 0) {
				if (cx < D_2074)
					goto check;
			} else {
				if (cx < D_2072)
					goto check;
			}
			if (D_207E != 1)
				D_207E++;
			D_2080 = D_206A;
			ax = 5;
		} else {
			D_2088 = (int16)ax;
			if (evtCode.noQueue == 1)
				goto check;
			ax = (uint16)(3 + ((ax >> 7) & 1));
			D_207E = 0;
			D_2080 = D_206A;
		}
		EvtDebugMark();
		EvtQueue(ax, (uint16)D_2088, (uint16)D_208A);
	}
check:
	EvtCheckKeys();
}

/* EvtFlush (07D9:06AC) */
void EvtFlush(void)
{
	D_2096 = D_2098 = D_209A;
	D_2064 = 0;
	D_2094 = D_2090;
}

/* EvtQueueHeldKeys (07D9:06C5): a key event (3) for each key down, from scan code 7Fh to 1,
 * but Ctrl (1Dh) and Alt (38h) */
void EvtQueueHeldKeys(void)
{
	uint16 k;

	for (k = 0x7F; k >= 1; k--) {
		if (keyDown[k] == 0 || k == 0x1D || k == 0x38)
			continue;
		EvtQueue(3, k, 0);
	}
}

/* EvtFind (07D9:06F5, AL the type): the first queued event whose type's low byte is AL (*found,
 * SI); returns the type (AX), 0 when there is none (or the type is 0) */
int EvtFind(int type, char **found)
{
	uint8_t saved = evtCode.noQueue;
	uint16 cx = (uint16)D_2064;
	char *si;

	evtCode.noQueue = 1;
	if (cx) {
		si = D_2096;
		do {
			if ((uint8_t)type == (uint8_t)si[0]) {
				*found = si;
				evtCode.noQueue = saved;
				return (int)(uint16)type;
			}
			if (si < D_209C)
				si += 16;
			else
				si = D_209A;
		} while (--cx);
	}
	evtCode.noQueue = saved;
	return 0;
}

/* EvtPeek (07D9:0729, pascal): a copy of the first event of that type */
void EvtPeek(char *e, int type)
{
	char *si;

	if (EvtFind(type, &si))
		memcpy(e, si, 16);
}

/* EvtTake (07D9:074B, pascal): the first event of that type taken out (its type FFFFh in the
 * queue), copied to e with its type */
void EvtTake(char *e, int type)
{
	char *si;
	int ax = EvtFind(type, &si);

	if (ax) {
		s_wr16(si, 0xFFFF);
		memcpy(e, si, 16);
		s_wr16(e, (uint16)ax);
	}
}

/* EvtDiscard (07D9:0775, pascal): every event of that type taken out. A type whose low byte is
 * FFh finds the event it has just taken out (FFFFh) again: DOS loops for ever; the port stops
 * there (logged). */
void EvtDiscard(int type)
{
	char *si;

	while (EvtFind(type, &si)) {
		if ((uint8_t)type == 0xFF && s_rd16(si) == 0xFFFF) {
			plat_log("SAVAGE: EvtDiscard of type %04Xh with one queued (the DOS program hangs here)",
				(unsigned)(uint16)type);
			return;
		}
		s_wr16(si, 0xFFFF);
	}
}

/* EvtPending (07D9:0793, pascal): EvtFind's result */
int EvtPending(int type)
{
	char *si;

	return EvtFind(type, &si);
}

/* EvtCheckAltX (07D9:07A7): after Alt-X, the Alt-X callback; when it returns 0 the vectors and
 * the keyboard are given back and the program exits (with what the stack held as its code: 0
 * here). The callback EvtSetAltXCallback(0) sets, EvtNoCallback, is a bare RET: AX stays what
 * the caller had in it (ax: EVT_get's FFFFh after an event taken out, else unknown, 0 here) */
static void checkAltX(uint16 ax0)
{
	if (evtCode.altXPressed != 0) {
		int ax;
		if (!evtCode.altX) {
			/* DGROUP:0000 until EvtSetAltXCallback: DOS jumps into C0M's data */
			plat_log("SAVAGE: Alt-X without an Alt-X callback (DOS crashes here)");
			ax = 0;
		} else if (evtCode.altX == (int (*)(void))EvtNoCallback) {
			ax = (int16)ax0;
		} else {
			ax = evtCode.altX();
		}
		if ((int16)ax == 0) {
			UnhookAll();
			KeyboardRemove();
			exit(0);
		}
	}
	evtCode.altXPressed = 0;
}

void EvtCheckAltX(void)
{
	checkAltX(0);
}

/* EvtUpdate (07D9:07CE, pascal): the Alt-X check, the queue emptied, then by the bits of what:
 * 1 the keys held queued, 2 the mouse polled (a move queued, type 0Dh), 4 the periodic and 8
 * the tick callback called; then EVT_get(e) */
void EvtUpdate(char *e, int what)
{
	EvtCheckAltX();
	EvtFlush();
	if (what & 1)
		EvtQueueHeldKeys();
	if (what & 2) {
		EvtPollMouse();
		if (D_20C6 == 1)
			EvtQueue(0x0D, (uint16)D_20BE, (uint16)D_20C4);
	}
	if (what & 4)
		evtCode.periodic();
	if (what & 8)
		evtCode.tick();
	EVT_get(e);
}

/* EvtSetMousePos (07D9:0830, pascal): int 33h AX=4 with x doubled, when a mouse is installed */
void EvtSetMousePos(int x, int y)
{
	union REGS r;

	if (!D_20A2 || D_20A2->installed == 0)
		return;
	r.x.ax = 4;
	r.x.bx = 0;
	r.x.cx = (uint16)((uint16)x << 1);
	r.x.dx = (uint16)y;
	sosi_int33(&r);
}

/* EvtSetTickCallback (07D9:0859, pascal): 0 is EvtNoCallback */
void EvtSetTickCallback(void (*f)(void))
{
	evtCode.tick = f ? f : EvtNoCallback;
}

/* EvtSetAltXCallback (07D9:0889, pascal): 0 is EvtNoCallback (a bare RET: AX as it was) */
void EvtSetAltXCallback(int (*f)(void))
{
	evtCode.altX = f ? f : (int (*)(void))EvtNoCallback;
}

/* EvtSetPeriodicCallback (07D9:08B7, pascal) */
void EvtSetPeriodicCallback(void (*f)(void))
{
	evtCode.periodic = f ? f : EvtNoCallback;
}

/* EvtGetMousePos (07D9:08E3, pascal): x, y (int 33h AX=3, x halved), when a mouse is installed */
void EvtGetMousePos(int16 *xy)
{
	union REGS r;

	if (!D_20A2 || D_20A2->installed == 0)
		return;
	r.x.ax = 3;
	r.x.bx = r.x.cx = r.x.dx = 0;
	sosi_int33(&r);
	xy[0] = (int16)(r.x.cx >> 1);
	xy[1] = (int16)r.x.dx;
}

/* ==== MOUSEVT.ASM ==== */

/* EVT_get (0869:000E, pascal): after the Alt-X check, the first event copied to e and taken
 * from the queue; events of type FFFFh are skipped; with none, e's type is 0 */
void EVT_get(char *e)
{
	uint16 ax = 0;
	char *si;

	do {
		checkAltX(ax);
		if (D_2064 == 0) {
			s_wr16(e, 0);
			return;
		}
		si = D_2096;
		ax = s_rd16(si);
		memcpy(e, si, 16);
		si += 16;
		if (si > D_209C)
			si = D_209A;
		D_2096 = si;
		D_2064--;
	} while (ax == 0xFFFF);
}
