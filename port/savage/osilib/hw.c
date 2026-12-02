/* The machine of SAVAGE.EXE's library, in the port: what the assembly reached through IN/OUT
 * and interrupts (sosi.h's sosi_* functions). port/tests/sosi_shim.c replaces this file
 * under test.
 *
 *   int 33h        the platform's mouse (plat_mouse_present, plat_mouse_state), in the game's
 *                  320x200 pixels (x doubled: the driver's 640-pixel units); setting the
 *                  position (AX=4) cannot move the host's pointer and is ignored
 *   3DAh bit 3     the vertical retrace: waits on the 70.086 Hz frame grid (as U.EXE's port:
 *                  u6-decompiled's port/u/osilib/video.c), presenting and pumping meanwhile
 *   int 21h 35h/25h  runtime/wou/pit.c's vector table wou_vectors
 *   int 16h        the platform's BIOS keys
 *   ports 40h/43h  the timer chip: the port's int 8 rate is pit.c's (timerDivisor); a divisor
 *                  written directly (DrvCalibrate's 18.2 Hz while it counts) is not followed
 *   int 8 during DrvCalibrate: every sosi_drv_calls_per_tick driver calls
 */
#include "sosi.h"
#include "plat.h"

void port_exit(int code);

/* ---- int 33h ---- */

void sosi_int33(union REGS *r)
{
	int16_t x = 0, y = 0;
	uint16_t b = 0;

	switch (r->x.ax) {
	case 0:
		if (plat_mouse_present()) {
			r->x.ax = 0xFFFF;
			r->x.bx = 2;
		} else {
			r->x.ax = 0;
			r->x.bx = 0;
		}
		break;
	case 3:
		plat_video_dirty();
		plat_pump();
		plat_mouse_state(&x, &y, &b);
		if (x < 0)
			x = 0;
		if (x > 319)
			x = 319;
		if (y < 0)
			y = 0;
		if (y > 199)
			y = 199;
		r->x.cx = (uint16_t)(x * 2);
		r->x.dx = (uint16_t)y;
		r->x.bx = b;
		break;
	default:
		break;
	}
}

/* ---- the vertical retrace ---- */

#define VGA_FRAMES_PER_1000S 70086u

static uint64_t frame_of(uint32_t ms)
{
	return (uint64_t)ms * VGA_FRAMES_PER_1000S / 1000000u;
}

static uint32_t frame_start(uint64_t f)
{
	return (uint32_t)((f * 1000000u + VGA_FRAMES_PER_1000S - 1) / VGA_FRAMES_PER_1000S);
}

/* the retrace a VID_waitRetrace ended in: VID_inRetrace right after it (same frame, same
 * millisecond) is still in it, as in DOS */
static int credit;
static uint64_t credit_frame;
static uint32_t credit_ms;

static uint64_t next_frame(void)
{
	uint64_t f = frame_of(plat_ms()) + 1;
	uint32_t due = frame_start(f), now;

	plat_video_dirty();
	for (;;) {
		plat_pump();
		now = plat_ms();
		if ((int32_t)(now - due) >= 0)
			break;
		if (due - now > 1)
			plat_sleep_ms(due - now - 1);
	}
	return f;
}

void sosi_vsync(int kind, uint16 port)
{
	(void)port;
	if (kind == SOSI_VSYNC_IN && credit) {
		uint32_t now = plat_ms();
		credit = 0;
		if (now == credit_ms && frame_of(now) == credit_frame)
			return;
	}
	credit_frame = next_frame();
	credit_ms = plat_ms();
	credit = kind == SOSI_VSYNC_WAIT;
}

/* ---- interrupt vectors ---- */

extern void (*wou_vectors[256])(void);   /* runtime/wou/pit.c */

sosi_vector sosi_getvect(int n)
{
	return wou_vectors[n & 0xFF];
}

void sosi_setvect(int n, sosi_vector f)
{
	wou_vectors[n & 0xFF] = f;
}

/* ---- the BIOS keyboard ---- */

int sosi_bioskey(int cmd)
{
	if (cmd == 1)
		return plat_key_available();
	return plat_key_get();
}

/* ---- the timer chip ---- */

void sosi_pit_divisor(uint16 divisor)
{
	(void)divisor;
}

/* ---- DrvCalibrate's ticks ---- */

/* what DOS counted on a fast machine of 1990 and more: 2048 calls of the driver routine a
 * tick give DrvCalibrate() = 8, the least that keeps frame skipping off (main.c) */
unsigned sosi_drv_calls_per_tick = 2048;
static unsigned calib_calls;

void sosi_calib_poll(void)
{
	if (++calib_calls < sosi_drv_calls_per_tick)
		return;
	calib_calls = 0;
	if (wou_vectors[8])
		wou_vectors[8]();
}

/* ---- Ctrl-Alt-Delete ---- */

void sosi_reboot(void)
{
	plat_log("SAVAGE: Ctrl-Alt-Del (DOS reboots): the session ends");
	port_exit(0);
}
