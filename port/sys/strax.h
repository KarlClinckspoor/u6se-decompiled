/* STRAX.DRV's AdLib entry in C (port/sys/strax.c): the entries Savage Empire's music library
 * (SRC_S/music.c) calls through its driver pointers, and the port's own controls.
 *
 * Included by port/include/gamecompat.h (so the library's host branch sees the entries) and by
 * strax.c and its test shim (port/tests/strax_shim.c). */
#ifndef PORT_STRAX_H
#define PORT_STRAX_H

#include <stdint.h>

/* the library's entries (STRAX.DRV header words 1..9; each pascal in DOS) */
void *STRAX_init(void);                         /* +2:  the driver's struct tDrvInfo */
void STRAX_loadBank(void *bank);                /* +4:  the timbre bank (SAVAGE.TIM entry 1) */
void STRAX_shutdown(void);                      /* +6 */
void STRAX_timer(void);                         /* +8:  int 8: envelopes, vibrato; chains on */
void STRAX_note(int ch, int note, int vel);     /* +0A: velocity 0: note off */
void STRAX_controller(int ch, int ctl, int val);/* +0C: 1, 7, 79h, 7Bh */
void STRAX_pitchBend(int ch, int lsb, int msb); /* +0E */
void STRAX_program(int ch, int prog);           /* +10h */
void STRAX_setPort(int port);                   /* +12h: (the OPL's port; nothing calls it) */

/* the library's LoadSoundDriver (host branch): STRAX.DRV's entry card (LZC_load'ed, image)
 * is the AdLib one this file rewrites: takes its data, returns 1; else 0 (no music) */
int STRAX_attach(int card, const void *image);

/* ---- the port's ---- */

/* the music's volume, 0..100 */
void strax_set_volume(int v);

/* --video (video.c): the chip's writes taken at once, and n samples of it rendered on demand */
void strax_video_begin(int rate);
void strax_video_render(int16_t *out, int frames);

/* tests (port/tests/strax_shim.c): called with every OPL register write, in the order the
 * driver makes them (0: none) */
extern void (*strax_write_hook)(int reg, int val);
/* the driver's variables (its segment: offsets as in STRAX.DRV's entry) */
uint8_t *strax_state(void);

#endif
