/* Test shim for port/savage/supertm.c (supertm_diff.py loads it with ctypes): a stand-alone
 * DOS arena (dosmem.h), the game's data segment as the driver sees it (its lines tables, the
 * span list of STM_08, STM_06's rectangle), a recording EMS_map and plat_video_dirty.
 *
 * The data segment: supertm_diff.py hands the shim the same 64 KB it gives the original's
 * DS; the shim keeps it as words, and a near pointer p (a lines table, a list) becomes the
 * host pointer dg + p / 2, so a lines table indexed out of its range reads what DOS would
 * read. */
#include <stdint.h>
#include <string.h>

#include "dosmem.h"
#include "plat.h"
#include "../savage/supertm.h"

static uint8_t arena[0x110000 + 0x10010];
uint8_t *dos_base;
static uint16_t dg[0x8000];
static int dirty_count;

void dosmem_init(void) { dos_base = arena; }
void *dos_mk_fp(uint16_t seg, uint16_t off) { return dos_base + ((uint32_t)seg << 4) + off; }

long dos_linear(const volatile void *p)
{
	uintptr_t a = (uintptr_t)p, b = (uintptr_t)dos_base;
	if (a >= b && a < b + sizeof arena)
		return (long)(a - b);
	return -1;
}

uint16_t dos_fp_seg(const volatile void *p) { return (uint16_t)(dos_linear(p) >> 4); }
uint16_t dos_fp_off(const volatile void *p) { return (uint16_t)(dos_linear(p) & 15); }

void plat_video_dirty(void) { dirty_count++; }

/* EMS_map: mode 0 returns the pointer, 1 the pointer plus delta bytes (the "real" copy of a
 * virtual pointer), 2 a null pointer; every call's linear address is recorded */
static int ems_mode;
static long ems_delta;
static long ems_calls[64];
static int ems_n;

void *EMS_map(void *p)
{
	long l = dos_linear(p);
	if (ems_n < 64)
		ems_calls[ems_n++] = l;
	if (ems_mode == 2)
		return 0;
	if (ems_mode == 1)
		return dos_base + l + ems_delta;
	return p;
}

extern int stm_unimplemented, stm_stuck;

int shim_stuck(void) { int s = stm_stuck; stm_stuck = 0; return s; }

uint8_t *shim_arena(void) { dosmem_init(); return arena; }
int shim_arena_size(void) { return (int)sizeof arena; }
int shim_dirty(void) { int n = dirty_count; dirty_count = 0; return n; }
int shim_divide_error(void) { return stm_divide_error; }
int shim_unimplemented(void) { int u = stm_unimplemented; stm_unimplemented = 0; return u; }
void shim_set_dgroup(const uint8_t *p) { memcpy(dg, p, sizeof dg); }
/* the lines pointers the shim hands out point into its mirror of the whole data segment,
 * so the driver may read them out of range as DOS does */
extern int stm_lines_mirror;
void shim_attach(uint32_t lin) { dosmem_init(); STM_attach(arena + lin); stm_lines_mirror = 1; }
void shim_ems(int mode, long delta) { ems_mode = mode; ems_delta = delta; ems_n = 0; }
int shim_ems_calls(long *out) { memcpy(out, ems_calls, sizeof ems_calls); return ems_n; }

/* the surface at near offset s of the data segment, as the host game would have it */
static struct StmSurface surf_at(uint16_t s)
{
	struct StmSurface r;
	r.seg = dg[s / 2];
	r.lines = dg + dg[s / 2 + 1] / 2;
	r.left = (int16_t)dg[s / 2 + 2];
	r.top = (int16_t)dg[s / 2 + 3];
	r.right = (int16_t)dg[s / 2 + 4];
	r.bottom = (int16_t)dg[s / 2 + 5];
	r.pixels = 0;
	return r;
}

/* entry e with the words of the original's arguments (a far pointer as offset, segment) */
int shim_call(int e, const uint16_t *a, int16_t *rect)
{
	struct StmSurface s = surf_at(a[0]), d;
	void *shape;

	dosmem_init();
	switch (e) {
	case 2:
		shape = arena + ((uint32_t)a[4] << 4) + a[3];
		return STM_02(&s, (int16_t)a[1], (int16_t)a[2], shape, (int16_t)a[5], (int16_t)a[6], (int16_t)a[7], (int16_t)a[8]);
	case 4:
		shape = arena + ((uint32_t)a[4] << 4) + a[3];
		return STM_04(&s, (int16_t)a[1], (int16_t)a[2], shape, (int16_t)a[5], (int16_t)a[6], (int16_t)a[7], (int16_t)a[8], (int16_t)a[9]);
	case 6:
		shape = arena + ((uint32_t)a[4] << 4) + a[3];
		return STM_06(&s, (int16_t)a[1], (int16_t)a[2], shape, (int16_t)a[5], (int16_t)a[6], (int16_t)a[7], (int16_t)a[8], rect);
	case 8:
		d = surf_at(a[1]);
		STM_08(&s, &d, dg + a[2] / 2);
		return 0;
	case 10:
		STM_0A(&s, (int16_t)a[1], (int16_t)a[2]);
		return 0;
	}
	return -1;
}
