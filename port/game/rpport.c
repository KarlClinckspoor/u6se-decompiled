/* The port's side of Exhume's replay.c (port/include/rpport.h, the bindings): what the bindings
 * call that the port has to supply. Compiled with the game's sources (se.h, compat.h), since it
 * reads the game's own variables. Ultima VI's port/game/rpport.c is the model. */
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif
#pragma pack(1)     /* compat.h's packing, which an Apple header may have reset */
#include "se.h"
#include "dosmem.h"

#ifndef O_BINARY
#define O_BINARY 0
#endif

uint32_t se_rand_seed(void);

unsigned char se_rp_keystate[1];
int16_t se_rp_joy[4];
uint32_t se_rp_clock;

/* the session sets them (se_rp_set_replay, se_rp_set_record, below): the recording read as
 * replay.c's REPLAY.IN, and the folder the other files go to */
const char *se_rp_replay_path;
static const char *se_rp_out_dir;
const char *se_game_home(void);

/* replay.c's port-only references: enhance_on and enhance_names are the fixes' (runtime/sys/
 * rtfixes.c); no cheats (test set-ups go through the saved game instead) */
int cheat_scripted(void) { return 0; }
int bc_open_host(const char *name, int flags, int mode) { return open(name, flags | O_BINARY, mode); }

/* dump_screen's (rpport.h's RP_DUMP writes PAL and SCRN itself and never calls it) */
const unsigned char *vga_plane(int p) { static unsigned char z[0x10000]; (void)p; return z; }
unsigned char vga_reg_crtc(int i) { (void)i; return 0; }
void vga_get_dac(unsigned char rgb6[768]) { memset(rgb6, 0, 768); }
uint32 port_rand_seed(void) { return se_rand_seed(); }

/* NULL's stand-ins: DS:0..30h as Turbo C++ 1.00's C0 leaves it in GAME.EXE (four zero bytes, its
 * copyright and the start of "Null pointer assignment", which sum from DS:4 to 0E40h,
 * RP_NULL_SUM), and a vector table of zeros. The port has neither; tools/replay.py checks NULL in
 * each build alone. */
unsigned char *port_null_copy(int far_table)
{
	static unsigned char ds0[0x31] =
		"\0\0\0\0Turbo C++ - Copyright 1990 Borland Intl.\0Null";
	static unsigned char ivt[0x400];
	return far_table ? ivt : ds0;
}

/* PAL and SCRN as the DOS build's RP_SE_SCREEN reads them: the DAC through ports 3C7h/3C9h and
 * A000:0000 while the game has the VGA in mode 13h (port/gfx/mcga.c); before, what DOS's text mode
 * 3 holds there (Ultima VI's rpport.c: the EGA's 64 colours in the DAC, A000:0000 reading FFh) */
int mcga_mode13(void);
unsigned char *mcga_screen(void);
const unsigned char *se_rp_screen(unsigned char pal[768])
{
	static unsigned char text_frame[64000];
	int i;
	if (mcga_mode13()) {
		outportb(0x3C7, 0);
		for (i = 0; i < 768; i++)
			pal[i] = inportb(0x3C9);
		return mcga_screen();
	}
	memset(pal, 0, 768);
	for (i = 0; i < 64; i++) {
		pal[i * 3 + 0] = (unsigned char)((i & 4 ? 0x2A : 0) + (i & 0x20 ? 0x15 : 0));
		pal[i * 3 + 1] = (unsigned char)((i & 2 ? 0x2A : 0) + (i & 0x10 ? 0x15 : 0));
		pal[i * 3 + 2] = (unsigned char)((i & 1 ? 0x2A : 0) + (i & 0x08 ? 0x15 : 0));
	}
	memset(text_frame, 0xFF, sizeof text_frame);
	return text_frame;
}

/* the conventional heap HEAP_init took (LIB/HEAP.C's D_406C, D_4070 bytes), in the DOS arena */
extern unsigned char far *D_406C;
extern int32 D_4070;
unsigned char *se_rp_heap(uint32_t *len)
{
	*len = (uint32_t)D_4070;
	return D_406C;
}

/* LIB/HEAP.C's HEAP_init takes farcoreleft() whole with farmalloc. DOS gives that block ending at
 * 9FFE4h, wherever the program ends (the replay build's DOSBox-X: 45BB:0004 and 5A430h bytes for
 * a build of 289664 bytes), behind Borland's 4-byte header; the port's arena gives it at the same
 * place, so the heap's block table and every far block are DOS's, byte for byte. size: the value
 * HEAP_init got, recorded or replayed (RV_FARCORE). */
#define SE_DOS_HEAP_END 0x9FFE4UL
void se_heap_place(int32 size)
{
	uint32_t data = (uint32_t)(SE_DOS_HEAP_END - (uint32_t)size);
	dosmem_set_heap(data - 4, 4);
}

/* main.c's rp_se_shutdown (the replay DOS build's): the temporary object blocks deleted from
 * SAVEGAME, which the runs compare; the music, the timer and the video mode are the port's exit's */
void se_port_rp_shutdown(void)
{
	OBJ_DeleteTmpBlocks();
}

/* replay.c's other files (STATE.OUT, RECORD.OUT, TRACE.OUT): in the session's folder, else in the
 * folder the game runs in */
static void home_path(char *out, size_t n, const char *name)
{
	const char *h = se_rp_out_dir ? se_rp_out_dir : se_game_home();
	snprintf(out, n, "%s/%s", h && h[0] ? h : ".", name);
}

int se_rp_open_in(const char *name)
{
	char p[1100];
	if (!strcmp(name, "REPLAY.IN")) {
		if (!se_rp_replay_path)
			return -1;
		return open(se_rp_replay_path, O_RDONLY | O_BINARY);
	}
	home_path(p, sizeof p, name);
	return open(p, O_RDONLY | O_BINARY);
}

int se_rp_open_out(const char *name, int flags)
{
	char p[1100];
	home_path(p, sizeof p, name);
	return open(p, flags | O_BINARY, 0644);
}

/* replay.c's mode, which the port's main chooses before the game starts (replay.c: RP_OFF 0,
 * RP_RECORD 1, RP_REPLAY 2) */
extern int16 rp_request;
extern int16 rp_blackbox;
void se_rp_set_off(void)
{
	rp_request = 0;
	rp_blackbox = 0;
}
void se_rp_set_record(const char *dir)
{
	se_rp_out_dir = dir;
	rp_request = 1;
	rp_blackbox = 0;
}
void se_rp_set_replay(const char *file, const char *out_dir)
{
	se_rp_replay_path = file;
	se_rp_out_dir = out_dir;
	rp_request = 2;
	rp_blackbox = 0;
}

/* portable.h's FAR_COPY, which replay.c's dump_far copies through: the port's far pointers are
 * host pointers already */
void port_far_copy(void *dst, const void *src, unsigned n)
{
	memcpy(dst, src, n);
}
