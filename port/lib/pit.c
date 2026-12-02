/* PIT.ASM and CALIB.ASM's LoopDelay: Savage Empire's library's timer chip rate, interrupt vectors
 * taken over and given back, delays; and Turbo C's enable() and disable(). In C, with the interrupt
 * vectors the port's own (the host has none).
 *
 * The game takes over int 8, the timer, three times when its music starts (../SRC_S/music.c's
 * StartSound): SetTimerRate(60) (PIT.ASM's timerInt, which runs the old handler, the BIOS's, at
 * each carry of its sum of divisors, about 18.2 Hz), then SoundTimer (the music player), then
 * STRAX.DRV's timer routine; each handler keeps the vector it replaced (HookVector's pOld) and
 * chains to it. The port keeps a vector table of host functions (se_vectors) and calls int 8's
 * from the game's own thread, at the game's wait and poll points (se_timer_pump, from the
 * platform's pump), as many times as the rate has elapsed since: the handlers change only the
 * music's state, and the one value of it the game reads, musicMarker, is recorded and replayed
 * (SRC/hookgame.h's RV_MUSIC_MARKER). DOS ran them between any two instructions; nothing the game
 * decides depends on where.
 *
 * TimerDelay(n) waits for n steps of the timer chip (1193182 a second): real time in the port, none
 * in a replay (osi_spin_ns). LoopDelay (a callback the game gives STRAX.DRV, for the time an OPL
 * register write takes) does nothing: GAME.EXE never calibrates its loop (loopsPerTick stays 1, a
 * delay of t / 256 loops), and the port's OPL emulator needs no wait. */
#include "osi.h"
#include "plat.h"

#include <stdint.h>
#include <stdlib.h>

typedef void (*vector_fn)(void);

/* the interrupt vectors the game takes over: 0 is the BIOS's (nothing, in the port) */
vector_fn se_vectors[256];

uint16_t timerDivisor;          /* D_2456 in SAVAGE.EXE: the timer chip's divisor (0: 65536) */
uint16_t timerRate;             /* the rate asked for (Hz; 0 when 18 or less) */

/* PIT.ASM's struct tHook: a vector taken over (hookList, last taken first) */
struct tHook {
	struct tHook *hNext;
	int16_t hIntNo;             /* FFFFh: given back */
	vector_fn hOld;
};
static struct tHook *hookList;
static struct tHook timerHook = {0, -1, 0};

void disable(void) {}
void enable(void) {}

/* HookVector(intNo, handler, hook, pOld): the vector set to handler, the old one kept in hook
 * (malloc'ed when 0) and in *pOld (when not 0); returns the old vector, 0 when out of memory.
 * The game's hooks are 8 bytes (music.c's D_3FDC, D_3FAA: DOS's struct tHook), too small for the
 * host's: the port always takes one of its own for them (hook_vector with 0). */
static vector_fn hook_vector(int intNo, vector_fn handler, struct tHook *hook, vector_fn *pOld)
{
	vector_fn old;
	intNo &= 0xFF;
	if (!hook)
		hook = (struct tHook *)malloc(sizeof *hook);
	if (!hook)
		return 0;
	old = se_vectors[intNo];
	if (pOld)
		*pOld = old;
	se_vectors[intNo] = handler;
	hook->hIntNo = (int16_t)intNo;
	hook->hOld = old;
	hook->hNext = hookList;
	hookList = hook;
	return old;
}

vector_fn HookVector(int intNo, vector_fn handler, struct tHook *hook, vector_fn *pOld)
{
	(void)hook;
	return hook_vector(intNo, handler, 0, pOld);
}

/* PIT.ASM's timerInt: the BIOS's handler (nothing here) at each carry of the divisors' sum */
static uint16_t timerStep, timerSum;
static vector_fn oldInt8;
static void timerInt(void)
{
	uint32_t s;
	if (timerStep) {
		s = (uint32_t)timerSum + timerStep;
		timerSum = (uint16_t)s;
		if (!(s >> 16))
			return;
	}
	if (oldInt8)
		oldInt8();
}

static uint32_t last_ms;
static double owed;

/* an exec (port/sys/portmain.c): the next program's PIT.ASM data as DOS loads it (no hooks, no
 * rate asked for). The vectors are the machine's and stay: the program before gave its back */
void pit_program_reset(void)
{
	hookList = 0;
	timerHook.hNext = 0;
	timerHook.hIntNo = -1;
	timerHook.hOld = 0;
	timerDivisor = timerRate = 0;
	timerStep = timerSum = 0;
	oldInt8 = 0;
}

void SetTimerRate(int hz)
{
	hz = (int16_t)hz;
	timerRate = (uint16_t)hz;
	if ((unsigned)hz <= 0x12) {
		timerRate = 0;
		timerStep = 0;
	} else {
		timerStep = (uint16_t)(1193182UL / (uint16_t)hz);
	}
	timerDivisor = timerStep;
	if (timerHook.hIntNo == -1)
		hook_vector(8, timerInt, &timerHook, &oldInt8);
	last_ms = plat_ms();
	owed = 0;
}

void TimerDelay(uint32_t n)
{
	osi_spin_ns((uint64_t)n * 1000000000ULL / 1193182ULL);
}

void UnhookVector(int intNo)
{
	struct tHook **pp = &hookList, *h;
	for (h = *pp; h; pp = &h->hNext, h = h->hNext) {
		if (h->hIntNo == (intNo & 0xFF)) {
			*pp = h->hNext;
			h->hIntNo = -1;
			se_vectors[intNo & 0xFF] = h->hOld;
			return;
		}
	}
}

void UnhookAll(void)
{
	if (timerHook.hIntNo != -1) {
		timerStep = 0;
		timerDivisor = 0;
	}
	while (hookList && (uint16_t)hookList->hIntNo <= 0xFF) {
		struct tHook *h = hookList;
		int no = h->hIntNo;
		h->hIntNo = -1;
		hookList = h->hNext;
		se_vectors[no] = h->hOld;
	}
}

void LoopDelay(uint32_t t)
{
	(void)t;
}

/* --video (port/sys/video.c): int 8 runs from the video's clock, its frames, instead of the host's,
 * so the music in the video keeps the game's pace (under a replay it runs as fast as the host can).
 * Nothing the game decides on depends on when it runs: the one value of the music it reads,
 * musicMarker, is recorded and replayed */
int se_timer_video;

/* the timer chip's divisor (0 stands for 65536) */
uint32_t se_timer_divisor(void)
{
	return timerDivisor ? timerDivisor : 65536u;
}

/* int 8 once, through the chain the programs hooked */
void se_timer_int8(void)
{
	if (se_vectors[8])
		se_vectors[8]();
}

/* the platform's pump: int 8 as many times as the timer chip's rate has elapsed since the last
 * call, at most a second's worth */
void se_timer_pump(void)
{
	uint32_t now = plat_ms();
	double hz = 1193182.0 / (timerDivisor ? timerDivisor : 65536);
	int n;
	if (!se_vectors[8] || se_timer_video) {
		last_ms = now;
		return;
	}
	owed += (double)(uint32_t)(now - last_ms) * hz / 1000.0;
	last_ms = now;
	if (owed > hz)
		owed = hz;
	for (n = (int)owed; n > 0; n--)
		se_vectors[8]();
	owed -= (int)owed;
}
