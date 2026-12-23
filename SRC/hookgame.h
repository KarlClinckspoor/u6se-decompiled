/* hookgame.h: the original tokens of Exhume's record and replay hooks for GAME.EXE
   (exhume/runtime/include/portable.h includes this file first, and the DOS build stages it
   beside the sources, so it keeps an 8.3 name). Ultima VI's SRC/hookgame.h is the model; the
   ids keep its numbers where the value means the same.

   In the DOS build each hook is the original tokens, so GAME.EXE's bytes are the same
   (tools/se/sebuild.py). Compiled with -DREPLAY (the replay DOS build, tools/se/rpbuild.py)
   and in the port, KEY(a) is rp_key(a) and RECORDED(id, x) is rp_value(id, x): the value the
   game read, recorded, or the recorded one, replayed.

   In use: the key reads (console.c, main.c), every value GAME.EXE's C reads from outside the
   program (the time of day that seeds the random generator, the DOS and drive queries of
   DISK_init), and what the assembly library reads: the mouse reset (OSILIB/MOUSERP.ASM, the
   replay build's MOUSE.ASM, passes AX and BX through rp_value; its polls are replay.c's MOUSE
   and BUTTONS streams), and the delay loop's calibration and the memory size that OSI_lowInit
   measures (RECORD_VAR in main.c). OSILIB/DELAYRP.ASM keeps OSI_delay's tick count out of
   DGROUP; it records nothing.

   And the conventional heap's size, LIB/HEAP.C's farcoreleft() (RV_FARCORE). Not recorded: what
   the expanded memory manager reports (EMSINIT.ASM: version, frame, 932 pages), which the port's
   emulated EMM gives as the replay build's DOSBox-X does (runtime/wou/ems.c). */
#define HOOK_KEY_ARG                    /* the key read takes an argument: KEY(a) */
#define ORIG_KEY(a)     KBD_GetKey(a)
#define HOOK_RECORDED                   /* RECORDED(id, x), replay.c's rp_value */

/* The ids of the recorded values (a byte each in the recording, checked on replay). */
#define RV_SEED         1   /* main: gettime()'s second word (seconds and hundredths), the seed */
#define RV_FARCORE      2   /* LIB/HEAP.C's HEAP_init: farcoreleft(), the DOS memory the heap takes
                               whole (it moves with the replay build's own size; DOS gives it ending
                               at 9FFE4h, so the port places it from this: port/game/rpport.c) */
#define RV_DOSVER_MAJOR 3   /* DISK_init: int 21h AH=30h, AL */
#define RV_DOSVER_MINOR 4   /*            and AH */
#define RV_DRV_ERROR    5   /* DISK_init: IOCTL 4408h of a drive, the carry */
#define RV_DRV_FIXED    6   /*            and AX (0 removable, 1 fixed) */
#define RV_DRV_ALIAS    7   /* DISK_init: IOCTL 440Eh of a drive, AL (its logical drive map) */
#define RV_EQUIPMENT    8   /* DISK_init: int 11h, AX (below DOS 3.20) */
#define RV_CUR_DRIVE    9   /* DISK_init: OSI_getDrive(), the current drive's letter */
#define RV_CPUSPEED     10  /* main, after OSI_lowInit: CpuSpeed, the delay loop calibration */
#define RV_MEMSIZE      11  /*            and MemorySizeKB, int 12h's memory size in KB (read nowhere) */
#define RV_MOUSE_RESET  12  /* MOUSE_INIT (MOUSERP.ASM): int 33h AX=0, AX (0: no mouse) */
#define RV_MOUSE_NBTN   13  /*            and BX (the number of buttons) */
#define RV_TIME_HM      14  /* main: gettime()'s first word (minutes and hours), read nowhere */
#define RV_MUSIC_MARKER 15  /* music.c: musicMarker, which the music player's timer interrupt sets
                               as a song plays (the game waits for a jingle to reach it): each read */
/* MOUSERP.ASM repeats RV_MOUSE_RESET and RV_MOUSE_NBTN as EQUs (MASM reads no C header). */

/* A recorded value of int size: rp_value takes and gives a long, and Turbo C would push
   that long to a function with no prototype, so the hook casts it back. RECORDED alone is
   for a long. */
#if defined(__TURBOC__) && !defined(REPLAY)
#define RECORDED16(id, x) (x)
#else
#define RECORDED16(id, x) ((int16)RECORDED(id, x))
#endif

/* HOOK_EXEC(): a statement, `HOOK_EXEC();`, where GAME is about to run SAVAGE.EXE (main.c, no
   character yet; objcmd.c, the ending): nothing in the DOS build (the gate proves it), and in
   the replay build and the port Exhume's rp_exec, which ends a recording or a replay there
   with a last dump, as the stop key does (in DOS the exec would replace the program before
   replay.c writes its last chunks) */
#if defined(__TURBOC__) && !defined(REPLAY)
#define HOOK_EXEC()
#else
void far rp_exec(void);
#define HOOK_EXEC() rp_exec()
#endif

/* RECORD_VAR(id, lv): a statement, `RECORD_VAR(RV_CPUSPEED, CpuSpeed);`, for a variable that
   the program set from outside (OSI_lowInit's timing loop and int 12h, gettime): nothing in the
   DOS build (an empty statement, no code; the gate proves it), and in the replay build and the
   port the variable recorded, or set to its recorded value. */
#if defined(__TURBOC__) && !defined(REPLAY)
#define RECORD_VAR(id, lv)
#else
#define RECORD_VAR(id, lv) ((lv) = RECORDED(id, (lv)))
#endif

/* HOOK_JOURNEY(event): a statement, `HOOK_JOURNEY(JRN_SAVE);`, where the port's Hero's journey
   log (port/game/journey.c) takes the party's place: nothing in both DOS builds (an empty
   statement, no code; the gate proves it). It only reads the game's variables, so a replay
   with the log and one without are the same. The names in journey.c follow this order. */
#ifdef __TURBOC__
#define HOOK_JOURNEY(event)
#else
enum {
	JRN_START,      /* GameLoop begins */
	JRN_TURN,       /* the other actors had their turns: the player is asked again */
	JRN_SAVE, JRN_RESTORE,
	JRN_TELEPORT,   /* after PartyTeleport or GoThroughTeleporter: the new place */
	JRN_LEVEL,      /* after GoThroughEntrance (a cave, stairs, a rope): the new place */
	JRN_DEATH,      /* the Avatar fell (PartyUnconscious): where */
	JRN_RESURRECT,  /* after PartyResurrect: a week later, in Intanya's hut */
	JRN_ENDING,     /* the last cut scene: SAVAGE.EXE's ending follows */
	JRN_NEW         /* GameLoop, a new game's opening is over: the JRN_START that follows is
	                   written as "new" */
};
void se_journey(int event);
#define HOOK_JOURNEY(event) se_journey(event)
#endif
