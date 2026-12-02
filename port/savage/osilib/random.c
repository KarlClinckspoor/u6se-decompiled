/* RANDOM.ASM (SRC_S/LIB, segment 0D23): random numbers.
 *
 * GAME.EXE's RAND.ASM (runtime/wou/rand.c) instruction for instruction (ADC AX,AX for its RCL
 * AX,1, ADC AX,DX for its ADC AX,[high word]: the same results), but SAVAGE.EXE's seed is one
 * dword, D_2486, starting at 87654321h (GAME.EXE's: 00000001h). Each draw multiplies it by
 * 65539 and uses the new high word.
 */
#include "sosi.h"

/*2486*/ uint32 randomSeed = 0x87654321u;

/* RandomStep (0D23:000A): seed * 3 + (low word << 16), mod 2^32; returns the high word */
static uint16 RandomStep(void)
{
	randomSeed = randomSeed * 3u + (randomSeed << 16);
	return (uint16)(randomSeed >> 16);
}

/* Random (0D23:0027, pascal): from min(a, b) to max(a, b) (unsigned): min + high % (max - min
 * + 1); min when the range is the whole 64K */
int Random(int a, int b)
{
	uint16 ax = RandomStep(), bx = (uint16)b, cx = (uint16)a, dx = 0, t;

	if (bx < cx) {
		t = bx;
		bx = cx;
		cx = t;
	}
	bx = (uint16)(bx - cx + 1);
	if (bx != 0)
		dx = (uint16)(ax % bx);
	return (int16)(uint16)(dx + cx);
}

/* SeedRandom (0D23:004B, pascal): the low word = seed | 1 (the high word kept) */
void SeedRandom(int seed)
{
	randomSeed = (randomSeed & 0xFFFF0000u) | (uint16)((uint16)seed | 1u);
}
