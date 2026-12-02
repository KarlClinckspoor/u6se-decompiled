/*
 * The Savage Empire (Worlds of Ultima) - GAME.EXE
 * The graphic driver's entry points (system.lzc's driver, loaded by gfx.c's InitGraphicsDriver):
 * D_ED10 (GrDriver) is its far pointer, whose offset selects the entry. Ultima VI's gr.h is the
 * model; the modules each defined the macros they used, the same ones, gathered here.
 *
 * Under Turbo C each macro is the original tokens (the modules' own definitions, which the gate
 * proves unchanged). The native port's driver is C (port/gfx/mcga.c, Savage Empire's VGA driver, system.lzc
 * entry 0, in C; port/tests/mcga_diff.py checks it against the original), called directly; wou_gr_entry keeps the entry number DOS keeps in
 * D_ED10's offset word, for the replay dumps.
 */
#ifndef __GR_H__
#define __GR_H__

#ifdef __TURBOC__
/*init driver (video mode or segment + GrDriverOption), returns struct tGr far **/
#define GR_INIT(a)                         (D_ED10.iii.ofs = 0x00, (struct tGr far *)(*D_ED10.f)(a))
/*restore video mode before exit/exec*/
#define GR_SHUTDOWN()                      (D_ED10.iii.ofs = 0x03, (*D_ED10.f)())
/*drawing color*/
#define GR_SET_COLOR(c)                    (D_ED10.iii.ofs = 0x06, (*D_ED10.f)(c))
/*plot point*/
#define GR_PUT_PIXEL(x,y)                  (D_ED10.iii.ofs = 0x09, (*D_ED10.f)(x,y))
/*fill rectangle x0,y0,x1,y1*/
#define GR_FILL_RECT(x0,y0,x1,y1)          (D_ED10.iii.ofs = 0x12, (*D_ED10.f)(x0,y0,x1,y1))
/*move rectangle vertically by dy (text scroll)*/
#define GR_SCROLL_RECT_Y(x0,y0,x1,y1,dy)   (D_ED10.iii.ofs = 0x15, (*D_ED10.f)(x0,y0,x1,y1,dy))
#define GR_PUT_CHAR(ch,x,y)                (D_ED10.iii.ofs = 0x1e, (*D_ED10.f)(ch,x,y))
#define GR_INIT_PALETTE()                  (D_ED10.iii.ofs = 0x24, (*D_ED10.f)())
#define GR_CYCLE_PALETTE(a)                (D_ED10.iii.ofs = 0x27, (*D_ED10.f)(a))
#define GR_INIT_MEMORY(seg,size)           (D_ED10.iii.ofs = 0x2a, (*D_ED10.f)(seg,size))
#define GR_PUT_TILE_SCREEN(tile,x,y)       (D_ED10.iii.ofs = 0x2d, (*D_ED10.f)(tile,x,y))
/*draw a bitmap on a surface (surface, x, y, bitmap, 0): the mouse pointer's entry*/
#define GR_DRAW_BITMAP(s,x,y,p,c)          (D_ED10.iii.ofs = 0x30, (*D_ED10.f)(s,x,y,p,c))
/*(slot, tile, rotation, pivotX, pivotY) build a rotated sprite*/
#define GR_DEFINE_SPRITE(i,a,b,c,d)        (D_ED10.iii.ofs = 0x33, (*D_ED10.f)(i,a,b,c,d))
/*draw sprite slot at x,y in the back buffer (also puts a saved background back)*/
#define GR_DRAW_SPRITE(i,x,y)              (D_ED10.iii.ofs = 0x36, (*D_ED10.f)(i,x,y))
/*save the back buffer under x,y into a sprite slot*/
#define GR_SAVE_SPRITE_BG(i,x,y)           (D_ED10.iii.ofs = 0x39, (*D_ED10.f)(i,x,y))
#define GR_PUT_TILE(tile,x,y)              (D_ED10.iii.ofs = 0x42, (*D_ED10.f)(tile,x,y))
#define GR_COPY_TO_SCREEN(x0,y0,x1,y1,x,y) (D_ED10.iii.ofs = 0x45, (*D_ED10.f)(x0,y0,x1,y1,x,y))
#define GR_FADE_TO_SCREEN(x0,y0,x1,y1,x,y) (D_ED10.iii.ofs = 0x48, (*D_ED10.f)(x0,y0,x1,y1,x,y))
#define GR_SET_ANIM_FRAME(a,b)             (D_ED10.iii.ofs = 0x4b, (*D_ED10.f)(a,b))

#else
/*the native port: the driver is C, called directly*/
#include "../port/gfx/mcga.h"
extern unsigned short wou_gr_entry;
#define GR_INIT(a)                         (wou_gr_entry = 0x00, mcga_attach_image(D_ED10.p, 13512), (struct tGr *)GRDRV_00(a))
#define GR_SHUTDOWN()                      (wou_gr_entry = 0x03, GRDRV_03())
#define GR_SET_COLOR(c)                    (wou_gr_entry = 0x06, GRDRV_06(c))
#define GR_PUT_PIXEL(x,y)                  (wou_gr_entry = 0x09, GRDRV_09(x,y))
#define GR_FILL_RECT(x0,y0,x1,y1)          (wou_gr_entry = 0x12, GRDRV_12(x0,y0,x1,y1))
#define GR_SCROLL_RECT_Y(x0,y0,x1,y1,dy)   (wou_gr_entry = 0x15, GRDRV_15(x0,y0,x1,y1,dy))
#define GR_PUT_CHAR(ch,x,y)                (wou_gr_entry = 0x1E, GRDRV_1E(ch,x,y))
#define GR_INIT_PALETTE()                  (wou_gr_entry = 0x24, GRDRV_24())
#define GR_CYCLE_PALETTE(a)                (wou_gr_entry = 0x27, GRDRV_27(a))
#define GR_INIT_MEMORY(seg,size)           (wou_gr_entry = 0x2A, GRDRV_2A(seg,size))
#define GR_PUT_TILE_SCREEN(tile,x,y)       (wou_gr_entry = 0x2D, GRDRV_2D(tile,x,y))
#define GR_DRAW_BITMAP(s,x,y,p,c)          (wou_gr_entry = 0x30, GRDRV_30(s,x,y,p,c))
#define GR_DEFINE_SPRITE(i,a,b,c,d)        (wou_gr_entry = 0x33, GRDRV_33(i,a,b,c,d))
#define GR_DRAW_SPRITE(i,x,y)              (wou_gr_entry = 0x36, GRDRV_36(i,x,y))
#define GR_SAVE_SPRITE_BG(i,x,y)           (wou_gr_entry = 0x39, GRDRV_39(i,x,y))
#define GR_PUT_TILE(tile,x,y)              (wou_gr_entry = 0x42, GRDRV_42(tile,x,y))
#define GR_COPY_TO_SCREEN(x0,y0,x1,y1,x,y) (wou_gr_entry = 0x45, GRDRV_45(x0,y0,x1,y1,x,y))
#define GR_FADE_TO_SCREEN(x0,y0,x1,y1,x,y) (wou_gr_entry = 0x48, GRDRV_48(x0,y0,x1,y1,x,y))
#define GR_SET_ANIM_FRAME(a,b)             (wou_gr_entry = 0x4B, GRDRV_4B(a,b))
#endif

#endif
