/* replaces nothing: when the player's own keys count (runtime/ui/keymap.h): while GameLoop asks for a
 * command. It alone sets AllowMouseMov, and only for that question, not while a command waits for its
 * target (MouseMode). Aiming with Tab is within it (FreeAimMode with a SelectMode), and has its own
 * keys; so have the "more" prompts (CookedInput 0). */
#include "se.h"

/* console.c's, as gameloop.c declares them */
extern unsigned char SelectMode;
extern char FreeAimMode;
extern int16 MouseMode, AllowMouseMov, CookedInput, InputToUpper, PendingCommand;
extern unsigned char IsInConversation;      /* talkdr.c */

int se_command_wait(void)
{
	return AllowMouseMov && MouseMode == 0 && CookedInput && !(FreeAimMode && SelectMode);
}

/* where CON_ReadCommand takes the pending command's letter for <ENTER>: the target question of a
 * command (MouseMode) that the keyboard aims (SelectMode). InputToUpper is 0 while CON_gets reads. */
int se_command_aimed(int key)
{
	(void)key;
	if (!MouseMode || !SelectMode || !CookedInput || !InputToUpper || IsInConversation)
		return 0;
	switch (PendingCommand) {
	case 0x87: return 'A';
	case 0x85: return 'T';
	case 0x86: return 'L';
	case 0x82: return 'G';
	case 0x83: return 'D';
	case 0x81: return 'M';
	case 0x84: return 'U';
	}
	return 0;
}
