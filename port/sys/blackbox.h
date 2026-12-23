/* The black box (port/sys/blackbox.c): each GAME.EXE session the player plays is recorded, as
 * Ultima VI's port does (its port/sys/session.c). */
#ifndef PORT_BLACKBOX_H
#define PORT_BLACKBOX_H

/* main, before anything runs: on, whether this run records (the setting, --no-recording, and
 * no test or replay option); home, the home folder; the port's own command line, for the
 * restart; set_blackbox, port/game/rpport.c's (replay.c's black box mode and file) */
void bb_init(int on, const char *home, int argc, char **argv, void (*set_blackbox)(const char *file));
int bb_enabled(void);

/* GAME.EXE is about to run as this process's first program: its recording starts (the saved
 * game it starts from is copied to stage/, its command line to args.txt) */
void bb_start(int argc, char **argv);

/* A program asks for GAME.EXE while another has run in this process: replay.c records one
 * GAME.EXE per process, so the port starts again with --game and GAME.EXE's command line, and
 * the new process records it. Does not return. */
void bb_restart_game(int argc, char **argv);

/* GAME.EXE's session ends (an exec, the exit, a fault): the recording is closed */
void bb_close(int crashed);

int bb_recording(void);
const char *bb_name(void);    /* the recording's folder name */
const char *bb_dir(void);     /* its path, 0 when not recording */

#endif
