/* replaces TM.DRV's VGA entry (entry 0 of TM.DRV, 19935 bytes once unpacked), the graphics
 * driver of SAVAGE.EXE (the title, the introduction, the character creation, the endings):
 * tm.h lists the entries.
 *
 * Written as a close transcription of the original's code: the comments give the original's
 * offsets, the driver's variables live in its segment at their DOS offsets (the attached
 * image itself, see TM_attach), registers that wrap are uint16_t, comparisons are signed or
 * unsigned as the jumps are, and every access to the pixels goes through segment:offset
 * with a 16-bit offset. port/tests/tm_diff.py compares it with the original.
 *
 * Some of the driver's variables cannot hold what the original puts there: CS:002E (the
 * far pointer to EMS_map: TM_set_ems_map), CS:01AA (a copy of the surface's near pointer to
 * its line table), CS:491D/491F (TM_02's tText pointer and DS) and CS:4B58/4B5A (TM_2C's
 * line tables); the C keeps them in locals and leaves those bytes alone.
 */
#include "tm.h"
#include "vgadac.h"
#include "plat.h"
#include "dosmem.h"

#include <string.h>

#define IMAGE_SIZE 19935u

/* ---- The driver's segment (CS) ---- */

static uint8_t builtin[0x10000];   /* TM_attach(0): the image's data, the rest 0 */
static uint8_t *drv = builtin;     /* the attached image, or builtin */
static uint32_t drv_size = sizeof builtin;
static uint8_t scratch[2];         /* past the end of an attached image */
static void (*retrace_fn)(void);
static TmEmsMapFn *ems_fn;         /* header +2E in DOS */
static int vdirty;

enum {
	O_BUSY     = 0x0000,   /* word: an entry is drawing (the game's mouse code reads it) */
	O_EMSMAP   = 0x002E,   /* far: EMS_map, written by LoadTM (the C: TM_set_ems_map) */
	O_RUNBUF   = 0x0034,   /* byte[]: TM_0E/TM_32 unpack a clipped packed run here */
	O_MLEFT    = 0x018A,   /* word: TM_10/12/14 box left (clipped) */
	O_DLEFT    = 0x018E,   /* word: TM_16 destination left */
	O_MSEG     = 0x0194,   /* word: TM_10/12/16 source segment */
	O_MH0      = 0x0196,   /* word: TM_10/12/14 shape height */
	O_MH       = 0x0198,   /* word: rows left */
	O_MX0      = 0x019A,   /* word: box left (unclipped) */
	O_MW       = 0x019C,   /* word: width (clipped) */
	O_MY0      = 0x019E,   /* word: box top (unclipped) */
	O_MTOP     = 0x01A0,   /* word: box top (clipped) */
	O_MW0      = 0x01A2,   /* word: shape width (the save buffer's row) */
	O_SX       = 0x01A4,   /* word: TM_0E/32 x */
	O_SY       = 0x01A6,   /* word: y */
	O_SSEG     = 0x01A8,   /* the surface (6 words): segment */
	O_SLINES   = 0x01AA,   /* (its line table: kept in a local by the C) */
	O_SLEFT    = 0x01AC,
	O_STOP     = 0x01AE,   /* (TM_24/26/1E: top * 2) */
	O_SRIGHT   = 0x01B0,
	O_SBOTTOM  = 0x01B2,   /* (TM_24/26/1E: bottom * 2) */
	O_RCLIP    = 0x01B4,   /* word: TM_0E/32 pixels of a packed run past the right */
	O_RCOUNT   = 0x0E3C,   /* word: TM_24 rows left */
	O_RCOLOR   = 0x0E3E,   /* word: TM_24/26 colour in both bytes */
	O_RX1      = 0x0E40,   /* word: TM_24/26 left (clipped) */
	O_RX2      = 0x0E42,   /* word: right (clipped) */
	O_OY1      = 0x0E5A,   /* word: TM_26 top * 2 */
	O_OY2      = 0x0E5C,   /* word: bottom * 2 */
	O_OX1      = 0x0E5E,   /* word: left (unclipped) */
	O_OX2      = 0x0E60,   /* word: right (unclipped) */
	O_COLOR32  = 0x1151,   /* word: TM_32 colour in both bytes */
	O_MAP      = 0x4819,   /* byte[256]: TM_02 colour map (identity, the font's two colours changed) */
	O_CROWS    = 0x4919,   /* word: TM_02 rows left */
	O_CWIDTH   = 0x491B,   /* word: width */
	O_CTEXT    = 0x491D,   /* (word: the tText: a local in the C) */
	O_CDS      = 0x491F,   /* (word: DS: not kept) */
	O_CLINE    = 0x4921,   /* word: line index * 2 */
	O_CSEG     = 0x4923,   /* word: the surface's segment */
	O_DFROM    = 0x4B44,   /* TM_2C: from's window (4 words; top * 2) */
	O_DTO      = 0x4B4C,   /* to's window */
	O_DFSEG    = 0x4B54,
	O_DTSEG    = 0x4B56,
	O_DFLINES  = 0x4B58,   /* (the line tables' near pointers: locals in the C) */
	O_DTLINES  = 0x4B5A,
	O_DW       = 0x4B5C,
	O_DH       = 0x4B5E,
	O_DLFSR    = 0x4B60,   /* dword: the LFSR */
	O_DTAPS    = 0x4B64,   /* dword: its taps */
	O_DXMASK   = 0x4B68,
	O_DSHIFT   = 0x4B6A,
	O_DCOUNT   = 0x4B6C,   /* word: pixels left */
	O_DSTEP    = 0x4B6E,   /* word: pixels per retrace */
	O_DTAPTAB  = 0x4B72,   /* dword[] by bit count (from 2) */
	O_DSTATUS  = 0x4B78    /* word: the CRTC's input status port (BIOS 40:63 + 6) */
};

static uint8_t *csp(uint16_t o) { return o < drv_size ? drv + o : scratch; }
static uint8_t cs8(uint16_t o) { return *csp(o); }
static void cs8w(uint16_t o, uint8_t v) { *csp(o) = v; }
static uint16_t cs16(uint16_t o) { return (uint16_t)(cs8(o) | cs8((uint16_t)(o + 1)) << 8); }
static void cs16w(uint16_t o, uint16_t v) { cs8w(o, (uint8_t)v); cs8w((uint16_t)(o + 1), (uint8_t)(v >> 8)); }
static int16_t cs16s(uint16_t o) { return (int16_t)cs16(o); }

/* ---- Segments and far pointers ---- */

typedef struct { uint8_t *host; uint32_t base; } Seg;   /* host: memory outside the arena */
typedef struct { Seg s; uint16_t off; } Far;

static Seg seg_of(uint16_t s) { Seg r; r.host = 0; r.base = (uint32_t)s << 4; return r; }
/* the driver's own segment (base FFFFFFFFh marks it: at() goes to csp()) */
static Seg the_cs(void) { Seg r; r.host = 0; r.base = 0xFFFFFFFFu; return r; }
static int is_cs(Seg s) { return !s.host && s.base == 0xFFFFFFFFu; }

static uint8_t *at(Seg s, uint16_t o)
{
	if (is_cs(s))
		return csp(o);
	if (s.host)
		return s.host + o;
	return dos_base + ((s.base + o) & 0xFFFFFu);
}

static uint8_t rd8(Seg s, uint16_t o) { return *at(s, o); }
static uint16_t rd16(Seg s, uint16_t o) { return (uint16_t)(rd8(s, o) | rd8(s, (uint16_t)(o + 1)) << 8); }

static void wr8(Seg s, uint16_t o, uint8_t v)
{
	uint8_t *p = at(s, o);
	*p = v;
	if ((uintptr_t)p - (uintptr_t)(dos_base + 0xA0000u) < 0x10000u)
		vdirty = 1;
}

static Far far_of(const void *p)
{
	Far f;
	long l;

	f.s.host = 0;
	f.s.base = 0;
	f.off = 0;
	if (!p)
		return f;
	l = dos_linear(p);
	if (l >= 0) {
		f.s = seg_of((uint16_t)(l >> 4));
		f.off = (uint16_t)(l & 15);
	} else {
		f.s.host = (uint8_t *)(uintptr_t)p;
	}
	return f;
}

/* the shape lookup: the far pointer plus a 32-bit offset, normalised */
static Far far_add32(Far f, uint32_t d)
{
	uint32_t l;

	if (f.s.host) {
		f.s.host += (uint16_t)(f.off) + d;
		f.off = 0;
		return f;
	}
	l = f.s.base + f.off + d;
	f.s = seg_of((uint16_t)(l >> 4));
	f.off = (uint16_t)(l & 15);
	return f;
}

/* rep movsw then rep movsb: n bytes forward, a word at a time (as overlapping copies do),
 * offsets wrapping in their segments */
static void movs(Seg d, uint16_t *di, Seg s, uint16_t *si, uint16_t n)
{
	uint16_t w;

	for (w = n >> 1; w; w--) {
		uint8_t a = rd8(s, *si), b = rd8(s, (uint16_t)(*si + 1));
		wr8(d, *di, a);
		wr8(d, (uint16_t)(*di + 1), b);
		*si += 2;
		*di += 2;
	}
	if (n & 1)
		wr8(d, (*di)++, rd8(s, (*si)++));
}

static void stos(Seg d, uint16_t *di, uint8_t v, uint16_t n)
{
	while (n--)
		wr8(d, (*di)++, v);
}

static uint8_t lodsb(Seg s, uint16_t *si) { return rd8(s, (*si)++); }
static uint16_t lodsw(Seg s, uint16_t *si) { uint16_t v = rd16(s, *si); *si += 2; return v; }

/* a line table entry by line (the near word at lines + 2 * y in DOS) */
static uint16_t line(const uint16_t *lines, uint16_t y) { return lines[(int16_t)y]; }
/* by byte offset (y * 2) */
static uint16_t line2(const uint16_t *lines, uint16_t y2) { return lines[(int16_t)y2 / 2]; }

static void flush(void)
{
	if (vdirty) {
		vdirty = 0;
		plat_video_dirty();
	}
}

static int busy(void) { return cs16(O_BUSY) != 0; }
static void enter(void) { cs16w(O_BUSY, 1); }
static void leave(void) { cs16w(O_BUSY, 0); flush(); }

/* lcall cs:[2E] (EMS_map); the shape pointer, 0 on failure (DX = 0 in DOS) */
static void *ems_map(void *p)
{
	return ems_fn ? ems_fn(p) : p;
}

/* shape n of the table at m (mapped): 0 when n is past the table (its first offset) */
static int shape_in(void *m, uint16_t n, Far *out)
{
	Far f = far_of(m);
	uint16_t bx = (uint16_t)((uint16_t)(n + 1) << 2);

	if (rd16(f.s, (uint16_t)(f.off + 4)) <= bx)
		return 0;
	*out = far_add32(f, (uint32_t)rd16(f.s, (uint16_t)(f.off + bx)) |
	                    (uint32_t)rd16(f.s, (uint16_t)(f.off + bx + 2)) << 16);
	return 1;
}

static int shape_of(void *shapes, uint16_t n, Far *out)
{
	void *m = ems_map(shapes);

	return m && shape_in(m, n, out);
}

/* ---- The initial image ---- */

static const uint8_t init_header[0x36] = {
	0x00, 0x00, 0x25, 0x49, 0x66, 0x4A, 0x3F, 0x4A, 0x99, 0x4A, 0x13, 0x4B, 0xED, 0x4A, 0x86, 0x0E,
	0xA0, 0x14, 0x36, 0x16, 0xCC, 0x17, 0x8F, 0x19, 0x2F, 0x19, 0x62, 0x37, 0xB4, 0x37, 0x12, 0x3A,
	0x37, 0x1A, 0x7F, 0x23, 0xF2, 0x37, 0x96, 0x38, 0x1D, 0x40, 0x1F, 0x44, 0xF6, 0x4B, 0x00, 0x00,
	0x00, 0x00, 0x53, 0x11, 0x00, 0x00
};
/* 4B70: bit masks (EGA's), the CRTC status port (set at run time), the LFSR taps by bits */
static const uint8_t init_4b70[0x86] = {
	0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x06, 0x00,
	0x00, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x30, 0x00, 0x00, 0x00, 0x60, 0x00,
	0x00, 0x00, 0xB8, 0x00, 0x00, 0x00, 0x10, 0x01, 0x00, 0x00, 0x40, 0x02, 0x00, 0x00, 0x00, 0x05,
	0x00, 0x00, 0xA0, 0x0C, 0x00, 0x00, 0x00, 0x1B, 0x00, 0x00, 0x00, 0x35, 0x00, 0x00, 0x00, 0x60,
	0x00, 0x00, 0x00, 0xB4, 0x00, 0x00, 0x00, 0x20, 0x01, 0x00, 0x00, 0x04, 0x02, 0x00, 0x00, 0x20,
	0x07, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x30, 0x00, 0x00, 0x00,
	0x42, 0x00, 0x00, 0x00, 0xD8, 0x00, 0x00, 0x00, 0x20, 0x01, 0x00, 0x00, 0x88, 0x03, 0x00, 0x00,
	0x20, 0x07, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x80, 0x32, 0x00, 0x00,
	0x00, 0x48, 0x00, 0x00, 0x00, 0xA3
};

void TM_attach(void *image)
{
	int i;

	if (image) {
		drv = (uint8_t *)image;
		drv_size = IMAGE_SIZE;
	} else {
		memset(builtin, 0, sizeof builtin);
		memcpy(builtin, init_header, sizeof init_header);
		for (i = 0; i < 256; i++)
			builtin[O_MAP + i] = (uint8_t)i;
		memcpy(builtin + 0x4B70, init_4b70, sizeof init_4b70);
		drv = builtin;
		drv_size = sizeof builtin;
	}
	vdirty = 0;
	plat_video_source(dos_base + 0xA0000u, vga_palette);
	plat_video_dirty();
}

uint8_t *tm_segment(void) { return drv; }

void TM_set_ems_map(TmEmsMapFn *fn) { ems_fn = fn; }

void tm_set_retrace(void (*fn)(void)) { retrace_fn = fn; }

/* ---- +02 (4925): a character of the text window ---- */

void TM_02(int16_t ch, struct TmText *t, uint16_t height, uint16_t width, uint16_t y2)
{
	struct TmSurface *surf;
	Far font;
	Seg es;
	uint16_t bp, si, di, cx, fdi;
	uint8_t c2, c3;

	if (busy())
		return;
	cs16w(O_BUSY, (uint16_t)(cs16(O_BUSY) + 1));
	bp = (uint16_t)(ch & 0xFF);
	cs16w(O_CROWS, height);
	cs16w(O_CWIDTH, width);
	cs16w(O_CLINE, y2);
	surf = t->surface;
	cs16w(O_CSEG, surf->seg);
	font = far_of(t->font);
	fdi = font.off;
	si = (uint16_t)((rd8(font.s, (uint16_t)(bp + fdi + 0x104)) |
	                 rd8(font.s, (uint16_t)(bp + fdi + 0x204)) << 8) + fdi);
	c2 = rd8(font.s, (uint16_t)(fdi + 2));
	c3 = rd8(font.s, (uint16_t)(fdi + 3));
	es = seg_of(cs16(O_CSEG));
	if (t->fg != c2 || t->bg != c3) {
		/* 497E: the font's two colours mapped to the window's, FFh transparent */
		cs8w((uint16_t)(O_MAP + c2), t->fg);
		cs8w((uint16_t)(O_MAP + c3), t->bg);
		do {
			di = (uint16_t)(line2(surf->lines, cs16(O_CLINE)) + t->curX);
			for (cx = cs16(O_CWIDTH); cx; cx--) {
				uint8_t m = cs8((uint16_t)(O_MAP + lodsb(font.s, &si)));
				if (m != 0xFF)
					wr8(es, di, m);
				di++;
			}
			cs16w(O_CLINE, (uint16_t)(cs16(O_CLINE) + 2));
			cs16w(O_CROWS, (uint16_t)(cs16(O_CROWS) - 1));
		} while (cs16(O_CROWS));
		cs8w((uint16_t)(O_MAP + c3), c3);
		cs8w((uint16_t)(O_MAP + c2), c2);
	} else {
		/* 49E8: the font's own colours: a plain copy */
		do {
			di = (uint16_t)(line2(surf->lines, cs16(O_CLINE)) + t->curX);
			movs(es, &di, font.s, &si, cs16(O_CWIDTH));
			cs16w(O_CLINE, (uint16_t)(cs16(O_CLINE) + 2));
			cs16w(O_CROWS, (uint16_t)(cs16(O_CROWS) - 1));
		} while (cs16(O_CROWS));
	}
	/* 4A20 */
	t->curX = (int16_t)(t->curX + cs16(O_CWIDTH));
	if (t->curX > surf->right)
		t->curX = surf->right;
	cs16w(O_BUSY, (uint16_t)(cs16(O_BUSY) - 1));
	flush();
}

/* ---- +04 (4A66), +06 (4A3F): a line of the text window ---- */

void TM_04(uint16_t seg, const uint16_t *lines, int16_t fromY, int16_t toY, int16_t left, int16_t right)
{
	uint16_t si, di, cx;
	Seg es = seg_of(seg);

	if (busy())
		return;
	cs16w(O_BUSY, (uint16_t)(cs16(O_BUSY) + 1));
	cx = (uint16_t)(right - left + 1);
	si = (uint16_t)(line(lines, (uint16_t)fromY) + left);
	di = (uint16_t)(line(lines, (uint16_t)toY) + left);
	movs(es, &di, es, &si, cx);
	cs16w(O_BUSY, (uint16_t)(cs16(O_BUSY) - 1));
	flush();
}

void TM_06(uint16_t seg, const uint16_t *lines, int16_t y, int16_t left, int16_t right, int16_t color)
{
	uint16_t di;

	if (busy())
		return;
	cs16w(O_BUSY, (uint16_t)(cs16(O_BUSY) + 1));
	di = (uint16_t)(line(lines, (uint16_t)y) + left);
	stos(seg_of(seg), &di, (uint8_t)color, (uint16_t)(right - left + 1));
	cs16w(O_BUSY, (uint16_t)(cs16(O_BUSY) - 1));
	flush();
}

/* ---- +08 (4A99): the colours of a window ---- */

void TM_08(struct TmSurface *s, uint8_t *used)
{
	uint16_t w = (uint16_t)(s->right - s->left + 1);
	int16_t r = (int16_t)(s->bottom - s->top);
	Seg es = seg_of(s->seg);

	do {
		uint16_t si = (uint16_t)(line(s->lines, (uint16_t)(s->top + r)) + s->left);
		uint16_t cx = w;
		do
			used[lodsb(es, &si)] = 1;
		while (--cx);
		r--;
	} while (r >= 0);
}

/* ---- +0A (4B13), +0C (4AED): the DAC ---- */

void TM_0A(int16_t index, struct TmRGB *c)
{
	if (!c)
		return;
	vga_dac_read_index((uint8_t)index);
	c->r = vga_dac_read_data();
	c->g = vga_dac_read_data();
	c->b = vga_dac_read_data();
}

void TM_0C(int16_t index, const struct TmRGB *c)
{
	vga_dac_write_index((uint8_t)index);
	vga_dac_write_data((uint8_t)c->r);
	vga_dac_write_data((uint8_t)c->g);
	vga_dac_write_data((uint8_t)c->b);
}

/* ---- +0E (0E86), +32 (1153): a shape ---- */

/* 0F96 / 10A6 / 10F2: a packed run of total pixels: count * 2 + 1 then a colour, or
 * count * 2 then count pixels */
static void unpack(Seg ds, uint16_t *si, Seg es, uint16_t *di, uint16_t total)
{
	uint16_t bx = total;

	for (;;) {
		uint8_t al = lodsb(ds, si);
		uint16_t cnt = al >> 1;
		if (!(al & 1)) {
			movs(es, di, ds, si, cnt);
			bx = (uint16_t)(bx - cnt);
			if (!bx)
				return;
		} else {
			bx = (uint16_t)(bx - cnt);
			stos(es, di, lodsb(ds, si), cnt);
			if (!bx)
				return;
		}
	}
}

/* TM_32's: every pixel the colour; the unclipped form (1290) skips nothing for literal
 * pixels (its JAE is the wrong way round), the clipped forms (13CE, 142C) skip them */
static void unpack32(Seg ds, uint16_t *si, Seg es, uint16_t *di, uint16_t total, int skip)
{
	uint16_t bx = total;
	uint8_t color = (uint8_t)cs16(O_COLOR32);

	for (;;) {
		uint8_t al = lodsb(ds, si);
		uint16_t cnt = al >> 1;
		if (al & 1)
			(*si)++;
		else if (skip)
			*si = (uint16_t)(*si + cnt);
		bx = (uint16_t)(bx - cnt);
		stos(es, di, color, cnt);
		if (!bx)
			return;
	}
}

/* 10D1: skip a packed run */
static void skip_packed(Seg ds, uint16_t *si, uint16_t cx)
{
	do {
		uint8_t al = lodsb(ds, si);
		uint16_t cnt;
		(*si)++;
		cnt = al >> 1;
		if (!(al & 1))
			*si = (uint16_t)(*si + cnt - 1);
		cx = (uint16_t)(cx - cnt);
	} while (cx);
}

static void draw_shape(struct TmSurface *s, int16_t x, int16_t y, void *shapes, uint16_t n, int solid)
{
	const uint16_t *lines;
	void *m;
	Far p;
	Seg ds, es;
	uint16_t si, di, ax, cx, dx;
	uint8_t color;

	if (busy())
		return;
	enter();
	m = ems_map(shapes);
	if (!m)
		goto done;
	/* 0EBB: the surface, x, y (and TM_32's colour) are kept before the lookup */
	cs16w(O_SSEG, s->seg);
	lines = s->lines;
	cs16w(O_SLEFT, (uint16_t)s->left);
	cs16w(O_STOP, (uint16_t)s->top);
	cs16w(O_SRIGHT, (uint16_t)s->right);
	cs16w(O_SBOTTOM, (uint16_t)s->bottom);
	cs16w(O_SX, (uint16_t)x);
	cs16w(O_SY, (uint16_t)y);
	if (solid)
		cs16w(O_COLOR32, (uint16_t)((solid & 0xFF) * 0x101));
	if (!shape_in(m, n, &p))
		goto done;
	color = (uint8_t)cs16(O_COLOR32);
	es = seg_of(cs16(O_SSEG));
	ds = p.s;
	si = p.off;
	/* 0F27: inside the window? */
	if ((int16_t)(rd16(ds, si) + cs16(O_SX)) > cs16s(O_SRIGHT) ||
	    (int16_t)(cs16(O_SX) - rd16(ds, (uint16_t)(si + 2))) < cs16s(O_SLEFT) ||
	    (int16_t)(cs16(O_SY) - rd16(ds, (uint16_t)(si + 4))) < cs16s(O_STOP) ||
	    (int16_t)(rd16(ds, (uint16_t)(si + 6)) + cs16(O_SY)) > cs16s(O_SBOTTOM))
		goto clipped;
	/* 0F60: no clipping */
	si += 8;
	for (;;) {
		ax = lodsw(ds, &si);
		if (!ax)
			goto done;
		cx = ax;
		di = (uint16_t)(lodsw(ds, &si) + cs16(O_SX));
		ax = (uint16_t)(lodsw(ds, &si) + cs16(O_SY));
		di = (uint16_t)(di + line(lines, ax));
		if (!(cx & 1)) {
			cx >>= 1;
			if (solid) {
				si = (uint16_t)(si + cx);
				stos(es, &di, color, cx);
			} else {
				movs(es, &di, ds, &si, cx);
			}
		} else if (solid) {
			unpack32(ds, &si, es, &di, cx >> 1, 0);
		} else {
			unpack(ds, &si, es, &di, cx >> 1);
		}
	}
clipped:
	/* 0FCD */
	si += 8;
	for (;;) {
		int packed;
		uint16_t t;

		ax = lodsw(ds, &si);
		packed = ax & 1;
		ax >>= 1;
		if (!ax)
			goto done;
		cx = ax;
		dx = (uint16_t)(lodsw(ds, &si) + cs16(O_SX));
		ax = (uint16_t)(lodsw(ds, &si) + cs16(O_SY));
		if ((int16_t)ax < cs16s(O_STOP) || (int16_t)ax > cs16s(O_SBOTTOM) ||
		    (int16_t)dx > cs16s(O_SRIGHT) || (int16_t)(uint16_t)(dx + cx - 1) < cs16s(O_SLEFT)) {
			/* 104D / 10D1: not on the window */
			if (!packed)
				si = (uint16_t)(si + cx);
			else
				skip_packed(ds, &si, cx);
			continue;
		}
		di = (uint16_t)(line(lines, ax) + dx);
		if (!packed) {
			/* 1019 */
			if (cs16s(O_SLEFT) > (int16_t)dx) {
				ax = (uint16_t)(cs16(O_SLEFT) - dx);
				cx = (uint16_t)(cx - ax);
				si = (uint16_t)(si + ax);
				di = (uint16_t)(di + ax);
				dx = (uint16_t)(dx + ax);
			}
			t = (uint16_t)(dx + cx - 1);
			if ((int16_t)t > cs16s(O_SRIGHT)) {
				dx = (uint16_t)(t - cs16(O_SRIGHT));
				cx = (uint16_t)(cx - dx);
				if (solid) {
					si = (uint16_t)(si + cx);
					stos(es, &di, color, cx);
				} else {
					movs(es, &di, ds, &si, cx);
				}
				si = (uint16_t)(si + dx);
			} else if (solid) {
				si = (uint16_t)(si + cx);
				stos(es, &di, color, cx);
			} else {
				movs(es, &di, ds, &si, cx);
			}
		} else {
			/* 1093 */
			uint16_t over = (uint16_t)((uint16_t)(dx + cx - 1) - cs16(O_SRIGHT));
			uint16_t from = (uint16_t)(dx - cs16(O_SLEFT));
			if ((int16_t)dx < cs16s(O_SLEFT) || (int16_t)over > 0) {
				/* 10E4: unpack into CS:0034, then copy the part on the window */
				uint16_t bdi = O_RUNBUF, bsi = O_RUNBUF;
				Seg cs = the_cs();
				cs16w(O_RCLIP, over);
				if (solid)
					unpack32(ds, &si, cs, &bdi, cx, 1);
				else
					unpack(ds, &si, cs, &bdi, cx);
				if ((int16_t)from < 0) {
					cx = (uint16_t)(cx + from);
					bsi = (uint16_t)(bsi - from);
					di = (uint16_t)(di - from);
				}
				if (cs16s(O_RCLIP) > 0)
					cx = (uint16_t)(cx - cs16(O_RCLIP));
				movs(es, &di, cs, &bsi, cx);
			} else if (solid) {
				unpack32(ds, &si, es, &di, cx, 1);
			} else {
				unpack(ds, &si, es, &di, cx);
			}
		}
	}
done:
	leave();
}

void TM_0E(struct TmSurface *s, int16_t x, int16_t y, void *shapes, uint16_t n)
{
	draw_shape(s, x, y, shapes, n, 0);
}

void TM_32(struct TmSurface *s, int16_t x, int16_t y, void *shapes, uint16_t n, int16_t color)
{
	draw_shape(s, x, y, shapes, n, 0x100 | (color & 0xFF));
}

/* ---- +10 (14A0), +12 (1636), +14 (17CC): a shape's box ---- */

/* 1523..15C9: the box of shape p at x, y clipped to s; 0: not on it */
static int shape_box(struct TmSurface *s, Far p, int16_t x, int16_t y)
{
	Seg es = p.s;
	uint16_t si = p.off, ax;

	ax = (uint16_t)(rd16(es, si) + rd16(es, (uint16_t)(si + 2)) + 1);
	cs16w(O_MW0, ax);
	cs16w(O_MW, ax);
	ax = (uint16_t)(rd16(es, (uint16_t)(si + 6)) + rd16(es, (uint16_t)(si + 4)) + 1);
	cs16w(O_MH0, ax);
	cs16w(O_MH, ax);
	ax = (uint16_t)(x - rd16(es, (uint16_t)(si + 2)));
	if ((int16_t)ax > s->right)
		return 0;
	cs16w(O_MX0, ax);
	cs16w(O_MLEFT, ax);
	if (!(s->left < cs16s(O_MLEFT))) {
		cs16w(O_MW, (uint16_t)(cs16(O_MW) - (uint16_t)(s->left - cs16(O_MLEFT))));
		cs16w(O_MLEFT, (uint16_t)s->left);
	}
	ax = (uint16_t)(y - rd16(es, (uint16_t)(si + 4)));
	if ((int16_t)ax > s->bottom)
		return 0;
	cs16w(O_MY0, ax);
	cs16w(O_MTOP, ax);
	if (!(s->top < cs16s(O_MTOP))) {
		cs16w(O_MH, (uint16_t)(cs16(O_MH) - (uint16_t)(s->top - cs16(O_MTOP))));
		cs16w(O_MTOP, (uint16_t)s->top);
	}
	ax = (uint16_t)(x + rd16(es, si));
	if ((int16_t)ax < s->left)
		return 0;
	if ((int16_t)ax > s->right)
		cs16w(O_MW, (uint16_t)(cs16(O_MW) - (uint16_t)(ax - s->right)));
	ax = (uint16_t)(y + rd16(es, (uint16_t)(si + 6)));
	if ((int16_t)ax < s->top)
		return 0;
	if ((int16_t)ax > s->bottom)
		cs16w(O_MH, (uint16_t)(cs16(O_MH) - (uint16_t)(ax - s->bottom)));
	return 1;
}

static void save_restore(struct TmSurface *s, void *buf, int16_t x, int16_t y, void *shapes, uint16_t n, int restore)
{
	Far p, b;
	Seg sseg;
	uint16_t bi, row;

	if (busy())
		return;
	enter();
	if (!shape_of(shapes, n, &p) || !shape_box(s, p, x, y))
		goto done;
	bi = (uint16_t)((uint16_t)((cs16(O_MTOP) - cs16(O_MY0)) * cs16(O_MW0)) + (uint16_t)(cs16(O_MLEFT) - cs16(O_MX0)));
	b = far_of(buf);
	cs16w(O_MSEG, restore ? (uint16_t)(b.s.host ? 0 : b.s.base >> 4) : s->seg);
	bi = (uint16_t)(bi + b.off);
	sseg = seg_of(s->seg);
	row = cs16(O_MTOP);
	do {
		uint16_t so = (uint16_t)(line(s->lines, row) + cs16(O_MLEFT));
		if (restore)
			movs(sseg, &so, b.s, &bi, cs16(O_MW));
		else
			movs(b.s, &bi, sseg, &so, cs16(O_MW));
		bi = (uint16_t)(bi - cs16(O_MW) + cs16(O_MW0));
		row++;
		cs16w(O_MH, (uint16_t)(cs16(O_MH) - 1));
	} while (cs16(O_MH));
done:
	leave();
}

void TM_10(struct TmSurface *s, void *buf, int16_t x, int16_t y, void *shapes, uint16_t n)
{
	save_restore(s, buf, x, y, shapes, n, 0);
}

void TM_12(struct TmSurface *s, void *buf, int16_t x, int16_t y, void *shapes, uint16_t n)
{
	save_restore(s, buf, x, y, shapes, n, 1);
}

void TM_14(struct TmSurface *s, int16_t x, int16_t y, void *shapes, uint16_t n, int16_t color)
{
	Far p;
	Seg es;
	uint16_t row;

	if (busy())
		return;
	enter();
	if (!shape_of(shapes, n, &p) || !shape_box(s, p, x, y))
		goto done;
	es = seg_of(s->seg);
	row = cs16(O_MTOP);
	do {
		uint16_t di = (uint16_t)(line(s->lines, row) + cs16(O_MLEFT));
		stos(es, &di, (uint8_t)color, cs16(O_MW));
		row++;
		cs16w(O_MH, (uint16_t)(cs16(O_MH) - 1));
	} while (cs16(O_MH));
done:
	leave();
}

/* ---- +16 (198F), +18 (192F): whole windows ---- */

void TM_16(struct TmSurface *from, struct TmSurface *to)
{
	Seg es = seg_of(to->seg), ds;
	uint16_t w, h, cx, rf, rt;

	if (busy())
		return;
	enter();
	cs16w(O_MSEG, from->seg);
	cs16w(O_MLEFT, (uint16_t)from->left);
	cs16w(O_DLEFT, (uint16_t)to->left);
	cx = (uint16_t)(to->right - to->left + 1);
	w = (uint16_t)(from->right - from->left + 1);
	if (w > cx)
		w = cx;
	cx = (uint16_t)(to->bottom - to->top + 1);
	h = (uint16_t)(from->bottom - from->top + 1);
	if (h > cx)
		h = cx;
	ds = seg_of(cs16(O_MSEG));
	rf = (uint16_t)from->top;
	rt = (uint16_t)to->top;
	do {
		uint16_t si = (uint16_t)(line(from->lines, rf++) + cs16(O_MLEFT));
		uint16_t di = (uint16_t)(line(to->lines, rt++) + cs16(O_DLEFT));
		movs(es, &di, ds, &si, w);
	} while (--h);
	leave();
}

void TM_18(struct TmSurface *s, int16_t color)
{
	Seg es = seg_of(s->seg);
	uint16_t w, h, row;

	if (busy())
		return;
	enter();
	w = (uint16_t)(s->right - s->left + 1);
	h = (uint16_t)(s->bottom - s->top + 1);
	row = (uint16_t)s->top;
	do {
		uint16_t di = (uint16_t)(line(s->lines, row++) + s->left);
		stos(es, &di, (uint8_t)color, w);
	} while (--h);
	leave();
}

/* ---- +1A (3762), +1C (37B4): a pixel ---- */

void TM_1A(struct TmSurface *s, int16_t x, int16_t y, int16_t color)
{
	if (busy())
		return;
	enter();
	if (y <= s->bottom && y >= s->top && x >= s->left && x <= s->right)
		wr8(seg_of(s->seg), (uint16_t)(x + line(s->lines, (uint16_t)y)), (uint8_t)color);
	leave();
}

int16_t TM_1C(struct TmSurface *s, int16_t x, int16_t y)
{
	uint16_t ax = 0xFFFF;

	if (y <= s->bottom && y >= s->top && x >= s->left && x <= s->right)
		ax = (uint16_t)(0xFF00 | rd8(seg_of(s->seg), (uint16_t)(x + line(s->lines, (uint16_t)y))));
	leave();
	return (int16_t)ax;
}

/* ---- +24 (37F2), +26 (3896): rectangles ---- */

void TM_24(struct TmSurface *s, int16_t x1, int16_t y1, int16_t x2, int16_t y2, int16_t color)
{
	Seg es = seg_of(s->seg);
	uint16_t si, cx;

	cs16w(O_RCOLOR, (uint16_t)((color & 0xFF) * 0x101));
	cx = (uint16_t)x1;
	if ((int16_t)cx > s->right)
		goto done;
	if ((int16_t)cx < s->left)
		cx = (uint16_t)s->left;
	cs16w(O_RX1, cx);
	cx = (uint16_t)x2;
	if ((int16_t)cx < s->left)
		goto done;
	if ((int16_t)cx > s->right)
		cx = (uint16_t)s->right;
	cs16w(O_RX2, cx);
	cs16w(O_STOP, (uint16_t)(s->top << 1));
	cs16w(O_SBOTTOM, (uint16_t)(s->bottom << 1));
	cs16w(O_RCOUNT, (uint16_t)(y2 - y1));
	si = (uint16_t)(y1 << 1);
	do {
		if ((int16_t)si >= cs16s(O_STOP)) {
			uint16_t di;
			if ((int16_t)si > cs16s(O_SBOTTOM))
				goto done;
			di = cs16(O_RX1);
			cx = (uint16_t)(cs16(O_RX2) - di + 1);
			di = (uint16_t)(di + line2(s->lines, si));
			stos(es, &di, (uint8_t)cs16(O_RCOLOR), cx);
		}
		si += 2;
		cs16w(O_RCOUNT, (uint16_t)(cs16(O_RCOUNT) - 1));
	} while (cs16s(O_RCOUNT) >= 0);
done:
	leave();
}

static void hline(struct TmSurface *s, uint16_t y2)
{
	uint16_t di = cs16(O_RX1);
	uint16_t cx = (uint16_t)(cs16(O_RX2) - di + 1);

	di = (uint16_t)(di + line2(s->lines, y2));
	stos(seg_of(s->seg), &di, (uint8_t)cs16(O_RCOLOR), cx);
}

static void vline(struct TmSurface *s, uint16_t x)
{
	uint16_t si = cs16(O_OY1);

	do {
		wr8(seg_of(s->seg), (uint16_t)(x + line2(s->lines, si)), (uint8_t)cs16(O_RCOLOR));
		si += 2;
	} while ((int16_t)si <= cs16s(O_OY2));
}

void TM_26(struct TmSurface *s, int16_t x1, int16_t y1, int16_t x2, int16_t y2, int16_t color)
{
	uint16_t si, ax;

	cs16w(O_RCOLOR, (uint16_t)((color & 0xFF) * 0x101));
	cs16w(O_SLEFT, (uint16_t)s->left);
	cs16w(O_SRIGHT, (uint16_t)s->right);
	si = (uint16_t)x1;
	if ((int16_t)si > cs16s(O_SRIGHT))
		goto done;
	cs16w(O_OX1, si);
	if ((int16_t)si < cs16s(O_SLEFT))
		si = cs16(O_SLEFT);
	cs16w(O_RX1, si);
	si = (uint16_t)x2;
	if ((int16_t)si < cs16s(O_SLEFT))
		goto done;
	cs16w(O_OX2, si);
	if ((int16_t)si > cs16s(O_SRIGHT))
		si = cs16(O_SRIGHT);
	cs16w(O_RX2, si);
	cs16w(O_STOP, (uint16_t)(s->top << 1));
	cs16w(O_SBOTTOM, (uint16_t)(s->bottom << 1));
	ax = (uint16_t)(y1 << 1);
	if ((int16_t)ax > cs16s(O_SBOTTOM))
		goto done;
	cs16w(O_OY1, ax);
	ax = (uint16_t)(y2 << 1);
	if ((int16_t)ax < cs16s(O_STOP))
		goto done;
	cs16w(O_OY2, ax);
	/* 3932: the top and bottom lines */
	if (cs16s(O_OY1) >= cs16s(O_STOP)) {
		hline(s, cs16(O_OY1));
		cs16w(O_OY1, (uint16_t)(cs16(O_OY1) + 2));
	} else {
		cs16w(O_OY1, cs16(O_STOP));
	}
	if (cs16s(O_OY2) <= cs16s(O_SBOTTOM)) {
		hline(s, cs16(O_OY2));
		cs16w(O_OY2, (uint16_t)(cs16(O_OY2) - 2));
	} else {
		cs16w(O_OY2, cs16(O_SBOTTOM));
	}
	/* 39A8: the left and right columns */
	if (cs16s(O_OX1) >= cs16s(O_SLEFT)) {
		if (cs16s(O_OY1) > cs16s(O_OY2))
			goto done;
		vline(s, cs16(O_OX1));
	}
	if (cs16s(O_OX2) > cs16s(O_SRIGHT) || cs16s(O_OY1) > cs16s(O_OY2))
		goto done;
	vline(s, cs16(O_OX2));
done:
	leave();
}

/* ---- +2C (4BF6): the dissolve ---- */

void TM_2C(struct TmSurface *from, struct TmSurface *to, int16_t n)
{
	uint16_t ax, dx, cx, bx, bp, si, di;
	uint32_t lfsr, taps;
	Seg fs, ts;

	dx = rd16(seg_of(0x40), 0x63);
	dx = (uint16_t)((dx & 0xFF00) | (uint8_t)(dx + 6));
	cs16w(O_DSTATUS, dx);
	cs16w(O_DSTEP, (uint16_t)(((uint16_t)n << 3) - (uint16_t)n + 1));
	cs16w(O_DFSEG, from->seg);
	cs16w(O_DTSEG, to->seg);
	cs16w(O_DFROM + 0, (uint16_t)from->left);
	cs16w(O_DFROM + 2, (uint16_t)from->top);
	cs16w(O_DFROM + 4, (uint16_t)from->right);
	cs16w(O_DFROM + 6, (uint16_t)from->bottom);
	cs16w(O_DTO + 0, (uint16_t)to->left);
	cs16w(O_DTO + 2, (uint16_t)to->top);
	cs16w(O_DTO + 4, (uint16_t)to->right);
	cs16w(O_DTO + 6, (uint16_t)to->bottom);
	ax = (uint16_t)(cs16(O_DFROM + 4) - cs16(O_DFROM) + 1);
	cs16w(O_DW, ax);
	dx = (uint16_t)(cs16(O_DFROM + 6) - cs16(O_DFROM + 2) + 1);
	cs16w(O_DH, dx);
	cs16w(O_DFROM + 2, (uint16_t)(cs16(O_DFROM + 2) << 1));
	cs16w(O_DTO + 2, (uint16_t)(cs16(O_DTO + 2) << 1));
	lfsr = 3;
	cs16w(O_DXMASK, 1);
	cs16w(O_DSHIFT, 1);
	cx = 2;
	while ((ax >>= 1) != 0) {
		lfsr = lfsr << 1 | 1;
		cs16w(O_DXMASK, (uint16_t)(cs16(O_DXMASK) << 1 | 1));
		cs16w(O_DSHIFT, (uint16_t)(cs16(O_DSHIFT) + 1));
		cx++;
	}
	while ((dx >>= 1) != 0) {
		lfsr = lfsr << 1 | 1;
		cx++;
	}
	cs16w(O_DLFSR, (uint16_t)lfsr);
	cs16w(O_DLFSR + 2, (uint16_t)(lfsr >> 16));
	ax = (uint16_t)((uint32_t)cs16(O_DW) * cs16(O_DH));
	ax--;
	cs16w(O_DCOUNT, ax);
	ax = (uint16_t)(ax / cs16(O_DSTEP));
	cs16w(O_DSTEP, ax);
	bp = ax;
	bx = (uint16_t)(cx << 2);
	cs16w(O_DTAPS, cs16((uint16_t)(O_DTAPTAB + bx)));
	cs16w(O_DTAPS + 2, cs16((uint16_t)(O_DTAPTAB + 2 + bx)));
	fs = seg_of(cs16(O_DFSEG));
	ts = seg_of(cs16(O_DTSEG));
	for (;;) {
		uint8_t pix;
		lfsr = (uint32_t)cs16(O_DLFSR) | (uint32_t)cs16(O_DLFSR + 2) << 16;
		taps = (uint32_t)cs16(O_DTAPS) | (uint32_t)cs16(O_DTAPS + 2) << 16;
		lfsr = (lfsr & 1) ? (lfsr >> 1) ^ taps : lfsr >> 1;
		cs16w(O_DLFSR, (uint16_t)lfsr);
		cs16w(O_DLFSR + 2, (uint16_t)(lfsr >> 16));
		si = (uint16_t)(lfsr & cs16(O_DXMASK));
		di = (uint16_t)(lfsr >> cs16(O_DSHIFT));
		if (si >= cs16(O_DW) || di >= cs16(O_DH))
			continue;
		di <<= 1;
		pix = rd8(fs, (uint16_t)(line2(from->lines, (uint16_t)(cs16(O_DFROM + 2) + di)) + cs16(O_DFROM) + si));
		wr8(ts, (uint16_t)(line2(to->lines, (uint16_t)(cs16(O_DTO + 2) + di)) + cs16(O_DTO) + si), pix);
		if (--bp == 0) {
			/* 4D8A: wait for the vertical retrace */
			flush();
			if (retrace_fn)
				retrace_fn();
			bp = cs16(O_DSTEP);
		}
		cs16w(O_DCOUNT, (uint16_t)(cs16(O_DCOUNT) - 1));
		if (!cs16(O_DCOUNT))
			break;
	}
	/* 4DA8: the pixel the LFSR never gives */
	wr8(ts, (uint16_t)(line2(to->lines, cs16(O_DTO + 2)) + cs16(O_DTO)),
	    rd8(fs, (uint16_t)(line2(from->lines, cs16(O_DFROM + 2)) + cs16(O_DFROM))));
	flush();
}

/* ---- Not ported ----
 * +1E (3A12, a line, Bresenham, clipped), +20 (1A37, a filled triangle given as three
 * points), +22 (237F, a triangle shaded between three colours), +28 (401D, an ellipse's
 * outline, a line when a radius is 0) and +2A (441F, a filled ellipse): about 7 KB of the
 * driver's 12 KB of code. SAVAGE.EXE stores their addresses (tmdrv.c) but nothing calls
 * them: these stubs do what the originals do with the busy flag (return when it is set,
 * else leave it 0) and draw nothing. */

static void not_ported(void)
{
	if (busy())
		return;
	leave();
}

void TM_1E(struct TmSurface *s, int16_t x1, int16_t y1, int16_t x2, int16_t y2, int16_t color)
{
	(void)s; (void)x1; (void)y1; (void)x2; (void)y2; (void)color;
	not_ported();
}

void TM_20(struct TmSurface *s, const int16_t *points, int16_t color)
{
	(void)s; (void)points; (void)color;
	not_ported();
}

void TM_22(struct TmSurface *s, const int16_t *points, int16_t c1, int16_t c2, int16_t c3)
{
	(void)s; (void)points; (void)c1; (void)c2; (void)c3;
	not_ported();
}

void TM_28(struct TmSurface *s, int16_t x, int16_t y, int16_t rx, int16_t ry, int16_t color)
{
	(void)s; (void)x; (void)y; (void)rx; (void)ry; (void)color;
	not_ported();
}

void TM_2A(struct TmSurface *s, int16_t x, int16_t y, int16_t rx, int16_t ry, int16_t color)
{
	(void)s; (void)x; (void)y; (void)rx; (void)ry; (void)color;
	not_ported();
}
