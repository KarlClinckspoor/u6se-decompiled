/* replaces nothing: the black box, the recording of every GAME.EXE session the player plays
 * (Ultima VI's port/sys/session.c is the model). Each goes to recordings/YYYYMMDD-HHMMSS/ in the
 * home folder: RECORD.OUT (Exhume's replay.c, black box mode: no dumps, no stop key), stage/, a
 * copy of the saved game the session started from, beside it the overlay's list of deleted game
 * folder files, and args.txt, GAME.EXE's command line. With the Hero's journey on (the setting, the
 * default) it also gets journey.jsonl (jrnfile.c), and every recording is kept, since the journey is
 * the whole playthrough's; off, the newest five are, and those that have a journey.jsonl.
 *
 * The other program (the title, the introduction, character creation, the ending) is not
 * recorded, as in Ultima VI's port. replay.c records one session per process, so when a program
 * asks for GAME.EXE after another has run, the port starts again with --game (bb_restart_game),
 * which is also how a replay starts it.
 *
 * To replay one: a home whose SAVEGAME is the recording's stage/, then
 *   PORT --home HOME --dos-replay recordings/NAME/RECORD.OUT [--game-arg A ...] (args.txt's) */
#include "blackbox.h"
#include "hostfs.h"
#include "jrnfile.h"
#include "plat.h"
#include "settings.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <process.h>
#else
#include <unistd.h>
extern char **environ;
#endif

#define KEEP_RECORDINGS 5     /* without the Hero's journey */
#define DELETED_LIST ".dosfs-deleted"   /* runtime/sys/dosfs.c's list, in the home */

void rp_blackbox_close(int crashed);    /* replay.c */

static int enabled, active;
static char home[1024];
static char rec_dir[1100], rec_file[1200], rec_name[32];
static int self_argc;
static char **self_argv;
static void (*rp_set_blackbox)(const char *file);

void bb_init(int on, const char *home_dir, int argc, char **argv, void (*set_blackbox)(const char *file))
{
	enabled = on;
	snprintf(home, sizeof home, "%s", home_dir);
	self_argc = argc;
	self_argv = argv;
	rp_set_blackbox = set_blackbox;
}

int bb_enabled(void) { return enabled; }
int bb_recording(void) { return active; }
const char *bb_name(void) { return rec_name; }
const char *bb_dir(void) { return active ? rec_dir : 0; }

/* ---- the recordings folder ---- */
struct reclist { char (*names)[32]; int n, cap; };

static void add_rec(const char *name, int is_dir, void *ud)
{
	struct reclist *l = ud;
	if (!is_dir || strlen(name) != 15 || name[8] != '-')
		return;
	if (l->n == l->cap) {	/* no limit: with the journey on they are all kept */
		int cap = l->cap ? l->cap * 2 : 64;
		void *p = realloc(l->names, (size_t)cap * sizeof *l->names);
		if (!p)
			return;
		l->names = p;
		l->cap = cap;
	}
	snprintf(l->names[l->n++], sizeof l->names[0], "%s", name);
}

static int cmp_desc(const void *a, const void *b) { return strcmp((const char *)b, (const char *)a); }

/* the oldest recordings removed, all but KEEP_RECORDINGS. One with a journey's log is part of a
 * playthrough kept on purpose: it is neither counted nor removed, so turning the journey off does
 * not lose the sessions logged before */
static void prune(void)
{
	struct reclist l = {0, 0, 0};
	char dir[1100], p[1200], j[1300];
	int i, kept = 0;
	hostfs_join(dir, sizeof dir, home, "recordings");
	hostfs_list(dir, add_rec, &l);
	if (l.n)
		qsort(l.names, (size_t)l.n, sizeof l.names[0], cmp_desc);
	for (i = 0; i < l.n; i++) {
		hostfs_join(p, sizeof p, dir, l.names[i]);
		hostfs_join(j, sizeof j, p, JOURNEY_FILE);
		if (hostfs_exists(j) || kept++ < KEEP_RECORDINGS)
			continue;
		hostfs_remove_tree(p);
	}
	free(l.names);
}

/* the entry name in dir, matched without case */
struct find_ctx { const char *want; char found[256]; };

static void find_ci(const char *name, int is_dir, void *ud)
{
	struct find_ctx *c = ud;
	const char *a = name, *b = c->want;
	(void)is_dir;
	if (c->found[0])
		return;
	while (*a && *b && (*a | 32) == (*b | 32)) {
		a++;
		b++;
	}
	if (!*a && !*b)
		snprintf(c->found, sizeof c->found, "%s", name);
}

static int path_ci(char *out, size_t size, const char *dir, const char *name)
{
	struct find_ctx c;
	c.want = name;
	c.found[0] = 0;
	hostfs_list(dir, find_ci, &c);
	if (!c.found[0])
		return 0;
	hostfs_join(out, size, dir, c.found);
	return 1;
}

/* the saved game GAME.EXE starts from: the home's (dosfs lays it over the game folder), else
 * the game folder's as installed */
static void stage_savegame(void)
{
	char src[1200], dst[1200];
	hostfs_join(dst, sizeof dst, rec_dir, "stage");
	if (path_ci(src, sizeof src, home, "SAVEGAME") && hostfs_is_dir(src))
		hostfs_copy_tree(src, dst);
	else if (settings.data[0] && path_ci(src, sizeof src, settings.data, "SAVEGAME") && hostfs_is_dir(src))
		hostfs_copy_tree(src, dst);
	else
		hostfs_mkdirs(dst);
	hostfs_join(src, sizeof src, home, DELETED_LIST);
	hostfs_join(dst, sizeof dst, rec_dir, DELETED_LIST);
	if (hostfs_exists(src))
		hostfs_copy_file(src, dst);
}

static void on_fault(int sig)
{
	bb_close(1);
	signal(sig, SIG_DFL);
	raise(sig);
}

void bb_start(int argc, char **argv)
{
	char recs[1100], p[1200];
	time_t t = time(NULL);
	FILE *f;
	int i;

	if (!enabled || active)
		return;
	hostfs_join(recs, sizeof recs, home, "recordings");
	hostfs_mkdirs(recs);
	for (;; t++) {	/* a second session in the same second: the next free name */
		strftime(rec_name, sizeof rec_name, "%Y%m%d-%H%M%S", localtime(&t));
		hostfs_join(rec_dir, sizeof rec_dir, recs, rec_name);
		if (!hostfs_exists(rec_dir))
			break;
	}
	hostfs_mkdirs(rec_dir);
	stage_savegame();
	hostfs_join(p, sizeof p, rec_dir, "args.txt");
	if ((f = fopen(p, "w")) != 0) {
		for (i = 1; i < argc && argv[i]; i++)
			fprintf(f, "%s%s", i > 1 ? " " : "", argv[i]);
		fputc('\n', f);
		fclose(f);
	}
	hostfs_join(rec_file, sizeof rec_file, rec_dir, "RECORD.OUT");
	rp_set_blackbox(rec_file);
	active = 1;
	if (!settings.journey)
		prune();
	signal(SIGSEGV, on_fault);
	signal(SIGFPE, on_fault);
	signal(SIGILL, on_fault);
	signal(SIGABRT, on_fault);
	plat_log("recording this session: %s", rec_dir);
}

void bb_close(int crashed)
{
	if (!active)
		return;
	rp_blackbox_close(crashed);
	active = 0;
}

/* ---- the restart ---- */
#ifdef _WIN32
static void exec_self(char **argv)
{
	static char quoted[64][1200];
	char *args[65];
	char exe[1100];
	const char *path = argv[0];
	int i;
	if (GetModuleFileNameA(NULL, exe, sizeof exe))
		path = exe;
	for (i = 0; argv[i] && i < 64; i++) {
		if (strchr(argv[i], ' ') || !argv[i][0]) {
			snprintf(quoted[i], sizeof quoted[i], "\"%s\"", argv[i]);
			args[i] = quoted[i];
		} else
			args[i] = argv[i];
	}
	args[i] = 0;
	_execv(path, (const char *const *)args);
}
#else
static void exec_self(char **argv)
{
	const char *path = argv[0];
#ifdef __linux__
	static char exe[1100];
	ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
	if (n > 0) {
		exe[n] = 0;
		path = exe;
	}
#endif
	/* execve, not execv: the port's execv is SAVAGE.EXE's (port/savage/srun.c), a DOS exec */
	execve(path, argv, environ);
	if (!strchr(path, '/'))
		execvp(path, argv);
}
#endif

static int is_args_opt(const char *a) { return !strcmp(a, "--game-arg") || !strcmp(a, "--game-args"); }

/* the same command line (the same home, folder and options) without the first program's
 * arguments, then --game and GAME.EXE's arguments */
void bb_restart_game(int argc, char **argv)
{
	static char *args[64];
	int n = 0, i;
	for (i = 0; i < self_argc && n < 40; i++) {
		if (i > 0 && is_args_opt(self_argv[i])) {
			i++;	/* and its value */
			continue;
		}
		args[n++] = self_argv[i];
	}
	args[n++] = "--game";
	for (i = 1; i < argc && argv[i] && n < 62; i++) {
		args[n++] = "--game-arg";
		args[n++] = argv[i];
	}
	args[n] = 0;
	plat_log("the port starts again to record GAME.EXE");
	plat_shutdown();
	exec_self(args);
	exit(1);
}
