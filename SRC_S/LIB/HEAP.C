/* flags: -mm -c -O -G */
/* The conventional heap (GAME.EXE 2D70): one block of DOS memory, taken
   with farmalloc() at the start, given out in blocks. Addresses are linear
   (longs; LinearToPtr makes a far pointer of one, PtrToLinear the other
   way). The block table is at the top of the heap and grows down: one
   8-byte entry per block, in the order of the blocks (the lowest entry,
   D_4074, is the lowest block); heapSpareEntries entries are kept for it.
   On a machine with 624 KB (BIOS: 270h KB) the heap stops at 98000h and
   what was above it is moved up to 9C000h (and back at the end). */

#include "seport.h"	/* int16, uint16, int32, uint32 (Exhume's portable.h) */
#include <alloc.h>

struct heapent {
	int32 addr;	/* +0 linear address of the block */
	int32 info;	/* +4 length (bits 0-19), 40000000h fixed, 80000000h in use */
};

extern int32 D_4068;  /* linear address of the heap */
extern void far *D_406C;	/* the heap, as farmalloc() gave it */
extern int32 D_4070;  /* its length */
extern int32 D_4074;  /* linear address of the lowest table entry */

extern struct heapent far * pascal LinearToPtr(int32 linear);
extern int32 pascal PtrToLinear(void far *p);
extern void pascal MemMove(void far *dest, void far *src, unsigned n);
#ifndef __TURBOC__
void se_heap_place(int32 size);	/* the port's (port/game/rpport.c) */
#endif

/* farcoreleft(), recorded. The library is compiled without -p, GAME's C with it, so replay.c's
   rp_value is pascal: under Turbo C (the replay build) this module calls it by its pascal link
   name, RP_VALUE, which is a C identifier of its own (portable.h's rp_value declaration is C
   here). The host has one convention: portable.h's RECORDED. */
#if defined(__TURBOC__) && defined(REPLAY)
extern uint32 far pascal RP_VALUE(int id, uint32 v);
#define HEAP_FARCORE() ((int32)RP_VALUE(RV_FARCORE, farcoreleft()))
#else
#define HEAP_FARCORE() ((int32)RECORDED(RV_FARCORE, farcoreleft()))
#endif

/*23DA*/int16 heapReady = 0;  /* 1: the heap is set up */
/*23DC*/int16 heapSpareEntries = 0x80;	/* table entries kept at the top */
/*23DE*/int32 heapMovedBytes = 0;	/* bytes moved from below 9C000h (624 KB machines) */

/* merge the free block of entry a with the next one (entry a + 8) if that is
   free too; the entries below a move up. 1 if merged */
/*C_0AF9_0008*/int HEAP_merge(int32 a)
{
	struct heapent far *e;

	e = LinearToPtr(a);
	if (!(e->info & 0x80000000L) && !(e[1].info & 0x80000000L)
	    && e->addr + (e->info & 0xFFFFFL) == e[1].addr) {
		e[1].addr = e->addr;
		e[1].info += e->info & 0xFFFFFL;
		while (a > D_4074) {
			a -= 8;
			e = LinearToPtr(a);
			e[1].addr = e->addr;
			e[1].info = e->info;
		}
		D_4074 += 8;
		return 1;
	}
	return 0;
}

/* free the block of entry a and merge it with free neighbours; returns its
   entry's address now */
/*C_0AF9_010A*/int32 HEAP_freeEntry(int32 a)
{
	struct heapent far *e;

	e = LinearToPtr(a);
	e->info = e->info & 0x7FFFFFFFL;
	if (a + 8 < D_4068 + D_4070) {
		if (HEAP_merge(a))
			a += 8;
	}
	if (a > D_4074)
		HEAP_merge(a - 8);
	return a;
}

/* empty the heap: with flags 10h, one free block over all of it; otherwise
   free every block that is not fixed */
/*C_0AF9_01AD*/void HEAP_reset(int flags)
{
	int32 a;
	struct heapent far *e;

	if (heapReady) {
		if (flags & 0x10) {
			D_4074 = D_4068 + D_4070 - 8;
			e = LinearToPtr(D_4074);
			e->addr = D_4068;
			e->info = D_4070 - heapSpareEntries * 8;
		} else {
			for (a = D_4068 + D_4070 - 8; a >= D_4074; a -= 8) {
				e = LinearToPtr(a);
				if (!(e->info & 0x40000000L))
					a = HEAP_freeEntry(a);
			}
		}
	}
}

/* set up the heap: all the DOS memory left; returns heapReady (1 if done) */
/*C_0AF9_029D*/int HEAP_init(void)
{
	if (!heapReady) {
		/* the free DOS memory, an input (GAME.EXE's replay build records it: SRC/hookgame.h's
		   RV_FARCORE; in the DOS build the original tokens) */
		D_4070 = HEAP_FARCORE();
#ifndef __TURBOC__
		se_heap_place(D_4070);	/* the port: farmalloc gives it where DOS did (port/game/rpport.c) */
#endif
		D_406C = 0;
		if (heapSpareEntries * 8 < D_4070)
			D_406C = farmalloc(D_4070);
		if (D_406C) {
			heapReady++;
			D_4068 = PtrToLinear(D_406C);
#ifdef __TURBOC__
			if (*(int16 far *)0x00400013L == 0x270) {
#else
			/* the host: the BIOS data area in the DOS arena (the port puts DOS's 640 there) */
			if (*(int16 far *)MK_FP(0x40, 0x13) == 0x270) {
#endif
				heapMovedBytes = 0x9C000L - D_4068 - D_4070;
				D_4070 = 0x98000L - D_4068 - heapMovedBytes;
				if (heapSpareEntries * 8 < D_4070) {
					MemMove(LinearToPtr(D_4068 + D_4070),
						LinearToPtr(0x9C000L - heapMovedBytes), heapMovedBytes);
				} else {
					farfree(D_406C);
					heapReady = 0;
				}
			}
			if (heapReady)
				HEAP_reset(0x10);
		}
	}
	return heapReady;
}

/* give the heap back (moving back what was moved) */
/*C_0AF9_03DE*/void HEAP_shutdown(void)
{
	if (heapMovedBytes)
		MemMove(LinearToPtr(0x9C000L - heapMovedBytes),
			LinearToPtr(D_4068 + D_4070), heapMovedBytes);
	if (heapReady)
		farfree(D_406C);
	heapReady = 0;
}

/* allocate size bytes at the top of the heap (the last free block that is
   large enough); see HEAP_alloc */
/*C_0AF9_0441*/void far *HEAP_allocTop(int32 size, int flags)
{
	int32 a;
	int32 result;
	int32 len;
	int32 b;
	int32 flagbits;
	struct heapent far *e;
	struct heapent far *e2;

	if (size <= 0)
		return 0;
	if ((flags & 3) == 1)
		size += 1;
	else if ((flags & 3) == 2)
		size += 15;
	flagbits = 0x80000000L;
	if (flags & 0x10)
		flagbits |= 0x40000000L;
	result = 0;
	for (a = D_4068 + D_4070 - 8; a >= D_4074; a -= 8) {
		e = LinearToPtr(a);
		len = e->info & 0xFFFFFL;
		if (!(e->info & 0x80000000L) && size <= len) {
			if (size < len) {
				if (D_4068 + D_4070 - heapSpareEntries * 8 >= D_4074) {
					e2 = LinearToPtr(D_4068 + D_4070 - 8);
					if (!(e2->info & 0x80000000L)
					    && e2->addr + (e2->info & 0xFFFFFL) == D_4074
					    && (e2->info & 0xFFFFFL) > 8) {
						e2->info -= 8;
						heapSpareEntries++;
					}
				}
				if (D_4068 + D_4070 - heapSpareEntries * 8 < D_4074) {
					D_4074 -= 8;
					for (b = D_4074; b < a; b += 8) {
						e2 = LinearToPtr(b);
						e2->addr = e2[1].addr;
						e2->info = e2[1].info;
					}
					a -= 8;
					e = LinearToPtr(a);
					e->info -= size;
					e[1].addr += e->info & 0xFFFFFFL;
					e[1].info = size + flagbits;
					result = e[1].addr;
					break;
				}
			} else {
				e->info |= flagbits;
				result = e->addr;
				break;
			}
		}
	}
	if (result) {
		if ((flags & 3) == 1)
			result = (result + 1) & 0xFFFFFFFEL;
		else if ((flags & 3) == 2)
			result = (result + 15) & 0xFFFFFFF0L;
	}
	return LinearToPtr(result);
}

/* allocate size bytes (the first free block that is large enough); flags:
   1 word aligned, 2 paragraph aligned, 10h fixed (HEAP_reset leaves it),
   20h at the top of the heap. NULL if there is no room */
/*C_0AF9_078E*/void far *HEAP_alloc(int32 size, int flags)
{
	int32 a;
	int32 result;
	int32 len;
	int32 b;
	int32 flagbits;
	struct heapent far *e;
	struct heapent far *e2;

	if (flags & 0x20)
		return HEAP_allocTop(size, flags);
	if (size <= 0)
		return 0;
	if ((flags & 3) == 1)
		size += 1;
	else if ((flags & 3) == 2)
		size += 15;
	flagbits = 0x80000000L;
	if (flags & 0x10)
		flagbits |= 0x40000000L;
	result = 0;
	for (a = D_4074; a < D_4068 + D_4070; a += 8) {
		e = LinearToPtr(a);
		len = e->info & 0xFFFFFL;
		if (!(e->info & 0x80000000L) && size <= len) {
			if (size < len) {
				if (D_4068 + D_4070 - heapSpareEntries * 8 >= D_4074) {
					e2 = LinearToPtr(D_4068 + D_4070 - 8);
					if (!(e2->info & 0x80000000L)
					    && e2->addr + (e2->info & 0xFFFFFL) == D_4074
					    && (e2->info & 0xFFFFFL) > 8) {
						e2->info -= 8;
						heapSpareEntries++;
					}
				}
				if (D_4068 + D_4070 - heapSpareEntries * 8 < D_4074) {
					D_4074 -= 8;
					for (b = D_4074; b < a; b += 8) {
						e2 = LinearToPtr(b);
						e2->addr = e2[1].addr;
						e2->info = e2[1].info;
					}
					a -= 8;
					e = LinearToPtr(a);
					e->info = size + flagbits;
					e[1].addr += size;
					e[1].info -= size;
					result = e->addr;
					break;
				}
			} else {
				e->info |= flagbits;
				result = e->addr;
				break;
			}
		}
	}
	if (result) {
		if ((flags & 3) == 1)
			result = (result + 1) & 0xFFFFFFFEL;
		else if ((flags & 3) == 2)
			result = (result + 15) & 0xFFFFFFF0L;
	}
	return LinearToPtr(result);
}

/* free the block holding p */
/*C_0AF9_0ADB*/void HEAP_free(void far *p)
{
	int32 a;
	int32 lin;
	struct heapent far *e;

	lin = PtrToLinear(p);
	for (a = D_4068 + D_4070 - 8; a >= D_4074; a -= 8) {
		e = LinearToPtr(a);
		if (e->addr <= lin && e->addr + (e->info & 0xFFFFFL) > lin) {
			HEAP_freeEntry(a);
			break;
		}
	}
}

#ifndef __TURBOC__
/* the host: this module's data as DOS loads each program (see music.c's music_program_data) */
void heap_program_data(int restore)
{
	static int16 s_ready, s_spare;
	static int32 s_moved;

	if (restore) {
		heapReady = s_ready;
		heapSpareEntries = s_spare;
		heapMovedBytes = s_moved;
	} else {
		s_ready = heapReady;
		s_spare = heapSpareEntries;
		s_moved = heapMovedBytes;
	}
}
#endif
