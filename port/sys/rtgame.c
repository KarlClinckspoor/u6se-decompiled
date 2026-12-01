/* The Savage Empire's names for the shared runtime (runtime/include/rtgame.h). */
#include "rtgame.h"

const RtGame rt_game = {
	"se",                                   /* name */
	"The Savage Empire",                    /* title */
	"seport",                               /* pref_dir */
	"seport.cfg",                           /* cfg_file */
	"The Savage Empire port settings (F11 in the game)",    /* cfg_heading */
	"SE_DEBUG",                             /* env_debug */
	"Savage Empire port: settings",         /* settings_title */
	"Your copy of The Savage Empire. Change it with --data PATH (next start).",    /* folder_help */
	"Starts with SAVAGE.EXE: the title, the main menu and the introduction; off goes straight "
		"to the game when there is a character. Next start.",   /* start_menu_help */
	"docs/port/FIXES.md",                   /* fixes_doc */
};
