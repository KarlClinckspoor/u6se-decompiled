/* The Savage Empire's fixes and enhancements (fixes.h, docs/port/FIXES.md): the table the
 * runtime's parsing reads (runtime/sys/rtfixes.c), in the order of fixes.h's bits. */
#include "fixes.h"

const RtFlag rt_flags[FLAG_COUNT] = {
	{"tristia-ending", "SE-001", "choosing Tristia over Aiela gives Tristia's ending (Aiela's always came)"},
	{"ems-release", "SE-002", "music after creating a character from the game (its expanded memory was never freed)"},
	{"explosive-fuse", "SE-003", "a grenade's or device's fuse blows up only the explosive (not what took its place)"},
	{"inventory-scroll", "SE-004", "scrolling an inventory stops at the end of its items (past it, it could hang)"},
	{"weight-255", "SE-005", "only an immovable type weighs \"too much\", not a stack that comes to 255"},
	{"dismiss-active", "SE-006", "dismissing a companion in combat keeps the turn with the right member"},
	{"archer-ammo", "SE-007", "an NPC out of arrows, bullets, darts, spears or gunpowder fights with another weapon (it stood still)"},
	{"full-object-table", "SE-008", "objects that do not fit when an area loads stay in its file (no longer lost)"},
	{"orchid-xp", "SE-009", "hitting a carnivorous orchid without killing it gives no experience (it gave its hit points left)"},
	{"menu-music", "SE-010", "the main menu, character creation and the ending play their music (they were silent)"},
	{"fishing-water", "SE-011", "a fishing pole finds deep water on all eight sides (only two corners counted)"},
	{"container-spill", "SE-012", "a bag that goes away leaves all it held (after a filled bag in it, the rest vanished)"},
	{"shop-wrap", "SE-013", "trade counts and prices do not wrap around (no cheap purchases)"},
	{"grouped-finds", "", "searching a body or a container lists identical items once, as (2x), (3x)"},
	{"look-tile", "", "Look on a tile with several objects also lists them all, repeats as (2x), (3x)"},
	{"get-list", "", "Get on a tile with several objects: the arrow keys choose which, Enter takes it"},
	{"get-to-bag", "", "Get puts the item in the bag open in the inventory view, not beside it"},
	{"bump-doors", "", "walking into a closed door opens it (not the doors of the story)"},
	{"click-use", "", "clicking an item that can't be readied uses it, if it has a use"},
};
const int rt_fix_count = FIX_COUNT, rt_flag_count = FLAG_COUNT;
