/* replaces nothing: the Hero's journey's files (jrnfile.h; Ultima VI's port/sys/session.c is the
 * model). The log itself is port/game/journey.c's. */
#include "jrnfile.h"
#include "hostfs.h"
#include "plat.h"
#include "settings.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

int se_journey_open(const char *write, const char *compare, const char *build);
int se_journey_close(int check);

/* this program's file, or 0 where the system does not say */
static FILE *open_self(const char *argv0)
{
#ifdef _WIN32
	char exe[1100];
	(void)argv0;
	return GetModuleFileNameA(NULL, exe, sizeof exe) ? fopen(exe, "rb") : 0;
#elif defined(__linux__)
	(void)argv0;
	return fopen("/proc/self/exe", "rb");
#else
	return argv0 ? fopen(argv0, "rb") : 0;
#endif
}

/* which build this is, for the journey's header: a hash (FNV-1a, 64 bits) of the program's own
 * file, since a recording is only sure to replay exactly on the build that made it */
static const char *build_id(const char *argv0)
{
	static char id[17];
	static unsigned char buf[65536];
	uint64_t h = 0xcbf29ce484222325ull;
	size_t n, i;
	FILE *f = open_self(argv0);
	if (!f)
		return "unknown";
	while ((n = fread(buf, 1, sizeof buf, f)) > 0)
		for (i = 0; i < n; i++)
			h = (h ^ buf[i]) * 0x100000001b3ull;
	fclose(f);
	snprintf(id, sizeof id, "%08lx%08lx", (unsigned long)(h >> 32), (unsigned long)(h & 0xffffffffu));
	return id;
}

int journey_begin(const char *file, const char *rec_dir, const char *replay, const char *argv0)
{
	static char write[1200], against[1200];
	const char *w = file, *a = 0;
	if (replay) {
		const char *s = strrchr(replay, '/'), *b = strrchr(replay, '\\');
		if (!s || (b && b > s))
			s = b;
		snprintf(against, sizeof against, "%.*s" JOURNEY_FILE, s ? (int)(s + 1 - replay) : 0, replay);
		if (hostfs_exists(against))
			a = against;
	} else if (!w && rec_dir && settings.journey) {
		hostfs_join(write, sizeof write, rec_dir, JOURNEY_FILE);
		w = write;
	}
	if (!w && !a)
		return 0;
	/* a log that cannot be made stops only a run that was asked for one */
	return se_journey_open(w, a, build_id(argv0)) != 0 && file ? -1 : 0;
}

int journey_end(int check) { return se_journey_close(check); }
