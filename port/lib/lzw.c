/* LZW.ASM: Savage Empire's library's LZW decoder (Origin's LZW: 9 to 12 bit codes, 256 clear, 257
 * end), in C. LZC.C's LZC_decompress sets it up: lzwFile the file, lzwIn the input buffer of
 * lzwInSize bytes (its first bytes already read), lzwOut where the data goes, lzwDictSeg the segment
 * of the dictionary (3 bytes a code: the previous code, the byte). The code follows the assembly:
 *
 * - The input: each code is read from the byte lzwIn plus the bit offset lzwBitPos (24 bits, shifted
 *   right by the bits, masked to the code's width). lzwIn advances by whole bytes; when its offset
 *   reaches lzwInSize - 3 past the buffer's start (a signed compare of offsets), the bytes left move
 *   to the buffer's start and the rest of the buffer is read from the file (int 21h 3Fh, its result
 *   not checked). lzwNoRefill (never set: LZC.C clears it) would stop there; the assembly then
 *   returns through a stack it has not unwound, so the port logs it and stops the decoding.
 * - The output: a segment:offset pair, as DOS kept it. A string's bytes advance the offset and add
 *   1000h to the segment when it wraps to 0 (a linear run); the first byte after a clear code adds
 *   only 1 to the segment when its offset wraps, as the assembly does (INC WORD PTR _lzwOut+2).
 * - The dictionary is in the DOS arena at lzwDictSeg; a code's string is pushed backwards, as on the
 *   stack (the count lzwStackCount), then written out. */
#include "dosfs.h"
#include "dosmem.h"
#include "plat.h"

#include <stdint.h>

int16_t lzwNoRefill;           /* D_23E2 in SAVAGE.EXE */
static uint16_t lzwStackCount;
static uint16_t lzwCodeBits;
static uint16_t lzwCodeLimit;
int16_t lzwFile;
static uint16_t lzwNextCode;
uint16_t lzwDictSeg;
static uint16_t lzwCode;
static uint8_t lzwFirstByte;
static uint16_t lzwPrevCode;
char *lzwOut;
char *lzwIn;
uint16_t lzwInSize;
static uint16_t lzwInStart;     /* the input buffer's offset */
int16_t lzwBitPos;
static const uint16_t lzwMasks[4] = {0x1FF, 0x3FF, 0x7FF, 0xFFF};

/* lzwIn and lzwOut as DOS's offset and segment words, which LZW.ASM steps in _lzwIn and _lzwOut
 * themselves (unnormalised: the offset grows, the segment moves only on a wrap); the replay dumps
 * write these at DOS's _lzwIn and _lzwOut (port/tools/gen_dgroup.py's DOS_ALIAS) */
uint16_t lzwInDos[2], lzwOutDos[2];
#define in_off lzwInDos[0]
#define in_seg lzwInDos[1]
#define out_off lzwOutDos[0]
#define out_seg lzwOutDos[1]
static int out_host;                     /* lzwOut outside the arena: plain host bytes */
static uint8_t *out_p;
/* buffers outside the arena: LZC.C's near malloc (DGROUP's heap in DOS, the host's in the port),
 * which SAVAGE.EXE's loads use when they give no work area. The input's offsets then count from
 * in_host (in_seg unused); the dictionary is lzwDictHost (LZC.C's host branch sets it, else 0) */
static uint8_t *in_host;
uint8_t *lzwDictHost;

static uint8_t *dict(uint16_t code)
{
	if (lzwDictHost)
		return lzwDictHost + (uint16_t)(code * 3);
	return (uint8_t *)dos_mk_fp(lzwDictSeg, (uint16_t)(code * 3));
}

static uint8_t *inp(uint16_t off)
{
	return in_host ? in_host + off : (uint8_t *)dos_mk_fp(in_seg, off);
}

/* lzwReadCode: the next code, or -1 when lzwNoRefill stops the decoding */
static int read_code(void)
{
	uint16_t bp = lzwInSize;
	int16_t limit = (int16_t)(bp - 3 + lzwInStart);
	uint16_t cx = (uint16_t)lzwBitPos;
	uint8_t *s;
	uint32_t v;
	int k;

	in_off = (uint16_t)(in_off + (cx >> 3));
	cx &= 7;
	lzwBitPos = (int16_t)(cx + lzwCodeBits);
	if ((int16_t)in_off >= limit) {
		uint16_t old = in_off, start = lzwInStart, left;
		uint16_t got;
		in_off = start;
		if (lzwNoRefill) {
			plat_log("LZW: the input ran out with lzwNoRefill set (the DOS routine returns through a "
				"stack it has not unwound): the decoding stops");
			return -1;
		}
		left = (uint16_t)(start - (uint16_t)(old - bp));      /* the bytes after old */
		{
			uint8_t *d = inp(start);
			uint8_t *f = inp(old);
			uint16_t i;
			for (i = 0; i < left; i++)
				d[i] = f[i];
		}
		bp = (uint16_t)(bp - left);
		dosfs_read(lzwFile, inp((uint16_t)(start + left)), bp, &got);
	}
	s = inp(in_off);
	v = (uint32_t)s[0] | (uint32_t)s[1] << 8 | (uint32_t)s[2] << 16;
	for (k = 0; k < (int)cx; k++)
		v >>= 1;
	return (int)((uint16_t)v & lzwMasks[lzwCodeBits - 9]);
}

static void put_out(uint8_t b)
{
	if (out_host)
		*out_p++ = b;
	else
		*(uint8_t *)dos_mk_fp(out_seg, out_off) = b;
}

void LZW_decompress(void)
{
	static uint8_t stack[4096 + 8];
	int code;

	if (dos_linear(lzwIn) < 0) {
		in_host = (uint8_t *)lzwIn;
		in_seg = 0;
		in_off = 0;
	} else {
		in_host = 0;
		in_seg = dos_fp_seg(lzwIn);
		in_off = dos_fp_off(lzwIn);
	}
	lzwInStart = in_off;
	out_host = dos_linear(lzwOut) < 0;
	if (out_host) {
		out_p = (uint8_t *)lzwOut;
	} else {
		out_seg = dos_fp_seg(lzwOut);
		out_off = dos_fp_off(lzwOut);
	}
	lzwCodeBits = 9;
	lzwCodeLimit = 0x200;
	lzwNextCode = 0x102;
	lzwStackCount = 0;
	for (;;) {
		code = read_code();
		if (code < 0 || code == 0x101)
			break;
		if (code == 0x100) {
			lzwCodeBits = 9;
			lzwCodeLimit = 0x200;
			lzwNextCode = 0x102;
			code = read_code();
			if (code < 0)
				break;
			lzwPrevCode = (uint16_t)code;
			lzwFirstByte = (uint8_t)code;
			put_out((uint8_t)code);
			if (out_host)
				;
			else if (++out_off == 0)
				out_seg++;              /* INC WORD PTR _lzwOut+2: one paragraph, as DOS does */
			continue;
		}
		lzwCode = (uint16_t)code;
		{
			uint16_t ax = (uint16_t)code;
			uint8_t *e;
			if ((int16_t)ax >= (int16_t)lzwNextCode) {
				/* the code not yet defined (KwKwK): the previous string and its first byte */
				stack[lzwStackCount++ & 4095] = lzwFirstByte;
				e = dict(ax);
				e[2] = lzwFirstByte;
				e[0] = (uint8_t)lzwPrevCode;
				e[1] = (uint8_t)(lzwPrevCode >> 8);
				ax = lzwPrevCode;
			}
			while ((int16_t)ax > 0xFF) {
				e = dict(ax);
				stack[lzwStackCount++ & 4095] = e[2];
				ax = (uint16_t)(e[0] | e[1] << 8);
			}
			lzwFirstByte = (uint8_t)ax;
			stack[lzwStackCount++ & 4095] = (uint8_t)ax;
		}
		while (lzwStackCount) {
			put_out(stack[--lzwStackCount & 4095]);
			if (!out_host && ++out_off == 0)
				out_seg = (uint16_t)(out_seg + 0x1000);
		}
		{
			uint8_t *e = dict(lzwNextCode);
			e[2] = lzwFirstByte;
			e[0] = (uint8_t)lzwPrevCode;
			e[1] = (uint8_t)(lzwPrevCode >> 8);
		}
		lzwNextCode++;
		lzwPrevCode = lzwCode;
		if ((int16_t)lzwNextCode >= (int16_t)lzwCodeLimit && lzwCodeBits != 12) {
			lzwCodeBits++;
			lzwCodeLimit <<= 1;
		}
	}
	lzwIn = (char *)dos_mk_fp(in_seg, in_off);
	lzwOut = out_host ? (char *)out_p : (char *)dos_mk_fp(out_seg, out_off);
}
