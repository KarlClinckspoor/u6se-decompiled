/* CALIBDRV.ASM (SRC_S/LIB, segment 0C97): how many calls of a TM.DRV routine fit in a timer
 * tick. main.c: max(1, 2 - DrvCalibrate() / 8) != 1 turns frame skipping on (D_2BA2 = 0).
 *
 * DOS: the timer chip at 18.2 Hz, TimerDelay(124000h) (half a second), int 8 taken over by
 * DrvCalibTimerInt, which samples DrvCountLoop's counter at each tick and stops it at the
 * eleventh; DrvCountLoop calls D_2B8C (TM.DRV +1Ah) on the screen until then. The result is
 * the difference of the first two samples / 256 (the loop over the samples never advances: it
 * compares the same pair nine times), at least 1, computed once.
 *
 * The port: the same code; the interrupt cannot come between two instructions, so DrvCountLoop
 * calls sosi_calib_poll after each driver call, where the port's int 8 runs (hw.c): every
 * sosi_drv_calls_per_tick calls, the same count on every machine and every run, so the result
 * does not depend on the host's speed (hw.c: 2048 calls a tick, a result of 8, frame skipping
 * off, as on the fast machines of its time).
 */
#include "sosi.h"

/*2418*/ uint8_t drvCalCounting = 0;    /* 1 while DrvCountLoop counts */
/*2419*/ uint8_t drvCalNSamples = 0;    /* samples taken */
/*241A*/ uint32 drvCalSamples[11];      /* the loop counter at each timer tick (10 used) */
/*2446*/ uint16 drvCalCount = 0;        /* the loop counter (low word) */
/*2448*/ uint16 drvCalCountHi = 0;      /* (high word) */
/*244A*/ void (*drvCalOldInt8)(void) = 0;   /* the timer interrupt before */
/*244E*/ uint16 drvCallsPerTick = 1;    /* loops in a timer tick / 256 */
/*2450*/ void (*drvCalHandler)(void) = DrvCalibTimerInt;   /* the sampling interrupt handler */
/*2454*/ uint8_t drvCalDone = 0;        /* calibrated */

/* DrvCountLoop (0C97:0002, cdecl): v = D_2B34(screen, 0, 0), the pixel at (0, 0);
 * D_2B8C(screen, 0, 0, v), that pixel put back, n times, or until the timer handler stops the
 * count */
void DrvCountLoop(uint32 n)
{
	int v = ((int (*)())D_2B34)(&D_2B1A, 0, 0);

	drvCalCountHi = (uint16)(n >> 16);
	drvCalCount = (uint16)n;
	drvCalNSamples = 0;
	drvCalCounting++;
	if (drvCalCount == 0)
		goto high;
	for (;;) {
		D_2B8C(&D_2B1A, 0, 0, (int)(int16)v);
		sosi_calib_poll();
		if (drvCalCounting == 0)
			return;
		if (--drvCalCount != 0)
			continue;
high:
		if (drvCalCountHi == 0) {
			drvCalCounting--;
			return;
		}
		drvCalCountHi--;
	}
}

/* DrvCalibTimerInt (0C97:006E): while counting, the counter sampled at each tick; the
 * eleventh tick stops the count; then the previous handler */
void DrvCalibTimerInt(void)
{
	if (drvCalCounting) {
		uint8_t bl = drvCalNSamples;
		if (bl >= 10) {
			drvCalCounting = 0;
		} else {
			drvCalSamples[bl] = (uint32)drvCalCount | ((uint32)drvCalCountHi << 16);
			drvCalNSamples++;
		}
	}
	if (drvCalOldInt8)
		drvCalOldInt8();
}

/* DrvCalibrate (0C97:00BE): once; the count / 256 */
int DrvCalibrate(void)
{
	uint16 cx, bx, ax;

	if (drvCalDone)
		return (int16)drvCallsPerTick;
	drvCalDone = 1;
	sosi_pit_divisor(0);
	TimerDelay(0x124000);
	drvCalOldInt8 = sosi_getvect(8);
	sosi_setvect(8, drvCalHandler);
	DrvCountLoop(0xFFFFFFFFu);
	sosi_setvect(8, drvCalOldInt8);
	bx = 1;
	for (cx = 9; cx; cx--) {
		uint32 d = drvCalSamples[0] - drvCalSamples[1];
		ax = (uint16)(d >> 8);
		if (bx < ax)
			bx = ax;
	}
	drvCallsPerTick = bx;
	sosi_pit_divisor(timerDivisor);
	return (int16)drvCallsPerTick;
}
