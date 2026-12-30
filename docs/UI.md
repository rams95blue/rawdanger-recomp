# The game's interface, reverse engineered

Addresses are for the US release (SLUS-21501). gp = 0x493E70. They are also in `tools/rd_symbols.txt`.

## Frame and 2D pass

- The main loop is 0x11E460. It calls the frame function 0x11E250 every frame, in every scene.
- The frame's 2D tail: 0x32EB20, 0x330760, 0x185C40, 0x2C76A0, 0x182370 (the pause box), 0x321690.
- The scene number is at 0x48F488. Examples: 16 is SETTING (the Options screen), 27 is MAP, 37 is COMPASS.

## The HUD (v0.10.29)

- Found from the GS draws of a gameplay frame (Settings > Debug's logs, the relief center, widescreen): after the game's last
  full-screen pass (its copy strips of frame 0x1180 into the shown buffer), the HUD is drawn into the 640-wide picture
  (FRAME 0x8C, block 0x1180):
  - **the clothes' state**, bottom left (about x 26 to 67, y 397 to 437): sprites from 4-bit textures at blocks 0x370F and 0x3720
    and an 8-bit one at 0x3729, at the front of the depth range (z 0xFFFFFE00), blended (ALPHA 0x44);
  - **the compass**, bottom right (about x 517 to 622, y 397 to 435): a small 3D model, triangles textured from block 0x37AD
    (8-bit) and untextured ones (the red needle), with depth.
- Everything the HUD reads lies at blocks 0x3700 to 0x37FF; the font sheet (0x3592) and the message windows elsewhere. So a
  draw into the 640-wide picture, textured from that range and lying in a bottom corner, is the HUD.
- **Dynamic HUD** (keys.ini `hud = always | moving | needed | off`, Settings > Options "HUD shows", Settings > Debug): the engine scales the
  alpha of those draws (gs.cpp `hudfade`, `PS2_HUD_TEX=3700-3800`, set by the launcher); the window decides how visible
  (window.cpp `dynhud`): shown while the hero moves (more than 2 units) or turns, while his clothes are wet (the worn clothes'
  wetness) or his body temperature (+0x370) is below its most (+0x374), and for four seconds after; then it fades out over
  about a second, and stays out while a message window is up (0x629740 + 0x18). The log says each change (`[hud] shown: ...`,
  `[hud] fades: ...`).
  v0.10.29: four ways (keys.ini `hud = always | moving | needed | off`, Settings > Options "HUD shows"): `needed` shows it only
  while it tells something (wet, cold, or hurt: health +0x368 below 100), `off` hides it. How long it stays once it is no longer
  needed: keys.ini `hud_after` (seconds, Settings > Options "HUD stays": 2, 4, 8, 15). The engine also counts the HUD pieces the
  game draws (gs.cpp `hudfade::g_drawn`, `ps2::hud_draws_take`): while playing, none for a third of a second means the game has
  put its HUD away, a scene plays (window.cpp `dynhud::scene_playing`); driving is the camera's mode 17 (`*(0x48F4E0) + 0x3EC`).
  Settings > Debug's Dynamic HUD row shows both.
- **HUD shape** (keys.ini `hud_shape = 4:3 | stretched`, Settings > Options "HUD shape", Settings > Debug; on by default): the
  HUD is drawn for a 4:3 screen, so in widescreen it came out a third wider (the clothes' state an oval, the compass flat). The
  engine narrows each of its pieces (the same draws as above) to 3/4 towards the screen edge it sits at, so it keeps its shape and
  the distance from the edge it had on a 4:3 screen (gs.cpp `hudaspect`; the vertices are put back after each draw, since a
  strip's next triangle reuses them). Nothing changes when the picture is 4:3. The map screen and the message windows are left as
  the game draws them (full-screen pages and centred boxes). `PS2_HUD_ASPECT=0` starts it off.

## The game's font (v0.10.29)

- Not a file of its own on the disc: the game uploads its text font into graphics memory as it needs it, during play too (seen
  with `PS2_KEEP_UPLOADS`): a **4-bit sheet at block 0x370F**, buffer width 8 (512 texels), 384 x 384 used: **16 x 16 cells of
  24 pixels in ASCII order** (the map screen's "D" is cell 4,4 = 0x44). Its colours: 16 entries at **block 0x390F** (an 8 x 2
  upload, 32-bit, alpha 0x80 = full). The map screen writes its floor title with it, each letter drawn about 20 x 22 on the
  448-line screen and placed by its own width (proportional). The HUD's "Dry" uses the same sheet with its own colours
  (0x371F). Block 0x370F holds other pictures in turn (a 72 x 56 HUD picture, buffer width 2), so a copy is kept per buffer width.
- The engine keeps the uploads into the blocks `PS2_KEEP_UPLOADS` names (hex list; the launcher: `370F,390F`) as they pass
  (gs.cpp `keep`, `ps2::kept_upload`), since the GPU renderer has no CPU copy of graphics memory. The live map's title is written
  with them (window.cpp `livemap::game_font`: each letter as wide as its ink, two pixels between), once the game has uploaded the
  sheet; until then with the window's own font.

## Message windows (the talk and notice boxes)

The window list starts at 0x629720. The main window is at 0x629740.

| Offset | Meaning |
|---|---|
| +0x0C | box |
| +0x10 | id (the global window id is at 0x48F620) |
| +0x18 | state (0 = closed) |
| +0x24 | step function: 0x1D2740 typing, 0x1D2230 waits for Cross, 0x1D2EA0 waits for the next line, 0x1D20A0 line done |
| +0x64 | sequence number |
| +0x6C | current line |
| +0x70 | write index |
| +0x74 | lines left |
| +0x78 | ring of 32 slots, 88 bytes each (slot + 4 holds the record) |

Functions:

- 0x1D0E30(id, record, mode, a3, t0): queues a line (through 0x1D0EB0) and returns its sequence number.
- 0x1D0940(id): closes the window.
- 0x1D0880(id): tells whether the window is open.
- 0x1D1490(id): tells whether the conversation is still active.
- 0x197C30(box, speaker, text, style): hands one line to a text box. The text box table is at 0x617000.
- 0x19A460(record): returns the record when its kind is below 3.
- The script calls at 0x199xxx: 0x199BF0 shows lines and waits, 0x199900 closes and waits, 0x188FF0 waits one frame.

A line record is 8 words, **with the flags first**:

1. flags: byte 0 is the speaker (0xFF for none); byte 2 is the kind (0 said, 1 notice, 2 choice); byte 3 is 1
2. text
3. voice file name
4. voiced
5. number (-1)
6. to 8. zero

Tools that read the flags at +0x20 were reading the next record's flags, so about half of the speakers came out wrong. This is fixed in `rd_voice_audit`, `rd_text_lines` and the engine's subtitles.

The engine's own messages (`PS2_GAME_MESSAGE`, `PS2_GAME_MESSAGE_TEST`) build records at 0xF0000 and queue them with 0x1D0E30. They close after a reading time of 2 s plus 3 frames per letter, 8 s at most.

## Text drawing

The text context is *(gp - 0x3A78) = 0x48C3F8.

| Function | Use |
|---|---|
| 0x3304C0(font) | font 0 to 9 (the font table is at 0x70EF10; it differs between scenes) |
| 0x330060(w, h) | glyph size |
| 0x330020(w, h) | advance |
| 0x330430(col, row) | text cell |
| 0x330460(x, y) | position, on the 640x448 screen |
| 0x3300F0(r, g, b, a) | colour, 0 to 255 |
| 0x3304A0 | opacity |
| 0x3304B0 | layer |
| 0x330AF0(n, x, y, w, h) | clip |
| 0x32FB20(text) | width of a text |
| 0x32FE70(text) | draws a text |
| 0x330530() | ends the batch |
| 0x183CA0(x, y, w, h) | draws a window frame |

The engine's text layer (pnach section `[Engine text layer]`) replaces the call at 0x11E408 with host call 206. That call runs the pause box (0x182370) and then draws the engine's own lines through these functions. It works in the game scenes. On the Options screen the overlay's full-screen sprites cover this pass, so the window draws the PC rows' words there instead, in the game's own font.

## Pause box

- The pause object pointer is at 0x48F504 (gp - 0x496C): +0x10 current input step, +0x84 cursor, +0x8C state (1 list, 2 confirm).
- The native pause flag is 0x48F4EC == 1.
- Variant 1 (tutorial): drawer 0x182440, list 0x3A86D0, draw count 0x48BFFC, input step 0x182F80, cursor count 0x48BFF8 (shared with its Yes/No confirm), EXIT check 0x183054.
- Variant 2 (main game): drawer 0x182890, list 0x3A86B0, confirm list 0x3A86C0, count 0x48BFF4, input step 0x183380, EXIT check 0x183454, box height at 0x182984. Its confirm input is 0x183180 (count 0x48BFF8, check 0x183268).
- The cursor function is 0x1F0CC0(cursor, count, 1, 4, 0x54).
- The pause strings are records from 0x3D9F80 (PAUSE, CONTINUE, EXIT, Yes, No and so on).

The pnach section `[Pause menu: PC rows]` points variant 2 at a longer list (0xF4040) and raises its count and box height. The engine adds SETTINGS, CONTROLS and DEBUG, and opens the matching page on Cross.

### The PC pages drawn by the game (v0.10.36)

SETTINGS, CONTROLS and DEBUG open **in the pause box itself**, drawn by the game's own box code in its font, not by the PC
overlay: the box grows to the page's longest line, its title says the page ("SETTINGS  DISPLAY", "CONTROLS", "DEBUG"), seven rows
show at a time (with "^" / "v" where the list goes on), the red arrow and the white row are the game's, and the line under the box
is the row's hint. Up / Down choose, Left / Right change a value, Cross picks, Tab / L1 / R1 switch the tabs, Circle / Esc go back
to the box. The rows are the F1 menu's own (the same list, values and hints), so every setting is in both places.

How: the pnach section turns the box code's sizes into reads of engine words (`lw reg, 0x7Exx($zero)`), so the box can be any
size without a new build: 0x7E40 box x, 0x7E44 y, 0x7E48 width, 0x7E4C height (0x182974-0x182984), 0x7E50 the text column
(0x1841B4), 0x7E54 the first line (0x1841A4), 0x7E58-0x7E64 the title's glyph size and advance (0x18291C-0x182930), 0x7E68-0x7E70
the hint's (0x182954-0x182968), 0x7E74 the title's line (0x182A2C), 0x7E78 the arrow's x (0x1844A4). The engine writes the game's
own values there when no page is open (the box is as it was, byte for byte), and a page's values while one is. The page's rows
are records at 0xF4900, their texts at 0xF4C00, its title at 0xF4BC0 (the title pointer 0x3D9F84 pointed there while the page
is open). The game keeps running under the page (as under the box). Without the section's new words (an older game build) the
pages open as the PC overlay in the Options look, as before. The game's own Options screen (scene 16) cannot be opened from the
box: asked for from the game (scene 21, with "the one before" set to the in-game menu's 23) it opens, but going back to 21 ends
the game (a white screen, then GAME OVER).

## Options screen (scene 16)

- The overlay is loaded at 0x738600. Its help line text is at 0x73D6D0.
- Its style table (at 0x740000 - 0x3910) gives each style a font, a position and a size. For example, style 0 is `05 00 78 00 96 01 14 01 14 14 14 14 ff ff ff 0f`: font 5, then position and glyph sizes. Styles 1 and 2 use font 6, style 3 uses font 7.
- The rows are drawn from one word sheet (a texture). The engine replaces that sheet with a painted one that holds the PC rows' labels (`options_art.txt`, made by `rd.py options`).
- v0.10.30 (issue #7): when that painted sheet is not what the game draws, the rows' words are drawn as text in the game's font
  instead (labels, values and the spinners' arrows), as a row added since the sheet was painted always is. Before, the labels came
  out as noise (their corners point at rows of the sheet that only the painted one fills). Three checks, each with a log line
  starting `[options]`: the overrides' list the engine reads does not have the sheet's lines (or its picture is missing); the
  renderer replaces no textures at all; or the list has been on screen for a second and no drawing got the painted picture. The
  launcher also writes the overrides' list with the sheet alone, and tells the engine where it is, when the key pictures were not
  made (no `prompts.env`): before, that left the sheet out.
- Since v0.10.28, a PC row needs no painted art: the window draws its label, its values and its arrows in the game's font. Long labels shrink to fit before the arrow or the first value.

## Title menu

The title menu has START GAME, LOAD GAME, TUTORIAL and OPTION.

## Scenes

The scene table is at 0x3A7FF0: records of 24 bytes (name, start function, ...). 0x16ED40(n) asks for scene n (0x48F48C holds
the next one); 0x16ED80 switches at the frame's end (0x48F488 the current one, 0x48F484 the one before).

| n | name | start | n | name | start |
|---|---|---|---|---|---|
| 0 | DUMMY | 0x1822E0 | 21 | GAME | 0x181BF0 |
| 1 | BOOTLOAD | 0x1822B0 | 22 | GAMEOVER | 0x181A40 |
| 2 | WARNING | 0x182270 | 23 | IMENU (the item menu) | 0x1819F0 |
| 3 | MCCHECK | 0x182250 | 24 | IRESENT | 0x181910 |
| 4 | HDDCHECK | 0x182230 | 25 | ICOOKING | 0x181860 |
| 5 | HTCHECK | 0x1821F0 | 26 | ISELMENU | 0x1817B0 |
| 6 | LOGO | 0x1821D0 | 27 | MAP | 0x181660 |
| 7 | PUBLOGO1 | 0x1821B0 | 28 | IM_READ | 0x1814D0 |
| 8 | PUBLOGO2 | 0x182190 | 29 | RELATE | 0x181430 |
| 9 | OPMOVIE | 0x182170 | 30 | TIMETBL | 0x1812A0 |
| 10 | ENDMOVIE | 0x182150 | 31 | NAVI | 0x1810B0 |
| 11 | TITLE | 0x1820F0 | 32 | RESULT | 0x180FA0 |
| 12 | NEW GAME | 0x1820D0 | 33 | SHOWCASE | 0x180F50 |
| 13 | LDGAMEOV | 0x182090 | 34 | RADIO | 0x180EC0 |
| 14 | LOADGAME | 0x182050 | 35 | OMOIDE | 0x180DE0 |
| 15 | NAMEEDIT | 0x182030 | 36 | MEMORIES | 0x180D40 |
| 16 | SETTING | 0x181FC0 | 37 | COMPASS | 0x180CA0 |
| 17 | TUTOMENU | 0x181F40 | 38 | EPI LOAD | 0x180C00 |
| 18 | MCMENU | 0x181F00 | 39 | EPI SAVE | 0x180B00 |
| 19 | GAMELOAD | 0x181E80 | 40 | DEBSEL | 0x180A50 |
| 20 | GAMERES | 0x181CB0 | 41 | MAP SEL | 0x180A30 |

The code overlays are loaded by id with 0x2A4C90(id). The table at 0x43A6B4 holds 8 bytes per overlay (name, then id in the low
byte): 1 TITLE, 2 ATLAS, 3 GAMERESULT, 4 IMENU, 5 IMENU_READ, 6 OPTION, 7 NAVI, 8 ITEMREAD, 9 MCMENU, 10 RADIO, 11 OMOIDE,
12 MEMORIES, 13 RELATE, 16 CMPSMENU, 17 ATLAS_T1, 18 to 23 ATLAS_1 to ATLAS_6, then the ATLAS_DATA ones. The map areas
M*_*.BIN and AREA*.BIN are loaded by the level code.

## Map screen

- **It opens with R3** (the game's button 0x400: its mask table at 0x43F170 lists, per game bit, the pad's bit: L2 R2 L1 R1
  Triangle Circle Cross Square Select L3 R3 Start Up Right Down Left, so 0x20 is Circle and 0x40 Cross). The port's **Map** key
  (M) presses R3.
- **Where the hero is on the page** (0x21E7D0, the function the map screen uses): the page record (0x21F530 returns it; while
  playing, *(0x67C298) holds the hero's floor's record and *(0x67C294) its entry) has two lengths at +0 and +4 (the scale is
  +4 / +0, e.g. 24 / 10), the world point at the page's origin at +8 / +0xC / +0x10, and where that point is on the page at
  +0x14 / +0x18. The map screen keeps them at 0x67C180 (scale), 0x67C1B0 (origin), 0x67C1A0 (page point) while it is up:
  page x = (wx - ox) * scale + px, page y = py - (wz - oz) * scale. The page is shown at 1:1 in the 640 x 448 picture when it
  opens (checked against the ring at two places).
- The entry (32 bytes, in the chapter's ATLAS_n overlay at 0x860600): +0 the record, +4 the page's file name
  (`AREA01\ATL_01_01_01_4F.DAT`, a "FAT " archive: the page's picture data and its TM2 pieces), +8 a text record whose text
  is the floor's name ("Convention Center B4"). ATLAS_n holds, after its entries, the table from the game's area codes to the
  entries (0x860C00 in chapter 1).
- The hero's facing on the page: his matrix's row at +0x30 / +0x38 (x, z), y turned over.
- **Live map** (v0.10.28, built from the disc since v0.10.29): a corner of the window shows the map screen's sheet of paper
  (TEX 13004 in ATLAS\ATL*.DAT), fixed, with the floor's drawing laid on it around the hero at the map screen's scale (1:1),
  turning so that where he faces is up (or north up). Nothing is captured from the screen: the drawing is made from the same
  pieces the map screen draws, read from the disc (ROOT.FAT / ROOT.DAT): the floor file named by the page entry's +4 is a
  "FAT " archive (count at +4, data from +0xFC, entries of offset, size, name at 0x100) whose TEX\n entries are TIM2 pictures
  (type 5: 8 bits with a CSM1 palette, type 4: 4 bits; alpha doubled). The page record's sprite list (+0x48 / +0x4C, 0x2C bytes:
  id, centre x, y, angle in degrees, scale x / y, r, g, b, a with 0x80 = 1) is drawn when its mark's (+0x50 / +0x54, 0x24 bytes)
  first flag is set in the event flags (bits at 0x6092F0, 0x189E00): ids 0x40 and up are the floor's textures (id - 0x40 into
  the record's table at +0x40 / +0x44: number, w, h, u0, v0, ?, u1, v1), ids below are ATLAS.BIN's icons (table at 0x5B80 of
  the file: 0 to 5 TEX 13102 to 13107, 6 to 9 the tapes 13108 to 13111, 10 and up 13112). The hero's ring (13100) and arrow
  (13101), the title bar (13301) and the compass (13306, in the sheet's top left corner, turning with the drawing) are the map
  screen's too. The page is made again when the flags change (a new mark). It shows while the hero moves, turns, changes floor
  or a mark appears, then fades after four seconds (keys.ini `live_map_show = moving`; `always` keeps it), and hides under a
  message window. The floor's name is written in the game's own font (v0.10.29, "The game's font" below). Known gap: it is drawn by the
  window over the game's picture, not in the game's own pass.
  v0.10.29:
  - **A floor not uncovered yet** has a blank page (its marks unset; "Downtown Station B2", `AREA01\ATL_01_02_00_B2.DAT`, was an
    empty sheet): the game's map screen then shows the area's own page, and so does the live map now. The atlas's entries are 32
    bytes in a row (+0 the record, +4 the file, +8 the name, +0x18 the group, +0x1C the floor); the area's entry is the one of the
    same group whose file is the floor's without its floor (`..._B2.DAT` -> `ATL_01_02_00.DAT`).
  - **How long it stays** (keys.ini `live_map_after`, seconds; Settings > Options "Live map stays"), **in scenes** (keys.ini
    `live_map_cutscenes = on | off`, "Live map in scenes": a scene is when the game has put its HUD away) and **while driving**
    (`live_map_car`, "Live map driving"). North up ("Live map turns: NORTH") is the fixed orientation; size, scale, corner and
    opacity as before.
  - **v0.10.58**: the same settings are also on the F1 menu's Settings > Game tab, under LIVE MAP.
  - **v0.10.60**: Live map notes (NAMED / PLAIN, `live_map_labels`): each point's name beside its note, as the map screen names it.
  - **v0.10.57**: every live map setting is in the game's Options (Settings): size, scale, shows, stays, in scenes, driving,
    turns, corner, **opacity** (40 to 100 %, `live_map_opacity`), **name** (the bar with the floor's name along the top, on or
    off: `live_map_name`) and **floor parts** (the parts found, as the game's map screen, or every part); they left Settings >
    Debug. Defaults: scale 1 (the map screen's own), the top left corner, the parts found. The floor's name is written only from a
    font sheet that reads as the font (the game moves its texts' sheet; another picture there gave a garbled name), else from the
    last good one.
  - **A note no longer hides it**: the recording's "REC m:ss" and the other notes are drawn with it (the overlay is one picture:
    the two are put together, window.cpp `merge_picture`).
- **Cutscene bars** (keys.ini `black_bars`, Settings > Graphics "Cutscene bars"): 0 (left out) by default since v0.10.29.

## Map screen: what opens it

- In the GAME scene, the step 0x181A50 checks 0x21E870 every frame and asks for scene 27 (MAP) when it is true. 0x21E870 is
  false while the atlas lock timer (*(gp - 0x3A54) + 0xE4, also written to the log as "Atlas Lock Timer = %d") runs, when
  the button with the game's mask 0x400 is not newly pressed (0x2DAE00(0, 0x400): pad block 0x6C3440, 0x680 bytes per pad,
  +0xC the newly pressed buttons), when the map is not allowed (0x48FA04 == 0), while a message shows (0x1996E0, 0x1D02B0),
  and in some of the hero's actions (0x14D100: 0x0F, 0x10, 0x13, 0x15, 0x16, 0x19, 0x1B).
- The same step opens the item menu (IMENU, scene 23) through 0x2A4930.

- Overlays: ATLAS.BIN, ATLAS_1 to ATLAS_6, ATLAS_T1, ATLAS_DATA_n.
- Data: ATLAS\ATL0 to ATL5.DAT. These are 320 KB "FAT " archives: entries of 12 bytes from 0x108 (name offset, data offset, size). They hold TEX\13002.TM2 (115 KB, palette first), many small TEX entries and an unnamed block from 0x3B0 to 0x11C40.
- The screen opens in scene 27 (MAP). How the player reaches it is not found yet: Select, Start and Triangle do not open it.

## Watched values (F9 recorder)

player index 0x48F3E4, character table 0x5EAC80 (position at +0x40/+0x44/+0x48, health at +0x368, body temperature at +0x370), camera yaw 0x5FDBAC, camera height 0x5FDB88, camera block 0x48F4E0, weather 0x48F310, scene 0x48F488.

## Free memory the engine uses

| Range | Use |
|---|---|
| 0x80000 to 0x8xxxx | native Options rows |
| 0xF0000 to 0xF1FFF | engine message records |
| 0xF4040 / 0xF4100 / 0xF4300 | pause list, its records, its texts |
| 0xF4900 / 0xF4BC0 / 0xF4C00-0xF5FFF | v0.10.36: the pause pages' records, title, texts |
| 0x7E40-0x7E78 | v0.10.36: the pause box's sizes (read by its code) |
| 0xF6000 | text layer strings (4 KB) |
| 0xFF000 | subtitle blanks |

Host calls in use: 202 head, 203 camera frame (at 0x17DC88), 204 subtitles, 205 first look, 206 text layer (at 0x11E408). Host call N is the guest address 0x0FF00000 + 4N.
