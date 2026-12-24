# The quest, from the ending back

What The Savage Empire needs done to finish it: items, conversations, triggers. Traced from the
conversation scripts, the engine's code (`MECHANICS.md`, *Cut scenes*) and the starting object
files, then checked by playing it: every step below without a "not tried" was done in the replay in
`build/quest-replay/` (its notes are in `JOURNEY_NOTES.md` there).

Coordinates are map tiles (x, y, level): level 0 is the valley, 1 the Myrmidex tunnels, 2 the
caves, 3 the Kotl city. **[H]** (hard): the game enforces it. **[S]** (story): only a clue, or the
order the story means.

## 1. The ending

Destroy the great black moonstone (type 0x93) at (67, 67, 1), in the Myrmidex tunnels **[H]**. It
takes 20 points of damage, from anything. Its destruction plays cut scene 5 and ends the game
(`LoseHP`, `Cutscene5`).

- **Nothing else is tested.** The code asks for no flag, so by the code the stone could be broken
  without any of the rest (not tried). The rest is what the story asks for, and what thins the
  Myrmidex out: until the drum has sounded, an egg on level 1 hatches 5 to 15 drones; afterwards
  one.
- The ending has extra pages for Aiela or Tristia if you accepted one's love (NPC 2 flag 5, NPC 51
  flag 5). Aiela: say `love` to her once she is rescued.

## 2. Uniting the tribes: the great drum [H]

Beat the great drum on the Hill of the Drum, (533, 453, 0). Cut scene 4 plays only if **flag 7 is
set on all eleven** leaders below (`PlayDrum`). It then sets NPC 1's flag 3 and moves the party to
the Myrmidex tunnels at (243, 204, 1), with drones about.

Tuomaxx builds the drum there, at (534, 456, 0):

1. Say `drum`, `y`, `large`, `really`, `biggest`: he needs a hide for the drumhead.
2. Talk to him again with a big folded skin (0x5C) and say `y`. There is one in the hut in the
   far north (section 6).

`PlayDrum` means to ask for a drumstick, but the test is written wrongly, so none is needed.

## 3. The eleven alliances

| Leader | Where | Price | What sets flag 7 |
|---|---|---|---|
| Aloron, Kurak | (412, 294, 0) region | His daughter Aiela, from Darden | Opening her cage: cut scene 1 |
| Chafblum, Disquiqui | (386, 562, 0) region | Tyrannosaurus Sharptooth belled | The bell on Sharptooth's neck |
| Apaton, Yolaru | (596, 334, 0) | Ten Nahuatla swords, all at once | His script, when he counts ten |
| Halawa, Barako | (339, 204, 0) | Her daughter Halisa, from an ape | Talking to Halisa |
| Inara, Pindiro | (533, 163, 0) | Nothing: ask her | Her script |
| Sysskarr, Sakkhra | (205, 162, 2) | The Thunderer dead | The Thunderer's death |
| Wamap, Urali | (954, 334, 0) | Darden dead, then a sign from the Great Fabozz | A camera's flash at the idol |
| Grugorr, Haakur | (141, 41, 2) | The shield of Krukk | His script |
| Jumu, Jukari | (686, 822, 0) | The sacred hide | His script |
| Balakai, Barrab | (244, 615, 0) | An orchid's bulb for his sick son | His script |
| Moctapotl, Nahuatla | (376, 559, 0) | The end of the usurper's magical protection | The Kotl generators' end: cut scene 3 |

Nine can be done in any order. Wamap comes after Aiela's rescue (Darden dies there), and
Moctapotl last, since his needs the Kotl city.

### Aiela

She is in a cage in the Urali's cave, near (116, 165, 2), guarded by Darden the Huge and his men.
Opening her door (0x113) from up to 2 tiles west or north of her plays cut scene 1: she joins, and
Darden attacks. Go armed.

### Sharptooth's bell

1. Chafblum gives plachta and the bell. Drink with him first.
2. Use a skin of plachta on a spear: the Spear of Shamap **[S]** for the clue (`shamap`).
3. Sharptooth sleeps near (425, 592, 0). Put it to sleep with the spear, then use the bell on it.

### The ten swords

The replay gathered the ten obsidian swords (0x21) from the Nahuatla's racks at (554-556,
534-535), (499, 561-564) and (577, 570-572), all level 0. With fewer than ten Apaton **keeps them** and asks for ten more.

### Halisa

On the ape's ledge, (273, 102, 0). Talking to her is enough.

The way up is a cave behind a waterfall. Stand east of the boulder at (295, 64, 0) and throw a grenade
at the ground just before it, (296, 64, 0): the boulder rolls west onto the waterfall at (292, 66, 0)
and uncovers the cave mouth. A grenade aimed at the boulder itself can jam it in the wrong place. Enter
from (292, 68, 0); the cave comes out at (272, 69, 0). A gorilla may attack on the path up from there.

### The Thunderer

No weapon hurts it. A boulder (0xA7) stands on the cliff above its canyon, near (211, 400, 0). A
grenade thrown at the boulder's north-west corner, (210, 402), rolls it down on the beast. Grenades
are in the northern hut (section 6).

### The Great Fabozz

The statue stands in the dark at the back of a cave, near (48, 208, 2). Use a camera with flash
powder within about a tile of it.

### The shield of Krukk

At (229, 44, 2), behind webs. Using a lit torch on them burns them. There are spiders.

### The sacred hide

At (170, 100, 2), in a cave behind a lava flow. The replay skipped the way in.

### The bulb

The giant flower grows on the Great Mesa, by (180, 513, 0). Kill it from a distance and take the
bulb (0x4E).

**The way onto the mesa:** fell the tree at (211, 566, 0), which falls north and makes a bridge. Use a
fire axe from the square next to it, or a grenade. The gem holder and the stair to the Kotl city
(section 4) are on the mesa too.

## 4. The Kotl city: ending the usurper's protection

Backwards from Moctapotl's flag:

1. **Destroy the control panel** (0xDE) at (215, 197, 3), 15 points of damage **[H]**. Cut scene 3:
   the city dies, Yunapotli with it, Dr. Spector comes to his senses and joins, and a day passes.
2. **Get to the panel.** Katalkotl, the lizard man near (145, 134, 3), describes the way over the
   transportation plates (`generator`, `y`). The replay skipped it.
3. **The city's doors** (0xA1) open only with Yunapotli in the party. Say `doors`, `y` **[H]**.
4. **Yunapotli** is the headless golden statue at (145, 138, 3). Use the metal head (0xBE) on it.
5. **The metal head** is in the Nahuatla temple, (553, 527, 0). Moctapotl tells of it **[S]**.
6. **The way in** is a stair at (192, 460, 0) on the Great Mesa. It appears when a gem is put on the
   gem holder at (170, 483, 0): cut scene 2, at noon **[H]**.
7. **The gem** (0x06) is with Aiela after her rescue.

## 5. Useful companions

| Who | How |
|---|---|
| Jimmy (4) | Locked in a hut of the Disquiqui village. Close its door at (388, 565, 0) and he joins |
| Prof. Rafkin (7) | With the Yolaru, (596, 334, 0) |
| Triolo (9) | With the party from the start |

## 6. Supplies

- **The hut in the far north**, (396, 52, 0): a rifle, bullets, grenades and the folded skin for
  the drum. This one stop serves the Thunderer, Darden and Tuomaxx. The way there crosses a tree
  felled as a bridge by (451, 79, 0). Its grenades come too late for that tree:
  bring the fire axe from (479, 399, 0). On foot, go to the hut before Halisa, since the way to her
  needs a grenade.
- **Weight:** readying something above the limit destroys it silently. Drop heavy things first.
- **Poison** does not wear off. Intanya at (412, 294, 0) cures it. Do that before the gem, since cut
  scene 2 waits until noon.

## 7. Clues, not requirements [S]

- Intanya's opening question on the manual. His conversation starts the game.
- The device that points to the black stone, which Yunapotli mentions.
- Tristia, Topuru, Denys, the laboratory, and the crystal brain for Fritz. The replay did none of
  them.

**The Myrmidex queen is not optional.** Her body fills the passage at (67, 74, 1), the only way to the
black moonstone, so she has to be killed. The replay teleported past her.

## Order that works

Aloron, Chafblum (with Jimmy), Rafkin and the ten swords, Halisa, Inara, the northern hut, the
Thunderer, Aiela and Darden, Fabozz, the shield, the sacred hide, the bulb, the metal head, Intanya,
the gem, Yunapotli, the control panel, Tuomaxx, the drum, the moonstone. The replay takes 389 turns
and ends on the third day at 12:32.
