/* Test shim for port/savage/osilib (sosi_diff.py loads it with ctypes, built with the library).
 *
 * It stands for everything the library reaches outside itself: the DOS arena (dosmem.h), the
 * machine (sosi.h's sosi_* functions: the mouse driver, the retrace bit, the vectors, the BIOS
 * keyboard, the timer chip, DrvCalibrate's ticks), Turbo C's int86/int86x/intdos, the routines
 * of other modules (SetTimerRate, HookVector, UnhookAll, TimerDelay, MEM_alloc, MEM_free,
 * malloc and free for the event queue, EMS_map, dosfs_seek/dosfs_write, DOS_defaultHandler,
 * exit), TM.DRV's entries (D_2020, D_2024, drvPutChar, D_2B3A, D_3530, D_2BC6, D_2B34, D_2B8C)
 * and the callbacks a test installs. Each logs its call into one log of int32 words
 * (id, n, arg0..argn-1), with pointers given as DOS values (near: the DS offset python
 * registered for the host memory; far: the linear address), so that python compares it with
 * the original's log entry for entry.
 */
#include "../savage/osilib/sosi.h"
#include "dosfs.h"

#include <setjmp.h>
#include <stdarg.h>
#include <string.h>

/* ---- the arena ---- */

static uint8_t arena[0x110000];
uint8_t *dos_base = arena;

void dosmem_init(void) { dos_base = arena; }

long dos_linear(const volatile void *p)
{
	uintptr_t a = (uintptr_t)p, b = (uintptr_t)arena;
	if (a >= b && a < b + sizeof arena)
		return (long)(a - b);
	return -1;
}

void *dos_mk_fp(uint16_t seg, uint16_t off) { return arena + ((uint32_t)seg << 4) + off; }
uint16_t dos_fp_seg(const volatile void *p) { long l = dos_linear(p); return l < 0 ? 0xFFFF : (uint16_t)(l >> 4); }
uint16_t dos_fp_off(const volatile void *p) { long l = dos_linear(p); return l < 0 ? 0 : (uint16_t)(l & 15); }
uint8_t *shim_arena(void) { return arena; }

/* ---- host memory python gave a DS offset ---- */

static struct { uintptr_t base; uint32_t size; uint16_t off; } regions[64];
static int nregions;
static uint32_t dgroup_lin;

void shim_set_dgroup(uint32_t lin) { dgroup_lin = lin; }

void shim_region(void *base, uint32_t size, uint16_t off)
{
	regions[nregions].base = (uintptr_t)base;
	regions[nregions].size = size;
	regions[nregions].off = off;
	nregions++;
}

void shim_regions_clear(void) { nregions = 0; }

static int32_t nearv(const void *p)
{
	int i;
	uintptr_t a = (uintptr_t)p;
	if (!p)
		return 0;
	for (i = 0; i < nregions; i++)
		if (a >= regions[i].base && a < regions[i].base + regions[i].size)
			return (int32_t)(uint16_t)(regions[i].off + (a - regions[i].base));
	return -0x10000;   /* unknown */
}

static int32_t farv(const void *p)
{
	long l = dos_linear(p);
	int32_t n;
	if (!p)
		return 0;
	if (l >= 0)
		return (int32_t)l;
	n = nearv(p);
	return n < 0 ? n : (int32_t)(dgroup_lin + (uint32_t)n);
}

/* ---- the log ---- */

#define LOGMAX 400000
static int32_t logbuf[LOGMAX];
static int loglen;

static void logv(int id, int n, ...)
{
	va_list ap;
	int i;
	if (loglen + 2 + n > LOGMAX)
		return;
	logbuf[loglen++] = id;
	logbuf[loglen++] = n;
	va_start(ap, n);
	for (i = 0; i < n; i++)
		logbuf[loglen++] = va_arg(ap, int32_t);
	va_end(ap);
}

int32_t *shim_log(void) { return logbuf; }
int shim_loglen(void) { return loglen; }
void shim_logclear(void) { loglen = 0; }

/* values python sets: what callbacks return, the emulated machine */
int32_t shim_ret[64];

/* ---- what the library's C reads from other modules ---- */

int16 vidMode;
uint16 timerRate, timerDivisor;
int16 osiError;
uint16 *D_34F2;
struct tSurface D_2B1A;
tDrvFunc D_2B3A, D_3530, D_2BC6, D_2B34, D_2B8C;
void plat_log(const char *fmt, ...) { (void)fmt; logv(99, 0); }
void plat_video_dirty(void) {}

static jmp_buf exit_jmp;
static int exit_armed;
void port_exit(int code)
{
	logv(28, 1, (int32_t)code);
	if (exit_armed)
		longjmp(exit_jmp, 1);
}

void dos_divide_error(const char *where) { (void)where; logv(98, 0); if (exit_armed) longjmp(exit_jmp, 1); }

/* calls a library routine, catching exit (EvtCheckAltX) and divide errors: 1 if it exited */
int shim_guard(void (*f)(void))
{
	exit_armed = 1;
	if (setjmp(exit_jmp)) {
		exit_armed = 0;
		return 1;
	}
	f();
	exit_armed = 0;
	return 0;
}

void *EMS_map(void *p) { return p; }

void SetTimerRate(int hz)
{
	logv(20, 1, (int32_t)(uint16)hz);
	timerRate = (uint16)hz <= 0x12 ? 0 : (uint16)hz;
}

void UnhookAll(void) { logv(21, 0); }
void TimerDelay(uint32 n) { logv(22, 2, (int32_t)(n & 0xFFFF), (int32_t)(n >> 16)); }

void shim_old_vector(void) { logv(17, 0); }

static int32_t fn_id(void *p);

void (*HookVector(int intNo, void (*handler)(void), void *hook, void (**pOld)(void)))(void)
{
	logv(23, 3, (int32_t)(uint16)intNo, fn_id((void *)handler), nearv(hook));
	if (pOld)
		*pOld = shim_old_vector;
	return shim_old_vector;
}

void *MEM_alloc(int32 size, int flags)
{
	logv(24, 3, (int32_t)(size & 0xFFFF), (int32_t)((uint32)size >> 16), (int32_t)(uint16)flags);
	return shim_ret[24] ? arena + shim_ret[24] : 0;
}

void MEM_free(void *p) { logv(25, 1, farv(p)); }

/* the event queue's near memory: python gives a host buffer registered at a DS offset */
static char *malloc_buf;
void shim_set_malloc(char *p) { malloc_buf = p; }
void *shim_malloc(size_t n)
{
	logv(26, 1, (int32_t)(uint16)n);
	return shim_ret[26] ? malloc_buf : 0;
}
void shim_free(void *p) { logv(27, 1, nearv(p)); }

void DOS_defaultHandler(void)
{
	logv(42, 1, (int32_t)(uint16)osiError);
	if (shim_ret[42] > 0) {
		shim_ret[42]--;
		osiError = 0;      /* a handler that asks for a retry */
	}
}

/* a file: python sets what each write returns */
int dosfs_seek(int16_t handle, int method, int32_t offset, uint32_t *position)
{
	logv(40, 4, (int32_t)handle, (int32_t)method, (int32_t)(offset & 0xFFFF), (int32_t)((uint32_t)offset >> 16));
	*position = (uint32_t)offset;
	return shim_ret[40];
}

static int write_err[64], write_short[64], nwrites;
void shim_write_plan(int i, int err, int shortby) { write_err[i] = err; write_short[i] = shortby; }
void shim_write_reset(void) { nwrites = 0; memset(write_err, 0, sizeof write_err); memset(write_short, 0, sizeof write_short); }

int dosfs_write(int16_t handle, const void *buf, uint16_t count, uint16_t *done)
{
	int i = nwrites < 63 ? nwrites++ : 63;
	logv(41, 3, (int32_t)handle, farv(buf), (int32_t)count);
	if (write_err[i])
		return write_err[i];
	*done = (uint16_t)(count - (write_short[i] > count ? count : write_short[i]));
	return 0;
}

/* ---- the machine ---- */

int32_t shim_mouse[4];   /* present, x (driver units), y, buttons */

void sosi_int33(union REGS *r)
{
	/* (CX and DX are inputs of function 4 only) */
	logv(30, 3, (int32_t)r->x.ax, r->x.ax == 4 ? (int32_t)r->x.cx : 0, r->x.ax == 4 ? (int32_t)r->x.dx : 0);
	switch (r->x.ax) {
	case 0:
		r->x.ax = shim_mouse[0] ? 0xFFFF : 0;
		r->x.bx = shim_mouse[0] ? 2 : 0;
		break;
	case 3:
		r->x.cx = (uint16)shim_mouse[1];
		r->x.dx = (uint16)shim_mouse[2];
		r->x.bx = (uint16)shim_mouse[3];
		break;
	}
}

/* the retrace bit: every read toggles it (as the python side's IN hook) */
static uint8_t retrace_state;
void shim_retrace_set(int v) { retrace_state = (uint8_t)v; }
static uint8_t retrace_in(uint16 port)
{
	(void)port;
	retrace_state ^= 8;
	return (uint8_t)(retrace_state ^ 8);
}

void sosi_vsync(int kind, uint16 port)
{
	int n = sosi_vsync_poll(kind, port, retrace_in);
	logv(31, 3, (int32_t)kind, (int32_t)port, (int32_t)n);
}

static sosi_vector vectors[256];
sosi_vector *shim_vectors(void) { return vectors; }

sosi_vector sosi_getvect(int n)
{
	logv(33, 1, (int32_t)(n & 0xFF));
	return vectors[n & 0xFF];
}

void sosi_setvect(int n, sosi_vector f)
{
	logv(32, 2, (int32_t)(n & 0xFF), fn_id((void *)f));
	vectors[n & 0xFF] = f;
}

static uint16 keys[64];
static int nkeys;
void shim_keys(int n, const uint16 *k) { nkeys = n; memcpy(keys, k, sizeof(uint16) * (size_t)n); }

int sosi_bioskey(int cmd)
{
	int r = 0;
	if (cmd == 1)
		r = nkeys > 0;
	else if (nkeys > 0) {
		r = keys[0];
		memmove(keys, keys + 1, sizeof(uint16) * (size_t)--nkeys);
	}
	logv(34, 1, (int32_t)cmd);
	return r;
}

void sosi_pit_divisor(uint16 divisor) { logv(35, 1, (int32_t)divisor); }

/* DrvCountLoop's poll: the timer interrupt after the calls python lists */
static int calib_at[64], ncalib, calib_calls;
void shim_calib_plan(int n, const int *at) { ncalib = n; memcpy(calib_at, at, sizeof(int) * (size_t)n); calib_calls = 0; }

void sosi_calib_poll(void)
{
	int i;
	calib_calls++;
	for (i = 0; i < ncalib; i++)
		if (calib_at[i] == calib_calls && vectors[8])
			vectors[8]();
}

void sosi_reboot(void) { logv(36, 0); if (exit_armed) longjmp(exit_jmp, 1); }

uint8_t shim_dac[768];
int int86x(int intno, union REGS *in, union REGS *out, struct SREGS *s)
{
	if (intno == 0x10 && in->x.ax == 0x1012) {
		uint8_t *p = (uint8_t *)dos_mk_fp(s->es, in->x.dx);
		logv(37, 4, (int32_t)in->x.ax, (int32_t)in->x.bx, (int32_t)in->x.cx, (int32_t)((uint32_t)s->es * 16 + in->x.dx));
		memcpy(shim_dac, p, 768);
	}
	*out = *in;
	return 0;
}

int int86(int intno, union REGS *in, union REGS *out)
{
	logv(39, 2, (int32_t)intno, (int32_t)in->x.ax);
	*out = *in;
	out->x.cflag = shim_ret[39] != 0;
	return 0;
}

int intdos(union REGS *in, union REGS *out)
{
	logv(38, 1, (int32_t)in->x.ax);
	*out = *in;
	if (in->h.ah == 0x2C) {
		out->h.ch = (uint8_t)shim_ret[38];
		out->h.cl = (uint8_t)(shim_ret[38] >> 8);
		out->h.dh = (uint8_t)(shim_ret[38] >> 16);
		out->h.dl = (uint8_t)(shim_ret[38] >> 24);
	}
	return 0;
}

/* ---- TM.DRV's entries ---- */

static void drv_putchar(int c, struct tText *t, int h, int w, int y2)
{
	logv(1, 5, nearv(t), (int32_t)(uint16)c, (int32_t)(uint16)h, (int32_t)(uint16)w, (int32_t)(uint16)y2);
	t->curX = (int16)(t->curX + w);    /* the stand-in driver moves the cursor on */
}

static void drv_copy(int seg, uint16 *lines, int from, int to, int left, int right)
{
	logv(2, 6, (int32_t)(uint16)seg, nearv(lines), (int32_t)(uint16)from, (int32_t)(uint16)to,
		(int32_t)(uint16)left, (int32_t)(uint16)right);
}

static void drv_fill(int seg, uint16 *lines, int y, int left, int right, int color)
{
	logv(3, 6, (int32_t)(uint16)seg, nearv(lines), (int32_t)(uint16)y, (int32_t)(uint16)left,
		(int32_t)(uint16)right, (int32_t)(uint8_t)color);
}

static void drv_restore(struct tSurface *s, void *buf, int x, int y, void *shapes, int i)
{
	logv(4, 6, nearv(s), farv(buf), (int32_t)(uint16)x, (int32_t)(uint16)y, farv(shapes), (int32_t)(uint16)i);
}

static void drv_save(struct tSurface *s, void *buf, int x, int y, void *shapes, int i)
{
	logv(5, 6, nearv(s), farv(buf), (int32_t)(uint16)x, (int32_t)(uint16)y, farv(shapes), (int32_t)(uint16)i);
}

static void drv_shape(struct tSurface *s, int x, int y, void *shapes, int i)
{
	logv(6, 5, nearv(s), (int32_t)(uint16)x, (int32_t)(uint16)y, farv(shapes), (int32_t)(uint16)i);
}

static int drv_2b34(void *s, int x, int y)
{
	logv(7, 3, farv(s), (int32_t)(uint16)x, (int32_t)(uint16)y);
	return (int)(uint16)shim_ret[7];
}

static void drv_2b8c(void *s, int x, int y, int v)
{
	logv(8, 4, farv(s), (int32_t)(uint16)x, (int32_t)(uint16)y, (int32_t)(uint16)v);
}

/* ---- callbacks ---- */

static void cb_onmove(void) { logv(10, 0); }
static void cb_tick(void) { logv(11, 0); }
static void cb_periodic(void) { logv(12, 0); }
static int cb_altx(void) { logv(13, 0); return (int)(uint16)shim_ret[13]; }
static int cb_init(void) { logv(14, 0); return (int)(uint16)shim_ret[14]; }
static void cb_key(int key) { logv(15, 1, (int32_t)(uint16)key); }
static void cb_oldtimer(void) { logv(16, 0); }
static void cb_oldint9(void) { logv(18, 0); }
static void cb_oldint8(void) { logv(19, 0); }

void KEYB_vector(void);
void KEYB_nullCallback(int key);

/* the code pointers both sides know, by number */
static void *const known[] = {
	0, (void *)EvtNoCallback, (void *)EvtIret, (void *)EvtTimerHandler, (void *)EvtKeyCallback,
	(void *)KEYB_vector, (void *)KEYB_nullCallback, (void *)DrvCalibTimerInt,
	(void *)cb_onmove, (void *)cb_tick, (void *)cb_periodic, (void *)cb_altx, (void *)cb_init,
	(void *)cb_key, (void *)cb_oldtimer, (void *)shim_old_vector, (void *)cb_oldint9,
	(void *)cb_oldint8,
};
#define NKNOWN ((int)(sizeof known / sizeof known[0]))

static int32_t fn_id(void *p)
{
	int i;
	for (i = 0; i < NKNOWN; i++)
		if (known[i] == p)
			return i;
	return -1;
}

int32_t shim_fn_id(void *p) { return fn_id(p); }
void *shim_fn(int i) { return i >= 0 && i < NKNOWN ? known[i] : 0; }

void shim_drivers(void)
{
	drvPutChar = (tDrvFunc)drv_putchar;
	D_2020 = (tDrvFunc)drv_copy;
	D_2024 = (tDrvFunc)drv_fill;
	D_2B3A = (tDrvFunc)drv_restore;
	D_3530 = (tDrvFunc)drv_save;
	D_2BC6 = (tDrvFunc)drv_shape;
	D_2B34 = (tDrvFunc)drv_2b34;
	D_2B8C = (tDrvFunc)drv_2b8c;
}

/* ---- helpers for python: calls with host pointers, sizes ---- */

void *shim_ptr(uint32_t lin) { return arena + lin; }
int shim_sizeof(int which)
{
	switch (which) {
	case 0: return (int)sizeof(struct tSurface);
	case 1: return (int)sizeof(struct tText);
	case 2: return (int)sizeof(struct tMouse);
	case 3: return (int)sizeof(struct tEvtCode);
	case 4: return (int)sizeof(struct tKeybCode);
	}
	return 0;
}

/* the C side of a call python makes through shim_guard */
static int32_t g_args[8];
static int32_t g_ret;
static void *g_ptr[4];
int32_t *shim_gargs(void) { return g_args; }
void **shim_gptr(void) { return g_ptr; }
int32_t shim_gret(void) { return g_ret; }

static void g_evt_get(void) { EVT_get((char *)g_ptr[0]); }
static void g_evt_update(void) { EvtUpdate((char *)g_ptr[0], g_args[0]); }
static void g_check_altx(void) { EvtCheckAltX(); }
static void g_keycb(void) { EvtKeyCallback(g_args[0]); }
static void g_check_keys(void) { EvtCheckKeys(); }
static void g_line_full(void) { TXT_puts((char *)g_ptr[0]); }
static void g_putc(void) { TXT_putc(g_args[0]); }
static void g_keyb_int(void) { KEYB_interrupt((uint8_t)g_args[0]); }

int shim_call(int which)
{
	void (*f)(void) = 0;
	switch (which) {
	case 0: f = g_evt_get; break;
	case 1: f = g_evt_update; break;
	case 2: f = g_check_altx; break;
	case 3: f = g_keycb; break;
	case 4: f = g_check_keys; break;
	case 5: f = g_line_full; break;
	case 6: f = g_putc; break;
	case 7: f = g_keyb_int; break;
	}
	return shim_guard(f);
}

void shim_reset_callbacks(void)
{
	memset(vectors, 0, sizeof vectors);
	vectors[8] = cb_oldint8;
	vectors[9] = cb_oldint9;
}
