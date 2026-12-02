/* SAVAGE.EXE in the port: the Turbo C library calls its C makes that GAME.EXE's does not (Ultima
 * VI's port/u/osilib/conio.c and urun.c are the model). Not renamed: GAME.EXE's port has none of
 * these names. SAVAGE.EXE's keys are read live (not recorded).
 *
 * kbhit, getch: Turbo C's are DOS functions 0Bh (input status: -1 when a character is there) and
 * 07h (a character, no echo). DOS takes the BIOS word (int 16h AH=0) and gives its ASCII byte; for
 * a key without one (ASCII 0; E0h, the enhanced keyboard's grey keys) it gives 0 and keeps the scan
 * code for the next call: the next getch returns it at once, and kbhit says a character is there.
 * Both are poll points: the platform pumped (which presents the screen), the busy-poll throttle of
 * runtime/wou/timer.c. */
#include "osi.h"
#include "plat.h"
#include "dosint.h"
#include "dosmem.h"
#include "vgadac.h"
#include "video.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static int pending = -1;   /* the scan code of an extended key, for the next getch */
static uint16_t ahead;     /* a word taken by kbhit, for getch */

/* --feed-dos SCRIPT (tests): KEYFEED.COM's mode dos (tools/se/keyfeed.py) in the port. SCRIPT is
 * "GAP:BYTE ..." (decimal, hex), keyfeed.parse_keys(..., 'dos')'s entries. kbhit says "a key"
 * once it has been asked GAP times since the last key was read (counting the "no"s), getch gives
 * the byte at once; a key without ASCII is two entries, 0 then the scan code. So the port is
 * typed at the polls DOS was, whatever the host's speed. With the script used up, the keyboard is
 * the host's (KEYFEED says "no key" for ever then: a test ends before). */
static struct { uint16_t gap; uint8_t b; } *feed;
#define FEED_POLL_MS 25    /* --video: a poll's time, as GAME.EXE's (runtime/wou/timer.c) */
static int feed_n, feed_i, feed_cnt;

void s_set_feed(const char *script)
{
	const char *p = script;
	int cap = 0;

	while (p && *p) {
		char *e;
		unsigned long g, b;
		while (*p == ' ')
			p++;
		if (!*p)
			break;
		g = strtoul(p, &e, 10);
		if (*e != ':')
			break;
		b = strtoul(e + 1, &e, 16);
		if (feed_n == cap) {
			cap = cap ? cap * 2 : 64;
			feed = realloc(feed, (size_t)cap * sizeof *feed);
		}
		feed[feed_n].gap = (uint16_t)g;
		feed[feed_n++].b = (uint8_t)b;
		p = e;
	}
}

/* --dump-screens FILE (tests): at each key read from the feed, before it is given, the screen
 * (A000:0000, 64000 bytes) and the DAC (768 bytes, 6 bits each) appended to FILE, as KEYFEED.COM's
 * dump does in DOS (tools/se/keyfeed.py; rp.py savage-screens compares the two) */
static const char *dump_path;

void s_set_dump(const char *path)
{
	FILE *f = fopen(path, "wb");
	if (f)
		fclose(f);
	dump_path = path;
}

static void dump_screen(void)
{
	FILE *f;
	if (!dump_path || !(f = fopen(dump_path, "ab")))
		return;
	fwrite(dos_mk_fp(0xA000, 0), 1, 64000, f);
	fwrite(vga_palette, 1, 768, f);
	fclose(f);
}

static uint16_t take_key(void)
{
	return plat_key_available() ? plat_key_get() : 0;
}

int kbhit(void)
{
	plat_pump();
	if (feed_i < feed_n) {
		if (feed_cnt >= feed[feed_i].gap)
			return -1;
		feed_cnt++;
		return 0;
	}
	if (pending >= 0 || ahead) {
		osi_poll_idle(1);
		return -1;
	}
	ahead = take_key();
	osi_poll_idle(ahead != 0);
	return ahead ? -1 : 0;
}

int getch(void)
{
	uint16_t w;
	uint8_t al;

	if (feed_i < feed_n) {
		/* --video (a live run): a key read by getch without kbhit's polls first (the main
		 * menu's) waits out what is left of its gap, FEED_POLL_MS a poll, so that the video
		 * shows the screen it is typed at. Without --video, as KEYFEED.COM: at once */
		while (video_recording() && feed_cnt < feed[feed_i].gap && !plat_quit_requested()) {
			plat_sleep_ms(FEED_POLL_MS);
			plat_pump();
			feed_cnt++;
		}
		plat_pump();
		dump_screen();
		feed_cnt = 0;
		return feed[feed_i++].b;
	}
	if (pending >= 0) {
		w = (uint16_t)pending;
		pending = -1;
		return w;
	}
	for (;;) {
		if (ahead) {
			w = ahead;
			ahead = 0;
			break;
		}
		plat_pump();
		w = take_key();
		if (w)
			break;
		plat_sleep_ms(1);
	}
	osi_poll_idle(1);
	al = (uint8_t)w;
	if (al == 0xE0 && (w >> 8) != 0)
		al = 0;
	if (al == 0) {
		pending = (uint8_t)(w >> 8);
		return 0;
	}
	return al;
}

/* dir.h: the port has one drive, the game's (dosint.c); setdisk gives the number of drives, as
 * DOS function 0Eh does (LASTDRIVE: 26) */
int setdisk(int drive)
{
	dos_select_drive(drive);
	return 26;
}

int getdisk(void)
{
	return dos_current_drive();
}

/* the critical error handler (int 24h) and control-break: the port has no critical errors, and
 * the window's close button ends the program (plat_quit_requested) */
void harderr(int (*handler)())
{
	(void)handler;
}

void hardretn(int retcode)
{
	(void)retcode;
}

void ctrlbrk(int (*handler)(void))
{
	(void)handler;
}

int setcbrk(int value)
{
	return value;
}

/* the PC speaker (CritErrHandler's beep) */
void sound(unsigned frequency)
{
	plat_speaker(frequency);
}

void nosound(void)
{
	plat_speaker(0);
}

/* Borland's number formatting (TXTPRINT.C's %d %u %D %U %x): digits in upper case as Borland's
 * (strupr makes %x's so anyway); itoa takes Turbo C's 16-bit int, signed in radix 10 only */
static char *fmt_ul(uint32_t v, char *s, int radix, int neg)
{
	char tmp[34];
	int n = 0, i = 0;

	if (radix < 2 || radix > 36) {
		s[0] = 0;
		return s;
	}
	do {
		int d = (int)(v % (uint32_t)radix);
		tmp[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
		v /= (uint32_t)radix;
	} while (v);
	if (neg)
		s[i++] = '-';
	while (n)
		s[i++] = tmp[--n];
	s[i] = 0;
	return s;
}

char *itoa(int value, char *s, int radix)
{
	int16_t v = (int16_t)value;
	if (radix == 10 && v < 0)
		return fmt_ul((uint32_t)(-(int32_t)v), s, radix, 1);
	return fmt_ul(radix == 10 ? (uint32_t)v : (uint16_t)v, s, radix, 0);
}

char *ltoa(long value, char *s, int radix)
{
	int32_t v = (int32_t)value;   /* Turbo C's long: 32 bits */
	if (radix == 10 && v < 0)
		return fmt_ul((uint32_t)0 - (uint32_t)v, s, radix, 1);
	return fmt_ul((uint32_t)v, s, radix, 0);
}

char *ultoa(unsigned long value, char *s, int radix)
{
	return fmt_ul((uint32_t)value, s, radix, 0);
}

char *strupr(char *s)
{
	char *p;
	for (p = s; *p; p++)
		if (*p >= 'a' && *p <= 'z')
			*p = (char)(*p - 32);
	return s;
}

/* the vertical retrace: wait for the next frame of a fixed 70.086 Hz grid (Ultima VI's port's
 * frame clock), pumping the platform, so that loops paced by it keep the original's speed
 * (TM.DRV's dissolve, +2C) */
void s_wait_retrace(void)
{
	uint64_t now = plat_real_ms();
	uint64_t frame = now * 70086u / 1000000u;
	uint64_t next_ms = ((frame + 1) * 1000000u + 70085u) / 70086u;

	plat_pump();
	while ((now = plat_real_ms()) < next_ms) {
		if (next_ms - now > 1)
			plat_sleep_ms(1);
	}
}

/* execv: SAVAGE.EXE runs GAME.EXE (StartGame). The exec handler (port/sys/portmain.c) goes on
 * with GAME.EXE in this process; without one it fails as DOS would */
int execv(const char *path, char *const argv[])
{
	const char *args[18];
	int n = 0;

	args[n++] = path;
	while (n < 17 && argv && argv[n - 1])
		args[n] = argv[n - 1], n++;
	args[n++] = 0;
	return dos_execl_list(n, args);
}
