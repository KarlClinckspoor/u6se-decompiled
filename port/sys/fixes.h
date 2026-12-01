/* The fixes of the original's faults and the enhancements (runtime/sys/rtfixes.h): Savage
 * Empire's bits, in the order of fixes.c's table. Each is off unless the player turns it on
 * (--fixes, or fixes= in seport.cfg; the settings screen's Fixes tab); off, the port plays exactly
 * as DOS does: the game's code tests them only in port-only lines (SRC/seport.h's SE_FIX, under
 * !__TURBOC__), so the DOS builds never see them. docs/port/FIXES.md.
 *
 * Ultima VI's code review (CR-001 to CR-022) is still to be run on the shared code (u6-decompiled's
 * docs/PROVING_A_PORT.md, "The same review on those games"); its faults that apply come here. */
#ifndef PORT_FIXES_H
#define PORT_FIXES_H
#include "rtfixes.h"

enum {
	FIX_TRISTIA_ENDING,     /* SE-001: Tristia's ending after the Avatar spurned Aiela for her */
	FIX_EMS_RELEASE,        /* SE-002: GAME.EXE frees its EMS before running SAVAGE.EXE without a character */
	FIX_COUNT,
	FLAG_COUNT = FIX_COUNT  /* no enhancements yet */
};

#endif
