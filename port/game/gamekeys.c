/* replaces nothing: when the player's own keys count (runtime/ui/keymap.h): while GameLoop asks for a
 * command. It alone sets AllowMouseMov, and only for that question, not while a command waits for its
 * target (MouseMode). Aiming with Tab is within it (FreeAimMode with a SelectMode), and has its own
 * keys; so have the "more" prompts (CookedInput 0). */
#include "se.h"

/* console.c's, as gameloop.c declares them */
extern unsigned char SelectMode;
extern char FreeAimMode;
extern int16 MouseMode, AllowMouseMov, CookedInput;

int se_command_wait(void)
{
	return AllowMouseMov && MouseMode == 0 && CookedInput && !(FreeAimMode && SelectMode);
}
