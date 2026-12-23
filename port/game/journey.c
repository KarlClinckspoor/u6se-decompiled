/* The Hero's journey: a log of where the party was on every turn, with the events along the way
 * (docs/port/PORT.md, "The Hero's journey"). Ultima VI's port/game/journey.c is the model, and the
 * log has its fields. The game calls se_journey through SRC/hookgame.h's HOOK_JOURNEY, which is
 * nothing in the DOS builds; port/sys/jrnfile.c says where the log goes. Compiled with the game's
 * sources, for the game's own variables.
 *
 * It only reads. Nothing here may change the game, or a replay would leave its recording:
 *   - no random draw (wou_rand_seed reads the generator's state, it draws nothing);
 *   - none of the game's searches: FindLoc, NextLoc, FindInv and NextInv keep their place in
 *     globals that the caller may be using;
 *   - no value read through replay.c's hooks (KEY, RECORDED).
 *
 * The log is JSON, one array a line, after a header that names the fields. Each entry ends with
 * the random generator's state, which every fight, wandering and idle animation moves: two runs
 * with the same entries played the same game. So a replay of a recording that has a log is
 * checked against it, entry by entry, and says where it first differs. */
#include <stdio.h>
#include <string.h>
#pragma pack(1)     /* compat.h's packing, which an Apple header may have reset */
#include "se.h"

uint32_t wou_rand_seed(void);
void plat_log(const char *fmt, ...);

extern unsigned char Time_M, Time_H, Date_D, Date_M;
extern int16 Date_Y;
extern unsigned char Active;            /* the member who leads; PartySize aboard a vehicle */
extern int16 MapX, MapY, MapZ;
extern char InCombat;
extern char SoloMember;                 /* -1: party mode */
extern unsigned char D_4EDA[];          /* Party */
extern struct coord D_78E4[];           /* ObjPos */
extern unsigned char D_9CF6;            /* PartySize */
extern uint16 D_9CFA[];                 /* ObjShapeType */

#define GetType(i) (D_9CFA[i] & 0x3ff)
#define GetX(i) ((*(int16 *)&(D_78E4[i].raw[0])) & 0x3ff)
#define GetY(i) (((*(int16 *)&(D_78E4[i].raw[1])) >> 2) & 0x3ff)
#define GetZ(i) (D_78E4[i].raw[2] >> 4)

static const char *const names[] = {	/* hookgame.h's JRN_ values */
	"start", "turn", "save", "restore", "teleport", "level", "death", "resurrect", "ending", "new"
};

static FILE *out, *against;
static char out_name[1200];
static char header[200];
static int begun, differs, ended;       /* ended: the replay is past the recording's log */
static int fresh;                       /* JRN_NEW came: the next start is a new game's */
static int saved;                       /* the last entry is a save */
static unsigned long turn, entries;     /* entries: those checked against it */

/* WRITE: the log to make, or 0. COMPARE: the log of the recording being replayed, or 0.
 * BUILD: this program's identity, for the header. -1 if WRITE cannot be made */
int se_journey_open(const char *write, const char *compare, const char *build)
{
	snprintf(header, sizeof header, "{\"journey\":1,\"game\":\"se\",\"build\":\"%s\",\"fields\":"
		"[\"turn\",\"event\",\"x\",\"y\",\"z\",\"time\",\"type\",\"party\",\"rng\"]}\n", build);
	begun = differs = ended = fresh = saved = 0;
	turn = entries = 0;
	against = compare ? fopen(compare, "rb") : 0;
	if (write) {
		FILE *f = fopen(write, "rb");
		if (f) {	/* never over another log: it may be the recording's only one */
			fclose(f);
			plat_log("journey: %s exists already; not overwritten", write);
			return -1;
		}
		out = fopen(write, "wb");
		if (!out) {
			plat_log("journey: cannot write %s", write);
			return -1;
		}
		snprintf(out_name, sizeof out_name, "%s", write);
	}
	return 0;
}

/* a line written at once, so that a crash loses nothing */
static void put_line(const char *s)
{
	if (out) {
		fputs(s, out);
		fflush(out);
	}
}

static void begin(void)
{
	char line[256];
	begun = 1;
	put_line(header);
	if (against && (!fgets(line, sizeof line, against) || strncmp(line, "{\"journey\":1,", 13))) {
		plat_log("journey: the recording's log is not one this build reads; the replay is not checked");
		fclose(against);
		against = 0;
	} else if (against && strcmp(line, header))
		plat_log("journey: the recording was made by another build of the port");
}

/* the object the party is where: the vehicle (Party[PartySize], actor 0); in combat, where the
 * control passes from member to member, the Avatar's place in the party; otherwise the member the
 * player leads with */
static int leader(void)
{
	int a = Active;
	if (a > D_9CF6)
		a = 0;
	if (InCombat && SoloMember < 0 && a != D_9CF6)
		a = 0;
	return D_4EDA[a];
}

void se_journey(int event)
{
	char s[160], rec[256];
	int o, x, y, z;
	if (!out && !against)
		return;
	if (event == JRN_NEW) {
		fresh = 1;
		return;
	}
	if (event == JRN_START && fresh)
		event = JRN_NEW;
	fresh = 0;
	/* after every save the game loads it again (gameloop.c, Ctrl+S; Ultima VI does not): that is
	 * not the player going back to it, which a turn at least comes before */
	if (event == JRN_RESTORE && saved)
		return;
	saved = event == JRN_SAVE;
	if (!begun)
		begin();
	if (event == JRN_TURN)
		turn++;
	o = leader();
	x = GetX(o);
	y = GetY(o);
	z = GetZ(o);
	if (event == JRN_DEATH) {	/* the fallen Avatar's object need not be on the map: the view's centre */
		x = MapX;
		y = MapY;
		z = MapZ;
	}
	snprintf(s, sizeof s, "[%lu,\"%s\",%d,%d,%d,\"%04u-%02u-%02u %02u:%02u\",%d,%d,%lu]\n", turn, names[event],
		x, y, z, (unsigned)(uint16)Date_Y, (unsigned)Date_M, (unsigned)Date_D,
		(unsigned)Time_H, (unsigned)Time_M, (int)GetType(o), (int)D_9CF6, (unsigned long)wou_rand_seed());
	put_line(s);
	if (against && !differs && !ended) {
		/* the log may end within a turn, where the window was closed or the port crashed; the
		 * replay plays that turn out, up to the first key the recording does not have */
		if (!fgets(rec, sizeof rec, against))
			ended = 1;
		else if (strcmp(rec, s)) {
			differs = 1;
			plat_log("journey: THE REPLAY DIFFERS from its recording at turn %lu\n  recorded %s  replayed %s",
				turn, rec, s);
		} else
			entries++;
	}
}

/* the end of the log. CHECK: the replay came to its end by itself, so the recording's log must
 * end here too. Returns 1 if the replay differed */
int se_journey_close(int check)
{
	char rec[256];
	int r;
	if (against && check && !differs) {
		if (!begun || (!ended && fgets(rec, sizeof rec, against))) {
			differs = 1;
			plat_log("journey: THE REPLAY STOPPED EARLY, after %lu entries of its recording's log", entries);
		} else
			plat_log("journey: the replay matches its recording, %lu entries", entries);
	}
	if (against)
		fclose(against);
	if (out) {
		fclose(out);
		if (!begun)	/* GAME.EXE ended before the game began (no character yet) */
			remove(out_name);
	}
	against = out = 0;
	r = differs;
	differs = 0;
	return r;
}
