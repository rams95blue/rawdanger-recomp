# The game's interface, reverse engineered

Addresses are for the US release (SLUS-21501). gp = 0x493E70. They are also in `tools/rd_symbols.txt`.

## Frame and 2D pass

- The main loop is 0x11E460. It calls the frame function 0x11E250 every frame, in every scene.
- The frame's 2D tail: 0x32EB20, 0x330760, 0x185C40, 0x2C76A0, 0x182370 (the pause box), 0x321690.
- The scene number is at 0x48F488. Examples: 16 is SETTING (the Options screen), 27 is MAP, 37 is COMPASS.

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

## Options screen (scene 16)

- The overlay is loaded at 0x738600. Its help line text is at 0x73D6D0.
- Its style table (at 0x740000 - 0x3910) gives each style a font, a position and a size. For example, style 0 is `05 00 78 00 96 01 14 01 14 14 14 14 ff ff ff 0f`: font 5, then position and glyph sizes. Styles 1 and 2 use font 6, style 3 uses font 7.
- The rows are drawn from one word sheet (a texture). The engine replaces that sheet with a painted one that holds the PC rows' labels (`options_art.txt`, made by `rd.py options`).
- Since v0.10.28, a PC row needs no painted art: the window draws its label, its values and its arrows in the game's font. Long labels shrink to fit before the arrow or the first value.

## Title menu

The title menu has START GAME, LOAD GAME, TUTORIAL and OPTION.

## Map screen (to finish)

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
| 0xF6000 | text layer strings (4 KB) |
| 0xFF000 | subtitle blanks |

Host calls in use: 202 head, 203 camera frame (at 0x17DC88), 204 subtitles, 205 first look, 206 text layer (at 0x11E408). Host call N is the guest address 0x0FF00000 + 4N.
