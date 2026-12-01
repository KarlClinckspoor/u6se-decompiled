/* replaces SAVAGE.EXE's SUPERTM.DRV, VGA entry (entry 0, 30053 bytes once unpacked): the
 * rotating, scaling shape renderer the title uses (supertm.h).
 *
 * Written as a close transcription of the original's code: the comments give the
 * original's offsets, the driver's variables live in the image (drv[]) at their DOS
 * offsets, the registers the routines hand each other are kept in R (16-bit, wrapping),
 * and every memory access goes through segment:offset with a 16-bit offset. The many
 * copies of the same loop in the original (one per flip and direction) are written once
 * here with the direction as an argument. The rotating, growing paths (about 4000
 * instructions of irregular register juggling the game never uses) are transcribed
 * instruction by instruction instead, flags included (see that section). Everything is
 * entered from the five STM_xx functions at the end. port/tests/supertm_diff.py compares
 * this C with the original run in an emulator.
 *
 * The driver's variables (CS:xxxx):
 *   0000 busy           052E source row (from the top extent, counting up)
 *   0530 width          0532 height (rows left)       0534/0536 scaled width/height
 *   0538..053E the frame's rectangle on the surface (left, top, right, bottom)
 *   0540..0546 the frame's extents (right, left, top, bottom)
 *   0548/054A the frame's top-left corner (054A also a line pointer when growing)
 *   054C start of the row drawn (growing)  0552/0554 scaled cos/sin  0556/0557 cos/sin
 *   0560 scale          0563 rows per source row      0564 clip flags   0569 run length
 *   0573..057E copy of the surface: segment, lines, left, top, right, bottom; 057F pitch
 *   0582..06C1 a packed run unpacked   06C2 the run routine   06C4 the row routine
 *   06C6..06D6 the plain copying path's x, y, surface copy and clip excess
 *   04A4..04AB DDA state of the rotating paths   04A6/04A7 fractions
 */
#include "supertm.h"
#include "dosmem.h"
#include "plat.h"

#include <setjmp.h>
#include <string.h>

void *EMS_map(void *p);

int stm_divide_error;
void (*stm_on_divide_error)(void);

/* ---- the driver's segment and the registers ---- */

static uint8_t *drv;       /* the image (CS) */

static uint8_t cs8(uint16_t o) { return drv[o]; }
static uint16_t cs16(uint16_t o) { return (uint16_t)(drv[o] | drv[(uint16_t)(o + 1)] << 8); }
static void cs8w(uint16_t o, uint8_t v) { drv[o] = v; }
static void cs16w(uint16_t o, uint16_t v) { drv[o] = (uint8_t)v; drv[(uint16_t)(o + 1)] = (uint8_t)(v >> 8); }

typedef struct { uint16_t seg; int cs; } Seg;   /* cs: the driver's own segment */

static struct {
	uint16_t ax, bx, cx, dx, si, di, bp;
	Seg ds, es;
} R;

static uint16_t A_x, A_y;                       /* [bp+08], [bp+0A] */
static const struct StmSurface *S;              /* the surface of the call (its lines) */
static int vdirty;
static jmp_buf fault;

static uint8_t lo(uint16_t v) { return (uint8_t)v; }
static uint8_t hi(uint16_t v) { return (uint8_t)(v >> 8); }
static void setlo(uint16_t *r, uint8_t v) { *r = (uint16_t)((*r & 0xFF00) | v); }
static void sethi(uint16_t *r, uint8_t v) { *r = (uint16_t)((*r & 0x00FF) | v << 8); }

static Seg cseg(void) { Seg s; s.seg = 0; s.cs = 1; return s; }
static Seg aseg(uint16_t seg) { Seg s; s.seg = seg; s.cs = 0; return s; }

static uint8_t rb(Seg s, uint16_t o)
{
	return s.cs ? drv[o] : dos_base[((uint32_t)s.seg << 4) + o];
}

static uint16_t rw(Seg s, uint16_t o) { return (uint16_t)(rb(s, o) | rb(s, (uint16_t)(o + 1)) << 8); }

static void wb(Seg s, uint16_t o, uint8_t v)
{
	uint32_t l;

	if (s.cs) {
		drv[o] = v;
		return;
	}
	l = ((uint32_t)s.seg << 4) + o;
	dos_base[l] = v;
	if (l - 0xA0000u < 0x10000u)
		vdirty = 1;
}

/* line i of surface s: entries 0..bottom exist; the original reads past them in some
 * clipped cases (whatever follows in the data segment), here 0 unless stm_lines_mirror */
int stm_lines_mirror;

static uint16_t line_of(const struct StmSurface *s, int i)
{
	if (!stm_lines_mirror && (i < 0 || i > s->bottom))
		return 0;
	return s->lines[i];
}

/* SS:a, a word of the surface's lines table (the only data the driver reads from SS
 * besides its arguments): its near offset is STM_LINES_NEAR here */
static uint16_t ssr16(uint16_t a)
{
	return line_of(S, (int)(a >> 1) - (int)(STM_LINES_NEAR >> 1));
}

/* DIV r/m8: AX / d, quotient in AL, remainder in AH; overflow is int 0 */
static void div_fault(void)
{
	stm_divide_error = 1;
	if (stm_on_divide_error)
		stm_on_divide_error();
	longjmp(fault, 1);
}

static uint16_t div8(uint16_t ax, uint8_t d)
{
	if (d == 0 || ax / d > 0xFF)
		div_fault();
	return (uint16_t)((ax % d) << 8 | (ax / d));
}

/* DIV r/m16: DX:AX / d, quotient in AX, remainder in DX */
static void div16(uint16_t *dx, uint16_t *ax, uint16_t d)
{
	uint32_t n = (uint32_t)*dx << 16 | *ax;

	if (d == 0 || n / d > 0xFFFF)
		div_fault();
	*ax = (uint16_t)(n / d);
	*dx = (uint16_t)(n % d);
}

/* MUL r/m16 and the middle word of the product (MOV AL,AH / MOV AH,DL) */
static uint32_t mul16(uint16_t a, uint16_t b) { return (uint32_t)a * b; }
static uint16_t mid16(uint32_t p) { return (uint16_t)(p >> 8); }

/* rep movsb/movsw and stosb/stosw going forward (the word forms write the same bytes) */
static void movs(Seg d, uint16_t di, Seg s, uint16_t si, uint16_t n)
{
	while (n--)
		wb(d, di++, rb(s, si++));
}

static void stos(Seg d, uint16_t di, uint8_t v, uint16_t n)
{
	while (n--)
		wb(d, di++, v);
}

/* the same with the direction flag set */
static void movs_back(Seg d, uint16_t di, Seg s, uint16_t si, uint16_t n)
{
	while (n--)
		wb(d, di--, rb(s, si--));
}

static void stos_back(Seg d, uint16_t di, uint8_t v, uint16_t n)
{
	while (n--)
		wb(d, di--, v);
}

static void unimplemented(void);

/* ---- the frame ---- */

/* 178C (and its copies): skips the run at DS:SI */
static void skip_run(void)
{
	uint16_t ax = rw(R.ds, R.si), n;
	uint8_t al;

	R.si += 6;
	if (!(ax & 1)) {
		R.si += ax >> 1;
		return;
	}
	n = ax >> 1;
	do {
		al = rb(R.ds, R.si);
		R.si += 2;
		if (!(al & 1))
			R.si += (uint16_t)((al >> 1) - 1);
		n -= al >> 1;
	} while (n);
}

/* 1B46 (and its copies): unpacks bx bytes of sub-runs from DS:SI to CS:0582 */
static void unpack(uint16_t bx)
{
	uint16_t di = 0x582, n;
	uint8_t al;

	do {
		al = rb(R.ds, R.si++);
		n = al >> 1;
		if (al & 1) {
			bx -= n;
			al = rb(R.ds, R.si++);
			stos(cseg(), di, al, n);
		} else {
			movs(cseg(), di, R.ds, R.si, n);
			R.si += n;
			bx -= n;
		}
		di += n;
	} while (bx);
}

/* 0708 / 161E: the surface, the frame, the angle: the table index (0000h..003Eh) in R.di;
 * 0 when the frame does not exist */
static int setup(uint16_t angle, uint16_t flip, uint16_t scale)
{
	uint16_t frame, bx, sseg, soff, ax, dx, w0, w2, si, t;
	uint32_t l;
	uint8_t al;

	cs16w(0x573, S->seg);
	cs16w(0x575, STM_LINES_NEAR);
	cs16w(0x577, (uint16_t)S->left);
	cs16w(0x579, (uint16_t)S->top);
	cs16w(0x57B, (uint16_t)S->right);
	cs16w(0x57D, (uint16_t)S->bottom);
	si = (uint16_t)(cs16(0x579) << 1) + cs16(0x575);
	cs16w(0x57F, (uint16_t)(ssr16((uint16_t)(si + 2)) - ssr16(si)));
	sseg = R.ds.seg;
	soff = R.si;
	frame = R.bx;
	bx = (uint16_t)((uint16_t)(frame + 1) << 2);
	if (!(rw(R.ds, (uint16_t)(soff + 4)) > bx))
		return 0;
	l = ((uint32_t)sseg << 4) + soff;
	l += (uint32_t)rw(R.ds, (uint16_t)(soff + bx)) | (uint32_t)rw(R.ds, (uint16_t)(soff + bx + 2)) << 16;
	R.ds = aseg((uint16_t)(l >> 4));
	si = (uint16_t)(l & 15);
	w0 = rw(R.ds, si);
	cs16w(0x540, w0);
	ax = rw(R.ds, (uint16_t)(si + 2));
	cs16w(0x542, ax);
	cs16w(0x530, (uint16_t)(ax + w0 + 1));
	w2 = rw(R.ds, (uint16_t)(si + 4));
	cs16w(0x544, w2);
	cs16w(0x52E, (uint16_t)-w2);
	ax = rw(R.ds, (uint16_t)(si + 6));
	cs16w(0x546, ax);
	cs16w(0x532, (uint16_t)(ax + w2 + 1));
	R.si = (uint16_t)(si + 8);
	R.es = aseg(cs16(0x573));
	/* 07AD: the angle */
	bx = angle;
	if ((int16_t)bx < 0)
		bx += 0x168;
	R.bx = bx;
	setlo(&R.cx, cs8((uint16_t)(bx + 0x10)));
	cs8w(0x556, lo(R.cx));
	sethi(&R.cx, cs8((uint16_t)(bx + 0x6A)));
	cs8w(0x557, hi(R.cx));
	al = (uint8_t)(cs8((uint16_t)(bx + 0x1D2)) + cs8((uint16_t)(bx + 0x33A)));
	al ^= (uint8_t)flip;
	R.di = (uint16_t)(int16_t)(int8_t)al;
	R.ax = scale;
	cs16w(0x560, scale);
	(void)dx;
	(void)t;
	return 1;
}

/* ---- the rectangle (the routines of the table at 04ECh) ---- */

/* 07F8/0805/0812/081F: no rotation, shrinking; ox, oy: the left/right and top/bottom
 * extents used */
static int bb_shrink0(uint16_t ox, uint16_t oy)
{
	uint8_t dh = lo(R.ax);
	uint16_t ax, bx, bp;
	unsigned t;

	sethi(&R.dx, dh);
	ax = (uint16_t)(lo(cs16(ox)) * dh);
	cs8w(0x4A6, (uint8_t)-lo(ax));
	bx = (uint16_t)(A_x - hi(ax));
	cs16w(0x548, bx);
	cs16w(0x538, bx);
	R.bx = bx;
	if ((int16_t)bx > (int16_t)cs16(0x57B))
		return 1;
	ax = (uint16_t)(lo(cs16(oy)) * dh);
	cs8w(0x4A7, (uint8_t)-lo(ax));
	bp = (uint16_t)(A_y - hi(ax));
	R.bp = bp;
	cs16w(0x54A, bp);
	cs16w(0x53A, bp);
	if ((int16_t)bp > (int16_t)cs16(0x57D))
		return 1;
	ax = (uint16_t)(lo(cs16(0x530)) * dh);
	t = lo(ax) + cs8(0x4A6);
	ax = (uint16_t)((uint8_t)(hi(ax) + (t >> 8)) + 1);
	cs16w(0x534, ax);
	ax += bx;
	cs16w(0x53C, ax);
	if ((int16_t)ax < (int16_t)cs16(0x577))
		return 1;
	ax = (uint16_t)(lo(cs16(0x532)) * dh);
	t = lo(ax) + cs8(0x4A7);
	ax = (uint16_t)((uint8_t)(hi(ax) + (t >> 8)) + 1);
	cs16w(0x536, ax);
	ax += bp;
	cs16w(0x53E, ax);
	if ((int16_t)ax < (int16_t)cs16(0x579))
		return 1;
	return 0;
}

/* 08BE/08CB/08D8/08E5: 90 degrees, shrinking (width and height swap) */
static int bb_shrink90(uint16_t ox, uint16_t oy)
{
	uint8_t dh = lo(R.ax);
	uint16_t ax, bx, bp;
	unsigned t;

	sethi(&R.dx, dh);
	ax = (uint16_t)(lo(cs16(ox)) * dh);
	cs8w(0x4A6, (uint8_t)-lo(ax));
	bx = (uint16_t)(A_x - hi(ax));
	cs16w(0x548, bx);
	cs16w(0x538, bx);
	R.bx = bx;
	if ((int16_t)bx > (int16_t)cs16(0x57B))
		return 1;
	ax = (uint16_t)(lo(cs16(oy)) * dh);
	sethi(&R.cx, (uint8_t)-lo(ax));
	cs8w(0x4A7, (uint8_t)-lo(ax));
	bp = (uint16_t)(A_y - hi(ax));
	R.bp = bp;
	cs16w(0x54A, bp);
	cs16w(0x53A, bp);
	if ((int16_t)bp > (int16_t)cs16(0x57D))
		return 1;
	ax = (uint16_t)(lo(cs16(0x530)) * dh);
	t = lo(ax) + cs8(0x4A7);
	ax = (uint16_t)((uint8_t)(hi(ax) + (t >> 8)) + 1);
	cs16w(0x536, ax);
	ax += bp;
	cs16w(0x53E, ax);
	if ((int16_t)ax < (int16_t)cs16(0x579))
		return 1;
	ax = (uint16_t)(lo(cs16(0x532)) * dh);
	t = lo(ax) + cs8(0x4A6);
	ax = (uint16_t)((uint8_t)(hi(ax) + (t >> 8)) + 1);
	cs16w(0x534, ax);
	ax += bx;
	cs16w(0x53C, ax);
	if ((int16_t)ax < (int16_t)cs16(0x577))
		return 1;
	return 0;
}

/* 0DEA/0DF7/0E04/0E11: no rotation, growing (scale 0100h and up; the scale in BX) */
static int bb_grow0(uint16_t ox, uint16_t oy)
{
	uint16_t bx = R.ax, ax;
	uint32_t p;
	uint8_t f;

	R.bx = bx;
	p = mul16(cs16(ox), bx);
	cs8w(0x4A6, (uint8_t)-(uint8_t)p);
	ax = (uint16_t)(A_x - mid16(p));
	cs16w(0x548, ax);
	cs16w(0x538, ax);
	if ((int16_t)ax > (int16_t)cs16(0x57B))
		return 1;
	p = mul16(cs16(oy), bx);
	cs8w(0x4A7, (uint8_t)-(uint8_t)p);
	ax = (uint16_t)(A_y - mid16(p));
	cs16w(0x54A, ax);
	cs16w(0x53A, ax);
	if ((int16_t)ax > (int16_t)cs16(0x57D))
		return 1;
	p = mul16(cs16(0x530), bx);
	f = cs8(0x4A6);
	p = (p & ~0xFFu) | (uint8_t)((uint8_t)p + f);
	if ((uint8_t)p < f)
		p += 0x100;
	ax = mid16(p);
	if ((int16_t)ax <= 0)
		return 1;
	ax = (uint16_t)(ax - 1 + cs16(0x548));
	cs16w(0x53C, ax);
	if ((int16_t)ax < (int16_t)cs16(0x577))
		return 1;
	p = mul16(cs16(0x532), bx);
	f = cs8(0x4A7);
	p = (p & ~0xFFu) | (uint8_t)((uint8_t)p + f);
	if ((uint8_t)p < f)
		p += 0x100;
	ax = mid16(p);
	if ((int16_t)ax <= 0)
		return 1;
	ax = (uint16_t)(ax - 1 + cs16(0x54A));
	cs16w(0x53E, ax);
	if ((int16_t)ax < (int16_t)cs16(0x579))
		return 1;
	return 0;
}

/* 11B5/11C2/11CF/11DC: 90 degrees, growing */
static int bb_grow90(uint16_t ox, uint16_t oy)
{
	uint16_t bx = R.ax, ax;
	uint32_t p;
	uint8_t f;

	R.bx = bx;
	p = mul16((uint16_t)(cs16(ox) + 1), bx);
	cs8w(0x4A6, (uint8_t)p);
	ax = (uint16_t)(A_x - mid16(p));
	cs16w(0x548, ax);
	cs16w(0x538, ax);
	if ((int16_t)ax > (int16_t)cs16(0x57B))
		return 1;
	p = mul16(cs16(oy), bx);
	cs8w(0x4A7, (uint8_t)p);
	ax = (uint16_t)(A_y - mid16(p));
	cs16w(0x54A, ax);
	cs16w(0x53A, ax);
	if ((int16_t)ax > (int16_t)cs16(0x57D))
		return 1;
	p = mul16(cs16(0x532), bx);
	f = cs8(0x4A6);
	p = (p & ~0xFFu) | (uint8_t)((uint8_t)p + f);
	if ((uint8_t)p < f)
		p += 0x100;
	ax = mid16(p);
	if ((int16_t)ax <= 0)
		return 1;
	ax = (uint16_t)(ax - 1 + cs16(0x548));
	cs16w(0x53C, ax);
	if ((int16_t)ax < (int16_t)cs16(0x577))
		return 1;
	p = mul16(cs16(0x530), bx);
	f = cs8(0x4A7);
	p = (p & ~0xFFu) | (uint8_t)((uint8_t)p + f);
	if ((uint8_t)p < f)
		p += 0x100;
	ax = mid16(p);
	if ((int16_t)ax <= 0)
		return 1;
	ax = (uint16_t)(ax - 1 + cs16(0x54A));
	cs16w(0x53E, ax);
	if ((int16_t)ax < (int16_t)cs16(0x579))
		return 1;
	return 0;
}

/* 0986: rotating, shrinking: cos and sin scaled (CL, CH; 0552h/0554h at least 1) and the
 * rotated size; BX, BP = x, y */
static void rot_shrink_prep(void)
{
	uint8_t dl = lo(R.ax), cl, ch;
	uint16_t ax, di;

	ax = (uint16_t)(lo(R.cx) * dl);
	cl = hi(ax);
	cs16w(0x552, cl ? cl : 1);
	ax = (uint16_t)(hi(R.cx) * dl);
	ch = hi(ax);
	cs16w(0x554, ch ? ch : 1);
	R.cx = (uint16_t)(ch << 8 | cl);
	cs16w(0x556, R.cx);
	di = (uint16_t)(lo(cs16(0x532)) * cl);
	ax = (uint16_t)(lo(cs16(0x530)) * ch + di);
	cs16w(0x536, (uint16_t)((uint8_t)(hi(ax) + (lo(ax) != 0)) + 1));
	di = (uint16_t)(lo(cs16(0x532)) * ch);
	ax = (uint16_t)(lo(cs16(0x530)) * cl + di);
	cs16w(0x534, (uint16_t)((uint8_t)(hi(ax) + (lo(ax) != 0)) + 1));
	setlo(&R.dx, dl);
	R.bx = A_x;
	R.bp = A_y;
}

/* 0EB4: rotating, growing: 0552h/0554h = cos, sin * scale (8.8), the rotated size */
static void rot_grow_prep(void)
{
	uint16_t di = R.ax, ax;
	uint32_t p, q;

	ax = mid16(mul16(lo(R.cx), di));
	cs16w(0x552, ax);
	cs8w(0x558, hi(ax));
	cs8w(0x55A, hi(ax));
	ax = mid16(mul16(hi(R.cx), di));
	cs16w(0x554, ax);
	cs8w(0x559, hi(ax));
	cs8w(0x55B, hi(ax));
	p = mul16(cs16(0x532), cs16(0x552));
	q = mul16(cs16(0x530), cs16(0x554));
	p += q;
	if ((uint8_t)p)
		p += 0x100;
	cs16w(0x536, mid16(p));
	p = mul16(cs16(0x532), cs16(0x554));
	q = mul16(cs16(0x530), cs16(0x552));
	p += q;
	if ((uint8_t)p)
		p += 0x100;
	cs16w(0x534, mid16(p));
	R.bx = A_x;
	R.bp = A_y;
}

/* v * cos or sin, the integer part: shrinking (8 bits: CL, CH) or growing (0552h, 0554h;
 * DX keeps the product's high word) */
static uint16_t rmul(int grow, uint16_t v, int sin)
{
	if (grow) {
		uint32_t p = mul16(v, cs16(sin ? 0x554 : 0x552));
		R.dx = (uint16_t)(p >> 16);
		return mid16(p);
	}
	return hi((uint16_t)(lo(v) * (sin ? hi(R.cx) : lo(R.cx))));
}

/* 09F8..0D6C (shrinking) and 0F43..1450 (growing): the rectangle of a rotated frame. k is
 * the variant: angle class 1 (1..89) or 3 (91..179) and the flip group 0..3 */
static int bb_rot(int grow, int cls, int g)
{
	/* signs of: BX += 0544h*sin, BP += 0544h*cos, BX += 0542h*cos, BP += 0542h*sin */
	static const int8_t sg[2][4][4] = {
		{{1, -1, -1, -1}, {1, -1, 1, 1}, {-1, 1, -1, -1}, {-1, 1, 1, 1}},
		{{1, 1, 1, -1}, {1, 1, -1, 1}, {-1, -1, 1, -1}, {-1, -1, -1, 1}}
	};
	const int8_t *s = sg[cls == 3][g];
	uint16_t bx = R.bx, bp = R.bp, ax;
	int k = (cls == 3) * 4 + g;

	bx = (uint16_t)(bx + s[0] * rmul(grow, cs16(0x544), 1));
	bp = (uint16_t)(bp + s[1] * rmul(grow, cs16(0x544), 0));
	bx = (uint16_t)(bx + s[2] * rmul(grow, cs16(0x542), 0));
	bp = (uint16_t)(bp + s[3] * rmul(grow, cs16(0x542), 1));
	R.bx = bx;
	R.bp = bp;
#define LT(o, e) ((int16_t)cs16(o) < (int16_t)cs16(e))
#define GT(o, e) ((int16_t)cs16(o) > (int16_t)cs16(e))
	switch (k) {
	case 0:   /* 09F8, 0F43: top, bottom, left = BX - (h * sin + 1), right */
	case 6:   /* 0CF0, 13B6: top, bottom, right = BX + h * sin + 1, left */
		cs16w(0x53A, bp);
		if (GT(0x53A, 0x57D))
			return 1;
		cs16w(0x53E, (uint16_t)(cs16(0x536) + bp));
		if (LT(0x53E, 0x579))
			return 1;
		if (k == 0) {
			cs16w(0x538, (uint16_t)(bx - (uint16_t)(rmul(grow, cs16(0x532), 1) + 1)));
			if (GT(0x538, 0x57B))
				return 1;
			cs16w(0x53C, (uint16_t)(cs16(0x538) + cs16(0x534)));
			if (LT(0x53C, 0x577))
				return 1;
		} else {
			cs16w(0x53C, (uint16_t)(rmul(grow, cs16(0x532), 1) + 1 + bx));
			if (LT(0x53C, 0x577))
				return 1;
			cs16w(0x538, (uint16_t)(cs16(0x53C) - cs16(0x534)));
			if (GT(0x538, 0x57B))
				return 1;
		}
		break;
	case 1:   /* 0A76, 0FDF: right, left, top = BP - (w * sin + 1), bottom */
	case 4:   /* 0BF2, 127C: right, left, top = BP - (h * cos + 1), bottom */
		cs16w(0x53C, bx);
		if (LT(0x53C, 0x577))
			return 1;
		cs16w(0x538, (uint16_t)(bx - cs16(0x534)));
		if (GT(0x538, 0x57B))
			return 1;
		ax = k == 1 ? rmul(grow, cs16(0x530), 1) : rmul(grow, cs16(0x532), 0);
		cs16w(0x53A, (uint16_t)(bp - (uint16_t)(ax + 1)));
		if (GT(0x53A, 0x57D))
			return 1;
		cs16w(0x53E, (uint16_t)(cs16(0x53A) + cs16(0x536)));
		if (LT(0x53E, 0x579))
			return 1;
		break;
	case 2:   /* 0AF6, 107D: left, right, top = BP - (h * cos + 1), bottom */
	case 7:   /* 0D6C, 1450: left, right, top = BP - (w * sin + 1), bottom */
		cs16w(0x538, bx);
		if (GT(0x538, 0x57B))
			return 1;
		cs16w(0x53C, (uint16_t)(cs16(0x534) + bx));
		if (LT(0x53C, 0x577))
			return 1;
		ax = k == 2 ? rmul(grow, cs16(0x532), 0) : rmul(grow, cs16(0x530), 1);
		cs16w(0x53A, (uint16_t)(bp - (uint16_t)(ax + 1)));
		if (GT(0x53A, 0x57D))
			return 1;
		cs16w(0x53E, (uint16_t)(cs16(0x53A) + cs16(0x536)));
		if (LT(0x53E, 0x579))
			return 1;
		break;
	default:  /* 3: 0B74, 1119: bottom, top, right = BX + h * sin + 1, left;
	             5: 0C72, 131A: the same with w * cos */
		cs16w(0x53E, bp);
		if (LT(0x53E, 0x579))
			return 1;
		cs16w(0x53A, (uint16_t)(bp - cs16(0x536)));
		if (GT(0x53A, 0x57D))
			return 1;
		ax = k == 3 ? rmul(grow, cs16(0x532), 1) : rmul(grow, cs16(0x530), 0);
		cs16w(0x53C, (uint16_t)(ax + 1 + bx));
		if (LT(0x53C, 0x577))
			return 1;
		cs16w(0x538, (uint16_t)(cs16(0x53C) - cs16(0x534)));
		if (GT(0x538, 0x57B))
			return 1;
		break;
	}
#undef LT
#undef GT
	if (grow) {
		cs16w(0x548, bx);
		cs16w(0x54A, bp);
		R.bx = cs16(0x556);
		R.di = cs16(0x542);
	}
	return 0;
}

/* the routine at word t of the table at 04ECh; 1: wholly outside the window */
static int bbox(uint16_t t)
{
	switch (t) {
	case 0x07F8: return bb_shrink0(0x542, 0x544);
	case 0x0805: return bb_shrink0(0x540, 0x544);
	case 0x0812: return bb_shrink0(0x542, 0x546);
	case 0x081F: return bb_shrink0(0x540, 0x546);
	case 0x08BE: return bb_shrink90(0x546, 0x542);
	case 0x08CB: return bb_shrink90(0x544, 0x542);
	case 0x08D8: return bb_shrink90(0x546, 0x540);
	case 0x08E5: return bb_shrink90(0x544, 0x540);
	case 0x0DEA: return bb_grow0(0x542, 0x544);
	case 0x0DF7: return bb_grow0(0x540, 0x544);
	case 0x0E04: return bb_grow0(0x542, 0x546);
	case 0x0E11: return bb_grow0(0x540, 0x546);
	case 0x11B5: return bb_grow90(0x546, 0x542);
	case 0x11C2: return bb_grow90(0x544, 0x542);
	case 0x11CF: return bb_grow90(0x546, 0x540);
	case 0x11DC: return bb_grow90(0x544, 0x540);
	case 0x09F8: rot_shrink_prep(); return bb_rot(0, 1, 0);
	case 0x0A76: rot_shrink_prep(); return bb_rot(0, 1, 1);
	case 0x0AF6: rot_shrink_prep(); return bb_rot(0, 1, 2);
	case 0x0B74: rot_shrink_prep(); return bb_rot(0, 1, 3);
	case 0x0BF2: rot_shrink_prep(); return bb_rot(0, 3, 0);
	case 0x0C72: rot_shrink_prep(); return bb_rot(0, 3, 1);
	case 0x0CF0: rot_shrink_prep(); return bb_rot(0, 3, 2);
	case 0x0D6C: rot_shrink_prep(); return bb_rot(0, 3, 3);
	case 0x0F43: rot_grow_prep(); return bb_rot(1, 1, 0);
	case 0x0FDF: rot_grow_prep(); return bb_rot(1, 1, 1);
	case 0x107D: rot_grow_prep(); return bb_rot(1, 1, 2);
	case 0x1119: rot_grow_prep(); return bb_rot(1, 1, 3);
	case 0x127C: rot_grow_prep(); return bb_rot(1, 3, 0);
	case 0x131A: rot_grow_prep(); return bb_rot(1, 3, 1);
	case 0x13B6: rot_grow_prep(); return bb_rot(1, 3, 2);
	case 0x1450: rot_grow_prep(); return bb_rot(1, 3, 3);
	}
	unimplemented();
	return 1;
}

/* 06D8: 0 when the rectangle is wholly inside the window */
static int outside(void)
{
	return (int16_t)cs16(0x538) < (int16_t)cs16(0x577) || (int16_t)cs16(0x53C) > (int16_t)cs16(0x57B) ||
	       (int16_t)cs16(0x53A) < (int16_t)cs16(0x579) || (int16_t)cs16(0x53E) > (int16_t)cs16(0x57D);
}

/* ---- no rotation, shrinking (1723..1D54) ---- */

/* 1A4F (dir 1), 1ABD (dir -1): a run, all inside the window: every source pixel whose
 * fraction carries is drawn */
static void run_shrink(int dir)
{
	uint16_t count = rw(R.ds, R.si), ax;
	uint8_t dh = hi(R.dx), dl, ah, al, bl, n;
	unsigned t;

	ax = (uint16_t)(rw(R.ds, (uint16_t)(R.si + 2)) + cs16(0x542));
	ax = (uint16_t)(lo(ax) * dh);
	t = lo(ax) + cs8(0x4A6);
	dl = (uint8_t)t;
	ax = (uint8_t)(hi(ax) + (t >> 8));
	ax = dir > 0 ? (uint16_t)(ax + R.bx) : (uint16_t)(R.bx - ax);
	R.di = (uint16_t)(ssr16(R.bp) + ax);
	R.si += 6;
	if (!(count & 1)) {
		for (n = (uint8_t)(count >> 1); n; n--) {
			al = rb(R.ds, R.si++);
			t = dl + dh;
			dl = (uint8_t)t;
			if (t >> 8) {
				wb(R.es, R.di, al);
				R.di = (uint16_t)(R.di + dir);
			}
		}
	} else {
		bl = (uint8_t)(count >> 1);
		do {
			al = rb(R.ds, R.si++);
			n = al >> 1;
			bl = (uint8_t)(bl - n);
			ah = n;
			if (al & 1) {
				al = rb(R.ds, R.si++);
				do {
					t = dl + dh;
					dl = (uint8_t)t;
					if (t >> 8) {
						wb(R.es, R.di, al);
						R.di = (uint16_t)(R.di + dir);
					}
				} while (--ah);
			} else {
				do {
					al = rb(R.ds, R.si++);
					t = dl + dh;
					dl = (uint8_t)t;
					if (t >> 8) {
						wb(R.es, R.di, al);
						R.di = (uint16_t)(R.di + dir);
					}
				} while (--ah);
			}
		} while (bl);
		R.bx = cs16(dir > 0 ? 0x548 : 0x53C);
	}
	setlo(&R.dx, dl);
}

/* the dividend of the clipping divisions: (n:00h) - DL; 1 when it borrows */
static int clipnum(uint8_t n, uint8_t dl, uint16_t *ax)
{
	uint8_t al = (uint8_t)-dl, b = dl != 0;

	*ax = (uint16_t)((uint8_t)(n - b) << 8 | al);
	return n < b;
}

/* 1B36 (dir 1), 1C48 (dir -1): a run, clipped against the window */
static void run_shrink_clip(int dir)
{
	uint16_t ax = rw(R.ds, R.si), bx, savesi, q;
	uint8_t dh = hi(R.dx), dl, al, ah;
	Seg saveds;
	unsigned t;

	cs16w(0x569, ax >> 1);
	if (ax & 1) {
		bx = ax >> 1;
		ax = rw(R.ds, (uint16_t)(R.si + 2));
		R.si += 6;
		unpack(bx);
		if (dir > 0)
			R.bx = cs16(0x548);
		savesi = R.si;
		saveds = R.ds;
		R.ds = cseg();
		R.si = 0x582;
	} else {
		bx = ax >> 1;
		ax = rw(R.ds, (uint16_t)(R.si + 2));
		R.si += 6;
		savesi = (uint16_t)(bx + R.si);
		saveds = R.ds;
	}
	ax = (uint16_t)(ax + cs16(0x542));
	ax = (uint16_t)(lo(ax) * dh);
	t = lo(ax) + cs8(0x4A6);
	dl = (uint8_t)t;
	ax = (uint8_t)(hi(ax) + (t >> 8));
	if (dir > 0) {
		bx = (uint16_t)(ax + cs16(0x548));
		if ((int16_t)bx > (int16_t)cs16(0x57B))
			goto done;
		ax = (uint16_t)(lo(cs16(0x569)) * dh);
		t = lo(ax) + dl;
		ax = (uint16_t)((uint8_t)(hi(ax) + (t >> 8)) + bx);
		if ((int16_t)ax < (int16_t)cs16(0x577))
			goto done;
		if ((int16_t)ax > (int16_t)cs16(0x57B)) {
			ax = (uint16_t)(cs16(0x57B) + 1 - bx);
			if (clipnum(lo(ax), dl, &ax))
				goto done;
			q = div8(ax, dh);
			al = lo(q);
			if (hi(q))
				al++;
			cs8w(0x569, al);
		}
		if ((int16_t)bx < (int16_t)cs16(0x577)) {
			ax = (uint16_t)(bx - cs16(0x577));
			if ((int16_t)ax < 0)
				ax = (uint16_t)-ax;
			if (clipnum(lo(ax), dl, &ax))
				goto done;
			q = div8(ax, dh);
			al = lo(q);
			if (hi(q))
				al++;
			ax = al;
			if (cs16(0x569) <= ax) {
				cs16w(0x569, (uint16_t)(cs16(0x569) - ax));
				goto done;
			}
			cs16w(0x569, (uint16_t)(cs16(0x569) - ax));
			R.si += ax;
			ax = (uint16_t)(al * dh);
			t = dl + lo(ax);
			dl = (uint8_t)t;
			bx = (uint16_t)(bx + (uint8_t)(hi(ax) + (t >> 8)));
		}
	} else {
		bx = (uint16_t)(cs16(0x53C) - ax);
		if ((int16_t)bx < (int16_t)cs16(0x577))
			goto done;
		ax = (uint16_t)(lo(cs16(0x569)) * dh);
		t = lo(ax) + dl;
		ax = (uint16_t)(bx - (uint8_t)(hi(ax) + (t >> 8)));
		if ((int16_t)ax > (int16_t)cs16(0x57B))
			goto done;
		if ((int16_t)ax < (int16_t)cs16(0x577)) {
			ax = (uint16_t)(bx + 1 - cs16(0x577));
			if (clipnum(lo(ax), dl, &ax))
				goto done;
			q = div8(ax, dh);
			al = lo(q);
			if (hi(q))
				al++;
			cs8w(0x569, al);
		}
		if ((int16_t)bx > (int16_t)cs16(0x57B)) {
			ax = (uint16_t)(bx - cs16(0x57B));
			if (clipnum(lo(ax), dl, &ax))
				goto done;
			q = div8(ax, dh);
			al = lo(q);
			if (hi(q))
				al++;
			ax = al;
			if (cs16(0x569) <= ax) {
				cs16w(0x569, (uint16_t)(cs16(0x569) - ax));
				goto done;
			}
			cs16w(0x569, (uint16_t)(cs16(0x569) - ax));
			R.si += ax;
			ax = (uint16_t)(al * dh);
			t = dl + lo(ax);
			dl = (uint8_t)t;
			bx = (uint16_t)(bx - (uint8_t)(hi(ax) + (t >> 8)));
		}
	}
	R.di = (uint16_t)(ssr16(R.bp) + bx);
	ah = lo(cs16(0x569));
	do {
		al = rb(R.ds, R.si++);
		t = dl + dh;
		dl = (uint8_t)t;
		if (t >> 8) {
			wb(R.es, R.di, al);
			R.di = (uint16_t)(R.di + dir);
		}
	} while (--ah);
done:
	R.bx = bx;
	setlo(&R.dx, dl);
	R.si = savesi;
	R.ds = saveds;
}

static void call_run(void);

/* 174A / 1911: the rows, all inside the window; rows go down (dir 1, from 054Ah) or up
 * (dir -1, from 053Eh) */
static void rows_shrink(int dir)
{
	uint16_t ax = cs16(dir > 0 ? 0x54A : 0x53E);
	uint8_t ch = cs8(0x4A7), cl = lo(cs16(0x532)), dh = hi(R.dx);
	unsigned t;

	R.bp = (uint16_t)((uint16_t)(ax << 1) + cs16(0x575));
	for (;;) {
		t = ch + dh;
		ch = (uint8_t)t;
		if (!(t >> 8)) {
			cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
			if (--cl == 0)
				return;
			continue;
		}
		for (;;) {
			if (rw(R.ds, R.si) == 0)
				return;
			if (rw(R.ds, (uint16_t)(R.si + 4)) == cs16(0x52E)) {
				R.cx = (uint16_t)(ch << 8 | cl);
				call_run();
				continue;
			}
			if ((int16_t)rw(R.ds, (uint16_t)(R.si + 4)) > (int16_t)cs16(0x52E))
				break;
			skip_run();
		}
		cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
		R.bp = (uint16_t)(R.bp + 2 * dir);
		if (--cl == 0)
			return;
	}
}

/* 17CC / 1993: the rows, clipped */
static void rows_shrink_clip(int dir)
{
	uint16_t ax = cs16(dir > 0 ? 0x54A : 0x53E);
	uint8_t ch = cs8(0x4A7), cl = lo(cs16(0x532)), dh = hi(R.dx);
	unsigned t;

	if (dir < 0)
		cs16w(0x54A, ax);
	R.bp = (uint16_t)((uint16_t)(ax << 1) + cs16(0x575));
	if (dir > 0 ? (int16_t)ax < (int16_t)cs16(0x579) : (int16_t)ax > (int16_t)cs16(0x57D)) {
		for (;;) {
			cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
			t = ch + dh;
			ch = (uint8_t)t;
			if (t >> 8) {
				R.bp = (uint16_t)(R.bp + 2 * dir);
				ax = (uint16_t)(ax + dir);
				cs16w(0x54A, ax);
				if (dir > 0 ? (int16_t)ax >= (int16_t)cs16(0x579) : (int16_t)ax <= (int16_t)cs16(0x57D))
					break;
			}
			if (--cl == 0)
				return;
		}
	}
	for (;;) {
		t = ch + dh;
		ch = (uint8_t)t;
		if (!(t >> 8)) {
			cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
			if (--cl == 0)
				return;
			continue;
		}
		for (;;) {
			if (rw(R.ds, R.si) == 0)
				return;
			if (rw(R.ds, (uint16_t)(R.si + 4)) == cs16(0x52E)) {
				R.cx = (uint16_t)(ch << 8 | cl);
				call_run();
				continue;
			}
			if ((int16_t)rw(R.ds, (uint16_t)(R.si + 4)) > (int16_t)cs16(0x52E))
				break;
			skip_run();
		}
		cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
		R.bp = (uint16_t)(R.bp + 2 * dir);
		ax = (uint16_t)(cs16(0x54A) + dir);
		cs16w(0x54A, ax);
		if (dir > 0 ? (int16_t)ax > (int16_t)cs16(0x57D) : (int16_t)ax < (int16_t)cs16(0x579))
			return;
		if (--cl == 0)
			return;
	}
}

/* 1723/1884/18B3/18E2: no rotation, shrinking, flip group g */
static void draw_shrink0(int g)
{
	static const uint16_t bb[4] = {0x07F8, 0x0805, 0x0812, 0x081F};

	if (bbox(bb[g]))
		return;
	if (!outside()) {
		cs16w(0x6C2, (g & 1) ? 0x1ABD : 0x1A4F);
		if (g & 1)
			R.bx = cs16(0x53C);
		else if (g & 2)
			R.bx = cs16(0x538);
		rows_shrink((g & 2) ? -1 : 1);
	} else {
		cs16w(0x6C2, (g & 1) ? 0x1C48 : 0x1B36);
		rows_shrink_clip((g & 2) ? -1 : 1);
	}
}

/* ---- no rotation, growing (35F5..3E19) ---- */

/* 3916 (dir 1), 39F3 (dir -1): a run, all inside the window: each source pixel becomes
 * the run of pixels its fraction covers; the run is then copied down line after line,
 * 0563h - 1 times */
static void run_grow(int dir)
{
	uint16_t ax, bx = R.bx, bp = 0, count, cx;
	uint32_t p;
	uint8_t dl, ah, al, dh, n, bl;
	unsigned t;

	p = mul16((uint16_t)(rw(R.ds, (uint16_t)(R.si + 2)) + cs16(0x542)), bx);
	t = (uint8_t)p + cs8(0x4A6);
	dl = (uint8_t)t;
	if (t >> 8)
		p += 0x100;
	ax = mid16(p);
	ax = dir > 0 ? (uint16_t)(ax + cs16(0x548)) : (uint16_t)(cs16(0x548) - ax);
	cs16w(0x54C, ax);
	R.di = (uint16_t)(ssr16(cs16(0x54A)) + ax);
	count = rw(R.ds, R.si);
	R.si += 6;
	if (!(count & 1)) {
		n = (uint8_t)(count >> 1);
		do {
			al = rb(R.ds, R.si++);
			t = dl + lo(bx);
			dl = (uint8_t)t;
			cx = (uint8_t)(hi(bx) + (t >> 8));
			bp = (uint16_t)(bp + cx);
			if (dir > 0)
				stos(R.es, R.di, al, cx);
			else
				stos_back(R.es, R.di, al, cx);
			R.di = (uint16_t)(R.di + dir * cx);
		} while (--n);
	} else {
		bl = (uint8_t)(count >> 1);
		do {
			al = rb(R.ds, R.si++);
			n = al >> 1;
			bl = (uint8_t)(bl - n);
			if (!(al & 1)) {
				ah = n;
				do {
					al = rb(R.ds, R.si++);
					t = dl + cs8(0x560);
					dl = (uint8_t)t;
					t = (t >> 8) + cs8(0x561);
					cx = dir > 0 ? (uint16_t)t : (uint8_t)t;
					bp = (uint16_t)(bp + cx);
					if (dir > 0)
						stos(R.es, R.di, al, cx);
					else
						stos_back(R.es, R.di, al, cx);
					R.di = (uint16_t)(R.di + dir * cx);
				} while (--ah);
			} else {
				p = mul16(n, cs16(0x560));
				t = (uint8_t)p + dl;
				dl = (uint8_t)t;
				if (t >> 8)
					p += 0x100;
				cx = mid16(p);
				al = rb(R.ds, R.si++);
				bp = (uint16_t)(bp + cx);
				if (dir > 0)
					stos(R.es, R.di, al, cx);
				else
					stos_back(R.es, R.di, al, cx);
				R.di = (uint16_t)(R.di + dir * cx);
			}
		} while (bl);
		bx = cs16(0x560);
	}
	R.bx = bx;
	dh = cs8(0x563);
	if (--dh) {
		uint16_t b = cs16(0x54A);
		ax = bp;
		do {
			uint16_t si = cs16(0x54C), di = si;
			si = (uint16_t)(si + ssr16(b));
			b += 2;
			di = (uint16_t)(di + ssr16(b));
			if (dir > 0)
				movs(R.es, di, R.es, si, ax);
			else
				movs_back(R.es, di, R.es, si, ax);
		} while (--dh);
	}
	R.dx = (uint16_t)(dh << 8 | dl);
}

/* 3ACD (dir 1), 3C76 (dir -1): a run, clipped: drawn on its line, then copied to the
 * following lines (by the pitch, down to the window's bottom) */
static void run_grow_clip(int dir)
{
	uint16_t ax = rw(R.ds, R.si), bx = R.bx, savesi, di, dx, cx, bp;
	uint32_t p;
	uint8_t cl, ch = 0, dl, dh, ah, al;
	Seg saveds;
	unsigned t;

	cs16w(0x569, ax >> 1);
	if (ax & 1) {
		uint16_t n = ax >> 1;
		ax = rw(R.ds, (uint16_t)(R.si + 2));
		R.si += 6;
		unpack(n);
		savesi = R.si;
		saveds = R.ds;
		R.ds = cseg();
		bx = cs16(0x560);
		R.si = 0x582;
	} else {
		di = ax >> 1;
		ax = rw(R.ds, (uint16_t)(R.si + 2));
		R.si += 6;
		savesi = (uint16_t)(di + R.si);
		saveds = R.ds;
	}
	R.bx = bx;
	p = mul16((uint16_t)(ax + cs16(0x542)), bx);
	t = (uint8_t)p + cs8(0x4A6);
	cl = (uint8_t)t;
	if (t >> 8)
		p += 0x100;
	ax = mid16(p);
	if (dir > 0) {
		di = (uint16_t)(ax + cs16(0x548));
		if ((int16_t)di > (int16_t)cs16(0x57B))
			goto done;
		p = mul16(cs16(0x569), bx);
		t = (uint8_t)p + cl;
		if (t >> 8)
			p += 0x100;
		ax = (uint16_t)(mid16(p) + di);
		if ((int16_t)ax < (int16_t)cs16(0x577))
			goto done;
		if ((int16_t)ax > (int16_t)cs16(0x57B)) {
			uint32_t n;
			ax = (uint16_t)(cs16(0x57B) + 1 - di);
			/* DX = AH, AX = AL:00h, then SUB AL,CL / SBB AH,0 / SBB DX,0 */
			n = ((uint32_t)hi(ax) << 16 | (uint16_t)(lo(ax) << 8)) - cl;
			dx = (uint16_t)(n >> 16);
			ax = (uint16_t)n;
			div16(&dx, &ax, bx);
			if (dx)
				ch = 1;
			cs16w(0x569, ax);
		}
		ax = (uint16_t)(di - cs16(0x577));
		if ((int16_t)di >= (int16_t)cs16(0x577)) {
			dl = cl;
			t = dl + lo(bx);
			dl = (uint8_t)t;
			cx = (uint8_t)(hi(bx) + (t >> 8));
		} else {
			uint32_t n;
			if ((int16_t)ax < 0)
				ax = (uint16_t)-ax;
			n = ((uint32_t)hi(ax) << 16 | (uint16_t)(lo(ax) << 8));
			if (n < cl)
				goto done;
			n -= cl;
			dx = (uint16_t)(n >> 16);
			ax = (uint16_t)n;
			div16(&dx, &ax, bx);
			if (cs16(0x569) < ax) {
				cs16w(0x569, (uint16_t)(cs16(0x569) - ax));
				goto done;
			}
			cs16w(0x569, (uint16_t)(cs16(0x569) - ax));
			R.si += ax;
			p = mul16(ax, bx);
			t = (uint8_t)p + cl;
			cl = (uint8_t)t;
			if (t >> 8)
				p += 0x100;
			ax = (uint16_t)(mid16(p) + di);
			di = cs16(0x577);
			ax = (uint16_t)(ax - di);
			dl = cl;
			t = dl + lo(bx);
			dl = (uint8_t)t;
			cx = (uint8_t)(lo(ax) + hi(bx) + (t >> 8));
		}
	} else {
		di = (uint16_t)(cs16(0x548) - ax);
		if ((int16_t)di < (int16_t)cs16(0x577))
			goto done;
		p = mul16(cs16(0x569), bx);
		t = (uint8_t)p + cl;
		if (t >> 8)
			p += 0x100;
		ax = (uint16_t)(di - mid16(p));
		if ((int16_t)ax > (int16_t)cs16(0x57B))
			goto done;
		if ((int16_t)ax < (int16_t)cs16(0x577)) {
			uint32_t n;
			ax = (uint16_t)(di + 1 - cs16(0x577));
			n = ((uint32_t)hi(ax) << 16 | (uint16_t)(lo(ax) << 8)) - cl;
			dx = (uint16_t)(n >> 16);
			ax = (uint16_t)n;
			div16(&dx, &ax, bx);
			if (dx)
				ch = 1;
			cs16w(0x569, ax);
		}
		ax = (uint16_t)(di - cs16(0x57B));
		if ((int16_t)di <= (int16_t)cs16(0x57B)) {
			dl = cl;
			t = dl + lo(bx);
			dl = (uint8_t)t;
			cx = (uint8_t)(hi(bx) + (t >> 8));
		} else {
			uint32_t n = ((uint32_t)hi(ax) << 16 | (uint16_t)(lo(ax) << 8)) - cl;
			dx = (uint16_t)(n >> 16);
			ax = (uint16_t)n;
			div16(&dx, &ax, bx);
			if ((int16_t)cs16(0x569) <= (int16_t)ax) {
				cs16w(0x569, (uint16_t)(cs16(0x569) - ax));
				goto done;
			}
			cs16w(0x569, (uint16_t)(cs16(0x569) - ax));
			R.si += ax;
			p = mul16(ax, bx);
			t = (uint8_t)p + cl;
			cl = (uint8_t)t;
			if (t >> 8)
				p += 0x100;
			ax = (uint16_t)(di - mid16(p));
			di = cs16(0x57B);
			ax = (uint16_t)(di - ax);
			dl = cl;
			t = dl + lo(bx);
			dl = (uint8_t)t;
			cx = (uint8_t)(lo(ax) + hi(bx) + (t >> 8));
		}
	}
	dh = ch;
	/* 3BF2 / 3D9C */
	ax = di;
	di = (uint16_t)(ssr16((uint16_t)((uint16_t)(cs16(0x54A) << 1) + cs16(0x575))) + ax);
	cs16w(0x54C, di);
	bp = 0;
	ah = lo(cs16(0x569));
	for (; ah; ah--) {
		al = rb(R.ds, R.si++);
		bp = (uint16_t)(bp + cx);
		if (dir > 0)
			stos(R.es, di, al, cx);
		else
			stos_back(R.es, di, al, cx);
		di = (uint16_t)(di + dir * cx);
		t = dl + lo(bx);
		dl = (uint8_t)t;
		cx = (uint8_t)(hi(bx) + (t >> 8));
	}
	if (dh) {
		if (dir > 0) {
			ax = (uint16_t)(ax + bp - cs16(0x57B) - 1);
			if ((int16_t)ax < 0)
				ax = (uint16_t)-ax;
		} else {
			ax = (uint16_t)(ax - bp + 1 - cs16(0x577));
		}
		cx = ax;
		bp = (uint16_t)(bp + cx);
		al = rb(R.ds, R.si++);
		if (dir > 0)
			stos(R.es, di, al, cx);
		else
			stos_back(R.es, di, al, cx);
		di = (uint16_t)(di + dir * cx);
	}
	dh = cs8(0x563);
	if (--dh) {
		ax = cs16(0x54A);
		do {
			uint16_t si;
			ax++;
			if ((int16_t)ax > (int16_t)cs16(0x57D))
				break;
			si = cs16(0x54C);
			di = (uint16_t)(si + cs16(0x57F));
			cs16w(0x54C, di);
			if (dir > 0)
				movs(R.es, di, R.es, si, bp);
			else
				movs_back(R.es, di, R.es, si, bp);
		} while (--dh);
	}
done:
	R.si = savesi;
	R.ds = saveds;
}

/* 364E / 37D8: the rows, all inside the window: 0563h lines per source row; down from
 * 054Ah (dir 1) or up from 053Eh (dir -1). 054Ah becomes a line pointer. */
static void rows_grow(int dir)
{
	uint16_t bx = R.bx, ax;
	unsigned t;

	if (dir > 0)
		cs16w(0x54A, (uint16_t)((uint16_t)(cs16(0x54A) << 1) + cs16(0x575)));
	else
		cs16w(0x54A, (uint16_t)((uint16_t)((uint16_t)(cs16(0x53E) + 1) << 1) + cs16(0x575)));
	for (;;) {
		t = cs8(0x4A7) + lo(bx);
		cs8w(0x4A7, (uint8_t)t);
		ax = (uint8_t)(hi(bx) + (t >> 8));
		cs8w(0x563, (uint8_t)ax);
		if (dir < 0)
			cs16w(0x54A, (uint16_t)(cs16(0x54A) - (uint16_t)(ax << 1)));
		for (;;) {
			if (rw(R.ds, R.si) == 0)
				return;
			if (rw(R.ds, (uint16_t)(R.si + 4)) == cs16(0x52E)) {
				R.bx = bx;
				call_run();
				bx = R.bx;
				continue;
			}
			if ((int16_t)rw(R.ds, (uint16_t)(R.si + 4)) > (int16_t)cs16(0x52E))
				break;
			skip_run();
		}
		cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
		cs16w(0x532, (uint16_t)(cs16(0x532) - 1));
		if (cs16(0x532) == 0)
			return;
		if (dir > 0)
			cs16w(0x54A, (uint16_t)(cs16(0x54A) + (uint16_t)(cs8(0x563) << 1)));
	}
}

/* 36CF / 3852: the rows, clipped (054Ah stays a line number) */
static void rows_grow_clip(int dir)
{
	uint16_t bx = R.bx, ax, cx, dx;
	unsigned t;

	if (dir > 0) {
		ax = cs16(0x54A);
		if ((int16_t)ax < (int16_t)cs16(0x579)) {
			dx = cs16(0x579);
			for (;;) {
				t = cs8(0x4A7) + lo(bx);
				cs8w(0x4A7, (uint8_t)t);
				cx = (uint8_t)(hi(bx) + (t >> 8));
				ax = (uint16_t)(ax + cx);
				if ((int16_t)ax > (int16_t)dx)
					break;
				cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
				cs16w(0x532, (uint16_t)(cs16(0x532) - 1));
				if (cs16(0x532) == 0)
					return;
			}
			cs16w(0x54A, dx);
			ax = (uint16_t)(ax - dx);
			goto have;
		}
	} else {
		ax = (uint16_t)(cs16(0x53E) + 1);
		cs16w(0x54A, ax);
		if ((int16_t)ax > (int16_t)cs16(0x57D)) {
			dx = cs16(0x57D);
			for (;;) {
				t = cs8(0x4A7) + lo(bx);
				cs8w(0x4A7, (uint8_t)t);
				cx = (uint8_t)(hi(bx) + (t >> 8));
				ax = (uint16_t)(ax - cx);
				if ((int16_t)ax <= (int16_t)dx)
					break;
				cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
				cs16w(0x532, (uint16_t)(cs16(0x532) - 1));
				if (cs16(0x532) == 0)
					return;
			}
			cs16w(0x54A, ax);
			goto have;
		}
	}
	for (;;) {
		t = cs8(0x4A7) + lo(bx);
		cs8w(0x4A7, (uint8_t)t);
		ax = (uint8_t)(hi(bx) + (t >> 8));
		if (dir < 0) {
			int16_t d;
			cs16w(0x54A, (uint16_t)(cs16(0x54A) - ax));
			d = (int16_t)(cs16(0x579) - cs16(0x54A));
			if ((int16_t)cs16(0x579) > (int16_t)cs16(0x54A)) {
				ax = (uint16_t)(ax - (uint16_t)d);
				cs16w(0x54A, cs16(0x579));
			}
		}
have:
		cs8w(0x563, lo(ax));
		for (;;) {
			if (rw(R.ds, R.si) == 0)
				return;
			if (rw(R.ds, (uint16_t)(R.si + 4)) == cs16(0x52E)) {
				R.bx = bx;
				call_run();
				bx = R.bx;
				continue;
			}
			if ((int16_t)rw(R.ds, (uint16_t)(R.si + 4)) > (int16_t)cs16(0x52E))
				break;
			skip_run();
		}
		cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
		cs16w(0x532, (uint16_t)(cs16(0x532) - 1));
		if (cs16(0x532) == 0)
			return;
		if (dir > 0) {
			ax = (uint16_t)(cs8(0x563) + cs16(0x54A));
			cs16w(0x54A, ax);
			if ((int16_t)ax > (int16_t)cs16(0x57D))
				return;
		} else {
			if ((int16_t)cs16(0x54A) <= (int16_t)cs16(0x579))
				return;
		}
	}
}

/* 3627/35F5/377F/37A9: no rotation, growing, flip group g */
static void draw_grow0(int g)
{
	static const uint16_t bb[4] = {0x0DEA, 0x0DF7, 0x0E04, 0x0E11};

	if (bbox(bb[g]))
		return;
	if (g & 1)
		cs16w(0x548, cs16(0x53C));
	if (!outside()) {
		cs16w(0x6C2, (g & 1) ? 0x39F3 : 0x3916);
		rows_grow((g & 2) ? -1 : 1);
	} else {
		cs16w(0x6C2, (g & 1) ? 0x3C76 : 0x3ACD);
		rows_grow_clip((g & 2) ? -1 : 1);
	}
}

/* ---- scale 0100h, angle 0, no flip: the plain copy (71BE) ---- */

static void draw_plain(void *shape, uint16_t frame)
{
	uint16_t si, ax, cx, dx, di, bx, row, x, y;
	uint32_t l;
	Seg ds, es, c = cseg();
	uint8_t al;
	long lin = dos_linear(shape);

	cs16w(0x6CA, S->seg);
	cs16w(0x6CC, STM_LINES_NEAR);
	cs16w(0x6CE, (uint16_t)S->left);
	cs16w(0x6D0, (uint16_t)S->top);
	cs16w(0x6D2, (uint16_t)S->right);
	cs16w(0x6D4, (uint16_t)S->bottom);
	cs16w(0x6C6, A_x);
	cs16w(0x6C8, A_y);
	x = A_x;
	y = A_y;
	es = aseg(cs16(0x6CA));
	ds = aseg((uint16_t)(lin >> 4));
	si = (uint16_t)(lin & 15);
	bx = (uint16_t)((uint16_t)(frame << 2) + 4);
	l = ((uint32_t)ds.seg << 4) + si;
	l += (uint32_t)rw(ds, (uint16_t)(si + bx)) | (uint32_t)rw(ds, (uint16_t)(si + bx + 2)) << 16;
	ds = aseg((uint16_t)(l >> 4));
	si = (uint16_t)(l & 15);
	if ((int16_t)(uint16_t)(rw(ds, si) + x) > (int16_t)cs16(0x6D2) ||
	    (int16_t)(uint16_t)(x - rw(ds, (uint16_t)(si + 2))) < (int16_t)cs16(0x6CE) ||
	    (int16_t)(uint16_t)(y - rw(ds, (uint16_t)(si + 4))) < (int16_t)cs16(0x6D0) ||
	    (int16_t)(uint16_t)(rw(ds, (uint16_t)(si + 6)) + y) > (int16_t)cs16(0x6D4))
		goto clipped;
	/* 7261: all inside */
	si += 8;
	for (;;) {
		ax = rw(ds, si);
		si += 2;
		if (ax == 0)
			return;
		cx = ax;
		di = (uint16_t)(rw(ds, si) + x);
		row = (uint16_t)(rw(ds, (uint16_t)(si + 2)) + y);
		si += 4;
		di = (uint16_t)(di + ssr16((uint16_t)((uint16_t)(row << 1) + cs16(0x6CC))));
		if (!(cx & 1)) {
			cx >>= 1;
			movs(es, di, ds, si, cx);
			si += cx;
			continue;
		}
		bx = cx >> 1;
		do {
			al = rb(ds, si++);
			cx = al >> 1;
			bx -= cx;
			if (al & 1) {
				al = rb(ds, si++);
				stos(es, di, al, cx);
			} else {
				movs(es, di, ds, si, cx);
				si += cx;
			}
			di += cx;
		} while (bx);
	}
clipped:
	/* 72CE */
	si += 8;
	for (;;) {
		int packed;

		ax = rw(ds, si);
		si += 2;
		packed = ax & 1;
		cx = ax >> 1;
		if (cx == 0)
			return;
		dx = (uint16_t)(rw(ds, si) + x);
		ax = (uint16_t)(rw(ds, (uint16_t)(si + 2)) + y);
		si += 4;
		if ((int16_t)ax < (int16_t)cs16(0x6D0) || (int16_t)ax > (int16_t)cs16(0x6D4) ||
		    (int16_t)dx > (int16_t)cs16(0x6D2) ||
		    (int16_t)(uint16_t)(dx + cx - 1) < (int16_t)cs16(0x6CE)) {
			if (!packed) {
				si += cx;   /* 734E */
			} else {
				do {   /* 73D2 */
					al = rb(ds, si);
					si += 2;
					if (!(al & 1))
						si += (uint16_t)((al >> 1) - 1);
					cx -= al >> 1;
				} while (cx);
			}
			continue;
		}
		row = ax;
		di = (uint16_t)(ssr16((uint16_t)((uint16_t)(row << 1) + cs16(0x6CC))) + dx);
		if (!packed) {
			/* 731A: a plain run */
			ax = (uint16_t)(cs16(0x6CE) - dx);
			if ((int16_t)cs16(0x6CE) > (int16_t)dx) {
				cx -= ax;
				si += ax;
				di += ax;
				dx += ax;
			}
			dx = (uint16_t)(dx + cx - 1);
			if ((int16_t)dx > (int16_t)cs16(0x6D2)) {
				dx = (uint16_t)(dx - cs16(0x6D2));
				cx -= dx;
				movs(es, di, ds, si, cx);
				si += cx;
				si += dx;
			} else {
				movs(es, di, ds, si, cx);
				si += cx;
			}
			continue;
		}
		/* 7392: a packed run */
		ax = (uint16_t)(dx + cx - 1);
		{
			int right_out = (int16_t)(uint16_t)(ax - cs16(0x6D2)) > 0;
			int left_out = (int16_t)dx < (int16_t)cs16(0x6CE);
			ax = (uint16_t)(ax - cs16(0x6D2));
			dx = (uint16_t)(dx - cs16(0x6CE));
			if (!left_out && !right_out) {
				bx = cx;
				do {
					al = rb(ds, si++);
					cx = al >> 1;
					bx -= cx;
					if (al & 1) {
						al = rb(ds, si++);
						stos(es, di, al, cx);
					} else {
						movs(es, di, ds, si, cx);
						si += cx;
					}
					di += cx;
				} while (bx);
				continue;
			}
		}
		/* 73E5: unpacked first, then copied */
		cs16w(0x6D6, ax);
		{
			uint16_t save_cx = cx, save_di = di, d = 0x582, s;
			bx = cx;
			do {
				al = rb(ds, si++);
				cx = al >> 1;
				bx -= cx;
				if (al & 1) {
					al = rb(ds, si++);
					stos(c, d, al, cx);
				} else {
					movs(c, d, ds, si, cx);
					si += cx;
				}
				d += cx;
			} while (bx);
			cx = save_cx;
			di = save_di;
			s = 0x582;
			if ((int16_t)dx < 0) {
				cx += dx;
				s -= dx;
				di -= dx;
			}
			if ((int16_t)cs16(0x6D6) > 0)
				cx -= cs16(0x6D6);
			movs(es, di, c, s, cx);
		}
	}
}

/* ---- 90 degrees, shrinking (2DBD..3402): source rows become columns ---- */

/* 2F87 (dir 1: the run goes down), 3125 (dir -1: up): a run, inside; BX the column,
 * BP the pitch */
static void run_shrink90(int dir)
{
	uint16_t count = rw(R.ds, R.si), ax;
	uint8_t dh = hi(R.dx), dl, ah, al, bl, n;
	unsigned t;

	ax = (uint16_t)(rw(R.ds, (uint16_t)(R.si + 2)) + cs16(0x542));
	ax = (uint16_t)(lo(ax) * dh);
	t = lo(ax) + cs8(0x4A7);
	dl = (uint8_t)t;
	ax = (uint16_t)((uint8_t)(hi(ax) + (t >> 8)) << 1);
	ax = dir > 0 ? (uint16_t)(ax + cs16(0x54A)) : (uint16_t)(cs16(0x54A) - ax);
	R.di = (uint16_t)(ssr16(ax) + R.bx);
	R.si += 6;
#define PUT() do { wb(R.es, R.di, al); R.di = (uint16_t)(R.di + dir * R.bp); } while (0)
	if (!(count & 1)) {
		for (n = (uint8_t)(count >> 1); n; n--) {
			al = rb(R.ds, R.si++);
			t = dl + dh;
			dl = (uint8_t)t;
			if (t >> 8)
				PUT();
		}
	} else {
		bl = (uint8_t)(count >> 1);
		do {
			al = rb(R.ds, R.si++);
			n = al >> 1;
			bl = (uint8_t)(bl - n);
			ah = n;
			if (al & 1) {
				al = rb(R.ds, R.si++);
				do {
					t = dl + dh;
					dl = (uint8_t)t;
					if (t >> 8)
						PUT();
				} while (--ah);
			} else {
				do {
					al = rb(R.ds, R.si++);
					t = dl + dh;
					dl = (uint8_t)t;
					if (t >> 8)
						PUT();
				} while (--ah);
			}
		} while (bl);
	}
#undef PUT
	setlo(&R.dx, dl);
}

/* 3005 (dir 1), 31A5 (dir -1): a run, clipped; BP the column */
static void run_shrink90_clip(int dir)
{
	uint16_t ax = rw(R.ds, R.si), bx, savesi, q, pitch;
	uint8_t dh = hi(R.dx), dl, al, ah;
	Seg saveds;
	unsigned t;

	cs16w(0x569, ax >> 1);
	bx = ax >> 1;
	ax = rw(R.ds, (uint16_t)(R.si + 2));
	R.si += 6;
	if (rw(R.ds, (uint16_t)(R.si - 6)) & 1) {
		unpack(bx);
		savesi = R.si;
		saveds = R.ds;
		R.ds = cseg();
		R.si = 0x582;
	} else {
		savesi = (uint16_t)(bx + R.si);
		saveds = R.ds;
	}
	ax = (uint16_t)(ax + cs16(0x542));
	ax = (uint16_t)(lo(ax) * dh);
	t = lo(ax) + cs8(0x4A7);
	dl = (uint8_t)t;
	ax = (uint8_t)(hi(ax) + (t >> 8));
	if (dir > 0) {
		bx = (uint16_t)(ax + cs16(0x54A));
		if ((int16_t)bx > (int16_t)cs16(0x57D))
			goto done;
		ax = (uint16_t)(lo(cs16(0x569)) * dh);
		t = lo(ax) + dl;
		ax = (uint16_t)((uint8_t)(hi(ax) + (t >> 8)) + bx);
		if ((int16_t)ax < (int16_t)cs16(0x579))
			goto done;
		if ((int16_t)ax > (int16_t)cs16(0x57D)) {
			ax = (uint16_t)(cs16(0x57D) - bx);
			if (clipnum((uint8_t)(lo(ax) + 1), dl, &ax))
				goto done;
			q = div8(ax, dh);
			al = lo(q);
			if (hi(q))
				al++;
			cs8w(0x569, al);
		}
		if ((int16_t)bx < (int16_t)cs16(0x579)) {
			ax = (uint16_t)(bx - cs16(0x579));
			if ((int16_t)ax < 0)
				ax = (uint16_t)-ax;
			if (clipnum(lo(ax), dl, &ax))
				goto done;
			q = div8(ax, dh);
			al = lo(q);
			if (hi(q))
				al++;
			ax = al;
			if ((int16_t)cs16(0x569) <= (int16_t)ax) {
				cs16w(0x569, (uint16_t)(cs16(0x569) - ax));
				goto done;
			}
			cs16w(0x569, (uint16_t)(cs16(0x569) - ax));
			R.si += ax;
			ax = (uint16_t)(al * dh);
			t = dl + lo(ax);
			dl = (uint8_t)t;
			bx = (uint16_t)(bx + (uint8_t)(hi(ax) + (t >> 8)));
		}
	} else {
		bx = (uint16_t)(cs16(0x54A) - ax);
		if ((int16_t)bx < (int16_t)cs16(0x579))
			goto done;
		ax = (uint16_t)(lo(cs16(0x569)) * dh);
		t = lo(ax) + dl;
		ax = (uint16_t)(bx - (uint8_t)(hi(ax) + (t >> 8)));
		if ((int16_t)ax > (int16_t)cs16(0x57D))
			goto done;
		if ((int16_t)ax < (int16_t)cs16(0x579)) {
			ax = (uint16_t)(bx - cs16(0x579));
			if (clipnum((uint8_t)(lo(ax) + 1), dl, &ax))
				goto done;
			q = div8(ax, dh);
			al = lo(q);
			if (hi(q))
				al++;
			cs8w(0x569, al);
		}
		if ((int16_t)bx > (int16_t)cs16(0x57D)) {
			ax = (uint16_t)(bx - cs16(0x57D));
			if (clipnum(lo(ax), dl, &ax))
				goto done;
			q = div8(ax, dh);
			al = lo(q);
			if (hi(q))
				al++;
			ax = al;
			if ((int16_t)cs16(0x569) <= (int16_t)ax) {
				cs16w(0x569, (uint16_t)(cs16(0x569) - ax));
				goto done;
			}
			cs16w(0x569, (uint16_t)(cs16(0x569) - ax));
			R.si += ax;
			ax = (uint16_t)(al * dh);
			t = dl + lo(ax);
			dl = (uint8_t)t;
			bx = (uint16_t)(bx - (uint8_t)(hi(ax) + (t >> 8)));
		}
	}
	R.di = (uint16_t)(ssr16((uint16_t)((uint16_t)(bx << 1) + cs16(0x575))) + R.bp);
	pitch = cs16(0x57F);
	ah = lo(cs16(0x569));
	do {
		al = rb(R.ds, R.si++);
		t = dl + dh;
		dl = (uint8_t)t;
		if (t >> 8) {
			wb(R.es, R.di, al);
			R.di = (uint16_t)(R.di + dir * pitch);
		}
	} while (--ah);
done:
	setlo(&R.dx, dl);
	R.si = savesi;
	R.ds = saveds;
}

/* scans the runs of source row 052Eh: draws them; 0 at the end of the frame, 1 at a run of
 * a later row */
static int scan_row(void)
{
	for (;;) {
		if (rw(R.ds, R.si) == 0)
			return 0;
		if (rw(R.ds, (uint16_t)(R.si + 4)) == cs16(0x52E)) {
			call_run();
			continue;
		}
		if ((int16_t)rw(R.ds, (uint16_t)(R.si + 4)) > (int16_t)cs16(0x52E))
			return 1;
		skip_run();
	}
}

/* 2E83 (xdir -1), 2F05 (xdir 1): the columns, all inside */
static void rows_shrink90(int xdir)
{
	uint8_t ch = cs8(0x4A6), cl = lo(cs16(0x532)), dh = hi(R.dx);
	unsigned t;

	R.bp = (uint16_t)((uint16_t)(R.bp << 1) + cs16(0x575));
	cs16w(0x54A, R.bp);
	R.bp = cs16(0x57F);
	for (;;) {
		t = ch + dh;
		ch = (uint8_t)t;
		if (!(t >> 8)) {
			cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
			if (--cl == 0)
				return;
			continue;
		}
		if (!scan_row())
			return;
		cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
		R.bx = (uint16_t)(R.bx + xdir);
		if (--cl == 0)
			return;
	}
}

/* 32C5 (xdir -1), 3364 (xdir 1): the columns, clipped (BP the column) */
static void rows_shrink90_clip(int xdir)
{
	uint8_t ch = cs8(0x4A6), cl = lo(cs16(0x532)), dh = hi(R.dx);
	uint16_t bp;
	unsigned t;

	cs16w(0x54A, R.bp);
	bp = R.bx;
	if (xdir < 0 ? (int16_t)bp > (int16_t)cs16(0x57B) : (int16_t)bp < (int16_t)cs16(0x577)) {
		for (;;) {
			cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
			t = ch + dh;
			ch = (uint8_t)t;
			if (t >> 8) {
				bp = (uint16_t)(bp + xdir);
				if (xdir < 0 ? (int16_t)bp <= (int16_t)cs16(0x57B) : (int16_t)bp >= (int16_t)cs16(0x577))
					break;
			}
			if (--cl == 0)
				return;
		}
	}
	for (;;) {
		t = ch + dh;
		ch = (uint8_t)t;
		if (!(t >> 8)) {
			cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
			if (--cl == 0)
				return;
			continue;
		}
		R.bp = bp;
		if (!scan_row())
			return;
		bp = (uint16_t)(bp + xdir);
		if (xdir < 0 ? (int16_t)bp < (int16_t)cs16(0x577) : (int16_t)bp > (int16_t)cs16(0x57B))
			return;
		cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
		if (--cl == 0)
			return;
	}
}

/* 2DBD/2DEC/2E20/2E4F */
static void draw_shrink90(int g)
{
	static const uint16_t bb[4] = {0x08BE, 0x08CB, 0x08D8, 0x08E5};

	if (bbox(bb[g]))
		return;
	R.bx = cs16((g & 2) ? 0x538 : 0x53C);
	if (g & 1)
		R.bp = cs16(0x53E);
	if (!outside()) {
		cs16w(0x6C2, (g & 1) ? 0x3125 : 0x2F87);
		rows_shrink90((g & 2) ? 1 : -1);
	} else {
		cs16w(0x6C2, (g & 1) ? 0x31A5 : 0x3005);
		rows_shrink90_clip((g & 2) ? 1 : -1);
	}
}

/* ---- 90 degrees, growing (53D7..5BA8) ---- */

/* 56F0 (dir 1), 57A7 (dir -1): a run, inside: each source pixel a block 0563h wide */
static void run_grow90(int dir)
{
	uint16_t ax = rw(R.ds, R.si), bx = R.bx, savesi, n, cx, bp, di, pitch = cs16(0x57F);
	uint32_t p;
	uint8_t dl, dh, ah, al;
	Seg saveds;
	unsigned t;

	cs16w(0x569, ax >> 1);
	n = ax >> 1;
	ax = rw(R.ds, (uint16_t)(R.si + 2));
	R.si += 6;
	if (rw(R.ds, (uint16_t)(R.si - 6)) & 1) {
		unpack(n);
		savesi = R.si;
		saveds = R.ds;
		R.ds = cseg();
		bx = cs16(0x560);
		R.si = 0x582;
	} else {
		savesi = (uint16_t)(n + R.si);
		saveds = R.ds;
	}
	R.bx = bx;
	p = mul16((uint16_t)(ax + cs16(0x542)), bx);
	t = (uint8_t)p + cs8(0x4A7);
	dl = (uint8_t)t;
	if (t >> 8)
		p += 0x100;
	ax = mid16(p);
	ax = dir > 0 ? (uint16_t)(ax + cs16(0x54A)) : (uint16_t)(cs16(0x54A) - ax);
	di = (uint16_t)(ssr16((uint16_t)((uint16_t)(ax << 1) + cs16(0x575))) + cs16(0x548));
	ah = lo(cs16(0x569));
	cx = cs8(0x563);
	bp = cx;
	do {
		t = dl + lo(bx);
		dl = (uint8_t)t;
		dh = (uint8_t)(hi(bx) + (t >> 8));
		al = rb(R.ds, R.si++);
		do {
			stos(R.es, di, al, cx);
			di = (uint16_t)(di + cx - bp);
			cx = bp;
			di = (uint16_t)(di + dir * pitch);
		} while (--dh);
	} while (--ah);
	R.si = savesi;
	R.ds = saveds;
}

/* 5860 (dir 1), 5A02 (dir -1): a run, clipped */
static void run_grow90_clip(int dir)
{
	uint16_t ax = rw(R.ds, R.si), bx = R.bx, savesi, n, cx, bp, di, dx, pitch = cs16(0x57F);
	uint32_t p, num;
	uint8_t cl, dl, dh, ah, al, ch = 0;
	Seg saveds;
	unsigned t;

	cs16w(0x569, ax >> 1);
	n = ax >> 1;
	ax = rw(R.ds, (uint16_t)(R.si + 2));
	R.si += 6;
	if (rw(R.ds, (uint16_t)(R.si - 6)) & 1) {
		unpack(n);
		savesi = R.si;
		saveds = R.ds;
		R.ds = cseg();
		bx = cs16(0x560);
		R.si = 0x582;
	} else {
		savesi = (uint16_t)(n + R.si);
		saveds = R.ds;
	}
	R.bx = bx;
	p = mul16((uint16_t)(ax + cs16(0x542)), bx);
	t = (uint8_t)p + cs8(0x4A7);
	cl = (uint8_t)t;
	if (t >> 8)
		p += 0x100;
	ax = mid16(p);
	if (dir > 0) {
		di = (uint16_t)(ax + cs16(0x54A));
		cs8w(0x564, 0);
		if ((int16_t)di > (int16_t)cs16(0x57D))
			goto done;
		p = mul16(cs16(0x569), bx);
		if ((uint8_t)((uint8_t)p + cl) < cl)
			p += 0x100;
		ax = (uint16_t)(mid16(p) + di);
		if ((int16_t)ax < (int16_t)cs16(0x579))
			goto done;
		if ((int16_t)ax > (int16_t)cs16(0x57D)) {
			ax = (uint16_t)(cs16(0x57D) + 1 - di);
			num = ((uint32_t)hi(ax) << 16 | (uint16_t)(lo(ax) << 8)) - cl;
			dx = (uint16_t)(num >> 16);
			ax = (uint16_t)num;
			div16(&dx, &ax, bx);
			if (dx)
				cs8w(0x564, cs8(0x564) | 8);
			cs16w(0x569, ax);
			p = mul16(ax, bx);
			if ((uint8_t)((uint8_t)p + cl) < cl)
				p += 0x100;
			cs16w(0x550, (uint16_t)(mid16(p) + di));
		}
		if ((int16_t)di >= (int16_t)cs16(0x579)) {
			dl = cl;
			t = dl + lo(bx);
			dl = (uint8_t)t;
			dh = (uint8_t)(hi(bx) + (t >> 8));
		} else {
			ax = (uint16_t)(di - cs16(0x579));
			if ((int16_t)ax < 0)
				ax = (uint16_t)-ax;
			num = ((uint32_t)hi(ax) << 16 | (uint16_t)(lo(ax) << 8)) - cl;
			dx = (uint16_t)(num >> 16);
			ax = (uint16_t)num;
			div16(&dx, &ax, bx);
			cs16w(0x569, (uint16_t)(cs16(0x569) - ax));
			R.si += ax;
			p = mul16(ax, bx);
			t = (uint8_t)p + cl;
			cl = (uint8_t)t;
			if (t >> 8)
				p += 0x100;
			ax = (uint16_t)(mid16(p) + di);
			di = cs16(0x579);
			ax = (uint16_t)(ax - di);
			dl = cl;
			t = dl + lo(bx);
			dl = (uint8_t)t;
			dh = (uint8_t)(lo(ax) + hi(bx) + (t >> 8));
		}
	} else {
		di = (uint16_t)(cs16(0x54A) - ax);
		cs8w(0x564, 0);
		if ((int16_t)di < (int16_t)cs16(0x579))
			goto done;
		p = mul16(cs16(0x569), bx);
		if ((uint8_t)((uint8_t)p + cl) < cl)
			p += 0x100;
		ax = (uint16_t)(di - mid16(p));
		if ((int16_t)ax > (int16_t)cs16(0x57D))
			goto done;
		if ((int16_t)ax < (int16_t)cs16(0x579)) {
			ax = (uint16_t)(di + 1 - cs16(0x579));
			num = ((uint32_t)hi(ax) << 16 | (uint16_t)(lo(ax) << 8)) - cl;
			dx = (uint16_t)(num >> 16);
			ax = (uint16_t)num;
			div16(&dx, &ax, bx);
			if (dx)
				cs8w(0x564, cs8(0x564) | 2);
			cs16w(0x569, ax);
			p = mul16(ax, bx);
			if ((uint8_t)((uint8_t)p + cl) < cl)
				p += 0x100;
			cs16w(0x550, (uint16_t)(di - mid16(p)));
		}
		if ((int16_t)di <= (int16_t)cs16(0x57D)) {
			dl = cl;
			t = dl + lo(bx);
			dl = (uint8_t)t;
			dh = (uint8_t)(hi(bx) + (t >> 8));
		} else {
			ax = (uint16_t)(di - cs16(0x57D));
			num = ((uint32_t)hi(ax) << 16 | (uint16_t)(lo(ax) << 8)) - cl;
			dx = (uint16_t)(num >> 16);
			ax = (uint16_t)num;
			div16(&dx, &ax, bx);
			cs16w(0x569, (uint16_t)(cs16(0x569) - ax));
			R.si += ax;
			p = mul16(ax, bx);
			t = (uint8_t)p + cl;
			cl = (uint8_t)t;
			if (t >> 8)
				p += 0x100;
			ax = (uint16_t)(di - mid16(p));
			di = cs16(0x57D);
			ax = (uint16_t)(di - ax);
			dl = cl;
			t = dl + lo(bx);
			dl = (uint8_t)t;
			dh = (uint8_t)(lo(ax) + hi(bx) + (t >> 8));
		}
	}
	(void)ch;
	/* 599D / 5B44 */
	di = (uint16_t)(ssr16((uint16_t)((uint16_t)(di << 1) + cs16(0x575))) + cs16(0x548));
	cx = cs8(0x563);
	bp = cx;
	al = rb(R.ds, R.si++);
	ah = lo(cs16(0x569));
#define BLOCKROW() do { stos(R.es, di, al, cx); di = (uint16_t)(di + cx - bp); cx = bp; di = (uint16_t)(di + dir * pitch); } while (0)
	if ((int8_t)ah > 0) {
		if (dh) {
			for (;;) {
				int8_t o;
				BLOCKROW();
				o = (int8_t)dh;
				dh--;
				if (!(o > 1))
					break;
			}
		}
		for (;;) {
			al = rb(R.ds, R.si++);
			t = dl + lo(bx);
			dl = (uint8_t)t;
			dh = (uint8_t)(dh + hi(bx) + (t >> 8));
			if (--ah == 0)
				break;
			for (;;) {
				int8_t o;
				BLOCKROW();
				o = (int8_t)dh;
				dh--;
				if (!(o > 1))
					break;
			}
		}
	}
	if (cs8(0x564) & (dir > 0 ? 8 : 2)) {
		if (dir > 0)
			dx = (uint16_t)(cs16(0x57D) + 1 - cs16(0x550));
		else
			dx = (uint16_t)(cs16(0x550) + 1 - cs16(0x579));
		dh = lo(dx);
		do
			BLOCKROW();
		while (--dh);
	}
#undef BLOCKROW
done:
	R.si = savesi;
	R.ds = saveds;
}

/* 5440 (dir -1, columns going left) / 55CA (dir 1): the columns, all inside */
static void cols_grow90(int dir)
{
	uint16_t bx = R.bx, ax;
	unsigned t;

	if (dir < 0)
		cs16w(0x548, (uint16_t)(cs16(0x548) + 1));
	for (;;) {
		t = cs8(0x4A6) + lo(bx);
		cs8w(0x4A6, (uint8_t)t);
		ax = (uint8_t)(hi(bx) + (t >> 8));
		cs8w(0x563, (uint8_t)ax);
		if (dir < 0)
			cs16w(0x548, (uint16_t)(cs16(0x548) - ax));
		R.bx = bx;
		if (!scan_row())
			return;
		bx = R.bx;
		if (dir > 0)
			cs16w(0x548, (uint16_t)(cs16(0x548) + cs8(0x563)));
		cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
		cs16w(0x532, (uint16_t)(cs16(0x532) - 1));
		if (cs16(0x532) == 0)
			return;
	}
}

/* 54A7 (dir -1) / 5632 (dir 1): the columns, clipped */
static void cols_grow90_clip(int dir)
{
	uint16_t bx = R.bx, ax, cx, dx;
	unsigned t;

	if (dir < 0) {
		ax = (uint16_t)(cs16(0x548) + 1);
		cs16w(0x548, ax);
		if ((int16_t)ax > (int16_t)cs16(0x57B)) {
			dx = cs16(0x57B);
			for (;;) {
				t = cs8(0x4A6) + lo(bx);
				cs8w(0x4A6, (uint8_t)t);
				cx = (uint8_t)(hi(bx) + (t >> 8));
				ax = (uint16_t)(ax - cx);
				if ((int16_t)ax <= (int16_t)dx)
					break;
				cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
				cs16w(0x532, (uint16_t)(cs16(0x532) - 1));
				if (cs16(0x532) == 0)
					return;
			}
			cs16w(0x548, ax);
			ax = (uint16_t)(ax - dx);
			if ((int16_t)ax < 0)
				ax = (uint16_t)-ax;
			ax++;
			goto have;
		}
	} else {
		ax = cs16(0x548);
		if ((int16_t)ax < (int16_t)cs16(0x577)) {
			dx = cs16(0x577);
			for (;;) {
				t = cs8(0x4A6) + lo(bx);
				cs8w(0x4A6, (uint8_t)t);
				cx = (uint8_t)(hi(bx) + (t >> 8));
				ax = (uint16_t)(ax + cx);
				if ((int16_t)ax > (int16_t)dx)
					break;
				cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
				cs16w(0x532, (uint16_t)(cs16(0x532) - 1));
				if (cs16(0x532) == 0)
					return;
			}
			ax = (uint16_t)(ax - dx);
			cs16w(0x548, dx);
			goto have;
		}
	}
	for (;;) {
		t = cs8(0x4A6) + lo(bx);
		cs8w(0x4A6, (uint8_t)t);
		ax = (uint16_t)(hi(bx) + (t >> 8));   /* ADC AL,BH / ADC AH,0 */
		if (dir < 0) {
			cs16w(0x548, (uint16_t)(cs16(0x548) - ax));
			cx = (uint16_t)(cs16(0x577) - cs16(0x548));
			if ((int16_t)cs16(0x577) > (int16_t)cs16(0x548)) {
				ax = (uint16_t)(ax - cx);
				cs16w(0x548, cs16(0x577));
			}
		} else {
			cx = (uint16_t)(cs16(0x57B) + 1 - ax);
			if ((int16_t)cx < (int16_t)cs16(0x548))
				ax = (uint16_t)(ax + (uint16_t)(cx - cs16(0x548)));
		}
have:
		cs8w(0x563, lo(ax));
		R.bx = bx;
		if (!scan_row())
			return;
		bx = R.bx;
		cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
		cs16w(0x532, (uint16_t)(cs16(0x532) - 1));
		if (cs16(0x532) == 0)
			return;
		if (dir < 0) {
			if ((int16_t)cs16(0x548) <= (int16_t)cs16(0x577))
				return;
		} else {
			cs16w(0x548, (uint16_t)(cs16(0x548) + cs8(0x563)));
			if ((int16_t)cs16(0x548) > (int16_t)cs16(0x57B))
				return;
		}
	}
}

/* 5411/53D7/5571/559B */
static void draw_grow90(int g)
{
	static const uint16_t bb[4] = {0x11B5, 0x11C2, 0x11CF, 0x11DC};

	if (bbox(bb[g]))
		return;
	if (!(g & 2))
		cs16w(0x548, cs16(0x53C));
	if (g & 1)
		cs16w(0x54A, cs16(0x53E));
	if (!outside()) {
		cs16w(0x6C2, (g & 1) ? 0x57A7 : 0x56F0);
		cols_grow90((g & 2) ? 1 : -1);
	} else {
		cs16w(0x6C2, (g & 1) ? 0x5A02 : 0x5860);
		cols_grow90_clip((g & 2) ? 1 : -1);
	}
}

/* ---- rotating, shrinking (1D55..2DBC, 3403..35F4) ---- */

static void stuck(void);

/* the line drawers (the tables at 1FDFh..29A3h): the source pixels of a run along the
 * rotated row from ES:BX; DL, DH the fractions, CL, CH the steps (scaled cos, sin), AH the
 * count. sx: the step along x (1, -1), sy along y (1: down a line, -1: up) */
static uint8_t L_dl, L_dh, L_ah;
static uint16_t L_bx;

static int lstep_y(int sy) { L_bx = (uint16_t)(L_bx + sy * cs16(0x57F)); return 0; }

static int lput(void)
{
	wb(R.es, L_bx, rb(R.ds, R.si++));
	return --L_ah == 0;
}

static int addc(uint8_t *a, uint8_t b) { unsigned t = *a + b; *a = (uint8_t)t; return (int)(t >> 8); }

/* 1: the word counter at o, decremented, was 1 or less (DEC / JLE) */
static int cnt_out(uint16_t o)
{
	int16_t v = (int16_t)cs16(o);
	cs16w(o, (uint16_t)(v - 1));
	return v <= 1;
}

/* 29A7 2AA4 2BB4 2CAB: every source pixel whose fractions carry */
static void line_u0(int sx, int sy)
{
	uint8_t cl = lo(R.cx), ch = hi(R.cx);

	if (lput())
		return;
	for (;;) {
		if (addc(&L_dl, cl)) {
			L_bx = (uint16_t)(L_bx + sx);
			if (addc(&L_dh, ch))
				lstep_y(sy);
		} else if (addc(&L_dh, ch)) {
			lstep_y(sy);
		} else {
			R.si++;
			if (--L_ah == 0)
				return;
			continue;
		}
		if (lput())
			return;
	}
}

/* 29CD 2ACA 2BDA 2CD1: the same counting the pixels left in the window (056Fh, 0571h) */
static void line_c0(int sx, int sy, uint8_t mask)
{
	uint8_t cl = lo(R.cx), ch = hi(R.cx);

	if (!(cs8(0x564) & mask)) {
		line_u0(sx, sy);
		return;
	}
	if (lput())
		return;
	for (;;) {
		if (addc(&L_dl, cl)) {
			if (cnt_out(0x56F))
				return;
			L_bx = (uint16_t)(L_bx + sx);
			if (!addc(&L_dh, ch))
				goto put;
		} else if (!addc(&L_dh, ch)) {
			R.si++;
			if (--L_ah == 0)
				return;
			continue;
		}
		if (cnt_out(0x571))
			return;
		lstep_y(sy);
put:
		if (lput())
			return;
	}
}

/* 2A09 2C16 (x step first), 2B05 2D0D (y step first): no gaps: a diagonal step draws the
 * previous pixel at the corner too */
static void line_u2(int sx, int sy, int yfirst)
{
	uint8_t cl = lo(R.cx), ch = hi(R.cx), al;

	if (lput())
		return;
	for (;;) {
		al = rb(R.ds, (uint16_t)(R.si - 1));
		if (addc(&L_dl, cl)) {
			if (!yfirst) {
				L_bx = (uint16_t)(L_bx + sx);
				if (addc(&L_dh, ch)) {
					wb(R.es, L_bx, al);
					lstep_y(sy);
				}
			} else {
				if (addc(&L_dh, ch)) {
					lstep_y(sy);
					wb(R.es, L_bx, al);
				}
				L_bx = (uint16_t)(L_bx + sx);
			}
		} else if (addc(&L_dh, ch)) {
			lstep_y(sy);
		} else {
			R.si++;
			if (--L_ah == 0)
				return;
			continue;
		}
		if (lput())
			return;
	}
}

/* 2A32 2C3F (x step first), 2B38 2D41 (y step first): the same, clipped. bit: the clip
 * flag that asks for the pixel before the window's edge; bfo: where that pixel goes */
static void line_c2(int sx, int sy, int yfirst, uint8_t bit, uint8_t mask, int bfo)
{
	uint8_t cl = lo(R.cx), ch = hi(R.cx), al;
	uint16_t pitch = cs16(0x57F);

	if (cs8(0x564) & bit) {
		int skip;
		switch (bit == 8 && sx < 0 ? 3 : (bit == 8 ? 2 : 1)) {
		case 1: skip = R.bp == cs16(0x579); break;
		case 2: skip = R.bp == cs16(0x577); break;
		default: skip = (int16_t)R.bp >= (int16_t)cs16(0x57B); break;
		}
		if (!skip) {
			/* 2A56: back along the row to the pixel that would have been drawn */
			uint16_t si = R.si;
			uint8_t dl = L_dl, dh = L_dh;
			for (;;) {
				int b1, b2;
				si--;
				b1 = dl < cl;
				dl = (uint8_t)(dl - cl);
				b2 = dh < ch;
				dh = (uint8_t)(dh - ch);
				if (!b1) {
					if (b2)
						break;
					continue;
				}
				if (b2) {
					uint16_t a = (uint16_t)(L_bx + (bfo == 0 ? -(int)pitch : bfo));
					wb(R.es, a, rb(R.ds, si));
				}
				break;
			}
		}
	} else if (!(cs8(0x564) & mask)) {
		line_u2(sx, sy, yfirst);
		return;
	}
	if (lput())
		return;
	for (;;) {
		al = rb(R.ds, (uint16_t)(R.si - 1));
		if (addc(&L_dl, cl)) {
			if (!yfirst) {
				if (cnt_out(0x56F))
					return;
				L_bx = (uint16_t)(L_bx + sx);
				if (!addc(&L_dh, ch))
					goto put;
				wb(R.es, L_bx, al);
				lstep_y(sy);
				if (cnt_out(0x571))
					return;
			} else {
				if (addc(&L_dh, ch)) {
					if (cnt_out(0x571))
						return;
					lstep_y(sy);
					wb(R.es, L_bx, al);
				}
				if (cnt_out(0x56F))
					return;
				L_bx = (uint16_t)(L_bx + sx);
			}
		} else if (addc(&L_dh, ch)) {
			lstep_y(sy);
			if (cnt_out(0x571))
				return;
		} else {
			R.si++;
			if (--L_ah == 0)
				return;
			continue;
		}
put:
		if (lput())
			return;
	}
}

/* the drawer at word t of a handler's table */
static void line(uint16_t t)
{
	switch (t) {
	case 0x29A7: line_u0(1, 1); return;
	case 0x2AA4: line_u0(1, -1); return;
	case 0x2BB4: line_u0(-1, 1); return;
	case 0x2CAB: line_u0(-1, -1); return;
	case 0x29CD: line_c0(1, 1, 0x0C); return;
	case 0x2ACA: line_c0(1, -1, 0x06); return;
	case 0x2BDA: line_c0(-1, 1, 0x09); return;
	case 0x2CD1: line_c0(-1, -1, 0x03); return;
	case 0x2A09: line_u2(1, 1, 0); return;
	case 0x2C16: line_u2(-1, 1, 0); return;
	case 0x2B05: line_u2(1, -1, 1); return;
	case 0x2D0D: line_u2(-1, -1, 1); return;
	case 0x2A32: line_c2(1, 1, 0, 0x01, 0x0C, 0); return;
	case 0x2C3F: line_c2(-1, 1, 0, 0x04, 0x09, 0); return;
	case 0x2B38: line_c2(1, -1, 1, 0x08, 0x06, -1); return;
	case 0x2D41: line_c2(-1, -1, 1, 0x08, 0x03, 1); return;
	}
	unimplemented();
}

/* 1F49 (sx 1, sy 1), 21E4 (-1, -1), 2479 (-1, 1), 2713 (1, -1): a run, inside */
static void run_rot_shrink(int sx, int sy, uint16_t table)
{
	uint16_t ax = (uint16_t)(rw(R.ds, (uint16_t)(R.si + 2)) + cs16(0x542)), bx = cs16(0x548), d = cs16(0x54A);
	uint16_t count, savesi, p;
	Seg saveds;

	p = (uint16_t)(lo(ax) * lo(R.cx));
	L_dl = lo(p);
	bx = (uint16_t)(bx + sx * hi(p));
	p = (uint16_t)(lo(ax) * hi(R.cx));
	L_dh = lo(p);
	d = (uint16_t)(d + sy * hi(p));
	bx = (uint16_t)(bx + ssr16((uint16_t)((uint16_t)(d << 1) + cs16(0x575))));
	count = rw(R.ds, R.si);
	R.si += 6;
	if (count & 1) {
		unpack(count >> 1);
		savesi = R.si;
		saveds = R.ds;
		R.ds = cseg();
		R.si = 0x582;
		R.cx = cs16(0x556);
	} else {
		savesi = (uint16_t)(R.si + (count >> 1));
		saveds = R.ds;
	}
	L_ah = lo(count >> 1);
	L_bx = bx;
	line(cs16((uint16_t)(table + cs16(0x4AA))));
	R.si = savesi;
	R.ds = saveds;
}

/* the dividend of the rotated clipping divisions: (t:00h) - f as DX:AX, then / d, rounded
 * up */
static uint16_t rclipdiv(uint16_t t, uint8_t f, uint16_t d)
{
	uint32_t n = ((uint32_t)hi(t) << 16 | (uint16_t)(lo(t) << 8)) - f;
	uint16_t dx = (uint16_t)(n >> 16), ax = (uint16_t)n;

	div16(&dx, &ax, d);
	if (dx)
		ax++;
	return ax;
}

/* advance a clipped run by q source pixels: the fraction at f, the coordinate *c */
static void radv(uint16_t q, uint16_t f, uint8_t step, uint16_t *c, int s)
{
	uint16_t m = (uint16_t)(lo(q) * step);
	unsigned t = cs8(f) + lo(m);

	cs8w(f, (uint8_t)t);
	*c = (uint16_t)(*c + s * (uint8_t)(hi(m) + (t >> 8)));
}

/* 1FE3 (sx 1, sy 1), 227E (-1, -1), 2515 (-1, 1), 27AF (1, -1): a run, clipped */
static void run_rot_shrink_clip(int sx, int sy, uint16_t table)
{
	uint16_t ax = rw(R.ds, R.si), bx, bp, savesi, q, m;
	uint8_t cl, ch;
	Seg saveds;
	unsigned t;

	cs16w(0x569, ax >> 1);
	ax = rw(R.ds, (uint16_t)(R.si + 2));
	if (rw(R.ds, R.si) & 1) {
		R.si += 6;
		unpack(cs16(0x569));
		R.cx = cs16(0x556);
		savesi = R.si;
		saveds = R.ds;
		R.ds = cseg();
		R.si = 0x582;
	} else {
		R.si += 6;
		savesi = (uint16_t)(R.si + cs16(0x569));
		saveds = R.ds;
	}
	cl = lo(R.cx);
	ch = hi(R.cx);
	ax = (uint16_t)(ax + cs16(0x542));
	cs8w(0x564, 0);
	bx = cs16(0x548);
	bp = cs16(0x54A);
	m = (uint16_t)(lo(ax) * cl);
	cs8w(0x4A6, lo(m));
	bx = (uint16_t)(bx + sx * hi(m));
	m = (uint16_t)(lo(ax) * ch);
	cs8w(0x4A7, lo(m));
	bp = (uint16_t)(bp + sy * hi(m));
	/* the near edge across x */
	if (sx > 0) {
		if ((int16_t)bx > (int16_t)cs16(0x57B))
			goto done;
		if ((int16_t)bx < (int16_t)cs16(0x577)) {
			ax = (uint16_t)(bx - cs16(0x577));
			if (sy < 0 || (int16_t)ax < 0)   /* 27AF: NEG; 1FE3: OR / JNS / NEG */
				ax = (uint16_t)-ax;
			cs8w(0x564, cs8(0x564) | 1);
			q = rclipdiv(ax, cs8(0x4A6), cs16(0x552));
			goto xcut;
		}
	} else {
		if ((int16_t)bx < (int16_t)cs16(0x577))
			goto done;
		if ((int16_t)bx > (int16_t)cs16(0x57B)) {
			cs8w(0x564, cs8(0x564) | 4);
			q = rclipdiv((uint16_t)(bx - cs16(0x57B)), cs8(0x4A6), cs16(0x552));
xcut:
			R.si += q;
			if ((int16_t)cs16(0x569) <= (int16_t)q) {
				cs16w(0x569, (uint16_t)(cs16(0x569) - q));
				goto done;
			}
			cs16w(0x569, (uint16_t)(cs16(0x569) - q));
			radv(q, 0x4A6, cl, &bx, sx);
			radv(q, 0x4A7, ch, &bp, sy);
		}
	}
	/* across y */
	if (sy > 0) {
		if ((int16_t)bp > (int16_t)cs16(0x57D))
			goto done;
		if ((int16_t)bp < (int16_t)cs16(0x579)) {
			ax = (uint16_t)(bp - cs16(0x579));
			if ((int16_t)ax < 0)
				ax = (uint16_t)-ax;
			q = rclipdiv(ax, cs8(0x4A7), cs16(0x554));
			goto ycut;
		}
	} else {
		if ((int16_t)bp < (int16_t)cs16(0x579))
			goto done;
		if ((int16_t)bp > (int16_t)cs16(0x57D)) {
			q = rclipdiv((uint16_t)(bp - cs16(0x57D)), cs8(0x4A7), cs16(0x554));
ycut:
			R.si += q;
			if ((int16_t)cs16(0x569) <= (int16_t)q) {
				cs16w(0x569, (uint16_t)(cs16(0x569) - q));
				goto done;
			}
			cs16w(0x569, (uint16_t)(cs16(0x569) - q));
			radv(q, 0x4A7, ch, &bp, sy);
			radv(q, 0x4A6, cl, &bx, sx);
			cs8w(0x564, cs8(0x564) | (sy > 0 ? 2 : 8));
		}
	}
	/* the far ends: the pixels left in the window across x (056Fh) and y (0571h) */
	if (sx > 0) {
		if ((int16_t)(uint16_t)(cs16(0x57B) + 1) <= (int16_t)bx)
			goto done;
		cs16w(0x56F, (uint16_t)(cs16(0x57B) + 1 - bx));
		m = (uint16_t)(lo(cs16(0x569)) * cl);
		t = lo(m) + cs8(0x4A6);
		ax = (uint16_t)((uint8_t)(hi(m) + (t >> 8)) + bx);
		if ((int16_t)ax < (int16_t)cs16(0x577))
			goto done;
		if ((int16_t)ax > (int16_t)cs16(0x57B))
			cs8w(0x564, cs8(0x564) | 4);
	} else {
		if ((int16_t)(uint16_t)(bx + 1) <= (int16_t)cs16(0x577))
			goto done;
		cs16w(0x56F, (uint16_t)(bx + 1 - cs16(0x577)));
		m = (uint16_t)(lo(cs16(0x569)) * cl);
		t = lo(m) + cs8(0x4A6);
		ax = (uint16_t)(bx - (uint8_t)(hi(m) + (t >> 8)));
		if ((int16_t)ax > (int16_t)cs16(0x57B))
			goto done;
		if ((int16_t)ax < (int16_t)cs16(0x577))
			cs8w(0x564, cs8(0x564) | 1);
	}
	if (sy > 0) {
		if ((int16_t)(uint16_t)(cs16(0x57D) + 1) <= (int16_t)bp)
			goto done;
		cs16w(0x571, (uint16_t)(cs16(0x57D) + 1 - bp));
		m = (uint16_t)(lo(cs16(0x569)) * ch);
		t = lo(m) + cs8(0x4A7);
		ax = (uint16_t)((uint8_t)(hi(m) + (t >> 8)) + bp);
		if ((int16_t)ax < (int16_t)cs16(0x579))
			goto done;
		if ((int16_t)ax > (int16_t)cs16(0x57D))
			cs8w(0x564, cs8(0x564) | 8);
	} else {
		if ((int16_t)(uint16_t)(bp + 1) <= (int16_t)cs16(0x579))
			goto done;
		cs16w(0x571, (uint16_t)(bp + 1 - cs16(0x579)));
		m = (uint16_t)(lo(cs16(0x569)) * ch);
		t = lo(m) + cs8(0x4A7);
		ax = (uint16_t)(bp - (uint8_t)(hi(m) + (t >> 8)));
		if ((int16_t)ax > (int16_t)cs16(0x57D))
			goto done;
		if ((int16_t)ax < (int16_t)cs16(0x579))
			cs8w(0x564, cs8(0x564) | 2);
	}
	L_bx = (uint16_t)(bx + ssr16((uint16_t)((uint16_t)(bp << 1) + cs16(0x575))));
	R.bp = sy > 0 ? bp : bx;
	L_ah = lo(cs16(0x569));
	if (L_ah) {
		L_dl = cs8(0x4A6);
		L_dh = cs8(0x4A7);
		line(cs16((uint16_t)(table + cs16(0x4AA))));
	}
done:
	R.si = savesi;
	R.ds = saveds;
}

/* 1DA6 (sx -1, sy 1), 3557 (1, 1): the rows; the row's start moves by the DDA in 04A4h;
 * 04AAh picks the drawer (2: the steps go diagonally, no gaps). 1E97 (1, -1), 3454 (-1, -1)
 * look ahead to see which fraction carries first */
static void rows_rot_shrink(int sx, int sy, int ahead)
{
	uint16_t bx = R.bx, bp = R.bp, dx = 0, ax;
	uint8_t cl = lo(R.cx), ch = hi(R.cx), dl, dh;

	cs16w(0x4A4, dx);
	for (;;) {
		cs16w(0x548, bx);
		cs16w(0x54A, bp);
		if (!scan_row())
			return;
		bx = cs16(0x548);
		bp = cs16(0x54A);
		dx = cs16(0x4A4);
		for (;;) {
			cs16w(0x52E, (uint16_t)(cs16(0x52E) + 1));
			cs16w(0x532, (uint16_t)(cs16(0x532) - 1));
			if (cs16(0x532) == 0)
				return;
			ax = 0;
			dl = lo(dx);
			dh = hi(dx);
			if (!ahead) {
				if (addc(&dl, ch)) {
					bx = (uint16_t)(bx + sx);
					if ((int8_t)cl >= (int8_t)ch)
						ax = 2;
					if (addc(&dh, cl)) {
						bp = (uint16_t)(bp + sy);
						if ((int8_t)cl < (int8_t)ch)
							ax = 2;
					}
				} else if (addc(&dh, cl)) {
					bp = (uint16_t)(bp + sy);
					if ((int8_t)cl < (int8_t)ch)
						ax = 2;
				} else {
					dx = (uint16_t)(dh << 8 | dl);
					continue;
				}
				dx = (uint16_t)(dh << 8 | dl);
				cs16w(0x4A4, dx);
			} else {
				if (addc(&dl, ch)) {
					bx = (uint16_t)(bx + sx);
					if (addc(&dh, cl))
						bp = (uint16_t)(bp + sy);
				} else if (addc(&dh, cl)) {
					bp = (uint16_t)(bp + sy);
				} else {
					dx = (uint16_t)(dh << 8 | dl);
					continue;
				}
				dx = (uint16_t)(dh << 8 | dl);
				cs16w(0x4A4, dx);
				if (cl == 0 && ch == 0)
					stuck();
				if ((int8_t)cl >= (int8_t)ch) {
					for (;;) {
						if (addc(&dh, cl)) { ax = 2; break; }
						if (addc(&dl, ch)) break;
					}
				} else {
					for (;;) {
						if (addc(&dl, ch)) { ax = 2; break; }
						if (addc(&dh, cl)) break;
					}
				}
			}
			break;
		}
		cs16w(0x4AA, ax);
	}
}

/* the stubs of the table at 04ACh for angle classes 1 and 3 */
static void draw_rot_shrink(int cls, int g)
{
	static const uint16_t bb[2][4] = {{0x09F8, 0x0A76, 0x0AF6, 0x0B74}, {0x0BF2, 0x0C72, 0x0CF0, 0x0D6C}};
	static const uint16_t inside[2][4] = {{0x1F49, 0x21E4, 0x1F49, 0x21E4}, {0x2479, 0x2713, 0x2479, 0x2713}};
	static const uint16_t clip[2][4] = {{0x1FE3, 0x227E, 0x1FE3, 0x227E}, {0x2515, 0x27AF, 0x2515, 0x27AF}};
	int k = cls == 3;

	if (bbox(bb[k][g]))
		return;
	cs16w(0x6C2, outside() ? clip[k][g] : inside[k][g]);
	if (!k)
		rows_rot_shrink((g & 2) ? 1 : -1, (g & 2) ? -1 : 1, (g & 2) != 0);
	else
		rows_rot_shrink((g & 2) ? 1 : -1, (g & 2) ? 1 : -1, !(g & 2));
}

/* ---- rotating, growing (3E1A..53D6, 5BA9..71BD) ----
 *
 * These are transcribed instruction by instruction (each statement is one instruction of
 * the original, the labels its offsets): R holds the registers, Fc/Fz/Fs/Fo the flags,
 * gstk the stack. The routines: the row loops (3EA3, 4023, 5FBF, 60D3), the run routines
 * (06C2h) and the line routines they jump to (06C4h). */

static unsigned Fc, Fz, Fs, Fo;
typedef struct { uint16_t v; Seg s; } GSlot;
static GSlot gstk[64];
static int gsp;

static void gpush(uint16_t v, Seg s) { gstk[gsp & 63].v = v; gstk[gsp & 63].s = s; gsp++; }
static const GSlot *gpop(void) { gsp--; return &gstk[gsp & 63]; }

static uint8_t zs8(unsigned r) { Fz = (uint8_t)r == 0; Fs = (r >> 7) & 1; return (uint8_t)r; }
static uint16_t zs16(unsigned r) { Fz = (uint16_t)r == 0; Fs = (r >> 15) & 1; return (uint16_t)r; }

static uint8_t add8(uint8_t a, uint8_t b, unsigned c)
{
	unsigned r = a + b + c;
	Fc = r >> 8;
	Fo = (~(a ^ b) & (a ^ r) & 0x80) != 0;
	return zs8(r);
}

static uint16_t add16(uint16_t a, uint16_t b, unsigned c)
{
	uint32_t r = (uint32_t)a + b + c;
	Fc = r >> 16;
	Fo = (~(a ^ b) & (a ^ r) & 0x8000) != 0;
	return zs16(r);
}

static uint8_t sub8(uint8_t a, uint8_t b, unsigned c)
{
	unsigned r = (unsigned)a - b - c;
	Fc = (unsigned)a < (unsigned)b + c;
	Fo = ((a ^ b) & (a ^ r) & 0x80) != 0;
	return zs8(r);
}

static uint16_t sub16(uint16_t a, uint16_t b, unsigned c)
{
	uint32_t r = (uint32_t)a - b - c;
	Fc = (uint32_t)a < (uint32_t)b + c;
	Fo = ((a ^ b) & (a ^ r) & 0x8000) != 0;
	return zs16(r);
}

static uint8_t logic8(unsigned r) { Fc = Fo = 0; return zs8(r); }
static uint16_t logic16(unsigned r) { Fc = Fo = 0; return zs16(r); }
static uint8_t inc8(uint8_t a) { Fo = a == 0x7F; return zs8(a + 1u); }
static uint16_t inc16(uint16_t a) { Fo = a == 0x7FFF; return zs16(a + 1u); }
static uint8_t dec8(uint8_t a) { Fo = a == 0x80; return zs8(a - 1u); }
static uint16_t dec16(uint16_t a) { Fo = a == 0x8000; return zs16(a - 1u); }
static uint16_t neg16(uint16_t a) { return sub16(0, a, 0); }
static uint8_t shr8(uint8_t a) { Fc = a & 1; Fo = a >> 7; return zs8(a >> 1); }
static uint16_t shr16(uint16_t a) { Fc = a & 1; Fo = a >> 15; return zs16(a >> 1); }
static uint16_t shl16(uint16_t a) { Fc = a >> 15; Fo = ((a >> 15) ^ (a >> 14)) & 1; return zs16((unsigned)a << 1); }
static uint16_t rcl16(uint16_t a) { unsigned c = Fc; Fc = a >> 15; Fo = Fc ^ ((a >> 14) & 1); return (uint16_t)(a << 1 | c); }

/* MUL r/m16 */
static void mul_16(uint16_t v)
{
	uint32_t p = (uint32_t)R.ax * v;
	R.ax = (uint16_t)p;
	R.dx = (uint16_t)(p >> 16);
	Fc = Fo = R.dx != 0;
}

/* REP STOSW */
static void stosw2(void)
{
	for (; R.cx; R.cx--) {
		wb(R.es, R.di++, lo(R.ax));
		wb(R.es, R.di++, hi(R.ax));
	}
}

static void grow_row(void);
static void grow_run(void);

/* MOV AX,CS: the image's segment in the arena */
static uint16_t cs_value(void) { return (uint16_t)(dos_linear(drv) >> 4); }

#define AX R.ax
#define BX R.bx
#define CX R.cx
#define DX R.dx
#define SI R.si
#define DI R.di
#define BP R.bp
#define DS R.ds
#define ES R.es
#define AL lo(R.ax)
#define AH hi(R.ax)
#define BL lo(R.bx)
#define BH hi(R.bx)
#define CL lo(R.cx)
#define CH hi(R.cx)
#define DL lo(R.dx)
#define DH hi(R.dx)
#define SAL(v) setlo(&R.ax, (v))
#define SAH(v) sethi(&R.ax, (v))
#define SBL(v) setlo(&R.bx, (v))
#define SBH(v) sethi(&R.bx, (v))
#define SCL(v) setlo(&R.cx, (v))
#define SCH(v) sethi(&R.cx, (v))
#define SDL(v) setlo(&R.dx, (v))
#define SDH(v) sethi(&R.dx, (v))
#define REP_STOSB() do { stos(R.es, R.di, lo(R.ax), R.cx); R.di += R.cx; R.cx = 0; } while (0)
#define REP_STOSW() stosw2()
#define REP_MOVSB() do { movs(R.es, R.di, R.ds, R.si, R.cx); R.di += R.cx; R.si += R.cx; R.cx = 0; } while (0)
#define REP_MOVSW() do { movs(R.es, R.di, R.ds, R.si, (uint16_t)(R.cx * 2)); \
	R.di = (uint16_t)(R.di + R.cx * 2); R.si = (uint16_t)(R.si + R.cx * 2); R.cx = 0; } while (0)

/* the row loops (the runs of each source row: 06C2h is called for each) */

/* 3EA3 */
static void g3EA3(void)
{
	cs16w(0x04A4, 0);
L3EAA:
	DX = cs16(0x0554);
	CX = cs16(0x0552);
	cs8w(0x04A4, add8(cs8(0x04A4), DL, 0));
	SDH(add8(DH, 0, Fc));
	cs8w(0x04A5, add8(cs8(0x04A5), CL, 0));
	SCH(add8(CH, 0, Fc));
	SCL(DH);
	cs16w(0x055A, CX);
	CX = logic16(CX | CX);
	if (Fz) goto L3F7F;
	AX = logic16(AX ^ AX);
	SAL(CL);
	cs16w(0x0548, sub16(cs16(0x0548), AX, 0));
	SAL(CH);
	cs16w(0x054A, add16(cs16(0x054A), AX, 0));
L3EE2:
	AX = rw(DS, SI);
	AX = logic16(AX | AX);
	if (Fz) goto L3F8E;
	DX = rw(DS, (uint16_t)(SI + 4));
	sub16(DX, cs16(0x052E), 0);
	if (Fz) goto L3F19;
	if (Fs == Fo) goto L3F7F;
	SI = add16(SI, 6, 0);
	AX = shr16(AX);
	if (Fc) goto L3F05;
	SI = add16(SI, AX, 0);
	goto L3F17;
L3F05:
	gpush(DI, aseg(0));
	DI = AX;
L3F08:
	SAL(rb(DS, SI++));
	SI = inc16(SI);
	SAL(shr8(AL));
	AX = (uint16_t)(int16_t)(int8_t)AL;
	if (Fc) goto L3F12;
	SI = add16(SI, AX, 0);
	SI = dec16(SI);
L3F12:
	DI = sub16(DI, AX, 0);
	if (!Fz) goto L3F08;
	DI = gpop()->v;
L3F17:
	goto L3EE2;
L3F19:
	AX = shr16(AX);
	cs16w(0x0569, AX);
	if (!Fc) goto L3F69;
	BX = AX;
	AX = rw(DS, (uint16_t)(SI + 2));
	SI = add16(SI, 6, 0);
	gpush(AX, aseg(0));
	gpush(0, ES);
	AX = cs_value();
	ES = cseg();
	DI = 0x582;
L3F32:
	SAL(rb(DS, SI++));
	SAL(shr8(AL));
	AX = (uint16_t)(int16_t)(int8_t)AL;
	CX = AX;
	if (Fc) goto L3F48;
	CX = shr16(CX);
	REP_MOVSW();
	CX = rcl16(CX);
	REP_MOVSB();
	BX = sub16(BX, AX, 0);
	if (!Fz) goto L3F32;
	if (Fz) goto L3F59;
L3F48:
	BX = sub16(BX, AX, 0);
	SAL(rb(DS, SI++));
	SAH(AL);
	CX = shr16(CX);
	REP_STOSW();
	CX = rcl16(CX);
	REP_STOSB();
	BX = logic16(BX | BX);
	if (!Fz) goto L3F32;
L3F59:
	ES = gpop()->s;
	AX = gpop()->v;
	BX = cs16(0x0556);
	gpush(SI, aseg(0));
	gpush(0, DS);
	gpush(0, cseg());
	DS = gpop()->s;
	SI = 0x582;
	goto L3F75;
L3F69:
	DI = AX;
	AX = rw(DS, (uint16_t)(SI + 2));
	SI = add16(SI, 6, 0);
	DI = add16(DI, SI, 0);
	gpush(DI, aseg(0));
	gpush(0, DS);
L3F75:
	grow_run();
	DS = gpop()->s;
	SI = gpop()->v;
	goto L3EE2;
L3F7F:
	cs16w(0x052E, inc16(cs16(0x052E)));
	cs16w(0x0532, dec16(cs16(0x0532)));
	if (!Fz) goto L3EAA;
L3F8E:
	return;   /* 3F8E: POP DS... RETF */
}

/* 4023 */
static void g4023(void)
{
	DX = logic16(DX ^ DX);
	cs16w(0x04A4, DX);
L402A:
	DX = cs16(0x0554);
	CX = cs16(0x0552);
	cs8w(0x04A4, add8(cs8(0x04A4), DL, 0));
	SDH(add8(DH, 0, Fc));
	cs8w(0x04A5, add8(cs8(0x04A5), CL, 0));
	SCH(add8(CH, 0, Fc));
	SCL(DH);
	cs16w(0x055A, CX);
	CX = logic16(CX | CX);
	if (Fz) goto L40EF;
L4052:
	AX = rw(DS, SI);
	AX = logic16(AX | AX);
	if (Fz) goto L4113;
	DX = rw(DS, (uint16_t)(SI + 4));
	sub16(DX, cs16(0x052E), 0);
	if (Fz) goto L4089;
	if (Fs == Fo) goto L40EF;
	SI = add16(SI, 6, 0);
	AX = shr16(AX);
	if (Fc) goto L4075;
	SI = add16(SI, AX, 0);
	goto L4087;
L4075:
	gpush(DI, aseg(0));
	DI = AX;
L4078:
	SAL(rb(DS, SI++));
	SI = inc16(SI);
	SAL(shr8(AL));
	AX = (uint16_t)(int16_t)(int8_t)AL;
	if (Fc) goto L4082;
	SI = add16(SI, AX, 0);
	SI = dec16(SI);
L4082:
	DI = sub16(DI, AX, 0);
	if (!Fz) goto L4078;
	DI = gpop()->v;
L4087:
	goto L4052;
L4089:
	AX = shr16(AX);
	cs16w(0x0569, AX);
	if (!Fc) goto L40D9;
	BX = AX;
	AX = rw(DS, (uint16_t)(SI + 2));
	SI = add16(SI, 6, 0);
	gpush(AX, aseg(0));
	gpush(0, ES);
	AX = cs_value();
	ES = cseg();
	DI = 0x582;
L40A2:
	SAL(rb(DS, SI++));
	SAL(shr8(AL));
	AX = (uint16_t)(int16_t)(int8_t)AL;
	CX = AX;
	if (Fc) goto L40B8;
	CX = shr16(CX);
	REP_MOVSW();
	CX = rcl16(CX);
	REP_MOVSB();
	BX = sub16(BX, AX, 0);
	if (!Fz) goto L40A2;
	if (Fz) goto L40C9;
L40B8:
	BX = sub16(BX, AX, 0);
	SAL(rb(DS, SI++));
	SAH(AL);
	CX = shr16(CX);
	REP_STOSW();
	CX = rcl16(CX);
	REP_STOSB();
	BX = logic16(BX | BX);
	if (!Fz) goto L40A2;
L40C9:
	ES = gpop()->s;
	AX = gpop()->v;
	BX = cs16(0x0556);
	gpush(SI, aseg(0));
	gpush(0, DS);
	gpush(0, cseg());
	DS = gpop()->s;
	SI = 0x582;
	goto L40E5;
L40D9:
	DI = AX;
	AX = rw(DS, (uint16_t)(SI + 2));
	SI = add16(SI, 6, 0);
	DI = add16(DI, SI, 0);
	gpush(DI, aseg(0));
	gpush(0, DS);
L40E5:
	grow_run();
	DS = gpop()->s;
	SI = gpop()->v;
	goto L4052;
L40EF:
	cs16w(0x052E, inc16(cs16(0x052E)));
	cs16w(0x0532, dec16(cs16(0x0532)));
	if (Fz) goto L4113;
	CX = cs16(0x055A);
	AX = logic16(AX ^ AX);
	SAL(CL);
	cs16w(0x0548, add16(cs16(0x0548), AX, 0));
	SAL(CH);
	cs16w(0x054A, sub16(cs16(0x054A), AX, 0));
	goto L402A;
L4113:
	return;   /* 4113: POP DS... RETF */
}

/* 5FBF */
static void g5FBF(void)
{
	cs16w(0x04A4, 0);
L5FC6:
	DX = cs16(0x0554);
	cs8w(0x04A4, add8(cs8(0x04A4), DL, 0));
	SDH(add8(DH, 0, Fc));
	CX = cs16(0x0552);
	cs8w(0x04A5, add8(cs8(0x04A5), CL, 0));
	SCH(add8(CH, 0, Fc));
	SCL(DH);
	cs16w(0x055A, CX);
	sub8(BL, BH, 0);
	if (!Fc) goto L5FFB;
	AX = logic16(AX ^ AX);
	SAL(CL);
	cs16w(0x0548, sub16(cs16(0x0548), AX, 0));
	SAL(CH);
	cs16w(0x054A, sub16(cs16(0x054A), AX, 0));
L5FFB:
	CX = logic16(CX | CX);
	if (Fz) goto L609F;
L6002:
	AX = rw(DS, SI);
	AX = logic16(AX | AX);
	if (Fz) goto L60C7;
	DX = rw(DS, (uint16_t)(SI + 4));
	sub16(DX, cs16(0x052E), 0);
	if (Fz) goto L6039;
	if (Fs == Fo) goto L609F;
	SI = add16(SI, 6, 0);
	AX = shr16(AX);
	if (Fc) goto L6025;
	SI = add16(SI, AX, 0);
	goto L6037;
L6025:
	gpush(DI, aseg(0));
	DI = AX;
L6028:
	SAL(rb(DS, SI++));
	SI = inc16(SI);
	SAL(shr8(AL));
	AX = (uint16_t)(int16_t)(int8_t)AL;
	if (Fc) goto L6032;
	SI = add16(SI, AX, 0);
	SI = dec16(SI);
L6032:
	DI = sub16(DI, AX, 0);
	if (!Fz) goto L6028;
	DI = gpop()->v;
L6037:
	goto L6002;
L6039:
	AX = shr16(AX);
	cs16w(0x0569, AX);
	if (!Fc) goto L6089;
	BX = AX;
	AX = rw(DS, (uint16_t)(SI + 2));
	SI = add16(SI, 6, 0);
	gpush(AX, aseg(0));
	gpush(0, ES);
	AX = cs_value();
	ES = cseg();
	DI = 0x582;
L6052:
	SAL(rb(DS, SI++));
	SAL(shr8(AL));
	AX = (uint16_t)(int16_t)(int8_t)AL;
	CX = AX;
	if (Fc) goto L6068;
	CX = shr16(CX);
	REP_MOVSW();
	CX = rcl16(CX);
	REP_MOVSB();
	BX = sub16(BX, AX, 0);
	if (!Fz) goto L6052;
	if (Fz) goto L6079;
L6068:
	BX = sub16(BX, AX, 0);
	SAL(rb(DS, SI++));
	SAH(AL);
	CX = shr16(CX);
	REP_STOSW();
	CX = rcl16(CX);
	REP_STOSB();
	BX = logic16(BX | BX);
	if (!Fz) goto L6052;
L6079:
	ES = gpop()->s;
	AX = gpop()->v;
	BX = cs16(0x0556);
	gpush(SI, aseg(0));
	gpush(0, DS);
	gpush(0, cseg());
	DS = gpop()->s;
	SI = 0x582;
	goto L6095;
L6089:
	DI = AX;
	AX = rw(DS, (uint16_t)(SI + 2));
	SI = add16(SI, 6, 0);
	DI = add16(DI, SI, 0);
	gpush(DI, aseg(0));
	gpush(0, DS);
L6095:
	grow_run();
	DS = gpop()->s;
	SI = gpop()->v;
	goto L6002;
L609F:
	cs16w(0x052E, inc16(cs16(0x052E)));
	cs16w(0x0532, dec16(cs16(0x0532)));
	if (Fz) goto L60C7;
	CX = cs16(0x055A);
	sub8(BL, BH, 0);
	if (Fc) goto L60C4;
	AX = logic16(AX ^ AX);
	SAL(CL);
	cs16w(0x0548, sub16(cs16(0x0548), AX, 0));
	SAL(CH);
	cs16w(0x054A, sub16(cs16(0x054A), AX, 0));
L60C4:
	goto L5FC6;
L60C7:
	return;   /* 60C7: POP DS... RETF */
}

/* 60D3 */
static void g60D3(void)
{
	sub8(BL, BH, 0);
	if (Fc) goto L60DC;
	cs16w(0x054A, dec16(cs16(0x054A)));
L60DC:
	cs16w(0x04A4, 0);
L60E3:
	DX = cs16(0x0554);
	cs8w(0x04A4, add8(cs8(0x04A4), DL, 0));
	SDH(add8(DH, 0, Fc));
	CX = cs16(0x0552);
	cs8w(0x04A5, add8(cs8(0x04A5), CL, 0));
	SCH(add8(CH, 0, Fc));
	SCL(DH);
	cs16w(0x055A, CX);
	sub8(BL, BH, 0);
	if (Fc) goto L6118;
	AX = logic16(AX ^ AX);
	SAL(CL);
	cs16w(0x0548, add16(cs16(0x0548), AX, 0));
	SAL(CH);
	cs16w(0x054A, add16(cs16(0x054A), AX, 0));
L6118:
	CX = logic16(CX | CX);
	if (Fz) goto L61BC;
L611F:
	AX = rw(DS, SI);
	AX = logic16(AX | AX);
	if (Fz) goto L61E4;
	DX = rw(DS, (uint16_t)(SI + 4));
	sub16(DX, cs16(0x052E), 0);
	if (Fz) goto L6156;
	if (Fs == Fo) goto L61BC;
	SI = add16(SI, 6, 0);
	AX = shr16(AX);
	if (Fc) goto L6142;
	SI = add16(SI, AX, 0);
	goto L6154;
L6142:
	gpush(DI, aseg(0));
	DI = AX;
L6145:
	SAL(rb(DS, SI++));
	SI = inc16(SI);
	SAL(shr8(AL));
	AX = (uint16_t)(int16_t)(int8_t)AL;
	if (Fc) goto L614F;
	SI = add16(SI, AX, 0);
	SI = dec16(SI);
L614F:
	DI = sub16(DI, AX, 0);
	if (!Fz) goto L6145;
	DI = gpop()->v;
L6154:
	goto L611F;
L6156:
	AX = shr16(AX);
	cs16w(0x0569, AX);
	if (!Fc) goto L61A6;
	BX = AX;
	AX = rw(DS, (uint16_t)(SI + 2));
	SI = add16(SI, 6, 0);
	gpush(AX, aseg(0));
	gpush(0, ES);
	AX = cs_value();
	ES = cseg();
	DI = 0x582;
L616F:
	SAL(rb(DS, SI++));
	SAL(shr8(AL));
	AX = (uint16_t)(int16_t)(int8_t)AL;
	CX = AX;
	if (Fc) goto L6185;
	CX = shr16(CX);
	REP_MOVSW();
	CX = rcl16(CX);
	REP_MOVSB();
	BX = sub16(BX, AX, 0);
	if (!Fz) goto L616F;
	if (Fz) goto L6196;
L6185:
	BX = sub16(BX, AX, 0);
	SAL(rb(DS, SI++));
	SAH(AL);
	CX = shr16(CX);
	REP_STOSW();
	CX = rcl16(CX);
	REP_STOSB();
	BX = logic16(BX | BX);
	if (!Fz) goto L616F;
L6196:
	ES = gpop()->s;
	AX = gpop()->v;
	BX = cs16(0x0556);
	gpush(SI, aseg(0));
	gpush(0, DS);
	gpush(0, cseg());
	DS = gpop()->s;
	SI = 0x582;
	goto L61B2;
L61A6:
	DI = AX;
	AX = rw(DS, (uint16_t)(SI + 2));
	SI = add16(SI, 6, 0);
	DI = add16(DI, SI, 0);
	gpush(DI, aseg(0));
	gpush(0, DS);
L61B2:
	grow_run();
	DS = gpop()->s;
	SI = gpop()->v;
	goto L611F;
L61BC:
	cs16w(0x052E, inc16(cs16(0x052E)));
	cs16w(0x0532, dec16(cs16(0x0532)));
	if (Fz) goto L61E4;
	CX = cs16(0x055A);
	sub8(BL, BH, 0);
	if (!Fc) goto L61E1;
	AX = logic16(AX ^ AX);
	SAL(CL);
	cs16w(0x0548, add16(cs16(0x0548), AX, 0));
	SAL(CH);
	cs16w(0x054A, add16(cs16(0x054A), AX, 0));
L61E1:
	goto L60E3;
L61E4:
	return;   /* 61E4: POP DS... RETF */
}

/* the run routines: the run's start on the surface, then on to the line routine */

/* 411F */
static void g411F(void)
{
	AX = add16(AX, cs16(0x0542), 0);
	mul_16(cs16(0x0560));
	SAL(AH);
	SAH(DL);
	gpush(AX, aseg(0));
	CX = logic16(CX ^ CX);
	SCL(BH);
	mul_16(CX);
	cs8w(0x04A7, AL);
	cs8w(0x055F, AL);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, cs16(0x054A), 0);
	AX = shl16(AX);
	AX = add16(AX, cs16(0x0575), 0);
	DI = AX;
	DI = ssr16(DI);
	AX = gpop()->v;
	SCL(BL);
	mul_16(CX);
	cs8w(0x04A6, AL);
	cs8w(0x055E, AL);
	SCL(AL);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, cs16(0x0548), 0);
	DI = add16(DI, AX, 0);
	SDL(CL);
	grow_row(); return;
}

/* 4298 */
static void g4298(void)
{
	AX = add16(AX, cs16(0x0542), 0);
	mul_16(cs16(0x0560));
	SAL(AH);
	SAH(DL);
	gpush(AX, aseg(0));
	CX = logic16(CX ^ CX);
	SCL(BH);
	mul_16(CX);
	cs8w(0x04A7, AL);
	cs8w(0x055F, AL);
	SAL(AH);
	SAH(DL);
	AX = neg16(AX);
	AX = add16(AX, cs16(0x054A), 0);
	AX = shl16(AX);
	AX = add16(AX, cs16(0x0575), 0);
	DI = AX;
	DI = ssr16(DI);
	AX = gpop()->v;
	SCL(BL);
	mul_16(CX);
	cs8w(0x04A6, AL);
	cs8w(0x055E, AL);
	SCL(AL);
	SAL(AH);
	SAH(DL);
	AX = neg16(AX);
	AX = add16(AX, cs16(0x0548), 0);
	DI = add16(DI, AX, 0);
	SDL(CL);
	grow_row(); return;
}

/* 4424 */
static void g4424(void)
{
	AX = add16(AX, cs16(0x0542), 0);
	mul_16(cs16(0x0560));
	SAL(AH);
	SAH(DL);
	gpush(AX, aseg(0));
	CX = logic16(CX ^ CX);
	SCL(BH);
	mul_16(CX);
	cs8w(0x04A7, AL);
	CX = cs16(0x0554);
	SAL(add8(AL, CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0559, CH);
	cs8w(0x055F, AL);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, cs16(0x054A), 0);
	cs16w(0x0550, AX);
	DI = AX;
	AX = gpop()->v;
	CX = logic16(CX ^ CX);
	SCL(BL);
	mul_16(CX);
	cs8w(0x04A6, AL);
	cs8w(0x055E, AL);
	SCL(AL);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, cs16(0x0548), 0);
	cs16w(0x054E, AX);
	BP = AX;
	cs16w(0x0565, 0);
	cs16w(0x0567, 0);
	cs8w(0x0564, 0);
	sub16(AX, cs16(0x057B), 0);
	if (!Fz && Fs == Fo) goto L4513;
	AX = cs16(0x0550);
	AX = sub16(AX, cs16(0x0579), 0);
	if (Fs == Fo) goto L450E;
	AX = logic16(AX | AX);
	if (!Fs) goto L44AE;
	AX = neg16(AX);
L44AE:
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(sub8(AL, cs8(0x04A7), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = logic16(CX ^ CX);
	SCL(BH);
	div16(&DX, &AX, CX);
	DX = logic16(DX | DX);
	if (Fz) goto L44CC;
	AX = inc16(AX);
L44CC:
	gpush(AX, aseg(0));
	mul_16(CX);
	cs8w(0x04A7, add8(cs8(0x04A7), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x0567, add16(cs16(0x0567), AX, 0));
	cs16w(0x0550, add16(cs16(0x0550), AX, 0));
	AX = gpop()->v;
	CX = logic16(CX ^ CX);
	SCL(BL);
	mul_16(CX);
	cs8w(0x04A6, add8(cs8(0x04A6), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x054E, add16(cs16(0x054E), AX, 0));
	cs16w(0x0565, add16(cs16(0x0565), AX, 0));
	cs8w(0x0564, logic8(cs8(0x0564) | 2));
L450E:
	grow_row(); return;
L4513:
	return;
}

/* 4C0E */
static void g4C0E(void)
{
	AX = add16(AX, cs16(0x0542), 0);
	mul_16(cs16(0x0560));
	SAL(AH);
	SAH(DL);
	gpush(AX, aseg(0));
	CX = logic16(CX ^ CX);
	SCL(BH);
	mul_16(CX);
	cs8w(0x04A7, AL);
	CX = cs16(0x0554);
	SAL(add8(AL, CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0559, CH);
	cs8w(0x055F, AL);
	SAL(AH);
	SAH(DL);
	AX = neg16(AX);
	AX = add16(AX, cs16(0x054A), 0);
	cs16w(0x0550, AX);
	DI = AX;
	AX = gpop()->v;
	CX = logic16(CX ^ CX);
	SCL(BL);
	mul_16(CX);
	cs8w(0x04A6, AL);
	cs8w(0x055E, AL);
	SCL(AL);
	SAL(AH);
	SAH(DL);
	AX = neg16(AX);
	AX = add16(AX, cs16(0x0548), 0);
	cs16w(0x054E, AX);
	BP = AX;
	cs16w(0x0565, 0);
	cs16w(0x0567, 0);
	cs8w(0x0564, 0);
	sub16(AX, cs16(0x0577), 0);
	if (Fs != Fo) goto L4CF9;
	AX = cs16(0x054E);
	AX = sub16(AX, cs16(0x057B), 0);
	if (Fz || Fs != Fo) goto L4CF4;
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(sub8(AL, cs8(0x04A6), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = logic16(CX ^ CX);
	SCL(BL);
	div16(&DX, &AX, CX);
	DX = logic16(DX | DX);
	if (Fz) goto L4CB4;
	AX = inc16(AX);
L4CB4:
	gpush(AX, aseg(0));
	mul_16(CX);
	cs8w(0x04A6, add8(cs8(0x04A6), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x054E, sub16(cs16(0x054E), AX, 0));
	cs16w(0x0565, add16(cs16(0x0565), AX, 0));
	AX = gpop()->v;
	SCL(BH);
	mul_16(CX);
	cs8w(0x04A7, add8(cs8(0x04A7), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x0550, sub16(cs16(0x0550), AX, 0));
	cs16w(0x0567, add16(cs16(0x0567), AX, 0));
	cs8w(0x0564, logic8(cs8(0x0564) | 4));
L4CF4:
	grow_row();
L4CF9:
	return;
}

/* 5CC1 */
static void g5CC1(void)
{
	AX = add16(AX, cs16(0x0542), 0);
	mul_16(cs16(0x0560));
	SAL(AH);
	SAH(DL);
	gpush(AX, aseg(0));
	CX = logic16(CX ^ CX);
	SCL(BH);
	mul_16(CX);
	cs8w(0x04A7, AL);
	cs8w(0x055F, AL);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, cs16(0x054A), 0);
	AX = shl16(AX);
	AX = add16(AX, cs16(0x0575), 0);
	DI = AX;
	DI = ssr16(DI);
	AX = gpop()->v;
	SCL(BL);
	mul_16(CX);
	cs8w(0x04A6, AL);
	cs8w(0x055E, AL);
	SCL(AL);
	SAL(AH);
	SAH(DL);
	DX = cs16(0x0548);
	DX = sub16(DX, AX, 0);
	DI = add16(DI, DX, 0);
	SDL(CL);
	grow_row(); return;
}

/* 5E40 */
static void g5E40(void)
{
	AX = add16(AX, cs16(0x0542), 0);
	mul_16(cs16(0x0560));
	SAL(AH);
	SAH(DL);
	gpush(AX, aseg(0));
	CX = logic16(CX ^ CX);
	SCL(BH);
	mul_16(CX);
	cs8w(0x04A7, AL);
	cs8w(0x055F, AL);
	SAL(AH);
	SAH(DL);
	AX = neg16(AX);
	AX = add16(AX, cs16(0x054A), 0);
	AX = shl16(AX);
	AX = add16(AX, cs16(0x0575), 0);
	DI = AX;
	DI = ssr16(DI);
	AX = gpop()->v;
	SCL(BL);
	mul_16(CX);
	cs8w(0x04A6, AL);
	cs8w(0x055E, AL);
	SCL(AL);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, cs16(0x0548), 0);
	DI = add16(DI, AX, 0);
	SDL(CL);
	grow_row(); return;
}

/* 61F0 */
static void g61F0(void)
{
	AX = add16(AX, cs16(0x0542), 0);
	mul_16(cs16(0x0560));
	SAL(AH);
	SAH(DL);
	gpush(AX, aseg(0));
	CX = logic16(CX ^ CX);
	SCL(BH);
	mul_16(CX);
	cs8w(0x04A7, AL);
	CX = cs16(0x0554);
	SAL(add8(AL, CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0559, CH);
	cs8w(0x055F, AL);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, cs16(0x054A), 0);
	cs16w(0x0550, AX);
	DI = AX;
	AX = gpop()->v;
	CX = logic16(CX ^ CX);
	SCL(BL);
	mul_16(CX);
	cs8w(0x04A6, AL);
	cs8w(0x055E, AL);
	SCL(AL);
	SAL(AH);
	SAH(DL);
	DX = cs16(0x0548);
	DX = sub16(DX, AX, 0);
	AX = DX;
	cs16w(0x054E, AX);
	BP = AX;
	cs16w(0x0565, 0);
	cs16w(0x0567, 0);
	cs8w(0x0564, 0);
	sub16(AX, cs16(0x0577), 0);
	if (Fs == Fo) goto L626B;
	return;
L626B:
	AX = cs16(0x0550);
	AX = sub16(AX, cs16(0x0579), 0);
	if (Fs == Fo) goto L62DC;
	AX = logic16(AX | AX);
	if (!Fs) goto L627C;
	AX = neg16(AX);
L627C:
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(sub8(AL, cs8(0x04A7), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = logic16(CX ^ CX);
	SCL(BH);
	div16(&DX, &AX, CX);
	DX = logic16(DX | DX);
	if (Fz) goto L629A;
	AX = inc16(AX);
L629A:
	gpush(AX, aseg(0));
	mul_16(CX);
	cs8w(0x04A7, add8(cs8(0x04A7), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x0567, add16(cs16(0x0567), AX, 0));
	cs16w(0x0550, add16(cs16(0x0550), AX, 0));
	AX = gpop()->v;
	CX = logic16(CX ^ CX);
	SCL(BL);
	mul_16(CX);
	cs8w(0x04A6, add8(cs8(0x04A6), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x054E, sub16(cs16(0x054E), AX, 0));
	cs16w(0x0565, add16(cs16(0x0565), AX, 0));
	cs8w(0x0564, logic8(cs8(0x0564) | 2));
L62DC:
	grow_row(); return;
}

/* 696C */
static void g696C(void)
{
	AX = add16(AX, cs16(0x0542), 0);
	mul_16(cs16(0x0560));
	SAL(AH);
	SAH(DL);
	gpush(AX, aseg(0));
	CX = logic16(CX ^ CX);
	SCL(BH);
	mul_16(CX);
	cs8w(0x04A7, AL);
	CX = cs16(0x0554);
	SAL(add8(AL, CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0559, CH);
	cs8w(0x055F, AL);
	SAL(AH);
	SAH(DL);
	AX = neg16(AX);
	AX = add16(AX, cs16(0x054A), 0);
	cs16w(0x0550, AX);
	DI = AX;
	AX = gpop()->v;
	CX = logic16(CX ^ CX);
	SCL(BL);
	mul_16(CX);
	cs8w(0x04A6, AL);
	cs8w(0x055E, AL);
	SCL(AL);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, cs16(0x0548), 0);
	cs16w(0x054E, AX);
	BP = AX;
	cs16w(0x0565, 0);
	cs16w(0x0567, 0);
	cs8w(0x0564, 0);
	grow_row(); return;
}

/* the line routines: a run's source pixels along the rotated row, each a block */

/* 4172 */
static void g4172(void)
{
	CX = cs16(0x0554);
	SAL(cs8(0x04A7));
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0559, CH);
	CX = cs16(0x055A);
	SDH(DL);
	SCH(logic8(CH | CH));
	if (Fz) goto L419F;
L4193:
	SDH(add8(DH, BL, 0));
	SCL(add8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	SCH(sub8(CH, 0, Fc));
	if (!Fz) goto L4193;
L419F:
	SCH(AL);
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L41D9;
L41A9:
	SAL(rb(DS, SI));
L41AB:
	BP = CX;
	SCH(logic8(CH ^ CH));
	REP_STOSB();
	CX = BP;
	DI = add16(DI, cs16(0x057F), 0);
	SCH(logic8(CH ^ CH));
	DI = sub16(DI, CX, 0);
	CX = BP;
L41BE:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L41C5;
	SCL(dec8(CL));
	DI = inc16(DI);
L41C5:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L41BE;
L41C9:
	SDH(add8(DH, BL, 0));
	SCL(add8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L41C9;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz) goto L41AB;
L41D9:
	BP = CX;
	CX = cs16(0x0554);
L41E0:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L41FD;
	SCH(logic8(CH | CH));
	if (Fz) goto L41E0;
	cs8w(0x0559, CH);
	CX = BP;
	goto L41A9;
L41FD:
	return;
}

/* 41FE */
static void g41FE(void)
{
	CX = cs16(0x0552);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0558, CH);
	CX = cs16(0x055A);
	SAH(cs8(0x04A7));
	{ uint16_t x_ = CL; SCL(CH); SCH(x_); }
	SDH(DL);
	SCH(logic8(CH | CH));
	if (Fz) goto L422E;
L4222:
	SAH(sub8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(sub8(DH, BL, 0));
	SCH(sub8(CH, 0, Fc));
	if (!Fz) goto L4222;
L422E:
	SCH(cs8(0x04A7));
	BP = cs16(0x057F);
	SAL(rb(DS, SI));
	sub8(cs8(0x0558), 0, 0);
	if (Fz) goto L426E;
L4242:
	SAL(rb(DS, SI));
L4244:
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
L4246:
	wb(ES, DI, AL);
	DI = sub16(DI, BP, 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L4246;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = inc16(DI);
L4252:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L425A;
	SCL(inc8(CL));
	DI = add16(DI, BP, 0);
L425A:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L4252;
L425E:
	SAH(add8(AH, BH, 0));
	SCL(sub8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L425E;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L4244;
L426E:
	BP = CX;
	CX = cs16(0x0552);
L4275:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L4297;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L4275;
	cs8w(0x0558, CH);
	CX = BP;
	BP = cs16(0x057F);
	goto L4242;
L4297:
	return;
}

/* 42EF */
static void g42EF(void)
{
	CX = cs16(0x0554);
	SAL(cs8(0x04A7));
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0559, CH);
	SAH(cs8(0x04A7));
	SCH(AH);
	SDL(cs8(0x04A6));
	SDH(DL);
	SCL(cs8(0x055A));
	SAL(cs8(0x055B));
	SAL(logic8(AL | AL));
	if (Fz) goto L432B;
L4320:
	SDH(sub8(DH, BL, 0));
	SCL(add8(CL, 0, Fc));
	SAH(sub8(AH, BH, 0));
	SAL(sub8(AL, 0, Fc));
	if (!Fz && Fs == Fo) goto L4320;
L432B:
	SCH(AL);
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L4365;
L4335:
	SAL(rb(DS, SI));
L4337:
	BP = CX;
	SCH(logic8(CH ^ CH));
	REP_STOSB();
	CX = BP;
	DI = sub16(DI, cs16(0x057F), 0);
	SCH(logic8(CH ^ CH));
	DI = sub16(DI, CX, 0);
	CX = BP;
L434A:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L4351;
	SCL(inc8(CL));
	DI = dec16(DI);
L4351:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L434A;
L4355:
	SDH(add8(DH, BL, 0));
	SCL(sub8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L4355;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz) goto L4337;
L4365:
	BP = CX;
	CX = cs16(0x0554);
L436C:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L4389;
	SCH(logic8(CH | CH));
	if (Fz) goto L436C;
	cs8w(0x0559, CH);
	CX = BP;
	goto L4335;
L4389:
	return;
}

/* 438A */
static void g438A(void)
{
	CX = cs16(0x0552);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0558, CH);
	CX = cs16(0x055A);
	SAH(cs8(0x04A7));
	{ uint16_t x_ = CL; SCL(CH); SCH(x_); }
	SDH(DL);
	SCH(logic8(CH | CH));
	if (Fz) goto L43BA;
L43AE:
	SAH(add8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	SCH(sub8(CH, 0, Fc));
	if (!Fz && Fs == Fo) goto L43AE;
L43BA:
	SCH(cs8(0x04A7));
	BP = cs16(0x057F);
	SAL(rb(DS, SI));
	sub8(cs8(0x0558), 0, 0);
	if (Fz) goto L43FA;
L43CE:
	SAL(rb(DS, SI));
L43D0:
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
L43D2:
	wb(ES, DI, AL);
	DI = sub16(DI, BP, 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L43D2;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = dec16(DI);
L43DE:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L43E6;
	SCL(dec8(CL));
	DI = sub16(DI, BP, 0);
L43E6:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L43DE;
L43EA:
	SAH(add8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L43EA;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L43D0;
L43FA:
	BP = CX;
	CX = cs16(0x0552);
L4401:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L4423;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L4401;
	cs8w(0x0558, CH);
	CX = BP;
	BP = cs16(0x057F);
	goto L43CE;
L4423:
	return;
}

/* 4514 */
static void g4514(void)
{
	goto L4514;
L41A1:
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L41D9;
L41A9:
	SAL(rb(DS, SI));
L41AB:
	BP = CX;
	SCH(logic8(CH ^ CH));
	REP_STOSB();
	CX = BP;
	DI = add16(DI, cs16(0x057F), 0);
	SCH(logic8(CH ^ CH));
	DI = sub16(DI, CX, 0);
	CX = BP;
L41BE:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L41C5;
	SCL(dec8(CL));
	DI = inc16(DI);
L41C5:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L41BE;
L41C9:
	SDH(add8(DH, BL, 0));
	SCL(add8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L41C9;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz) goto L41AB;
L41D9:
	BP = CX;
	CX = cs16(0x0554);
L41E0:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L41FD;
	SCH(logic8(CH | CH));
	if (Fz) goto L41E0;
	cs8w(0x0559, CH);
	CX = BP;
	goto L41A9;
L41FD:
	return;
L4514:
	AX = logic16(AX ^ AX);
	SAL(cs8(0x055A));
	SCH(cs8(0x055B));
	DX = logic16(DX ^ DX);
	SCH(logic8(CH | CH));
	if (Fz) goto L4531;
L4525:
	SDL(add8(DL, BL, 0));
	AX = add16(AX, 0, Fc);
	SDH(add8(DH, BH, 0));
	SCH(sub8(CH, 0, Fc));
	if (!Fz && Fs == Fo) goto L4525;
L4531:
	AX = inc16(AX);
	cs16w(0x055C, AX);
	DX = AX;
	AX = cs16(0x054E);
	AX = add16(AX, DX, 0);
	AX = sub16(AX, cs16(0x0577), 0);
	if (Fs == Fo) goto L45A7;
	AX = logic16(AX | AX);
	if (!Fs) goto L454E;
	AX = neg16(AX);
L454E:
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(sub8(AL, cs8(0x04A6), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = logic16(CX ^ CX);
	SCL(BL);
	div16(&DX, &AX, CX);
	DX = logic16(DX | DX);
	if (Fz) goto L456C;
	AX = inc16(AX);
L456C:
	gpush(AX, aseg(0));
	mul_16(CX);
	cs8w(0x04A6, add8(cs8(0x04A6), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x054E, add16(cs16(0x054E), AX, 0));
	AX = gpop()->v;
	SCL(BH);
	mul_16(CX);
	cs8w(0x04A7, add8(cs8(0x04A7), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x0550, add16(cs16(0x0550), AX, 0));
	cs16w(0x0567, add16(cs16(0x0567), AX, 0));
	cs8w(0x0564, logic8(cs8(0x0564) | 1));
L45A7:
	AX = cs16(0x057B);
	AX = inc16(AX);
	AX = sub16(AX, cs16(0x054E), 0);
	if (!Fz && Fs == Fo) goto L45B4;
L45B3:
	return;
L45B4:
	cs16w(0x056F, AX);
	AX = cs16(0x0569);
	mul_16(cs16(0x0552));
	SAL(add8(AL, cs8(0x055E), 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, BP, 0);
	AX = add16(AX, cs16(0x055C), 0);
	sub16(AX, cs16(0x0577), 0);
	if (Fs != Fo) goto L45B3;
	sub16(AX, cs16(0x057B), 0);
	if (Fz || Fs != Fo) goto L45EB;
	cs8w(0x0564, logic8(cs8(0x0564) | 4));
L45EB:
	AX = cs16(0x057D);
	AX = inc16(AX);
	AX = sub16(AX, cs16(0x0550), 0);
	cs16w(0x0571, AX);
	if (Fz || Fs != Fo) goto L4660;
	AX = cs16(0x0569);
	mul_16(cs16(0x0554));
	SAL(add8(AL, cs8(0x055F), 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, DI, 0);
	sub16(AX, cs16(0x0579), 0);
	if (Fs != Fo) goto L4660;
	sub16(AX, cs16(0x057D), 0);
	if (Fz || Fs != Fo) goto L4629;
	cs8w(0x0564, logic8(cs8(0x0564) | 8));
L4629:
	logic8(cs8(0x0564) & 3);
	if (Fz) goto L468A;
	AX = cs16(0x0567);
	AX = logic16(AX | AX);
	if (Fz) goto L468A;
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(cs8(0x04A7));
	SAL(sub8(AL, cs8(0x055F), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = cs16(0x0554);
	div16(&DX, &AX, CX);
	SI = add16(SI, AX, 0);
	cs16w(0x0569, sub16(cs16(0x0569), AX, 0));
	if (!Fz && Fs == Fo) goto L4661;
L4660:
	return;
L4661:
	mul_16(CX);
	cs8w(0x055F, add8(cs8(0x055F), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	SAL(AH);
	SAH(DL);
	SAL(add8(AL, CH, 0));
	SAH(add8(AH, 0, Fc));
	AX = sub16(AX, cs16(0x0567), 0);
	cs8w(0x0559, AL);
	goto L469C;
L468A:
	CX = cs16(0x0554);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0559, CH);
L469C:
	AX = cs16(0x0550);
	AX = shl16(AX);
	AX = add16(AX, cs16(0x0575), 0);
	DI = AX;
	DI = ssr16(DI);
	DI = add16(DI, cs16(0x054E), 0);
	SAH(cs8(0x04A7));
	SCH(AH);
	SDL(cs8(0x04A6));
	SDH(DL);
	SCL(cs8(0x055A));
	SAL(cs8(0x055B));
	SAL(logic8(AL | AL));
	if (Fz) goto L46D7;
L46CC:
	SDH(add8(DH, BL, 0));
	SCL(add8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	SAL(sub8(AL, 0, Fc));
	if (!Fz && Fs == Fo) goto L46CC;
L46D7:
	gpush(CX, aseg(0));
	SCH(logic8(CH ^ CH));
	cs16w(0x056F, sub16(cs16(0x056F), CX, 0));
	CX = gpop()->v;
	if (Fz || Fs != Fo) goto L47F7;
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L4745;
L46ED:
	SAL(rb(DS, SI));
L46EF:
	gpush(DI, aseg(0));
	gpush(DX, aseg(0));
	gpush(CX, aseg(0));
	SCH(logic8(CH ^ CH));
	DX = cs16(0x0577);
	DX = sub16(DX, cs16(0x054E), 0);
	if (Fz || Fs != Fo) goto L476D;
	CX = sub16(CX, DX, 0);
	if (Fz || Fs != Fo) goto L4708;
	DI = add16(DI, DX, 0);
	REP_STOSB();
L4708:
	CX = gpop()->v;
	DX = gpop()->v;
	DI = gpop()->v;
	DI = add16(DI, cs16(0x057F), 0);
L4710:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L471C;
	SCL(dec8(CL));
	DI = inc16(DI);
	cs16w(0x054E, inc16(cs16(0x054E)));
L471C:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L4710;
L4720:
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L472B;
	cs16w(0x056F, dec16(cs16(0x056F)));
	SCL(inc8(CL));
L472B:
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L4720;
	cs16w(0x0571, dec16(cs16(0x0571)));
	if (Fz || Fs != Fo) goto L4769;
	sub16(cs16(0x056F), 0, 0);
	if (Fz || Fs != Fo) goto L476A;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz && Fs == Fo) goto L46EF;
L4745:
	BP = CX;
	CX = cs16(0x0554);
L474C:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L4769;
	SCH(logic8(CH | CH));
	if (Fz) goto L474C;
	cs8w(0x0559, CH);
	CX = BP;
	goto L46ED;
L4769:
	return;
L476A:
	goto L47F2;
L476D:
	CX = gpop()->v;
	DX = gpop()->v;
	DI = gpop()->v;
	logic8(cs8(0x0564) & 0xC);
	if (Fz) goto L41A1;
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L4745;
L4783:
	SAL(rb(DS, SI));
L4785:
	BP = CX;
	SCH(logic8(CH ^ CH));
	REP_STOSB();
	CX = BP;
	DI = add16(DI, cs16(0x057F), 0);
	SCH(logic8(CH ^ CH));
	DI = sub16(DI, CX, 0);
	CX = BP;
L4798:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L47A4;
	SCL(dec8(CL));
	DI = inc16(DI);
	cs16w(0x054E, inc16(cs16(0x054E)));
L47A4:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L4798;
L47A8:
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L47B3;
	cs16w(0x056F, dec16(cs16(0x056F)));
	SCL(inc8(CL));
L47B3:
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L47A8;
	cs16w(0x0571, dec16(cs16(0x0571)));
	if (Fz || Fs != Fo) goto L47F1;
	sub16(cs16(0x056F), 0, 0);
	if (Fz || Fs != Fo) goto L476A;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz && Fs == Fo) goto L4785;
	BP = CX;
	CX = cs16(0x0554);
L47D4:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L47F1;
	SCH(logic8(CH | CH));
	if (Fz) goto L47D4;
	cs8w(0x0559, CH);
	CX = BP;
	goto L4783;
L47F1:
	return;
L47F2:
	cs8w(0x0559, dec8(cs8(0x0559)));
L47F7:
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L4852;
L47FF:
	SAL(rb(DS, SI));
L4801:
	gpush(DI, aseg(0));
	gpush(CX, aseg(0));
	SCH(logic8(CH ^ CH));
	BP = cs16(0x054E);
	BP = add16(BP, CX, 0);
	Fc = 1;
	BP = sub16(BP, cs16(0x057B), Fc);
	if (Fz || Fs != Fo) goto L4816;
	CX = sub16(CX, BP, 0);
L4816:
	REP_STOSB();
	CX = gpop()->v;
	DI = gpop()->v;
	DI = add16(DI, cs16(0x057F), 0);
L481F:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L4837;
	SCL(dec8(CL));
	DI = inc16(DI);
	cs16w(0x054E, inc16(cs16(0x054E)));
	BP = cs16(0x054E);
	sub16(BP, cs16(0x057B), 0);
	if (!Fz && Fs == Fo) goto L4876;
L4837:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L481F;
L483B:
	SDH(add8(DH, BL, 0));
	SCL(add8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L483B;
	cs16w(0x0571, dec16(cs16(0x0571)));
	if (Fz || Fs != Fo) goto L4876;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz && Fs == Fo) goto L4801;
L4852:
	BP = CX;
	CX = cs16(0x0554);
L4859:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L4876;
	SCH(logic8(CH | CH));
	if (Fz) goto L4859;
	cs8w(0x0559, CH);
	CX = BP;
	goto L47FF;
L4876:
	return;
}

/* 4877 */
static void g4877(void)
{
	goto L4877;
L4233:
	BP = cs16(0x057F);
	SAL(rb(DS, SI));
	sub8(cs8(0x0558), 0, 0);
	if (Fz) goto L426E;
L4242:
	SAL(rb(DS, SI));
L4244:
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
L4246:
	wb(ES, DI, AL);
	DI = sub16(DI, BP, 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L4246;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = inc16(DI);
L4252:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L425A;
	SCL(inc8(CL));
	DI = add16(DI, BP, 0);
L425A:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L4252;
L425E:
	SAH(add8(AH, BH, 0));
	SCL(sub8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L425E;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L4244;
L426E:
	BP = CX;
	CX = cs16(0x0552);
L4275:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L4297;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L4275;
	cs8w(0x0558, CH);
	CX = BP;
	BP = cs16(0x057F);
	goto L4242;
L4297:
	return;
L4877:
	AX = logic16(AX ^ AX);
	SAL(cs8(0x055B));
	SCH(cs8(0x055A));
	DX = logic16(DX ^ DX);
	SCH(logic8(CH | CH));
	if (Fz) goto L4894;
L4888:
	SDH(sub8(DH, BH, 0));
	AX = add16(AX, 0, Fc);
	SDL(sub8(DL, BL, 0));
	SCH(sub8(CH, 0, Fc));
	if (!Fz && Fs == Fo) goto L4888;
L4894:
	AX = inc16(AX);
	cs16w(0x055C, AX);
	AX = cs16(0x054E);
	AX = sub16(AX, cs16(0x0577), 0);
	if (Fs == Fo) goto L4906;
	AX = logic16(AX | AX);
	if (!Fs) goto L48AD;
	AX = neg16(AX);
L48AD:
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(sub8(AL, cs8(0x04A6), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = logic16(CX ^ CX);
	SCL(BL);
	div16(&DX, &AX, CX);
	DX = logic16(DX | DX);
	if (Fz) goto L48CB;
	AX = inc16(AX);
L48CB:
	gpush(AX, aseg(0));
	mul_16(CX);
	cs8w(0x04A6, add8(cs8(0x04A6), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x054E, add16(cs16(0x054E), AX, 0));
	cs16w(0x0565, add16(cs16(0x0565), AX, 0));
	AX = gpop()->v;
	SCL(BH);
	mul_16(CX);
	cs8w(0x04A7, add8(cs8(0x04A7), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x0550, add16(cs16(0x0550), AX, 0));
	cs8w(0x0564, logic8(cs8(0x0564) | 1));
L4906:
	AX = cs16(0x057B);
	AX = inc16(AX);
	AX = sub16(AX, cs16(0x054E), 0);
	if (!Fz && Fs == Fo) goto L4913;
L4912:
	return;
L4913:
	cs16w(0x056F, AX);
	AX = cs16(0x0569);
	mul_16(cs16(0x0552));
	SAL(add8(AL, cs8(0x055E), 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, BP, 0);
	sub16(AX, cs16(0x0577), 0);
	if (Fs != Fo) goto L4912;
	sub16(AX, cs16(0x057B), 0);
	if (Fz || Fs != Fo) goto L4945;
	cs8w(0x0564, logic8(cs8(0x0564) | 4));
L4945:
	AX = cs16(0x057D);
	AX = inc16(AX);
	AX = sub16(AX, cs16(0x0550), 0);
	cs16w(0x0571, AX);
	if (!Fz && Fs == Fo) goto L495E;
	AX = add16(AX, cs16(0x055C), 0);
	if (Fz || Fs != Fo) goto L49BF;
	if (!Fz && Fs == Fo) goto L4986;
L495E:
	AX = cs16(0x0569);
	mul_16(cs16(0x0554));
	SAL(add8(AL, cs8(0x055F), 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, DI, 0);
	sub16(AX, cs16(0x0579), 0);
	if (Fs != Fo) goto L49BF;
	sub16(AX, cs16(0x057D), 0);
	if (Fs != Fo) goto L498C;
L4986:
	cs8w(0x0564, logic8(cs8(0x0564) | 8));
L498C:
	logic8(cs8(0x0564) & 3);
	if (Fz) goto L49E9;
	AX = cs16(0x0565);
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(cs8(0x04A6));
	SAL(sub8(AL, cs8(0x055E), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = cs16(0x0552);
	div16(&DX, &AX, CX);
	SI = add16(SI, AX, 0);
	cs16w(0x0569, sub16(cs16(0x0569), AX, 0));
	if (!Fz && Fs == Fo) goto L49C0;
L49BF:
	return;
L49C0:
	mul_16(CX);
	cs8w(0x055E, add8(cs8(0x055E), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	SAL(AH);
	SAH(DL);
	SAL(add8(AL, CH, 0));
	SAH(add8(AH, 0, Fc));
	AX = sub16(AX, cs16(0x0565), 0);
	cs8w(0x0558, AL);
	goto L49FB;
L49E9:
	CX = cs16(0x0552);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0558, CH);
L49FB:
	AX = cs16(0x0550);
	AX = shl16(AX);
	AX = add16(AX, cs16(0x0575), 0);
	DI = AX;
	DI = ssr16(DI);
	DI = add16(DI, cs16(0x054E), 0);
	SAH(cs8(0x04A7));
	SCH(AH);
	SDL(cs8(0x04A6));
	SDH(DL);
	SCL(cs8(0x055B));
	SAL(cs8(0x055A));
	SAL(logic8(AL | AL));
	if (Fz) goto L4A36;
L4A2B:
	SAH(sub8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(sub8(DH, BL, 0));
	SAL(sub8(AL, 0, Fc));
	if (!Fz && Fs == Fo) goto L4A2B;
L4A36:
	BP = cs16(0x0550);
	sub16(BP, cs16(0x057D), 0);
	if (Fs != Fo) goto L4A6D;
	if (Fz) goto L4A6A;
	BP = sub16(BP, cs16(0x057D), 0);
	SAL(CH);
	SCH(logic8(CH ^ CH));
	CX = sub16(CX, BP, 0);
	SCH(AL);
	if (!Fz && Fs == Fo) goto L4A54;
	return;
L4A54:
	BP = cs16(0x057D);
	BP = shl16(BP);
	BP = add16(BP, cs16(0x0575), 0);
	DI = BP;
	DI = ssr16(DI);
	DI = add16(DI, cs16(0x054E), 0);
L4A6A:
	goto L4BA9;
L4A6D:
	gpush(CX, aseg(0));
	SCH(logic8(CH ^ CH));
	CX = dec16(CX);
	BP = sub16(BP, CX, 0);
	CX = gpop()->v;
	sub16(BP, cs16(0x0579), 0);
	if (Fs != Fo) goto L4A7E;
L4A7B:
	goto L4B13;
L4A7E:
	sub8(cs8(0x0558), 0, 0);
	if (Fz) goto L4AEC;
L4A86:
	SAL(rb(DS, SI));
L4A88:
	sub16(BP, cs16(0x0579), 0);
	if (Fs == Fo) goto L4A7B;
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
	gpush(DX, aseg(0));
	DX = BP;
	DX = sub16(DX, cs16(0x0579), 0);
	SCH(logic8(CH ^ CH));
	CX = add16(CX, DX, 0);
	DX = gpop()->v;
L4A9E:
	wb(ES, DI, AL);
	DI = sub16(DI, cs16(0x057F), 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L4A9E;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = inc16(DI);
	cs16w(0x054E, inc16(cs16(0x054E)));
L4AB2:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L4AC2;
	SCL(inc8(CL));
	DI = add16(DI, cs16(0x057F), 0);
	cs16w(0x0571, dec16(cs16(0x0571)));
L4AC2:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L4AB2;
L4AC6:
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L4ACD;
	BP = inc16(BP);
	SCL(dec8(CL));
L4ACD:
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L4AC6;
	cs16w(0x056F, dec16(cs16(0x056F)));
	if (Fz) goto L4B10;
	gpush(AX, aseg(0));
	AX = cs16(0x054E);
	sub16(AX, cs16(0x057B), 0);
	AX = gpop()->v;
	if (!Fz && Fs == Fo) goto L4B10;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L4A88;
L4AEC:
	gpush(CX, aseg(0));
	CX = cs16(0x0552);
L4AF2:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L4B0F;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L4AF2;
	cs8w(0x0558, CH);
	CX = gpop()->v;
	goto L4A86;
L4B0F:
	CX = gpop()->v;
L4B10:
	goto L4C0D;
L4B13:
	logic8(cs8(0x0564) & 0xC);
	if (Fz) goto L4233;
	BP = cs16(0x057F);
	sub8(cs8(0x0558), 0, 0);
	if (Fz) goto L4B72;
L4B2B:
	SAL(rb(DS, SI));
L4B2D:
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
L4B2F:
	wb(ES, DI, AL);
	DI = sub16(DI, BP, 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L4B2F;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = inc16(DI);
L4B3B:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L4B4A;
	cs16w(0x0571, dec16(cs16(0x0571)));
	if (Fz || Fs != Fo) goto L4B4A;
	SCL(inc8(CL));
	DI = add16(DI, BP, 0);
L4B4A:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L4B3B;
L4B4E:
	SAH(add8(AH, BH, 0));
	SCL(sub8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L4B4E;
	cs16w(0x054E, inc16(cs16(0x054E)));
	cs16w(0x056F, dec16(cs16(0x056F)));
	if (Fz) goto L4B9C;
	sub16(cs16(0x0571), 0, 0);
	if (Fz || Fs != Fo) goto L4B9C;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L4B2D;
L4B72:
	BP = CX;
	CX = cs16(0x0552);
L4B79:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L4B9B;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L4B79;
	cs8w(0x0558, CH);
	CX = BP;
	BP = cs16(0x057F);
	goto L4B2B;
L4B9B:
	return;
L4B9C:
	logic8(cs8(0x0564) & 8);
	if (Fz) goto L4C0D;
	cs8w(0x0558, dec8(cs8(0x0558)));
L4BA9:
	BP = cs16(0x054E);
	sub16(BP, cs16(0x057B), 0);
	if (!Fz && Fs == Fo) goto L4C0D;
	sub8(cs8(0x0558), 0, 0);
	if (Fz || Fs != Fo) goto L4BEA;
L4BBD:
	SAL(rb(DS, SI));
L4BBF:
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
L4BC1:
	wb(ES, DI, AL);
	DI = sub16(DI, cs16(0x057F), 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L4BC1;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = inc16(DI);
	BP = inc16(BP);
	sub16(BP, cs16(0x057B), 0);
	if (!Fz && Fs == Fo) goto L4C0D;
L4BD8:
	SAH(add8(AH, BH, 0));
	SCL(sub8(CL, 0, Fc));
	if (Fz || Fs != Fo) goto L4C0D;
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L4BD8;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L4BBF;
L4BEA:
	gpush(CX, aseg(0));
	CX = cs16(0x0552);
L4BF0:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L4C0C;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L4BF0;
	cs8w(0x0558, CH);
	CX = gpop()->v;
	goto L4BBD;
L4C0C:
	CX = gpop()->v;
L4C0D:
	return;
}

/* 4CFA */
static void g4CFA(void)
{
	goto L4CFA;
L432D:
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L4365;
L4335:
	SAL(rb(DS, SI));
L4337:
	BP = CX;
	SCH(logic8(CH ^ CH));
	REP_STOSB();
	CX = BP;
	DI = sub16(DI, cs16(0x057F), 0);
	SCH(logic8(CH ^ CH));
	DI = sub16(DI, CX, 0);
	CX = BP;
L434A:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L4351;
	SCL(inc8(CL));
	DI = dec16(DI);
L4351:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L434A;
L4355:
	SDH(add8(DH, BL, 0));
	SCL(sub8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L4355;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz) goto L4337;
L4365:
	BP = CX;
	CX = cs16(0x0554);
L436C:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L4389;
	SCH(logic8(CH | CH));
	if (Fz) goto L436C;
	cs8w(0x0559, CH);
	CX = BP;
	goto L4335;
L4389:
	return;
L4CFA:
	AX = logic16(AX ^ AX);
	SAL(cs8(0x055A));
	SCH(cs8(0x055B));
	DX = logic16(DX ^ DX);
	SCH(logic8(CH | CH));
	if (Fz) goto L4D17;
L4D0B:
	SDL(sub8(DL, BL, 0));
	AX = add16(AX, 0, Fc);
	SDH(sub8(DH, BH, 0));
	SCH(sub8(CH, 0, Fc));
	if (!Fz && Fs == Fo) goto L4D0B;
L4D17:
	AX = inc16(AX);
	cs16w(0x055C, AX);
	AX = cs16(0x0550);
	AX = sub16(AX, cs16(0x057D), 0);
	if (Fz || Fs != Fo) goto L4D82;
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(sub8(AL, cs8(0x04A7), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = logic16(CX ^ CX);
	SCL(BH);
	div16(&DX, &AX, CX);
	DX = logic16(DX | DX);
	if (Fz) goto L4D45;
	AX = inc16(AX);
L4D45:
	gpush(AX, aseg(0));
	mul_16(CX);
	cs8w(0x04A7, add8(cs8(0x04A7), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x0567, add16(cs16(0x0567), AX, 0));
	cs16w(0x0550, sub16(cs16(0x0550), AX, 0));
	AX = gpop()->v;
	CX = logic16(CX ^ CX);
	SCL(BL);
	mul_16(CX);
	cs8w(0x04A6, add8(cs8(0x04A6), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x054E, sub16(cs16(0x054E), AX, 0));
	cs8w(0x0564, logic8(cs8(0x0564) | 8));
L4D82:
	AX = cs16(0x054E);
	AX = inc16(AX);
	AX = sub16(AX, cs16(0x0577), 0);
	if (!Fz && Fs == Fo) goto L4D96;
	AX = add16(AX, cs16(0x055C), 0);
	if (!Fz && Fs == Fo) goto L4DC5;
	return;
L4D96:
	cs16w(0x056F, AX);
	AX = cs16(0x0569);
	mul_16(cs16(0x0552));
	SAL(add8(AL, cs8(0x055E), 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	DX = BP;
	DX = sub16(DX, AX, 0);
	sub16(DX, cs16(0x057B), 0);
	if (Fz || Fs != Fo) goto L4DBE;
	return;
L4DBE:
	sub16(DX, cs16(0x0577), 0);
	if (Fs == Fo) goto L4DCB;
L4DC5:
	cs8w(0x0564, logic8(cs8(0x0564) | 1));
L4DCB:
	AX = cs16(0x0550);
	AX = inc16(AX);
	AX = sub16(AX, cs16(0x0579), 0);
	if (Fz || Fs != Fo) goto L4E42;
	cs16w(0x0571, AX);
	AX = cs16(0x0569);
	mul_16(cs16(0x0554));
	SAL(add8(AL, cs8(0x055F), 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	AX = neg16(AX);
	AX = add16(AX, DI, 0);
	sub16(AX, cs16(0x057D), 0);
	if (!Fz && Fs == Fo) goto L4E42;
	sub16(AX, cs16(0x0579), 0);
	if (Fs == Fo) goto L4E0B;
	cs8w(0x0564, logic8(cs8(0x0564) | 2));
L4E0B:
	logic8(cs8(0x0564) & 0xC);
	if (Fz) goto L4E6C;
	AX = cs16(0x0567);
	AX = logic16(AX | AX);
	if (Fz) goto L4E6C;
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(cs8(0x04A7));
	SAL(sub8(AL, cs8(0x055F), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = cs16(0x0554);
	div16(&DX, &AX, CX);
	SI = add16(SI, AX, 0);
	cs16w(0x0569, sub16(cs16(0x0569), AX, 0));
	if (!Fz && Fs == Fo) goto L4E43;
L4E42:
	return;
L4E43:
	mul_16(CX);
	cs8w(0x055F, add8(cs8(0x055F), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	SAL(AH);
	SAH(DL);
	SAL(add8(AL, CH, 0));
	SAH(add8(AH, 0, Fc));
	AX = sub16(AX, cs16(0x0567), 0);
	cs8w(0x0559, AL);
	goto L4E7E;
L4E6C:
	CX = cs16(0x0554);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0559, CH);
L4E7E:
	AX = cs16(0x0550);
	AX = shl16(AX);
	AX = add16(AX, cs16(0x0575), 0);
	DI = AX;
	DI = ssr16(DI);
	DI = add16(DI, cs16(0x054E), 0);
	SAH(cs8(0x04A7));
	SCH(AH);
	SDL(cs8(0x04A6));
	SDH(DL);
	SCL(cs8(0x055A));
	SAL(cs8(0x055B));
	SAL(logic8(AL | AL));
	if (Fz) goto L4EB9;
L4EAE:
	SDH(sub8(DH, BL, 0));
	SCL(add8(CL, 0, Fc));
	SAH(sub8(AH, BH, 0));
	SAL(sub8(AL, 0, Fc));
	if (!Fz && Fs == Fo) goto L4EAE;
L4EB9:
	logic8(cs8(0x0564) & 1);
	if (Fz) goto L4ED6;
	BP = cs16(0x054E);
	BP = sub16(BP, cs16(0x0577), 0);
	if (!Fz && Fs == Fo) goto L4ED6;
	BP = neg16(BP);
	DI = add16(DI, BP, 0);
	CX = sub16(CX, BP, 0);
	goto L4FE6;
L4ED6:
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L4F34;
L4EDE:
	SAL(rb(DS, SI));
L4EE0:
	gpush(DI, aseg(0));
	gpush(DX, aseg(0));
	gpush(CX, aseg(0));
	SCH(logic8(CH ^ CH));
	DX = cs16(0x057B);
	DX = inc16(DX);
	DX = sub16(DX, cs16(0x054E), 0);
	sub16(CX, DX, 0);
	if (Fz || Fs != Fo) goto L4F5C;
	CX = DX;
	REP_STOSB();
	CX = gpop()->v;
	DX = gpop()->v;
	DI = gpop()->v;
	DI = sub16(DI, cs16(0x057F), 0);
L4F00:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L4F11;
	SCL(inc8(CL));
	cs16w(0x054E, dec16(cs16(0x054E)));
	DI = dec16(DI);
	cs16w(0x056F, dec16(cs16(0x056F)));
L4F11:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L4F00;
L4F15:
	SDH(add8(DH, BL, 0));
	SCL(sub8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L4F15;
	cs16w(0x0571, dec16(cs16(0x0571)));
	if (Fz || Fs != Fo) goto L4F58;
	sub16(cs16(0x056F), 0, 0);
	if (Fz || Fs != Fo) goto L4F59;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz && Fs == Fo) goto L4EE0;
L4F34:
	BP = CX;
	CX = cs16(0x0554);
L4F3B:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L4F58;
	SCH(logic8(CH | CH));
	if (Fz) goto L4F3B;
	cs8w(0x0559, CH);
	CX = BP;
	goto L4EDE;
L4F58:
	return;
L4F59:
	goto L4FDF;
L4F5C:
	CX = gpop()->v;
	DX = gpop()->v;
	DI = gpop()->v;
	logic8(cs8(0x0564) & 3);
	if (Fz) goto L432D;
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L4F34;
L4F72:
	SAL(rb(DS, SI));
L4F74:
	BP = CX;
	SCH(logic8(CH ^ CH));
	REP_STOSB();
	CX = BP;
	DI = sub16(DI, cs16(0x057F), 0);
	SCH(logic8(CH ^ CH));
	DI = sub16(DI, CX, 0);
	CX = BP;
L4F87:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L4F95;
	cs16w(0x056F, dec16(cs16(0x056F)));
	if (Fz || Fs != Fo) goto L4F95;
	SCL(inc8(CL));
	DI = dec16(DI);
L4F95:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L4F87;
L4F99:
	SDH(add8(DH, BL, 0));
	SCL(sub8(CL, 0, Fc));
	if (Fz || Fs != Fo) goto L4FDE;
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L4F99;
	cs16w(0x0571, dec16(cs16(0x0571)));
	if (Fz || Fs != Fo) goto L4FDE;
	sub16(cs16(0x056F), 0, 0);
	if (Fz || Fs != Fo) goto L4FDF;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz && Fs == Fo) goto L4F74;
	BP = CX;
	CX = cs16(0x0554);
L4FC1:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L4FDE;
	SCH(logic8(CH | CH));
	if (Fz) goto L4FC1;
	cs8w(0x0559, CH);
	CX = BP;
	goto L4F72;
L4FDE:
	return;
L4FDF:
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (Fz || Fs != Fo) goto L5013;
L4FE6:
	sub8(CL, 0, 0);
	if (Fz || Fs != Fo) goto L4FDE;
	SAL(rb(DS, SI));
L4FED:
	gpush(DI, aseg(0));
	gpush(CX, aseg(0));
	SCH(logic8(CH ^ CH));
	REP_STOSB();
	CX = gpop()->v;
	DI = gpop()->v;
	DI = sub16(DI, cs16(0x057F), 0);
L4FFA:
	SDH(add8(DH, BL, 0));
	SCL(sub8(CL, 0, Fc));
	if (Fz || Fs != Fo) goto L5037;
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L4FFA;
	cs16w(0x0571, dec16(cs16(0x0571)));
	if (Fz || Fs != Fo) goto L5037;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz && Fs == Fo) goto L4FED;
L5013:
	BP = CX;
	CX = cs16(0x0554);
L501A:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L5037;
	SCH(logic8(CH | CH));
	if (Fz) goto L501A;
	cs8w(0x0559, CH);
	CX = BP;
	goto L4FE6;
L5037:
	return;
}

/* 5038 */
static void g5038(void)
{
	goto L5038;
L43BF:
	BP = cs16(0x057F);
	SAL(rb(DS, SI));
	sub8(cs8(0x0558), 0, 0);
	if (Fz) goto L43FA;
L43CE:
	SAL(rb(DS, SI));
L43D0:
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
L43D2:
	wb(ES, DI, AL);
	DI = sub16(DI, BP, 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L43D2;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = dec16(DI);
L43DE:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L43E6;
	SCL(dec8(CL));
	DI = sub16(DI, BP, 0);
L43E6:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L43DE;
L43EA:
	SAH(add8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L43EA;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L43D0;
L43FA:
	BP = CX;
	CX = cs16(0x0552);
L4401:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L4423;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L4401;
	cs8w(0x0558, CH);
	CX = BP;
	BP = cs16(0x057F);
	goto L43CE;
L4423:
	return;
L5038:
	AX = logic16(AX ^ AX);
	SAL(cs8(0x055B));
	SCH(cs8(0x055A));
	DX = logic16(DX ^ DX);
	SCH(logic8(CH | CH));
	if (Fz) goto L5055;
L5049:
	SDH(add8(DH, BH, 0));
	AX = add16(AX, 0, Fc);
	SDL(add8(DL, BL, 0));
	SCH(sub8(CH, 0, Fc));
	if (!Fz && Fs == Fo) goto L5049;
L5055:
	AX = inc16(AX);
	cs16w(0x055C, AX);
	DX = AX;
	AX = cs16(0x0550);
	AX = sub16(AX, cs16(0x057D), 0);
	if (Fz || Fs != Fo) goto L50C6;
	AX = sub16(AX, DX, 0);
	if (Fz || Fs != Fo) goto L50C6;
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(sub8(AL, cs8(0x04A7), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = logic16(CX ^ CX);
	SCL(BH);
	div16(&DX, &AX, CX);
	DX = logic16(DX | DX);
	if (Fz) goto L5089;
	AX = inc16(AX);
L5089:
	gpush(AX, aseg(0));
	mul_16(CX);
	cs8w(0x04A7, add8(cs8(0x04A7), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x0550, sub16(cs16(0x0550), AX, 0));
	AX = gpop()->v;
	CX = logic16(CX ^ CX);
	SCL(BL);
	mul_16(CX);
	cs8w(0x04A6, add8(cs8(0x04A6), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x054E, sub16(cs16(0x054E), AX, 0));
	cs16w(0x0565, add16(cs16(0x0565), AX, 0));
	cs8w(0x0564, logic8(cs8(0x0564) | 8));
L50C6:
	AX = cs16(0x054E);
	AX = inc16(AX);
	AX = sub16(AX, cs16(0x0577), 0);
	if (!Fz && Fs == Fo) goto L50D3;
L50D2:
	return;
L50D3:
	cs16w(0x056F, AX);
	AX = cs16(0x0569);
	mul_16(cs16(0x0552));
	SAL(add8(AL, cs8(0x055E), 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	AX = neg16(AX);
	AX = add16(AX, BP, 0);
	sub16(AX, cs16(0x057B), 0);
	if (!Fz && Fs == Fo) goto L50D2;
	sub16(AX, cs16(0x0577), 0);
	if (Fs == Fo) goto L5107;
	cs8w(0x0564, logic8(cs8(0x0564) | 1));
L5107:
	AX = cs16(0x0550);
	AX = inc16(AX);
	AX = sub16(AX, cs16(0x0579), 0);
	if (Fz || Fs != Fo) goto L50D2;
	cs16w(0x0571, AX);
	AX = cs16(0x0569);
	mul_16(cs16(0x0554));
	SAL(add8(AL, cs8(0x055F), 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, cs16(0x055C), 0);
	AX = neg16(AX);
	AX = add16(AX, DI, 0);
	sub16(AX, cs16(0x057D), 0);
	if (!Fz && Fs == Fo) goto L517F;
	sub16(AX, cs16(0x0579), 0);
	if (Fs == Fo) goto L514C;
	cs8w(0x0564, logic8(cs8(0x0564) | 2));
L514C:
	logic8(cs8(0x0564) & 0xC);
	if (Fz) goto L51A9;
	AX = cs16(0x0565);
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(cs8(0x04A6));
	SAL(sub8(AL, cs8(0x055E), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = cs16(0x0552);
	div16(&DX, &AX, CX);
	SI = add16(SI, AX, 0);
	cs16w(0x0569, sub16(cs16(0x0569), AX, 0));
	if (!Fz && Fs == Fo) goto L5180;
L517F:
	return;
L5180:
	mul_16(CX);
	cs8w(0x055E, add8(cs8(0x055E), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	SAL(AH);
	SAH(DL);
	SAL(add8(AL, CH, 0));
	SAH(add8(AH, 0, Fc));
	AX = sub16(AX, cs16(0x0565), 0);
	cs8w(0x0558, AL);
	goto L51BB;
L51A9:
	CX = cs16(0x0552);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0558, CH);
L51BB:
	AX = cs16(0x0550);
	AX = shl16(AX);
	AX = add16(AX, cs16(0x0575), 0);
	DI = AX;
	DI = ssr16(DI);
	DI = add16(DI, cs16(0x054E), 0);
	SCL(cs8(0x055B));
	SAL(cs8(0x055A));
	SAH(cs8(0x04A7));
	SCH(AH);
	SDL(cs8(0x04A6));
	SDH(DL);
	SAL(logic8(AL | AL));
	if (Fz) goto L51F6;
L51EB:
	SAH(add8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	SAL(sub8(AL, 0, Fc));
	if (!Fz && Fs == Fo) goto L51EB;
L51F6:
	logic8(cs8(0x0564) & 2);
	if (Fz) goto L520D;
	gpush(CX, aseg(0));
	SCH(logic8(CH ^ CH));
	CX = inc16(CX);
	cs16w(0x0571, sub16(cs16(0x0571), CX, 0));
	CX = gpop()->v;
	if (Fs != Fo) goto L535B;
L520D:
	BP = cs16(0x0550);
	sub16(BP, cs16(0x057D), 0);
	if (!Fz && Fs == Fo) goto L521C;
L5219:
	goto L52C1;
L521C:
	BP = cs16(0x057D);
	BP = shl16(BP);
	BP = add16(BP, cs16(0x0575), 0);
	DI = BP;
	DI = ssr16(DI);
	DI = add16(DI, cs16(0x054E), 0);
	BP = cs16(0x0550);
	sub8(cs8(0x0558), 0, 0);
	if (Fz) goto L529B;
L523F:
	SAL(rb(DS, SI));
L5241:
	sub16(BP, cs16(0x057D), 0);
	if (Fz || Fs != Fo) goto L5219;
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
	gpush(DX, aseg(0));
	DX = BP;
	DX = sub16(DX, cs16(0x057D), 0);
	SCH(logic8(CH ^ CH));
	CX = sub16(CX, DX, 0);
	DX = gpop()->v;
	if (Fz || Fs != Fo) goto L5265;
L5259:
	wb(ES, DI, AL);
	DI = sub16(DI, cs16(0x057F), 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L5259;
L5265:
	DI = gpop()->v;
	CX = gpop()->v;
	DI = dec16(DI);
L5268:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L5280;
	SCL(dec8(CL));
	cs16w(0x0571, dec16(cs16(0x0571)));
	BP = dec16(BP);
	sub16(BP, cs16(0x057D), 0);
	if (Fs == Fo) goto L5280;
	DI = sub16(DI, cs16(0x057F), 0);
L5280:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L5268;
L5284:
	SAH(add8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L5284;
	cs16w(0x056F, dec16(cs16(0x056F)));
	if (Fz) goto L52BE;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L5241;
L529B:
	gpush(CX, aseg(0));
	CX = cs16(0x0552);
L52A1:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L52BD;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L52A1;
	cs8w(0x0558, CH);
	CX = gpop()->v;
	goto L523F;
L52BD:
	CX = gpop()->v;
L52BE:
	goto L53D6;
L52C1:
	logic8(cs8(0x0564) & 3);
	if (Fz) goto L43BF;
	cs16w(0x0550, BP);
	BP = cs16(0x057F);
	sub8(cs8(0x0558), 0, 0);
	if (Fz) goto L5323;
L52DE:
	SAL(rb(DS, SI));
L52E0:
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
L52E2:
	wb(ES, DI, AL);
	DI = sub16(DI, BP, 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L52E2;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = dec16(DI);
L52EE:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L5300;
	cs16w(0x0571, dec16(cs16(0x0571)));
	SCL(dec8(CL));
	DI = sub16(DI, BP, 0);
	cs16w(0x0550, dec16(cs16(0x0550)));
L5300:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L52EE;
L5304:
	SAH(add8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L5304;
	cs16w(0x056F, dec16(cs16(0x056F)));
	if (Fz || Fs != Fo) goto L534C;
	sub16(cs16(0x0571), 0, 0);
	if (Fz || Fs != Fo) goto L534D;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L52E0;
L5323:
	BP = CX;
	CX = cs16(0x0552);
L532A:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L534C;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L532A;
	cs8w(0x0558, CH);
	CX = BP;
	BP = cs16(0x057F);
	goto L52DE;
L534C:
	return;
L534D:
	logic8(cs8(0x0564) & 2);
	if (!Fz) goto L5356;
	return;
L5356:
	cs8w(0x0558, dec8(cs8(0x0558)));
L535B:
	BP = cs16(0x0550);
	sub8(cs8(0x0558), 0, 0);
	if (Fz || Fs != Fo) goto L53B3;
L5368:
	SAL(rb(DS, SI));
L536A:
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
	gpush(BP, aseg(0));
L536D:
	sub16(BP, cs16(0x0579), 0);
	if (Fs != Fo) goto L5381;
	wb(ES, DI, AL);
	DI = sub16(DI, cs16(0x057F), 0);
	BP = dec16(BP);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L536D;
L5381:
	BP = gpop()->v;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = dec16(DI);
	cs16w(0x056F, dec16(cs16(0x056F)));
	if (Fz || Fs != Fo) goto L53D6;
L538C:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L539F;
	SCL(dec8(CL));
	DI = sub16(DI, cs16(0x057F), 0);
	BP = dec16(BP);
	sub16(BP, cs16(0x0579), 0);
	if (Fs != Fo) goto L53D6;
L539F:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L538C;
L53A3:
	SAH(add8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L53A3;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L536A;
L53B3:
	gpush(CX, aseg(0));
	CX = cs16(0x0552);
L53B9:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L53D5;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L53B9;
	cs8w(0x0558, CH);
	CX = gpop()->v;
	goto L5368;
L53D5:
	CX = gpop()->v;
L53D6:
	return;
}

/* 5D16 */
static void g5D16(void)
{
	CX = cs16(0x0554);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0559, CH);
	CX = cs16(0x055A);
	SAL(cs8(0x04A7));
	SAH(AL);
	SDH(DL);
	SCH(logic8(CH | CH));
	if (Fz) goto L5D45;
L5D39:
	SDH(sub8(DH, BL, 0));
	SCL(add8(CL, 0, Fc));
	SAH(sub8(AH, BH, 0));
	SCH(sub8(CH, 0, Fc));
	if (!Fz && Fs == Fo) goto L5D39;
L5D45:
	SCH(AL);
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L5D7F;
L5D4F:
	SAL(rb(DS, SI));
L5D51:
	BP = CX;
	SCH(logic8(CH ^ CH));
	REP_STOSB();
	CX = BP;
	SCH(logic8(CH ^ CH));
	DI = sub16(DI, CX, 0);
	CX = BP;
	DI = add16(DI, cs16(0x057F), 0);
L5D64:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L5D6B;
	SCL(inc8(CL));
	DI = dec16(DI);
L5D6B:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L5D64;
L5D6F:
	SDH(add8(DH, BL, 0));
	SCL(sub8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L5D6F;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz) goto L5D51;
L5D7F:
	BP = CX;
	CX = cs16(0x0554);
L5D86:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L5DA3;
	SCH(logic8(CH | CH));
	if (Fz) goto L5D86;
	cs8w(0x0559, CH);
	CX = BP;
	goto L5D4F;
L5DA3:
	return;
}

/* 5DA4 */
static void g5DA4(void)
{
	CX = cs16(0x0552);
	AX = CX;
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0558, CH);
	CX = cs16(0x055A);
	SAH(cs8(0x04A7));
	{ uint16_t x_ = CL; SCL(CH); SCH(x_); }
	SDH(DL);
	SCH(logic8(CH | CH));
	if (Fz) goto L5DD6;
L5DCA:
	SAH(sub8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(sub8(DH, BL, 0));
	SCH(sub8(CH, 0, Fc));
	if (!Fz) goto L5DCA;
L5DD6:
	SCH(cs8(0x04A7));
	BP = cs16(0x057F);
	SAL(rb(DS, SI));
	sub8(cs8(0x0558), 0, 0);
	if (Fz) goto L5E16;
L5DEA:
	SAL(rb(DS, SI));
L5DEC:
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
L5DEE:
	wb(ES, DI, AL);
	DI = sub16(DI, BP, 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L5DEE;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = dec16(DI);
L5DFA:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L5E02;
	SCL(inc8(CL));
	DI = add16(DI, BP, 0);
L5E02:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L5DFA;
L5E06:
	SAH(add8(AH, BH, 0));
	SCL(sub8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L5E06;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L5DEC;
L5E16:
	BP = CX;
	CX = cs16(0x0552);
L5E1D:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L5E3F;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L5E1D;
	cs8w(0x0558, CH);
	CX = BP;
	BP = cs16(0x057F);
	goto L5DEA;
L5E3F:
	return;
}

/* 5E95 */
static void g5E95(void)
{
	CX = cs16(0x0554);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0559, CH);
	CX = cs16(0x055A);
	SAL(cs8(0x04A7));
	SAH(AL);
	SDH(DL);
	SCH(logic8(CH | CH));
	if (Fz) goto L5EC4;
L5EB8:
	SDH(add8(DH, BL, 0));
	SCL(add8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	SCH(sub8(CH, 0, Fc));
	if (!Fz && Fs == Fo) goto L5EB8;
L5EC4:
	SCH(AL);
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L5EFE;
L5ECE:
	SAL(rb(DS, SI));
L5ED0:
	BP = CX;
	SCH(logic8(CH ^ CH));
	REP_STOSB();
	CX = BP;
	SCH(logic8(CH ^ CH));
	DI = sub16(DI, CX, 0);
	CX = BP;
	DI = sub16(DI, cs16(0x057F), 0);
L5EE3:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L5EEA;
	SCL(dec8(CL));
	DI = inc16(DI);
L5EEA:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L5EE3;
L5EEE:
	SDH(add8(DH, BL, 0));
	SCL(add8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L5EEE;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz) goto L5ED0;
L5EFE:
	BP = CX;
	CX = cs16(0x0554);
L5F05:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L5F22;
	SCH(logic8(CH | CH));
	if (Fz) goto L5F05;
	cs8w(0x0559, CH);
	CX = BP;
	goto L5ECE;
L5F22:
	return;
}

/* 5F23 */
static void g5F23(void)
{
	CX = cs16(0x0552);
	AX = CX;
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0558, CH);
	CX = cs16(0x055A);
	SAH(cs8(0x04A7));
	{ uint16_t x_ = CL; SCL(CH); SCH(x_); }
	SDH(DL);
	SCH(logic8(CH | CH));
	if (Fz) goto L5F55;
L5F49:
	SAH(add8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	SCH(sub8(CH, 0, Fc));
	if (!Fz) goto L5F49;
L5F55:
	SCH(cs8(0x04A7));
	BP = cs16(0x057F);
	SAL(rb(DS, SI));
	sub8(cs8(0x0558), 0, 0);
	if (Fz) goto L5F95;
L5F69:
	SAL(rb(DS, SI));
L5F6B:
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
L5F6D:
	wb(ES, DI, AL);
	DI = sub16(DI, BP, 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L5F6D;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = inc16(DI);
L5F79:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L5F81;
	SCL(dec8(CL));
	DI = sub16(DI, BP, 0);
L5F81:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L5F79;
L5F85:
	SAH(add8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L5F85;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L5F6B;
L5F95:
	BP = CX;
	CX = cs16(0x0552);
L5F9C:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L5FBE;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L5F9C;
	cs8w(0x0558, CH);
	CX = BP;
	BP = cs16(0x057F);
	goto L5F69;
L5FBE:
	return;
}

/* 62E1 */
static void g62E1(void)
{
	goto L62E1;
L5D47:
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L5D7F;
L5D4F:
	SAL(rb(DS, SI));
L5D51:
	BP = CX;
	SCH(logic8(CH ^ CH));
	REP_STOSB();
	CX = BP;
	SCH(logic8(CH ^ CH));
	DI = sub16(DI, CX, 0);
	CX = BP;
	DI = add16(DI, cs16(0x057F), 0);
L5D64:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L5D6B;
	SCL(inc8(CL));
	DI = dec16(DI);
L5D6B:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L5D64;
L5D6F:
	SDH(add8(DH, BL, 0));
	SCL(sub8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L5D6F;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz) goto L5D51;
L5D7F:
	BP = CX;
	CX = cs16(0x0554);
L5D86:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L5DA3;
	SCH(logic8(CH | CH));
	if (Fz) goto L5D86;
	cs8w(0x0559, CH);
	CX = BP;
	goto L5D4F;
L5DA3:
	return;
L62E1:
	AX = cs16(0x054E);
	AX = sub16(AX, cs16(0x057B), 0);
	if (Fz || Fs != Fo) goto L6345;
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(sub8(AL, cs8(0x04A6), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = logic16(CX ^ CX);
	SCL(BL);
	div16(&DX, &AX, CX);
	DX = logic16(DX | DX);
	if (Fz) goto L630A;
	AX = inc16(AX);
L630A:
	gpush(AX, aseg(0));
	mul_16(CX);
	cs8w(0x04A6, add8(cs8(0x04A6), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x054E, sub16(cs16(0x054E), AX, 0));
	AX = gpop()->v;
	SCL(BH);
	mul_16(CX);
	cs8w(0x04A7, add8(cs8(0x04A7), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x0550, add16(cs16(0x0550), AX, 0));
	cs16w(0x0567, add16(cs16(0x0567), AX, 0));
	cs8w(0x0564, logic8(cs8(0x0564) | 4));
L6345:
	AX = cs16(0x054E);
	AX = inc16(AX);
	AX = sub16(AX, cs16(0x0577), 0);
	if (!Fz && Fs == Fo) goto L6352;
	return;
L6352:
	cs16w(0x056F, AX);
	AX = cs16(0x0569);
	mul_16(cs16(0x0552));
	SAL(add8(AL, cs8(0x055E), 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	DX = BP;
	DX = sub16(DX, AX, 0);
	sub16(DX, cs16(0x057B), 0);
	if (Fz || Fs != Fo) goto L637A;
	return;
L637A:
	sub16(DX, cs16(0x0577), 0);
	if (Fs == Fo) goto L6387;
	cs8w(0x0564, logic8(cs8(0x0564) | 1));
L6387:
	AX = cs16(0x057D);
	AX = inc16(AX);
	AX = sub16(AX, cs16(0x0550), 0);
	cs16w(0x0571, AX);
	if (Fz || Fs != Fo) goto L63FC;
	AX = cs16(0x0569);
	mul_16(cs16(0x0554));
	SAL(add8(AL, cs8(0x055F), 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, DI, 0);
	sub16(AX, cs16(0x0579), 0);
	if (Fs != Fo) goto L63FC;
	sub16(AX, cs16(0x057D), 0);
	if (Fz || Fs != Fo) goto L63C5;
	cs8w(0x0564, logic8(cs8(0x0564) | 8));
L63C5:
	logic8(cs8(0x0564) & 6);
	if (Fz) goto L6426;
	AX = cs16(0x0567);
	AX = logic16(AX | AX);
	if (Fz) goto L63FC;
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(cs8(0x04A7));
	SAL(sub8(AL, cs8(0x055F), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = cs16(0x0554);
	div16(&DX, &AX, CX);
	SI = add16(SI, AX, 0);
	cs16w(0x0569, sub16(cs16(0x0569), AX, 0));
	if (!Fz && Fs == Fo) goto L63FD;
L63FC:
	return;
L63FD:
	mul_16(CX);
	cs8w(0x055F, add8(cs8(0x055F), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	SAL(AH);
	SAH(DL);
	SAL(add8(AL, CH, 0));
	SAH(add8(AH, 0, Fc));
	AX = sub16(AX, cs16(0x0567), 0);
	cs8w(0x0559, AL);
	goto L6438;
L6426:
	CX = cs16(0x0554);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0559, CH);
L6438:
	AX = cs16(0x0550);
	AX = shl16(AX);
	AX = add16(AX, cs16(0x0575), 0);
	DI = AX;
	DI = ssr16(DI);
	DI = add16(DI, cs16(0x054E), 0);
	SAH(cs8(0x04A7));
	SCH(AH);
	SDL(cs8(0x04A6));
	SDH(DL);
	SCL(cs8(0x055A));
	SAL(cs8(0x055B));
	SAL(logic8(AL | AL));
	if (Fz) goto L6473;
L6468:
	SDH(sub8(DH, BL, 0));
	SCL(add8(CL, 0, Fc));
	SAH(sub8(AH, BH, 0));
	SAL(sub8(AL, 0, Fc));
	if (!Fz && Fs == Fo) goto L6468;
L6473:
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L64D1;
L647B:
	SAL(rb(DS, SI));
L647D:
	gpush(DI, aseg(0));
	gpush(DX, aseg(0));
	gpush(CX, aseg(0));
	SCH(logic8(CH ^ CH));
	DX = cs16(0x057B);
	DX = inc16(DX);
	DX = sub16(DX, cs16(0x054E), 0);
	sub16(CX, DX, 0);
	if (Fz || Fs != Fo) goto L64F9;
	CX = DX;
	REP_STOSB();
	CX = gpop()->v;
	DX = gpop()->v;
	DI = gpop()->v;
	DI = add16(DI, cs16(0x057F), 0);
L649D:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L64AE;
	SCL(inc8(CL));
	cs16w(0x054E, dec16(cs16(0x054E)));
	DI = dec16(DI);
	cs16w(0x056F, dec16(cs16(0x056F)));
L64AE:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L649D;
L64B2:
	SDH(add8(DH, BL, 0));
	SCL(sub8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L64B2;
	cs16w(0x0571, dec16(cs16(0x0571)));
	if (Fz || Fs != Fo) goto L64F5;
	sub16(cs16(0x056F), 0, 0);
	if (Fz || Fs != Fo) goto L64F6;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz && Fs == Fo) goto L647D;
L64D1:
	BP = CX;
	CX = cs16(0x0554);
L64D8:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L64F5;
	SCH(logic8(CH | CH));
	if (Fz) goto L64D8;
	cs8w(0x0559, CH);
	CX = BP;
	goto L647B;
L64F5:
	return;
L64F6:
	goto L657A;
L64F9:
	CX = gpop()->v;
	DX = gpop()->v;
	DI = gpop()->v;
	logic8(cs8(0x0564) & 9);
	if (Fz) goto L5D47;
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L64D1;
L650F:
	SAL(rb(DS, SI));
L6511:
	BP = CX;
	SCH(logic8(CH ^ CH));
	REP_STOSB();
	CX = BP;
	DI = add16(DI, cs16(0x057F), 0);
	SCH(logic8(CH ^ CH));
	DI = sub16(DI, CX, 0);
	CX = BP;
L6524:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L6532;
	cs16w(0x056F, dec16(cs16(0x056F)));
	if (Fz || Fs != Fo) goto L6532;
	SCL(inc8(CL));
	DI = dec16(DI);
L6532:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L6524;
L6536:
	SDH(add8(DH, BL, 0));
	SCL(sub8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L6536;
	cs16w(0x0571, dec16(cs16(0x0571)));
	if (Fz || Fs != Fo) goto L6579;
	sub16(cs16(0x056F), 0, 0);
	if (Fz || Fs != Fo) goto L657A;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz && Fs == Fo) goto L6511;
	BP = CX;
	CX = cs16(0x0554);
L655C:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L6579;
	SCH(logic8(CH | CH));
	if (Fz) goto L655C;
	cs8w(0x0559, CH);
	CX = BP;
	goto L650F;
L6579:
	return;
L657A:
	SCL(logic8(CL | CL));
	if (Fz || Fs != Fo) goto L6579;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (Fz || Fs != Fo) goto L65AD;
L6585:
	SAL(rb(DS, SI));
L6587:
	gpush(DI, aseg(0));
	gpush(CX, aseg(0));
	SCH(logic8(CH ^ CH));
	REP_STOSB();
	CX = gpop()->v;
	DI = gpop()->v;
	DI = add16(DI, cs16(0x057F), 0);
L6594:
	SDH(add8(DH, BL, 0));
	SCL(sub8(CL, 0, Fc));
	if (Fz) goto L65D1;
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L6594;
	cs16w(0x0571, dec16(cs16(0x0571)));
	if (Fz || Fs != Fo) goto L65D1;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz && Fs == Fo) goto L6587;
L65AD:
	BP = CX;
	CX = cs16(0x0554);
L65B4:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L65D1;
	SCH(logic8(CH | CH));
	if (Fz) goto L65B4;
	cs8w(0x0559, CH);
	CX = BP;
	goto L6585;
L65D1:
	return;
}

/* 65D2 */
static void g65D2(void)
{
	goto L65D2;
L5DDB:
	BP = cs16(0x057F);
	SAL(rb(DS, SI));
	sub8(cs8(0x0558), 0, 0);
	if (Fz) goto L5E16;
L5DEA:
	SAL(rb(DS, SI));
L5DEC:
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
L5DEE:
	wb(ES, DI, AL);
	DI = sub16(DI, BP, 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L5DEE;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = dec16(DI);
L5DFA:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L5E02;
	SCL(inc8(CL));
	DI = add16(DI, BP, 0);
L5E02:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L5DFA;
L5E06:
	SAH(add8(AH, BH, 0));
	SCL(sub8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L5E06;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L5DEC;
L5E16:
	BP = CX;
	CX = cs16(0x0552);
L5E1D:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L5E3F;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L5E1D;
	cs8w(0x0558, CH);
	CX = BP;
	BP = cs16(0x057F);
	goto L5DEA;
L5E3F:
	return;
L65D2:
	AX = logic16(AX ^ AX);
	SCH(cs8(0x055A));
	SAL(cs8(0x055B));
	DX = logic16(DX ^ DX);
	SCH(logic8(CH | CH));
	if (Fz) goto L65EF;
L65E3:
	SDH(sub8(DH, BH, 0));
	AX = add16(AX, 0, Fc);
	SDL(sub8(DL, BL, 0));
	SCH(sub8(CH, 0, Fc));
	if (!Fz && Fs == Fo) goto L65E3;
L65EF:
	AX = inc16(AX);
	cs16w(0x055C, AX);
	AX = cs16(0x054E);
	AX = sub16(AX, cs16(0x057B), 0);
	if (Fz || Fs != Fo) goto L665B;
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(sub8(AL, cs8(0x04A6), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = logic16(CX ^ CX);
	SCL(BL);
	div16(&DX, &AX, CX);
	DX = logic16(DX | DX);
	if (Fz) goto L6620;
	AX = inc16(AX);
L6620:
	gpush(AX, aseg(0));
	mul_16(CX);
	cs8w(0x04A6, add8(cs8(0x04A6), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x054E, sub16(cs16(0x054E), AX, 0));
	cs16w(0x0565, add16(cs16(0x0565), AX, 0));
	AX = gpop()->v;
	SCL(BH);
	mul_16(CX);
	cs8w(0x04A7, add8(cs8(0x04A7), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x0550, add16(cs16(0x0550), AX, 0));
	cs8w(0x0564, logic8(cs8(0x0564) | 4));
L665B:
	AX = cs16(0x054E);
	AX = inc16(AX);
	AX = sub16(AX, cs16(0x0577), 0);
	if (!Fz && Fs == Fo) goto L6668;
L6667:
	return;
L6668:
	cs16w(0x056F, AX);
	AX = cs16(0x0569);
	mul_16(cs16(0x0552));
	SAL(add8(AL, cs8(0x055E), 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	DX = BP;
	DX = sub16(DX, AX, 0);
	sub16(DX, cs16(0x057B), 0);
	if (!Fz && Fs == Fo) goto L6667;
	sub16(DX, cs16(0x0577), 0);
	if (Fs == Fo) goto L669C;
	cs8w(0x0564, logic8(cs8(0x0564) | 1));
L669C:
	AX = cs16(0x057D);
	AX = inc16(AX);
	AX = sub16(AX, cs16(0x0550), 0);
	cs16w(0x0571, AX);
	if (!Fz && Fs == Fo) goto L66B5;
	AX = add16(AX, cs16(0x055C), 0);
	if (Fz || Fs != Fo) goto L6716;
	if (!Fz && Fs == Fo) goto L66DD;
L66B5:
	AX = cs16(0x0569);
	mul_16(cs16(0x0554));
	SAL(add8(AL, cs8(0x055F), 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, DI, 0);
	sub16(AX, cs16(0x0579), 0);
	if (Fs != Fo) goto L6716;
	sub16(AX, cs16(0x057D), 0);
	if (Fs != Fo) goto L66E3;
L66DD:
	cs8w(0x0564, logic8(cs8(0x0564) | 8));
L66E3:
	logic8(cs8(0x0564) & 6);
	if (Fz) goto L6740;
	AX = cs16(0x0565);
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(cs8(0x04A6));
	SAL(sub8(AL, cs8(0x055E), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = cs16(0x0552);
	div16(&DX, &AX, CX);
	SI = add16(SI, AX, 0);
	cs16w(0x0569, sub16(cs16(0x0569), AX, 0));
	if (!Fz && Fs == Fo) goto L6717;
L6716:
	return;
L6717:
	mul_16(CX);
	cs8w(0x055E, add8(cs8(0x055E), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	SAL(AH);
	SAH(DL);
	SAL(add8(AL, CH, 0));
	SAH(add8(AH, 0, Fc));
	AX = sub16(AX, cs16(0x0565), 0);
	cs8w(0x0558, AL);
	goto L6752;
L6740:
	CX = cs16(0x0552);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0558, CH);
L6752:
	AX = cs16(0x0550);
	AX = shl16(AX);
	AX = add16(AX, cs16(0x0575), 0);
	DI = AX;
	DI = ssr16(DI);
	DI = add16(DI, cs16(0x054E), 0);
	SCL(cs8(0x055B));
	SAL(cs8(0x055A));
	SAH(cs8(0x04A7));
	SCH(AH);
	SDL(cs8(0x04A6));
	SDH(DL);
	SAL(logic8(AL | AL));
	if (Fz) goto L678D;
L6782:
	SAH(sub8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(sub8(DH, BL, 0));
	SAL(sub8(AL, 0, Fc));
	if (!Fz && Fs == Fo) goto L6782;
L678D:
	BP = cs16(0x0550);
	sub16(BP, cs16(0x057D), 0);
	if (Fs != Fo) goto L67C4;
	if (Fz) goto L67C1;
	BP = sub16(BP, cs16(0x057D), 0);
	SAL(CH);
	SCH(logic8(CH ^ CH));
	CX = sub16(CX, BP, 0);
	SCH(AL);
	if (!Fz && Fs == Fo) goto L67AB;
	return;
L67AB:
	BP = cs16(0x057D);
	BP = shl16(BP);
	BP = add16(BP, cs16(0x0575), 0);
	DI = BP;
	DI = ssr16(DI);
	DI = add16(DI, cs16(0x054E), 0);
L67C1:
	goto L6900;
L67C4:
	gpush(CX, aseg(0));
	SCH(logic8(CH ^ CH));
	CX = dec16(CX);
	BP = sub16(BP, CX, 0);
	CX = gpop()->v;
	sub16(BP, cs16(0x0579), 0);
	if (Fs != Fo) goto L67D5;
L67D2:
	goto L686A;
L67D5:
	sub8(cs8(0x0558), 0, 0);
	if (Fz) goto L6843;
L67DD:
	SAL(rb(DS, SI));
L67DF:
	sub16(BP, cs16(0x0579), 0);
	if (Fs == Fo) goto L67D2;
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
	gpush(DX, aseg(0));
	DX = BP;
	DX = sub16(DX, cs16(0x0579), 0);
	SCH(logic8(CH ^ CH));
	CX = add16(CX, DX, 0);
	DX = gpop()->v;
L67F5:
	wb(ES, DI, AL);
	DI = sub16(DI, cs16(0x057F), 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L67F5;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = dec16(DI);
	cs16w(0x054E, dec16(cs16(0x054E)));
L6809:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L6819;
	SCL(inc8(CL));
	DI = add16(DI, cs16(0x057F), 0);
	cs16w(0x0571, dec16(cs16(0x0571)));
L6819:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L6809;
L681D:
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L6824;
	BP = inc16(BP);
	SCL(dec8(CL));
L6824:
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L681D;
	cs16w(0x056F, dec16(cs16(0x056F)));
	if (Fz) goto L6867;
	gpush(AX, aseg(0));
	AX = cs16(0x054E);
	sub16(AX, cs16(0x0577), 0);
	AX = gpop()->v;
	if (Fs != Fo) goto L6867;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L67DF;
L6843:
	gpush(CX, aseg(0));
	CX = cs16(0x0552);
L6849:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L6866;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L6849;
	cs8w(0x0558, CH);
	CX = gpop()->v;
	goto L67DD;
L6866:
	CX = gpop()->v;
L6867:
	goto L696B;
L686A:
	logic8(cs8(0x0564) & 9);
	if (Fz) goto L5DDB;
	BP = cs16(0x057F);
	sub8(cs8(0x0558), 0, 0);
	if (Fz) goto L68C9;
L6882:
	SAL(rb(DS, SI));
L6884:
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
L6886:
	wb(ES, DI, AL);
	DI = sub16(DI, BP, 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L6886;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = dec16(DI);
L6892:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L68A1;
	cs16w(0x0571, dec16(cs16(0x0571)));
	if (Fz || Fs != Fo) goto L68A1;
	SCL(inc8(CL));
	DI = add16(DI, BP, 0);
L68A1:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L6892;
L68A5:
	SAH(add8(AH, BH, 0));
	SCL(sub8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L68A5;
	cs16w(0x054E, dec16(cs16(0x054E)));
	cs16w(0x056F, dec16(cs16(0x056F)));
	if (Fz || Fs != Fo) goto L68F2;
	sub16(cs16(0x0571), 0, 0);
	if (Fz || Fs != Fo) goto L68F3;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L6884;
L68C9:
	BP = CX;
	CX = cs16(0x0552);
L68D0:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L68F2;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L68D0;
	cs8w(0x0558, CH);
	CX = BP;
	BP = cs16(0x057F);
	goto L6882;
L68F2:
	return;
L68F3:
	logic8(cs8(0x0564) & 8);
	if (Fz) goto L696B;
	cs8w(0x0558, dec8(cs8(0x0558)));
L6900:
	BP = cs16(0x054E);
	sub16(BP, cs16(0x057B), 0);
	if (!Fz && Fs == Fo) goto L696B;
	sub8(cs8(0x0558), 0, 0);
	if (Fz || Fs != Fo) goto L6948;
L6914:
	SAL(rb(DS, SI));
L6916:
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
L6918:
	wb(ES, DI, AL);
	DI = sub16(DI, cs16(0x057F), 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L6918;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = dec16(DI);
	BP = dec16(BP);
	sub16(BP, cs16(0x0577), 0);
	if (Fs != Fo) goto L696B;
L692F:
	SAH(add8(AH, BH, 0));
	SCL(sub8(CL, 0, Fc));
	if (Fz || Fs != Fo) goto L696B;
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L692F;
	cs16w(0x056F, dec16(cs16(0x056F)));
	if (Fz || Fs != Fo) goto L696B;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L6916;
L6948:
	gpush(CX, aseg(0));
	CX = cs16(0x0552);
L694E:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L696A;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L694E;
	cs8w(0x0558, CH);
	CX = gpop()->v;
	goto L6914;
L696A:
	CX = gpop()->v;
L696B:
	return;
}

/* 69E2 */
static void g69E2(void)
{
	goto L69E2;
L5EC6:
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L5EFE;
L5ECE:
	SAL(rb(DS, SI));
L5ED0:
	BP = CX;
	SCH(logic8(CH ^ CH));
	REP_STOSB();
	CX = BP;
	SCH(logic8(CH ^ CH));
	DI = sub16(DI, CX, 0);
	CX = BP;
	DI = sub16(DI, cs16(0x057F), 0);
L5EE3:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L5EEA;
	SCL(dec8(CL));
	DI = inc16(DI);
L5EEA:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L5EE3;
L5EEE:
	SDH(add8(DH, BL, 0));
	SCL(add8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L5EEE;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz) goto L5ED0;
L5EFE:
	BP = CX;
	CX = cs16(0x0554);
L5F05:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L5F22;
	SCH(logic8(CH | CH));
	if (Fz) goto L5F05;
	cs8w(0x0559, CH);
	CX = BP;
	goto L5ECE;
L5F22:
	return;
L69E2:
	AX = logic16(AX ^ AX);
	SAL(cs8(0x055A));
	SCH(cs8(0x055B));
	DX = logic16(DX ^ DX);
	SCH(logic8(CH | CH));
	if (Fz) goto L69FF;
L69F3:
	SDL(add8(DL, BL, 0));
	AX = add16(AX, 0, Fc);
	SDH(add8(DH, BH, 0));
	SCH(sub8(CH, 0, Fc));
	if (!Fz && Fs == Fo) goto L69F3;
L69FF:
	AX = inc16(AX);
	cs16w(0x055C, AX);
	DX = AX;
	AX = cs16(0x054E);
	AX = add16(AX, DX, 0);
	AX = sub16(AX, cs16(0x0577), 0);
	if (Fs == Fo) goto L6A75;
	AX = logic16(AX | AX);
	if (!Fs) goto L6A1C;
	AX = neg16(AX);
L6A1C:
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(sub8(AL, cs8(0x04A6), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = logic16(CX ^ CX);
	SCL(BL);
	div16(&DX, &AX, CX);
	DX = logic16(DX | DX);
	if (Fz) goto L6A3A;
	AX = inc16(AX);
L6A3A:
	gpush(AX, aseg(0));
	mul_16(CX);
	cs8w(0x04A6, add8(cs8(0x04A6), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x054E, add16(cs16(0x054E), AX, 0));
	AX = gpop()->v;
	SCL(BH);
	mul_16(CX);
	cs8w(0x04A7, add8(cs8(0x04A7), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x0550, sub16(cs16(0x0550), AX, 0));
	cs16w(0x0567, add16(cs16(0x0567), AX, 0));
	cs8w(0x0564, logic8(cs8(0x0564) | 1));
L6A75:
	AX = cs16(0x0550);
	AX = sub16(AX, cs16(0x057D), 0);
	if (Fz || Fs != Fo) goto L6ADB;
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(sub8(AL, cs8(0x04A7), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = logic16(CX ^ CX);
	SCL(BH);
	div16(&DX, &AX, CX);
	DX = logic16(DX | DX);
	if (Fz) goto L6A9E;
	AX = inc16(AX);
L6A9E:
	gpush(AX, aseg(0));
	mul_16(CX);
	cs8w(0x04A7, add8(cs8(0x04A7), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x0567, add16(cs16(0x0567), AX, 0));
	cs16w(0x0550, sub16(cs16(0x0550), AX, 0));
	AX = gpop()->v;
	CX = logic16(CX ^ CX);
	SCL(BL);
	mul_16(CX);
	cs8w(0x04A6, add8(cs8(0x04A6), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x054E, add16(cs16(0x054E), AX, 0));
	cs8w(0x0564, logic8(cs8(0x0564) | 8));
L6ADB:
	AX = cs16(0x057B);
	AX = inc16(AX);
	AX = sub16(AX, cs16(0x054E), 0);
	if (!Fz && Fs == Fo) goto L6AE8;
	return;
L6AE8:
	cs16w(0x056F, AX);
	AX = cs16(0x0569);
	mul_16(cs16(0x0552));
	SAL(add8(AL, cs8(0x055E), 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, BP, 0);
	Fc = 1;
	SAL(add8(AL, cs8(0x055A), Fc));
	SAH(add8(AH, 0, Fc));
	sub16(AX, cs16(0x0577), 0);
	if (Fs == Fo) goto L6B17;
	return;
L6B17:
	sub16(AX, cs16(0x057B), 0);
	if (Fz || Fs != Fo) goto L6B24;
	cs8w(0x0564, logic8(cs8(0x0564) | 4));
L6B24:
	AX = cs16(0x0550);
	AX = inc16(AX);
	AX = sub16(AX, cs16(0x0579), 0);
	if (Fz || Fs != Fo) goto L6B9B;
	cs16w(0x0571, AX);
	AX = cs16(0x0569);
	mul_16(cs16(0x0554));
	SAL(add8(AL, cs8(0x055F), 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	AX = neg16(AX);
	AX = add16(AX, DI, 0);
	sub16(AX, cs16(0x057D), 0);
	if (!Fz && Fs == Fo) goto L6B9B;
	sub16(AX, cs16(0x0579), 0);
	if (Fs == Fo) goto L6B64;
	cs8w(0x0564, logic8(cs8(0x0564) | 2));
L6B64:
	logic8(cs8(0x0564) & 9);
	if (Fz) goto L6BC5;
	AX = cs16(0x0567);
	AX = logic16(AX | AX);
	if (Fz) goto L6BC5;
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(cs8(0x04A7));
	SAL(sub8(AL, cs8(0x055F), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = cs16(0x0554);
	div16(&DX, &AX, CX);
	SI = add16(SI, AX, 0);
	cs16w(0x0569, sub16(cs16(0x0569), AX, 0));
	if (!Fz && Fs == Fo) goto L6B9C;
L6B9B:
	return;
L6B9C:
	mul_16(CX);
	cs8w(0x055F, add8(cs8(0x055F), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	SAL(AH);
	SAH(DL);
	SAL(add8(AL, CH, 0));
	SAH(add8(AH, 0, Fc));
	AX = sub16(AX, cs16(0x0567), 0);
	cs8w(0x0559, AL);
	goto L6BD7;
L6BC5:
	CX = cs16(0x0554);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0559, CH);
L6BD7:
	AX = cs16(0x0550);
	AX = shl16(AX);
	AX = add16(AX, cs16(0x0575), 0);
	DI = AX;
	DI = ssr16(DI);
	DI = add16(DI, cs16(0x054E), 0);
	SAH(cs8(0x04A7));
	SCH(AH);
	SDL(cs8(0x04A6));
	SDH(DL);
	SCL(cs8(0x055A));
	SAL(cs8(0x055B));
	SAL(logic8(AL | AL));
	if (Fz) goto L6C12;
L6C07:
	SDH(add8(DH, BL, 0));
	SCL(add8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	SAL(sub8(AL, 0, Fc));
	if (!Fz && Fs == Fo) goto L6C07;
L6C12:
	gpush(CX, aseg(0));
	SCH(logic8(CH ^ CH));
	cs16w(0x056F, sub16(cs16(0x056F), CX, 0));
	CX = gpop()->v;
	if (Fz || Fs != Fo) goto L6D37;
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L6C80;
L6C28:
	SAL(rb(DS, SI));
L6C2A:
	gpush(DI, aseg(0));
	gpush(DX, aseg(0));
	gpush(CX, aseg(0));
	SCH(logic8(CH ^ CH));
	DX = cs16(0x0577);
	DX = sub16(DX, cs16(0x054E), 0);
	if (Fz || Fs != Fo) goto L6CA8;
	CX = sub16(CX, DX, 0);
	if (Fz || Fs != Fo) goto L6C43;
	DI = add16(DI, DX, 0);
	REP_STOSB();
L6C43:
	CX = gpop()->v;
	DX = gpop()->v;
	DI = gpop()->v;
	DI = sub16(DI, cs16(0x057F), 0);
L6C4B:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L6C57;
	SCL(dec8(CL));
	DI = inc16(DI);
	cs16w(0x054E, inc16(cs16(0x054E)));
L6C57:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L6C4B;
L6C5B:
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L6C66;
	cs16w(0x056F, dec16(cs16(0x056F)));
	SCL(inc8(CL));
L6C66:
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L6C5B;
	cs16w(0x0571, dec16(cs16(0x0571)));
	if (Fz || Fs != Fo) goto L6CA4;
	sub16(cs16(0x056F), 0, 0);
	if (Fz || Fs != Fo) goto L6CA5;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz && Fs == Fo) goto L6C2A;
L6C80:
	BP = CX;
	CX = cs16(0x0554);
L6C87:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L6CA4;
	SCH(logic8(CH | CH));
	if (Fz) goto L6C87;
	cs8w(0x0559, CH);
	CX = BP;
	goto L6C28;
L6CA4:
	return;
L6CA5:
	goto L6D32;
L6CA8:
	CX = gpop()->v;
	DX = gpop()->v;
	DI = gpop()->v;
	logic8(cs8(0x0564) & 6);
	if (!Fz) goto L6CBB;
	BP = cs16(0x0569);
	goto L5EC6;
L6CBB:
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L6C80;
L6CC3:
	SAL(rb(DS, SI));
L6CC5:
	BP = CX;
	SCH(logic8(CH ^ CH));
	REP_STOSB();
	CX = BP;
	DI = sub16(DI, cs16(0x057F), 0);
	SCH(logic8(CH ^ CH));
	DI = sub16(DI, CX, 0);
	CX = BP;
L6CD8:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L6CE4;
	SCL(dec8(CL));
	DI = inc16(DI);
	cs16w(0x054E, inc16(cs16(0x054E)));
L6CE4:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L6CD8;
L6CE8:
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L6CF3;
	cs16w(0x056F, dec16(cs16(0x056F)));
	SCL(inc8(CL));
L6CF3:
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L6CE8;
	cs16w(0x0571, dec16(cs16(0x0571)));
	if (Fz || Fs != Fo) goto L6D31;
	sub16(cs16(0x056F), 0, 0);
	if (Fz || Fs != Fo) goto L6CA5;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz && Fs == Fo) goto L6CC5;
	BP = CX;
	CX = cs16(0x0554);
L6D14:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L6D31;
	SCH(logic8(CH | CH));
	if (Fz) goto L6D14;
	cs8w(0x0559, CH);
	CX = BP;
	goto L6CC3;
L6D31:
	return;
L6D32:
	cs8w(0x0559, dec8(cs8(0x0559)));
L6D37:
	sub8(cs8(0x0559), 0, 0);
	if (Fz || Fs != Fo) goto L6D92;
L6D3F:
	SAL(rb(DS, SI));
L6D41:
	gpush(DI, aseg(0));
	gpush(CX, aseg(0));
	SCH(logic8(CH ^ CH));
	BP = cs16(0x054E);
	BP = add16(BP, CX, 0);
	Fc = 1;
	BP = sub16(BP, cs16(0x057B), Fc);
	if (Fz || Fs != Fo) goto L6D56;
	CX = sub16(CX, BP, 0);
L6D56:
	REP_STOSB();
	CX = gpop()->v;
	DI = gpop()->v;
	DI = sub16(DI, cs16(0x057F), 0);
L6D5F:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L6D77;
	SCL(dec8(CL));
	DI = inc16(DI);
	cs16w(0x054E, inc16(cs16(0x054E)));
	BP = cs16(0x054E);
	sub16(BP, cs16(0x057B), 0);
	if (!Fz && Fs == Fo) goto L6DB6;
L6D77:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L6D5F;
L6D7B:
	SDH(add8(DH, BL, 0));
	SCL(add8(CL, 0, Fc));
	SAH(add8(AH, BH, 0));
	if (!Fc) goto L6D7B;
	cs16w(0x0571, dec16(cs16(0x0571)));
	if (Fz || Fs != Fo) goto L6DB6;
	cs8w(0x0559, dec8(cs8(0x0559)));
	if (!Fz && Fs == Fo) goto L6D41;
L6D92:
	BP = CX;
	CX = cs16(0x0554);
L6D99:
	SI = inc16(SI);
	cs8w(0x055F, add8(cs8(0x055F), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L6DB6;
	SCH(logic8(CH | CH));
	if (Fz) goto L6D99;
	cs8w(0x0559, CH);
	CX = BP;
	goto L6D3F;
L6DB6:
	return;
}

/* 6DB7 */
static void g6DB7(void)
{
	goto L6DB7;
L5F5A:
	BP = cs16(0x057F);
	SAL(rb(DS, SI));
	sub8(cs8(0x0558), 0, 0);
	if (Fz) goto L5F95;
L5F69:
	SAL(rb(DS, SI));
L5F6B:
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
L5F6D:
	wb(ES, DI, AL);
	DI = sub16(DI, BP, 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L5F6D;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = inc16(DI);
L5F79:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L5F81;
	SCL(dec8(CL));
	DI = sub16(DI, BP, 0);
L5F81:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L5F79;
L5F85:
	SAH(add8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L5F85;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L5F6B;
L5F95:
	BP = CX;
	CX = cs16(0x0552);
L5F9C:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L5FBE;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L5F9C;
	cs8w(0x0558, CH);
	CX = BP;
	BP = cs16(0x057F);
	goto L5F69;
L5FBE:
	return;
L6DB7:
	AX = logic16(AX ^ AX);
	SCH(cs8(0x055A));
	SAL(cs8(0x055B));
	DX = logic16(DX ^ DX);
	SCH(logic8(CH | CH));
	if (Fz) goto L6DD4;
L6DC8:
	SDH(add8(DH, BH, 0));
	AX = add16(AX, 0, Fc);
	SDL(add8(DL, BL, 0));
	SCH(sub8(CH, 0, Fc));
	if (!Fz && Fs == Fo) goto L6DC8;
L6DD4:
	AX = inc16(AX);
	cs16w(0x055C, AX);
	AX = cs16(0x054E);
	AX = sub16(AX, cs16(0x0577), 0);
	if (Fs == Fo) goto L6E42;
	AX = neg16(AX);
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(sub8(AL, cs8(0x04A6), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = logic16(CX ^ CX);
	SCL(BL);
	div16(&DX, &AX, CX);
	DX = logic16(DX | DX);
	if (Fz) goto L6E07;
	AX = inc16(AX);
L6E07:
	gpush(AX, aseg(0));
	mul_16(CX);
	cs8w(0x04A6, add8(cs8(0x04A6), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x054E, add16(cs16(0x054E), AX, 0));
	cs16w(0x0565, add16(cs16(0x0565), AX, 0));
	AX = gpop()->v;
	SCL(BH);
	mul_16(CX);
	cs8w(0x04A7, add8(cs8(0x04A7), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x0550, sub16(cs16(0x0550), AX, 0));
	cs8w(0x0564, logic8(cs8(0x0564) | 1));
L6E42:
	AX = cs16(0x0550);
	AX = sub16(AX, cs16(0x057D), 0);
	if (Fz || Fs != Fo) goto L6EAF;
	AX = sub16(AX, cs16(0x055C), 0);
	if (Fz || Fs != Fo) goto L6EAF;
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(sub8(AL, cs8(0x04A7), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = logic16(CX ^ CX);
	SCL(BH);
	div16(&DX, &AX, CX);
	DX = logic16(DX | DX);
	if (Fz) goto L6E72;
	AX = inc16(AX);
L6E72:
	gpush(AX, aseg(0));
	mul_16(CX);
	cs8w(0x04A7, add8(cs8(0x04A7), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x0550, sub16(cs16(0x0550), AX, 0));
	AX = gpop()->v;
	CX = logic16(CX ^ CX);
	SCL(BL);
	mul_16(CX);
	cs8w(0x04A6, add8(cs8(0x04A6), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	cs16w(0x054E, add16(cs16(0x054E), AX, 0));
	cs16w(0x0565, add16(cs16(0x0565), AX, 0));
	cs8w(0x0564, logic8(cs8(0x0564) | 8));
L6EAF:
	AX = cs16(0x057B);
	AX = inc16(AX);
	AX = sub16(AX, cs16(0x054E), 0);
	if (!Fz && Fs == Fo) goto L6EBC;
L6EBB:
	return;
L6EBC:
	cs16w(0x056F, AX);
	AX = cs16(0x0569);
	mul_16(cs16(0x0552));
	SAL(add8(AL, cs8(0x055E), 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, BP, 0);
	sub16(AX, cs16(0x0577), 0);
	if (Fs != Fo) goto L6EBB;
	sub16(AX, cs16(0x057B), 0);
	if (Fz || Fs != Fo) goto L6EEE;
	cs8w(0x0564, logic8(cs8(0x0564) | 4));
L6EEE:
	AX = cs16(0x0550);
	AX = inc16(AX);
	AX = sub16(AX, cs16(0x0579), 0);
	if (Fz || Fs != Fo) goto L6EBB;
	cs16w(0x0571, AX);
	AX = cs16(0x0569);
	mul_16(cs16(0x0554));
	SAL(add8(AL, cs8(0x055F), 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	SAL(AH);
	SAH(DL);
	AX = add16(AX, cs16(0x055C), 0);
	AX = neg16(AX);
	AX = add16(AX, DI, 0);
	sub16(AX, cs16(0x057D), 0);
	if (!Fz && Fs == Fo) goto L6F66;
	sub16(AX, cs16(0x0579), 0);
	if (Fs == Fo) goto L6F33;
	cs8w(0x0564, logic8(cs8(0x0564) | 2));
L6F33:
	logic8(cs8(0x0564) & 9);
	if (Fz) goto L6F90;
	AX = cs16(0x0565);
	DX = logic16(DX ^ DX);
	SDL(AH);
	SAH(AL);
	SAL(logic8(AL ^ AL));
	SAL(cs8(0x04A6));
	SAL(sub8(AL, cs8(0x055E), 0));
	SAH(sub8(AH, 0, Fc));
	DX = sub16(DX, 0, Fc);
	CX = cs16(0x0552);
	div16(&DX, &AX, CX);
	SI = add16(SI, AX, 0);
	cs16w(0x0569, sub16(cs16(0x0569), AX, 0));
	if (!Fz && Fs == Fo) goto L6F67;
L6F66:
	return;
L6F67:
	mul_16(CX);
	cs8w(0x055E, add8(cs8(0x055E), AL, 0));
	SAH(add8(AH, 0, Fc));
	DX = add16(DX, 0, Fc);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	SAL(AH);
	SAH(DL);
	SAL(add8(AL, CH, 0));
	SAH(add8(AH, 0, Fc));
	AX = sub16(AX, cs16(0x0565), 0);
	cs8w(0x0558, AL);
	goto L6FA2;
L6F90:
	CX = cs16(0x0552);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs8w(0x0558, CH);
L6FA2:
	AX = cs16(0x0550);
	AX = shl16(AX);
	AX = add16(AX, cs16(0x0575), 0);
	DI = AX;
	DI = ssr16(DI);
	DI = add16(DI, cs16(0x054E), 0);
	SCL(cs8(0x055B));
	SAL(cs8(0x055A));
	SAH(cs8(0x04A7));
	SCH(AH);
	SDL(cs8(0x04A6));
	SDH(DL);
	SAL(logic8(AL | AL));
	if (Fz) goto L6FDD;
L6FD2:
	SAH(add8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	SAL(sub8(AL, 0, Fc));
	if (!Fz && Fs == Fo) goto L6FD2;
L6FDD:
	logic8(cs8(0x0564) & 2);
	if (Fz) goto L6FF4;
	gpush(CX, aseg(0));
	SCH(logic8(CH ^ CH));
	CX = inc16(CX);
	cs16w(0x0571, sub16(cs16(0x0571), CX, 0));
	CX = gpop()->v;
	if (Fs != Fo) goto L7142;
L6FF4:
	BP = cs16(0x0550);
	sub16(BP, cs16(0x057D), 0);
	if (!Fz && Fs == Fo) goto L7003;
L7000:
	goto L70A8;
L7003:
	BP = cs16(0x057D);
	BP = shl16(BP);
	BP = add16(BP, cs16(0x0575), 0);
	DI = BP;
	DI = ssr16(DI);
	DI = add16(DI, cs16(0x054E), 0);
	BP = cs16(0x0550);
	sub8(cs8(0x0558), 0, 0);
	if (Fz) goto L7082;
L7026:
	SAL(rb(DS, SI));
L7028:
	sub16(BP, cs16(0x057D), 0);
	if (Fz || Fs != Fo) goto L7000;
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
	gpush(DX, aseg(0));
	DX = BP;
	DX = sub16(DX, cs16(0x057D), 0);
	SCH(logic8(CH ^ CH));
	CX = sub16(CX, DX, 0);
	DX = gpop()->v;
	if (Fz || Fs != Fo) goto L704C;
L7040:
	wb(ES, DI, AL);
	DI = sub16(DI, cs16(0x057F), 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L7040;
L704C:
	DI = gpop()->v;
	CX = gpop()->v;
	DI = inc16(DI);
L704F:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L7067;
	SCL(dec8(CL));
	cs16w(0x0571, dec16(cs16(0x0571)));
	BP = dec16(BP);
	sub16(BP, cs16(0x057D), 0);
	if (Fs == Fo) goto L7067;
	DI = sub16(DI, cs16(0x057F), 0);
L7067:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L704F;
L706B:
	SAH(add8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L706B;
	cs16w(0x056F, dec16(cs16(0x056F)));
	if (Fz) goto L70A5;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L7028;
L7082:
	gpush(CX, aseg(0));
	CX = cs16(0x0552);
L7088:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L70A4;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L7088;
	cs8w(0x0558, CH);
	CX = gpop()->v;
	goto L7026;
L70A4:
	CX = gpop()->v;
L70A5:
	goto L71BD;
L70A8:
	logic8(cs8(0x0564) & 6);
	if (Fz) goto L5F5A;
	cs16w(0x0550, BP);
	BP = cs16(0x057F);
	sub8(cs8(0x0558), 0, 0);
	if (Fz) goto L710A;
L70C5:
	SAL(rb(DS, SI));
L70C7:
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
L70C9:
	wb(ES, DI, AL);
	DI = sub16(DI, BP, 0);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L70C9;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = inc16(DI);
L70D5:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L70E7;
	cs16w(0x0571, dec16(cs16(0x0571)));
	SCL(dec8(CL));
	DI = sub16(DI, BP, 0);
	cs16w(0x0550, dec16(cs16(0x0550)));
L70E7:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L70D5;
L70EB:
	SAH(add8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L70EB;
	cs16w(0x056F, dec16(cs16(0x056F)));
	if (Fz || Fs != Fo) goto L7133;
	sub16(cs16(0x0571), 0, 0);
	if (Fz || Fs != Fo) goto L7134;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L70C7;
L710A:
	BP = CX;
	CX = cs16(0x0552);
L7111:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L7133;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L7111;
	cs8w(0x0558, CH);
	CX = BP;
	BP = cs16(0x057F);
	goto L70C5;
L7133:
	return;
L7134:
	logic8(cs8(0x0564) & 2);
	if (!Fz) goto L713D;
	return;
L713D:
	cs8w(0x0558, dec8(cs8(0x0558)));
L7142:
	BP = cs16(0x0550);
	sub8(cs8(0x0558), 0, 0);
	if (Fz || Fs != Fo) goto L719A;
L714F:
	SAL(rb(DS, SI));
L7151:
	gpush(CX, aseg(0));
	gpush(DI, aseg(0));
	gpush(BP, aseg(0));
L7154:
	sub16(BP, cs16(0x0579), 0);
	if (Fs != Fo) goto L7168;
	wb(ES, DI, AL);
	DI = sub16(DI, cs16(0x057F), 0);
	BP = dec16(BP);
	SCL(dec8(CL));
	if (!Fz && Fs == Fo) goto L7154;
L7168:
	BP = gpop()->v;
	DI = gpop()->v;
	CX = gpop()->v;
	DI = inc16(DI);
	cs16w(0x056F, dec16(cs16(0x056F)));
	if (Fz || Fs != Fo) goto L71BD;
L7173:
	SCH(add8(CH, BH, 0));
	if (!Fc) goto L7186;
	SCL(dec8(CL));
	DI = sub16(DI, cs16(0x057F), 0);
	BP = dec16(BP);
	sub16(BP, cs16(0x0579), 0);
	if (Fs != Fo) goto L71BD;
L7186:
	SDL(add8(DL, BL, 0));
	if (!Fc) goto L7173;
L718A:
	SAH(add8(AH, BH, 0));
	SCL(add8(CL, 0, Fc));
	SDH(add8(DH, BL, 0));
	if (!Fc) goto L718A;
	cs8w(0x0558, dec8(cs8(0x0558)));
	if (!Fz) goto L7151;
L719A:
	gpush(CX, aseg(0));
	CX = cs16(0x0552);
L71A0:
	SI = inc16(SI);
	cs8w(0x055E, add8(cs8(0x055E), CL, 0));
	SCH(add8(CH, 0, Fc));
	cs16w(0x0569, dec16(cs16(0x0569)));
	if (Fz || Fs != Fo) goto L71BC;
	SCH(logic8(CH | CH));
	if (Fz || Fs != Fo) goto L71A0;
	cs8w(0x0558, CH);
	CX = gpop()->v;
	goto L714F;
L71BC:
	CX = gpop()->v;
L71BD:
	return;
}

/* the line routine at 06C4h */
static void grow_row(void)
{
	switch (cs16(0x6C4)) {
	case 0x4172: g4172(); return;
	case 0x41FE: g41FE(); return;
	case 0x42EF: g42EF(); return;
	case 0x438A: g438A(); return;
	case 0x4514: g4514(); return;
	case 0x4877: g4877(); return;
	case 0x4CFA: g4CFA(); return;
	case 0x5038: g5038(); return;
	case 0x5D16: g5D16(); return;
	case 0x5DA4: g5DA4(); return;
	case 0x5E95: g5E95(); return;
	case 0x5F23: g5F23(); return;
	case 0x62E1: g62E1(); return;
	case 0x65D2: g65D2(); return;
	case 0x69E2: g69E2(); return;
	case 0x6DB7: g6DB7(); return;
	}
	unimplemented();
}

/* the run routine at 06C2h */
static void grow_run(void)
{
	switch (cs16(0x6C2)) {
	case 0x411F: g411F(); return;
	case 0x4298: g4298(); return;
	case 0x4424: g4424(); return;
	case 0x4C0E: g4C0E(); return;
	case 0x5CC1: g5CC1(); return;
	case 0x5E40: g5E40(); return;
	case 0x61F0: g61F0(); return;
	case 0x696C: g696C(); return;
	}
	unimplemented();
}

/* 3E60/3E1A/3F9A/3FE0 (angle class 5: 1..89 degrees), 5BA9/5BEF/5C35/5C7B (class 7):
 * the routines picked by the window and by cos < sin (the raw values, BL and BH) */
static void draw_rot_grow(int cls, int g)
{
	static const uint16_t bb[2][4] = {{0x0F43, 0x0FDF, 0x107D, 0x1119}, {0x127C, 0x131A, 0x13B6, 0x1450}};
	static const uint16_t run[2][2][2] = {{{0x411F, 0x4298}, {0x4424, 0x4C0E}}, {{0x5CC1, 0x5E40}, {0x61F0, 0x696C}}};
	static const uint16_t row[2][2][2][2] = {
		{{{0x4172, 0x41FE}, {0x42EF, 0x438A}}, {{0x4514, 0x4877}, {0x4CFA, 0x5038}}},
		{{{0x5D16, 0x5DA4}, {0x5E95, 0x5F23}}, {{0x62E1, 0x65D2}, {0x69E2, 0x6DB7}}}
	};
	int k = cls == 7, c, odd = g & 1;

	if (bbox(bb[k][g]))
		return;
	c = outside();
	cs16w(0x6C2, run[k][c][odd]);
	cs16w(0x6C4, row[k][c][odd][!(lo(R.bx) < hi(R.bx))]);
	R.ax = cs16(0x6C4);
	gsp = 0;
	if (!k) {
		if (g & 2)
			g4023();
		else
			g3EA3();
	} else {
		if (g & 2)
			g60D3();
		else
			g5FBF();
	}
}

/* ---- the run routines (06C2h) ---- */

static void call_run(void)
{
	switch (cs16(0x6C2)) {
	case 0x1A4F: run_shrink(1); return;
	case 0x1ABD: run_shrink(-1); return;
	case 0x1B36: run_shrink_clip(1); return;
	case 0x1C48: run_shrink_clip(-1); return;
	case 0x3916: run_grow(1); return;
	case 0x39F3: run_grow(-1); return;
	case 0x3ACD: run_grow_clip(1); return;
	case 0x3C76: run_grow_clip(-1); return;
	case 0x2F87: run_shrink90(1); return;
	case 0x3125: run_shrink90(-1); return;
	case 0x3005: run_shrink90_clip(1); return;
	case 0x31A5: run_shrink90_clip(-1); return;
	case 0x56F0: run_grow90(1); return;
	case 0x57A7: run_grow90(-1); return;
	case 0x5860: run_grow90_clip(1); return;
	case 0x5A02: run_grow90_clip(-1); return;
	case 0x1F49: run_rot_shrink(1, 1, 0x1FDF); return;
	case 0x21E4: run_rot_shrink(-1, -1, 0x227A); return;
	case 0x2479: run_rot_shrink(-1, 1, 0x2511); return;
	case 0x2713: run_rot_shrink(1, -1, 0x27AB); return;
	case 0x1FE3: run_rot_shrink_clip(1, 1, 0x21E0); return;
	case 0x227E: run_rot_shrink_clip(-1, -1, 0x2475); return;
	case 0x2515: run_rot_shrink_clip(-1, 1, 0x270F); return;
	case 0x27AF: run_rot_shrink_clip(1, -1, 0x29A3); return;
	}
	unimplemented();
}

int stm_unimplemented;   /* a table word that is no routine (bad flip values) */
int stm_stuck;           /* the original would loop forever here */

static void unimplemented(void)
{
	stm_unimplemented = 1;
	longjmp(fault, 1);
}

static void stuck(void)
{
	stm_stuck = 1;
	longjmp(fault, 1);
}

/* ---- the entries ---- */

void STM_attach(void *image)
{
	drv = (uint8_t *)image;
}

static void flush(void)
{
	if (vdirty) {
		vdirty = 0;
		plat_video_dirty();
	}
}

/* EMS_map on the shape pointer; 0 when it gives a null segment */
static int map_shape(void **shape)
{
	void *p = EMS_map(*shape);
	long l;

	if (!p)
		return 0;
	*shape = p;
	l = dos_linear(p);
	R.ds = aseg((uint16_t)(l >> 4));
	R.si = (uint16_t)(l & 15);
	return 1;
}

/* 15E9: STM_02 */
int STM_02(struct StmSurface *surf, int x, int y, void *shape, int frame, int angle, int scale, int flip)
{
	uint16_t t, di;

	stm_divide_error = 0;
	if (cs16(0x0000))
		return 0;
	cs16w(0x0000, 1);
	S = surf;
	A_x = (uint16_t)x;
	A_y = (uint16_t)y;
	if (setjmp(fault)) {
		flush();
		return 0;
	}
	if (!map_shape(&shape))
		goto out;
	R.bx = (uint16_t)frame;
	if (!setup((uint16_t)angle, (uint16_t)flip, (uint16_t)scale))
		goto out;
	di = R.di;
	if ((uint16_t)scale > 0x100) {
		di += 8;
	} else if ((uint16_t)scale == 0x100) {
		if (R.bx == 0 && di == 0) {
			draw_plain(shape, (uint16_t)frame);
			goto out;
		}
		di += 8;
	}
	R.di = di;
	t = cs16((uint16_t)(di + 0x4AC));
	switch (t) {
	case 0x1723: draw_shrink0(0); break;
	case 0x1884: draw_shrink0(1); break;
	case 0x18B3: draw_shrink0(2); break;
	case 0x18E2: draw_shrink0(3); break;
	case 0x3627: draw_grow0(0); break;
	case 0x35F5: draw_grow0(1); break;
	case 0x377F: draw_grow0(2); break;
	case 0x37A9: draw_grow0(3); break;
	case 0x2DBD: draw_shrink90(0); break;
	case 0x2DEC: draw_shrink90(1); break;
	case 0x2E20: draw_shrink90(2); break;
	case 0x2E4F: draw_shrink90(3); break;
	case 0x5411: draw_grow90(0); break;
	case 0x53D7: draw_grow90(1); break;
	case 0x5571: draw_grow90(2); break;
	case 0x559B: draw_grow90(3); break;
	case 0x1D55: draw_rot_shrink(1, 0); break;
	case 0x1D7F: draw_rot_shrink(1, 1); break;
	case 0x1E46: draw_rot_shrink(1, 2); break;
	case 0x1E70: draw_rot_shrink(1, 3); break;
	case 0x3403: draw_rot_shrink(3, 0); break;
	case 0x342D: draw_rot_shrink(3, 1); break;
	case 0x3506: draw_rot_shrink(3, 2); break;
	case 0x3530: draw_rot_shrink(3, 3); break;
	case 0x3E60: draw_rot_grow(5, 0); break;
	case 0x3E1A: draw_rot_grow(5, 1); break;
	case 0x3F9A: draw_rot_grow(5, 2); break;
	case 0x3FE0: draw_rot_grow(5, 3); break;
	case 0x5BA9: draw_rot_grow(7, 0); break;
	case 0x5BEF: draw_rot_grow(7, 1); break;
	case 0x5C35: draw_rot_grow(7, 2); break;
	case 0x5C7B: draw_rot_grow(7, 3); break;
	default: unimplemented();
	}
out:
	cs16w(0x0000, 0);
	flush();
	return 0;
}

/* 0708 for STM_04/06: the rectangle; 0 when there is none */
static int rect(int angle, int scale, int flip)
{
	if (!setup((uint16_t)angle, (uint16_t)flip, (uint16_t)scale))
		return 0;
	if ((uint16_t)scale >= 0x100)
		R.di += 8;
	return !bbox(cs16((uint16_t)(R.di + 0x4EC)));
}

/* 1532: STM_04 */
int STM_04(struct StmSurface *surf, int x, int y, void *shape, int frame, int angle, int scale, int flip, int color)
{
	uint16_t bx, ax, dx, bp, si;

	stm_divide_error = 0;
	if (cs16(0x0000))
		return 0;
	cs16w(0x0000, 1);
	S = surf;
	A_x = (uint16_t)x;
	A_y = (uint16_t)y;
	if (setjmp(fault)) {
		flush();
		return 0;
	}
	if (!map_shape(&shape))
		goto out;
	cs8w(0x15E8, (uint8_t)color);
	R.bx = (uint16_t)frame;
	if (!rect(angle, scale, flip))
		goto out;
	bx = cs16(0x538);
	ax = cs16(0x53C);
	if ((int16_t)ax > (int16_t)cs16(0x57B))
		ax = cs16(0x57B);
	if ((int16_t)bx < (int16_t)cs16(0x577))
		bx = cs16(0x577);
	dx = (uint16_t)(ax - bx + 1);
	bp = cs16(0x53A);
	ax = cs16(0x53E);
	if ((int16_t)ax > (int16_t)cs16(0x57D))
		ax = cs16(0x57D);
	if ((int16_t)bp < (int16_t)cs16(0x579))
		bp = cs16(0x579);
	si = (uint16_t)(ax - bp + 1);
	bp = (uint16_t)((uint16_t)(bp << 1) + cs16(0x575));
	do {
		stos(R.es, (uint16_t)(ssr16(bp) + bx), cs8(0x15E8), dx);
		bp += 2;
	} while ((int16_t)--si > 0);
out:
	cs16w(0x0000, 0);
	flush();
	return 0;
}

/* 14EC: STM_06 */
int STM_06(struct StmSurface *surf, int x, int y, void *shape, int frame, int angle, int scale, int flip, int16_t *r)
{
	stm_divide_error = 0;
	S = surf;
	A_x = (uint16_t)x;
	A_y = (uint16_t)y;
	if (setjmp(fault))
		return 0;
	if (!map_shape(&shape))
		return 0;
	R.bx = (uint16_t)frame;
	if (!rect(angle, scale, flip))
		return 0;
	r[3] = (int16_t)cs16(0x53E);
	r[2] = (int16_t)cs16(0x53C);
	r[1] = (int16_t)cs16(0x53A);
	r[0] = (int16_t)cs16(0x538);
	return 1;
}

/* 7454: STM_08 */
void STM_08(struct StmSurface *src, struct StmSurface *dst, const uint16_t *list)
{
	Seg ds = aseg(src->seg), es = aseg(dst->seg);
	uint16_t dx = list[2], cx = (uint16_t)(list[3] << 1), x, y2, n, si, di;
	const uint16_t *p = list + 4;

	cs16w(0x7452, STM_LINES_NEAR);
	for (;;) {
		x = *p++;
		if (x == 0xFFFF)
			break;
		y2 = (uint16_t)(*p++ << 1);
		n = *p++;
		si = line_of(src, (int)((uint16_t)(STM_LINES_NEAR + y2 - cx) >> 1) - (int)(STM_LINES_NEAR >> 1));
		si = (uint16_t)(si + x - dx);
		di = (uint16_t)(x + line_of(dst, (int16_t)y2 >> 1));
		movs(es, di, ds, si, n);
	}
	flush();
}

/* 74C6: STM_0A */
void STM_0A(struct StmSurface *surf, int n, int color)
{
	Seg es = aseg(surf->seg), rom = aseg(0xF000);
	uint16_t left = (uint16_t)surf->left, w = (uint16_t)(surf->right + 1 - surf->left);
	uint16_t top2 = (uint16_t)((uint16_t)surf->top << 1);
	uint16_t h = (uint16_t)(surf->bottom + 1 - surf->top), pass = (uint16_t)n;
	uint8_t c = (uint8_t)color;

	if (pass == 0)
		return;
	do {
		uint16_t lo16 = cs16(0x74C2), hi16 = cs16(0x74C4), rows = h, dx = top2, si;
		uint32_t v = (uint32_t)hi16 << 16 | lo16;

		v = v * 3;
		v += (uint32_t)lo16 << 16;
		cs16w(0x74C2, (uint16_t)v);
		cs16w(0x74C4, (uint16_t)(v >> 16));
		si = (uint16_t)(v >> 16);
		do {
			uint16_t di = (uint16_t)(line_of(surf, (int16_t)dx >> 1) + left), cx = w;
			do {
				uint8_t al = rb(rom, si++);   /* LODSB, then ADD SI,DI */
				si = (uint16_t)(si + di);
				wb(es, di++, (al & 1) ? c : 0);
			} while (--cx);
			dx += 2;
		} while (--rows);
	} while (--pass);
	flush();
}
