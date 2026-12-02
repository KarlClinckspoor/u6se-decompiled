/* KEYB.ASM (SRC_S/LIB, segment 0CB5): the keyboard interrupt (int 9): which keys are down
 * (keyDown, by scan code), a callback for each key. GAME.EXE does not link it (its KBD.ASM reads
 * the BIOS: runtime/wou/kbd.c); SAVAGE.EXE links it for events.asm, which nothing calls, so in
 * SAVAGE.EXE it never runs either.
 *
 * The variables of the code segment are keybCode's fields; keyDown (0CB5:011C) is public.
 * The interrupt handler is KEYB_interrupt(scan), the byte the keyboard controller gave (port
 * 60h): the port's keyboard pump calls it for each make and break code (E0h before an
 * extended key's) once KeyboardInstall has run (keybCode.installed). The acknowledgement of
 * the XT's port 61h and the EOI (port 20h) have no meaning on the host and are left out.
 * The BIOS keyboard (int 16h) is sosi_bioskey; the vectors int 21h AH=35h/25h, sosi_getvect and
 * sosi_setvect.
 */
#include "sosi.h"

#include <string.h>

struct tKeybCode keybCode;
unsigned char keyDown[128];

void KEYB_vector(void);
void KEYB_nullCallback(int key);

/* flushBios (0CB5:019C): empty the BIOS keyboard buffer */
static void flushBios(void)
{
	while (sosi_bioskey(1))
		sosi_bioskey(0);
}

/* nullCallback (0CB5:02BF) */
void KEYB_nullCallback(int key)
{
	(void)key;
}

/* KeyboardInstall (0CB5:01AB): int 9 taken over; on a Tandy 1000 (the BIOS model byte FFh at
 * FFFF:000E, 21h at FC00:0000, and int 15h AH=C0h failing) the scan codes are translated by
 * xlat, else xlat becomes the identity */
void KeyboardInstall(void)
{
	union REGS r;
	uint16 i;

	keybCode.tandy = 1;
	keybCode.kbMode = 0;
	keybCode.oldInt9 = sosi_getvect(9);
	keybCode.callback = KEYB_nullCallback;
	sosi_setvect(9, KEYB_vector);
	if (*dos_seg_ptr(0xFFFF, 0x0E) == 0xFF && *dos_seg_ptr(0xFC00, 0) == 0x21) {
		r.x.ax = 0xC000;
		int86(0x15, &r, &r);
		if (r.x.cflag)
			goto done;
	}
	keybCode.tandy = 0;
	for (i = 0; i < 0x100; i++)
		keybCode.xlat[i] = (uint8_t)i;
done:
	keybCode.installed = 1;
}

/* KeyboardClear (0CB5:0232): no key down, but Alt and Ctrl as they are */
void KeyboardClear(void)
{
	uint8_t alt = keyDown[0x38], ctrl = keyDown[0x1D];

	memset(keyDown, 0, sizeof keyDown);
	keyDown[0x1D] = ctrl;
	keyDown[0x38] = alt;
}

/* KeyboardClearAll (0CB5:0264) */
void KeyboardClearAll(void)
{
	keyDown[0x38] = 0;
	keyDown[0x1D] = 0;
	KeyboardClear();
}

/* KeyboardRemove (0CB5:0281): int 9 given back, the BIOS buffer emptied */
void KeyboardRemove(void)
{
	sosi_setvect(9, keybCode.oldInt9);
	flushBios();
	keybCode.installed = 0;
}

/* KeyboardSetCallback (0CB5:02A7, cdecl) */
void KeyboardSetCallback(void (*f)(int key))
{
	keybCode.callback = f;
}

/* keybInt (0CB5:02C0) on the scan code: kbMode 1 passes every key on to the BIOS; else the key
 * is counted, E0h only remembered; for another: pressed or released (bit 7), the Shift an
 * extended key adds ignored, keyHit set by a key pressed, keyDown[scan & 7Fh] set (Alt, 38h:
 * left or right, keyDown[38h] either); the callback gets the key translated by xlat (Alt:
 * 38h) in AX and keyCode; lastScan remembers it (AL after the callback). kbMode 2 then passes
 * it on to the BIOS. Passing on empties the BIOS buffer first unless keepBios is 1. */
void KEYB_interrupt(uint8_t scan)
{
	uint16 ax, bx;
	uint8_t cl, al;

	if (keybCode.kbMode == 1)
		goto toBios;
	keybCode.nInts++;
	al = scan;
	if (al == 0xE0)
		goto last;
	ax = keybCode.xlat[scan];
	cl = (uint8_t)(((scan >> 7) & 1) ^ 1);
	bx = (uint16)(scan & 0x7F);
	if (bx == 0x2A && keybCode.lastScan == 0xE0) {
		al = (uint8_t)ax;
		goto last;
	}
	keybCode.keyHit |= cl;
	if (bx == 0x38) {
		if (keybCode.lastScan == 0xE0)
			keybCode.rightAlt = cl;
		else
			keybCode.leftAlt = cl;
		keyDown[0x38] = (uint8_t)(keybCode.leftAlt | keybCode.rightAlt);
		ax = 0x38;
	} else {
		keyDown[bx] = cl;
	}
	keybCode.keyCode = ax;
	keybCode.callback((int)ax);
	al = (uint8_t)ax;     /* the callbacks keep AX */
last:
	keybCode.lastScan = al;
	if (keybCode.kbMode != 2)
		return;
toBios:
	if (keybCode.keepBios != 1)
		flushBios();
	if (keybCode.oldInt9)
		keybCode.oldInt9();
}

/* the int 9 vector KeyboardInstall sets: the port has no keyboard controller to read; its pump
 * calls KEYB_interrupt with the scan code instead */
void KEYB_vector(void)
{
}
