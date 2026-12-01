/* The Savage Empire's fixes and enhancements (fixes.h, docs/port/FIXES.md): the table the
 * runtime's parsing reads (runtime/sys/rtfixes.c), in the order of fixes.h's bits. */
#include "fixes.h"

const RtFlag rt_flags[FLAG_COUNT] = {
	{"tristia-ending", "SE-001", "choosing Tristia over Aiela gives Tristia's ending (Aiela's always came)"},
	{"ems-release", "SE-002", "music after creating a character from the game (its expanded memory was never freed)"},
};
const int rt_fix_count = FIX_COUNT, rt_flag_count = FLAG_COUNT;
