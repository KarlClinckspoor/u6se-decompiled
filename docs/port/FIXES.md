# Fixes of the original game's faults

The native port can correct faults of the original program. Every fix is **off by default**.
Off, the port plays exactly as DOS does, which is what the replay tests prove. A player turns
them on:

    se --fixes all                 # this session
    se --fixes list                # what each one does

or for good, `fixes=all` in `seport.cfg` in the home folder, or the settings screen's (F11)
**Fixes** tab. A list of names turns on only those; `-name` turns one off; `none` turns them all
off. The machinery (parsing, the settings tabs, a recording's list) is the shared runtime's, as in
Ultima VI's port (u6-decompiled's docs/port/FIXES.md).

## What turning them on changes

| Name | Finding | The original | With the fix |
|---|---|---|---|
| `tristia-ending` | SE-001 | Choosing Tristia when Aiela already calls the Avatar her mate ("Will $P spurn Aiela for lovely Tristia?" → Y) never clears Aiela's flag 5 ("mate"). The other two ways of choosing Tristia do. The last cut scene tests Aiela's flag first, so Aiela's ending comes even though the Avatar is Tristia's. GOG's version 1.6 has this; Pix's Ultima Patcher's "Patch to 2.1" (a later release's files) says it makes the alternate ending reachable. | Aiela's ending needs her flag 5 set and her flag 6 ("spurned", which every way of choosing Tristia sets) clear. Otherwise Tristia's ending comes when Tristia's flag 5 is set, as before. |

| `ems-release` | SE-002 | GAME.EXE started without a character ("You must first create a character") runs SAVAGE.EXE without freeing its memory (`SRC/main.c`; the ending's exec, Cutscene5, does `MEM_shutdown(8)`). Its EMS handle keeps every page, so the GAME.EXE after the character creation says "No EMS found; no music possible" and plays without music. DOS and DOSBox-X do the same. (SAVAGE.EXE finds no EMS for its songs either, but its menu, character creation and ending play none anyway: SE-010.) | The memory is freed before SAVAGE.EXE runs, as at the ending. The game after the character creation has its music. |

| `explosive-fuse` | SE-003 (U6 CR-004) | A lit grenade (type 8Ah) or an activated device (F1h) starts a 3-minute fuse on its object number (`KegObject`). If the explosive is gone before the fuse runs out (blown up early, moved apart, left on another level), the fuse blows up whatever object then holds that number (`SRC/gameloop.c`). | The fuse only blows up a lit grenade or a device. |
| `inventory-scroll` | SE-004 (U6 CR-002) | The inventory's scroll can go past the items shown (an item readied or unreadied while a bag is open changes the count). The skip loop then reads object -1's status, a byte before the table, and loops for ever if that byte reads "readied" (`SRC/status.c`). Savage Empire's loop counts every slot that is not readied, where Ultima VI's counted only carried ones, so whether it hangs depends on that byte. In Savage Empire the inventory never scrolls, so this cannot happen (see below). | The loop stops at the end of the list. |
| `weight-255` | SE-005 (U6 CR-014) | "Can not be taken" and "can not go in a container" test the total weight against 255 (tenths of stones): a stack or a full container that comes to exactly 255 counts as immovable (`SRC/objcmd.c`: Get, and pushing onto a container). | Only a type whose own weight is 255 is immovable. |
| `dismiss-active` | SE-006 (U6 CR-017) | Dismissing a companion during combat leaves the index of the member whose turn it is (`Active`) where it was: it then points at the next member, or past the party (`SRC/talkdr.c`, LeaveParty). | The member whose turn it is keeps it. |
| `archer-ammo` | SE-007 (U6 CR-013) | An NPC picks its weapon without looking at ammunition (`SRC/combat.c`: `__PickWeapon` in the modes that close in, `COMBAT_PickRangedWeapon` in RANGE). A bow without arrows, a rifle without bullets, a blowgun without darts or an atlatl without spears is still chosen, and `__TryHit` does not fire it. An unloaded flintlock with no gunpowder is chosen too, and `__TryHit` tries to load it each turn. The NPC does nothing, turn after turn. | Such a weapon is passed over. The next best weapon is used. In RANGE mode, with no ranged weapon left, the game's own "Triolo has no ranged weapons!" says so. |
| `full-object-table` | SE-008 (U6 CR-007) | When the areas being loaded do not fit in the object table (2,815 objects), the rest of the area is dropped (`SRC/object.c`, `__ObjectsDeserialize`), and the next unload or save writes the areas without it. In the test 306 objects were lost: 16 of an area and every object of the two after it, Triolo's things among them. | The objects that do not fit stay in the area's file and are written back with it. They are not in the world while the table is that full. |
| `orchid-xp` | SE-009 | Hitting a carnivorous orchid's tip (type 11Ah) without killing it gives the attacker experience equal to the hit points it has left. Killing a tip while the core lives gives a leftover value too. OrchidLoseHP (`SRC/combat.c`) falls off its end with them in AX, LoseHP returns its value, and `__DoHit` passes it to `AddXP`. Found by `tools/se/missing_returns.py`. | Only the orchid's death gives experience (10, as before). |
| `menu-music` | SE-010 | SAVAGE.EXE's main menu (and the character creation after it, which starts no song of its own) and its ending are silent. Both start their song (music.lzc's song 0) only when the music flag `D_353E` is -1, and `main` only ever sets it to 0 or 1 (`SRC_S/main.c`: MainMenu, Endgame). Martian Dreams' MARTIAN.EXE tests `musicOn == 1` at the same places: Origin fixed it there. | With the music on, the menu and the ending start the song. |
| `fishing-water` | SE-011 (U6 CR-057) | `UseFishingPole` (`SRC/objcmd.c`) looks for deep water with the same offset for x and y, so only to the north-west and the south-east. On 2,376 shore squares of the map, beside deep water on another side, it says "You need to stand next to deep water". | All eight neighbours count. |
| `container-spill` | SE-012 (Martian Dreams' MD-003) | A container that goes away spills what it held (`SRC/object.c`, `DeleteObj`). Moving a filled bag out moves the cursor the loop walks with, so everything after that bag stays behind as the contents of a freed slot: lost. Worse, the next save or area change may never end: `__ObjSerialize` looks backwards for the freed container, and in the test DOS hung there (2026-12-28). With the fix off the port does not hang: it puts such things in the object they follow (`HoldOrphans`). | The loop starts again at the first thing left until there is none. A body's things still go away with it, as meant: in this game a body is no container. |
| `shop-wrap` | SE-013 (Martian Dreams' MD-006) | A trader's price is worked out in 16 bits (`SRC/talkdr.c`), and the amount given or taken in 8. 13,108 pinde at 5 flax each come to 65,540, which wraps to 4: the party pays 4 flax. | A number typed or worked out stops at 32,767 instead of wrapping, and amounts over 255 are handed over in several stacks. "You would need 32767 flax, and you have but 23." |

Ultima VI's other faults were checked against Savage Empire's code:
- **Fixed by Origin in Savage Empire:** CR-005, the healer's body (SE searches the healer's own inventory).
- **Not in Savage Empire's code:**
  - CR-022, drop-stack: SE's Drop does not take from the first stack of a type.
  - CR-011, thieves never steal: SE has no thief mode; its converse mode (96h, `SRC/npctrack.c`) only talks.
  - CR-021, a classless creature's possessions: SE's `EGG_GivePossessions` (`SRC/egg.c`) gives fixed items by type and looks up no class.
- **In the code, handled by the port:** CR-009, a string LET from an array reads and writes `lstack[-1]` (`SRC/talkdr.c`). In DOS it reads the caller's saved registers and writes them back unchanged. The port gives that slot a place of its own, so the read and the write stay in the interpreter's frame.
- **Cannot happen in Savage Empire:** CR-019, the region cache (see below).
- **Things Savage Empire does not have:**
  - the vortex cube (CR-001), fountains (CR-008), shrines (CR-012), the lens (CR-006) and the Seance (CR-018);
  - the spellbook (CR-003, CR-015), karma and pickpocketing (CR-016);
  - the wrapping world map (CR-010).

### SE-001 in detail

- **The ending:** GAME.EXE's last cut scene (`SRC/objcmd.c`, Cutscene5) runs SAVAGE.EXE with `LA`
  (Aiela) when `TalkFlags[2] & 0x20`, else `LT` (Tristia) when `TalkFlags[0x33] & 0x20`, else
  neither.
- **The scripts** (TALK.LZC; `tools/se/dialogue_export.py`):
  - Aiela's keeps her flags 5 and 6 exclusive: accepting her clears Tristia's flag 5 and her own
    6, then sets her own 5; rejecting her clears 5 and sets 6.
  - Tristia's has three ways of being chosen. Two run `clr(2, 5)`, `set(2, 6)`, `set(npc, 5)`.
    The third, `@0F7C`, reached when Aiela's flag 5 is set, runs only `set(npc, 5)` and
    `set(2, 6)`.
- **The fix:** our own reading of those scripts. It changes no game file, and none of the 2.1
  release's files is used or needed.

## How a fix is built

- **In the shared sources:** a few lines in SRC under `#ifndef __TURBOC__`, guarded by
  `SE_FIX(FIX_...)` (`SRC/seport.h`). The DOS builds never see them: GAME.EXE stays identical to
  the original, and the replay build keeps its size.
- **The registry:** `port/sys/fixes.h` (the bits) and `port/sys/fixes.c` (names and descriptions).
- **Fixed for the session:** the set is chosen before the game starts and never changes while it
  runs.
- **Recordings:** a recording made with `--record` carries the fixes' names. A DOS recording has
  none: `rp.py port REC OUT --fixes all` replays it with fixes on, for tests.

## How they are tested

- **Off:** the DOS recordings (smoke, walk, save) replay identical to DOS (`rp.py port`).
- **On:** `rp.py port ... --fixes all` on the same recordings is still identical.
- **weight-255 (SE-005):** the `inventory` session (setup `weight255`: the meat beside the
  workbench at 1DE,189 made a stack of 51, 255 tenths). Recorded in DOS: "Get-51 meat. Not
  possible." The port with the fix off is identical to DOS. With `--fixes weight-255` it goes
  its own way at that Get: no "Not possible", and the meat is taken.
- **tristia-ending (SE-001):** the `ending-*` sessions. The party attacks the dark moonstone
  (type 93h at 043,043,1, given one hit point by the setup `moonstone`) and the last cut scene
  runs. The session ends where Cutscene5 runs SAVAGE.EXE. The ending argument is only in that
  command line, which the port logs (`ending: savage.exe ...`), and `rp.py port --ending`
  checks it:

  | Session | Talk flags (setup) | Fix off (as DOS) | `--fixes all` |
  |---|---|---|---|
  | `ending-tristia` | Aiela's 5 and 6, Tristia's 5 (`tristia`: what the fault leaves) | `LA` | `LT` |
  | `ending-aiela` | Aiela's 5 (`aiela`) | `LA` | `LA` |
  | `ending-none` | neither | none | none |

  Every run's dumps are identical to DOS's: the ending is decided at the exec, where the session
  ends.
- **explosive-fuse (SE-003):** the `explosive-fuse` session. The Avatar lights the grenade from
  18A,032 in his inventory, readies it, and throws it at an empty tile ("Attack with lit
  grenade-nothing!"): the grenade is gone, but throwing, unlike dropping, leaves the fuse
  running. Triolo, in solo mode, then drops one of his arrows on the floor beside him: the new
  object takes the grenade's freed slot (the free list is last in, first out). An hour passes
  and the fuse blows up whatever its slot then holds: the arrow vanishes, in view. The port with
  the fix off is identical to DOS; with `--fixes explosive-fuse` the arrow stays, and the run
  goes its own way right after the hour.
- **dismiss-active (SE-006):** the `dismiss-active` session. Rafkin joins (the third member)
  and his combat mode is set to CMND in his panel, so his turn waits for keys. In combat, on
  Rafkin's turn, he talks to Triolo, the second member, and dismisses him. In DOS the next
  prompts read "Triolo>": the turn index points past the party, and the game moves the
  companion who left. With `--fixes dismiss-active` the turn passes normally ("Avatar>"), and
  the run goes its own way right after the dismissal.
- **archer-ammo (SE-007):** the `archer-ammo` session (setup `archer`: Triolo's bow readied,
  his arrows made pinde). Beside the Myrmidex egg, combat, and the Avatar passes four turns.
  Triolo is in RANGE mode (a new game's), so each turn he picks the bow and does nothing, and
  says nothing. The port with the fix off is identical to DOS. With `--fixes archer-ammo`, on
  his first turn he says "Triolo has no ranged weapons!", and the run goes its own way there
  (checkpoint 40). `combat`, `magic-combat`, `longrun`, `smoke` and `walk` stay identical with
  `--fixes all`. This session also found a fault in the port itself, COMBAT_Missile's missing
  `return` (docs/REPLAY.md).
- **full-object-table (SE-008):** the `full-object-table` session. The setup `crowded` adds
  rock hammers on the map: 1,560 to OBJBLKCB, which then holds 2,040 (a block file holds at
  most 2,048), and 700 to OBJBLKDB, which then holds 791. The start window loads CB, DB, CC
  and DC in that order, and the table fills during DB. The opening runs, then the game's own
  save (Ctrl+S, Y) writes the loaded areas back:

  | Saved block | Objects before | DOS, and the port with the fix off | `--fixes full-object-table` |
  |---|---|---|---|
  | OBJBLKCB | 2,040 | 2,040 | 2,040 |
  | OBJBLKDB | 791 | 775 | 791: DOS's 775, then the 16 kept, unchanged |
  | OBJBLKCC | 55 | 0 | 55, the game's file byte for byte |
  | OBJBLKDC | 235 | 0 | 235, the game's file byte for byte |

  The port logs what it keeps and writes back (`fix full-object-table: ...` in `port.log`).
  The `full-object-table-seen` session shows it in the game, with the same setup. After the
  opening, Intanya's hut is bare and Triolo's inventory empty: their objects are in OBJBLKDC,
  which did not fit. The party goes down to level 1, which unloads every surface area. Then it
  comes back up, first to 1F5,123, where the window (DB, EB, DC, EC) leaves out the crowded
  CB, then to the hut. In DOS, and in the port with the fix off, the hut stays bare and Triolo
  has nothing. With the fix the hut has its things again, and Triolo his arrows, bow and
  pouches.
  `save`, `longrun`, `combat` and `smoke` stay identical with `--fixes all`.
- **orchid-xp (SE-009):** the `orchid-xp` session. The party goes to 0AF,1F3, ten tiles north
  of the egg at 0AF,1FD, which hatches a carnivorous orchid, then to 0AF,1FB beside its north
  tip. The Avatar's portrait (F1, the button row's head icon) shows his experience, 1600. Three
  bare-handed attacks south follow. In DOS, and in the port with the fix off, it goes to 1608,
  1615 and 1620: the tip's hit points left after each hit. With `--fixes orchid-xp` it stays 1600.
  The runs keep in step, and the dumps differ in that one byte from the first hit on.
- **menu-music (SE-010):** heard, not dumped: the fix changes only the sound. `tools/se/fixvideos.py
  --only SE-010` films SAVAGE.EXE run live twice, fix off and on. Each run shows the main menu
  (`vMa X`: straight to it), about 8 s there, `[_chargen]`'s character creation, then Aiela's
  ending. With the fix off both runs are silent (-91 dB, ffmpeg's volumedetect). With it on they
  have music (a mean of about -32 dB). The
  pictures are the same. The DOS gate for SAVAGE.EXE is unchanged, and `savage-screens` does not
  depend on the sound.
- **inventory-scroll (SE-004): not reachable.** Savage Empire's inventory never scrolls: its
  scroll functions are empty (`STAT_InvenScrollDown`/`Up`, `SRC/status.c`), `+` and `-` change
  the party member instead, and `InvenScroll` is only ever set to 0 or lowered from 4 or more.
  So it stays 0 and the skip loop the fix guards never runs. The fix is kept: it costs nothing
  and matches Ultima VI's.
- **The region cache (U6 CR-019): cannot happen, so there is no fix.** In Ultima VI the 2x2
  window of loaded areas shifts when the party comes within 5 tiles of its edge (offsets 5 and
  FBh). The 40x40 area's origin, `(MapX - 10h) & ~7`, changes only every 8 tiles. So the window
  could load new objects while the origin, and with it the object cache (`MapObjPtr`), stayed
  put. Savage Empire's LoadNewRegions shifts at offsets 10h and F0h instead (`SRC/object.c`).
  Both are multiples of 8, and the window's edges are multiples of 80h, so a move across one
  always changes the area's origin too. MAP_BuildArea, called right after LoadNewRegions
  (MAP_LoadAround), then rebuilds the cache. Every other caller rebuilds the cache itself (the
  save's OBJ_CommitBlocks) or changes level, which moves the origin as well. A port build that
  logged each load confirmed it, walking east from 16F,230 across the window edge at 170
  (96 objects just across it): the area's origin had moved at every load. Ultima VI's fix was
  tried and never fired, so it was left out.

- **fishing-water (SE-011), container-spill (SE-012), shop-wrap (SE-013):** the sessions `use-fishing`,
  `spill` and `talk-wrap`, recorded in DOS, each showing the fault; with the fix the run goes its
  own way (`tests/replay/sessions.toml` says how).

### Ultima VI's medium and low faults (CR-023 to CR-147)

CR-001 to CR-022 are above. The rest was compared with Savage Empire's code by reading
(2026-12-28). Only CR-057, the fishing pole, became a fix. What was found:

**Still in this game, with an effect a player could meet.** Not fixed, and the port does as DOS does:

| Finding | Where | What happens |
|---|---|---|
| CR-040 | `__NewPathIndex` (`SRC/npctrack.c`) | People left walking on another level keep their path slots. With all eight held, nobody new is sent on their way until those people's next scheduled hour. |
| CR-045 | `__DoOnPath` | Someone blocked beside their goal tests the wrong square, and keeps trying instead of starting what they came to do. |
| CR-046 | `EGG_hatchArea` (`SRC/egg.c`) | With the party within 16 squares of x or y 0, no egg underground hatches. 30 eggs lie at x or y below 24. |
| CR-056 | `MoveFollowers` | Each follower pays its 5 movement points twice a step. (The drag-under part is not in this game.) |
| CR-038 | `CmdGet` (`SRC/objcmd.c`) | With another member's inventory shown, a lit torch is taken without looking for a free hand. |
| CR-072 | `COMBAT_AI_Tangle` (`SRC/combat.c`) | A vine that grew toward its target may grow again at random in the same turn. |
| CR-113 | `PartyAdvance` | Sliding along a wall after a blocked diagonal costs the diagonal's 5 extra points. |
| CR-128 | `IsNpcOnScreen` (`SRC/talkdr.c`) | Someone on another level at the same place counts as in view. |

**Still in the code, rare or without effect:** CR-029 and CR-094 (a full table's -1 used unchecked:
`SPELL_Help`, `CmdDrop`), CR-036 (Get and Use on nothing look at object -1's place), CR-048 (an
explosion's trails wait for one that stops, but here each flies one square and still arrives),
CR-065 (the disk prompt's drive, floppies only), CR-073 to CR-075, CR-101 and CR-102 (the "more"
prompt), CR-107, CR-108 (Triolo's map at the world's edge), CR-114, CR-115 to CR-117, CR-120, CR-125,
CR-127, CR-136, CR-138 to CR-140, CR-142, CR-143. CR-060 is in [FINDINGS.md](../FINDINGS.md).

**Handled in the port:** CR-051 (a file missing before the console is ready could be asked for again
for ever; it now gives up), CR-141 (Triolo's map underground read past the table of distances; it now
reads what DOS has there: session `peer-deep`), CR-053, CR-121 and CR-122. CR-054 (a string variable
printed as a format) is still open to a `%`, but no script of this game prints one that way.

**Fixed by Origin in this game:** CR-030, CR-037, CR-039, CR-059, CR-069, CR-100, CR-111 (the
conversation that cannot be opened), CR-112.

**Cannot happen:** CR-049: nothing that stacks is heavy enough to overflow a weight.

**Not in this game:** the spells, spellbook and staffs (CR-023, 027, 028, 050, 077 to 092), the night
watch and its meal (CR-024 to 026), the triple crossbow, formations, karma, mirrors and arrests
(CR-031 to 034, 041 to 044, 067, 068, 070, 071), books, potions, gems and other objects' uses
(CR-035, 058, 062, 063, 093, 095, 097), several creatures from one egg's kinds (CR-047), winds and hail
(CR-061, 110: code left, never called), the end's date (CR-055), inns (CR-129), ambient sounds (CR-131,
147). The other low ones are leftovers or oddities of code this game does not share.

## Enhancements

Changes to what the original does by design, off by default, with the same machinery: `--enhance`,
`enhance=` in `seport.cfg`, the settings screen's **Enhance** tab. `--fixes all` leaves them off. A
recording names those it was played with (format 5) and a replay turns them on from it. A name's
behaviour must not change once released: recordings made with it would no longer replay. Changed
behaviour gets a new name.

The code is in port-only lines (`#ifndef __TURBOC__`, `SE_FIX(ENH_...)`), so both DOS programs still
build byte for byte.

| Name | What it does | Where |
|---|---|---|
| `grouped-finds` | Look's search of a container, and Get's of a body, name identical single items (same type and frame) once, with their count. Stacks keep their own number. Names without a plural of their own get English's; "scissors" and "bones" stay, and "bottle of liquor" gives "bottles of liquor". | `SearchObj`, `CmdGet` (`SRC/objcmd.c`) |
| `look-tile` | After the usual answer, "Here: ..." lists what is on the square when it is more than one thing, top first, grouped the same way. Not listed: creatures, eggs, invisible things, blood stains. | `CmdLook` |
| `get-list` | Get next to the party on a square with several things: the arrow keys step through them, each on its own line, Enter or Space takes the one shown, Esc gives up. What nobody can take (a boulder) is left out while there is anything else. | `EnhChooseGet` |
| `get-to-bag` | With a bag open in the inventory view, Get puts the item in it, if Move could. The bag's owner must be the one who gets, and what he can carry in all still limits it. As before: a lit torch goes to a hand; bodies, and what Get turns into something else (diamonds, skins, eggs, bulbs), go to the pack. A jar is not filled: its picture shows what it holds, which only Move sets. | `EnhOpenBag`, `CmdGet` |
| `bump-doors` | A straight step into a closed door (type EAh, frames 5 and 7) opens it, as Use does and for the same 5 movement points; the next step goes through. A diagonal step does not, nor an open door's leaf. The doors of the story are left alone: Aiela's (113h), the city's (A1h), and the one at 184,235 whose opening frees a prisoner, until it has. | `EnhBumpDoor`, `PartyAdvance` (`SRC/npctrack.c`) |
| `click-use` | Clicking an item in the inventory readies it. One that has no place to be worn or held ("Can't be readied!") but has a use is used instead. A knife, which has both, is readied. | `CON_getch` (`SRC/console.c`) |

Ultima VI's port has two more. `choose-get` is what `get-list` replaced there. `moonstone-guard`
guards the moonstones a quest needs, which this game does not have. Its `click-keys` (a click on a
key uses it) became `click-use` here.

**How they are tested.** Each has a session, `enh-...` in `tests/replay/sessions.toml`, recorded in
DOS as every other: with the enhancements off, the port must do what DOS does. The same keys were
recorded in the port with the enhancement on (`rp.py enhanced`: `tests/replay/enhanced/NAME/`), its
screens looked at, and what it left kept as a golden of its own. `rp.py verify` replays both, and
fails if the second is the same as DOS, since it would then show nothing. `enh-door-story` holds the
opposite: with `bump-doors` on, walking into the prisoner's door is still exactly DOS's run.
