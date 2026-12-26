# Beta and cut content: what is left, and how to find it again

Everything the releases cut, left unused or kept from development that this project has found. Each entry says **what** it
is, **where** it lives (files, addresses), **what was checked**, **why it is or is not restored**, and **how to find it again**,
step by step, with the commands of this project. What could be put back is a switch (Settings > Debug, the game options, the
Enhanced Edition); what could not is written down here in full, so that the next person starts where this left off.

Addresses are the US program's (SLUS_215.01) unless a line says otherwise. Overlay addresses are where the overlay runs (its
file offset 0 sits at the address in its word 2: 0x745D00 for the US map overlays).

## The tools

| command | what it does |
|---|---|
| `rd.py cutfind strings PROGRAM REGEX` | strings matching REGEX, their address, and the code that loads each address |
| `rd.py cutfind refs PROGRAM ADDR...` | the code that loads ADDR (a `lui` and the `addiu`/`lw`/`sw` after it), the data words that point at it, and every `jal ADDR` with the string or number it passes in a0. ADDR can be a range, `START-END` or `START+LENGTH`: a table is often read from its first row or a word before it |
| `rd.py cutfind calls PROGRAM ADDR` | the same for calls only: every call site of a function and its first argument |
| `rd.py cutfind words PROGRAM ADDR [N]` | N words from ADDR with the strings they point at, or the float they are: tables |
| `rd.py cutfind ovdiff A.BIN B.BIN` | two copies of one overlay (US and Japanese) compared instruction by instruction, with the addresses that move between versions masked: what is left is changed logic and changed constants |
| `rd.py cutfind rootdiff DISC_A DISC_B` | the files one disc's ROOT.FAT has and the other's does not (`tools/rd_cutfind.py rootdiff --bytes` also compares the files both have) |
| `rd.py cutfind pkgdiff DISC_A DISC_B NAME` | the same inside one map package (AREAxx\Mx_xx_xx.DAT is itself a table of files) |
| `rd.py cutfind extract DISC NAME OUT` | one file out of a disc (names as ROOT.FAT has them) |
| `rd.py cutfind tim2 FILE OUTDIR` | the TIM2 pictures in a file as PNGs |
| `rd.py demos` | the demo discs against retail: scenes, maps, files, developer strings (docs/DEMOS.md) |
| `rd.py voiceaudit` | every spoken line of both discs against their voice archives (`work\reports`) |
| `PS2_TRACK=ADDR,LEN` | the game's run prints the words of that range each time they change (state numbers, flags) |
| `PS2_POKE_AT="FRAME:ADDR=VALUE;..."` | one write of a word at a frame (a scene asked for once) |
| `--patches FILE` with `1 ADDR 4 VALUE` lines | a word written every frame (a switch held on) |

Discs: `.iso` or a demo's `.cue`/`.bin` (raw sectors are read as they are). Programs: the boot ELF of a disc
(`rd.py extract` puts it in `work`), or an overlay from `OVERLAY\DISC\` (`rd.py overlays` extracts them).

---

## Restored (switches)

### The developers' debug models: collision, water, triggers
- **What**: map objects of a type the game never draws, the developers' own: the map's collision as flat colours (floors
  green, walls tan), water and event triggers.
- **Where**: 0x3A6520, a table of masks, one word per map object type. An object is drawn when its type's mask shares a bit
  with the game's mask of what to show (gp-0x4AD4 = 0x48F39C). Type 1's mask is 2, a bit the game never shows.
- **Switch**: Settings > Debug > Developers' debug models (writes 3 in 0x3A6524; PS2_DEBUG_MODELS; Japanese 0x3A5DA4).
- **Found by**: TCRF gives the word for one build; `rd.py cutfind refs SLUS_215.01 3A6524` finds nothing, because the code
  indexes the table: `rd.py cutfind words SLUS_215.01 3A6520 16` shows the masks (`1, 2, 4, 8, 0, 0, 0, 0, 0x100, 0x200,
  0x400, 0, 0x1000 ...`), `rd.py cutfind refs SLUS_215.01 3A6520` its three readers (0x110630, 0x112078, 0x112228), whose code shows the
  AND with gp-0x4AD4. In the Japanese program the same run of words is at 0x3A5DA0 (search the bytes).
- **Not found**: types 4-7 and 11 have mask 0 (never drawn). Set to 1 in the relief center, nothing new appeared; another map may
  have objects of those types.

### The developers' debug text
- **What**: the game prints debug text every frame that is never shown: the camera's direction and angle, the people walking the
  map's rails (rail, node, speed), the animation speed.
- **Where**: eight text consoles of 64 bytes at 0x709E80 (the current one's pointer at gp-0x3AA0 = 0x4903D0; cell size +24/+28,
  cursor +36/+40). The print, 0x32E070, formats into 0x709BC0 and draws with the debug font (0x32E100) only when the console's
  word +56 is 1. 0x32E1F0 places the cursor (column, row), 0x32E260 picks the console.
- **Switch**: Settings > Debug > Developers' debug text (PS2_DEBUG_TEXT, US).
- **Found by**: `rd.py cutfind strings SLUS_215.01 "%[dfs]"` lists the format strings; `ZD = %f %f %f` and the `RAIL ...` ones
  have no screen to go to. `rd.py cutfind calls SLUS_215.01 32E070` gives all 30 call sites and their strings: the camera
  (0x163120-0x17794C: `dir = %f ang = %f`, `ZD = %f %f %f`, `ANG = %f`), the rail walkers (0x19FF04-0x1A3478: `GOAL RAIL`, `L =`,
  `RAIL GROUP:%d NOW RAIL:%d NEXT RAIL:%d`, `TO NODE:%d NODES:%d NODEE:%d`, `T0 = %f T1 = %f`, `NO MOVE`, `SPD = %f`) and the
  animation (0x25F410: `motspeed %2.3f`). The print's first lines read gp-0x3AA0 and compare +56 with 1.
- **Seen**: the camera line in the relief center and the banquet hall. The rail lines need someone walking a rail (the route
  finder at 0x19FE60 runs then).

### The cut opening films (Enhanced Edition)
- **What**: the playable demo's opening (`MOVIE\T2_OP_TYPE_B.PSS`, 70 s: the mayor's speech, the city going under, the title card
  and the release date) and an earlier cut of the release's (`T2_OP_SHINO_OLD.PSS`, 55.9 s). Both on the Japanese disc only.
- **Switch**: the game options "Cut content: the demo's opening film" / "an earlier opening film" (docs/ROADMAP.md).
- **Found by**: `rd.py cutfind rootdiff US.iso JP.iso` lists the films only Japanese has; `ffprobe` gives their sizes and
  lengths; `ffmpeg -i FILM.pss -vf fps=1/7,tile=10x1` a strip of pictures to see what each is.
- **Not watched in the game yet** (the test runs skip the opening scene; see the film entry below).

---

### The title screen's unused words (v0.10.42)

The title screen (overlay RD_TITLE at 0x744000) draws each row of its list as two 160 x 32 strips over VIF1 DIRECT (a bar, then the
words) from three sheets. Besides the US list's START GAME, LOAD GAME, TUTORIAL, OPTION and EASY / NORMAL, they hold words the US
game never draws: on 0x3CB8 (4-bit) GAME, NAME EDIT, SAVE/LOAD, **EXIT** (v 128, now drawn as the title's EXIT row), FROM THE
BEGINNING and AFTER TYPE - A; on 0x3D39 (4-bit) COLLECTION, MEMORIES, GAME, FREE MODE and EPILOGUE; on 0x3DBA (8-bit) NEW,
CONTINUE, SETTINGS, INSTALL and HARD. A collection or memories screen, a free mode, an epilogue entry, a hard difficulty and an
install choice were planned for the menu at some point.

## Not restorable: written down

### Downtown Station's underground (Isaac's chapter)
- **What**: the station beside the taxi repair shop had underground floors. Retail's map of that area (map M3_03, page file
  `AREA03\ATL_03_03_00.DAT` with `_1F`, `_2F` and `_P`) marks "Downtown Station" and stops at the street. The Type-B demo
  carries two more pages: **`AREA03\ATL_03_03_00_B1.DAT`** (a long concourse under the street, stairs down from both pavements,
  rooms along it, a curved room at its south end) and **`AREA03\ATL_03_03_00_B2.DAT`** (two escalator runs going down and the end
  of a platform). Each is one 4-bit TIM2, black line art like the release's pages.
- **Why not restorable**: the floors' map data (geometry, collision, events) is on no disc: retail's packages for M3_03 have no
  basement, and the demo's program does not even name the map. Only the drawings are left.
- **How to find it**:
  1. `rd.py demos` (or `rd.py cutfind rootdiff RETAIL.iso DEMO_B.cue`): the files only Type-B has include the two pages.
  2. `rd.py cutfind extract "...(Taikenban Type-B).cue" AREA03\ATL_03_03_00_B1.DAT b1.dat`, the same for `_B2`, and for retail
     `rd.py cutfind extract "Raw Danger (USA).iso" AREA03\ATL_03_03_00.DAT page.dat`.
  3. `rd.py cutfind tim2 b1.dat pages` (and the others): PNGs to compare.
- **Next lead**: TCRF says the Japanese release leaves the area open; compare how the Japanese game reaches it (below).

### The taxi repair shop and the Mayor Goldstein scene
- **What**: TCRF: the international releases block the area with the taxi repair shop and a scene with Mayor Goldstein; in
  Japanese the water level there is lower and the area can be reached.
- **Where**: the area's maps are **M3_03** (its code overlay has "It's a repair shop...", "Mayor Goldstein!", "Repair the taxi.")
  and **M3_06**.
- **What was checked**:
  - The map packages of M3_03 and M3_06 (`_A`, `_M`, `_O01-03`, `_I00`) are the same on the US and Japanese discs but for
    textures, the water files too (`HFB\A1_2_WATER_01.HFB/.HFH`, `IMD\MAP\A1_2_CHIKEI_WATER_MSH.IMD`): the water's height is not
    in the map data.
  - M3_03_00's code overlay: the same logic in both (text and addresses apart).
  - **M3_06_00's**: one routine's constants differ, at US 0x753A78 (an object's growth each step: US 0.03 up to 0.9 and -0.45 to
    0.45 within 200 steps; Japanese 0.02, 0.6, -0.3 to 0.3, 300 steps), and a block near US 0x747FB4 where the Japanese code has
    calls the US lacks. As far as read, the constants grow an effect, not a water plane.
  - Read since: the M3_06_00 routine is an object's scale (its +0x14, raised 0.03 a step to 0.9) and spin (+0x30), drawn
    with them: not the water plane. A scan of every area 3 overlay for changed float constants (`ovdiff`, `lui 0x3Fxx-0x44xx`
    pairs) finds only that, a 20.0 passed in the US M3_06_01 alone (0x74E134, to 0x1CC830) and M3_09_00's 20.0 vs 30.0 (a
    step rate). So the lower Japanese water is not a constant in the area's code; next: watch the water plane's height in
    the running game (both programs) at the repair shop, which needs a save in Isaac's chapter there.
  - **M3_06_01's**: event code differs (US 0x74DAD0-0x74E1A0: the Japanese version calls functions the US one does not and
    the US one drops a block): the likeliest place of the block.
- **Why not restorable yet**: the Japanese overlays are linked to the Japanese program (other addresses), so they cannot run in
  the US game; what their event code does has to be read and written into the US one.
- **How to find it**:
  1. `rd.py cutfind strings work\...\M3_03_00.BIN "repair|Goldstein|taxi"` (the overlays from `rd.py overlays`, the Japanese
     ones from the Japanese disc's `OVERLAY\DISC`).
  2. `rd.py cutfind pkgdiff US.iso JP.iso AREA03\M3_06_00.DAT` (and `_01`, `M3_03_00`): only textures and the Columbia items differ.
  3. `rd.py cutfind ovdiff US\M3_06_01.BIN JP\M3_06_01.BIN`: the event code differences listed by address in both.
  4. The recompiled US code of each overlay is in `generated\<game>\m_00744000_RD_M3_06_01_unit_*.cpp` (labels `L_<address>`).
- **Next lead**: read the M3_06_01 differences: which event flag or trigger the Japanese code sets that the US code does not.
  The debug models (Settings > Debug) show the triggers and water of a map: in M3_06 they would show what stands in the way.

### Cut features named in the program (TCRF, "Cut Features/Locations")
- **What**: TCRF lists texts with no use: GPS descriptions of places (Del Ray High School, a freeway junction, a park with a
  circus, the Media Tower, a sewer: "This is a sewer."), messages about changing and swapping tires, a full trunk, garbage cans
  and bags ("Store items in garbage can."), a flashlight that breaks when wet, weight slowing the player, both hands busy,
  damaged foot protectors, tutorial and demo restrictions, and a "Tentative" ending result ("unknown ending pattern", "Unknown"
  jewelry) reached by ending the game in an abnormal way.
- **Why not restorable**: texts only; the systems they describe (tires, a car's trunk, garbage storage, weight) have no code
  in the release that reads them, as far as checked.
- **How to find it**: `rd.py cutfind strings SLUS_215.01 "sewer|garbage|tire|trunk|flashlight|Tentative|Unknown"`; a string
  with no "loaded by" is not reached by a `lui`/`addiu` pair (it may still sit in a table: `rd.py cutfind refs` on its address
  lists the pointer words).

### The three maps only the Type-B demo names
- **What**: `M3_10_01`, `M3_12_00`, `M4_01_00`: names in the Type-B demo's program, in neither retail game.
- **Why not restorable**: no disc carries any file under those names, the demo's included. Names only.
- **How to find it**: `rd.py demos` ("Type-B maps"); `rd.py cutfind strings SLPM_602.73 "M3_1[02]_0|M4_01_00"`.

### The Type-B demo's 183 files retail lacks
- **What**: nearly all clothing parts of the player characters and NPCs (`IMD\CHR\PL02\PARTS\ITEM_0609_OUTER_A_PL02.IMD` ...),
  23 textures, the two map pages above, a few map items and a save icon.
- **What they are**: mostly the same things under older names. The school backpack is `ITEM_1001_RUCK_PL01_RANDOSERU_PL01` on the
  demo and `ITEM_0209_RUCK_RANDOSERU_PL01` in retail; the water-jug tray `ITEM_0039_MIZUSASI_TRAY` and `_TRAY_OBJ`; the backpack
  with the recorder `RANDSERU` and `RUNDSERU`.
- **Why not restorable**: retail's program names its own files; the demo's names are never asked for. Parts with no retail
  counterpart would need an item and a model slot in retail's tables.
- **How to find it**: `rd.py cutfind rootdiff "Raw Danger (USA).iso" "...(Taikenban Type-B).cue"` (the second list); for one
  item, `rd.py cutfind strings SLUS_215.01 RANDOSERU` shows what retail calls it.
- **Still to do**: list the parts with no retail counterpart under any name.

### The Type-A demo: an early build
- **What**: a 20-byte scene table (retail 24), 27 scenes, 4 maps, the opening building's event scripts by name, a tutorial paper
  item (`ITEM_0086_PAPER_TUTORIAL`), memory and texture developer prints (`Mem Lev.%d = %5.2fMb ... <- CHRWORK`,
  `%s : TexGetTEXimage( %d ) is Error`).
- **Why not restorable**: nothing it has is missing from retail but developer text; the prints have no screen in retail.
- **How to find it**: `rd.py demos` (docs/DEMOS.md).

### The hidden tutorial lessons
- **What**: TCRF: on the tutorial menu, 4 in 0x48FAFC shows two more lessons: "Survival Point" (does not load) and "Deal with the
  Current" (returns to the title).
- **Where**: the lessons' records at **0x419550** (32 bytes each: flags 0x0100FFFF, a pointer to the name, -1 ...): "Return to
  Title Screen?", "Basic Movement", "Search and Talk", "Pick up an Item", "Use an Item", "Survival Point", "Shout",
  "Carry", "Crawl", "Jump", "Hang and Climb", "Go Over Objects", "Ladder", "Walk", "Hang and Descend", "Deal with the Current",
  "Cling", "Cling and Move", "Proceed to the next room.". The menu's lists (40-byte rows) at 0x419840; the word 0x48FAFC
  is gp-0x4374, read by code in 0x230000-0x233FFF.
- **Why not restorable yet**: a lesson's record holds its name only; what it loads comes from elsewhere (the tutorial map's
  gates). Why the two fail is not traced.
- **How to find it**: `rd.py cutfind words SLUS_215.01 419550 176`; `rd.py cutfind strings SLUS_215.01 "Survival Point|Current"`.
- **Next lead**: in the game, ask for the tutorial menu, poke 4 into 0x48FAFC (`PS2_POKE_AT`), pick "Survival Point" with
  `PS2_TRACK=48F488,8` (the scene words) and the disc reads (`--trace-io`) to see what it asks for and what fails.

### Sierra Young in the post-game character select
- **What**: TCRF: a value at 0x753CE8 (an overlay's memory) adds Sierra Young to the free-play character select; picking her
  does not load.
- **Where**: she is in the game's **cast list** at 0x406610: one 20-byte record a person (number, title, family name, given
  name, flags), ending with -999: Joshua Harwell 0, Amber Brazil 1, Isaac Schiller 2, Paige Meyer 3, Ivan Kozlov 4, Keith Helm 5,
  Stephanie McMurrough 6, Gavin Goldstein 7, Aidan Chase 8, Jaden Bradford 9, Sophia Briggs 10, **Sierra Young 11**, Desmon
  Spritz 12, Claire Wyatt 13, John Patton 14, Phillis Riggs 15, Jasper 16, then the extras (students, the hotel staff, security
  ...). The list is read in 74 places (0x1D1B04, 0x1EBB34-0x1ED890: the people the player has met, the save's records). Her
  other strings: "He asked me if I was Sierra Young..." (0x487B50) and the item "Journal of Sierra Young." (0x48B3C0).
- **Why not restorable yet**: she has no player model folder (`IMD\CHR\PLxx`) on either disc; her number has no player
  character's files to load.
- **How to find it**: `rd.py cutfind strings SLUS_215.01 Sierra` (the name at 0x471B78 and the two lines);
  `rd.py cutfind refs SLUS_215.01 406600+400` (a range: every load of an address in it, here 74 of 0x406610);
  `rd.py cutfind words SLUS_215.01 406610 100` (the records); `rd.py cutfind rootdiff` and look for `PL` folders.

### The developers' debug menu (DEBSEL)
- **What**: scene 40, a menu of switches: `GATE`, `PLAYER MOVE`, `R2 LAND PATH`, `R2 STEALTH`, `LEVEL`, `RUCK`, `SYS INFO`,
  `GAME INFO`, `DEATH`, `DAMAGE`, `LAND/WND STREAM`, `MAP DISP`, `LAND HIT`, `BOX DISP`, `RAIL DISP`, `OBJ HIT`, `COCKPIT`,
  `PEAK HOLD`, `PAUSE`, `SKIP ICON`, `VIBRATION`, `VIDEO MODE`, `DEPTH OF FIELD`, `SHADOWMAP TEST`, `PATROL VIEWAREA` (strings
  at 0x45C4C0-0x45C870). Its table at 0x3BC810 (56 bytes a line, the value at +24).
- **What is left of it**: only **line 5, R2 LAND PATH**, is read by the game, once (0x1666DC, through 0x187F30). Nothing else
  touches the table but its setup (0x187F74). The others are text without code.
- **R2 LAND PATH**: with line 5 set (0x3BC930) and the pad's button 2 held, a character's flags +0x278 get bit 2, and the land
  path check (0x13DF60, readers in 0x138000-0x13BFFF and 0x140000-0x143FFF) is skipped. Tried: walking forward and left for
  400 steps with it on and R2 held, in the relief center: the hero's path was the same to the centimetre and his +0x278 never
  changed. Either the reader is not the player's code or button 2 is not R2 there. Not offered.
- **How to find it**: `rd.py cutfind refs SLUS_215.01 3BC810` (the table's only users), `rd.py cutfind calls SLUS_215.01 187F30`
  (the value reader's only call, line 5).
- **Next lead**: which code runs 0x1666DC (a breakpoint there, or `PS2_TRACK` on another character's +0x278).

### Unused films
| file | disc | what | why not used |
|---|---|---|---|
| `T2_OP_TYPE_B.PSS`, `T2_OP_SHINO_OLD.PSS` | JP | the demo's opening, an earlier cut | **restored** as switches (above) |
| `A1-2.PSS` | JP | TCRF: a short clip of Downtown Geo Station (its file name is the area's number), audio apparently corrupt | a placeholder; the US program's TV film table still names `a1_2.PSS` |
| `BAR.PSS` | JP | TCRF: a TV test screen, audio apparently corrupt | a placeholder, named in the same table |
| `T2_OP_SHINO_LOW.PSS` | JP | the opening at a lower bitrate (46 MB) | a test encode; the same film |
| `1-1-5.PSS` | JP | an earlier news broadcast (128 x 64: a picture for the TV screens in the world) | 44 MB where the game reads the release's 16.8 MB: would be cut short; needs ROOT.FAT's size changed too |
| `T2_1_1_5_30`, `_300`, `_350`, `_400`, `_500`, `_6000I`, `_IFJI` | JP | the news broadcast at test bitrates | encodes, the same film |
| `T2_1_1_5_OLD.PSS` | US | byte for byte the Japanese `T2_1_1_5.PSS` | the original before the US one |

How to find them: `rd.py cutfind rootdiff US.iso JP.iso` (the MOVIE\ lines), `rd.py cutfind extract`, `ffprobe`. Whether the game
names a film: `rd.py cutfind strings SLUS_215.01 "\.PSS|\.pss"` (the opening is asked for by name; a table of TV films at
0x45xxxx names `a1_2.PSS` and placeholders `BAR.PSS`).

**The opening in the test runs**: booting through WARNING (the skip-logos patch on), the opening film's scene (9) ends 4 frames
after it starts with either film, on the plain US disc too, with the skip-opening switch's word (0x7F0C) held at 0 and windowed or
not; `PS2_TRACK=48F488,8` shows 5 -> 2 -> 9 -> 11. So the cut films have been checked only on the disc (byte for byte where their
switch sends the reads). Next lead: what ends scene 9 at once in that setup (the IPU gets a few commands and stops).

### 978 voice recordings no script plays (72 minutes)
- **What**: recordings on both discs that neither script plays: 344 `MES_01_*` and 74 `MES_02_*` ... (chapter lines), **306
  `MES_EPILOGUE_*`**, NPC lines (`MES_NPC01` 31, `MES_NPC126` 15 ...), shouts (`HAN_HY`, `HAN_NS`, `HAN_SU`, `HAN_TS`), the
  heroes' names (`SHINOHARA`, `SAEKI`, `HAYAMI`, `NISIZAKI`), sounds kept with the voices (`002_1_DOOR_OPEN`,
  `159_GAKKOU_CHAIMU`), `ENDING1`, `ENDING2N`.
- **Why not restorable**: no event, message record or scene asks for them; putting them back means writing the events they
  belonged to. Many are probably lines whose text was rewritten under another name.
- **How to find it**: `rd.py voiceaudit` writes the list with each line's text where one exists (the status "recorded, used by
  neither script"); group by name prefix to see the chapters.
- **Next lead**: the 306 epilogue lines against the epilogue scenes (EPI LOAD / EPI SAVE, scenes 38-39).

### The Japanese-only scene (M4_02_00, Mr. Savage and Paige)
- **What**: 11 lines spoken in Japanese that the US script rewrote away; its US text has none.
- **Why not restorable as English**: there is no English text or recording. It plays in the Japanese voices with the Japanese
  text; subtitles would need a translation.
- **How to find it**: `rd.py voiceaudit` (status "Japanese only").

### The Columbia gear (Japanese release)
- **What**: the Japanese release's outdoor clothing tie-in: the backpack models carry the brand's patch
  (`IMD\MAP\ITEM_0137_RUCK_COLUMBIA_M_MAP.IMD` 16688 bytes in Japanese, 14960 in US: the patch's geometry) and a Japanese-only
  texture, `TEX\11717.TM2`, inside the map packages (M3_03_00 has it).
- **Why not restored yet**: possible, not done: the map packages that hold the item would have to be rebuilt with the Japanese
  model and the texture added (a new file inside each package), and the parts the heroes wear (`IMD\CHR\PLxx\PARTS\...COLUMBIA...`)
  swapped. The Enhanced Edition's disc builder swaps whole ROOT files only.
- **How to find it**: `rd.py cutfind pkgdiff US.iso JP.iso AREA03\M3_03_00.DAT`; `rd.py cutfind rootdiff US.iso JP.iso` and look
  for `COLUMBIA`.

### Never-shown map objects
- **What**: in the map object mask table (0x3A6520), types 4-7 and 11 have mask 0: objects of those types are never drawn,
  whatever the game shows.
- **Checked**: set to 1 in the relief center: no change (no such objects there).
- **How to find it**: `rd.py cutfind words SLUS_215.01 3A6520 16`; a patch file with `1 003A6530 4 1` (type 4) and so on, then
  look around other maps.
