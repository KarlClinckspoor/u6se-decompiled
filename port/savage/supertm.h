/* SAVAGE.EXE's second title driver, SUPERTM.DRV, VGA entry, rewritten in C (supertm.c).
 *
 * In DOS SUPERTM.DRV is an LZC library with one entry per adapter (0 VGA, 1 EGA, 3 Tandy;
 * entry 2 is empty and kind 4 loads kind 2's, see SRC_S/LIB/tmdrv.c LoadSuperTM). SAVAGE.EXE
 * loads it after TM.DRV with LZC_load(name, kind, 0, 12h, 0) and calls it through far
 * pointers made of the image's segment and the offsets in its header:
 *
 *   +00  word: busy flag. 1 while STM_02/STM_04 run; SAVAGE.EXE's timer and mouse code
 *        (events.asm EvtPollMouse, OSILIB MOUSEHID/MOUSESRV) leave the mouse alone while
 *        TM.DRV's or this word is nonzero. STM_06/08/0A do not set it.
 *   +02  STM_02  D_2BDC  draw a frame of a shape, scaled, rotated and flipped
 *   +04  STM_04  D_2BA4  fill the (clipped) rectangle STM_06 would report with a colour
 *   +06  STM_06  D_2B6A  the rectangle a frame would cover (without drawing)
 *   +08  STM_08  D_2B30  copy a list of horizontal spans from one surface to another
 *   +0A  STM_0A  D_2B94  fill a surface with noise (bit 0 of BIOS ROM bytes) n times
 *   +0C  dword: EMS_map, written by LoadSuperTM; STM_02/04/06 map the shape pointer
 *        with it first (and give up when it returns a null segment).
 *
 * The VGA entry (entry 0, 18258 bytes packed, 30053 unpacked) is a rotating, scaling shape
 * renderer for mode 13h (one byte a pixel). SAVAGE.EXE only calls STM_02 and STM_06, from
 * the title (SRC_S/title.c: TITLE.LZC's shapes, angle 0, no flip, scale 0100h and up for the
 * letters flying apart, about 0033h..0100h for the mountains); STM_04/08/0A are not called.
 *
 * Calling convention: Turbo C++ medium model, cdecl (the caller pops), near data. The game
 * calls through unprototyped pointers (int (*)()), so every argument here is an int (or a
 * pointer) as the default promotions pass it.
 *
 * Arguments of STM_02/04/06 (the words at [bp+06]..[bp+18]):
 *   surf   near struct tSurface * (SRC_S/LIB/surface.c): pixels' segment, lines (offset of
 *          each line of the segment, indexed by y), clipping window left, top, right,
 *          bottom (inclusive). The driver draws into seg:lines[y]+x.
 *   x, y   where the frame's hot spot goes
 *   shape  far pointer to a shape file (an LZC entry: dword size, then a dword offset per
 *          frame, from the shape's start); frame n must have offset table entry n
 *          (n + 1 < first offset / 4) or nothing happens
 *   frame  the frame number
 *   angle  degrees, -360..359 (negative ones get 360 added once)
 *   scale  8.8 fixed point: 0100h is the original size; below it the shape shrinks,
 *          above it it grows (0100h with angle 0 and no flip takes a plain copying path)
 *   flip   XORed into the angle class: 10h mirrors left-right, 20h top-bottom (180 degrees
 *          is 30h); other values make the original jump through other words of its tables
 *   STM_04 color   the fill colour (its low byte)
 *   STM_06 r       near int16 r[4]: left, top, right, bottom of the frame on the surface
 *                  (clipped against nothing); returns 1, or 0 when the frame is wholly
 *                  outside the clipping window or does not exist (r is then not written)
 *
 * A frame: words right extent, left extent, top extent, bottom extent (from the hot spot),
 * then runs: word count * 2 + packed, word x, word y (from the hot spot), the pixels; a
 * packed run is made of sub-runs: byte n * 2 + 1 then one byte repeated n times, or byte
 * n * 2 then n bytes. A count of 0 ends the frame; runs are sorted by y.
 *
 * Every byte of colour is drawn (no transparent colour).
 *
 * Port notes:
 *   - STM_attach(image) must be called with the LZC-loaded entry before any other call; the
 *     driver keeps its variables in the image at their DOS offsets (the busy word the game
 *     reads, the tables, the scratch variables 052Eh..06D7h, STM_02's colour byte at 15E8h,
 *     STM_0A's seed at 74C2h). Writing the 8-byte host pointer of EMS_map into +0C, as
 *     LoadSuperTM does in DOS with a 4-byte one, would overwrite the cosine table at +10h:
 *     the host must not do that (the C calls EMS_map, runtime/wou/ems.c, directly).
 *   - The near pointers the driver keeps (the surface's lines table, copied to 0575h with
 *     the clipping window) are the 16-bit stand-in STM_LINES_NEAR in C. Some clipped paths
 *     read lines far outside the table (DOS reads whatever follows in the data segment);
 *     here those read 0 (see stm_lines_mirror), so such rows land elsewhere than in DOS,
 *     inside the surface's segment as in DOS.
 *   - Inputs that make the original misbehave are not supported: a frame number whose
 *     (n + 1) * 4 wraps to a small value (n >= 3FFFh) or bad shape data draws garbage into
 *     the driver itself in DOS; a packed run over 320 pixels overwrites 06C2h when unpacked.
 *   - A divide overflow, which in DOS would end the program through Turbo C's int 0
 *     handler, makes the entry return early with stm_divide_error set (and calls
 *     stm_on_divide_error when it is set).
 *   - STM_0A reads F000:xxxx, the BIOS ROM in a PC: here whatever the DOS arena holds there.
 *   - Writes that land in A000:0000-FFFF call plat_video_dirty() once per call.
 */
#ifndef SUPERTM_H
#define SUPERTM_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* the 16-bit near offset the C pretends a surface's lines table has (kept at 0575h) */
#define STM_LINES_NEAR 0x1000u

#pragma pack(push, 1)
/* struct tSurface of SRC_S/LIB/surface.c as the host compiles it (compat.h packs) */
struct StmSurface {
	uint16_t seg;          /* segment of the pixels */
	uint16_t *lines;       /* offset of each line, indexed by y */
	int16_t left, top, right, bottom;
	void *pixels;
};
#pragma pack(pop)

/* the LZC-loaded VGA entry of SUPERTM.DRV (30053 bytes); kept and written to */
void STM_attach(void *image);

int STM_02(struct StmSurface *surf, int x, int y, void *shape, int frame, int angle, int scale, int flip);
int STM_04(struct StmSurface *surf, int x, int y, void *shape, int frame, int angle, int scale, int flip, int color);
int STM_06(struct StmSurface *surf, int x, int y, void *shape, int frame, int angle, int scale, int flip, int16_t *r);
/* list: near pointer (in the game's data) to words: two not read, dx, dy, then records x, y,
 * n (n bytes from src at (x - dx, y - dy) to dst at (x, y)) up to an x of FFFFh */
void STM_08(struct StmSurface *src, struct StmSurface *dst, const uint16_t *list);
/* n passes over the window: each pixel colour or 0 by bit 0 of a ROM byte */
void STM_0A(struct StmSurface *surf, int n, int color);

/* set when an entry stopped on a divide overflow (cleared at each call) */
extern int stm_divide_error;
extern void (*stm_on_divide_error)(void);
/* set (and the entry returns) where the original would never return: the rotating,
 * shrinking paths with both scaled steps 0 (scale too small for the angle), or a table word
 * that is no routine (flip values other than 0, 10h, 20h, 30h); not cleared by the driver */
extern int stm_stuck, stm_unimplemented;
/* tests: the surfaces' lines pointers point into a copy of the whole data segment, so lines
 * may be read out of the table's range as DOS reads them (otherwise those read 0) */
extern int stm_lines_mirror;

#ifdef __cplusplus
}
#endif

#endif
