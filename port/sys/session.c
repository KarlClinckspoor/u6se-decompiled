/* replaces nothing: what the settings screen asks of the session (runtime/ui/overlay.h): the
 * recording's state, the Replay tab, and the Game tab's New game. Ultima VI's port/sys/session.c is
 * the model; the recording itself is blackbox.c's.
 *
 * A replay the player watches (--replay NAME, or a row of the Replay tab, which starts the port again
 * with it): the saved game is copied from the recording's stage/ into a temporary home, so the
 * replay never touches the player's own; the inputs come from RECORD.OUT, the fixes and enhancements
 * from it too; it writes no dumps, is checked against the recording's journey.jsonl if it has one,
 * and the port exits at its end. "Take over" stops it there, and the player goes on from that
 * moment; what they save then is in the temporary home, so it is kept in backups/ at the end. */
#include "session.h"
#include "blackbox.h"
#include "hostfs.h"
#include "jrnfile.h"
#include "osi.h"
#include "overlay.h"
#include "plat.h"
#include "rtgame.h"
#include "savekeep.h"
#include "settings.h"
#include "strax.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DELETED_LIST ".dosfs-deleted"   /* runtime/sys/dosfs.c's list, in the home */

int rp_take_over(void);         /* replay.c */

static char replay_dir[1100];   /* the recording being replayed (--replay), if any */
static char temp_home[1100];    /* the replay's home, removed at the end */
static int took_over;

static const char *base_name(const char *p)
{
	const char *s = strrchr(p, '/'), *b = strrchr(p, '\\');
	if (!s || (b && b > s))
		s = b;
	return s ? s + 1 : p;
}

/* the folder DIR's own SAVEGAME, whatever its case; 0 if none */
struct find_ctx { char found[64]; };

static void find_savegame(const char *name, int is_dir, void *ud)
{
	struct find_ctx *c = ud;
	const char *want = "SAVEGAME";
	int i;
	for (i = 0; name[i] && want[i] && (name[i] & ~32) == want[i]; i++)
		;
	if (is_dir && !name[i] && !want[i])
		snprintf(c->found, sizeof c->found, "%s", name);
}

static int savegame_of(char *out, size_t size, const char *dir)
{
	struct find_ctx c = {""};
	hostfs_list(dir, find_savegame, &c);
	if (c.found[0])
		hostfs_join(out, size, dir, c.found);
	return c.found[0] != 0;
}

/* HOME's saved game, and its list of deleted game folder files, copied to a new folder of the
 * player's backups/, WHAT in its name; the folder's path, or 0 */
static const char *back_up(const char *from, const char *what)
{
	static char dst[1200];
	char dir[1100], src[1200], name[64], to[1300];
	time_t t = time(NULL);
	size_t n;
	n = (size_t)snprintf(name, sizeof name, "SAVEGAME-%s", what);
	strftime(name + n, sizeof name - n, "%Y%m%d-%H%M%S", localtime(&t));
	hostfs_join(dir, sizeof dir, bb_home(), "backups");
	hostfs_join(dst, sizeof dst, dir, name);
	if (hostfs_mkdirs(dst) != 0)
		return 0;
	if (savegame_of(src, sizeof src, from) && hostfs_copy_tree(src, dst) != 0)
		return 0;
	hostfs_join(src, sizeof src, from, DELETED_LIST);
	hostfs_join(to, sizeof to, dst, DELETED_LIST);
	if (hostfs_exists(src) && hostfs_copy_file(src, to) != 0)
		return 0;
	return dst;
}

const char *session_begin_replay(const char *name, const char **home, const char ***args, int *n_args)
{
	static char file[1200], line[600];
	static const char *argv[6];
	char src[1200], dst[1200], *p;
	FILE *f;
	if (strchr(name, '/') || strchr(name, '\\'))
		snprintf(replay_dir, sizeof replay_dir, "%s", name);
	else
		snprintf(replay_dir, sizeof replay_dir, "%.900s/recordings/%.100s", bb_home(), name);
	hostfs_join(file, sizeof file, replay_dir, "RECORD.OUT");
	hostfs_join(src, sizeof src, replay_dir, "stage");
	if (!hostfs_exists(file) || !hostfs_is_dir(src)) {
		plat_log("%s is not a recording (RECORD.OUT and stage/)", replay_dir);
		return 0;
	}
	snprintf(temp_home, sizeof temp_home, "%s", hostfs_temp_dir("sereplay-"));
	atexit(session_end);	/* where main gives up before the game starts */
	hostfs_join(dst, sizeof dst, temp_home, "SAVEGAME");
	if (!temp_home[0] || hostfs_copy_tree(src, dst) != 0) {
		plat_log("cannot copy the recording's saved game to %s", dst);
		return 0;
	}
	hostfs_join(src, sizeof src, replay_dir, DELETED_LIST);
	hostfs_join(dst, sizeof dst, temp_home, DELETED_LIST);
	if (hostfs_exists(src))
		hostfs_copy_file(src, dst);
	*n_args = 0;
	hostfs_join(src, sizeof src, replay_dir, "args.txt");
	if ((f = fopen(src, "r")) != 0) {
		if (fgets(line, sizeof line, f))
			for (p = strtok(line, " \r\n"); p && *n_args < 6; p = strtok(0, " \r\n"))
				argv[(*n_args)++] = p;
		fclose(f);
	}
	*args = argv;
	*home = temp_home;
	plat_log("replaying %s", replay_dir);
	return file;
}

void session_end(void)
{
	if (!temp_home[0])
		return;
	if (took_over) {
		const char *kept = back_up(temp_home, "takeover-");
		if (!kept) {
			plat_log("the saved game after the take-over could not be kept in backups/: it is in %s", temp_home);
			temp_home[0] = 0;
			return;
		}
		plat_log("the saved game after the take-over is in %s", kept);
	}
	hostfs_remove_tree(temp_home);
	temp_home[0] = 0;
}

/* ---- overlay.h ---- */
int session_is_replaying(void) { return osi_replaying(); }
int session_is_recording(void) { return bb_recording(); }

const char *session_status(void)
{
	static char buf[64];
	if (took_over)
		return "Took over";
	if (osi_replaying())
		snprintf(buf, sizeof buf, "Replaying %.20s", base_name(replay_dir));
	else if (bb_recording())
		snprintf(buf, sizeof buf, "Recording %.20s", bb_name());
	else
		snprintf(buf, sizeof buf, "Not recording");
	return buf;
}

int session_recordings(char names[][64], int max) { return bb_list(names, max); }

/* this session ends as at the game's exit, and the port starts again */
static void restart(const char *opt, const char *val)
{
	bb_close(0);
	journey_end(0);
	session_end();
	bb_restart(opt, val);
}

void session_play_recording(const char *name)
{
	char arg[64];
	snprintf(arg, sizeof arg, "%s", name);
	restart("--replay", arg);
}

/* replay.c reads the world from its next hook call on, and the clock goes on from the replay's */
void session_take_over(void)
{
	if (!osi_replaying() || !rp_take_over())
		return;
	osi_set_replay(0);
	journey_end(0);		/* what follows is not the recording's */
	session_left_replay();
	took_over = 1;
}

int session_replay_speed(void) { return osi_replay_speed(); }
void session_set_replay_speed(int speed) { osi_set_replay_speed(speed); }

/* a row of the settings screen changed: the window, the sound effects and the music follow at once.
 * The window is the settings' from then on, not the command line's (--scale, --fullscreen, ...) */
void session_apply_settings(void)
{
	PlatConfig c;
	memset(&c, 0, sizeof c);
	c.scale = settings.scale;
	c.fullscreen = settings.fullscreen;
	c.aspect = settings.aspect;
	c.integer_scale = settings.integer_scale;
	c.audio = 1;
	c.volume = settings.sound ? settings.volume : 0;
	c.title = rt_game.title;
	plat_apply_config(&c);
	session_apply_music();
	osi_set_map_limit(settings.map_limit);
}

void session_apply_music(void)
{
	strax_set_volume(settings.music ? settings.music_volume : 0);
}

int session_can_start_new_game(void) { return !osi_replaying() && !took_over; }

/* The home's saved game is moved to backups/, so the game folder's own, as installed, shows
 * through, and the port starts again from the title */
void session_new_game(void)
{
	char src[1200];
	const char *kept;
	kept = back_up(bb_home(), "");
	if (!kept) {
		plat_message("The saved game could not be copied to backups/ in the home folder: no new game.");
		return;
	}
	if (savegame_of(src, sizeof src, bb_home()))
		hostfs_remove_tree(src);
	hostfs_join(src, sizeof src, bb_home(), DELETED_LIST);
	if (hostfs_exists(src))
		remove(src);
	savekeep_forget();
	plat_log("new game: the saved game before it is in %s", kept);
	restart("--menu", 0);	/* the title, also with "Main menu at start" off */
}

/* the backup of the save before (runtime/sys/savekeep.c), then the game again from it: what is in
 * memory belongs to the saved game that was put away */
void session_previous_save(void)
{
	if (savekeep_restore() != 0) {
		plat_message("The save before could not be put back: see seport.log in the home folder. Your saved game is as it was.");
		return;
	}
	restart("--game", 0);
}
