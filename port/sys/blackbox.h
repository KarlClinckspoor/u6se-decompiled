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
const char *bb_home(void);    /* the home folder (a replay's game runs in another) */

/* the recordings that can be replayed, newest first, without the one being made: how many of
 * them, at most max, went to names */
int bb_list(char names[][64], int max);

/* The port starts again with its home folder and these (0: none): --replay NAME, or nothing for a
 * new game. The caller has ended the session. Does not return. */
void bb_restart(const char *opt, const char *val);

/* The settings screen's "Open in Cartographer" (rt_game.open_map): the browser on this game's maps
 * with the Hero's journey of the playthrough: the logs of every session since the last new game,
 * the one being played included, joined. 0, or -1: no browser, or a file could not be written */
int bb_open_map(void);

#endif
