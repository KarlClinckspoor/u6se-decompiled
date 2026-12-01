/* LINPTR.ASM, PTRLIN.ASM, PTRNORM.ASM, MEMMOVE.ASM: Savage Empire's library's far pointer helpers
 * (pascal in DOS), in C over the runtime's DOS arena (dosmem.h), where a far pointer the game
 * builds from a segment is dos_base + seg * 16 + off.
 *
 * LinearToPtr(l): segment l >> 4 (16 bits of it: the shifts take DX's word), offset l & 15.
 * PtrToLinear(p): segment * 16 + offset, carried into the high byte only (24 bits in DX:AX).
 * NormalizePtr(p): the same address with an offset below 16.
 * MemMove(dst, src, n): n bytes, overlapping allowed: the original normalises both pointers and
 * copies downwards when dst lies above src (comparing the segments signed), by words with a
 * last odd byte; for n of 0 or below nothing. The result is memmove's for any n and any two
 * areas, but for normalised segments on either side of 8000h, which the signed compare puts in
 * the wrong order: such areas lie 512 KB apart and cannot overlap, so the order does not matter. */
#include "dosmem.h"

#include <stdint.h>
#include <string.h>

void *LinearToPtr(int32_t linear)
{
	uint32_t l = (uint32_t)linear;
	/* 0000:0000 is DOS's null far pointer: HEAP_alloc's "no room" (LinearToPtr(0)) must compare
	 * equal to 0, as it does in DOS (the arena's own address 0 would not) */
	if (l == 0)
		return 0;
	return dos_mk_fp((uint16_t)(l >> 4), (uint16_t)(l & 15));
}

int32_t PtrToLinear(void *p)
{
	return (int32_t)((((uint32_t)dos_fp_seg(p) << 4) + dos_fp_off(p)) & 0xFFFFFFu);
}

void *NormalizePtr(void *p)
{
	/* the runtime's FP_SEG/FP_OFF already give a pointer into the arena with an offset below 16,
	 * and a foreign pointer's window, which MK_FP of the same pair gives back */
	return dos_mk_fp(dos_fp_seg(p), dos_fp_off(p));
}

void MemMove(void *dst, void *src, int n)
{
	int16_t count = (int16_t)n;
	if (count > 0)
		memmove(dst, src, (uint16_t)count);
}
