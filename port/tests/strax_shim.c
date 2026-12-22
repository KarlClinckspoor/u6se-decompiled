/* Test shim for runtime/wou/strax.c (port/tests/strax_diff.py), built into one shared library with
 * strax.c, Nuked OPL3 and the library's own player, SRC_S/music.c (compiled as the port compiles
 * it, with runtime/include/compat.h).
 *
 * Two jobs:
 *   - the call sequences: music.c plays the songs and the sound effects with "recording" driver
 *     entries, which log each call (entry, arguments) instead of running a driver: the calls the
 *     game's library makes, in its order, tick by tick (gen_*);
 *   - the C driver: strax.c's entries, its OPL writes collected by strax_write_hook (c_*).
 * strax_diff.py runs the same log on the original driver in unicorn and compares. */
#include <stdint.h>
#include <string.h>

#include "plat.h"
#include "rtgame.h"
#include "strax.h"

/* ---- what strax.c needs from the platform, and wou.c from the game ---- */
const RtGame rt_game = { .name = "se" };
void plat_set_music(plat_music_fn fn) { (void)fn; }
void plat_audio_lock(void) { }
void plat_audio_unlock(void) { }
uint32_t wou_timer_phase(void) { return 0; }    /* pit.c's: the queue to the audio thread is not used here */

/* ---- what music.c needs: its uninitialised data and the other modules ---- */
typedef void (*fn3)(int, int, int);
typedef void (*fn2)(int, int);
typedef void (*fn1)(void *);
typedef void (*fn0)(void);
typedef void *(*fninit)(void);

fn2 D_2814;
void *D_2B2A;
fninit D_2B6E;
fn3 D_2B9E;
fn1 D_2BAE;
uint16_t *D_2BC2;
fn0 D_2BD2;
void *D_2BE0;
void *D_34E4;
void *D_34E8;
fn3 D_34F6;
fn3 D_34FA;
int16_t D_3EEA[32];
unsigned char *D_3F2A[32];
char D_3FAA[8];
fn0 D_3FB2;
void *D_3FB6;
unsigned char D_3FBA[32];
int16_t D_3FDA;
char D_3FDC[8];
int16_t D_3FE4;
int32_t D_3FE6[32];
int16_t D_4066;
int16_t emsInUse;

void *LZC_load(char *name, int index, int32_t a, int flags, int32_t b)
{
	(void)name; (void)index; (void)a; (void)flags; (void)b;
	return 0;
}
int MEM_free(void *p) { (void)p; return 0; }
void *EMS_map(void *p) { return p; }
int EMS_saveMap(void) { return 1; }
int EMS_restoreMap(void) { return 0; }
int HookVector(int n, void *h, void *s, void *c) { (void)n; (void)h; (void)s; (void)c; return 0; }
int SetTimerRate(int hz) { (void)hz; return 0; }
int UnhookAll(void) { return 0; }
int LoopDelay(void) { return 0; }
void disable(void) { }
void enable(void) { }

/* music.c's (cdecl in DOS) */
extern int16_t soundCard, musicMarker, musicStopped, musicFlags, sfxReady;
extern void *curSong, *nextSong;
void SoundTimer(void);
int PlaySong(void *song);
void FadeOutMusic(int time);
void FadeToSong(void *song, int time, int flags);
void SetNextSong(void *song, int flags);
void SetMusicVolume(int vol);
void SetMusicOn(int on);
void StopAllSounds(void);
void ShutdownSound(void);
void *PlaySound(void *steps, int flags, int volume, int pan, int id, int prio);

/* ---- the log ---- */
enum { OP_INIT, OP_BANK, OP_SHUTDOWN, OP_TIMER, OP_NOTE, OP_CTL, OP_BEND, OP_PROG };
#define LOG_MAX (1 << 22)
static int32_t log_buf[LOG_MAX * 4];
static int log_n;

static void rec(int op, int a, int b, int c)
{
	if (log_n < LOG_MAX) {
		log_buf[log_n * 4] = op;
		log_buf[log_n * 4 + 1] = a;
		log_buf[log_n * 4 + 2] = b;
		log_buf[log_n * 4 + 3] = c;
		log_n++;
	}
}

static void r_note(int ch, int n, int v) { rec(OP_NOTE, ch, n, v); }
static void r_ctl(int ch, int c, int v) { rec(OP_CTL, ch, c, v); }
static void r_bend(int ch, int l, int m) { rec(OP_BEND, ch, l, m); }
static void r_prog(int ch, int p) { rec(OP_PROG, ch, p, 0); }
static void r_shutdown(void) { rec(OP_SHUTDOWN, 0, 0, 0); }
static void chain_none(void) { }

/* the library with the recording driver, after InitSound for an AdLib (soundCard 2): the
 * driver's init, the bank and InitSound's 17 programs are logged as InitSound makes them */
void gen_start(void)
{
	static const int progs[17] = {0x80, 0x72, 0x83, 0x71, 0x86, 0x87, 0x85, 0x84, 0x81, 0x88,
	                              0x8d, 0x8f, 0x90, 0x91, 0x93, 0x8c, 0x8b};
	int i;
	log_n = 0;
	soundCard = 2;
	emsInUse = 0;
	D_2B9E = r_note;
	D_34F6 = r_ctl;
	D_34FA = r_bend;
	D_2814 = r_prog;
	D_2BD2 = r_shutdown;
	D_3FB2 = chain_none;
	rec(OP_INIT, 0, 0, 0);
	rec(OP_BANK, 0, 0, 0);
	for (i = 0; i < 17; i++)
		(*D_2814)(10 + i, progs[i]);
	musicStopped = 1;
	curSong = 0;
	nextSong = 0;
	musicFlags = 0;
	sfxReady = 1;
}

/* a timer tick: the driver's routine (hooked last, it runs first), then the library's */
void gen_tick(void) { rec(OP_TIMER, 0, 0, 0); SoundTimer(); }
void gen_play(void *song) { PlaySong(song); }
void gen_fade_to(void *song, int t) { FadeToSong(song, t, 0); }
void gen_next(void *song) { SetNextSong(song, 0); }
void gen_fade(int t) { FadeOutMusic(t); }
void gen_volume(int v) { SetMusicVolume(v); }
void gen_music_on(int on) { SetMusicOn(on); }
void gen_sfx(void *step, int flags, int vol, int pan) { PlaySound(step, flags, vol, pan, 0, 2); }
void gen_stop_sfx(void) { StopAllSounds(); }
void gen_shutdown(void) { ShutdownSound(); }
int gen_marker(void) { return musicMarker; }
int32_t *gen_log(int *n) { *n = log_n; return log_buf; }

/* ---- the C driver ---- */
#define W_MAX (1 << 16)
static int32_t w_buf[W_MAX];
static int w_n;

static void on_write(int reg, int val)
{
	if (w_n < W_MAX)
		w_buf[w_n++] = reg << 8 | val;
}

int c_attach(const void *image)
{
	strax_write_hook = on_write;
	return STRAX_attach(1, image);
}

/* runs call op of the log; returns the writes it made (in *w) */
int c_call(int op, int a, int b, int c, const void *bank, int32_t **w)
{
	w_n = 0;
	switch (op) {
	case OP_INIT: STRAX_init(); break;
	case OP_BANK: STRAX_loadBank((void *)bank); break;
	case OP_SHUTDOWN: STRAX_shutdown(); break;
	case OP_TIMER: STRAX_timer(); break;
	case OP_NOTE: STRAX_note(a, b, c); break;
	case OP_CTL: STRAX_controller(a, b, c); break;
	case OP_BEND: STRAX_pitchBend(a, b, c); break;
	case OP_PROG: STRAX_program(a, b); break;
	}
	*w = w_buf;
	return w_n;
}

uint8_t *c_state(void) { return strax_state(); }
