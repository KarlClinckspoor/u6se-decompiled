/* The fixes of the original's faults and the enhancements (runtime/sys/rtfixes.h): Savage
 * Empire's bits. None yet: Ultima VI's code review (CR-001 to CR-022) is to be run on the shared
 * code first (u6-decompiled's docs/PROVING_A_PORT.md, "The same review on those games"), each
 * fault that applies then a session and a fix here, off by default. */
#ifndef PORT_FIXES_H
#define PORT_FIXES_H
#include "rtfixes.h"

enum {
	FIX_COUNT,
	FLAG_COUNT = FIX_COUNT
};

#endif
