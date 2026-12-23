/* Where the Hero's journey (port/game/journey.c) goes: jrnfile.c. */
#ifndef PORT_JRNFILE_H
#define PORT_JRNFILE_H

#define JOURNEY_FILE "journey.jsonl"    /* beside a recording's RECORD.OUT */

/* GAME.EXE is about to run. FILE: --journey's, or 0. REC_DIR: the black box's folder, or 0: the log
 * goes there with the setting on. REPLAY: the recording being replayed, or 0: the replay is checked
 * against the log beside it, if there is one. ARGV0 names the program where the system does not.
 * -1 if FILE cannot be made */
int journey_begin(const char *file, const char *rec_dir, const char *replay, const char *argv0);

/* GAME.EXE's session ends. CHECK: it was a replay, and it reached its end by itself. 1 if the
 * replay left the journey its recording logged, or stopped before that journey's end */
int journey_end(int check);

#endif
