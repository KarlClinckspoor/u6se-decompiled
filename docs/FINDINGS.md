# What the decompilation found

What the decompilation of GAME.EXE showed about Savage Empire's engine, and how it differs
from Ultima VI's. The workers wrote these down as they matched each module. Compiler lessons
are in `docs/GAME_NOTES.md`.

## Build

- Origin built both programs with Turbo C++ 1.00 and TLINK 3.0. The run-time library has
  1.01's far and near heap and `findfirst`. GAME.EXE's own code is pascal (`-p`), like
  Ultima VI's.
- 13 of the 19 game modules were compiled with line numbers (`-y`, or the IDE's debug
  information): console, map, visible, object, status, talkdr, spell, npctrack, combat,
  objcmd, egg, rest, gameloop. Without them, `-O` merges code the original keeps apart.
  main, talk, disk, music and gfx match either way.
- The OSI assembly is Ultima VI's, but newer: a far call within a segment came out as
  `PUSH CS` / near `CALL` (plus `NOP` for a forward reference). U6's has the far call.
  `INFLATE`, `DELAY2`, U6's second `RAND` routine and the sound library are gone.
- `msgs` and `monsdata` are far data compiled huge model with their class set to FAR_DATA.
- The start-up module's `_BSSEND` comes before `_BSS`, unlike SAVAGE.EXE's. The near heap
  base (`__brklvl`) is DS 3268, the start of the game's own variables. The game keeps its
  stack at the top of DGROUP (`_stklen` 0x1000, `_heaplen` 0).
- `SAVAGE.EXE` and GAME.EXE share Savage Empire's own library: EMS heap, LZW and .LZC
  files, file I/O, music and sound, timer, CPU calibration. Origin compiled it once; the two
  copies are the same code at different addresses.

## The engine compared with Ultima VI

- **Disks**: three floppies ("DISK 1-3") identified by `se.<n>`. DISK_confirm maps the
  virtual disks 100 and 101 to 3, and 102 to 4.
- **Commands** (console.c): 0x81 move, 0x82 get, 0x83 drop, 0x84 use, 0x85 talk, 0x86 look,
  0x87 attack, 0x88 rest, 0x89 combat mode. The views are 0x90 portrait, 0x91 party,
  0x92 equipment and 0x9e conversation. U6's codes from 0x8e up are unchanged. CON_putch
  has none of U6's `&`, `<` and `>` escapes.
- **Game start**: GAME_Restore talks to NPC 0x21 (Intanya) on the first run and sets the
  date to 1/1/0. GAME_Save and GAME_Load write MovePts twice.
- **Inventory** (status.c): a 4x4 grid of 16 slots that never scrolls. Ready has no ring
  case and refuses modern weapons to some characters ("can't use modern weapons!").
  Torches are recognised by shape 0xd0 (unlit) and 0xd1 (lit). D_E668 is used as
  `Equipment[8]` (the two-handed slot) in combat.c, though status.c names it WeightEquip.
- **Objects**: monster object slots are 0xC0-0xFF (U6: 0xE0-0xFF). Monster classes come
  from `MonsterTypes` (47 types, class 0 unused). The per-class tables hold strength,
  dexterity, intelligence, armour, damage, hit points, alignment and flags; there are no
  starting-inventory lists. EGG_GivePossessions has fixed items for types 0x140 and 0x13C.
- **Conversations** (talkdr.c): the new opcode 0xd1 (OP_EVENT, TALK_Event) runs scripted
  events: creatures spawning around the party, NPC 0x19 moving, the end of the game and
  exit to DOS. JoinParty allows at most 5 members besides NPCs 2, 5 and 0x0b. Names of NPCs
  0x40 and up get an article ("a ...").
- **Magic** (spell.c): no spellbook. "Invoke:" takes Heluzz, Aphazz or Motazz with the
  offerings 0x37, 0x36 and 0x38. Spells are peer, light, sense danger ("Triolo senses ..."),
  help (summons an ally), heal, charm, protect, curse and wild.
- **Rest** (rest.c): levelling up happens in a dream: a bear, a jaguar and a monkey ask
  questions (REST_LevelUp).
- **Combat** (combat.c): boulders (type 0xA7) can be pushed; objects 0x89/0x8A and 0xF0/0xF1
  explode; destroying 0x107 crushes the actors in an area; there are segmented creatures
  (0x124/0x11A) and growing tangle vines. Monster flags seen: 0x20 attacks with STR,
  0x40 poisonous, 0x800 and 0x1000 leave no body (0x1000 also flashes), 0x2000 bleeds,
  0x4000 "attacks!".
- **Throwing from a stack writes past `Equipment[]`** (combat.c, `COMBAT_FireRangedWeapon`).
  After a grenade, spear, throwing axe or knife is thrown, the game readies the next one of the
  stack. It looks for the slot that stack is readied in, but a stack in the pack is in none, and
  `slot` is then never set. The write goes to whatever the stack held: 30 when the target is a
  creature (left by the hit roll's `OSI_rand(1, 30)`), else the thrower's X. So where the
  party stands decides what is overwritten (DS:E658 + 2X):
  - X up to 578: conversation text buffers. Nothing shows.
  - X 581 to 680: spell.c's list. X 681 to 788: variables of npctrack.c, combat.c, gfx.c and
    egg.c. At X 700 it is `MissileEnd[1]`, and the axe or spear lands somewhere else.
  - X 789 on: the sound and graphics drivers' pointers. At X 858 the screen gets stray pixels.

  Found by the quest replayed from start to end in DOS and in the port (2026-12-26). The port did
  not set `slot` either and wrote to the head slot; it now computes what DOS's stack holds, and
  writes the same variable. When that is a pointer's bytes it drops the write, and differs from DOS
  there on purpose. Not tried: bolas (type 1) at a dinosaur of type 126h, which
  skips the hit roll. The sessions `throw`, `throw-combat` and `throw-east` cover it.
- **Putting something in a bag charges the bag movement points** (object.c's `AddInvObj`,
  npctrack.c's `SubMov`). `MovePts[]` has 100h entries, one per NPC, and `AddInvObj` takes 3 from
  the entry of whatever gets the new object. A bag's object number is 100h or more, so every stack
  moved or dropped into a bag, jar or basket takes 3 from a byte of the variables after the table
  (DS:44FA + the bag's number). By the number: 100h-10Bh and 20Ch-20Fh, far pointers (NPCFlag,
  NPCMode ...); 10Ch-20Bh, an NPC's dexterity; 210h-84Fh, the ground tiles around the party;
  9E0h on, the party list. `InsertObj`, for things that are not stacks, tests for an NPC first.
  Found by the sessions `move-pack` and `drop` (2026-12-26): both landed in the ground tiles, and the
  port's write was 16 bytes off, since pointers in between are wider there. It now finds the same
  variable (`se_dos_near`), and drops the write when it is a pointer's. The other ranges are read
  from the memory map, not tried.
- **`Equipment[-1]`** (Ultima VI's CR-060): `STAT_FindEquipSlot` returns -1 for an object that is
  not in the member shown's slots. It can be reached: move a readied item, show another member's
  inventory at "To" (F2), then choose who gets it. The word before the table is `NPC_2Handed`, set
  to 0 there, with no effect. The port clears the same word, by name (session `equip-give`).
- **The orchid's vine** (combat.c, `OrchidLoseHP`): when a tip dies, the game follows its vine and
  deletes each segment. After the last one it looks up the next direction for object -1, 8 bytes
  before the table. The loop ends there and the direction is not used, so it has no effect. The
  port skips the lookup (session `quest`).
- **Things used where they lie on the map are often "Out of range!"** (object.c,
  `OBJ_GetHolderNPC`; objcmd.c, `GetObjUser`). To know who uses a thing, the game asks who holds
  it, and follows the holders' numbers up to an NPC or -1. For a thing on the map the first number
  is its packed position (the low word: x, and y's low six bits), so the walk goes on through the
  data segment, past `ObjPos[]`, until it meets a number below 100h or -1. Followed in one memory
  dump from each of the 65536 values (the stack, which the dump lacks, taken as 0): 82% end at 0,
  the Avatar, and 9% at -1, the active member, so mostly it works; 9% end at some other NPC,
  and what is used is then out of that NPC's reach. It depends on the tile and on the memory of
  the moment. This concerns the torch, knife, bucket, tar, extinguisher, hammer, rope
  and the others that ask `GetObjUser`; mortars and campfires do not. Gunpowder lit
  on the ground takes up to 30 hit points from whoever the walk ends at. The port
  read other memory there, and differed; it now reads the same variables. For a pointer's bytes
  or the stack's, which have no counterpart, it takes -1. Found by the session `use-ground`
  (2026-12-27).
- **A torch used with both hands full** (objcmd.c, `UseTorch`) says "Your hands are full." and then
  sets the quality of the torch it did not make. The variable is not set: DOS has the torch's
  type in that register, so object D0h, a monster's slot, gets quality 100. The port does the same
  (session `use-torch`). What it does to a monster there was not tried.
- **Jimmy cannot read his own notes** (objcmd.c, `ReadJimmysNotes`): his answer is given when his
  shape is exactly 138h, but the shape word also has the frame (2538h in the saved game), so he
  too gets "You can't read Jimmy's shorthand." (session `use-party`).
- **An NPC blocked beside its goal** (npctrack.c, `__DoOnPath`): after three blocked turns the game
  asks whether the next square is the goal, and if so starts what the NPC came to do. It takes the
  whole path byte (direction and length) as the index in `DirIncrX[]` and `DirIncrY[]`, not the
  direction, so it reads past the eight entries of each and compares with a wrong square: the NPC
  mostly gives the way up and searches again later. The port read other memory there; it
  now reads DOS's bytes (session `path-blocked`).
- **An object can be "dead"** (combat.c, `COMBAT_PickBlastTarget`): to place a grenade or a device,
  an NPC looks at every square of the window that has something on it, and skips it if the first
  thing there is dead. Mostly that is an object, and the test reads past `NPCStatus[]`'s 100h
  entries: hit points, the talk flags and other tables. A square is skipped, or not, by what those
  hold. The port's pointers are wider, so it read other bytes; it now reads DOS's (session
  `ai-blast`).
- **Seeking furniture** (npctrack.c, mode 82h): `FurnitureTypes[]` has one kind left of Ultima
  VI's, and another number reads the variables after it. The type found is not searched for any
  more, so it has no effect but in `PTH_object` (session `ai-modes-2`).
- **Variables used before they are set.** DOS takes what its stack holds, which differs from turn
  to turn; the replay DOS build and the port start them from 0 (`STACK_JUNK_SET`; nothing in
  `GAME.EXE` itself). Clang's MemorySanitizer, run on all 99 sessions, named these four
  and no other, and none since:
  - `PassTime` (gameloop.c): when a sleeper wakes, the bed to straighten is looked for under an
    object number never set, not under the sleeper (sessions `path-blocked`, `path-night`).
  - `CanMoveTo` (npctrack.c): a big creature "moved" to the square it stands on has no direction,
    and the squares at its side are never set. It happens when an egg hatches one and the random
    place is the egg's own: whether it may stay depends on a square anywhere in the world
    (session `foes-small`).
  - `COMBAT_AI_Immobile` (combat.c): the target is picked at a position not yet set, so an
    immobile fighter without explosives strikes only at what happens to be there (sessions
    `ai-modes`, `attack-neutral`).
  - `CmdGet` (objcmd.c): whether something was already named when a body is searched. In DOS the
    stack holds something: "Searching the body, you find , a pile of diamonds, 5 arrows and
    scissors." (session `get`). Here the port has DOS's value, not 0, and prints the same.
- **Paxaptamac's offer names nobody** (talkdr.c): "I see you have some feathers, $Y..." uses the last
  person a script named. If none has been named since the game was started, the string's pointer is null: DOS
  finds a zero at the start of its data segment and prints nothing. The port crashed; it now
  prints nothing too (`CON_PutsRaw`, session `talk-feathers`).
- **Party death** (map.c, music.c): the party wakes in Intanya's hut at (0x19c, 0x123), seven
  days later. Entrances (types 0x14, 0xa3, 0x16, 0xe3, 0x103, 0xa0) and type-0x44 travel
  objects use destination tables.
- **Use handlers** (objcmd.c): tar, clay, grinder, sieve, loom, gunpowder and flash powder,
  camera, rope, drums, bucket of water, turtle bait and riding the turtle, the statue
  heads, Jimmy's notes, the Yunapotli doors, and the machine. Cut scenes 1-4 and the last
  one, which runs SAVAGE.EXE for the endgame (without saving the game), are at the start of
  the module.
- **View** (visible.c, gfx.c): no X-ray view. The light radius is `level*2 - 1`. Portraits
  have backgrounds by place and time of day (`bkgrnd.lzc`). The MIDGAMEn.LZC pictures come
  with text pages. Wall variants are based at 0x120 or 0x110, with no corner tiles.
- **Leftovers from Ultima VI**: still in the data but unused, or barely used. The
  moonstone and moon variables of the game-state block (same values as U6's), ship wind
  and raft drift costs, the CyclopsFlag, the spread-direction table, "Winona Ryder" as the
  scratch buffer for names (talk.c, rest.c), and a stub OBJ_getHead.
