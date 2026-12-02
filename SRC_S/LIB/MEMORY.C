/* flags: -mm -c -O -G */
/* Memory: the two heaps together, the EMS heap (C_0AA0_*, C_0AB2_*, C_0AE3_*)
   and the conventional one (C_0AF9_*, C_0BB1_*) (GAME.EXE 2E3C).
   The flags of each call say which: 4 the EMS heap first (else the
   conventional one), 8 the other one too if the first fails; 10h is passed
   on to the conventional heap. */

#include "seport.h"	/* int16, uint16, int32, uint32 (Exhume's portable.h) */

extern int EMS_init(void);
extern void EMS_reset(void);
extern void EMS_shutdown(void);
extern void far *EMS_alloc(int32 size);
extern void EMS_free(void far *p);
extern int32 EMS_totalFree(void);
extern int32 EMS_largestFree(void);
extern void HEAP_reset(int flags);
extern int HEAP_init(void);
extern void HEAP_shutdown(void);
extern void far *HEAP_alloc(int32 size, int flags);
extern void HEAP_free(void far *p);
extern int32 HEAP_totalFree(void);
extern int32 HEAP_largestFree(void);
#ifndef __TURBOC__
extern int EMS_isVirtual(void far *p);	/* the port's (runtime/wou/ems.c) */
#endif

/* empty the heap(s): everything allocated is freed */
/*C_0BC5_000B*/void MEM_reset(int flags)
{
	if (flags & 4)
		EMS_reset();
	else
		HEAP_reset(flags);
	if (flags & 8) {
		if (flags & 4)
			HEAP_reset(flags);
		else
			EMS_reset();
	}
}

/* set up the heap(s) */
/*C_0BC5_0045*/void MEM_init(int16 flags)
{
	if (flags & 4)
		EMS_init();
	else
		HEAP_init();
	if (flags & 8) {
		if (flags & 4)
			HEAP_init();
		else
			EMS_init();
	}
}

/* give the heap(s) back */
/*C_0BC5_0079*/void MEM_shutdown(int16 flags)
{
	if (flags & 4)
		EMS_shutdown();
	else
		HEAP_shutdown();
	if (flags & 8) {
		if (flags & 4)
			HEAP_shutdown();
		else
			EMS_shutdown();
	}
}

/* allocate size bytes; NULL if there is not enough memory */
/*C_0BC5_00AD*/void far *MEM_alloc(int32 size, int16 flags)
{
	void far *p;

	if (flags & 4)
		p = EMS_alloc(size);
	else
		p = HEAP_alloc(size, flags);
	if (p == 0 && (flags & 8)) {
		if (flags & 4)
			p = HEAP_alloc(size, flags);
		else
			p = EMS_alloc(size);
	}
	return p;
}

/* free what MEM_alloc allocated (an EMS pointer has segment C000h-FFFFh) */
/*C_0BC5_0126*/void MEM_free(void far *p)
{
#ifdef __TURBOC__
	if ((((unsigned)((uint32)p >> 16)) & 0xC000) == 0xC000)
#else
	/* the host: the port's EMS heap gives virtual pointers of its own (runtime/wou/ems.c), which it
	   tells apart; the conventional heap's are the DOS arena's, below C000h */
	if (EMS_isVirtual(p))
#endif
		EMS_free(p);
	else
		HEAP_free(p);
}

/* the total free memory */
/*C_0BC5_0151*/int32 MEM_totalFree(int flags)
{
	int32 n;

	n = 0;
	if (flags & 4)
		n += EMS_totalFree();
	else
		n += HEAP_totalFree();
	if (flags & 8) {
		if (flags & 4)
			n += HEAP_totalFree();
		else
			n += EMS_totalFree();
	}
	return n;
}

/* the largest block that can be allocated */
/*C_0BC5_01A6*/int32 MEM_largestFree(int16 flags)
{
	int32 ems;
	int32 conv;

	ems = conv = 0;
	if ((flags & 4) || (flags & 8))
		ems = EMS_largestFree();
	if (!(flags & 4) || (flags & 8))
		conv = HEAP_largestFree();
	return ems > conv ? ems : conv;
}
