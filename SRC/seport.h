/*
 * The Savage Empire (Worlds of Ultima) - GAME.EXE
 *
 * The project's own macros shared by the DOS build and the native port, kept underneath
 * Exhume's runtime/include/portable.h (which this file includes, and which defines int16,
 * uint16, int32, uint32, NEARPTR, STACK_JUNK_SET, ...). It is called seport.h because a
 * project header named portable.h would shadow Exhume's. Every shared source includes it
 * through se.h, never Exhume's directly; Ultima VI's SRC/u6port.h is the model.
 *
 * Under Turbo C every one is the original type or tokens, so the DOS build compiles to the
 * same bytes (tools/se/sebuild.py checks GAME.EXE). On a modern host int is 32 bits and long
 * 64 (32 on Windows), so the game's integers are written with explicit widths (Exhume's
 * portable.h): int16 for Turbo C's int, uint16 for unsigned, int32 for long, uint32 for
 * unsigned long.
 */
#ifndef __SEPORT_H__
#define __SEPORT_H__

#include "portable.h"

/*a string literal the game writes into (DOS has no read-only data; a host keeps literals
  read-only): the port gives it a writable copy of its own. Exhume's WRITABLE_STR is a block-scope
  compound literal, which dies with its block; this one is static, so the pointer may outlive the
  block (talk.c keeps it in VarStr[]), hence the project's definition replaces Exhume's on the host
  (the same `s` under Turbo C). se_writable (port/game/rpport.c) notes the copy, for the replay
  dumps' DATA section, which writes it at the literal's DOS offset (the offset comment in front
  of the literal). Ultima VI's u6port.h's*/
#ifndef __TURBOC__
#undef WRITABLE_STR
void se_writable(char *buf, const char *init, unsigned n);
#define WRITABLE_STR(s) ({ static char writable_[] = s; se_writable(writable_, s, sizeof writable_); writable_; })
#endif

/*se_dos_near(off, n) (port/game/rpport.c): where the port keeps the n bytes at DS:off, for the
  original's writes past the end of a table, which land in the variables after it: in DOS at
  fixed places, but on the host pointers are wider and what follows them has moved. 0 for a
  pointer's bytes: that write is dropped. Used only in lines under #ifndef __TURBOC__*/
#ifndef __TURBOC__
void *se_dos_near(unsigned off, unsigned n);
#endif

/*STACK_JUNK_FILL(a, v): every element of the local array a starts as v, in the replay build and
  the port, where the original reads elements it has not set (DOS: what its stack held; the replay
  build's stack is zero-filled, the port's is the host's). Nothing in the DOS build, so its bytes
  are the same (the gate proves it). Written as a statement after the declarations. Ultima VI's
  u6port.h's*/
#if defined(__TURBOC__) && !defined(REPLAY)
#define STACK_JUNK_FILL(a, v)
#else
#define STACK_JUNK_FILL(a, v) { int stack_junk_i_; \
	for(stack_junk_i_ = 0; stack_junk_i_ < (int)(sizeof(a) / sizeof((a)[0])); stack_junk_i_ ++) \
		(a)[stack_junk_i_] = (v); }
#endif

/*a near pointer kept in an integer (16 bits in DOS): the conversation interpreter keeps string
  pointers on its value stack (talkdr.c's OP_VARSTR), whose elements are longs in DOS; on the host
  they hold the whole pointer. Ultima VI's u6port.h's*/
#ifdef __TURBOC__
typedef int32 NEARLONG;
#define PTR2INT16(p) (int16)p
#else
typedef int64_t NEARLONG;
#define PTR2INT16(p) (intptr_t)(p)
#endif

/*A function the original lets fall off its end while a caller uses the value (tools/se/
  missing_returns.py): Turbo C returns whatever AX holds there, and the host returns garbage.
  AX_RETURN in front of the call whose result AX keeps is `return` on the host and nothing under
  Turbo C (the same bytes, in both DOS builds). AX_KEEP(v, e) is e, and on the host also stores it
  in v, for a function whose AX comes from one of several calls; the host then ends with
  `return v` under #ifndef __TURBOC__. Each use says what AX holds in DOS (docs/REPLAY.md)*/
#ifdef __TURBOC__
#define AX_RETURN
#define AX_KEEP(v, e) (e)
#else
#define AX_RETURN return
#define AX_KEEP(v, e) ((v) = (e))
#endif

/*SE_FIX(f): whether the port's fix f of the original's faults is on (port/sys/fixes.h,
  docs/port/FIXES.md). Used only in lines under #ifndef __TURBOC__, so that neither DOS build sees
  a fix (GAME.EXE's bytes, the gate, and the replay build's size, which every recording depends
  on, are unchanged); off, the port runs the original lines as DOS does. Ultima VI's U6_FIX*/
#ifndef __TURBOC__
#include "../port/sys/fixes.h"
#define SE_FIX(f) ((enhance_on >> (f)) & 1u)
#endif

#endif
