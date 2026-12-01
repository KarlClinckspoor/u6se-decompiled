/* flags: -mm -c -O -G */
/* The conventional heap (see HEAP.C): how much of it is free (GAME.EXE 2E29) */

#include "seport.h"	/* int16, uint16, int32, uint32 (Exhume's portable.h) */

/* an entry of the heap's block table (the table grows down from the top of
   the heap, D_4074 is its lowest entry) */
struct heapent {
	int32 addr;	/* +0 linear address of the block */
	int32 info;	/* +4 length (bits 0-19), 40000000h fixed, 80000000h in use */
};

extern int32 D_4068;	/* linear address of the heap */
extern int32 D_4070;	/* its length */
extern int32 D_4074;	/* linear address of the lowest table entry */

extern struct heapent far * pascal LinearToPtr(int32 linear);

/* the total length of the free blocks */
/*C_0BB1_000F*/int32 HEAP_totalFree(void)
{
	struct heapent far *e;
	int32 a;
	int32 total;

	total = 0;
	for (a = D_4068 + D_4070 - 8; a >= D_4074; a -= 8) {
		e = LinearToPtr(a);
		if (!(e->info & 0x80000000L))
			total += e->info & 0xFFFFFL;
	}
	return total;
}

/* the length of the largest free block */
/*C_0BB1_009E*/int32 HEAP_largestFree(void)
{
	struct heapent far *e;
	int32 a;
	int32 best;

	best = 0;
	for (a = D_4068 + D_4070 - 8; a >= D_4074; a -= 8) {
		e = LinearToPtr(a);
		if (!(e->info & 0x80000000L) && (e->info & 0xFFFFFL) > best)
			best = e->info & 0xFFFFFL;
	}
	return best;
}
