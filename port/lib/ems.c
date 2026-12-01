/* EMSINIT.ASM, EMSMAP.ASM, EMSALLOC.ASM, EMSFREE.ASM: Savage Empire's library's EMS heap, in C, on
 * an emulated expanded memory manager (int 67h) in place of DOS's.
 *
 * The emulated EMM is the one the replay DOS build runs on (tests/replay/dosbox-x.conf, memsize=16):
 * version 4.0, the page frame at E000h, 932 pages of 16 KB, all free, handles from 1. Since what the
 * EMM reports is an input of the game (MEM_init takes every free page for the heap), the port gives
 * the same values. The frame is the DOS arena's E000:0000..FFFF, real memory the game reads and
 * writes through the pointers EMS_map returns (the music player keeps its tracks' positions there);
 * mapping a logical page to a physical one writes the page that was there back to its store first.
 *
 * The heap (EMSINIT.ASM's comment): the pages are a heap of "virtual" far pointers, segment C000h +
 * logical page, offset; EMS_map maps the four pages from that one into the frame and returns
 * E000h:offset. Each block has a 4-byte header, its length (bit 0 set: in use); blocks never cross a
 * page boundary that EMS_map's four pages would not cover. The routines below follow the assembly
 * instruction by instruction, 16-bit registers as 16-bit variables, its quirks included (EMS_reset's
 * map back that maps nothing, EMS_alloc's cut block, the high word of a remainder's header).
 *
 * A virtual pointer cannot be a pointer into the arena: the arena's FP_SEG and FP_OFF normalise, and
 * a virtual pointer's segment is its page number. So the port gives each one a host address of its
 * own, outside any memory (ems_vptr: a fixed base + segment * 10000h + offset), which nothing
 * dereferences (DOS has nothing at C000h either) and from which the segment and offset come back
 * whole (EMS_isVirtual, ems_vseg, ems_voff). */
#include "dosmem.h"
#include "plat.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- virtual pointers ---- */

#define EMS_VBASE ((uintptr_t)0x5E5000000000ull)   /* no host maps memory there, and nothing reads it */

static void *ems_vptr(uint16_t seg, uint16_t off)
{
	return (void *)(EMS_VBASE + ((uintptr_t)seg << 16) + off);
}

int EMS_isVirtual(void *p)
{
	uintptr_t a = (uintptr_t)p;
	return a >= EMS_VBASE + ((uintptr_t)0xC000 << 16) && a < EMS_VBASE + ((uintptr_t)0x10000 << 16);
}

static uint16_t ems_vseg(void *p) { return (uint16_t)(((uintptr_t)p - EMS_VBASE) >> 16); }
static uint16_t ems_voff(void *p) { return (uint16_t)((uintptr_t)p - EMS_VBASE); }

/* the segment and offset of any pointer the routines are given: a virtual one's own, else the
 * arena's (a real pointer's segment is below C000h, which is all the routines test) */
static void split(void *p, uint16_t *seg, uint16_t *off)
{
	if (!p) {
		*seg = *off = 0;
	} else if (EMS_isVirtual(p)) {
		*seg = ems_vseg(p);
		*off = ems_voff(p);
	} else {
		*seg = dos_fp_seg(p);
		*off = dos_fp_off(p);
	}
}

/* ---- the emulated EMM (int 67h) ---- */

#define EMM_PAGES      932      /* DOSBox-X's with memsize=16 */
#define EMM_PAGE       0x4000u
#define EMM_FRAME_SEG  0xE000u
#define EMM_HANDLES    16

static uint8_t *emm_store;                  /* EMM_PAGES pages */
static int emm_owner[EMM_PAGES];            /* the handle each page belongs to, 0 free */
static int emm_handle_pages[EMM_HANDLES];   /* pages per handle; -1 unused (handle 0 the system's) */
static int emm_phys[4] = {-1, -1, -1, -1};  /* the logical page (of the store) in each physical page */
static int emm_saved[EMM_HANDLES][4];       /* function 47h's saved maps */
static int emm_saved_valid[EMM_HANDLES];

static uint8_t *frame(void)
{
	return (uint8_t *)dos_mk_fp(EMM_FRAME_SEG, 0);
}

static void emm_init_once(void)
{
	int i;
	if (emm_store)
		return;
	emm_store = (uint8_t *)calloc(EMM_PAGES, EMM_PAGE);
	if (!emm_store)
		plat_fatal("no memory for the emulated EMS");
	for (i = 0; i < EMM_HANDLES; i++)
		emm_handle_pages[i] = -1;
	emm_handle_pages[0] = 0;
}

/* the store's page of logical page `log` of handle h, or -1 */
static int emm_store_page(int h, int log)
{
	int i, k = 0;
	for (i = 0; i < EMM_PAGES; i++)
		if (emm_owner[i] == h && k++ == log)
			return i;
	return -1;
}

static void emm_put(int phys, int page)
{
	int q;
	if (emm_phys[phys] == page)
		return;
	/* the logical page already in another physical page: real EMS shows the same memory in both,
	 * so the store's copy may be stale. That window's bytes go back first and it is left unmapped
	 * (the game maps a page again, EMS_map, before each use). Seen with two songs sharing a page
	 * (MUS_LoadSongs: song 2 maps page 2 into physical page 0 while song 1 has it in page 2) */
	for (q = 0; q < 4 && page >= 0; q++)
		if (q != phys && emm_phys[q] == page) {
			memcpy(emm_store + (size_t)page * EMM_PAGE, frame() + q * EMM_PAGE, EMM_PAGE);
			emm_phys[q] = -1;
		}
	if (emm_phys[phys] >= 0)
		memcpy(emm_store + (size_t)emm_phys[phys] * EMM_PAGE, frame() + phys * EMM_PAGE, EMM_PAGE);
	if (page >= 0)
		memcpy(frame() + phys * EMM_PAGE, emm_store + (size_t)page * EMM_PAGE, EMM_PAGE);
	emm_phys[phys] = page;
}

static int emm_free_pages(void)
{
	int i, n = 0;
	for (i = 0; i < EMM_PAGES; i++)
		n += emm_owner[i] == 0;
	return n;
}

/* 43h: allocate n pages; the handle in *dx; AH */
static int emm_alloc(int n, uint16_t *dx)
{
	int h, i;
	if (n > emm_free_pages())
		return 0x88;
	for (h = 1; h < EMM_HANDLES && emm_handle_pages[h] >= 0; h++)
		;
	if (h == EMM_HANDLES)
		return 0x85;
	emm_handle_pages[h] = n;
	for (i = 0; i < EMM_PAGES && n; i++)
		if (!emm_owner[i]) {
			emm_owner[i] = h;
			n--;
		}
	*dx = (uint16_t)h;
	return 0;
}

/* 44h: map logical page log of handle h to physical page phys (log FFFFh unmaps); AH */
static int emm_map(int phys, uint16_t log, int h)
{
	int page;
	if (phys < 0 || phys > 3)
		return 0x8B;
	if (h <= 0 || h >= EMM_HANDLES || emm_handle_pages[h] < 0)
		return 0x83;
	if (log == 0xFFFF) {
		emm_put(phys, -1);
		return 0;
	}
	if ((int)log >= emm_handle_pages[h])
		return 0x8A;
	page = emm_store_page(h, log);
	emm_put(phys, page);
	return 0;
}

/* 45h: deallocate handle h's pages; AH */
static int emm_dealloc(int h)
{
	int i;
	if (h <= 0 || h >= EMM_HANDLES || emm_handle_pages[h] < 0)
		return 0x83;
	for (i = 0; i < 4; i++)
		if (emm_phys[i] >= 0 && emm_owner[emm_phys[i]] == h)
			emm_put(i, -1);
	for (i = 0; i < EMM_PAGES; i++)
		if (emm_owner[i] == h)
			emm_owner[i] = 0;
	emm_handle_pages[h] = -1;
	emm_saved_valid[h] = 0;
	return 0;
}

/* 47h, 48h: save and restore the page map for handle h; AH */
static int emm_save(int h)
{
	if (h <= 0 || h >= EMM_HANDLES || emm_handle_pages[h] < 0)
		return 0x83;
	if (emm_saved_valid[h])
		return 0x8D;
	memcpy(emm_saved[h], emm_phys, sizeof emm_phys);
	emm_saved_valid[h] = 1;
	return 0;
}

static int emm_restore(int h)
{
	int i;
	if (h <= 0 || h >= EMM_HANDLES || emm_handle_pages[h] < 0)
		return 0x83;
	if (!emm_saved_valid[h])
		return 0x8E;
	for (i = 0; i < 4; i++)
		emm_put(i, emm_saved[h][i]);
	emm_saved_valid[h] = 0;
	return 0;
}

/* ---- EMSINIT.ASM's data ---- */

uint16_t emsVersion;            /* D_23C1 in SAVAGE.EXE: the EMM's version (BCD) */
uint16_t emsFrameSeg;           /* the page frame's segment */
uint16_t emsTotalPages;
uint16_t emsHeapPages;          /* the pages the heap took */
uint16_t emsMapped[2];          /* the virtual pointer whose pages are mapped: DOS's offset and segment
                                   words (public, as DOS's _emsMapped, for the replay dumps) */
#define emsMappedOff emsMapped[0]
#define emsMappedSeg emsMapped[1]
uint16_t emsHandle;
uint16_t emsReservePages;       /* pages to allocate apart, set before EMS_init (never, in GAME) */
uint16_t emsReserveHandle;
int16_t emsInUse;               /* 1: EMS in use */
static uint16_t emsSavedOff, emsSavedSeg;    /* EMSMAP.ASM's emsSavedMapped */

/* the physical address of emsMapped, for the replay dumps (later) */
uint32_t ems_mapped_dword(void)
{
	return (uint32_t)emsMappedSeg << 16 | emsMappedOff;
}

/* ---- EMSMAP.ASM ---- */

/* EMS_map(seg:off) as the assembly does it, on the pair: the frame's pair, or 0:0 */
static void ems_map_pair(uint16_t seg, uint16_t off, uint16_t *rseg, uint16_t *roff)
{
	uint16_t page;
	int phys;

	if ((seg & 0xC000) != 0xC000) {           /* not virtual: itself */
		*rseg = seg;
		*roff = off;
		return;
	}
	if (!emsInUse)
		goto fail;
	if (seg != emsMappedSeg || off != emsMappedOff) {
		emsMappedOff = off;
		emsMappedSeg = seg;
		page = (uint16_t)(seg & 0x3FFF);
		if (page >= emsHeapPages)
			goto fail;
		for (phys = 0; phys < 4; phys++, page++) {
			if (page >= emsHeapPages)
				break;
			if (emm_map(phys, page, emsHandle))
				goto fail;
		}
	}
	*rseg = emsFrameSeg;
	*roff = off;
	return;
fail:
	emsMappedOff = emsMappedSeg = 0;
	*rseg = *roff = 0;
}

/* EMS_map(p): a virtual pointer's pages mapped, the frame's pointer returned; a pointer of the
 * arena at C000h or above (the frame's own, given back) taken as virtual, as the assembly takes any
 * segment from C000h, which fails (its page is past the heap) and gives NULL; any other pointer
 * itself. A host pointer outside the arena (a local, the game's near data) is DGROUP's in DOS,
 * below C000h: itself too. */
void *EMS_map(void *p)
{
	uint16_t seg, off, rs, ro;

	if (!p)
		return p;
	if (!EMS_isVirtual(p)) {
		if (dos_linear(p) < 0 || (dos_fp_seg(p) & 0xC000) != 0xC000)
			return p;
	}
	split(p, &seg, &off);
	ems_map_pair(seg, off, &rs, &ro);
	return rs ? dos_mk_fp(rs, ro) : 0;
}

static void ems_remap(uint16_t seg, uint16_t off)
{
	uint16_t rs, ro;
	ems_map_pair(seg, off, &rs, &ro);
}

int EMS_saveMap(void)
{
	if (!emsInUse || emm_save(emsHandle))
		return 0;
	emsSavedOff = emsMappedOff;
	emsSavedSeg = emsMappedSeg;
	return 1;
}

int EMS_restoreMap(void)
{
	if (!emsInUse || emm_restore(emsHandle))
		return 0;
	emsMappedOff = emsSavedOff;
	emsMappedSeg = emsSavedSeg;
	return 1;
}

/* ---- EMSINIT.ASM ---- */

/* returns AX (EMS_init tests AH) */
static uint16_t ems_reset_ax(void)
{
	uint16_t so, ss, rs, ro;
	uint8_t *f;
	uint32_t len;

	if (!emsInUse)
		return 0x0100;
	so = emsMappedOff;
	ss = emsMappedSeg;
	if (emm_map(0, 0, emsHandle) == 0) {      /* map page 0 to physical page 0 */
		len = (uint32_t)emsHeapPages * EMM_PAGE - 4;
		f = frame();
		f[0] = (uint8_t)len;
		f[1] = (uint8_t)(len >> 8);
		f[2] = (uint8_t)(len >> 16);
		f[3] = (uint8_t)(len >> 24);
	}
	ems_map_pair(ss, so, &rs, &ro);           /* "map back what was mapped": emsMapped is it already */
	return ro;
}

void EMS_reset(void)
{
	ems_reset_ax();
}

int EMS_init(void)
{
	uint16_t dx;
	int ok = 0;

	emm_init_once();
	/* the EMM device is there (int 67h's vector, "EMMXXXX0"), its status 0 */
	emsVersion = 0x40;                        /* get version: AL 40h, AH cleared */
	emsFrameSeg = EMM_FRAME_SEG;
	if (emsReservePages) {
		if (emm_alloc(emsReservePages, &dx))
			goto none;
		emsReserveHandle = dx;
	}
	emsTotalPages = EMM_PAGES;                /* get number of pages: DX total, BX free */
	emsHeapPages = (uint16_t)emm_free_pages();
	if (emsHeapPages && emm_alloc(emsHeapPages, &dx) == 0) {
		emsHandle = dx;
		emsInUse = 1;
		if ((ems_reset_ax() >> 8) == 0)
			ok = 1;
	}
	if (!ok && emsReservePages)
		emm_dealloc(emsReserveHandle);
none:
	if (!ok) {
		emsReservePages = 0;
		emsReserveHandle = 0;
	}
	emsInUse = (int16_t)ok;
	return ok;
}

/* an exec (port/sys/portmain.c): the next program's EMSINIT.ASM and EMSMAP.ASM data as DOS loads
 * it, all 0. The EMM itself (its pages, their handles) is the machine's and stays: the program
 * before freed its handles (EMS_shutdown) */
void ems_program_reset(void)
{
	emsVersion = emsFrameSeg = emsTotalPages = emsHeapPages = 0;
	emsMappedOff = emsMappedSeg = 0;
	emsHandle = emsReservePages = emsReserveHandle = 0;
	emsInUse = 0;
	emsSavedOff = emsSavedSeg = 0;
}

void EMS_shutdown(void)
{
	if (!emsInUse)
		return;
	emsInUse = 0;
	emm_dealloc(emsHandle);
	if (emsReservePages) {
		emsReservePages = 0;
		emm_dealloc(emsReserveHandle);
	}
}

/* ---- EMSALLOC.ASM ---- */

/* a dword of the frame at seg:si (the frame's own segment) */
static uint8_t *fp(uint16_t seg, uint16_t si)
{
	return (uint8_t *)dos_mk_fp(seg, si);
}
static uint16_t rd(uint16_t seg, uint16_t si)
{
	uint8_t *b = fp(seg, si);
	return (uint16_t)(b[0] | b[1] << 8);
}
static void wr(uint16_t seg, uint16_t si, uint16_t v)
{
	uint8_t *b = fp(seg, si);
	b[0] = (uint8_t)v;
	b[1] = (uint8_t)(v >> 8);
}

/* the assembly's registers and locals across EMS_alloc and its emsNextBlock */
struct ems_walk {
	uint16_t ax, dx, si, es;     /* a block's length (DX:AX), ES:SI after its header */
	uint16_t voff, vseg;         /* [BP-04], [BP-02]: the block's virtual pointer */
};

/* emsNextBlock: past the block whose length is DX:AX, map the next one in, read its length;
 * 0 (ZF) at the end of the heap */
static int next_block(struct ems_walk *w)
{
	uint32_t t;
	uint16_t ax = w->ax, dx = w->dx, bh;

	ax &= 0xFFFE;
	t = (uint32_t)ax + 4;
	ax = (uint16_t)t;
	dx = (uint16_t)(dx + (t >> 16));
	t = (uint32_t)ax + w->voff;
	ax = (uint16_t)t;
	dx = (uint16_t)(dx + (t >> 16));
	bh = (uint16_t)(ax >> 8);
	ax &= 0x3FFF;
	dx = (uint16_t)((dx << 2) | ((bh >> 6) & 3));
	dx = (uint16_t)(dx + w->vseg);
	w->vseg = dx;
	w->voff = ax;
	ems_map_pair(dx, ax, &w->es, &w->si);
	if (w->es == 0) {
		w->ax = w->si;          /* AX = 0 */
		w->dx = 0;
		return 0;
	}
	w->ax = rd(w->es, w->si);
	w->dx = rd(w->es, (uint16_t)(w->si + 2));
	w->si = (uint16_t)(w->si + 4);
	return w->si != 0;              /* ADD SI,4's ZF */
}

void *EMS_alloc(int32_t size32)
{
	uint16_t size, saved_off, saved_seg, need_lo, need_hi, acc_lo, acc_hi, cand_off, cand_seg, bx;
	uint32_t t;
	struct ems_walk w;

	if (!emsInUse)
		return 0;
	if ((uint16_t)((uint32_t)size32 >> 16) != 0)
		return 0;
	size = (uint16_t)size32;
	if (size > 0xFFFC)
		return 0;
	size = (uint16_t)((size + 3) & 0xFFFC);
	saved_off = emsMappedOff;
	saved_seg = emsMappedSeg;
	w.vseg = 0xC000;
	w.voff = 0;
	ems_map_pair(0xC000, 0, &w.es, &w.si);
	w.ax = rd(w.es, w.si);
	w.dx = rd(w.es, (uint16_t)(w.si + 2));
	w.si = (uint16_t)(w.si + 4);
	for (;;) {
		/* L_0063: a block in use: on to the next */
		while (w.ax & 1) {
			if (!next_block(&w))
				return 0;
		}
		/* L_0070: a free block: what the request needs from here */
		bx = size;
		need_hi = 0;
		t = (uint32_t)w.si + bx;
		if (t > 0xFFFF) {
			/* SI + size carried: SI -= BX; BX -= SI; BX += 4004h (CX the carry) */
			uint16_t si = w.si;
			t = (uint32_t)(uint16_t)(bx - si) + 0x4004;
			bx = (uint16_t)t;
			need_hi = (uint16_t)(t >> 16);
			(void)si;
		}
		need_lo = bx;
		acc_lo = w.ax;
		acc_hi = w.dx;
		cand_off = w.voff;
		cand_seg = w.vseg;
		/* L_009C: gather the free blocks that follow until they hold the request */
		for (;;) {
			if (w.ax & 1)
				break;          /* to L_0068: on from this block */
			if (acc_hi > need_hi || (acc_hi == need_hi && acc_lo >= need_lo))
				goto fits;
			if (!next_block(&w))
				return 0;
			t = (uint32_t)acc_lo + w.ax;
			acc_lo = (uint16_t)t;
			acc_hi = (uint16_t)(acc_hi + w.dx + (t >> 16));
			t = (uint32_t)acc_lo + 4;
			acc_lo = (uint16_t)t;
			acc_hi = (uint16_t)(acc_hi + (t >> 16));
		}
		if (!next_block(&w))
			return 0;
	}
fits:
	/* L_00CB */
	w.voff = cand_off;
	w.vseg = cand_seg;
	ems_map_pair(cand_seg, cand_off, &w.es, &w.si);
	bx = size;
	t = (uint32_t)w.si + 4 + bx;
	if (t > 0xFFFF) {
		/* the block would run past the frame: cut the first at the page's end */
		uint16_t ax = (uint16_t)(0x3FFC - w.si);
		wr(w.es, w.si, ax);
		wr(w.es, (uint16_t)(w.si + 2), 0);
		w.si = (uint16_t)(w.si + 4);
		t = (uint32_t)acc_lo - ax;
		acc_lo = (uint16_t)t;
		acc_hi = (uint16_t)(acc_hi - ((t >> 16) ? 1 : 0));
		t = (uint32_t)acc_lo - 4;
		acc_lo = (uint16_t)t;
		acc_hi = (uint16_t)(acc_hi - ((t >> 16) ? 1 : 0));
		w.ax = ax;
		w.dx = 0;
		if (!next_block(&w))
			return 0;
		bx = size;
		w.si = (uint16_t)(w.si - 4);
	}
	/* L_011D: the block in use, the rest of the gathered space a free block after it */
	t = (uint32_t)acc_lo - bx;
	acc_lo = (uint16_t)t;
	acc_hi = (uint16_t)(acc_hi - ((t >> 16) ? 1 : 0));
	bx = (uint16_t)(bx + 1);
	wr(w.es, w.si, bx);
	wr(w.es, (uint16_t)(w.si + 2), 0);
	if (acc_lo | acc_hi) {
		w.ax = bx;
		w.dx = 0;
		if (!next_block(&w))
			return 0;
		wr(w.es, (uint16_t)(w.si - 4), (uint16_t)(acc_lo - 4));   /* the low word less 4 */
		wr(w.es, (uint16_t)(w.si - 2), acc_hi);                    /* the high word as it is */
	}
	ems_remap(saved_seg, saved_off);
	return ems_vptr(cand_seg, (uint16_t)(cand_off + 4));
}

void EMS_free(void *p)
{
	uint16_t seg, off, so, ss, rs, ro;
	uint8_t *h;

	if (!emsInUse || !p)
		return;
	split(p, &seg, &off);
	if ((seg & 0xC000) != 0xC000)
		return;
	so = emsMappedOff;
	ss = emsMappedSeg;
	ems_map_pair(seg, off, &rs, &ro);
	h = fp(rs, (uint16_t)(ro - 4));
	h[0] &= 0xFE;
	ems_remap(ss, so);
}

/* ---- EMSFREE.ASM ---- */

static uint32_t walk_free(int largest)
{
	uint16_t so, ss, voff = 0, vseg = 0xC000, es, si, ax, dx, bh;
	uint32_t best = 0, t;

	if (!emsInUse)
		return 0;
	so = emsMappedOff;
	ss = emsMappedSeg;
	ems_map_pair(vseg, voff, &es, &si);
	do {
		ax = rd(es, si);
		dx = rd(es, (uint16_t)(si + 2));
		if (!(ax & 1)) {
			uint32_t len = (uint32_t)dx << 16 | ax;
			if (!largest)
				best += len;
			else if (len > best)
				best = len;
		}
		ax &= 0xFFFE;
		t = (uint32_t)ax + 4;
		ax = (uint16_t)t;
		dx = (uint16_t)(dx + (t >> 16));
		t = (uint32_t)ax + voff;
		ax = (uint16_t)t;
		dx = (uint16_t)(dx + (t >> 16));
		bh = (uint16_t)(ax >> 8);
		ax &= 0x3FFF;
		dx = (uint16_t)((dx << 2) | ((bh >> 6) & 3));
		dx = (uint16_t)(dx + vseg);
		voff = ax;
		vseg = dx;
		ems_map_pair(vseg, voff, &es, &si);
	} while (es != 0);
	ems_remap(ss, so);
	if (largest && best > 0xFFFC)
		best = 0xFFFC;
	return best;
}

uint32_t EMS_totalFree(void)
{
	return walk_free(0);
}

uint32_t EMS_largestFree(void)
{
	return walk_free(1);
}
