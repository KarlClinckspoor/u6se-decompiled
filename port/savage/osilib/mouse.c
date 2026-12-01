/* The mouse: MOUSDATA.ASM (its variables), MOUSEINI (initialisation), MOUSESRV (following its
 * moves), MOUSESHO and MOUSEHID (showing and hiding the pointer, nested by D_2061, events.asm's),
 * MOUSERST, MOUSESAV, MOUSEDRW (the background under the pointer, the pointer itself, through
 * TM.DRV's entries D_2B3A, D_3530 and D_2BC6, which take their arguments on the stack).
 *
 * SAVAGE.EXE's C calls none of these (nor does anything it calls: only events.asm's routines,
 * which nothing calls either); they are here with the library. The mouse driver is int 33h
 * (sosi_int33): AX=0 reset (AX status, BX buttons), 3 position (CX x in 640-pixel units, DX y,
 * BX buttons; AX kept), 4 set the position (CX, DX).
 *
 * Before MOUSE_init D_20A2 is DGROUP:0000 in DOS (C0M's data read as a struct tMouse); the
 * port's D_20A2 is 0 and its routines do nothing then (logged).
 */
#include "sosi.h"
#include "plat.h"

/* ==== MOUSDATA.ASM (DS:209E-20C7) ==== */

/*209E*/ void *D_209E = sosi_dgroup0;   /* far, DGROUP:0000; not used by SAVAGE.EXE */
/*20A2*/ struct tMouse *D_20A2 = 0;     /* the mouse */
/*20A4*/ struct tMouse D_20A4;          /* the mouse events.asm initialises (26 bytes in DOS) */
/*20BE*/ int16 D_20BE = 0;              /* (events) how far the mouse moved: x */
/*20C0*/ int16 D_20C0 = 0;              /* where the pointer was drawn: x */
/*20C2*/ int16 D_20C2 = 0;              /*   y */
/*20C4*/ int16 D_20C4 = 0;              /* (events) how far the mouse moved: y */
/*20C6*/ uint8_t D_20C6 = 0;            /* (events) 1: the mouse moved */

/* the code segments' "busy" bytes (0880:0004, 0884:0002): 1 while drawing */
uint8_t MOUSE_showBusy, MOUSE_hideBusy;

static int no_mouse(const char *who)
{
	static int logged;

	if (D_20A2)
		return 0;
	if (!logged) {
		logged = 1;
		plat_log("SAVAGE: %s before MOUSE_init (DOS reads C0M's data as the mouse)", who);
	}
	return 1;
}

static void int33(uint16 ax, uint16 *bx, uint16 *cx, uint16 *dx)
{
	union REGS r;

	r.x.ax = ax;
	r.x.bx = bx ? *bx : 0;
	r.x.cx = cx ? *cx : 0;
	r.x.dx = dx ? *dx : 0;
	sosi_int33(&r);
	if (bx)
		*bx = r.x.bx;
	if (cx)
		*cx = r.x.cx;
	if (dx)
		*dx = r.x.dx;
}

/* the pointer is left alone while the word at either driver's header is not 0 */
static int drivers_busy(void)
{
	return s_far16(D_201A, 0) != 0 || s_far16(D_34F2, 0) != 0;
}

/* MOUSE_init (086E:0006): the timer at 18.2 Hz meanwhile; the structure cleared (onMove
 * EvtNoCallback), made the mouse, the driver reset; with a mouse: status, installed (the
 * buttons), the position 0,0, the background saved, VID_initPort, and with serve 1 a first
 * MOUSE_serve (D_205A = -1 forces it). Returns timerRate as it was (the POP after the second
 * SetTimerRate takes its argument back into AX, over the buttons the comment promised). */
int MOUSE_init(struct tMouse *m, int serve)
{
	uint16 saved = timerRate, ax, bx = 0, cx = 0, dx = 0;
	union REGS r;

	SetTimerRate(0);
	m->buttonL = m->buttonR = m->buttonM = 0;
	m->posX = m->posY = 0;
	m->installed = 0;
	m->onMove = EvtNoCallback;
	D_20A2 = m;
	r.x.ax = 0;
	r.x.bx = r.x.cx = r.x.dx = 0;
	sosi_int33(&r);
	ax = r.x.ax;
	if (ax != 0) {
		m->status = (int16)ax;
		m->installed = (char)r.x.bx;
		int33(4, &bx, &cx, &dx);
		MOUSE_saveBG();
		VID_initPort();
		if (serve == 1) {
			D_205A = -1;
			MOUSE_serve();
		}
	}
	SetTimerRate((int16)saved);
	return (int16)saved;
}

/* MOUSE_serve (0876:000E): with a mouse installed, its state (int 33h AX=3); when a button bit
 * or the position differs from the last (D_205A-2060), the new state stored there and in the
 * mouse (buttonM: the first of the bits 0, 1, 2 that changed, 0 when only the position did),
 * and, unless a driver is busy, onMove called with the pointer hidden. Returns 1 when it
 * changed, else 0. */
int MOUSE_serve(void)
{
	struct tMouse *m;
	uint16 bx = 0, cx = 0, dx = 0;
	uint8_t al;

	if (no_mouse("MOUSE_serve"))
		return 0;
	if (D_20A2->installed == 0)
		return 0;
	int33(3, &bx, &cx, &dx);
	cx >>= 1;
	al = (uint8_t)((D_205E ^ bx) & 1);
	if (!al) {
		al = (uint8_t)((D_205F ^ bx) & 2);
		if (!al) {
			al = (uint8_t)((D_2060 ^ bx) & 4);
			if (!al && (uint16)D_205A == cx && (uint16)D_205C == dx)
				return 0;
		}
	}
	D_205A = (int16)cx;
	D_205C = (int16)dx;
	D_205E = D_205F = D_2060 = (uint8_t)bx;
	m = D_20A2;
	m->posX = (int16)cx;
	m->posY = (int16)dx;
	m->buttonM = (char)al;
	m->buttonL = (char)(bx & 1);
	m->buttonR = (char)(bx & 2);
	if (!drivers_busy()) {
		MOUSE_hide();
		m->onMove();
		MOUSE_show();
	}
	return 1;
}

/* MOUSE_show (0880:0005): D_2061 up by one; when it reaches 0 (and not already drawing, and no
 * driver busy) the background saved and the pointer drawn */
void MOUSE_show(void)
{
	D_2061++;
	if (D_2061 != 0 || MOUSE_showBusy)
		return;
	MOUSE_showBusy++;
	if (!drivers_busy()) {
		MOUSE_saveBG();
		MOUSE_draw();
	}
	MOUSE_showBusy--;
}

/* MOUSE_hide (0884:0003): D_2061 down by one; when it reaches -1 (and not already drawing, and
 * no driver busy) the vertical retrace waited for and the background put back */
void MOUSE_hide(void)
{
	D_2061--;
	if (D_2061 != -1 || MOUSE_hideBusy)
		return;
	MOUSE_hideBusy++;
	if (!drivers_busy()) {
		VID_inRetrace();
		MOUSE_restoreBG();
	}
	MOUSE_hideBusy--;
}

/* MOUSE_restoreBG (0888:0006): where the pointer was drawn (D_20C0, D_20C2) */
void MOUSE_restoreBG(void)
{
	struct tMouse *m = D_20A2;

	if (no_mouse("MOUSE_restoreBG"))
		return;
	D_2B3A(m->mSurface, m->saveBuf, (int)D_20C0, (int)D_20C2, m->shapes, (int)m->shapeIndex);
}

/* MOUSE_saveBG (088A:000C): at the mouse position, kept in the surface's window, which becomes
 * where the pointer is drawn */
void MOUSE_saveBG(void)
{
	struct tMouse *m;

	MOUSE_clamp();
	m = D_20A2;
	if (!m)
		return;
	D_20C2 = m->posY;
	D_20C0 = m->posX;
	D_3530(m->mSurface, m->saveBuf, (int)m->posX, (int)m->posY, m->shapes, (int)m->shapeIndex);
}

/* MOUSE_clamp (088A:003B): the position kept in the surface's window (signed), told to the
 * driver (int 33h AX=4, x doubled) when a mouse is installed */
void MOUSE_clamp(void)
{
	struct tMouse *m = D_20A2;
	struct tSurface *s;
	int16 cx, dx;
	uint16 bx = 0, x2, y2;

	if (no_mouse("MOUSE_clamp"))
		return;
	s = m->mSurface;
	cx = m->posX;
	dx = m->posY;
	if (cx < s->left)
		cx = s->left;
	else if (cx > s->right)
		cx = s->right;
	if (dx < s->top)
		dx = s->top;
	else if (dx > s->bottom)
		dx = s->bottom;
	m->posX = cx;
	m->posY = dx;
	if (m->installed != 0) {
		x2 = (uint16)((uint16)cx << 1);
		y2 = (uint16)dx;
		int33(4, &bx, &x2, &y2);
	}
}

/* MOUSE_draw (0892:0008): the pointer at the mouse position, kept in the window and told to the
 * driver (SHL CX then SHR CX: with a mouse installed, x loses its bit 15) */
void MOUSE_draw(void)
{
	struct tMouse *m;
	uint16 cx, dx, bx = 0;

	MOUSE_clamp();
	m = D_20A2;
	if (!m)
		return;
	cx = (uint16)m->posX;
	dx = (uint16)m->posY;
	if (m->installed != 0) {
		uint16 x2 = (uint16)(cx << 1), y2 = dx;
		int33(4, &bx, &x2, &y2);
		cx = (uint16)(x2 >> 1);
	}
	D_20C2 = (int16)dx;
	D_20C0 = (int16)cx;
	D_2BC6(m->mSurface, (int)(int16)cx, (int)(int16)dx, m->shapes, (int)m->shapeIndex);
}
