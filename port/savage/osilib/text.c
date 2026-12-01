/* The text window: OSIDATA.ASM (the library's shared variables), TXTJUST.ASM (strings,
 * word-wrapped and justified), TXTGOTO, TXTCWID, TXTBUFC, TXTCHAR (characters), TXTSCRL
 * (scrolling up), TXTCLRLN (clearing a line of text), TXTCOPY (copying a line of pixels).
 *
 * TXTJUST is U.EXE's (u6-decompiled's port/u/osilib/text.c, from which this is taken), made
 * pascal. TXTCHAR is U.EXE's, newer: no variables; whether a character fits is tested on the
 * cursor alone (curX + D_2030 - 1 > right: a new line), not on its width; a character whose
 * line would end below the window's bottom is not drawn. Drawing goes through TM.DRV's entry
 * points, the pointer variables drvPutChar (a character), D_2020 (copy a line of pixels) and
 * D_2024 (fill one): see sosi.h for the order in which the registers become arguments.
 * Clearing fills font-height lines (U.EXE's cleared height + 1); scrolling has no quirk here
 * (U.EXE's near call into a far procedure is gone).
 */
#include "sosi.h"
#include "plat.h"

/* ==== OSIDATA.ASM (DS:2014-2033) ==== */

unsigned char sosi_dgroup0[4];       /* DS:0000-0003: C0M's four zero bytes */

/*2014*/ uint16 D_2014 = 0;          /* not used by SAVAGE.EXE */
/*2016*/ void *D_2016 = sosi_dgroup0;   /* far, DGROUP:0000; not used by SAVAGE.EXE */
/*201A*/ uint16 *D_201A = (uint16 *)sosi_dgroup0;   /* far: TM.DRV's header (tmdrv.c); DGROUP:0000 until loaded */
/*201E*/ struct tText *pText = 0;    /* the current text window */
/*2020*/ tDrvFunc D_2020 = 0;        /* far: driver, copy a line of pixels (DGROUP:0000 until loaded) */
/*2024*/ tDrvFunc D_2024 = 0;        /* far: driver, fill a line of pixels */
/*2028*/ tDrvFunc drvPutChar = 0;    /* far: driver, draw a character */
/*202C*/ uint16 D_202C = 0;          /* TXT_clearLine: the line of pixels being filled */
/*202E*/ uint16 D_202E = 0;          /* TXT_clearLine: lines of pixels left */
/*2030*/ int16 D_2030 = 0;           /* added to the cursor's x to test whether a character fits (never set) */
/*2032*/ uint16 D_2032 = 0;          /* the CRT status port, set by VID_initPort */

/* the font: height (word 0), width of character c at 4 + c */
static uint16 font_height(void)
{
	return s_far16(pText->font, 0);
}

static uint8_t font_width(uint16 c)
{
	return *s_far(pText->font, (uint16)(c + 4));
}

/* ==== TXTGOTO.ASM, TXTCWID.ASM, TXTBUFC.ASM ==== */

/* TXT_gotoxy (077E:000C) */
void TXT_gotoxy(int x, int y)
{
	pText->curX = (int16)x;
	pText->curY = (int16)y;
}

/* TXT_charWidth (0780:0004): the width of the character (its low byte) */
int TXT_charWidth(int c)
{
	return *s_far(pText->font, (uint16)((uint8_t)c + 4));
}

/* TXT_bufc (0782:0000) */
void TXT_bufc(int c)
{
	TXT_bufcAL(c);
}

/* TXT_bufcAL (0782:000D): the character and a 0 after it at the buffer's pointer, which moves
 * on by one */
void TXT_bufcAL(int c)
{
	char *p = pText->bufPtr++;

	p[0] = (char)c;
	p[1] = 0;
}

/* ==== TXTCOPY.ASM, TXTCLRLN.ASM, TXTSCRL.ASM ==== */

/* TXT_copyLine (07C1:0004, AX from, BX to): line of pixels from of the window to line to,
 * from its left to its right */
void TXT_copyLine(int from, int to)
{
	struct tSurface *w = pText->surface;

	D_2020((int)w->seg, w->lines, (int)(int16)from, (int)(int16)to, (int)w->left, (int)w->right);
}

/* TXT_clearLine (07BD:0008, DX x, AX y): font height lines of pixels (DEC/JNZ: a height of 0
 * is 65536) from (x, y) to the window's right, in the background color */
void TXT_clearLine(int x, int y)
{
	struct tText *t = pText;
	struct tSurface *w = t->surface;
	int16 right = w->right;
	uint8_t color = (uint8_t)t->bgColor;

	D_202C = (uint16)y;
	D_202E = font_height();
	do {
		D_2024((int)w->seg, w->lines, (int)(int16)D_202C, (int)(int16)x, (int)right, (int)color);
		D_202C++;
	} while (--D_202E);
}

/* TXT_scrollUp1 (07B8:001A): up by one line of text (each line of pixels from top + height
 * to bottom copied height lines up), the line of text at the bottom cleared */
void TXT_scrollUp1(void)
{
	struct tSurface *w = pText->surface;
	uint16 h = font_height();
	int16 ax = (int16)((uint16)w->top + h), dx = w->bottom;

	while (ax <= dx) {
		TXT_copyLine(ax, (int16)((uint16)ax - font_height()));
		ax = (int16)(ax + 1);
	}
	TXT_clearLine(w->left, (int16)((uint16)dx - h + 1));
}

/* TXT_scrollUp (07B8:0000): n times (LOOP: 0 is 65536 times) */
void TXT_scrollUp(int n)
{
	uint16 c = (uint16)n;

	do
		TXT_scrollUp1();
	while (--c);
}

/* ==== TXTCHAR.ASM ==== */

/* TXT_putc (0784:0002) */
void TXT_putc(int c)
{
	TXT_putcAL(c);
}

/* TXT_cr (0784:006C) */
void TXT_cr(void)
{
	pText->curX = pText->surface->left;
}

/* TXT_newLine (0784:0079): a carriage return, then down by the font's height, unless the next
 * line would start at or below the window's bottom: then the window scrolls up */
static int newLine(void)
{
	int16 ax;

	TXT_cr();
	ax = (int16)((uint16)pText->curY + font_height());
	if (ax < pText->surface->bottom) {
		pText->curY = ax;
		return 0;
	}
	TXT_scrollUp1();
	return 1;
}

void TXT_newLine(void)
{
	newLine();
}

/* TXT_putcAL (0784:0016): the character (AL) at the cursor, 13 a carriage return, 10 a new
 * line; while the cursor is past the window's right + 1 (curX + D_2030 - 1 > right), first a
 * new line; drawn by drvPutChar unless its bottom (curY + height) is below the window's.
 * In DOS a window whose left is past its right + 1 loops for ever (new lines); the port draws
 * after the first new line that did not help (logged). */
void TXT_putcAL(int c)
{
	uint16 ax = (uint16)(uint8_t)c, cx, dx;
	int retried = 0;
	static int logged;

	if (ax == 0x0D) {
		TXT_cr();
		return;
	}
	if (ax == 0x0A) {
		TXT_newLine();
		return;
	}
	cx = font_height();
	dx = font_width(ax);
	for (;;) {
		if (!((int16)((uint16)pText->curX + (uint16)D_2030 - 1) > pText->surface->right))
			break;
		if (retried && pText->curX == pText->surface->left) {
			if (!logged) {
				logged = 1;
				plat_log("SAVAGE: TXT_putc: a text window narrower than nothing "
					"(the DOS program hangs here)");
			}
			break;
		}
		if (newLine()) {
			/* TXT_newLine keeps AX, BX, SI, DI, ES but not CX and DX: after a scroll they
			 * hold what TXT_clearLine left there, the window's right and left, and these
			 * are the height and width from now on */
			cx = (uint16)pText->surface->right;
			dx = (uint16)pText->surface->left;
		}
		retried = 1;
	}
	if ((int16)((uint16)pText->curY + cx) > pText->surface->bottom)
		return;
	drvPutChar((int)ax, pText, (int)cx, (int)dx, (int)(uint16)((uint16)pText->curY << 1));
}

/* ==== TXTJUST.ASM (DS:2034-2048) ==== */

/*2034*/ char *D_2034;       /* pStr: the string (far) */
/*2038*/ uint16 D_2038;      /* strPos: index of the next line */
/*203A*/ uint16 D_203A;      /* lineStart: index of the line's first character */
/*203C*/ uint16 D_203C;      /* lineEnd: index after the line's last word */
/*203E*/ uint16 D_203E;      /* winLeft */
/*2040*/ uint16 D_2040;      /* winRight */
/*2042*/ uint8_t D_2042;     /* mode: the justification */
/*2043*/ uint8_t D_2043;     /* spaceRem: full justification, one more pixel to the first spaceRem spaces */
/*2044*/ uint8_t D_2044;     /* spaceAdd: and pixels added to each space */
/*2045*/ uint16 D_2045;      /* lineRoom: pixels from the cursor to the window's right */
/*2047*/ uint16 D_2047;      /* lineWidth: width in pixels of the line */
#define pStr D_2034
#define strPos D_2038
#define lineStart D_203A
#define lineEnd D_203C
#define winLeft D_203E
#define winRight D_2040
#define mode D_2042
#define spaceRem D_2043
#define spaceAdd D_2044
#define lineRoom D_2045
#define lineWidth D_2047

static void TXT_putsES(char *s);
static void TXT_lineLeft(void);
static void TXT_lineRight(void);
static void TXT_lineCenter(void);
static void TXT_lineFull(void);

/* the string's byte at index i (ES:[BX+SI]) */
static uint8_t sb(uint16 i)
{
	return *s_far(pStr, i);
}

/* TXT_puts (0756:0002) */
void TXT_puts(char *s)
{
	TXT_putsES(s);
}

/* TXT_putsES (0756:0015): the string a line at a time: the first word always goes on the
 * line, then the words while they fit (the cursor plus the widths, the character just added
 * included, stays below the window's right, unsigned; the end of the string or a 10 ends the
 * line too); the line is printed in the window's justification, then a new line unless it
 * ended with 0 or 10, and the spaces after it are skipped */
static void TXT_putsES(char *s)
{
	uint16 si, cx;
	uint8_t al;
	uint32 stuck = 0;
	static int logged;

	pStr = s;
	strPos = 0;
	mode = (uint8_t)pText->justify;
	winRight = (uint16)pText->surface->right;
	winLeft = (uint16)pText->surface->left;
	for (;;) {
		/* C_0042: the first word */
		si = strPos;
		lineStart = si;
		if (sb(si) != 0) {
			for (;;) {
				al = sb(si);
				si++;
				if (al == 0 || al == 0x0A)
					break;
				if (al == ' ') {
					si--;
					break;
				}
			}
		}
		lineEnd = si;
		/* C_0061: then the words while they fit */
		cx = (uint16)pText->curX;
		si = strPos;
		for (;;) {
			al = sb(si);
			if (al == 0 || al == 0x0A) {
				si++;
				lineEnd = si;
				break;
			}
			if (al == ' ')
				lineEnd = si;
			si++;
			cx = (uint16)(cx + font_width(al));
			if (!(cx < winRight))
				break;
		}
		/* C_00A0: the line's width (lineStart to lineEnd, the 0 or 10 at its end included) */
		lineRoom = (uint16)(winRight - (uint16)pText->curX + 1);
		cx = 0;
		for (si = lineStart; si < lineEnd; si++)
			cx = (uint16)(cx + font_width(sb(si)));
		lineWidth = cx;
		switch (mode) {
		case 0: TXT_lineLeft(); break;
		case 1: TXT_lineRight(); break;
		case 2: TXT_lineCenter(); break;
		default: TXT_lineFull(); break;
		}
		/* C_00F4: the next line */
		si = lineEnd;
		/* a line of nothing after a 10 (a space first, the cursor past the window's
		 * right): no new line, no progress, the same line again; in DOS for ever unless the
		 * cursor moves (centring) until a word fits. The port gives up after 128K such
		 * passes, more than the cursor's 64K positions (logged). */
		if (si == strPos && sb((uint16)(si - 1)) == 0x0A) {
			if (++stuck > 0x20000) {
				if (!logged) {
					logged = 1;
					plat_log("SAVAGE: TXT_puts: a line that never fits (the DOS program hangs here)");
				}
				return;
			}
		} else {
			stuck = 0;
		}
		strPos = si;
		al = sb((uint16)(si - 1));
		if (al != 0 && al != 0x0A) {
			TXT_newLine();
			si = strPos;
			while (sb(si) == ' ')
				si++;
			strPos = si;
		}
		if (al == 0)
			return;
	}
}

/* TXT_lineLeft (0756:017B): the characters from lineStart to lineEnd (a 0 stops) */
static void TXT_lineLeft(void)
{
	uint16 si;
	uint8_t al;

	for (si = lineStart; si < lineEnd; si++) {
		al = sb(si);
		if (al == 0)
			break;
		TXT_putcAL(al);
	}
}

/* TXT_lineCenter (0756:0134): centred in the room from the cursor when it fits */
static void TXT_lineCenter(void)
{
	if (sb(lineStart) != 0 && !(lineWidth > lineRoom))
		pText->curX = (int16)((uint16)pText->curX + (uint16)((uint16)(lineRoom - lineWidth + 1) >> 1));
	TXT_lineLeft();
}

/* TXT_lineRight (0756:0157): against the window's right when it fits, else from its left */
static void TXT_lineRight(void)
{
	if (sb(lineStart) == 0 || lineWidth > lineRoom)
		pText->curX = (int16)winLeft;
	else
		pText->curX = (int16)(uint16)(winRight - lineWidth + 1);
	TXT_lineLeft();
}

/* TXT_lineFull (0756:019B): full justification, except the last line of a paragraph (ending
 * with 0 or 10) and a line that does not fit: the leading spaces and the first word as they
 * are, then the room left shared between the spaces (an 8-bit DIV: AL to each, one more to
 * the first AH) */
static void TXT_lineFull(void)
{
	uint16 si, dx, cx;
	uint8_t al;

	if (!(lineWidth < lineRoom) || sb((uint16)(lineEnd - 1)) == 0 || sb((uint16)(lineEnd - 1)) == 0x0A) {
		TXT_lineLeft();
		return;
	}
	/* C_01B6: the leading spaces */
	while (sb(lineStart) == ' ') {
		TXT_putcAL(' ');
		lineWidth = (uint16)(lineWidth - font_width(' '));
		lineStart++;
	}
	/* C_01E3: the first word (up to a space: a 0 does not stop it) */
	while ((al = sb(lineStart)) != ' ') {
		TXT_putcAL(al);
		lineWidth = (uint16)(lineWidth - font_width(al));
		lineStart++;
	}
	/* C_0213 */
	dx = (uint16)((uint16)(winRight - (uint16)pText->curX + 1) - lineWidth);
	cx = 0;
	for (si = lineStart; si < lineEnd; si++)
		if (sb(si) == ' ')
			cx++;
	if (cx == 0) {
		TXT_lineLeft();
		return;
	}
	if ((uint8_t)cx == 0 || dx / (uint8_t)cx > 0xFF) {
		void dos_divide_error(const char *where);
		dos_divide_error("TXT_lineFull");
	}
	spaceRem = (uint8_t)(dx % (uint8_t)cx);
	spaceAdd = (uint8_t)(dx / (uint8_t)cx);
	for (si = lineStart; si < lineEnd; si++) {
		al = sb(si);
		if (al == 0)
			break;
		TXT_putcAL(al);
		if (al == ' ') {
			pText->curX = (int16)((uint16)pText->curX + spaceAdd);
			if (spaceRem) {
				spaceRem--;
				pText->curX = (int16)(pText->curX + 1);
			}
		}
	}
}
