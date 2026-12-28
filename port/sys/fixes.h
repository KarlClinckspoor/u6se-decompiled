/* The fixes of the original's faults and the enhancements (runtime/sys/rtfixes.h): Savage
 * Empire's bits, in the order of fixes.c's table. Each is off unless the player turns it on
 * (--fixes, or fixes= in seport.cfg; the settings screen's Fixes tab); off, the port plays exactly
 * as DOS does: the game's code tests them only in port-only lines (SRC/seport.h's SE_FIX, under
 * !__TURBOC__), so the DOS builds never see them. docs/port/FIXES.md.
 *
 * Ultima VI's code review (CR-001 to CR-147) has been checked against this code: docs/port/FIXES.md
 * lists what applies. */
#ifndef PORT_FIXES_H
#define PORT_FIXES_H
#include "rtfixes.h"

enum {
	FIX_TRISTIA_ENDING,     /* SE-001: Tristia's ending after the Avatar spurned Aiela for her */
	FIX_EMS_RELEASE,        /* SE-002: GAME.EXE frees its EMS before running SAVAGE.EXE without a character */
	/* Ultima VI's code review's faults that Savage Empire's code still has */
	FIX_EXPLOSIVE_FUSE,     /* SE-003 (U6 CR-004): the fuse blows up only a lit grenade or device */
	FIX_INVENTORY_SCROLL,   /* SE-004 (U6 CR-002): the inventory's scroll stops at the list's end */
	FIX_WEIGHT_255,         /* SE-005 (U6 CR-014): only a type weighing 255 is immovable */
	FIX_DISMISS_ACTIVE,     /* SE-006 (U6 CR-017): the member whose turn it is keeps it */
	FIX_ARCHER_AMMO,        /* SE-007 (U6 CR-013): an NPC passes over a weapon it cannot fire */
	FIX_FULL_OBJECT_TABLE,  /* SE-008 (U6 CR-007): what does not fit as a block loads stays in its file */
	FIX_ORCHID_XP,          /* SE-009: a hit on an orchid that lives on gives no experience */
	FIX_MENU_MUSIC,         /* SE-010: SAVAGE.EXE's menu and ending play their song */
	FIX_FISHING_WATER,      /* SE-011 (U6 CR-057): the fishing pole looks at all eight neighbours */
	FIX_CONTAINER_SPILL,    /* SE-012 (Martian Dreams' MD-003): a deleted container spills all it held */
	FIX_SHOP_WRAP,          /* SE-013 (Martian Dreams' MD-006): trade counts and prices do not wrap */
	FIX_COUNT,
	/* the enhancements: changes to what the original does by design (--enhance, enhance= in
	 * seport.cfg), off by default like the fixes, recorded and replayed the same way. All but
	 * click-use are Ultima VI's. A recording names the flags it was played with, so new behaviour
	 * gets a new name: changing what an old one does would break the recordings made with it */
	ENH_GROUPED_FINDS = FIX_COUNT,  /* a search lists identical items once: "knives (3x)" */
	ENH_LOOK_TILE,          /* Look: every object on the tile, repeats grouped */
	ENH_GET_LIST,           /* Get: the arrow keys choose among a tile's objects */
	ENH_GET_TO_BAG,         /* Get puts the item in the container shown in the inventory */
	ENH_BUMP_DOORS,         /* walking into a door opens it */
	ENH_CLICK_USE,          /* an item that cannot be readied is used when it is clicked */
	FLAG_COUNT
};

#endif
