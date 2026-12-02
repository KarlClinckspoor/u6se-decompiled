/* SAVAGE.EXE's own assembly library in C: the OSI library's assembly modules that GAME.EXE
 * does not link (SRC_S/OSILIB, the .ASM files), the event module (SRC_S/events.asm) and four modules of
 * SRC_S/LIB (KEYB, CALIBDRV, OSIWRITE, RANDOM). docs/port/SAVAGE_OSILIB.md describes them.
 *
 * The files are compiled like SAVAGE.EXE's own C (-std=gnu89 -fsigned-char -fwrapv, the
 * runtime's compat.h force-included, then the port's renaming header for SAVAGE's names), so
 * the names below are the original ones. Near pointers are host pointers, far pointers host
 * pointers too (into the DOS arena for far memory, the screen, shapes and fonts); structures
 * are the host's layouts of SAVAGE.EXE's C (compat.h packs them):
 *   struct tSurface as SRC_S/LIB/surface.c declares it (seg, lines, left, top, right,
 *     bottom, pixels), struct tText as SRC_S/OSILIB/TXTPRINT.C, struct tMouse as OSI.INC
 *     (no C of SAVAGE.EXE declares it).
 * Registers are uint16 locals; signed compares where the assembly uses JL/JG, unsigned for
 * JB/JA; offsets into a far object wrap in its segment (s_far below).
 */
#ifndef SOSI_H
#define SOSI_H

#include <stdint.h>
#include "seport.h"       /* int16, uint16, int32, uint32 */
#include <dos.h>          /* the runtime's: union REGS, int86, int86x, intdos */

#pragma pack(push, 1)

/* a drawing surface (SRC_S/LIB/surface.c; OSI.INC's tSurface: segment, scanlines, window) */
struct tSurface {
	uint16 seg;           /* +00 segment of the pixels */
	uint16 *lines;        /* +02 offset of each line (indexed by y) */
	int16 left;           /* +04 clipping window (inclusive) */
	int16 top;            /* +06 */
	int16 right;          /* +08 */
	int16 bottom;         /* +0A */
	char *pixels;         /* +0C the memory allocated for it (char huge *) */
};

/* a text window (SRC_S/OSILIB/TXTPRINT.C) */
struct tText {
	struct tSurface *surface;  /* +00 */
	int16 curX, curY;          /* +02 the cursor */
	unsigned char *font;       /* +06 far: height (word), ..., width of character c at 4 + c */
	char fgColor;              /* +0A */
	char bgColor;              /* +0B */
	char *buffer;              /* +0C string buffer of the formatted output */
	char *bufPtr;              /* +0E where its next character goes */
	char justify;              /* +10 0 left, 1 right, 2 centred, 3 full */
};

/* the mouse (OSI.INC's tMouse, this version) */
struct tMouse {
	int16 posX;                /* +00 */
	int16 posY;                /* +02 */
	char buttonL;              /* +04 left button down (bit 0) */
	char buttonR;              /* +05 right button down (bit 1) */
	char buttonM;              /* +06 (MOUSE_serve: the bit that changed) */
	int16 status;              /* +07 what the driver's reset returned */
	void *shapes;              /* +09 far: the pointer shapes */
	int16 shapeIndex;          /* +0D the shape shown */
	void *saveBuf;             /* +0F far: the background under it */
	struct tSurface *mSurface; /* +13 the surface it is drawn on */
	void (*onMove)(void);      /* +15 far: called when it moves or a button changes */
	char installed;            /* +19 the number of buttons (0: no mouse) */
};

#pragma pack(pop)

/* ---- TM.DRV's entry points (pointer variables LIB/tmdrv.c fills in) ----
 * DOS: far pointers into the driver; the port's TM.DRV in C puts its functions there. They
 * are called through these variables, as the assembly calls them. Those the library calls
 * with arguments on the stack take them in that order (cdecl, as the C of SAVAGE.EXE calls
 * them); the three register-called ones take, in this order (port/savage/tm.h's TM_02, 04, 06):
 *   drvPutChar (+02): (int c /AX/, struct tText *t /BX/, int height /CX/, int width /DX/,
 *                     int twiceY /SI/)            draw character c at the cursor
 *   D_2020 (+04):     (uint16 seg /ES/, uint16 *lines /SI/, int fromY /BX/, int toY /DI/,
 *                     int left /DX/, int right /CX/)   copy a line of pixels
 *   D_2024 (+06):     (uint16 seg /ES/, uint16 *lines /SI/, int y /BX/, int left /DX/,
 *                     int right /CX/, int color /AL/)  fill a line of pixels
 * (each an int: the 16-bit register's value; the driver is assumed to keep the caller's
 * registers, as the assembly assumes) */
typedef void (*tDrvFunc)();
extern tDrvFunc drvPutChar, D_2020, D_2024;   /* OSIDATA (text.c) */
extern tDrvFunc D_2B3A;   /* +12 restore the background (surface, saveBuf, x, y, shapes, index) */
extern tDrvFunc D_3530;   /* +10 save the background (surface, saveBuf, x, y, shapes, index) */
extern tDrvFunc D_2BC6;   /* +0E draw a shape (surface, x, y, shapes, index) */
extern tDrvFunc D_2B34;   /* +1C read a pixel: int (surface, x, y) */
extern tDrvFunc D_2B8C;   /* +1A put a pixel: (surface, x, y, color) */
extern uint16 *D_201A;    /* OSIDATA: TM.DRV's header; while its word 0 is not 0 the pointer is left alone */
extern uint16 *D_34F2;    /* SUPERTM.DRV's header (the same) */
extern struct tSurface D_2B1A;   /* the screen (main.c) */

/* ---- OSIDATA.ASM (text.c) ---- */
extern uint16 D_2014;
extern void *D_2016;
extern struct tText *pText;
extern uint16 D_202C, D_202E;
extern int16 D_2030;
extern uint16 D_2032;
/* DGROUP:0000-0003, the four zero bytes at the start of C0M's data: where the far pointers
 * of the library's data point before they are set (FarNull: DGROUP:0000) */
extern unsigned char sosi_dgroup0[4];

/* ---- shapes (shape.c) ---- */
int SHP_count(char *shapes);
int SHP_rect(int16 *rect, int x, int y, char *shapes, int index);
int32 SHP_size(char *shapes, int index);
int32 SHP_maxSize(char *shapes);
int SHP_height(char *shapes);       /* OSILIB/SHPHIGH.C */
void *EMS_map(void *p);             /* LIB/EMSMAP.ASM (runtime/wou/ems.c) */

/* ---- text (text.c) ---- */
void TXT_puts(char *s);
void TXT_gotoxy(int x, int y);
int TXT_charWidth(int c);
void TXT_bufc(int c);
void TXT_bufcAL(int c);
void TXT_putc(int c);
void TXT_putcAL(int c);
void TXT_cr(void);
void TXT_newLine(void);
void TXT_scrollUp(int n);
void TXT_scrollUp1(void);
void TXT_clearLine(int x, int y);
void TXT_copyLine(int from, int to);

/* ---- video (video.c) ---- */
void VID_initPort(void);
void VID_waitRetrace(void);
void VID_inRetrace(void);
void PAL_setAll(unsigned char *pal);

/* ---- events.asm (events.c) and MOUSEVT.ASM ---- */
extern uint8_t D_2052[8];
extern int16 D_205A, D_205C;
extern uint8_t D_205E, D_205F, D_2060;
extern int16 D_2061;
extern uint8_t D_2063;
extern int16 D_2064;
extern uint32 D_2066, D_206A, D_206E;
extern uint16 D_2072, D_2074;
extern uint32 D_2076;
extern uint16 D_207A, D_207C, D_207E;
extern uint32 D_2080, D_2084;
extern int16 D_2088, D_208A;
extern uint16 D_208C, D_208E, D_2090, D_2092, D_2094;
extern char *D_2096, *D_2098, *D_209A, *D_209C;
extern unsigned char C_07D9_0021;   /* nonzero when Escape was pressed (title.c sets it too) */
/* the event module's variables in its code segment (07D9:0002-0029, 0293, 0588) */
struct tEvtCode {
	int (*altX)(void);            /* cv_0002 called by EvtCheckAltX after Alt-X */
	void (*oldTimer)(void);       /* cv_0006 called first by the timer handler */
	void (*chain)(void);          /* cv_000A the timer vector before (HookVector's pOld) */
	void (*cv_000E)(void);        /* cv_000E (not used) */
	void (*tick)(void);           /* cv_0012 called at every tick */
	void (*periodic)(void);       /* cv_0016 called every periodN + 1 ticks */
	uint16 cv_001A;               /* cv_001A DGROUP */
	uint16 ticksLeft;             /* cv_001C ticks to the next update */
	uint16 ticksEach;             /* cv_001E ticks between two updates */
	uint8_t altXPressed;          /* cv_0020 */
	uint8_t inHandler;            /* cv_0022 */
	uint8_t noQueue;              /* cv_0023 1: do not queue events */
	uint16 periodLeft;            /* cv_0024 */
	uint16 periodN;               /* cv_0026 */
	uint16 installed;             /* cv_0028 */
	uint8_t inQueue;              /* cv_0293 */
};
extern struct tEvtCode evtCode;
void EvtNoCallback(void);
int EvtInstall(int nEvents, int (*init)(void), int n);
void EvtUninstall(void);
void EvtSetRate(int r);
void EvtMouseInit(void *shapes, int n);
void EvtMouseFree(void);
void EvtQueue(uint16 type, uint16 cx, uint16 dx);
void EvtDebugMark(void);
int EvtPollMouse(void);
void EvtTimerHandler(void);
void EvtIret(void);
void EvtCheckKeys(void);
void EvtDebugStub(void);
void EvtFillScreen(uint16 ax);
void EvtKeyCallback(int al);
void EvtFlush(void);
void EvtQueueHeldKeys(void);
int EvtFind(int type, char **found);
void EvtPeek(char *e, int type);
void EvtTake(char *e, int type);
void EvtDiscard(int type);
int EvtPending(int type);
void EvtCheckAltX(void);
void EvtUpdate(char *e, int what);
void EvtSetMousePos(int x, int y);
void EvtSetTickCallback(void (*f)(void));
void EvtSetAltXCallback(int (*f)(void));
void EvtSetPeriodicCallback(void (*f)(void));
void EvtGetMousePos(int16 *xy);
void EVT_get(char *e);

/* ---- the mouse (mouse.c; MOUSDATA.ASM) ---- */
extern void *D_209E;
extern struct tMouse *D_20A2;
extern struct tMouse D_20A4;
extern int16 D_20BE, D_20C0, D_20C2, D_20C4;
extern uint8_t D_20C6;
extern uint8_t MOUSE_showBusy, MOUSE_hideBusy;   /* 0880:0004, 0884:0002 */
int MOUSE_init(struct tMouse *m, int serve);
int MOUSE_serve(void);
void MOUSE_show(void);
void MOUSE_hide(void);
void MOUSE_restoreBG(void);
void MOUSE_saveBG(void);
void MOUSE_clamp(void);
void MOUSE_draw(void);

/* ---- KEYB.ASM (keyb.c) ---- */
struct tKeybCode {
	uint16 keyCode;               /* 0CB5:0006 */
	uint16 keepBios;              /* 0008 */
	uint8_t installed;            /* 000A */
	uint8_t kbMode;               /* 000B 1: keys only passed on; 2: seen, then passed on */
	uint8_t lastScan;             /* 000C */
	void (*oldInt9)(void);        /* 000D */
	void (*callback)(int key);    /* 0011 */
	uint16 tandy;                 /* 0015 */
	uint8_t rightAlt;             /* 0017 */
	uint8_t leftAlt;              /* 0018 */
	uint8_t keyHit;               /* 0019 */
	uint16 nInts;                 /* 001A */
	uint8_t xlat[256];            /* 001C */
};
extern struct tKeybCode keybCode;
extern unsigned char keyDown[128];   /* 0CB5:011C */
void KeyboardInstall(void);
void KeyboardClear(void);
void KeyboardClearAll(void);
void KeyboardRemove(void);
void KeyboardSetCallback(void (*f)(int key));
void KEYB_interrupt(uint8_t scan);

/* ---- CALIBDRV.ASM (calibdrv.c) ---- */
extern uint8_t drvCalCounting, drvCalNSamples, drvCalDone;
extern uint32 drvCalSamples[11];
extern uint16 drvCalCount, drvCalCountHi, drvCallsPerTick;
extern void (*drvCalOldInt8)(void);
extern void (*drvCalHandler)(void);
void DrvCountLoop(uint32 n);
void DrvCalibTimerInt(void);
int DrvCalibrate(void);

/* ---- RANDOM.ASM (random.c) ---- */
extern uint32 randomSeed;
int Random(int a, int b);
void SeedRandom(int seed);

/* ---- OSIWRITE.ASM (doswrite.c) ---- */
int32 DOS_write(int handle, int32 pos, int32 size, void *buf);

/* ---- what the library calls outside it ---- */
extern int16 vidMode;
extern uint16 timerRate, timerDivisor;               /* PIT.ASM (runtime/wou/pit.c) */
extern int16 osiError;                               /* OSIOPEN.ASM (runtime/wou/dosfile.c) */
void SetTimerRate(int hz);
void UnhookAll(void);
void TimerDelay(uint32 n);
void (*HookVector(int intNo, void (*handler)(void), void *hook, void (**pOld)(void)))(void);
void *MEM_alloc(int32 size, int flags);
void MEM_free(void *p);
void DOS_defaultHandler(void);

/* ---- the machine: what the assembly reaches with IN/OUT and interrupts ----
 * The port's versions are in hw.c; port/tests/sosi_shim.c has the test's. */
/* the mouse driver (int 33h): AX in r->x.ax; it sets the registers it returns */
void sosi_int33(union REGS *r);
/* VSYNC.ASM / VRETRACE.ASM on the CRT status port (D_2032): wait for the start of the next
 * vertical retrace (SOSI_VSYNC_WAIT), or until in one (SOSI_VSYNC_IN) */
enum { SOSI_VSYNC_WAIT = 1, SOSI_VSYNC_IN = 2 };
void sosi_vsync(int kind, uint16 port);
/* the same waits as the assembly does them, polling the port with inb (tests) */
int sosi_vsync_poll(int kind, uint16 port, uint8_t (*inb)(uint16 port));
/* interrupt vectors (int 21h AH=35h, 25h) */
typedef void (*sosi_vector)(void);
sosi_vector sosi_getvect(int n);
void sosi_setvect(int n, sosi_vector f);
/* the BIOS keyboard (int 16h): cmd 1: nonzero when a key is there; cmd 0: take it */
int sosi_bioskey(int cmd);
/* the timer chip's counter 0 programmed (OUT 43h,36h; OUT 40h low; OUT 40h high) */
void sosi_pit_divisor(uint16 divisor);
/* DrvCountLoop: after each call of the driver routine (where the timer interrupt may come) */
void sosi_calib_poll(void);
/* Ctrl-Alt-Delete (JMP FFFF:0000) */
void sosi_reboot(void);

/* ---- far memory as the 8086 addresses it ---- */
#include "dosmem.h"

/* the byte at far pointer p plus add, the offset wrapping in p's segment (a pointer outside
 * the arena, the host's memory, is used as it is) */
static inline uint8_t *s_far(const void *p, uint16 add)
{
	long lin = dos_linear(p);

	if (lin >= 0)
		return dos_seg_ptr((uint16)(lin >> 4), (uint16)((lin & 15) + add));
	return (uint8_t *)p + add;
}

static inline uint16 s_far16(const void *p, uint16 add)
{
	return (uint16)(*s_far(p, add) | (*s_far(p, (uint16)(add + 1)) << 8));
}

static inline void s_far16w(void *p, uint16 add, uint16 v)
{
	*s_far(p, add) = (uint8_t)v;
	*s_far(p, (uint16)(add + 1)) = (uint8_t)(v >> 8);
}

/* near memory (the event queue, a struct's bytes): little-endian words */
static inline uint16 s_rd16(const char *p)
{
	return (uint16)((uint8_t)p[0] | ((uint8_t)p[1] << 8));
}

static inline void s_wr16(char *p, uint16 v)
{
	p[0] = (char)v;
	p[1] = (char)(v >> 8);
}

#endif
