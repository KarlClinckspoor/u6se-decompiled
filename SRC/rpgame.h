/* rpgame.h: GAME.EXE's bindings for Exhume's runtime/replay/replay.c (its first comment lists
   them), which includes this file. Only the replay DOS build reads it: replay.c compiled with
   GAME's switches and -DRP_FAR_STORAGE, and the sources that use the hooks with -DREPLAY
   (tools/se/rpbuild.py). The gate never compiles it. Ultima VI's SRC/rpgame.h is the model;
   the port's bindings (port/include/rpport.h there) will come with Savage Empire's port. It
   keeps an 8.3 name, since the DOS build stages it.

   RP_FAR_STORAGE: nothing here may put data in DGROUP (GAME.EXE's near data must not move, and
   only about 4 KB above _BSS are left for the near heap and the stack): no string literals, no
   variables. What the bindings need to keep lives in code segments of the replay build's own
   assembly (OSILIB/MOUSERP.ASM, OSILIB/STACKRP.ASM) and is reached through far pointers made
   from public labels, which Turbo C takes as far functions (a fixup, no data). The game's own
   variables are declared here by name (replay.c does not include se.h); GAME is compiled with
   -p, so they link by their upper-case names, but for the library's (cdecl: _D_406C). */
#ifndef RPGAME_H
#define RPGAME_H

/* the port (not Turbo C): the same streams and dump from the port's own C, port/include/rpport.h;
   the rest of this file is the replay DOS build's */
#ifndef __TURBOC__
#include "rpport.h"
#else

#include "seport.h"

#ifndef RP_FAR_STORAGE
#define RP_FAR_STORAGE                  /* replay.c keeps nothing in DGROUP */
#endif

/* RECORD.OUT's first four bytes, "SEGR" (RP_TAG is replay.c's) */
#define RP_MAGIC_TAG    RP_TAG('S', 'E', 'G', 'R')

/* the key read: KBD_GetKey(keepLastOnly) (hookgame.h's HOOK_KEY_ARG and ORIG_KEY), Ultima VI's
   KBD.ASM: the ASCII code, or 100h + the scan code for a key with none. The stop key is F9,
   143h, as in Ultima VI: int 16h function 0 never gives F11 or F12, and the game's keys
   (console.c's command table) do not include F9. Neither recording nor replay lets the game
   see it. */
int KBD_GetKey(int keepLastOnly);
#define RP_KEY_READ(a)  ORIG_KEY(a)
#define RP_STOP_SCAN    0x43
#define RP_STOP_KEY(r)  ((r) == 0x143)

/* the key state the key read changes: none, and replay.c needs at least one byte, so one that
   never changes, outside DGROUP (MOUSERP.ASM) */
extern void cdecl se_rp_keystate(void);
#define RP_KEYSTATE     ((unsigned char far *)se_rp_keystate)
#define RP_KEYSTATE_LEN 1

/* the mouse (MOUSERP.ASM): one int 33h AX=3 a poll, by wou_mouse_poll, which keeps x (halved, as
   the game uses it), y and the buttons in wou_mouse_regs, three words of MOUSERP's code segment;
   RP_BUTTONS_READ answers the buttons of the poll RP_MOUSE_READ just made (_MOUSE_SERVE calls
   rp_mouse, then rp_mbuttons) */
extern void cdecl wou_mouse_poll(void);
extern void cdecl wou_mouse_regs(void);
#define RP_MOUSE_REGS   ((int far *)wou_mouse_regs)
#define RP_MOUSE_READ() wou_mouse_poll()
#define RP_MOUSE_DX     (RP_MOUSE_REGS[0])
#define RP_MOUSE_DY     (RP_MOUSE_REGS[1])
#define RP_BUTTONS_READ() (RP_MOUSE_REGS[2])

/* the joystick: none, and the game never calls JOY_READ or JOY_BUTTONS; replay.c's hooks for
   them still compile, so four words outside DGROUP (MOUSERP.ASM) and reads that do nothing */
extern void cdecl se_rp_joy(void);
#define RP_JOY_READ()   ((void)0)
#define RP_JOYB_READ()  ((void)0)
#define RP_JOY_X        (((int far *)se_rp_joy)[0])
#define RP_JOY_Y        (((int far *)se_rp_joy)[1])
#define RP_JOYB_0       (((int far *)se_rp_joy)[2])
#define RP_JOYB_1       (((int far *)se_rp_joy)[3])

/* the random state: RAND.ASM's two words, D_2BE2 (low) and D_2BE4 (high), as one dword */
extern uint32 D_2BE2;
#define RP_RAND_SEED()  (D_2BE2)

/* C0's null pointer check: Turbo C++ 1.00's C0 sums DS:4..30h, "Turbo C++ - Copyright 1990
   Borland Intl." and its terminator, to 0E40h (DS:0..3 are 0; measured in GAME.EXE) */
#define RP_NULL_SUM_FROM 4
#define RP_NULL_SUM     0x0E40

/* what main does at its end before exit(0): main.c's rp_se_shutdown, compiled with -DREPLAY
   (the music stopped, the temporary object blocks deleted, the graphics, the sound and the
   memory managers shut down) */
int rp_se_shutdown(void);
#define RP_SHUTDOWN()   rp_se_shutdown()

/* The stack check, STACKRP.ASM: at the harness's start (the first hook call, main's first
   recorded value) se_stack_fill fills the free stack with zeros, from the near heap's break up
   to 40 bytes below its caller's SP, and keeps where it started and that SP in se_stack_info,
   two words of its code segment; se_stack_low answers the lowest address written since, 0
   before the fill. The STAK section holds the three. */
extern void cdecl se_stack_fill(void);
extern unsigned cdecl se_stack_low(void);
extern void cdecl se_stack_info(void);
#define RP_START()      se_stack_fill()

/* The clock: as in Ultima VI, none read through a hook (no GAME_TIME, no SLAVE_TIMER, no
   SND_READ; OSI_delay's tick count decides nothing and DELAYRP.ASM keeps it out of DGROUP), so
   the dumps' clock stays 0 and the dumps are the input ones, the end, and UWRPHOOK's. For the
   day a hook reads it, the clock there is: the BIOS tick count at 0040:006Ch, 18.2065 Hz. */
#define RP_TICK_US      54925UL
#define RP_PIT_DIVISOR  0xFFFFu
#define RP_CLOCK        (*(unsigned long far *)MK_FP(0x40, 0x6C))

/* ---- The dump ------------------------------------------------------------------------------

   Each dump's sections, in order (tag, what, length in bytes; DS offsets from GAME.MAP, the same
   in the replay build, which rpbuild.py checks; "level" is RP_LEVEL, OSI_Started, set right
   after InitGraphicsData, when every far block exists; GAME_Load follows at once):

   level only:
     GSTA  the saved-state block, IsOnQuest .. GameStateEnd (gamestat.c; DS:27E8 up), as a saved
           game's OBJLIST ends with it
   always, the whole of DGROUP's data:
     DATA  DS:0000..3267, _DATA (the initialised data: C0's, the game's, the C library's);
           section offset = DS offset                                             3268h = 12904
     BSS   DS:3268..EFDB, _BSS (BSS.ASM, the uninitialised data, zeroed by C0); section offset
           + 3268h = DS offset                                                    BD74h = 48500
   level only:
     HEAP  the conventional heap: the one block HEAP_init took with farmalloc (LIB/HEAP.C's
           D_406C, D_4070 bytes long), from which MEM_alloc and __MemAlloc hand out the game's far
           blocks (the NPC tables, the tile tables, the scratch buffer, the font, the drivers),
           and its block table at the top
   always:
     SEGS  the segments the far pointers in the other sections are counted from, as words, for
           Exhume's compare of DOS with the port ([replay.segments]): DGROUP (_DS: the code
           segments in the game's far function pointers move with it, by the load segment) and
           the heap's (FP_SEG of D_406C, 0 before HEAP_init; the port gives the heap DOS's
           address)                                                                4
     STAK  the stack check (STACKRP.ASM): the fill's start, its caller's SP (the fill ends
           40 bytes below), the lowest address written so far (each a word)        6
     RAND, NULL, CNTS   replay.c's (RAND: D_2BE2 and D_2BE4)
   in a full dump (every dump: the input ones, the end, UWRPHOOK's):
     PAL   the DAC, 768 six-bit values
     SCRN  the 320x200 frame, A000:0000, 64000 bytes, one byte a pixel, rows of 320 (mode 13h;
           before the graphics driver sets it, what A000:0000 holds in text mode)

   Not dumped yet: the expanded memory (EMSINIT.ASM's pages: the songs, MUS_LoadSongs), which
   needs its pages mapped one by one.

   Masks (exhume.toml's [[replay.mask]]) come from the first comparisons of two runs. */

/* the game's variables the dump reads (gamestat.c; LOW.ASM; LIB/HEAP.C's, cdecl) */
extern unsigned char IsOnQuest, GameStateEnd;
extern int OSI_Started;
extern unsigned char far * cdecl D_406C;
extern uint32 cdecl D_4070;

#define RP_LEVEL        (OSI_Started != 0)
#define RP_NSECTIONS(full, level, fb) (7 + ((level) ? 2 : 0) + ((full) ? 2 : 0))

/* the words of SEGS and STAK, through replay.c's bounce buffer (free while a dump is written) */
#define RP_SE_W(i, w)   (((unsigned RP_FAR *)bounce)[i] = (w))

#define RP_SE_GSTA() do { \
        section(RP_TAG('G', 'S', 'T', 'A'), (unsigned)&GameStateEnd - (unsigned)&IsOnQuest); \
        dump_far((unsigned char far *)&IsOnQuest, (unsigned)&GameStateEnd - (unsigned)&IsOnQuest); \
    } while (0)

#define RP_SE_DGROUP() do { \
        section(RP_TAG('D', 'A', 'T', 'A'), 0x3268); \
        dump_far((unsigned char far *)MK_FP(_DS, 0), 0x3268); \
        section(RP_TAG('B', 'S', 'S', ' '), 0xBD74); \
        dump_far((unsigned char far *)MK_FP(_DS, 0x3268), 0xBD74); \
    } while (0)

#define RP_SE_HEAP() do { \
        section(RP_TAG('H', 'E', 'A', 'P'), D_406C ? D_4070 : 0); \
        if (D_406C) dump_far(D_406C, D_4070); \
    } while (0)

#define RP_SE_SEGS() do { \
        RP_SE_W(0, _DS); \
        RP_SE_W(1, D_406C ? FP_SEG(D_406C) : 0); \
        section(RP_TAG('S', 'E', 'G', 'S'), 4); \
        dump_bytes(bounce, 4); \
    } while (0)

#define RP_SE_STAK() do { \
        RP_SE_W(0, ((unsigned far *)se_stack_info)[0]); \
        RP_SE_W(1, ((unsigned far *)se_stack_info)[1]); \
        RP_SE_W(2, se_stack_low()); \
        section(RP_TAG('S', 'T', 'A', 'K'), 6); \
        dump_bytes(bounce, 6); \
    } while (0)

/* the DAC as replay.c's dump_screen reads it (the game never reads it, so its read index is
   ours), then the frame */
#define RP_SE_SCREEN() do { \
        int rp_i_; \
        section(RP_TAG('P', 'A', 'L', ' '), 768); \
        outportb(0x3C7, 0); \
        for (rp_i_ = 0; rp_i_ < 768; rp_i_++) { \
            bounce[rp_i_ & 0xFF] = inportb(0x3C9); \
            if ((rp_i_ & 0xFF) == 0xFF) dump_bytes(bounce, 256); \
        } \
        section(RP_TAG('S', 'C', 'R', 'N'), 64000U); \
        dump_far((unsigned char far *)MK_FP(0xA000, 0), 64000U); \
    } while (0)

#define RP_DUMP(full, level, fb) do { \
        if (level) RP_SE_GSTA(); \
        RP_SE_DGROUP(); \
        if (level) RP_SE_HEAP(); \
        RP_SE_SEGS(); \
        RP_SE_STAK(); \
        dump_rand(); \
        dump_null(); \
        dump_counts(); \
        if (full) RP_SE_SCREEN(); \
    } while (0)

#endif /* __TURBOC__ */

#endif
