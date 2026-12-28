/* What the settings screen does to the session (session.c): replaying a recording, a new game. */
#ifndef PORT_SESSION_H
#define PORT_SESSION_H

/* --replay NAME (of recordings/ in the home folder) or a recording's folder, to watch it: the saved
 * game it started from is copied to a temporary home, so the player's own is never touched.
 * Returns its RECORD.OUT, or 0 (said); *HOME is the temporary home, and *ARGS and *N_ARGS
 * GAME.EXE's arguments in that session */
const char *session_begin_replay(const char *name, const char **home, const char ***args, int *n_args);

/* the port exits or starts again: a replay's temporary home is removed. After "Take over", the saved
 * game in it is kept in backups/ first */
void session_end(void);

/* the music's volume from the settings (0 when it is off) */
void session_apply_music(void);

/* main's, for "Take over": what follows is no longer the recording's */
void session_left_replay(void);

#endif
