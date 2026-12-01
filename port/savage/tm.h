/* Savage Empire's title graphics driver TM.DRV, its VGA entry, rewritten in C.
 *
 * In DOS, TM.DRV is an .lzc library with one driver per adapter; SAVAGE.EXE's LoadTM
 * (SRC_S/LIB/tmdrv.c) loads entry kind of it (kind 4 loads 2's): CONFIG.SE's V makes
 * D_2B68 0, so VGA is entry 0 (19935 bytes once unpacked, Origin's LZW). The image starts
 * with a header of word offsets, one per entry point; tmdrv.c takes 23 of them as far
 * pointers (header +02..+2C, +32) and stores EMS_map's address at header +2E. Word +00 is
 * the driver's busy flag: set while an entry draws, and read by the game's mouse code
 * (*D_201A != 0: the pointer is left alone); an entry called while it is set returns at
 * once. Everything else the driver keeps is at its offsets in its segment (CS:xxxx).
 *
 * The functions are named by header offset (TM_02 is header +02, drvPutChar), so that the
 * game's pointers map by token pasting. SAVAGE.EXE is Turbo C++ medium model: entries are
 * cdecl but for +08, +0A and +0C, which are pascal (RETF 4: their arguments here are in
 * the order the game writes them in C, the first pushed first); +02, +04 and +06 take
 * registers (the OSI library's TXTCHAR/TXTCOPY/TXTCLRLN), given here as arguments.
 *
 * Entries SAVAGE.EXE calls (callers in SRC_S/ and SRC_S/LIB, SRC_S/OSILIB):
 *   TM_02  drvPutChar  draw a character of the text window (TXTCHAR.ASM)
 *   TM_04  D_2020      copy a line of pixels (TXTCOPY.ASM: scrolling the text window)
 *   TM_06  D_2024      fill a line of pixels (TXTCLRLN.ASM)
 *   TM_08  D_2BD6      mark the colours a surface's window uses (PALUSED.C)
 *   TM_0A  D_2B84      read a DAC entry (PALSAVE.C, FADEIN.C, FADEOUT.C)
 *   TM_0C  D_2B88      write a DAC entry (the same)
 *   TM_0E  D_2BC6      draw a shape (main.c, title.c, sprites.c)
 *   TM_10  D_3530      save the box under a shape (MOUSESAV.ASM)
 *   TM_12  D_2B3A      put that box back (MOUSERST.ASM)
 *   TM_14  D_3534      fill a shape's box with a colour (main.c)
 *   TM_16  D_2BBA      copy a surface onto another (main.c, title.c)
 *   TM_18  D_3516      clear a surface (main.c, title.c, screen.c, surface.c)
 *   TM_1A  D_2B8C      put a pixel (CALIBDRV.ASM)
 *   TM_1C  D_2B34      read a pixel (CALIBDRV.ASM, FADEIN.C)
 *   TM_24  D_2B90      fill a rectangle (main.c: the text cursor)
 *   TM_2C  D_34FE      dissolve a surface onto another (main.c)
 * Entries it never calls:
 *   TM_26  D_34EE      a rectangle's outline (ported)
 *   TM_32  D_2BBE      a shape in one colour (ported)
 *   TM_1E  D_2B62      a line            \
 *   TM_20  D_353A      a filled triangle  |  not ported: some 7 KB of code no caller
 *   TM_22  D_352C      a shaded triangle  |  reaches; the stubs only take and drop the
 *   TM_28  D_2BA8      an ellipse         |  busy flag, see tm.c
 *   TM_2A  D_2BB2      a filled ellipse  /
 *
 * Memory: surfaces are the game's struct tSurface as the host compiles it (lines is a
 * host pointer, seg a DOS segment of the dosmem arena: pixel (x, y) is at
 * MK_FP(seg, lines[y] + x), the offset wrapping at 64 KB as in DOS); the screen is the
 * arena's own A000:0000. Far pointers the game passes (shapes, the save buffer, the
 * font) are host pointers, turned back into segment:offset when they are in the arena.
 *
 * port/tests/tm_diff.py compares this C with the original driver run in Unicorn.
 */
#ifndef TM_H
#define TM_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#pragma pack(push, 1)

/* struct tSurface of SRC_S/LIB/surface.c, as the host compiles it */
struct TmSurface {
	uint16_t seg;        /* +00 segment of the pixels */
	uint16_t *lines;     /* +02 offset of each line, indexed by y (from 0, not top) */
	int16_t left;        /* +04 the clipping window (inclusive) */
	int16_t top;
	int16_t right;
	int16_t bottom;
	char *pixels;        /* +0C the memory allocated for it (not read by the driver) */
};

/* struct tText of SRC_S/main.c and SRC_S/OSILIB/TXTPRINT.C */
struct TmText {
	struct TmSurface *surface;
	int16_t curX, curY;
	void *font;          /* height (word), fg, bg (bytes), widths [256], offsets lo [256], hi [256] */
	uint8_t fg, bg;
	char *buffer;
	char *bufPtr;
	char justify;
};

/* struct tRGB of SRC_S/OSILIB/PALSAVE.C: 6-bit components in words */
struct TmRGB {
	int16_t r, g, b;
};

#pragma pack(pop)

/* EMS_map as the driver calls it (through header +2E): the pointer, mapped; 0 on failure */
typedef void *TmEmsMapFn(void *p);

/* The driver's image: the LZC-loaded VGA entry (19935 bytes; D_201A in the game), which
 * becomes the driver's segment, so that the busy flag (+00) is where the game reads it.
 * 0: a built-in copy of the image's data. Also hands the screen (A000:0000 of the arena)
 * and the DAC (vga_palette) to the platform. */
void TM_attach(void *image);
/* What LoadTM's store of EMS_map at header +2E becomes on the host: a host pointer does
 * not fit the 4 bytes DOS has there (+32 on is the driver's run buffer). 0 (the default):
 * pointers are used as they are. */
void TM_set_ems_map(TmEmsMapFn *fn);
/* The driver's segment (the attached image, or the built-in copy). */
uint8_t *tm_segment(void);
/* What TM_2C calls where the original waits for the vertical retrace (every so many
 * pixels of the dissolve). 0 (the default): no wait. */
void tm_set_retrace(void (*fn)(void));

/* +02: draw character ch (AL) of t's font at t->curX and the line whose index * 2 is y2
 * (SI) of t's surface: height (CX) rows, width (DX) pixels; the font's own two colours
 * (font +2, +3) become t->fg and t->bg, FFh pixels are left alone (when both colours are
 * the font's own, every pixel is copied). Then t->curX += width, at most the surface's
 * right. */
void TM_02(int16_t ch, struct TmText *t, uint16_t height, uint16_t width, uint16_t y2);
/* +04: copy pixels left..right of line fromY to line toY (ES = seg, SI = lines). */
void TM_04(uint16_t seg, const uint16_t *lines, int16_t fromY, int16_t toY, int16_t left, int16_t right);
/* +06: fill pixels left..right of line y with color (AL). */
void TM_06(uint16_t seg, const uint16_t *lines, int16_t y, int16_t left, int16_t right, int16_t color);
/* +08 (pascal): used[c] = 1 for every colour c in s's window. */
void TM_08(struct TmSurface *s, uint8_t *used);
/* +0A (pascal): DAC entry index into *c (nothing when c is 0). */
void TM_0A(int16_t index, struct TmRGB *c);
/* +0C (pascal): *c into DAC entry index. */
void TM_0C(int16_t index, const struct TmRGB *c);
/* +0E: draw shape n of the shape table shapes (dword size, dword offsets; each shape:
 * extents right, left, up, down, then runs: length * 2 (+1: packed), x, y, pixels) at
 * x, y on s, clipped to its window. Nothing when n is past the table. */
void TM_0E(struct TmSurface *s, int16_t x, int16_t y, void *shapes, uint16_t n);
/* +10: save the box of shape n at x, y (clipped to s) into buf, row after row. */
void TM_10(struct TmSurface *s, void *buf, int16_t x, int16_t y, void *shapes, uint16_t n);
/* +12: put back what TM_10 saved. */
void TM_12(struct TmSurface *s, void *buf, int16_t x, int16_t y, void *shapes, uint16_t n);
/* +14: fill the box of shape n at x, y (clipped to s) with color. */
void TM_14(struct TmSurface *s, int16_t x, int16_t y, void *shapes, uint16_t n, int16_t color);
/* +16: copy from's window onto to's (the smaller width and height of the two). */
void TM_16(struct TmSurface *from, struct TmSurface *to);
/* +18: fill s's window with color. */
void TM_18(struct TmSurface *s, int16_t color);
/* +1A: pixel x, y of s (when in its window) = color. */
void TM_1A(struct TmSurface *s, int16_t x, int16_t y, int16_t color);
/* +1C: pixel x, y of s: FFxxh (xx the colour), FFFFh outside the window. Does not test
 * the busy flag but clears it. */
int16_t TM_1C(struct TmSurface *s, int16_t x, int16_t y);
/* +1E, +20, +22, +28, +2A: not ported (never called; see tm.c). */
void TM_1E(struct TmSurface *s, int16_t x1, int16_t y1, int16_t x2, int16_t y2, int16_t color);
void TM_20(struct TmSurface *s, const int16_t *points, int16_t color);
void TM_22(struct TmSurface *s, const int16_t *points, int16_t c1, int16_t c2, int16_t c3);
/* +24: fill x1..x2, y1..y2 (clipped) with color. Does not test the busy flag but clears it. */
void TM_24(struct TmSurface *s, int16_t x1, int16_t y1, int16_t x2, int16_t y2, int16_t color);
/* +26: the outline of x1..x2, y1..y2 (clipped) in color. Busy flag as TM_24. */
void TM_26(struct TmSurface *s, int16_t x1, int16_t y1, int16_t x2, int16_t y2, int16_t color);
void TM_28(struct TmSurface *s, int16_t x, int16_t y, int16_t rx, int16_t ry, int16_t color);
void TM_2A(struct TmSurface *s, int16_t x, int16_t y, int16_t rx, int16_t ry, int16_t color);
/* +2C: copy from's window onto to's pixel by pixel in an LFSR order, waiting for the
 * retrace every (w * h - 1) / (7 * n + 1) pixels (n the speed: 0 the slowest). The
 * busy flag is not used. */
void TM_2C(struct TmSurface *from, struct TmSurface *to, int16_t n);
/* +32: shape n as TM_0E but every pixel color (the original's packed runs skip no
 * literal pixels when the shape is not clipped: reproduced). */
void TM_32(struct TmSurface *s, int16_t x, int16_t y, void *shapes, uint16_t n, int16_t color);

#ifdef __cplusplus
}
#endif

#endif
