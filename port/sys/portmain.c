/* replaces C0M.OBJ's start-up: the port's main (Ultima VI's port/sys/portmain.c is the model). It
 * finds the game, sets up the files and replay.c's mode, opens the window and runs GAME.EXE's own
 * main (renamed game_main by compat.h).
 *
 *   se [--data DIR] [--home DIR] [--record DIR] [--dos-replay FILE] [--hidden] [--scale N]
 *      [--fullscreen] [--no-aspect] [--no-integer] [--no-audio] [--screenshot FILE] [--run-ms N]
 *      [--keys SCRIPT] [--cpuspeed N] [--game] [--game-args ARGS] [--game-arg ARG] [--date DATE]
 *      [--no-recording] [--journey FILE] [--help]
 *
 * It starts with SAVAGE.EXE (port/savage: the title, the menu, character creation, the ending),
 * which runs GAME.EXE, as in DOS. Each GAME.EXE session is recorded (the black box,
 * port/sys/blackbox.c). */
#include "dosfs.h"
#include "dosmem.h"
#include "dosint.h"
#include "osi.h"
#include "fixes.h"
#include "rtfixes.h"
#include "plat.h"
#include "hostfs.h"
#include "overlay.h"
#include "savekeep.h"
#include "settings.h"
#include "gfx/mcga.h"
#include "video.h"
#include "blackbox.h"
#include "jrnfile.h"
#include "session.h"

#include <setjmp.h>
#ifdef _WIN32
#include <windows.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int game_main(int argc, char **argv);
void se_rp_set_off(void);
void se_rp_set_record(const char *dir);
void se_rp_set_replay(const char *file, const char *out_dir);
void se_rp_set_watch(const char *file, const char *out_dir);
void se_rp_set_blackbox(const char *file);

static uint8_t font[2048];
static const char *screenshot_path;
static int hidden;
static uint32_t run_ms;	/* --run-ms: end the session after this long (tests) */
static int replaying;	/* --dos-replay, until something other than the recording's end stops it */
static char game_home[1100];
void port_exit(int code);

/* the folder the game's writes go to and its reads look in first (rpport.c's files too) */
const char *se_game_home(void)
{
	return game_home;
}

/* files that mark the game folder */
static const char *const marks[] = {"MAPTILES.VGA", "SAVAGE.PAL", "BASETILE", "OBJTILES.VGA", "SYSTEM.LZC", 0};

static int is_game_folder(const char *dir)
{
	int i;
	if (!dir || !dir[0] || !hostfs_is_dir(dir))
		return 0;
	if (dosfs_init(dir, plat_home_dir()) != 0)
		return 0;
	for (i = 0; marks[i]; i++)
		if (!dosfs_exists(marks[i]))
			return 0;
	return 1;
}

static const char *find_game(const char *given)
{
	static const char *const guesses[] = {
		".", "SAVAGE", "gamedata/SAVAGE", "gamedata", "..", "../gamedata/SAVAGE",
#ifdef _WIN32
		"C:\\GOG Games\\Worlds of Ultima - The Savage Empire\\SAVAGE",
		"C:\\Program Files (x86)\\GOG Galaxy\\Games\\Worlds of Ultima - The Savage Empire\\SAVAGE",
#endif
		0};
	static char buf[1100];
	const char *env = getenv("SE_DATA");
	int i;
	if (given)
		return is_game_folder(given) ? given : 0;
	if (env && is_game_folder(env))
		return env;
	if (settings.data[0] && is_game_folder(settings.data))
		return settings.data;
	for (i = 0; guesses[i]; i++)
		if (is_game_folder(guesses[i]))
			return guesses[i];
	for (i = 0; guesses[i]; i++) {
		hostfs_join(buf, sizeof buf, plat_base_dir(), guesses[i]);
		if (is_game_folder(buf))
			return buf;
	}
	return 0;
}

/* The two programs in one process, as DOS runs them one after the other: SAVAGE.EXE (port/savage,
 * its names S_*) runs GAME.EXE (StartGame's execv); GAME.EXE runs SAVAGE.EXE without a character
 * (main.c) and for the ending (objcmd.c's Cutscene5). An exec jumps back to main, which runs the
 * program asked for, from a fresh DOS arena, with its command line. A recording or a replay is
 * GAME.EXE's alone: an exec ends it. */
enum { PROG_SAVAGE, PROG_GAME };
int S_main(int argc, char **argv);
static jmp_buf prog_jmp;
static int next_prog = -1;
static int next_argc;
static char next_args[8][128];
static char *next_argv[9];
static int session_only_game;          /* --dos-replay, --record: GAME.EXE alone */
static int exit_on_exec;               /* --exit-on-exec: an exec ends the run (tests) */
static int exec_limit, exec_count;     /* --exec-limit N: the Nth exec ends the run (tests) */
void kbd_set_feed(const char *script); /* runtime/wou/kbd.c: KEYFEED's mode bios (GAME's KBD_GetKey) */
void s_set_feed(const char *script);   /* port/savage/srun.c: its mode dos (SAVAGE's kbhit, getch) */
void s_set_dump(const char *path);     /* port/savage/srun.c: the screen at each fed key */

/* Each program starts with its data as DOS loads it, as it was before the first program ran:
 * GAME.EXE's whole DGROUP (port/game/rpport.c's se_dg_keep, over the replay dumps' table: its
 * initialised data, its BSS and the shared library's), SAVAGE.EXE's own variables (skeep.c, from
 * port/tools/gen_savage.py), both BSS blocks zeroed (C0's start-up), the shared library's module
 * data (music.c, LZC.C, HEAP.C) and the port's C of its assembly (ems.c, pit.c, dosfile.c).
 * 0 keeps that data at the start, 1 gives it back at an exec.
 * What stands for the machine stays as the program before left it: the EMM's pages, the interrupt
 * vectors, the AdLib chip, the files (DOS closes a program's files: SAVAGE.EXE closes its own). */
extern uint8_t se_bss[], s_bss[];
extern const unsigned se_bss_size, s_bss_size;
void music_program_data(int restore);
void lzc_program_data(int restore);
void heap_program_data(int restore);
void ems_program_reset(void);
void pit_program_reset(void);
void dosfile_program_reset(void);

void se_dg_keep(int restore);          /* port/game/rpport.c: GAME.EXE's DGROUP (its whole table) */
void s_program_data(int restore);      /* port/savage/skeep.c: SAVAGE.EXE's own variables */

static void program_data(int restore)
{
	se_dg_keep(restore);
	s_program_data(restore);
	music_program_data(restore);
	lzc_program_data(restore);
	heap_program_data(restore);
	if (restore) {
		memset(se_bss, 0, se_bss_size);
		memset(s_bss, 0, s_bss_size);
		ems_program_reset();
		pit_program_reset();
		dosfile_program_reset();
	}
}

static int is_prog(const char *path, const char *name)
{
	const char *b = path, *p;
	for (p = path; *p; p++)
		if (*p == '\\' || *p == '/' || *p == ':')
			b = p + 1;
	for (; *b && *name; b++, name++)
		if ((*b >= 'a' && *b <= 'z' ? *b - 32 : *b) != (*name >= 'a' && *name <= 'z' ? *name - 32 : *name))
			return 0;
	return *b == 0 && *name == 0;
}

static void on_exec(const char *path, int argc, const char *const *argv)
{
	int i, prog;

	if (is_prog(path, "GAME.EXE"))
		prog = PROG_GAME;
	else if (is_prog(path, "SAVAGE.EXE"))
		prog = PROG_SAVAGE;
	else {
		plat_log("the game asked to run %s, which the port does not have: it fails as in DOS", path);
		return;
	}
	if (exec_limit && ++exec_count >= exec_limit) {
		plat_log("exec %d: %s, the run ends (--exec-limit)", exec_count, prog == PROG_GAME ? "GAME.EXE" : "SAVAGE.EXE");
		port_exit(0);
	}
	if (session_only_game || exit_on_exec) {
		plat_log("the game asked to run %s: a recording or a replay ends there", path);
		port_exit(0);
	}
	/* the black box: GAME.EXE's session ends here; a GAME.EXE to come is recorded by a new
	 * process (port/sys/blackbox.c) */
	bb_close(0);
	journey_end(0);
	if (prog == PROG_GAME && bb_enabled())
		bb_restart_game(argc, (char **)argv);
	/* argv: execl's arg0 or execv's argv[0] (the caller's name: DOS gives the program its own
	 * path as argv[0] anyway), then the arguments */
	{
		/* through a copy: SAVAGE.EXE's execv passes its own argv, which is next_argv */
		static char tmp[8][128];
		int n = 1;
		for (i = 1; i < argc && i < 8 && argv[i]; i++, n++)
			snprintf(tmp[i], sizeof tmp[i], "%s", argv[i]);
		snprintf(next_args[0], sizeof next_args[0], "%s", prog == PROG_GAME ? "GAME.EXE" : "SAVAGE.EXE");
		next_argv[0] = next_args[0];
		for (i = 1; i < n; i++) {
			memcpy(next_args[i], tmp[i], sizeof next_args[i]);
			next_argv[i] = next_args[i];
		}
		next_argc = n;
		next_argv[next_argc] = 0;
	}
	next_prog = prog;
	longjmp(prog_jmp, 1);
}

static void write_screenshot(const char *path)
{
	/* a 320x200 8-bit BMP of what is on the screen */
	static uint8_t px[320 * 200], pal[768];
	FILE *f;
	uint8_t hdr[54 + 1024];
	int y, i;
	uint32_t size = 54 + 1024 + 320 * 200;
	if (plat_video_capture(px, pal) != 0 || !(f = fopen(path, "wb")))
		return;
	memset(hdr, 0, sizeof hdr);
	hdr[0] = 'B'; hdr[1] = 'M';
	hdr[2] = (uint8_t)size; hdr[3] = (uint8_t)(size >> 8); hdr[4] = (uint8_t)(size >> 16);
	hdr[10] = (uint8_t)(54 + 1024); hdr[11] = (uint8_t)((54 + 1024) >> 8);
	hdr[14] = 40; hdr[18] = 0x40; hdr[19] = 1; hdr[22] = 200; hdr[26] = 1; hdr[28] = 8;
	hdr[47] = 1;	/* 256 colours */
	for (i = 0; i < 256; i++) {
		hdr[54 + i * 4 + 2] = (uint8_t)(pal[i * 3] << 2 | pal[i * 3] >> 4);
		hdr[54 + i * 4 + 1] = (uint8_t)(pal[i * 3 + 1] << 2 | pal[i * 3 + 1] >> 4);
		hdr[54 + i * 4 + 0] = (uint8_t)(pal[i * 3 + 2] << 2 | pal[i * 3 + 2] >> 4);
	}
	fwrite(hdr, 1, sizeof hdr, f);
	for (y = 199; y >= 0; y--)
		fwrite(px + y * 320, 1, 320, f);
	fclose(f);
}

/* Called by the game's exit (compat.h renames exit to port_exit), and by replay.c's at the end of
 * a replay or a --record session. A replay that left its recording's Hero's journey exits with 3. */
void port_exit(int code)
{
	bb_close(0);
	if (journey_end(replaying) && !code)
		code = 3;
	if (screenshot_path)
		write_screenshot(screenshot_path);
	video_pump();	/* the frames up to the end */
	video_close();
	session_end();
	plat_shutdown();
	exit(code);
}

/* --keys "MS:KEY MS:KEY ...": keys typed at those times (tests), each one once the game has taken
 * the one before (KBD_GetKey(1) keeps only the last key). KEY: a character, or up down left right
 * enter esc space bksp tab, f1..f12, ^x for Ctrl+x. */
static const char *key_script;
static const char scan_row[] = "1234567890-=\0\0qwertyuiop[]\0\0asdfghjkl;'`\0\\zxcvbnm,./";

static uint16_t bios_word(const char *k, size_t n)
{
	static const struct { const char *name; uint16_t w; } named[] = {
		{"up", 0x4800}, {"down", 0x5000}, {"left", 0x4B00}, {"right", 0x4D00},
		{"enter", 0x1C0D}, {"esc", 0x011B}, {"space", 0x3920}, {"bksp", 0x0E08}, {"tab", 0x0F09},
		{0, 0}};
	int i;
	if (n == 1) {
		char c = *k, lc = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
		for (i = 0; i < (int)sizeof scan_row - 1; i++)
			if (scan_row[i] && scan_row[i] == lc)
				return (uint16_t)((i + 2) << 8 | (unsigned char)c);
		return (unsigned char)c;
	}
	for (i = 0; named[i].name; i++)
		if (strlen(named[i].name) == n && !strncmp(named[i].name, k, n))
			return named[i].w;
	if (n == 2 && k[0] == '^') {
		uint16_t w = bios_word(k + 1, 1);
		return (uint16_t)((w & 0xff00) | ((w & 0x1f)));
	}
	if (n >= 2 && (k[0] == 'f' || k[0] == 'F')) {
		int f = atoi(k + 1);
		if (f >= 1 && f <= 10)
			return (uint16_t)((0x3A + f) << 8);
		if (f == 11 || f == 12)
			return (uint16_t)((0x57 + f - 11) << 8);
	}
	return 0;
}

static void run_key_script(void)
{
	while (key_script && *key_script) {
		const char *p = key_script, *colon, *end;
		unsigned long at;
		while (*p == ' ')
			p++;
		if (!*p) {
			key_script = 0;
			return;
		}
		at = strtoul(p, 0, 10);
		if (plat_real_ms() < at || plat_key_available())
			return;
		colon = strchr(p, ':');
		if (!colon) {
			key_script = 0;
			return;
		}
		end = strchr(colon + 1, ' ');
		if (!end)
			end = colon + 1 + strlen(colon + 1);
		plat_push_key(bios_word(colon + 1, (size_t)(end - colon - 1)));
		key_script = end;
	}
}

#ifdef _WIN32
/* a crash on Windows: the exception, its address and the return addresses on the stack, as offsets
 * into se.exe, in seport.log (addr2line -f -e se.exe 0xOFFSET names them) */
static LONG WINAPI on_crash(EXCEPTION_POINTERS *e)
{
	uintptr_t base = (uintptr_t)GetModuleHandleA(0), lo, hi;
	IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
	int i, n = 0;

	lo = base;
	hi = base + nt->OptionalHeader.SizeOfImage;
	plat_log("crash: exception %08lX at %p (se.exe at %p)", (unsigned long)e->ExceptionRecord->ExceptionCode,
		e->ExceptionRecord->ExceptionAddress, (void *)base);
#ifdef _WIN64
	{
		/* the words on the crashed stack that point into se.exe: its return addresses (and some
		 * stale ones) */
		uintptr_t *sp = (uintptr_t *)e->ContextRecord->Rsp;
		plat_log("crash: rip se.exe+0x%llx", (unsigned long long)(e->ContextRecord->Rip - base));
		for (i = 0; i < 512 && n < 24; i++)
			if (sp[i] >= lo && sp[i] < hi) {
				plat_log("crash:   [rsp+%x] se.exe+0x%llx", i * 8, (unsigned long long)(sp[i] - base));
				n++;
			}
	}
#endif
	return EXCEPTION_CONTINUE_SEARCH;
}
#endif

static void usage(void)
{
	printf("The Savage Empire, native port\n\n"
		"  --data DIR          the game folder (remembered)\n"
		"  --home DIR          where settings and saved games go (the game runs there)\n"
		"  --record DIR        record this session into DIR, with the dumps; F9 ends it (tests)\n"
		"  --dos-replay FILE   replay a RECORD.OUT (of the replay DOS build, or the port's) from the\n"
		"                      saved game in --home, writing STATE.OUT there (tests)\n"
		"  --replay NAME       watch a recording: a folder of recordings/ in the home folder, or a\n"
		"                      path (also the settings screen's Replay tab); your own saved game\n"
		"                      is not touched\n"
		"  --no-recording      no black box recording this time (each GAME.EXE session goes\n"
		"                      to recordings/ in the home folder, all kept with the Hero's\n"
		"                      journey on, else the newest five)\n"
		"  --journey FILE      write the Hero's journey (where the party is on every turn) to FILE,\n"
		"                      of a replay too: --home HOME --dos-replay REC --hidden --journey FILE\n"
		"  --recording         the black box even with the test options (--feed, --feed-dos, ...)\n"
		"  --hidden            no window (replays, tests)\n"
		"  --screenshot FILE   write the screen as a BMP when the game ends\n"
		"  --video FILE        the session as a video (ffmpeg, or SE_FFMPEG), at the game's pace\n"
		"  --run-ms N          end the session after N ms (tests)\n"
		"  --keys SCRIPT       type keys at given times (tests): \"1500:up 2000:a\"\n"
		"  --speed N           of a replay: 1, 2, 4, 8 times the game's pace, or 0 for as fast as\n"
		"                      possible (--replay starts at 1, --dos-replay at 0)\n"
		"  --cpuspeed N        CpuSpeed, the delay loop's calibration (tests: DOS's under DOSBox-X)\n"
		"  --game              start with GAME.EXE (a saved game with a character), not SAVAGE.EXE\n"
		"  --menu              start with SAVAGE.EXE, the title and the main menu, also with the\n"
		"                      setting \"Main menu at start\" off\n"
		"  --settings          open the settings screen before the game starts\n"
		"  --fixes LIST        fix the original game's faults: all, none, or names (--fixes list);\n"
		"                      off by default (fixes= in seport.cfg, or the settings screen)\n"
		"  --enhance LIST      changes to the original's design: all, none, or names (--enhance\n"
		"                      list); off by default (enhance= in seport.cfg, or the settings)\n"
		"  --feed SCRIPT       keys typed at GAME.EXE's polls, KEYFEED's mode bios: \"GAP:AX ...\" (tests)\n"
		"  --feed-dos SCRIPT   keys typed at SAVAGE.EXE's polls, its mode dos: \"GAP:BYTE ...\" (tests)\n"
		"  --exit-on-exec      end the run where one program would run the other (tests)\n"
		"  --exec-limit N      end the run at the Nth time one program runs the other (tests)\n"
		"  --dump-screens FILE the screen and DAC at each key of --feed-dos, appended to FILE (tests)\n"
		"  --game-args ARGS    the first program's command line (GAME.EXE's in tests: a recording's;\n"
		"                      N, no music card; SAVAGE.EXE's: X, no introduction)\n"
		"  --game-arg ARG      one argument of the first program, after --game-args's; again for\n"
		"                      more (a black box recording's args.txt)\n"
		"  --date DATE         a fixed clock, \"YYYY-MM-DD[ HH:MM[:SS[.hh]]]\" (time 12:00 if left out);\n"
		"                      it seeds the random generator: \"1990-01-01\" is the DOS recordings'\n"
		"  --scale N, --fullscreen, --no-aspect, --no-integer, --no-audio\n"
		"F11 opens the settings screen in the game.\n");
}

static void pump_hook_chain(void);
static void overlay_idle(void);

int main(int argc, char **argv)
{
	const char *data = 0, *home = 0, *record = 0, *dos_replay = 0, *watch = 0;
	int audio = 1, i;
	int scale = 0, fullscreen = -1, aspect = -1, integer = -1;
	PlatConfig cfg;
	const char *game;
	char *gargv[3];
	char *game_args = 0;
	const char *game_arg[6];
	int n_game_arg = 0, recording = -1, test_run = 0, speed = -1;
	int start_game = 0, start_menu = 0, settings_now = 0, restarted = 0;
	const char *fixes_opt = 0, *enhance_opt = 0, *video_path = 0, *journey = 0;

	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
#define ARG (i + 1 < argc ? argv[++i] : (usage(), exit(2), (char *)0))
		if (!strcmp(a, "--data")) data = ARG;
		else if (!strcmp(a, "--home")) home = ARG;
		else if (!strcmp(a, "--record")) record = ARG;
		else if (!strcmp(a, "--dos-replay")) dos_replay = ARG;
		else if (!strcmp(a, "--replay")) watch = ARG;
		else if (!strcmp(a, "--journey")) journey = ARG;
		else if (!strcmp(a, "--hidden")) hidden = 1;
		else if (!strcmp(a, "--screenshot")) screenshot_path = ARG;
		else if (!strcmp(a, "--video")) video_path = ARG;
		else if (!strcmp(a, "--scale")) scale = atoi(ARG);
		else if (!strcmp(a, "--fullscreen")) fullscreen = 1;
		else if (!strcmp(a, "--no-aspect")) aspect = 0;
		else if (!strcmp(a, "--no-integer")) integer = 0;
		else if (!strcmp(a, "--no-audio")) audio = 0;
		else if (!strcmp(a, "--keys")) key_script = ARG;
		else if (!strcmp(a, "--speed")) speed = atoi(ARG);
		else if (!strcmp(a, "--cpuspeed")) osi_cpu_speed = (uint16_t)strtoul(ARG, 0, 0);
		else if (!strcmp(a, "--run-ms")) run_ms = (uint32_t)atol(ARG);
		else if (!strcmp(a, "--game-args")) game_args = ARG;
		else if (!strcmp(a, "--game-arg")) {
			const char *v = ARG;
			if (n_game_arg < 6)
				game_arg[n_game_arg++] = v;
		}
		else if (!strcmp(a, "--no-recording")) recording = 0;
		else if (!strcmp(a, "--recording")) recording = 1;
		else if (!strcmp(a, "--game")) start_game = 1;
		else if (!strcmp(a, "--menu")) start_menu = 1;
		else if (!strcmp(a, "--settings")) settings_now = 1;
		else if (!strcmp(a, "--restarted")) restarted = 1;	/* the port's own (blackbox.c) */
		else if (!strcmp(a, "--fixes") || !strcmp(a, "--enhance")) {
			int kind = !strcmp(a, "--fixes") ? KIND_FIX : KIND_ENHANCE;
			const char *v = ARG;
			if (!strcmp(v, "list")) {
				fixes_list(stdout, kind);
				return 0;
			}
			if (kind == KIND_FIX)
				fixes_opt = v;
			else
				enhance_opt = v;
		}
		else if (!strcmp(a, "--feed")) { kbd_set_feed(ARG); test_run = 1; }
		else if (!strcmp(a, "--feed-dos")) { s_set_feed(ARG); test_run = 1; }
		else if (!strcmp(a, "--exit-on-exec")) { exit_on_exec = 1; test_run = 1; }
		else if (!strcmp(a, "--exec-limit")) { exec_limit = atoi(ARG); test_run = 1; }
		else if (!strcmp(a, "--dump-screens")) { s_set_dump(ARG); test_run = 1; }
		else if (!strcmp(a, "--date")) {
			const char *d = ARG;
			if (dos_set_fixed_clock(d) != 0) { fprintf(stderr, "--date: not a date: %s\n", d); return 2; }
		}
		else if (!strcmp(a, "--help") || !strcmp(a, "-h")) { usage(); return 0; }
		else { fprintf(stderr, "unknown option %s\n", a); usage(); return 2; }
#undef ARG
	}

#ifdef _WIN32
	SetUnhandledExceptionFilter(on_crash);
#endif
	se_rp_set_off();
	settings_defaults();
	snprintf(game_home, sizeof game_home, "%s", home ? home : plat_home_dir());
	hostfs_mkdirs(game_home);
	settings_load(game_home);
	/* the black box: the player's sessions, not the tests' or a replay's */
	bb_init(!record && !dos_replay && !watch && (recording == 1 || (!test_run && (recording < 0 ? settings.recording : recording))),
		game_home, argc, argv, se_rp_set_blackbox);
	{
		char logp[1100];
		hostfs_join(logp, sizeof logp, game_home, "seport.log");
		plat_log_to(logp);
	}
	if (watch) {	/* a replay like --dos-replay's, in a temporary home, without the dumps */
		const char *temp, **args;
		int n;
		dos_replay = session_begin_replay(watch, &temp, &args, &n);
		if (!dos_replay)
			return 2;
		snprintf(game_home, sizeof game_home, "%s", temp);
		for (i = 0; i < n && n_game_arg < 6; i++)
			game_arg[n_game_arg++] = args[i];
	}
	memset(&cfg, 0, sizeof cfg);
	cfg.scale = scale ? scale : settings.scale;
	cfg.fullscreen = fullscreen >= 0 ? fullscreen : settings.fullscreen;
	cfg.aspect = aspect >= 0 ? aspect : settings.aspect;
	cfg.integer_scale = integer >= 0 ? integer : settings.integer_scale;
	cfg.audio = audio && !hidden && !video_path;	/* --video renders the music itself (video.c) */
	cfg.volume = settings.sound ? settings.volume : 0;
	cfg.hidden = hidden;
	cfg.title = "The Savage Empire";
	if (plat_init(&cfg) != 0)
		return 1;

	game = find_game(data);
#ifdef _WIN32
	if (!game && !hidden) {
		/* a folder picker (Windows; SDL2 has none elsewhere), as Ultima VI's port */
		const char *pick;
		plat_message(data ? "The Savage Empire's files are not in the folder given with --data. Choose the "
			"folder of your Savage Empire (the one with GAME.EXE, MAPTILES.VGA, SAVAGE.PAL, ...)."
			: "Choose the folder of your Savage Empire (the one with GAME.EXE, MAPTILES.VGA, SAVAGE.PAL, ...).");
		pick = plat_choose_folder("The folder of The Savage Empire");
		if (pick && is_game_folder(pick)) {
			game = pick;
			data = pick;
		}
	}
#endif
	if (!game) {
		plat_message("The Savage Empire's files were not found. Start the port with --data <the game "
			"folder> (the folder with GAME.EXE, MAPTILES.VGA, SAVAGE.PAL, ...).");
		plat_shutdown();
		return 1;
	}
	if (data || !settings.data[0] || strcmp(settings.data, game)) {
		snprintf(settings.data, sizeof settings.data, "%s", game);
		settings_save();
	}

	{
		/* the fixes and the enhancements (fixes.h): set before the game starts, for the whole
		 * run. A replay's are its recording's (format 5; a DOS recording has none), and --fixes
		 * and --enhance (tests: where no fix is reached the run must stay DOS's); otherwise the
		 * settings' fixes= and enhance=, then the options. replay.c's --record writes them in
		 * the recording */
		uint32_t m = 0;
		if (dos_replay && fixes_from_recording(dos_replay, &m) != 0)
			return 2;
		if ((!dos_replay && (fixes_parse(settings.fixes, &m, KIND_FIX) != 0 ||
				fixes_parse(settings.enhance, &m, KIND_ENHANCE) != 0)) ||
				(fixes_opt && fixes_parse(fixes_opt, &m, KIND_FIX) != 0) ||
				(enhance_opt && fixes_parse(enhance_opt, &m, KIND_ENHANCE) != 0))
			return 2;
		enhance_on = m;
		fixes_log();
	}
	if (dosfs_init(settings.data, game_home) != 0) {
		fprintf(stderr, "cannot use the game folder %s\n", settings.data);
		return 1;
	}
	dosmem_init();
	/* DOS's memory as the replay build sees it under tests/replay/dosbox-x.conf: HEAP_init takes
	 * farcoreleft() whole (recorded, RV_FARCORE; live, DOS's figure for a build of 289664 bytes,
	 * 5A430h), which the port then gives where DOS did (port/game/rpport.c's se_heap_place), and
	 * reads the BIOS's memory size at 0040:0013, 640 KB. */
	dos_farcore_cap = 0x5A430;
	dos_base[0x413] = 0x80;
	dos_base[0x414] = 0x02;
	{
		static uint8_t black[320 * 200], pal[768];
		int k;
		/* until the game sets its palette: a 6x6x6 colour cube, 0 black, for the settings screen
		 * ("Show this at start"), which picks the nearest colours */
		for (k = 0; k < 216; k++) {
			pal[k * 3] = (uint8_t)(k / 36 * 63 / 5);
			pal[k * 3 + 1] = (uint8_t)(k / 6 % 6 * 63 / 5);
			pal[k * 3 + 2] = (uint8_t)(k % 6 * 63 / 5);
		}
		plat_video_source(black, pal);
		overlay_init(font);
	}
	if (!dos_replay && !record)
		savekeep_open(game_home);
	plat_set_pump_hook(pump_hook_chain);
	overlay_set_idle_hook(overlay_idle);
	if (!video_path)	/* --video's music is at full volume, whatever the settings */
		session_apply_music();
	osi_set_map_limit(settings.map_limit);
	/* after a save that was cut short, the screen offers the one before */
	if (!hidden && !dos_replay && !record && !restarted && (overlay_show_backup() || settings_now || settings.settings_at_start))
		overlay_run_modal();

	if (watch)
		se_rp_set_watch(dos_replay, game_home);
	else if (dos_replay)
		se_rp_set_replay(dos_replay, game_home);
	else if (record)
		se_rp_set_record(record);
	osi_set_replay(dos_replay != 0);
	if (dos_replay)
		osi_set_replay_speed(speed >= 0 ? speed : watch ? 1 : 0);
	dos_set_exec_handler(on_exec);
	dos_exit_hook = port_exit;
	if (video_path && video_open(video_path) != 0)
		exit(1);

	/* The first program: SAVAGE.EXE, as in DOS (the title, the menu, character creation; it runs
	 * GAME.EXE), or with --game, and always for a recording or a replay, GAME.EXE. Its command
	 * line: none (CONFIG.SE then picks the cards: VGA, the mouse, AdLib, whose driver is
	 * runtime/wou/strax.c), or --game-args (a replay's: the DOS recording's, rp.py's args.txt; N, no
	 * music card; SAVAGE.EXE's: X, no introduction) */
	session_only_game = dos_replay || record;
	replaying = dos_replay != 0;
	/* "Main menu at start" off: GAME.EXE too, which goes back to SAVAGE.EXE when the saved game has
	 * no character, as in DOS. (--game-args without --game are SAVAGE.EXE's: tests) */
	next_prog = start_game || session_only_game || (!settings.start_menu && !start_menu && !game_args) ?
		PROG_GAME : PROG_SAVAGE;
	snprintf(next_args[0], sizeof next_args[0], "%s", next_prog == PROG_GAME ? "GAME.EXE" : "SAVAGE.EXE");
	next_argv[0] = next_args[0];
	next_argc = 1;
	if (game_args && game_args[0]) {
		snprintf(next_args[1], sizeof next_args[1], "%s", game_args);
		next_argv[next_argc++] = next_args[1];
	}
	for (i = 0; i < n_game_arg && next_argc < 8; i++) {
		snprintf(next_args[next_argc], sizeof next_args[next_argc], "%s", game_arg[i]);
		next_argv[next_argc] = next_args[next_argc];
		next_argc++;
	}
	next_argv[next_argc] = 0;
	(void)gargv;
	if (next_prog == PROG_GAME)
		bb_start(next_argc, next_argv);
	program_data(0);
	if (setjmp(prog_jmp)) {
		/* an exec: the next program from a fresh DOS arena, as DOS loads it */
		dosmem_reset();
		dos_base[0x413] = 0x80;
		dos_base[0x414] = 0x02;
		program_data(1);
	}
	/* farcoreleft() as DOS gives each program: GAME.EXE's 5A430h (measured, see above); SAVAGE.EXE
	 * loads 2CC50h bytes less (both EXE headers: load image 11E70h against 3EAC0h, no extra
	 * paragraphs, the stack at the image's end), so 2CC50h more is free: 87080h */
	dos_farcore_cap = next_prog == PROG_GAME ? 0x5A430 : 0x87080;
	{
		char line[600];
		int k;
		snprintf(line, sizeof line, "running %s", next_argv[0]);
		for (k = 1; k < next_argc; k++)
			snprintf(line + strlen(line), sizeof line - strlen(line), " %s", next_argv[k]);
		plat_log("%s", line);
	}
	if (next_prog == PROG_GAME) {
		if (journey_begin(journey, bb_dir(), dos_replay, argv[0]) != 0)
			port_exit(1);
		port_exit(game_main(next_argc, next_argv));
	}
	port_exit(S_main(next_argc, next_argv));
	return 0;
}

/* "Take over" (session.c): the game is the player's from here, and may run SAVAGE.EXE */
void session_left_replay(void)
{
	replaying = 0;
	session_only_game = 0;
}

/* the overlay's pump hook runs first, then the timer's interrupt (the music, runtime/wou/pit.c), then
 * the test options */
extern void overlay_pump_hook(void);
void wou_timer_pump(void);
const void *mcga_info_ptr(void);       /* port/gfx/mcga.c: the tGr block */
static void stop_here(void)	/* the window closed, or --run-ms: a replay's end is not reached */
{
	replaying = 0;
	port_exit(0);
}

/* while the settings screen is open its loop pumps the platform without the chain below (the pump
 * hook is not re-entered): the test options still run (--keys, --run-ms) */
static void overlay_idle(void)
{
	run_key_script();
	if (run_ms && plat_real_ms() >= run_ms)
		stop_here();
}

static void pump_hook_chain(void)
{
	static int have_font;
	/* the settings screen draws with the game's own 8x8 font, SYSTEM.LZC entry 3 (LZW-packed:
	 * taken once main.c has loaded it, the tGr block's font, 128 characters) */
	if (!have_font) {
		const void *f = ((const struct McgaInfo *)mcga_info_ptr())->font;
		if (f) {
			memcpy(font, f, 1024);
			have_font = 1;
		}
	}
	overlay_pump_hook();
	video_pump();	/* --video, live play */
	wou_timer_pump();
	run_key_script();
	if (run_ms && plat_real_ms() >= run_ms)
		stop_here();
	if (plat_quit_requested())
		stop_here();
}
