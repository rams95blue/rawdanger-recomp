# Characters, their things and how wet they are (US, SLUS-21501)

Found while making the wet look and the Debug tab (v0.9.5). Addresses are the US program's; the Japanese one differs.

## Characters

- Table at 0x5EAC80 (235 pointers). The player's number is at 0x48F3E4 (0 Joshua, 1 the other hero); both heroes' numbers
  are also their entries in the table.
- A character: +0x368 / +0x36C health and its most (100), +0x370 / +0x374 body temperature and its most (30000; the HUD's arrow
  turns blue when cold), +0xF0 the model (a list of bones, docs/CAMERA.md "The hero's head").
- Body temperature falls by `(clothes' cold) / k + (+0x18C4 - +0x18C0) / k` a step (0x14A7xx-0x14A924); the clothes' part comes
  from 0x1B3FB0, which walks the player's worn things.

## The names table (0x406628, US program)

The game's own list of who each character is: 0x14 bytes an entry, `label, surname, first name, flags, number`, the strings in
the program's data (0x471A80...). The number is the character's place in the characters' table **plus one** ([PIF,n] / [PIL,n]
in the texts are entry n's first name and surname). The label is what the speaker box shows before the name is known.
Flags 0xF for a named character, 0x1000F for a crowd label. 140 entries; numbers 1-178, then 1000-1003 (extra crowds).

| Character | Entry |
| --- | --- |
| 0 | Joshua Harwell |
| 1, 2, 3 | Amber Brazil, Isaac Schiller, Paige Meyer |
| 4, 5 | Ivan Kozlov, Keith Helm (label "Man") |
| 6 | Stephanie McMurrough (the banquet hall's 48-bone woman, the only model whose chest shows two lobes) |
| 7, 8, 9 | Gavin Goldstein (label "Mayor"), Aidan Chase, Jaden Bradford |
| 10, 11, 13, 15 | Sophia Briggs, Sierra Young, Claire Wyatt, Phillis Riggs (label "Woman") |
| 17, 18 | Male Student |
| 19, 20 | Emily Rose, Kelly Austin |
| 38-41 / 42-45 / 46-49 | Head Waiter and Waiters / Waitresses / Security: the banquet hall's three models shared by four |
| 61 | Janitor (scene 21) |
| 90, 91 | Man (scene 21) |
| 92 | Information Clerk (label "Woman"): the green-suited receptionist of scene 21 |
| 111-121 | Woman, Old Lady, Old Man, Ringmaster, Female Students, Men, Woman, Kid |

Characters 85-89 of scene 21 have no entry: they
never speak.

Who is who, from the game's data and the game's descriptions: Joshua and Stephanie are college students working as waiters;
Amber Brazil is a 20-year-old university student; Isaac Schiller a 36-year-old taxi driver; Sophia Briggs a reporter; Kelly
Austin a student teacher at Del Ray High School; Claire Wyatt Stephanie's stepmother; **Paige Meyer is 16**, a student at Del Ray
High School, and Emily Rose her classmate. v0.10.27's soft regions read this table (`PS2_SOFT_NAMES="406628,14"`): a minor
(Paige, Emily, every Student and Kid, and Maya Randall and Beth Callaway, whose ages the game leaves open) never gets a bust; the
labels Woman, Waitress, Female Customer, Old Lady and Information Clerk, and Stephanie, Amber and Kelly, are adult women and get
one; a man or a crowd label only by hand (Settings > Debug).

## The things pool

- `gp - 0x4740` (gp = 0x493E70, so 0x48F730) holds the pool's address (0x621E80 here).
- Pool + 0x5C38: the sets, one list {+0 entries, +4 an entry's size (0xC0), +0xC how many (32)}; 0x1C4A50 (a0 the list, a1 the
  index) returns an entry.
- A set: +0xD 0 when in use, +0xE the character's number, +0x14 the things' list {+0 entries, +4 size (0x44), +0xC how many
  (256)}, +0x24 the first thing (an index; -1 none).
- A thing (0x44 bytes): +0 its index, +4 the one before, +8 the next (-1 the last), +0xC its definition, +0x14 its kind,
  +0x1C 1 when worn, +0x30 how wet (a float, 0 to 100: about 1 every 15 frames in the rain; the HUD shows "Dry" at 0).

## Seen in the tested places

| State | Player | Worn things (index: wetness) |
|---|---|---|
| Hotel ballroom (Joshua) | 0 | dry |
| Street in the rain (the other hero) | 1 | thing 3: 60 → 80 over 300 frames |
