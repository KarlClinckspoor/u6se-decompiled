/*
 * The Savage Empire (Worlds of Ultima) - SAVAGE.EXE
 *
 * The project's own macros shared by the DOS build and the native port, kept underneath
 * Exhume's runtime/include/portable.h (int16, uint16, int32, uint32, NEARPTR, ...), as
 * GAME.EXE's SRC/seport.h. Every C source of SAVAGE.EXE includes it.
 *
 * The library sources GAME.EXE links too (LIB/HEAP.C, MEMORY.C, LIB*.C, LZC.C) include
 * "seport.h" by name: GAME.EXE's build finds SRC/seport.h first, SAVAGE.EXE's this one; both
 * give the same types.
 *
 * Under Turbo C every one is the original type or tokens, so the DOS build compiles to the
 * same bytes (tools/se/sebuild.py --target savage checks SAVAGE.EXE).
 */
#ifndef __SEPORT_H__
#define __SEPORT_H__

#include "portable.h"

/*SE_FIX(f): whether the port's fix f of the original's faults is on (port/sys/fixes.h,
  docs/port/FIXES.md), as GAME.EXE's SRC/seport.h. Used only in lines under #ifndef __TURBOC__,
  so that SAVAGE.EXE's DOS build never sees a fix*/
#ifndef __TURBOC__
#include "../port/sys/fixes.h"
#define SE_FIX(f) ((enhance_on >> (f)) & 1u)
#endif

#endif
