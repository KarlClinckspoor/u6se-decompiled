/* STRAX.DRV's AdLib entry rewritten in C, playing through an emulated OPL2 (Nuked OPL3,
 * runtime/third_party/nuked-opl3, in its OPL2-compatible mode).
 *
 * STRAX.DRV (in the game folder) is a .lzc library of three drivers, one per sound card: entry 0
 * the Roland MT-32's, entry 1 the AdLib's (LZW-packed, 3838 bytes unpacked), entry 2 the third
 * card's (SRC_S/music.c's soundCard - 1 picks it). Each is loaded at a paragraph and called far,
 * pascal, through the offsets of its first words (SRC_S/music.c's LoadSoundDriver):
 *
 *   +2   init()                  returns the driver's struct tDrvInfo (cs:0014h): ok = 1, the
 *                                chain vector of its timer routine at +2 (HookVector fills it)
 *   +4   loadBank(bank)          the timbre bank (SAVAGE.TIM's entry 1: a count, then 48 bytes a
 *                                timbre, each at a paragraph): melodic mode, waveforms enabled
 *   +6   shutdown()              every channel's frequency to 0, key off
 *   +8   timer                   (an interrupt routine, hooked on int 8 at 60 Hz) each voice's
 *                                pitch envelope and vibrato, then it chains on
 *   +0A  note(ch, note, vel)     MIDI note on (vel 0: off) on channel ch (1..26)
 *   +0C  controller(ch, c, v)    1 modulation (the vibrato's depth), 7 volume, 79h reset, 7Bh
 *                                all notes off; on channel 10 also channels 11..26 (the drums,
 *                                which the library maps to 10..26, see its drumChan)
 *   +0E  pitchBend(ch, lsb, msb)
 *   +10h program(ch, prog)       the timbre whose byte 2Fh is prog (else the first)
 *   +12h setPort(port)           (388h; nothing calls it)
 *
 * It is compiled C (Turbo C's style, DS = CS) of 11 voices: the 9 OPL2 channels, and in rhythm
 * mode (entered when a percussion timbre, byte 0Bh 6..10, is given to a channel) 6 melodic
 * voices and the 5 percussion ones (bass drum 6, snare 7, tom 8, cymbal 9, hi-hat 10). A timbre:
 *
 *   00-04  the modulator's registers 20h, 40h, 60h, 80h, E0h     05-09  the carrier's
 *   0A     register C0h        0B  percussion voice (0: melodic)    0C, 0D  carrier's, modulator's
 *          level by velocity (shift)      0E  pitch bend range     0F  modulation's depth scale
 *   10     vibrato rate        11  vibrato depth      12  the pitch envelope's start (word)
 *   14-23  its four stages: (rate, target) words, three on the note, the last after it
 *   24     detune (word)       26  the next timbre plays with this one (layered)
 *   27     keyboard scaling (signed shift)                         2F  the program number
 *
 * A voice's pitch is 8.8 semitones: the note (scaled about middle C), the channel's bend, the
 * envelope, the vibrato and the detune; calc_freq turns it into an F-number and block.
 *
 * As Ultima VI's adlib.c does, the driver's variables stay in drv[], its segment, at their
 * offsets, initialised from the binary (the game's STRAX.DRV, which LoadSoundDriver loads
 * anyway: STRAX_attach copies it), so that the odd cases read what DOS read: a channel never
 * given a program uses the "segment" the bank's count left there, a note far below the
 * table reads the bytes before it, a voice without a channel (FFh) reads its bend from the
 * code. The timbre bank is addressed as the driver does, segment and offset: the bank sits at
 * the virtual segment BANK_SEG, and what lies outside it reads as 0 (the test's unicorn has
 * zeros there).
 *
 * The port's threads: the library calls every entry from the game's thread (its timer routines
 * run from se_timer_pump, port/lib/pit.c, at the game's wait and poll points); the audio
 * callback renders. The register writes go through a queue, each with the timer tick it was
 * made in; the audio side plays one tick of them every 1/60 s of sound (1193182 / 19886 Hz, the
 * rate SetTimerRate(60) gives), a few ticks behind the game, so the bursts in which the game's
 * thread runs its ticks (and the audio callback's own 2048-frame bursts) come out evenly spaced.
 * The writes of a tick go to the chip through its write buffer, which spaces them (a key off and
 * a key on of one channel on the same sample would not restart the note: LESSONS_PORT.md 7). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "plat.h"
#include "nuked-opl3/opl3.h"
#include "strax.h"

/* ---- the driver's segment ---- */

#define IMAGE_SIZE 3838         /* STRAX.DRV's entry 1, unpacked */
static uint8_t drv[0x10000];
static int attached;

#define B(o)      (drv[(uint16_t)(o)])
#define W(o)      ((uint16_t)(drv[(uint16_t)(o)] | drv[(uint16_t)((o) + 1)] << 8))
#define SB(o, v)  (drv[(uint16_t)(o)] = (uint8_t)(v))
#define SW(o, v)  setw((uint16_t)(o), (uint16_t)(v))

static void setw(uint16_t o, uint16_t v)
{
	drv[o] = (uint8_t)v;
	drv[(uint16_t)(o + 1)] = (uint8_t)(v >> 8);
}

/* the variables (offsets in the segment); [n]: per voice (11) or channel (32) */
#define BANK_OFS  0x028         /* word: the first timbre's offset (the bank's + 1) */
#define BANK_SEGV 0x02A         /* word: its segment */
#define BANK_N    0x02C         /* byte: the timbres */
#define PORT      0x02D         /* word: 388h */
#define NVOICES   0x02F         /* byte: melodic voices: 9, 6 in rhythm mode (0 after shutdown) */
#define RHYTHM    0x030         /* byte: register BDh */
#define V_NOTE    0x031         /* [11] the note */
#define V_PITCH   0x03C         /* [11] words: the note's pitch (8.8, scaled) */
#define V_SEG     0x052         /* [11] words: the timbre (FFFFh: none) */
#define V_STATE   0x068         /* [11] 0 released, 1 free, 2.. on (the envelope's stage) */
#define LIST      0x073         /* [13] the voices in two lists: free (from 11), in use (from 12) */
#define V_CHAN    0x080         /* [11] the channel (0-based; FFh: none) */
#define C_SEG     0x08B         /* [32] words: the channel's timbre */
#define V_PENV    0x0CB         /* [11] words: the pitch envelope */
#define C_BEND    0x0E1         /* [32] words: the channel's pitch bend */
#define V_VIB     0x121         /* [11] words: the vibrato */
#define V_PHASE   0x137         /* [11] the vibrato's phase */
#define C_VRATE   0x142         /* [32] the vibrato's rate */
#define C_VDEPTH  0x162         /* [32] words: its depth */
#define C_VOL     0x1A2         /* [32] words: the volume + 80h */
#define RBITS     0x1DC         /* [voice 6..10] the voice's bit in BDh */
#define CAR_OP    0x1E7         /* [9] melodic, then [11] rhythm mode: each voice's carrier */
#define MOD_OP    0x1FB         /* [9], [11]: and modulator */
#define FNUM      0x20F         /* [13] words: F-numbers, C# .. C# */
#define STAGE     0x229         /* [6] the envelope stage of each state (0: none) */

/* the timbre bank: segment and offset as the driver addresses it */
#define BANK_SEG  0x2000
static const uint8_t *bank;
static uint32_t bank_len;

static uint8_t tb(uint16_t seg, uint16_t off)
{
	int32_t a = (int32_t)seg * 16 + off - (int32_t)BANK_SEG * 16;
	return bank && a >= 0 && (uint32_t)a < bank_len ? bank[a] : 0;
}

static uint16_t tw(uint16_t seg, uint16_t off)
{
	return (uint16_t)(tb(seg, off) | tb(seg, (uint16_t)(off + 1)) << 8);
}

/* sar with the count's low 5 bits (a 286 or later; unicorn's too) */
static int16_t sar16(int16_t v, unsigned c)
{
	c &= 0x1f;
	return (int16_t)(v >> (c > 15 ? 15 : c));
}

/* ---- the OPL chip and the queue to the audio thread ---- */

void (*strax_write_hook)(int reg, int val);

static opl3_chip chip;
static int chip_rate;
static int volume = 100;
static uint8_t opl_regs[256], opl_set[256];     /* what the chip was given: for a reset */

struct qent {
	uint32_t tick;
	uint8_t reg, val;
};
#define QSIZE 16384
static struct qent queue[QSIZE];
static unsigned q_head, q_tail;     /* the next to play, the next free */
static uint32_t gen_tick;           /* the game's: the driver's timer routine's calls */
static uint32_t play_tick;          /* the audio's: the tick it plays */
static int play_synced;
static uint32_t tick_frac;

/* the audio plays TARGET_LAG ticks behind the game (133 ms, more than the audio callback's
 * 2048 frames and the gaps between the game's pumps); closer, it waits a tick, further it plays
 * two ticks' writes in one, and beyond MAX_LAG (the game ran a burst, or the audio stalled) it
 * jumps back to TARGET_LAG */
#define TARGET_LAG 8
#define MAX_LAG    40

static FILE *trace;                 /* SE_STRAX_TRACE: the entries' calls and the writes */

static void chip_write(uint8_t reg, uint8_t val, int buffered)
{
	opl_regs[reg] = val;
	opl_set[reg] = 1;
	if (buffered)
		OPL3_WriteRegBuffered(&chip, reg, val);
	else
		OPL3_WriteReg(&chip, reg, val);
}

static void chip_reset(int rate)
{
	int r;
	OPL3_Reset(&chip, (uint32_t)rate);
	chip_rate = rate;
	for (r = 0; r < 256; r++)
		if (opl_set[r])
			OPL3_WriteReg(&chip, (uint16_t)r, opl_regs[r]);
}

/* 0264: register al = ah (with the card's waits, which the emulator does not need) */
static void opl(unsigned reg, unsigned val)
{
	reg &= 0xff;
	val &= 0xff;
	if (trace)
		fprintf(trace, "W %02X %02X\n", reg, val);
	if (strax_write_hook) {
		strax_write_hook((int)reg, (int)val);
		return;
	}
	plat_audio_lock();
	if ((q_tail + 1) % QSIZE == q_head) {
		/* no audio thread taking them (no audio device): to the chip at once */
		chip_write(queue[q_head].reg, queue[q_head].val, 0);
		q_head = (q_head + 1) % QSIZE;
	}
	queue[q_tail].tick = gen_tick;
	queue[q_tail].reg = (uint8_t)reg;
	queue[q_tail].val = (uint8_t)val;
	q_tail = (q_tail + 1) % QSIZE;
	plat_audio_unlock();
}

/* an audio tick: the writes of the game's ticks up to play_tick */
static void audio_tick(void)
{
	int32_t lag = (int32_t)(gen_tick - play_tick);
	if (!play_synced || lag > MAX_LAG || lag < 0) {
		play_synced = 1;
		play_tick = gen_tick - TARGET_LAG;
	} else if (lag > TARGET_LAG + 4) {
		play_tick += 2;
	} else if (lag >= TARGET_LAG - 3) {
		play_tick++;
	}
	while (q_head != q_tail && (int32_t)(queue[q_head].tick - play_tick) <= 0) {
		chip_write(queue[q_head].reg, queue[q_head].val, 1);
		q_head = (q_head + 1) % QSIZE;
	}
}

#define PIT_HZ  1193182u
#define DIVISOR 19886u              /* 1193182 / 60 */

/* the audio callback (under the audio lock) */
static void render(int16_t *out, int frames, int rate)
{
	int i;
	if (rate != chip_rate)
		chip_reset(rate);
	for (i = 0; i < frames; i++) {
		int16_t s[2];
		int32_t v;
		tick_frac += PIT_HZ;
		while (tick_frac >= (uint32_t)rate * DIVISOR) {
			tick_frac -= (uint32_t)rate * DIVISOR;
			audio_tick();
		}
		OPL3_GenerateResampled(&chip, s);
		v = out[i] + (int32_t)s[0] * volume / 40;
		out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
	}
}

/* --video (port/sys/video.c): the writes go to the chip at once, and video.c renders it in step
 * with the timer ticks it runs, not the audio callback (there is no audio device then) */
static void video_write(int reg, int val)
{
	chip_write((uint8_t)reg, (uint8_t)val, 1);
}

void strax_video_begin(int rate)
{
	strax_write_hook = video_write;
	chip_reset(rate);
}

void strax_video_render(int16_t *out, int frames)
{
	int i;
	for (i = 0; i < frames; i++) {
		int16_t s[2];
		int32_t v;
		OPL3_GenerateResampled(&chip, s);
		v = (int32_t)s[0] * volume / 40;
		out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
	}
}

void strax_set_volume(int v)
{
	volume = v < 0 ? 0 : v > 100 ? 100 : v;
}

uint8_t *strax_state(void)
{
	return drv;
}

/* ---- the driver ---- */

/* what init returns (cs:0014h): the library's struct tDrvInfo, packed */
#pragma pack(push, 1)
static struct {
	uint8_t unk00, ok;
	uint8_t chain[8];       /* the vector the timer routine chains to (HookVector's pOld) */
	void *cb1, *cb2;        /* the library's HookVector and LoopDelay (not used) */
} info;
#pragma pack(pop)

typedef void (*vector_fn)(void);
typedef char info_chain_holds_a_vector[sizeof(vector_fn) <= sizeof info.chain ? 1 : -1];

/* 0315, 0331: the voice's carrier and modulator (operator offsets) */
static uint8_t car_op(uint16_t v)
{
	if (B(NVOICES) < 9)
		v += 9;
	return B(CAR_OP + v);
}

static uint8_t mod_op(uint16_t v)
{
	if (B(NVOICES) < 9)
		v += 9;
	return B(MOD_OP + v);
}

/* 034D: timbre seg into voice v (only the modulator for the one-operator percussion) */
static void set_timbre(uint16_t seg, uint16_t v)
{
	static const uint8_t regs[5] = {0x20, 0x40, 0x60, 0x80, 0xE0};
	uint8_t car = car_op(v), mod = mod_op(v);
	uint16_t bx = W(BANK_OFS);
	int i;
	for (i = 0; i < 5; i++)
		opl(mod + regs[i], tb(seg, (uint16_t)(bx + i)));
	if (B(NVOICES) == 9 || tb(seg, (uint16_t)(W(BANK_OFS) + 0x0B)) < 7) {
		bx = (uint16_t)(W(BANK_OFS) + 5);
		for (i = 0; i < 5; i++)
			opl(car + regs[i], tb(seg, (uint16_t)(bx + i)));
		opl(0xC0 + v, tb(seg, (uint16_t)(bx + 5)));
	}
}

/* 045E: voice v out of its list */
static void list_remove(uint16_t v)
{
	int si;
	for (si = 0; si < 13; si++) {
		if (B(LIST + si) == v) {
			SB(LIST + si, B(LIST + v));
			SB(LIST + v, v);
		}
	}
}

/* 048E: voice a into a list before b (11, 12: at the end of the free, in use list) */
static void list_insert(uint16_t a, uint16_t b)
{
	int si;
	for (si = 0; si < 13; si++) {
		if (B(LIST + si) == b) {
			SB(LIST + si, a);
			SB(LIST + a, b);
			break;
		}
	}
}

/* 04BF: the voice for a note of channel chan with timbre seg: a percussion timbre's own in
 * rhythm mode; a note on takes the oldest free voice, else (if the channel's timbre is seg) the
 * oldest in use; a note off finds the voice playing it. Gives it the timbre; -1: none */
static int16_t alloc_voice(uint16_t chan, uint16_t note, uint16_t vel, uint16_t seg)
{
	int16_t si = -1;
	if (B(NVOICES) < 9) {
		uint8_t p = tb(seg, (uint16_t)(W(BANK_OFS) + 0x0B));
		if (p) {
			si = p;
			SB(RHYTHM, B(RHYTHM) & ~B(RBITS + si));
			opl(0xBD, B(RHYTHM));
			goto timbre;
		}
	}
	if (vel != 0) {
		if (B(LIST + 11) != 11) {
			si = B(LIST + 11);
			SB(LIST + 11, B(LIST + si));
			list_insert((uint16_t)si, 12);
		} else if (W(C_SEG + chan * 2) == seg) {
			si = B(LIST + 12);
			SB(LIST + 12, B(LIST + si));
			list_insert((uint16_t)si, 12);
			opl(0xA0 + si, 0);
			opl(0xB0 + si, 0);
		}
		if (si >= 0) {
			SB(V_STATE + si, 2);
			SB(V_NOTE + si, note);
		}
	} else {
		for (si = 0; si < B(NVOICES); si++) {
			if (B(V_STATE + si) > 1 && B(V_NOTE + si) == note && B(V_CHAN + si) == chan
			    && W(V_SEG + si * 2) == seg) {
				SB(V_STATE + si, 0);
				list_remove((uint16_t)si);
				list_insert((uint16_t)si, 11);
				break;
			}
		}
		if (B(NVOICES) <= si)
			si = -1;
	}
timbre:
	if (si >= 0 && (B(V_CHAN + si) != chan || W(V_SEG + si * 2) != seg)) {
		set_timbre(seg, (uint16_t)si);
		SB(V_CHAN + si, chan);
		SW(V_SEG + si * 2, seg);
	}
	return si;
}

/* 060D: an 8.8 pitch (semitones; 60 middle C) to the A0h/B0h value (without key on) */
static uint16_t calc_freq(uint16_t pitch)
{
	int16_t n = (int16_t)((int16_t)pitch >> 8);
	int16_t oct = (int16_t)((n + 6) / 12 - 2);
	uint16_t f;
	if (oct > 7)
		oct = 7;
	if (oct < 0)
		oct = 0;
	f = W(FNUM + ((n + 6) % 12) * 2);
	if (pitch & 0xff) {
		int16_t d = (int16_t)(W(FNUM + 2 + ((int16_t)(n - 18) % 12) * 2) - f);
		d = (int16_t)(d * (int16_t)(pitch & 0xff));
		f = (uint16_t)(f + (d >> 8));
	}
	return (uint16_t)(f + (oct << 10));
}

/* 0D2A */
static uint16_t absdiff(int16_t a, int16_t b)
{
	return (uint16_t)(a > b ? a - b : b - a);
}

/* the pitch of voice si on channel di */
static uint16_t voice_pitch(int si, uint16_t di, uint16_t detune)
{
	return (uint16_t)(W(V_PITCH + si * 2) + W(C_BEND + di * 2) + W(V_PENV + si * 2)
	                  + W(V_VIB + si * 2) + detune);
}

static void trace_call(const char *name, int a, int b, int c)
{
	fprintf(trace, "C %s %d %d %d\n", name, a, b, c);
}

/* 027E */
void *STRAX_init(void)
{
	if (trace)
		trace_call("init", 0, 0, 0);
	return &info;
}

/* 0284 */
void STRAX_loadBank(void *p)
{
	int i;
	if (trace)
		trace_call("bank", 0, 0, 0);
	bank = (const uint8_t *)p;
	bank_len = bank ? 1 + (uint32_t)bank[0] * 48 : 0;
	SB(NVOICES, 9);
	opl(0x01, 0x20);
	opl(0xBD, 0);
	opl(0x08, 0);
	SB(BANK_N, bank[0]);
	SW(BANK_SEGV, BANK_SEG);
	SW(BANK_OFS, 1);
	/* (ax: the count just read) */
	for (i = 0; i < 32; i++)
		SW(C_SEG + i * 2, bank[0]);
}

/* 02D3 */
void STRAX_setPort(int port)
{
	SW(PORT, port);
}

/* 02E1 */
void STRAX_shutdown(void)
{
	int si;
	if (trace)
		trace_call("shutdown", 0, 0, 0);
	SB(NVOICES, 0);
	opl(0xBD, 0);
	for (si = 0; si < 9; si++) {
		opl(0xA0 + si, 0);
		opl(0xB0 + si, 0);
	}
}

/* 068E: the timbre of program prog (else the first) */
static uint16_t find_timbre(uint8_t prog)
{
	uint16_t dx = W(BANK_SEGV), si = (uint16_t)(W(BANK_OFS) + 0x2F), cx = B(BANK_N);
	do {
		if (tb(dx, si) == prog)
			return dx;
		dx = (uint16_t)(dx + 3);
	} while (--cx);
	return W(BANK_SEGV);
}

static void note(uint16_t ch, uint16_t key, uint16_t vel);

/* 0AC6 */
static void controller(uint16_t ch, uint16_t ctl, uint16_t val);

/* 09DD */
static void pitch_bend(uint16_t ch, uint16_t lsb, uint16_t msb)
{
	uint16_t di = (uint16_t)(ch - 1), seg = W(C_SEG + di * 2);
	int32_t p;
	int si;
	p = (int32_t)(int16_t)(uint16_t)((msb << 7) + lsb + 0xE000)
	    * (int16_t)tb(seg, (uint16_t)(W(BANK_OFS) + 0x0E));
	SW(C_BEND + di * 2, (uint16_t)(p >> 8));
	for (si = 0; si < B(NVOICES); si++) {
		uint16_t t, f;
		if (B(V_STATE + si) <= 1 || B(V_CHAN + si) != di)
			continue;
		t = W(V_SEG + si * 2) != 0xFFFF ? tw(W(V_SEG + si * 2), (uint16_t)(W(BANK_OFS) + 0x24)) : 0;
		f = (uint16_t)(calc_freq(voice_pitch(si, di, t)) + 0x2000);
		opl(0xA0 + si, f);
		opl(0xB0 + si, f >> 8);
	}
}

/* 06B5: the note on each timbre of the channel's (layered: byte 26h) */
static void note(uint16_t ch, uint16_t key, uint16_t vel)
{
	uint16_t chan = (uint16_t)(ch - 1), seg = W(C_SEG + chan * 2);
	while (seg != 0xFFFF) {
		uint16_t off = W(BANK_OFS);
		int16_t si = alloc_voice(chan, key, vel, seg);
		int16_t opch = si > 8 ? 17 - si : si;   /* rhythm mode: cymbal 9 and hi-hat 10 */
		if (si >= 0) {
			uint16_t detune = tw(seg, (uint16_t)(off + 0x24)), ax, freq;
			int8_t cl;
			if (vel != 0) {
				SW(V_VIB + si * 2, 0);
				SB(V_PHASE + si, 0);
				SW(V_PENV + si * 2, tw(seg, (uint16_t)(off + 0x12)));
			}
			ax = (uint16_t)(((key - 0x3C) & 0xff) << 8);
			cl = (int8_t)tb(seg, (uint16_t)(off + 0x27));
			if (cl < 0) {
				ax = (uint16_t)-ax;
				cl = (int8_t)~cl;
			}
			ax = (uint16_t)sar16((int16_t)ax, (uint8_t)cl);
			ax = (uint16_t)((ax & 0xff) | ((((ax >> 8) + 0x3C) & 0xff) << 8));
			SW(V_PITCH + si * 2, ax);
			freq = calc_freq(voice_pitch(si, chan, detune));
			if (vel == 0) {
				if (B(NVOICES) < si && si > 6) {
					SB(RHYTHM, B(RHYTHM) & ~B(RBITS + si));
				} else {
					opl(0xA0 + opch, freq);
					opl(0xB0 + opch, freq >> 8);
				}
			} else {
				uint8_t lv = tb(seg, (uint16_t)(off + 6));
				int16_t di;
				if (tb(seg, (uint16_t)(off + 0x0C)) != 0 || (int16_t)W(C_VOL + chan * 2) < 0x100) {
					di = (int16_t)(sar16((int16_t)(0x3F - vel), (uint8_t)(7 - tb(seg, (uint16_t)(off + 0x0C))))
					               + (lv & 0x3F));
					di = (int16_t)(0x3F - ((int16_t)((int16_t)W(C_VOL + chan * 2) * (int16_t)(0x3F - di)) >> 8));
					if (di > 0x3F)
						di = 0x3F;
					if (di < 0)
						di = 0;
					opl((uint8_t)(car_op((uint16_t)si) + 0x40), (uint8_t)((lv & 0xC0) + di));
				}
				lv = tb(seg, (uint16_t)(off + 1));
				if (tb(seg, (uint16_t)(off + 0x0D)) != 0) {
					di = (int16_t)(sar16((int16_t)(0x3F - vel), (uint8_t)(7 - tb(seg, (uint16_t)(off + 0x0D))))
					               + (lv & 0x3F));
					if (di > 0x3F)
						di = 0x3F;
					if (di < 0)
						di = 0;
					opl((uint8_t)(mod_op((uint16_t)si) + 0x40), (uint8_t)((lv & 0xC0) + di));
				}
				if (tb(seg, (uint16_t)(off + 0x0B)) == 0 || si == 6) {
					if (tb(seg, (uint16_t)(off + 0x0B)) == 0)
						freq = (uint16_t)(freq + 0x2000);
					opl(0xA0 + opch, freq);
					opl(0xB0 + opch, freq >> 8);
				}
				if (tb(seg, (uint16_t)(off + 0x0B)) != 0)
					SB(RHYTHM, B(RHYTHM) | B(RBITS + si));
			}
			if (tb(seg, (uint16_t)(off + 0x0B)) != 0)
				opl(0xBD, B(RHYTHM));
		}
		seg = tb(seg, (uint16_t)(off + 0x26)) ? (uint16_t)(seg + 3) : 0xFFFF;
	}
}

static void controller(uint16_t ch, uint16_t ctl, uint16_t val)
{
	uint16_t di = ch;
	int si;
	if (di == 10) {
		for (di = 11; di <= 26; di++)
			controller(di, ctl, val);
		di = 10;
	}
	di--;
	switch (ctl) {
	case 1: {       /* modulation: the vibrato's depth */
		uint16_t seg = W(C_SEG + di * 2), off = W(BANK_OFS);
		int16_t ax = (int16_t)((int16_t)(tb(seg, (uint16_t)(off + 0x0F)) * (int16_t)val) >> 7);
		SW(C_VDEPTH + di * 2, ax + tb(seg, (uint16_t)(off + 0x11)));
		break;
	}
	case 7:         /* volume */
		SW(C_VOL + di * 2, val + 0x80);
		break;
	case 0x79:      /* reset the controllers */
		controller(ch, 1, 0);
		controller(ch, 7, 0x7F);
		pitch_bend(ch, 0, 0x40);
		break;
	case 0x7B: {    /* all notes off; out of rhythm mode when no percussion voice sounds */
		int busy = 0;
		for (si = 0; si < 11; si++) {
			if (B(V_STATE + si) <= 1)
				continue;
			if (B(V_CHAN + si) == di)
				note((uint16_t)(di + 1), B(V_NOTE + si), 0);
			else if (B(NVOICES) <= si)
				busy = 1;
		}
		if (!busy && B(NVOICES) < 9) {
			opl(0xBD, 0);
			SB(NVOICES, 9);
			SB(LIST + 6, 7);
			SB(LIST + 7, 8);
			SB(LIST + 8, B(LIST + 11));
			SB(LIST + 11, 6);
		}
		break;
	}
	}
}

/* 0C16: a program: the channel's voices stop; a percussion timbre puts the chip in rhythm mode */
static void program(uint16_t ch, uint16_t prog)
{
	uint16_t seg = find_timbre((uint8_t)prog), c = (uint16_t)(ch - 1), off;
	int si, di;
	for (si = 0; si < 11; si++) {
		if (B(V_CHAN + si) == c) {
			note((uint16_t)(c + 1), B(V_NOTE + si), 0);
			SB(V_CHAN + si, 0xFF);
			SW(V_SEG + si * 2, 0xFFFF);
		}
	}
	off = W(BANK_OFS);
	SW(C_SEG + c * 2, seg);
	SB(C_VRATE + c, tb(seg, (uint16_t)(off + 0x10)));
	SW(C_VDEPTH + c * 2, tb(seg, (uint16_t)(off + 0x11)));
	if (tb(seg, (uint16_t)(off + 0x0B)) != 0 && B(NVOICES) == 9) {
		opl(0xA6, 0x00);
		opl(0xB6, 0x00);
		opl(0xA7, 0x00);
		opl(0xB7, 0x0A);
		opl(0xA8, 0x54);
		opl(0xB8, 0x09);
		SB(NVOICES, 6);
		for (si = 6; si < 9; si++) {
			for (di = 0; di < 13; di++) {
				if (B(LIST + di) == si) {
					SB(LIST + di, B(LIST + si));
					break;
				}
			}
			SB(LIST + si, 0xFF);
		}
		SB(RHYTHM, 0x20);
		opl(0xBD, 0x20);
	}
}

/* 0D49: the timer interrupt: each melodic voice's pitch envelope and vibrato */
static void timer(void)
{
	int si;
	for (si = 0; si < B(NVOICES); si++) {
		int changed = 0;
		uint16_t di = B(V_CHAN + si), stage = B(STAGE + B(V_STATE + si)), seg, off, detune;
		off = W(BANK_OFS);
		if (W(V_SEG + si * 2) != 0xFFFF) {
			seg = W(V_SEG + si * 2);
			detune = tw(seg, (uint16_t)(off + 0x24));
		} else {
			seg = W(BANK_SEGV);
			detune = 0;
		}
		if (stage) {
			uint16_t rate = tw(seg, (uint16_t)(off + stage * 2 - 0x10));
			uint16_t target = tw(seg, (uint16_t)(off + (stage + 1) * 2 - 0x10));
			uint16_t penv = W(V_PENV + si * 2);
			if (absdiff((int16_t)target, (int16_t)penv) < rate) {
				SW(V_PENV + si * 2, target);
				SB(V_STATE + si, B(V_STATE + si) + 1);
			} else if ((int16_t)penv < (int16_t)target) {
				SW(V_PENV + si * 2, penv + rate);
			} else {
				SW(V_PENV + si * 2, penv - rate);
			}
			changed = 1;
		}
		if (di < 0x20 && B(C_VRATE + di) != 0) {
			int8_t p;
			SB(V_PHASE + si, B(V_PHASE + si) + B(C_VRATE + di));
			p = (int8_t)B(V_PHASE + si);
			if (p > 0x3F || p < -0x40)
				p = (int8_t)(uint8_t)(0x80 - (uint8_t)p);
			SW(V_VIB + si * 2, (int16_t)((int16_t)W(C_VDEPTH + di * 2) * p) >> 4);
			changed = 1;
		}
		if (changed || detune) {
			uint16_t f = calc_freq(voice_pitch(si, di, detune));
			if (B(V_STATE + si) > 1)
				f = (uint16_t)(f + 0x2000);
			opl(0xA0 + si, f);
			opl(0xB0 + si, f >> 8);
		}
	}
}

/* ---- the entries as the library calls them ---- */

void STRAX_note(int ch, int key, int vel)
{
	if (trace)
		trace_call("note", ch, key, vel);
	note((uint16_t)ch, (uint16_t)key, (uint16_t)vel);
}

void STRAX_controller(int ch, int ctl, int val)
{
	if (trace)
		trace_call("ctl", ch, ctl, val);
	controller((uint16_t)ch, (uint16_t)ctl, (uint16_t)val);
}

void STRAX_pitchBend(int ch, int lsb, int msb)
{
	if (trace)
		trace_call("bend", ch, lsb, msb);
	pitch_bend((uint16_t)ch, (uint16_t)lsb, (uint16_t)msb);
}

void STRAX_program(int ch, int prog)
{
	if (trace)
		trace_call("prog", ch, prog, 0);
	program((uint16_t)ch, (uint16_t)prog);
}

void STRAX_timer(void)
{
	vector_fn chain;
	gen_tick++;
	if (trace)
		trace_call("timer", 0, 0, 0);
	timer();
	memcpy(&chain, info.chain, sizeof chain);
	if (chain)
		chain();
}

/* the header words of STRAX.DRV's AdLib entry: the one this file rewrites */
static const uint16_t adlib_header[11] = {
	0x0000, 0x027E, 0x0284, 0x02E1, 0x0D49, 0x06B5, 0x0AC6, 0x09DD, 0x0C16, 0x02D3, 0x0100
};

int STRAX_attach(int card, const void *image)
{
	const uint8_t *p = (const uint8_t *)image;
	int i;
	if (card != 1 || !p)
		return 0;
	for (i = 0; i < 11; i++)
		if ((p[i * 2] | p[i * 2 + 1] << 8) != adlib_header[i])
			return 0;
	memset(drv, 0, sizeof drv);
	memcpy(drv, p, IMAGE_SIZE);
	memset(&info, 0, sizeof info);
	info.unk00 = drv[0x14];
	info.ok = drv[0x15];
	if (!attached) {
		const char *t = getenv("SE_STRAX_TRACE");
		attached = 1;
		if (t && *t)
			trace = fopen(t, "w");
		chip_reset(44100);
		if (!strax_write_hook)
			plat_set_music(render);
	}
	return 1;
}
