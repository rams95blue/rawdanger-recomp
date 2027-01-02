# The developers' debug features left on the disc

Raw Danger's program still carries the menus its developers used. Two of them are scenes of the game's own scene list
(the table at 0x3A8380 of SLUS_215.01, 24 bytes a scene: name, setup function, update function):

| Scene | Name     | What it is                                                                                  | In this build |
|-------|----------|---------------------------------------------------------------------------------------------|---------------|
| 40    | DEBSEL   | the debug menu: MAP SELECT, PLAYER MOVE, LEVEL, ITEM, FLAG EDIT, FOG EDIT, SYS INFO, GAME INFO, DEATH, DAMAGE, MAP DISP, BOX DISP, PAUSE, SKIP ICON, TEX LIST, SE TEST, ADD ITEM, EXIT GAME | not offered (see below) |
| 41    | MAP SEL  | the map select: any area, scene and gate of the game, loaded at once                        | **F7** in the game |

## Map select (F7)

- **Open it**: press **F7** while playing (or F1 -> Settings -> Game -> *Developers' map select*). It opens only from the game
  itself (scene 21): over the title or the menus the map select shows but the title keeps the pad.
- **Use it** (the game's own code, 0x1881F0): **Up / Down** the area, **Left / Right** the map, **L1 / R1** the gate (down / up;
  v0.10.37: the keyboard's **-** and **+** too), **Cross** (Space / Enter) loads the map. (Before v0.10.37 this said "up / down a
  line, left / right its value": the map select has no lines to pick; each value has its own buttons.)
  - **AREA**: the part of the story (00 = "NO SCENE", nothing to load).
  - **MAP**: shown as `MAPaa-bb-cc` (area, block, sub-map, the names of the map files `AREAaa\Maa_bb_cc_*.DAT`) once an
    area is picked; left / right steps through them.
  - **GATE**: the entrance of the map you arrive at (0 is the first).
- **Leave it**: load a map (it is the only way out the game gives; switching the scene back by hand leaves the map select
  running over the game).
- **What it does not do**: it does not set the story's flags. A map loaded ahead of the story can have closed doors,
  missing people or events that wait for things not done yet. Quick save (F5) first; quick load (F8) brings you back.
  Quick saves stay loadable from one build to the next (the state's layout only grows with a version number). The one exception,
  v0.10.29's sound chip voices (a field added inside them made every older quick save fail with "state section mismatch at
  iopio"), was taken back: the field lives beside the voices, older quick saves load again, and the ones v0.10.29 made load too
  (a failed load is read a second time with that layout: "[state] read as a v0.10.29 state" in the log).

How it is opened: the game switches scenes through a "next scene" word (0x48F48C, read each frame by the scene switch at
0x16ED80; 0x48F488 is the scene it runs, 0x48F484 the previous one). The engine writes 41 there and keeps writing it for
up to 3 seconds until the game has switched (the game's own pause holds the switch). The launcher sets
`PS2_DEBUG_SCENES=0x48F48C;0;41;21` (the word, the debug menu's scene (0: not offered), the map select's scene, the scene it
opens from).

## The debug menu (DEBSEL, scene 40): its text, and why it is still not offered

It opens (`PS2_DEBUG_SCENES=0x48F48C;40;41;21` turns it on, Shift+F7). Its strings are **Shift-JIS full-width letters** from
the Japanese developers' build (ＭＡＰ　ＳＥＬＥＣＴ, ＳＯＵＮＤ　ＴＥＳＴ, ＥＸＩＴ, and a kanji title), and the US program prints
them byte by byte through its ASCII font sheet: each lead byte (0x81 / 0x82) lands on an empty cell of the sheet (the grey
checker boxes) and each trail byte on an unrelated letter (the "one letter lower" text, `l`o@rdkdbs`, is the trail bytes of
ＭＡＰ　ＳＥＬＥＣＴ: 0x826C is Ｍ).

v0.7.8 (engine patch 0024, `PS2_SJIS_TEXT=3592`, the US font sheet's texture base, set by the launcher): a sprite of that
sheet on a lead byte's cell is not drawn, and the trail's sprite is moved to the same character's ASCII cell (full-width
letters, digits, space, signs and arrows), packed along its line; kana and kanji (the title, apart from its "2") have no
letter in the US font and are not drawn. The menu now reads MAP SELECT / SOUND TEST / EXIT. It is still not offered: in the
tests it did not answer the pad (Cross on MAP SELECT did nothing), so it could only be left by closing the game.

The **map select** (F7) used the same font with its 24-pixel letters stretched to 32 with filtering (soft, the lines touching):
while a developers' scene is on screen they are drawn at the font's own size (crisp, a gap between the lines).

## Other leftovers

- The program prints "MAP Wether" and other debug strings that nothing shows; the engine reads the weather word it sets
  (0x48F310) for the rain on the lens.
- SE TEST, TEX LIST and FLAG EDIT exist only inside DEBSEL.

## The debug menu on the retail program (v0.8.6)

DEBSEL (scene 40, Shift+F7) has three lines on the released game: MAP SELECT (scene 41), SOUND TEST (scene -1: nothing) and EXIT
(scene 6, the logos). It read the pad all along, but took only Circle or Start to choose (the Japanese way), so it seemed dead;
the pnach section [Debug menu answers Cross] adds Cross.

The longer developers' menu (GATE, RESTART, PLAYER MOVE, R2 LAND PATH, LEVEL, RUCK, ITEM, FLAG / EFFECT / FOG / WATERPLANE EDIT,
SYS and GAME INFO, DEATH, DAMAGE, MAP / BOX / RAIL DISP, LAND and OBJ HIT, COCKPIT, PAUSE, SKIP ICON, VIDEO MODE, DEPTH OF FIELD,
TEX LIST, SE TEST, ADD ITEM, DRY_PLAYER, SHADOWMAP TEST...) is only a table of 37 lines of 56 bytes at 0x3BC810, set up at boot
(0x187F60). The task that drew it is an empty function (0x187EF0), and of its values only line 5 (R2 LAND PATH) is still read
(0x1666DC). The code behind the other lines was taken out before release, so those functions cannot be switched on.


## v0.8.9: one key

The game's scene list (0x3A8380, 42 scenes: DUMMY, BOOTLOAD, WARNING, MCCHECK ... EPI LOAD, EPI SAVE, DEBSEL, MAP SEL) has no
other developers' scene than DEBSEL (40) and MAP SEL (41). Since DEBSEL only leads to the map select (its sound test does
nothing, its exit restarts at the logos), the launcher no longer offers it: `PS2_DEBUG_SCENES=0x48F48C;0;41;21` (US),
`0x48E00C;0;41;21` (Japanese), and F7 alone opens the map select. The 37 names of the stripped menu are all the disc keeps
of it (no code); the useful ones (no death / damage, dry the player, add item, restart at the last gate, fog and depth of
field off, a working sound test, an info line) would have to be written anew: ROADMAP, "Debug menu of our own".

## v0.9.5: Settings > Debug

Every test switch lives on its own tab of the F1 menu (Settings > Debug), kept in every build so a report or a test needs nothing
else. Since v0.10.57 the tab is in groups, each under its title: **screen and reports** (picture shown, stats, where am I, F9's two
switches, the slow watchdog, low resolution, save 6 pictures), **the hero** (noclip, heal, keep, dry, soak, the wet look's two, game
steps a second), **bodies** (body language's size, the head's fixed turn, soft regions and their bust and log), **places** (warp,
the developers' map select, debug menu, debug text and debug models, culling), **light and HUD**, **frame generation**, **GPU**,
**textures**, **texts and voices**, and **from the next start** (the project's environment switches, kept in keys.ini `debug_env`;
v0.10.57 above lists them). Each line has a short name; its whole description is under the list while it is highlighted. The
live map's settings are in the game's Options (Settings). The table below is the older list, by switch:

| Line | What it does |
|---|---|
| Picture shown (v0.9.6) | The game's picture, the ambient occlusion alone, the depth (1 m white, 60 m and the sky black), or the wet look's capsules |
| Stats on screen (v0.9.6) | FPS, CPU / GPU, memory, scene and camera mode, the clothes' wetness, the view and the frame, at the left, once a second |
| Where am I | Scene, camera mode, character, place, the clothes' wetness, frame: for reports |
| Heal, warm and dry the hero | Health, body temperature and the clothes back to full, warm and dry, once |
| Keep the hero healthy and warm | The same every moment |
| Dry / Soak the hero's clothes | The worn clothes' wetness to 0 or 100 (the HUD follows) |
| Wet look: wetness shown | The game's, or 0 / 25 / 50 / 75 / 100 % for the look only |
| Wet look: show the hero's capsules | The parts of the screen the wet look treats, in blue |
| Head follows camera: a fixed turn | Off, or the head held at -60 / -30 / 30 / 60 degrees |
| Game steps a second (v0.9.8) | The game's, 20, 30 or 60: a test of the pacing (everything runs faster; docs/FRAMERATE.md) |
| Frame generation: what the made pictures show (v0.10.5) | The picture; the places nothing landed on, in magenta (normally filled from the background beside them); the depth moved instead of the colours (near bright); or (v0.10.6) the pixels moved with a character's bone, a colour per bone (to check which bone each part follows); or (v0.10.8) the pixels moved with a thing that moved (not a character), a colour per thing; or (v0.10.9) the HUD's own pixels kept where they are, in green. In the gaps view (v0.10.9) magenta is stretched from beside, cyan taken from the step before's picture |
| Frame generation: each step in the log (v0.10.5) | Each step (depth taken, the hero's limbs, a cut) and each made picture (where in the step, how far the screen's middle moves) in the log |
| Frame generation: the HUD's boxes (v0.10.9) | "Only its own pixels stay" (default): inside a HUD box, a pixel stays only where it is the HUD's (it differs from the 3D picture taken with the depth unlike the scene just left and right of the box does), with a 2-pixel ring left to be filled; the scene seen round the icons moves. "Kept whole": the boxes stay as drawn (the old way, to compare: a dark or light rectangle round the icons when the camera turns) |
| Frame generation: the gaps behind what moved aside (v0.10.9) | "From the step before" (default): what was behind the hero (or anything that moved aside) is taken from the step before's picture, moved to the moment the same way (only its still background; nothing round the hero's head, whose hair writes no depth); what that picture did not see either is stretched from beside. "Stretched from beside": the old way, to compare |
| Frame generation: move the things that moved (v0.10.8) | On (default): things that are not characters and moved between two steps (a car, debris, a door) are put where they are at the moment shown; off leaves them where the step drew them, to compare |
| Frame generation: each moved thing in the log (v0.10.8) | One line per thing found to have moved: its key, places, where it is, how far it moved, the depth's precision there, how far off a rigid move, its box on the screen and depths. With the step log on, each step also says how many batches were drawn, matched, moved and why the others were not matched (new, at the eye, none near, on a character, a sprite or cut at the picture's edge) |
| Stats on screen: Pictures a second (v0.10.7) | With frame generation above 60: the pictures shown a second and the game's (the frame generation log also prints both each second, and each paced picture's moment in the step) |
| Save the next 6 pictures as shown (v0.10.5) | The next 6 presents as the window gets them (after SMAA and frame generation, before the enlargement), next to the memory card as `pictures-<date>.N.ppm`, with SMAA's edges and weights, frame generation's depth (`.depth.pgm` / raw `.depth.u32`) and its keys (`.keys.ppm`: gaps red, the HUD blue): attach them to a report |

Environment switches for tests (no menu needed): `PS2_FRAME_GEN=0/1/2` (off / smooth / predict), `PS2_FRAME_GEN_LOG=1`,
`PS2_FRAME_GEN_HOLES=1`, `PS2_FRAME_GEN_DEPTH=1`, `PS2_FRAME_GEN_AT=<0..1>` (every made picture at that point of the step: 0
shows each picture with the step before's camera, to compare with it), `PS2_PRESENT_DUMP=<vblank>,<base>[,<count>]`,
`PS2_WET_LOG=1` (each wet look / AO pass in the log), `PS2_FRAME_GEN_BONES_VIEW=1` (the bones view), `PS2_FPS_LIMIT=<n>` (0 no limit), `PS2_FRAME_GEN_BONES=TABLE,COUNT,MODEL` (hex: where the characters are; Raw Danger's 5EAC80,EB,F0),
`PS2_FRAME_GEN_OBJECTS=0` (the moved things off), `PS2_FRAME_GEN_OBJECTS_VIEW=1` (the moved things view), `PS2_FRAME_GEN_OBJECTS_LOG=1`
(each moved thing in the log), `PS2_FRAME_GEN_HUD_MASK=0` (HUD boxes kept whole), `PS2_FRAME_GEN_HUD_VIEW=1` (the HUD view),
`PS2_FRAME_GEN_FILL_BEFORE=0` (gaps only stretched), `PS2_FRAME_GEN_OBJECTS_TEST=<metres>` (a check of the whole path: everything that is not a character
is taken to have come that far along x since the step before, so the made pictures show the scene sliding while the hero and the HUD
stay; the real pictures are unchanged).
| Developers' debug menu, map select | The disc's own menus (Shift+F7, F7) |

## The launcher's build problems scan (v0.10.9)

While a game builds, the launcher shows the build's lines (Show details is on from the start; Hide details hides them) and scans
each line for words that look like a problem (error, fatal, FAILED, cannot, could not, not found, denied, missing...; warnings:
warning, skipped, retrying, timed out). When the build ends it writes `games\<game>\problems.log` next to `build.log`: the
version, Windows, the folders and the free space there, the disc image, how the build ended, then each flagged line with its
step and time. It is a scan for words, not a judge: not every line in it is a real problem (CMake's "could not find" for an
optional part, for one). The whole build stays in build.log, the launcher's own steps in launcher.log.

## The symbol map (v0.10.10)

`rd.py sym 0x2CBD10` gives what is known of an address (tools/rd_symbols.txt, or the nearest symbol before it) and every line of
docs/*.md that names it; `rd.py sym camera` gives the symbols with the word and the docs' lines with an address and the word;
`rd.py sym list` the whole map; `rd.py sym unnamed` the addresses the docs name that the map does not have yet.

## v0.10.32: the "missing code at 0x00000000" crashes

The game stopped now and then with `[ee] no translated code at 0x00000000 (ra 0x00000000)`, every register saved by a function
zero. Found with a fresh boot that crashed every time at frame 717 (the build's explore run: no system data, skip intro logos,
the title's 60-step words), then:

- `PS2_INTERP_RANGE=100000,2000000` (everything in the interpreter) still crashed: not a translation fault.
- `PS2_WATCH=1FFFD00,4` (writes to the per-frame function's saved ra) showed the slot never written with its return address in
  that frame: the stack pointer had moved under the function.
- A temporary check in the interpreter (a call whose callee comes back with another sp) named it: the call at 0x11E408, which
  [Engine text layer] makes the engine's host call 206, came back with sp 0x40 lower.

The cause: a host call that runs the game's code (the pause box under 206, the camera under [Free camera everywhere] 201 and
[Orbit camera] 203, [Head follows camera] 202, the message window, the subtitles call) can meet a thread switch inside that code.
The kernel then marks the pc (`kUnwind`) and every translated frame returns so the other thread can run; the host function went
on, and the dispatcher took ra as the next pc, so the thread carried on with the inner function's stack. Now every host call
stops at once when the pc is marked (system.cpp `guest_unwound`, dispatch.cpp), and the thread finishes the game's function when it
resumes. The gameplay crash in the report (under the free camera's call at 0x17C9B0) is the same fault.

## v0.10.32: the GS memory, written out

- `PS2_GS_DUMP=FRAME,FILE`: the GS memory (4 MB, as the console holds it; the GPU's copy is taken down first) when that frame
  starts. `PS2_GS_DUMP_AO=FRAME,FILE`: the same where the AO runs that frame, the 3D finished and its depth whole (the depth's
  address and format are printed). Read a buffer with the GS's swizzle (PSMZ32: block table Z32, column table 32); the two
  renderers' dumps can be compared word for word.
- `PS2_DEBUG_VIEW=N` starts with Settings > Debug's picture view N (1 the AO alone, 2 the depth, 3 the hero's capsules), for
  headless tests. The AO view shows in red the pixels the AO leaves out (the depth of screen effects).

## v0.10.32: finding what moves (memory diffs)

To find the variable behind something that moves (a scroll, a car, a counter), dump the whole memory on consecutive frames
from the same state and compare: `PS2_DUMP=ram_N.bin ps2run ... --load-state X --frames N` for N, N+1, N+2, then look for floats
whose change is the same from one frame to the next (numpy: `b-a` against `c-b`). Then `PS2_WATCH=ADDR,LEN` names the code that
writes it (a 128-bit store shows as a write of its first word: watch the whole quadword). Two runs from a state differ in the
heap (render lists, garbage), so compare only what changes steadily. The software renderer (`PS2_GS=cpu`, slow) adds
`PS2_TRACE_PIXEL=x,y` to `PS2_TRACE_DRAWS`: every draw that reaches one pixel, what became of it and the depth before and after.

## v0.10.32: the body in first person

- keys.ini `first_person_body = on` (Settings > Controls > *Body in first person*): the hero is drawn in the first-person view.
  The game fades him out there: the first-person state (0x1548B0) writes 0 to his fade (character +0x10C) every step; the engine
  puts 1.0 back from the first-person look's call (205) and from the camera's step (203), folds his head bone to its joint (the
  eye is inside the head) and moves the eye over the chest.
- `PS2_FIRST_BODY_EYE=AHEAD,DOWN`: how far the eye moves forward along the ground direction looked in and down (game units,
  default 0.22,0.04; 0,0 the game's own place, which looks down into the collar).
- keys.ini `first_person_fov = 90 deg` (Settings > Controls > *First-person view*): the first-person camera block's zoom factor
  (block 0x5FDC60 + 0x450), written like the follow camera's.

## v0.10.65: the recordings of December 30, second round: options that switched themselves, the shadow's flicker, water, rain, echo

| Note (recording) | Done |
|---|---|
| "the options are bugged in the game, it keeps switching on and off on it's own" (f022830) | the game's Options list had 68 rows and room for 64 since v0.10.64: each frame the value of every row is looked for in a table, and the rows past its end read what lies behind it as a value just set. "Debug tools" opened at the start, the names' look, texture packs and Extra voices switched. Reproduced with the old limit, gone with the new (96, and the list is cut at it) |
| "map names still with issue, still flashing" (f022830) | of two overlapping names only the nearer showed, and they took turns while the map turned with the hero. No name is hidden for another now: they slide apart, and each fades only by its own distance to the sheet's edge (or to him, with Names shown) |
| "a toggle enabled by default that hide the note texture" (f025470) | **Live map note strips** (keys.ini `live_map_notes = hidden / shown`): the strip of paper at each note and point of interest is left out, a dot marks the place. **Live map paper** (`live_map_paper = on / off`): the drawing alone, its pencil turned pale |
| "it's showing on minimap a save point, but there still no way to acess it" (f050734) | the game marks it from the story. **Live map survival points** (`live_map_saves = found / all`): shown once he has been within 12 m |
| "minimap text corruption" (f098087) | not seen here in his state. The floor's name is written with the game's font as last uploaded, and eight good letters were enough to take a sheet for it: the whole alphabet must be the one seen before now. The big "ZD =" lines in that picture are the developers' debug text (Settings > Debug); a state saved with it on brought it back, no longer |
| "weird shadow flikering" (f068211) | the shadow is the floor's pieces drawn again, cut anew, where they are not behind the floor. The two cuts are up to 40 depth units (a centimetre) apart, so part of a piece lost its shadow along a slanted line that jumped. The pieces are lifted by a fifth of a percent of their distance (`PS2_SHADOW_LIFT=UNITS`) |
| "check if water physics needs an adjustment due to high fps" (f061549) | it did: the waves are a grid moved once a step with the maps' own numbers (0x23BDB0: 0.02 a step, 0.97 left), so at 60 steps they ran three times as fast. Host calls 210 and 211 take a step of the right length and a third of the drops (measured: 7.2 swings a second before, 2.1 now). `PS2_WATER_STEPS=1` is the old way |
| "bad performance", "audit engine" (f090879, f102714) | at 3x the card is the limit: his own "Measure the graphics card" gave 16.8 ms a picture, a whole 60th. (1) That measurement left the submit thread off for the rest of the session (1 to 2 ms a picture): fixed. (2) **Hold full speed** (keys.ini `steady_speed = on / off`, on): below 57 pictures with the card the reason for three seconds, one resolution step down; up again when there is room, never above the one chosen; `[steady]` in the log |
| "improve rain shader" (f095949) | **Rain** (`rain_look = improved / game`): five shells of fine streaks from 1.6 to 26 m, behind whatever is nearer, and rings where drops meet the ground; as hard as the map's rain, only where he is rained on (gs.wgsl `rain_air`, `rain_ring`) |
| "expand sounds reverb effects, EAX ... based on the environment dinamically" (f055301) | **Reverb: the place's / the game's / off** (`reverb = place / game / off`). How far the walls and the ceiling are is measured from the picture (areas of what is drawn, by distance), what they are made of comes from the floor's name; first reflections as far apart as the walls, then a tail. For steps, doors, shouts and noises (the chip's voices), not the streamed sound |
| "contact shadows defaults to ON, extra voices defaults to ON" (f027638) | both, and once in an existing keys.ini (`keys_version = 3`) |
| "this GUI have priority and can be only closed by a ENTER or ESC" (f093086) | F9, the mouse and a controller no longer close it, no other note takes its place, and it shows over the menus |
| "on noclip mode, the player is invincible to wetness" (f095232) | clothes get wet and dry, warmth goes as the game has it (never under a tenth); only his health is kept |
| "more lively facial expressions" (f043236) | a start: sighs, lips that part, teeth that chatter in the cold. The faces while playing have six to eight points and are painted: brows and eyes need the picture itself bent (ROADMAP 23) |
| "replaces 2d textures cards of humans with 3d identical low poly models" (f065516) | ROADMAP 24 |

Tests: `PS2_RAIN_TEST=0..1`, `PS2_STEADY_TEST=FPS,BUSY`, `PS2_ECHO_LOG=1` (each place as measured), `PS2_FACE_LOG=1` (the faces' points), `PS2_LIVEMAP_LOG=1` (also the font sheet).

## v0.10.64: the recordings of December 30: one-second freezes, the drawing thread, the live map's names, the crowd

| Note (recording) | Done |
|---|---|
| "bad performance" (f042593, f057767; slow reports f3154, f17433, f27610) | Three things. (1) **Freezes of a second**: 18 saves of the live map's settings failed ("the file is used by another process"), each after 20 tries 50 ms apart on the window's thread, which draws the game (the "1.0 console frames/s" lines of f3154); the settings were lost too. keys.ini is written on a thread of its own now (window.cpp `keys_writer`): changes close together are one write, a held file is written in place, and tried again after 2 s if that fails. (2) **The pictures are handed to the graphics card on a helper thread** (gpu.cpp `post`): upstream leaves it off on Windows (measured there on a laptop with two fast cores; + 14 % on a 16-thread desktop with Linux); on by default from 12 logical processors now. In the reports the game always waited for the drawing thread while the card was a third to a half busy. Not measured on Windows yet: the next slow report says. (3) the palettes read for the replaced textures through a table (three times less time; 14 million colours checked with `PS2_CLUT_CHECK=1`, none different) |
| "minimap flashing names" (f005348) | a name came and went the moment its point crossed the sheet's edge, and lay over others and over the torn edge: turning, they flickered. Each name has a state now (quickmenu.cpp `place_live_map_names`): it fades in a quarter of a second, needs a little more to come than to stay, keeps its side of the note, lies on the sheet, and of two that overlap only the nearer shows |
| "options to change the appearance of the text, size, color, format, making appear when the player is near" (f023085) | Settings > Game and the game's Options: Names' size, colour, style (band, outline, shadow) and Names shown (all, or within 5, 10, 20 or 40 m) |
| "every setting present in the GUI F1 should appear on the native pause menu setting" (f010295) | they were there, on six pages only Tab, L1 and R1 turned, which nothing said: in the pause box the pages are one list now (Down past the end is the next page, the last line names it, the title counts them) |
| "exit button is bugged" (f011410) | the question's Yes and No stood left of its frame: they use the list's column, which the PC rows' wider box moved. The game's own column while it asks (the box's state 2, +0x8C) |
| "character shadow changing more lighting in the scene" (f016362) | *improved* softened whatever is read from blocks 0x34C0 and 0x38C0; the game's own glow (the picture at 256 x 128, darkened by 0x1E, blurred back and forth with 0x36C0, added over the screen) lives there too, so the glow grew wider and weaker all over the room. Only triangles reading the shadow at its declared size count now (512 x 256 at 0x34C0, 256 x 128 at 0x38C0): 413 pixels round his feet change instead of 118,000 |
| "2d crowd is flickreing" (f026951) | the cards were known by a matrix equal to the camera's bit for bit; some go through the vector unit once more and come out a last digit off, which ones changing with the angle. Equal within 0.0005 now, and the camera is noted as the game sends its list too (dmac.cpp) |
| "news report dont have audio in the game file?", "the jp version has audio for the reporter" (f044780, f046810) | the US disc has no voice for them, the Japanese disc does (heard with Japanese voices on). Left as it is: a voice pack of its own is planned under Extra voices |
| "some females don't have jiggle", "stephnnie dont have" (f038702, f055384) | looked at, nothing changed: the log has Stephanie's regions made and working; standing still they move 0 to 0.4 mm, the others up to 23 mm when they walk. The rule stays: adults only; students, kids and women whose age the game leaves open never |

| Variable, setting | What it does |
|---|---|
| Settings > Debug > *Pictures sent on a helper* (keys.ini `submit_thread` = auto / on / off), `PS2_GPU_SUBMIT_THREAD=0/1` | the helper thread, from the next start |
| the `[slow]` lines and slow.txt | now with the drawing thread's time a picture in each call that can hold it (finish, submit, present, next screen picture, read-backs, the helper), the threads' loads always, and the waits of that second only (they were added up since the last line: "window 408 ms a picture") |
| `PS2_CROWD_LOG=1`, `PS2_CROWD_SENT=0` | how near each matrix comes to the camera's; the note at the game's list left out |
| `PS2_SHADOW_SOFT_LOG=1` | what the improved shadow softens |

## v0.10.63: the flashlight's and the lanterns' light

| Note (recording) | Done |
|---|---|
| "light emiters - improve lighthing effect with dynamic lighthing and improve radius" (f151351), "more light emiters" (f165919) | the hero's lantern and flashlight: the game lays one flat colour inside a volume. Settings > Picture > **Hand light**: *soft* (the default) works the light out per pixel, or *the game's* (docs/GRAPHICS.md, "The hand lamps") |
| "low performance" (f183813), "too much water the game lags?" (f187668) | read again: the graphics card is 65 to 95 % busy in these recordings, so at 2x the card is the limit there, not the emulation as v0.10.59's note says. Nothing changed for it yet |

Switches for tests: `PS2_HAND_LIGHT=0/1` (the setting), `PS2_HAND_LAMP=matrix,table,size,count,kinds,kind size` (the launcher sets it
for the US program and the Enhanced Edition; without it the setting is not offered), `PS2_HAND_LIGHT_TUNE=strength,reach,width,spill`
(1,1,1,1). A run's last `dispatches` line counts `hand_light`.

## v0.10.62: the crowd's cut-out people stand upright

| Note (recording) | Done |
|---|---|
| "2d sprits following camera, could something be done?" (f046138, the banquet hall seen from above) | the far people are cards that the game turns to face the camera (their matrix is the camera's rotation, docs/GRAPHICS.md, "The crowd's cut-out people"): from above they stood up towards the camera. Settings > Picture > **Crowd cut-outs**: *upright* (the default; the card stands on its feet and turns only round the vertical, leaning back towards the camera 15 degrees at most) or *face the camera* (the game's). Also in the game's Options list |

Switches for tests: `PS2_CROWD_CARDS=0/1` (the setting), `PS2_CROWD_CAMERA=60BF60` (the camera's rotation rows; the launcher sets
it for the US program and the Enhanced Edition, none: the setting is not offered), `PS2_CROWD_LEAN=degrees` (0 to 80, 15).

## v0.10.61: every Japanese picture checked against the discs

`rd.py texdiff [--us-iso US.iso --jp-iso JP.iso] [report.tsv]` (tools/rd_tex_diff.py) compares the US and Japanese discs file by
file and picture by picture, and says for each picture the Japanese disc draws otherwise what shows it in the Enhanced Edition's
Japanese look, or why nothing does (the kinds are in the tool's help; the report's lines name the file, the picture and the US
picture it goes on). From the first run (docs/VERSION_DIFFERENCES.md, "Every Japanese picture"):

| Found | Done |
|---|---|
| four heads the US character models draw from their own renamed copies (TEX\\22013, 22025, 22035, 22123), whose Japanese pictures (10019, 10087, 11203, 10089: black hair, brown eyes) were on no list; found from the models' material records (1, 0, then the texture's number) | added to tools/jp_textures.txt as faces |
| 13 face pictures had no override, only the disc's swap (seen once the game loads them again): the same picture is on the character select screen (CHARSEL.DAT 26, 28, 30), which the menus' rule kept out; three more (TEX\\22016, 11198, 11508) are 4-bit or 32-bit in the Japanese release where the US one is 8-bit | faces go there too (a face has no words); the Japanese picture is decoded in its own kind |
| the maps' pictures were paired place by place, same size and kind only: 174 signs the Japanese release keeps as 4-bit where the US one is 8-bit ("SAFETY FIRST", "DANGER", the banks, the petrol prices...), 8 maps with a picture more or less (every picture after it compared with the wrong one), AREA04\\M4_03_00 in another order, signs drawn at the next power of two (64x48 in 64x64) | matched by look now (tools/rd_jp_overrides.py match_file): 71 more pictures in the list (faces, hair, signs), and 7 wrong ones out (M4_03_00's clouds and sparks put on each other, a juice label on a stone wall) |
| 827 of the Japanese maps' 4-bit pictures say "32-bit layout" in their header | they are in rows already (they decode to the US pictures as they are); the hybrid disc's swap takes them too (tools/rd_hybrid.py) |
| left as they are | the Columbia logo (TEX\\11717: only the Japanese models have a material for it) and five Columbia banners the US maps have no picture for; a clock where the US station has its name sign (another shape); a marble wall only the Japanese map has; a road sign drawn on another sheet; 15 pictures whose key the US disc shares with other pictures; the menus' and screens' 468 (English words and layout drawn on them, v0.10.13); the Japanese font and the test films (docs/BETA_FINDINGS.md) |
| the European disc | no picture of its own in the maps: its credits name 505 Games' team instead of AGETEC's, its menus read BT (body temperature) for TP, and its title and boot screens are PAL; none is a Japanese-look picture |

The launcher makes the Japanese pictures' list again once (`jp_index.v4`, in the background at the next start, a few seconds).

## v0.10.60: the notes' names on the live map, PC save texts, mouse look in crawl spaces, out of breath

| Note (recording) | Done |
|---|---|
| "these little reminders on the map would be useful to appear on the minimap also with the text they represent" (f059563) | a point's mark (kinds 4 to 6 of the floor's record, 0x24 bytes each) has its name at +0x14, then its three descriptions by state (+0x18 to +0x20); the map screen shows the name when the point is picked. The live map now writes each shown point's name beside its note, at the screen's size on a dark band ("Table 9", "Center Table", "Survival Point"; "NULL" ones and a point's second state left out). Settings: Live map notes NAMED / PLAIN (keys.ini `live_map_labels`; also on Settings > Game > LIVE MAP). Checked from the recording's memory: 21 marks, 14 names after the doubles |
| "PS2 game saving mechanic needs to look like a PC native save feature, without the console GUI saying it's a console" (f019194) | the save and load screen's texts are the overlay MCMENU's words at 0x73DDD0 on ("Checking memory card (8MB)(for PlayStation 2) in MEMORY CARD slot 1 ... or switch off the console"). Once the overlay is in, 18 of them are written over with a PC's words, each in its own place and no longer than the one it replaces ("Checking the save data... Do not close the game.", "Not enough free disk space to save. At least 300KB is needed.", "Prepare the save folder?"). The game draws them from there (checked with the recording's state). `PS2_CONSOLE_SAVE_TEXTS=1` keeps the console's |
| "add option by default to use mouse look while crouching inside a hole, right now it's wasd to look around" (f068782) | the crawl space's camera is mode 9 (data.csv `camera_mode`), which looks with the left stick like first person; the mouse now drives it the same way (`PS2_MOUSE_LOOK_STICK_MODE`, 9 by default, 0 off) |
| "player and partners and npcs should have a more alive facial expression doing stuff in game, for example running" (f063744) | out of breath: each body's head speed (its jaw region's centre) builds an effort while above about 3 m/s, fading over several seconds after; with it the mouth opens and closes with each breath, faster the harder (under any line spoken). Checked on the recording (`PS2_BREATH_LOG=1`): the hero ran at 4 to 6 m/s, the effort rose to 0.58 and the mouth to 0.24 |
| "fast water physics" (f173594) | the flowing water's scrolls (floats in the map's data that move by a fixed amount each step, -0.0017 to -0.01) are moved by the animation player (0x324ED0), whose rate the 60-step table already scales (0x48DC74); not shown to be wrong yet |
| "make sure every jp texture is imported" (f076058), "light emitters", "2d sprites following camera" (f046138) | not done in this build (the textures: v0.10.61; the 2D sprites: v0.10.62) |

## v0.10.59: wet and cold at the PS2's pace, fixed cameras in rooms, water seams, high frame rates

| Note (recording) | Done |
|---|---|
| "game tickrate is too fast, the logic to incapacitate the player based on the wet level is increased ... you die faster" (f196256) | the build steps 60 times a second (G+0x24C = 1, data.csv `vblanks_a_step`); the 1,245 frame-rate words come from the European program, and the wet and cold rates are not among them. Found with `PS2_WATCH` in the Dec 24 rain (r26 6857): the clothes' wetness (thing +0x30) is raised at 0x1B3258 by the rain's rate x a difficulty factor (0x187CD0: the table 0x3AAFF0, read only by the two wetness functions 0x1B2FA0 and 0x1B3554), +0.040 a step; the body temperature (hero +0x370) falls at 0x14A924 by a rate made over two constants (gp-0x7DA0 = 15.0 and gp-0x7DA4 = 1.5, read nowhere else), -7.04 a step. At 60 steps both ran 3 times as fast as on the PS2. patches/framerate/SLUS-21501_60steps.pnach (and 30steps, x2/3) now has the factor x1/3 and the divisors x3: checked, +0.0133 and -2.35 a step. (Data words: no translation again; the build picks them up) |
| "fixed cameras option to disable fixed cameras is not working" (f045466) | the switch left only camera mode 10; the rooms seen from a corner (this recording's: a back room) are mode 8. Both are left now (`PS2_FREE_CAMERA_ALSO`, 8 by default, 0 for 10 alone), and the kind left is the one put back when the setting goes on again. Checked with the recording's state (`PS2_FREE_CAMERA_ON=1`): the follow camera behind the hero |
| "water shaders with black seams" (f118967) | the contact shadows: the flood's water lies a few centimetres over the floor, and its edge counted as something standing over it (a dark line round each piece of water). The occluder must be 6 to 14 cm nearer now (was 2 to 6): the seams are gone, the feet in the party keep theirs |
| "THE now button on the GUI does nothing for all the options" (f034984) | the actions ran, but their answer goes to the note line, and since v0.10.57 the pause box's DEBUG page showed each line's description in its place: nothing seemed to happen. A fresh answer is shown there for 4 s now |
| (asked) "audit code for bugs and fix issues related to high fps support" | the window's loop runs once a present (240 a second and more above 60 with frame generation), and things in it counted passes as 60ths of a second: the live map's and the dynamic HUD's fades (more than twice as fast at 144), the live map's repaint cadence, and the Options list's one-second check (60 passes: a quarter second at 240, so the painted words could be dropped for text). All by the clock now. With no limit and a swap chain that does not wait for the screen the loop spun at full speed (a whole core away from the emulation, poll() thousands of times a second): it waits a millisecond now, and poll() runs at most every 2 ms. Checked as unaffected: the game's own timers and the engine's (they count the console's 60 refreshes), the mouse (by time), frame generation's fraction (by the steps' clock) |
| slow reports f148030, f158618, f168731 (the flooded first floors, 25,000 to 37,000 shapes a frame at 2x) | the game's own step overran the refresh there ("game steps 20 of 60" at 60 console frames): the emulation's work, not the card's. Not changed here |
| "fast water physics" (f173594) | likely the same family as the wet rate (the water's own per-step numbers, not in the table); not found yet |
| asked, not done in this build | the live map's reminders with their words; a PC-style save screen; livelier faces while running; mouse look while crouching in a hole; every Japanese texture; more and better lights; 2D sprites that turn with the camera |

## v0.10.58: the live map on Settings > Game, the mouse wheel's choice, menus clicked

| Note | Done |
|---|---|
| "I can't find the minimap options" | v0.10.57 had put them at the end of the game's Options list (the rows the game draws), far down; they are now also on the F1 menu's **Settings > Game** tab under the title LIVE MAP (size, scale, corner, opacity, name, shows, stays, in scenes, driving, turns, floor parts), each with its description under the list. Enter, a click or the arrows step them round |
| "add a option to add what you like to the scroll mechanic ... speed modifier ... camera zoom in and out ... or a fov in or out, the player choses" | Settings > Camera > **Mouse wheel** (keys.ini `mouse_wheel = pace / zoom / fov`; also in the game's Options): **walk / run** as before; **camera zoom**: up brings the follow camera nearer, down farther (the orbit camera's call scales its distance by e^0.12 a notch, the same angle, 1.5 to 12 m; the game's follow glides it there and keeps it off walls and under ceilings; needs Camera up / down on "circles the hero"; in the first-person view the wheel narrows or widens that view instead); **field of view**: 2 degrees a notch (the first-person view's own while it is up), written to keys.ini once the wheel rests. A party test (`PS2_CAMERA_ZOOM_TEST=-0.6`): the camera came nearer and stayed |
| "make possible to use the mouse to click on things, MENU etc" | the pause box (v0.10.33) and the F1 menu took clicks already. Now also **the title screen's list** (START GAME, LOAD GAME, TUTORIAL, OPTION, EXIT: the pointer moves the cursor, a click chooses; rows measured at x 496 to 640, y 279 and every 22 in the game's picture) and **the game's Options list** with the PC rows (the pointer moves the cursor; a click on a PC row sets the word clicked, or steps a spinner back left of its value and forward right of it; on the game's own rows a click is Cross, or Left / Right on its two words). While one of these menus is up the left button is its click and not the game button it is bound to (Circle by default, which backed out of the menu) |

## v0.10.57: the Debug tab tidied, the live map's settings, the characters' shadows, cut subtitles

| Note | Done |
|---|---|
| "subtitles seems to be cut off" (recording f036928) | its own pictures: the first and last words of each line missing ("o, not yet", "vacuating"), and a replay of its state at 1x showed gaps in the line ("b     rother!"). After the TV report the game had moved the message windows' font sheet from block 0x3718 to 0x3775, inside the HUD's texture range (PS2_HUD_TEX 3700-3800); `PS2_HUD_TEXT=3718` no longer matched, so a line's end letters were taken for the HUD again: narrowed towards the screen's edge in widescreen and faded with the dynamic HUD. The font is now known by its shape (gs.cpp hudfade::is_hud): a 512 x 512 4-bit sheet read in its 384 x 384 corner is a font wherever it lies. Checked with the recording's state: the whole two lines, no gaps |
| "black bars dont work anymore" (same recording) | keys.ini has `black_bars = 0`, which leaves the cutscenes' bars out (the picture fills the screen): that is what the recording shows. A replay with the bars at 100 draws them; nothing found broken. The cut letters above sat on the bottom bar's place |
| "tv report with no audio" (f029154, f030277) | the TV report's lines have no voice in the game itself: their message records (window 0x629740, +0x78 a line each, +8 the voice's name) carry a 0 where a voiced line names its file (MES_02_03_00_133_EVE and so on). The US disc plays nothing for them (v0.10.64: the Japanese disc does); the unvoiced lines' dub (dub\final_text, not ready yet) is what would give them a voice. The sound written to a file in the replay was the rain alone |
| "the player shadow option should default to the game originals, the slanted is ugly and dupped ... an improved original option would be enough" | Settings > Picture > Characters' shadows is now **the game's** (the default) or **improved**; slanted, soft and dark left the settings (keys.ini `soft`, `dark`, `slanted` read as improved; `PS2_SHADOW_SLANT=1` and `PS2_MESH_SHADOW=1/2` stay for tests). Improved is the game's own shadow, the same shape in the same place, with soft edges: its two passes read the shadow picture through nine taps (gs.wgsl sample, gpu.cpp kSoftShadow on the floor's reads of blocks 0x34C0 and 0x38C0), and the darkening pass's alpha test (it passes where the picture's alpha lifts the vertex's 0x7F, a hard edge however the picture is blurred) becomes a coverage that fades the darkening at the edge |
| live map defaults: scale 1, top left, every part of the floor off | scale 1 and "the parts found" were the defaults already (the recording's keys.ini had `live_map_zoom = 3`); the corner is now top left by default |
| "the minimap options could go into the normal options" | the game's Options (Settings) had most of them; the opacity, the name bar and "every part of the floor" joined them, and the live map's rows left Settings > Debug |
| "add a toggle that remove the bar with the level name" | Settings: Live map name on / off (keys.ini `live_map_name`) |
| "fix possible corruption with the map name" | the name is written with the game's font from its last upload at blocks 0x370F / 0x390F; the game moves its texts' sheet (above), and other pictures can land there. A sheet is taken only when it reads as the font (the space's cell empty, the capitals' inked and wider than the full stop), and the last good one is kept |
| "change the opacity of the map" did nothing | two faults: Enter alone only went up, so at 100 % (the default) it stayed there (the same for the scale at 3); and the corner map was painted again only when something else changed. Both wrap round now, and a change of the opacity or the name bar paints it at once |
| "cant test soft regions" | the test held the regions 8 cm up: from the play camera that is a few pixels (a party test: 11 pixels changed). 20 cm up and 12 forward now, on and off every half second |
| "re-arrange debug toggles, it's not tidy" | Settings > Debug in groups under a title each (screen and reports, the hero, bodies, places, light and HUD, frame generation, GPU, textures, texts and voices, from the next start), a short name per line (the lines are cut at 40 letters) and the whole description under the list for the highlighted one; the cursor passes over the titles |
| "add more hidden debug used in the project" | the group **From the next start**: the project's switches read once at the start, kept in keys.ini `debug_env` and set to 1 when the game starts again (one set by hand is left as it is): PS2_HUD_LOG, PS2_LIVEMAP_LOG, PS2_SHADOW_LOG, PS2_SHADOW_FIT_LOG, PS2_SHADOW_PASS_DIAG, PS2_CULL_CHECK, PS2_POST_LOG, PS2_RT_LOG, PS2_FILTER_LOG, PS2_WET_LOG, PS2_TALK_LOG, PS2_HERO_BONES_LOG, PS2_MESH_SHADOW_LOG, PS2_PROMPT_DIAG, PS2_SPU2_COUNT, PS2_TRAP_UNMAPPED. A `*` beside a switch: it differs in this run |
| slow report f46662: "the game made 0 of its 60 steps" at 57 frames a second | the game was paused or waiting (no step at all at full speed): not counted as slow any more. f27512 (M2_03_00, 51 of 60 at 2x, 36,000 shapes a frame, the GPU 70-78 % busy) is a heavy place at 2x |

## v0.10.57 (docs only, before): going over everything left

| Item | Result |
|---|---|
| "PS2 post processing filter needs scaling to accommodate resolution scale?" | checked, it already does. The colour filter is per pixel (each sample's colour and depth through the game's palettes, no neighbour read); the depth blur is drawn with offset copies in game coordinates, so they scale with the picture. Measured: the relief centre and the tutorial's rain glow at 1x and at 3x reduced to 1x differ by 1.9 and 2.1 of 255 on average (the 3x only sharper) |
| a bone-ready guard so the scenery's screen sides can be relaxed | tried and taken back (docs/RE_TARGETS.md): the byte at a drawn model's +0x1B6 is not a "built this frame" flag, and the draw that broke comes another way than the one call of 0x3288F0 at 0x32CDFC. The culling stays as it is (the characters' sides only), which is safe |
| the flood water too fast at 60 | looked at with the December 17 recording (the street flooded in front of the taxi): four RAM snapshots a frame apart, every value that moves by a constant step; the one that looked like a scroll (0x680744, -1/1200 a frame) belongs to an object written by 0x236CC0 among what look like volume and pitch fields, not the water. Not found yet |
| character light, subtitles flashing, skirt, first-person camera, jiggle | done in earlier versions (v0.10.44, v0.10.45, v0.10.46 notes) |
| still open | the near plane's triangles (need clipping in or after the vector programs), shadows on walls and the fronts of steps, the collision mesh's layout, the tutorial's walk-in at 60, the rest of docs/RE_TARGETS.md |

## v0.10.56: the recordings of 2026-12-27

| Recording | Cause | Fix |
|---|---|---|
| f020358 "shadow is ugly and duped, with missing parts", f026729 "one shadow is finer but the other is mangled" | the slant sheared the world-to-screen matrix (data 52-55), which the skinned bodies use; a character's rigid pieces (the head, the hair) are drawn with their own object-to-screen matrix at data 48-51 (= inverse(data 44-47, world to object) x the world's), so they kept a shadow from straight above: a second blob at the feet, and a slanted body without its head | for a rigid piece 48-51 is rebuilt as inverse(44-47) x the sheared matrix (checked against the game's own: its 48-51 equals inverse(44-47) x 52-55) |
| f039261 "these pixelated shadows need to go" | the shadow picture is 256 x 128 round the casters near the hero (in the party about 4.4 by 3.7 m, 1.7 cm a texel); at 2x and 3x it is drawn at that scale and the floor already reads it with bilinear filtering (TEX1 0x260 / 0x60, checked) | the head and hair fix removes the ragged second shapes; the picture's own size stays (docs/RE_TARGETS.md: no free graphics memory for a bigger one yet) |
| f035515 "AO and contact shadow are noisy" | the AO was worked out once per game pixel and laid flat on all its samples (9 at 3x), its sparse samples showing as dots along edges and in corners; the contact shadows were on or off at a hard 3 cm, one column of pixels each | the AO in two runs: per game pixel into the scratch area, then laid on each sample through a 3 x 3 blur weighted by the sample's own place in the pixel and by depth (edges stay sharp); the contact shadows eased in (2 to 6 cm) and averaged over three columns |
| f031664 "misplaced red barricades on the minimap for later state of the map" | the marks of kind 3 (the barricades and blocked ways, icons 3, 4 and 5) were always drawn; ATL_01_01_01 has fifteen, one per story moment, and only one's flag was set | kind 3 waits for its flag like kinds 4 to 6. RE on the way: 0x220E58 draws only the marks of kinds 4, 5 and 6 (every other kind is skipped there) |

| Variable | What it does |
|---|---|
| `PS2_SLANT_DUMP=1` | the data quadwords 40 to 59 of a rigid and a skinned batch of the shadow pass |

## v0.10.55: the first three RE targets

docs/RE_TARGETS.md, "Findings so far": the v0.10.50 breakage was a model drawn before its bones were rebuilt for a new model (the
bone walk ran into the next object of the pool), not a full buffer; no free RAM (the zero area at 0x1848000 is the map's load
area); the slanted shadow's picture is sharp enough (1.5 cm a texel); the floor's height on a triangle is 0x2F1350 (with the
point-in-triangle test 0x2F1400, the collision code at 0x2F1000 to 0x300500); and the vector programs' clip (data 36 to 39) is
exactly the screen, so the near-camera triangles are lost at the near plane. Tried and taken back: widening that clip (it would only
draw more off-screen triangles).

| Variable | What it does |
|---|---|
| `PS2_VU_DATA_DUMP=1` | a main-pass batch's 64 vector data quadwords, once (the layout: 1 the place, 4-35 the bone palette, 36-39 the clip matrix, 40-43 the viewport, 44-47 world-to-object, 48-55 the screen matrix, 56-59 the view, 60 the colour scale) |

## v0.10.54: shadows on stairs and slopes, the place's light, the RE list

Characters' shadows **slanted** (now the default): the game's own shadow, whose picture it already lays on the real floor pieces,
with the bodies in that picture sheared along the place's light (docs/GRAPHICS.md, "The game's shadow, slanted"). RE on the way:
the shadow pass's batches (untextured, regs 0x41, w = 1000 at the place), the fit's bounds (render block +0x270 to +0x284),
the floor pass (kind 4 at +0x1A0 against the scene block's +0x540, 0x311250), the floor's texture setup (0x32D1E0 from +0xA4C),
the picture's copy (0x32D560), and the light record's second light (+0x10) as the place's direction. A first look at a cut-off
tail was only the default light being nearly overhead (a lower test light showed the whole body to the wall).

| Variable | What it does |
|---|---|
| `PS2_SHADOW_SLANT=0/1` | the slant off or on, whatever the setting |
| `PS2_SHADOW_SLANT_REACH=F` | the fit widened F times the slant's reach (default 1) |
| `PS2_SHADOW_PASS_DIAG=1` | logs the batches drawn from far above (every 60th frame) |
| `PS2_SHADOW_FIT_LOG=1` | the fit's block, kind and bounds each second |

docs/RE_TARGETS.md: the list of functions and systems worth reverse engineering next, what is known and what each would unlock.

## v0.10.53: the ambient occlusion on people

The AO's test for people (v0.10.44: a neighbour a few cm in front shades the pixel, for an arm over the chest, the coat's folds, a
collar) never had its strength: its share (0 to 0.8) was compared with the creases' *sum* and then divided by the 16 or 24 samples
with it, so it gave at most a twentieth of what it should. Put in the right order it also showed why it had been one-sided: on a
floor seen low, every neighbour below is a few cm nearer, and the floor greyed all over. Now it is two-sided like the creases, on
four pairs at a third of the radius: a sloped surface cancels (one side nearer, the other as much farther), a fold does not; each
side must be less than 30 cm in front, so a person still leaves no halo on the wall behind. Checked with Settings > Debug > Picture
shown: AO alone, in the office corridor and the relief centre: floors clean, the stairs' and skirting's creases firmer, the legs,
the arms against the body and the coat's edges shaded.

## v0.10.52: uncapped in one choice, and the on-hold list gone through

**Uncapped frame rate with normal motion.** The game's world keeps its own steps (60 a second in the Enhanced Edition: its speed is
set by the constants of that step, docs/FRAMERATE.md); the pictures between the steps are made by frame generation, by the clock,
up to the pictures-a-second limit. Settings > Display > **Pictures a second** above 60 (or *no limit*) now turns frame generation on
(*follow*) when it was off, which only gave 60 before ("takes effect with frame generation on"). A game that steps faster than 60
would need every per-step constant again (about 1245 words for 60, from the European program's 30) and the emulated processor at 4x
its clock: not done, the made pictures are the way above 60.

**The on-hold list** (what was done, what needs a recording):

| Item | State |
|---|---|
| Keyboard keys in texts and menus | fixed (v0.10.51) |
| Finer field of view | done (v0.10.51) |
| First level black screen, exploding vertices | fixed (v0.10.50) |
| Triangles missing very near the camera | looked at: the camera's clip-box table (0x3A83E0, 0x3A8400: 2047, 2047) is read every camera step by 0x2D7D20, but changing it (wider and much narrower) changed no pixel, so the per-triangle limit is in the vector programs' own data. A wider GS range in the renderer was tried and taken back (nothing to check it on). **Needs an F9 recording** where it shows |
| The flood water's flow at 60, the tutorial's walk-in a third quick at 60 | the water plane's code (0x11AA60, "WaterPlane (PackNo %d)") is the same in the European program but for addresses and has no per-step constant, so the flow is elsewhere (likely the area's own code or its texture animation). **Needs an F9 recording or a quick save beside the flowing water** |
| Maps missing from the minimap | needs to know which map: an F9 recording there, with Settings > Debug > *Live map: every part* on and off |
| The characters' shadows on stairs and slopes, the place's own light direction; AO on characters | open (the shadow lies on the plane under each character's place) |
| The crash at f9147, black spots in the rain | not seen since; a report from v0.10.52 if they come back |

## v0.10.51: the keys in the game's texts again, finer field of view

*"Keyboards keys are not showing in text messages and UI's, in older builds it worked"*. The key caps are made into the game's font
picture and the menus' button pictures (tools/rd_prompts.py, docs/ROADMAP.md "PC keys in the game's texts"). Two ways they were lost:

| Cause | Fix |
|---|---|
| After a loaded state or quick save, the font was never matched: the engine names a picture by what the game sends, and a state holds only the 512 x 512 page the 384 x 384 font sits in, so the page's name was tried and the font's never | the page's 384 x 384 corner is named too and matched against the font (once per page and loaded state); the menus' pictures matched as before. Checked: the map's help line after a state load shows Spc OK, Q CANCEL/EXIT, E POINT SELECT, Esc MAP SELECT |
| A button with no key of its own gave an empty name, which clears the symbol's box and draws nothing in it | the default key's name is used then; the log says once what the texts show (`[keys] the game's texts show the keys ...`, or why the symbols: key prompts off, a controller in use) |
| A controller's trigger resting pressed (or reported at its far end by some drivers) counted as "a controller in use" and took the keys away | only the sticks and the buttons count |

| Variable | What it does |
|---|---|
| `PS2_PROMPT_DIAG=1` | logs each picture override found (its name, whether it is the key prompts' font), the caps drawn with their key names, and the font's names tried after a state load |
| `PS2_PROMPT_LABELS="Spc,Esc,E,Q"` | the four key names without the window (headless tests) |
| `PS2_PROMPT_LABELS_AT=FRAME` | names the keys only at that frame (a test of the font made again when the keys change) |

**Field of view**: Settings > Camera and the first-person row step by one degree from 30 to 130 (the game's own past either end);
held (steps closer than a fifth of a second, after the fourth) they go by five.

## v0.10.50: the first level's black screen (report f3925)

The report: heavy slowdown in the first level, a black screen, sound cut, exploding vertices. Its log showed the warp (Map select) to
AREA01\M1_01_00, the City Hall party, and right after the map loaded the characters' bone pointers holding picture-like words
(0x71717171, 0x10000000, 0x43000000): the bones went wild, VIF1 lost its stream, and the game thread spun on the DMA registers (52 %
of the profile in slow_ld32 through dmac::read), so the game's steps fell to 0 to 4 a second while the window still ran at 60.

Found headless: the warp to M1_01_00 broke from every place tried, any gate, with every hook off but the warp; other maps were clean;
culling "the game's" (mode 0) and "generous" (mode 1) were clean, "edges kept" (mode 2, the default) broke. Two things were wrong:

| Cause | Fix |
|---|---|
| The generous test spread the eight corners by 1.3 in the game's memory, called the game's test, and wrote them back; the game can switch threads inside that call, and while a map loads its loader reuses that memory for the new models, so the write-back could put old floats over a model just read | the hook only reads now: the spread box is tested in the engine with the game's own rules (vclipw over the corners, the objects' 0x2D8720 and the map nodes' 0x2D8680), the game's test runs on its corners untouched; `PS2_CULL_CHECK=1` compares the engine's rules with the game's answers on the same corners (40 000 tests, none differ) |
| "Edges kept" took the screen's sides away from all five of the game's inline tests; in a crowded place the scene's models (0x311AE8), 0x3133B0 and 0x327348 together made more drawing than the game's fixed buffers hold, and the overflow ran over the characters' bone records (a cursor at 0x700670 walked into 0x10000000, then 0x43000000) | each test has its own switch word now (0x7F14, 0x7F16, 0x7F18, 0x7F1A, 0x7F1C, the pnach's [Culling]); only the characters' test (0x311224) loses its sides, the ones animation, cloth and hair push past their boxes. The scene's models are tested with the camera's own matrix, which follows the field of view |

| Variable | What it does |
|---|---|
| `PS2_CULL_SIDES=MASK` | which of the five inline tests lose their sides in modes 2 and 3 (bit 0 the characters' 0x3111D8, 1 the scene's 0x311A94, 2 0x313364, 3 0x318C04, 4 0x3272FC; default 0x01). Testing them one at a time after the warp: any one or two are fine, bits 1, 2 and 4 together overflow |
| `PS2_CULL_CHECK=1` | counts the engine's box test against the game's on the same corners (prints every 20 000 and the first differences) |

Checked: the warp into the party map with the report's settings (culling 2, characters' shadows on, every hook on), 25 s there with
the hero walking: no unmapped access, no bad bone, the stream whole, the party drawn. Not caused by the body language, the faces, the
characters' shadows or the engine merge: each was ruled out by turning it off.

## v0.10.49: the PS2 filter on its own

| Note | Done |
|---|---|
| "PS2 post processing option should be an isolated option, right now turning it off also disables other effects, for example the AO" | Reproduced (the filter switched off in play: the AO and the picture's effects stopped). The engine finds the 3D's end two ways: the filter's own walk over the depth, or, with the filter off, the first flat sprite after the 3D (gs.cpp note_flat_draw). Two things kept the second from ever firing: a count of 60 picture reads (`walk_seen`) that only went down when a sprite read the finished picture, which some places never do with the filter off (so switching it off in play, or a state made with it on, waited for good); and the count of depth draws, set back to nothing by every depth draw into a narrower picture (the shadow's 256 x 128, the floor's reflection) in the middle of the 3D, so it never reached its 100. Now the filter counts as on only while its walk was seen in the last 8 frames, and only full-width pictures count. Checked with the filter off in the office, the reception and the rain: the AO and the effects run, once a frame; with it on, as before. |

## v0.10.48: every character's shadow from its own body

| Note | Done |
|---|---|
| "RE your way through it" (the shadow in the model's own shape) | Settings > Picture > Characters' shadows, soft by default: each character's shadow is its own skinned mesh (and head and hair) laid along a light onto the floor, every pixel darkened once; the game's blob pass is left out while it is on (docs/GRAPHICS.md, "The characters' own shadows"). Also the guests', so no shadow pops in when someone comes near the hero (up to 30 m). |

| Setting | What |
|---|---|
| `PS2_MESH_SHADOW=0\|1\|2` | the game's / soft / dark, over the setting |
| `PS2_MESH_SHADOW_ALPHA=8..128` | the darkness (52 soft, 80 dark) |
| `PS2_MESH_SHADOW_LIGHT=x,z` | the light's slant (y down is 1; 0.35,0.25 by default) |
| `PS2_MESH_SHADOW_LIFT=m` | how far over the floor the shadow lies (0.02) |
| `PS2_MESH_SHADOW_LOG=1` | each 120 frames: batches laid down, runs drawn, and why batches were not taken; the GS state at the first shadow |
| `PS2_MESH_SHADOW_TEST=1\|2`, `PS2_MESH_SHADOW_DATE=1` | tests of the GS state (always drawn; depth written and tested nearer; the destination alpha test) |
| `PS2_SHADOW_DUMP=path`, `PS2_SHADOW_DUMP_RIGID=path` | three skinned batches of the hero's / four rigid pieces of a character's, VU1's data memory raw (with the wet sheen or a light mode on for the first) |
| `PS2_SHADOW_OFF_TEST=hex` | a test: that word of the game's shadow block cleared each frame |

## v0.10.47: the game's shadows mapped

| Note | Done |
|---|---|
| "study making the shadow crispier and equal to the player model", "shadows should be at the same position of the original but with high quality and 1:1 model likeness" | The shadow is now known end to end (docs/GRAPHICS.md, "How the game draws its shadows"): a 256 x 128 picture of every nearby character seen from a light 1000 units straight over the hero, fitted round all of them, projected onto the floor pieces under them. That is why it is a blob: it is the shoulders and head seen from above, about 33 texels across with the partner near. Two ways to sharpen it were tried and do not work yet (a 512 x 256 picture: the floor still reads the old copy; a slanted light: the floor pieces drawn again are only those under the bodies). Not changed in this build. |

## v0.10.46: culling checked to the end

| Note | Done |
|---|---|
| "RE the culling system to fix this problem once for all" | Every place in the program that can leave something out was found and measured (docs/GRAPHICS.md, "How the game culls", "Checked to the end"). The tests' frustum follows the field of view and the widescreen box and is a little wider than the picture; the vector programs clip correctly; with every box in front of the camera kept, no picture changes in any scene tried. A fourth choice in Settings > Debug > Culling, "nothing in front", is the test for a missing piece. |

| Setting | What |
|---|---|
| Settings > Debug > Culling: nothing in front (`PS2_CULL=3`) | a test: the called tests keep any box with a corner in front of the camera and short of the far plane (by the same matrix); the inline tests stay as in edges kept. If a missing piece comes back with it, culling took it. |
| `PS2_CULL_MATRIX=1` | the matrix each kind of called test is given, every 120 frames |
| `PS2_CULL_LOG3=1` | with nothing in front: the clip coordinates of the first 40 corners of boxes the game left out |
| `PS2_RT_LOG=1` | each 120th frame, every picture drawn into (frame page, width, format), with the primitive and the texture drawn from: what the game renders off screen (the shadow's 256 x 128 at page 0x1A6) |
| `PS2_SHADOW_TILT=dx,dz` | a test: the game's directional shadow (render block +0x200 / +0x21C / +0x24C) set to that slant at every caster's bone; it loses the shadow (docs/GRAPHICS.md, "How the game draws its shadows") |

## v0.10.45: the flashing subtitles found, listening and the partner, the low-poly people's heads

| Note | Done |
|---|---|
| flashing subtitles (since December 24, "something in the PS2 filter") | found with the recording's own pictures (frames\\*.qoi: the subtitle cut at both ends, then gone) and reproduced with the launcher's HUD settings: the HUD's texture range (PS2_HUD_TEX 3700-3800) also holds the message windows' font (0x3718) and the floor's light patches (0x3753). A subtitle's letters at the left and right of its line (and the patches' pieces in a bottom corner) were taken for the HUD: narrowed to 3/4 towards the edge (the line's ends drawn twice, apart) and faded with the dynamic HUD (so they came and went). The HUD is now 2D only (UV coordinates; the patches are 3D) and `PS2_HUD_TEXT=3718` (the launcher) names the font that is a text only. The same was behind "weird graphical glitches" at the bottom corners in the rain |
| refine body language, the player and partner system | listening: while someone speaks a line within 6 m, the others turn their heads to the speaker (the message window's speaker, talk), not to the player, as long as the line lasts. The partner (a hero beside the player: the heroes' layouts are the ones with worn things in the thing pool) watches the player from 8 m, more often, and longer and more intently when the player is hurt, cold or soaked |
| body language for the low-poly static people | their head is part of the chest's piece (nothing is skinned to the head bone), so the head's turns did nothing: looks, listening, nods and tilts go on the chest bone at 60 % for them |

Debug: `PS2_HUD_LOG=1` (each 30th frame, every piece taken for the HUD: sheet, palette, place, alpha).

## v0.10.44: upstream merged, the map-select crash guarded, the evening recordings

**Upstream ps2-native-recomp merged** (83 changes up to `8e7b63b`, engine/FORK.md): VU0 and vector-program fixes, a lighter film
decoder, IOP thread order and module loading as the console, yielding threads skipped, recompiler fixes. Its netplay lobby is left
out (no online play here). Checked here after the merge: the rain recording, the reception line (lips, short hair), the warp, the
first level loaded from the opening; and the recompiler run again on the game with the new upstream code (478 units, built and run).

| Report / note | Done |
|---|---|
| the first level crashed after it was loaded from the developers' map select while the opening played ("graphics turn all black") | the watchdog's report had it: from frame 2786 the game's bone loop handed its bone builder (0x323FB0, through the head-follow call) pointers that were floats (0x10000000, 0x43250000, 0xBB3F7F40), and the builder wrote its matrices there: into the DMA and VIF registers (0x10E52780...), so VIF1 lost its stream, nothing more was drawn and the game spun. A bone outside main memory is no longer built (logged as `[body] the game asked for bone ...`): the registers stay whole. The same load from the opening ran clean here at 2x; it is a map loaded while the opening's script still runs |
| exit button on main menu does not have the animation of the rest | the chosen bar's alpha breathes; EXIT's bar now takes that breathing alpha (it was a fixed 0x7F) |
| map stamps on the minimap | reverse engineered on ATL_01_99_00: kind 0 is also the stamps, two or three sprites at one place (one per state) with their flags unset; those wait for their flag now, a floor's piece (its place to itself) stays always drawn. (v0.10.42's reading of 0x220DC0 was off: that routine picks the mark under the cursor, kinds 4 to 6 only) |
| character light: the game's original looks better | `character_light` is the game's by default |
| AO is not affecting players and NPCs | the AO's crease test spans half a metre, wider than a body, and both sides of a person are farther: nothing shaded them. A second, one-sided test at a third of the radius: a neighbour 3 to 25 cm in front shades the pixel (an arm over the chest, folds, under the chin); 30 cm and more still does not (no halo on the wall behind) |
| flashing subtitles, "something in the PS2 filter processing" | not found yet: in the recording's place the subtitle is the same in every one of 120 frames as made by the GPU with the filter pass, so it is in how a picture reaches the window, not in the picture; next: the present path with the filter on |
| the slow watchdog | worked on Windows: two reports with profile.txt (the busiest functions of the emulation thread) |

## v0.10.43: lips, nods, short hair for everyone, crouched body language, the slow watchdog

| Asked | Done |
|---|---|
| a better facial expressions system and lip dubbing | Reverse engineered first: the faces are painted, with no face bones; the game itself swaps the face's textures (the eyes blink, the mouth shows open with teeth on voiced lines: seen frame by frame on the Del Ray reception line). Added: the **jaw** of every model (the head's front vertices in the lowest third of the face, the chin most, the neck's ring little) moves down and back with a timeline made from the line's own text, so it follows the words for voiced and dubbed lines alike: open on vowels (a most, i least), shut on m, b, p, nearly on f, v, half on other consonants, a pause at a comma and a longer one at a full stop, about 14 letters a second; a line waiting for Cross keeps the mouth shut once said. The speaker comes from the message window itself (no hook needed): the windows' list 0x629720, +0x6C the line, +0x74 how many wait, +0x78 the lines (0x58 each, +4 the record: +0 the flags, low byte the speaking character's number, 0xFF the player's; +4 the text; +8 the voice's name). `PS2_TALK="WINDOWS,PLAYER"` (the launcher: `629720,48F3E4`), `PS2_TALK_LOG=1` (each line with its speaker and length) |
| body language | whoever speaks nods a little on the open syllables and tilts the head slowly (a few degrees), in scenes too (the people around: the hero's head is the camera's) |
| crouch animations have body language? | they had all of it, made for standing: now the crouch is measured (the hips over the lowest toe, 0.9 m standing, 0.5 m crouched) and crouched the standing weight shift mostly goes, a small uneven balancing sway from foot to foot replaces it, and the breath shows in the back |
| hair physics on every person | most models have no long hair and no hair bones: the back and the crown of the head's own mesh is now a region of its own (short hair: 4 to 6 mm at most, about 2 Hz, the farther back and higher the more, never the face). The low-poly people ("Man", 1,200 vertices, no spine) carry the head on the chest bone: their head is found by height, and their short hair goes on the chest bone |
| low resolution mode | (for testing here: the harness runs at 1x already) |
| a watchdog that reads memory when performance is bad, to reverse engineer after | Settings > Debug **Slow watchdog** (keys.ini `slow_watch`, on). Once a second, in the game itself (its game scene, no menu, 20 s after a start or a state load) it reads the console frames that ran, the game's steps against the steps it waits for (the vblanks a step it keeps), the window's frame rate, CPU and GPU, the threads' loads, the culling's box tests of that second and the shapes drawn a frame. Four slow seconds in a row (under 90 %) write `reports\<time>_f<frame>_slow`: report.state (the machine at that moment, to load and reverse engineer the place), the card, the picture, the log, **slow.txt** (why, the map by the game's own table, the scene, camera and player, the settings, the last 20 seconds of numbers) and on Windows **profile.txt** (the emulation thread sampled for 5 s: its busiest functions, the recompiled game's named by address). At most three a run, three minutes apart. Send those folders: they are what to reverse engineer next |

Audio levels (`ps2::iop::spu2::levels`: each core's streamed input and voices, eased) are measured for later use; the text
timeline is what moves the lips now (the game's voices and its music share core 0's voices).

The recordings are now read from `RawDanger-Enhanced-OLD\reports`.

## v0.10.42: quit rows, warp, low resolution, Amber's soft regions, the December 26 evening recordings

New in Settings > Debug:

| Row | What |
|---|---|
| Warp: the map / the gate / go | any of the 45 maps of the game's own table (0x3BD7F0, seven areas of 32-byte records: file, folder and name, area, the map's two numbers), at a gate (0 the first, -1 the map's own start). Go (from the game itself) writes the place into the map select's remembered place (0x4922D0), asks for MAP SEL (scene 41) and presses Cross for it in the game's frames: the game's own loader (0x11C3E0) does the rest, as F7 by hand. `PS2_WARP="TABLE,SELECT,NEXT,NOW,MAPSEL,GAME"` (the launcher: `3BD7F0,4922D0,48F48C,48F488,41,21`); tests: `PS2_WARP_TEST="FRAME,AREA,A,B,GATE"` |
| Low resolution for quick tests | keys.ini `low_res = on`: the ambient occlusion, the picture's effects and frame generation off at once, and 1x from the next start (the `scale` line is kept, so turning it off gives your resolution back) |

The map select itself (0x1881F0) and what was found: it starts on the place at 0x4922D0 (area, the two numbers, the gate; set by
0x11C720, read by its start 0x1884C0, which finds the record with 0x11C010), takes Cross through the pad's pressed word (0x6C344C,
the game's buttons byte-swapped: 0x40 Cross), and needs about a second and a half after its scene starts before it answers (a press
earlier is lost; the warp presses from 1.5 s on, eight frames in every forty, until the scene changes). The place running is kept
at 0x4922C0.

Quit to desktop, natively: the pause box's fourth PC row **QUIT TO DESKTOP** (Cross arms it, "QUIT? CROSS AGAIN", a second Cross
within 8 s closes the game after the memory card is written; the game's EXIT check moves to the sixth row, `24030005` at 0x183454:
a rebuild, which the launcher offers), and **EXIT** under OPTION on the title screen, drawn from the game's own unused EXIT word
(the title list is reverse engineered in docs/BETA_FINDINGS.md; the list is also drawn 24 pixels higher, clear of the art).

Debug environment variables added: `PS2_SOFT_DUMP=1` (with `PS2_SOFT_LOG`: every torso vertex around the chest with its weights),
`PS2_SKIP_TBP=hex[,hex]` (draws textured from those blocks left out: what is a texture?), `PS2_PROBE_XY=x,y` (every draw over that
point, in the GS's pixels with the offset, logged each 30th frame; `PS2_PROBE_REACH=n`: small draws within n pixels),
`PS2_SHADOW_RESHAPE=1` (the unfinished hero shadow below).

The recordings (notes.txt):

| Note | Done |
|---|---|
| priority, the minimap shows no textures (RE) | the map screen (scene 27, its sprite draw 0x220E58) checks a mark's "found" flag only for kinds 4, 5 and 6 (doors, items, marks); kind 0, the floor's drawing, is always drawn: the live map waited for a flag kind 0 never has. Fixed (the recording's ATL_02_06_00_A: 0 drawn, now 1) |
| Amber Brazil has no jiggle (RE, maybe more) | her model (430 vertices) puts the front of her chest on the spine bone alone, 8 cm under the chest bone: the chest's band had nothing at 0.6 on the chest, so her regions were never made although her name made her a bust. When the strict test finds no sides, the band is read again a little lower with the chest's and spine's weights together, in front of the chest only (her regions now: 5 and 3 vertices). All 29 recordings' states were run through it: every woman of the table now has both sides (Information Clerk, Waitress, Woman, Female Customer, Stephanie, Sophia, Amber); the men, the kids and the crowd labels unchanged |
| dampness should change the physics; trembling more subtle | soaked clothes: the bust held closer (stiffer, more damping, a third less reach), soaked hair heavier and slower (more sag, more damping), the partner's and the guests' coats and skirts damped more (the heroes' layouts keep worn things; the people around keep none, so they stay dry). The cold shiver under half as wide and in waves (a burst every four seconds or so), the wrists' tremor about 40 % |
| the hero shadow should replace the original, the one made from the ground up deleted | v0.10.38's shadow (a darkening in the picture's effects pass) is deleted. The replacement on the game's own shadow is not finished: the draws v0.10.40 took for the hero's round shadow (64 x 64, 8-bit, 0x3753, fans, middle alpha 0x2C) are the floor's light patches on the rain recording; the dark round shadow under the hero stayed with all of them left out, and the next lead is the fans over his feet textured from 0x34C0 (512 x 256, 32-bit, a picture the game draws itself). The game's own shadow shows meanwhile (the reshaping, a grid in the hero's shape drawn with the round shadow's own state, is kept for tests: `PS2_SHADOW_RESHAPE=1`) |
| flashing subtitles (frame generation off), prompts, glitches, shadow pop-in, the PS2 filter at other resolutions, level geometry | written down for the next build: their frames are in the recordings |
| culling at generous fixes the vanishing models | kept as the choice in Settings > Debug > Culling |
| taxi deformation | already there (as you found) |

## v0.10.41: culling reverse engineered, the logged recordings worked

- **Culling** (*"Reverse engineer how the Model culling works, so it can be enhanced"*): written up in docs/GRAPHICS.md, "How the
  game culls": the camera's four matrix sets (0x2D7D20, the tables at 0x3A83E0 / 0x3A83F0 / 0x3A8400), the map's quadtree
  (0x2FD7D0, 0x2FD6E0, the node test 0x2D8680), the objects' box test (0x2D8720, three callers), the five inline tests of the
  models and the vector programs' CLIP. Tests made to learn it: the clip box shrunk to 100 (the picture cut to a sharp rectangle:
  the programs clip there), the near plane pushed to 3, 7 and 20 m (the floor cut cleanly, the hero left out whole), culling taken
  away entirely (garbage over the screen: models behind the camera must stay out). **Settings > Debug > Culling**: the game's,
  generous, **edges kept** (the default: no model left out at the screen's sides any more; 2 to 4 % more draws, off screen). Needs
  a rebuild (the launcher offers it). `PS2_CULL=0|1|2`, `PS2_CULL_LOG=1` (the called tests' counts every second).
- **The same principle on other functions**:
  - *The guests' names* (0x406628, 140 entries: label, surname, first name, flags, number): read whole, it showed why "some females
    dont have jiggle": the crowd's labels (Officer, Patient, Refugee, Citizen, Medical Crew, Clerk, Teacher, Group, Caster...) say
    nothing of who wears them and were taken for men. Now a man only when the table says so (the label "Man", "Male...", a man's
    trade, a named man), the rest by the model's shape as an unnamed one (adult heights only; minors never, as before).
  - *The live map's pages* (0x67C294 / 0x67C298, docs/UI.md): a floor's sprites show once their mark's first flag is set (the map
    pieces found). "Some maps are missing in the minimap" can be pieces not found yet: Settings > Debug > *Live map: every part of
    a floor* shows them all (`PS2_LIVEMAP_ALL=1`), to tell a missing page from an unfound piece.
  - *Frame generation and the scenes*: the made pictures rest while the cinema bars are on (500 ms): the scenes cut, fade and lay
    their subtitles over the 3D, and the pictures made between the game's showed the lines coming and going (two recordings,
    "blinking subtitles", "bugged subtitles"). `PS2_FRAME_GEN_SCENES=1` keeps it in scenes.
- **The logged recordings**:
  - *"skirt clipping player, need to account for the legs"*: the thighs are the skirt's colliders now (system.cpp `leg_range`): a
    front tail's pitch toward the body has a ceiling that comes down as the thigh on its side swings forward, a back tail a floor
    that goes up as it swings back; the tail is held there (the spring's overshoot went through the leg). The hero and every guest.
  - *"first person camera is not following the player animations if debilitated"*: the first-person eye adds the head bone's
    motion past its own slow mean (1.5 s): a limp, a sway, the bob of a hurt walk come through; a crouch or a slow lean stays the
    game's. `PS2_FIRST_HEAD=0` turns it off.
  - *"some chars are not following the camera vision... make it random, dynamic and immersive"* and *"BODY LANGUAGE FEATURE -
    EXPAND"*: the guests' attention comes and goes (within 4 m and not behind them: spells of looking at the player, 1.5 to 5 s,
    and of not, 2.5 to 6.5 s, at random, more often the nearer he is), a player running past within 5 m draws a look at once (a
    start), away from him the head looks round a little while idle, and a small tilt now and then.
  - *"prompts are not showing keyboards ones"*: the log shows the keyboard in use the whole run (no "a controller in use" line),
    so the keys were sent; the recording's folder was gone, so the screen with the pad's symbol is not known yet (the prompt
    pictures are matched by texture: one not in the list keeps the pad's). Needs that screen in a recording.

## v0.10.40: the December 26 afternoon recordings

Twenty recordings and the log of that run (ps2run_2026-12-26_14-04-09.log):

- *"Why the resolution keeps going to 4x?"*: the log shows every change right after the pause box's SETTINGS page opened
  (`[menu] resolution 4x, now` after `the pause box: SETTINGS`). With the page in the box, the pointer still went to the window
  panel's lines, which are not drawn then: a click in the box turned an unseen line, the first being the internal resolution.
  The pointer now picks the page's own lines in the box (window.cpp `box_line_at`), and a click turns the line under it.
- *F1*: the window's menu only again; Esc (Start) is the game's pause box (docs/CONTROLS.md).
- *"menus dont work properly in the tutorial / menu bug / menu is bugged in the story"*: F1 opened the box, a second F1 closed
  the page, a third opened the window menu over the open box (the log's F1 / closes / F1 runs); with F1 the window's menu only,
  that is gone. The page in the box: its letters were smaller than the box's own and a long line made the box as wide as the
  screen; now 14 x 18 letters in 13-pixel cells, at most 44 letters, a value's note in brackets goes to the help line, the
  position in the title (`3/14`) in place of the `^` and `v` marks (the `v` cut the line's first letters), and a note left
  by the previous page no longer shows as this page's help (the CONTROLS page showed the DEBUG page's soft-regions note). The
  box's own help lines are shorter (they were cut at both ends).
- *"shadows are duped and dont look very good" / "shadows should be at the same position of the original but with high
  quality and 11 model likeness"*: the game's round shadow under the hero is left out while the hero's shadow is on (gs.cpp `heroblob`: its 8
  see-through triangles of a 64 x 64 8-bit texture, the ones touching the point under his hips; `PS2_SHADOW_BLOB=1` keeps it),
  and the light comes from nearly straight above as the game's (it was 50 degrees up, throwing the shape to one side), with a
  crisper edge.
- *"slow down"* (the tutorial's start): the log shows the VU1 thread at 99 to 100 % and 12 to 19 frames a second for about 10 s
  while vector programs the build lacks ran in the interpreter and waited to be compiled at below normal priority. The vector
  programs now compile at normal priority from the start (`PS2_VU_LIVE_PRIORITY=low` keeps the old way); v0.10.39's kept caches
  make it once per translator version.
- *Performance at 3x and 4x*: the log's `[slow]` lines show the RTX 3060 the limit (the drawing thread waiting for it 50 to 70 %
  of the time, 30 frames a second at 3x in the story's rooms). AUTO resolution now follows the card (docs/GRAPHICS.md);
  with a fixed 3x or 4x the picture stays as chosen.
- *Model culling* ("still having problems with models culling"): looked at, not fixed. What is known: the camera's two tables at
  0x3A83E0 and 0x3A8400 (half width 448 with the widescreen patch, half height 240, near 0.01, far, then 2047, 2047: the GS's
  whole drawing range as the clip box) and the CLIP instruction in every one of the build's 153 VU1 memory images: the programs leave out
  a whole triangle when a corner falls outside that box. The older recordings show triangles missing near the camera (a guest's
  shoulder at the bottom of the screen, a guest's legs while she fades). A recording made with this version (F9) replays here
  (the Dec 24 one no longer does: "the replay went another way"), which is what the fix needs.
- Noted for later (ROADMAP): blinking subtitles (two recordings), prompts showing the pad's buttons while playing on the
  keyboard, the skirt clipping through the legs, jiggle too subtle on some women, maps missing from the minimap, the first-person
  camera not following a debilitated walk, the head-follow look against idle animations, the guests' body language.

## v0.10.39: the hero's shadow, the tutorial's slow start

- **The hero's shadow** (Settings > Picture > *Hero's shadow*, keys.ini `hero_shadow = off | soft | dark`, default *soft*): the
  game's round dark sprite stays, and a shadow with the hero's shape and pose is laid over the floor round it. Each frame his
  eleven limbs (the same capsules the wet look uses: pelvis, spine, chest, head, upper and lower arms, thighs, shins) are projected
  along one slanted light onto the plane under his feet (the lowest of his feet and ankles, plus 6 cm), then onto the screen; the
  effects pass darkens the pixels near those projected limbs, but only where the depth there is the floor's (within 6 % of the
  depth of the limb's foot of the projection), so walls, rails and the hero himself are not painted. Higher limbs throw a wider,
  lighter shadow. Only with the GPU renderer, the hero only (the guests keep the game's sprite).
  - `PS2_SHADOW_LOG=1` prints the limbs' screen positions every 60 frames (`[shadow] n=11 ...`).
  - `PS2_SHADOW_PLAIN=1` darkens without the depth test (to see the whole projected shape, over everything).
  - `PS2_POST=bloom,dof,motion,grade,contact,shadow` (numbers, as in keys.ini's order) sets the six effects for a test run.
- **The tutorial's slow start** (*"it always starts with slow fps in a timer, if you pause and wait a bit the slowdown goes away"*):
  the log of that run shows the game's code at 0x744000 (624 KiB, loaded for that mission) translated in the background about 29 s
  in, and about 100 of the vector unit's programs compiled from 28 to 42 s: until then they run in the interpreter, slowly, and the
  pause leaves the compiler the processors. What was translated is kept in the game's folder (`ee-live`, `vu1-live`, `iop-live`)
  and loaded at the next start, but a new build makes that folder again, so each new version started without it. The launcher
  now keeps those three folders in `%LOCALAPPDATA%\RawDangerPC\live-cache\<game>` after each run and copies them back before the
  next one when the game's folder lacks them (launcher.log: `live cache: N files ...`). The runner checks each library's stamp and
  drops the ones another version of the translator made, so a new engine simply compiles again once. The first run of each
  mission after a translator change still starts slowly.

## v0.10.38: the December 26 recordings

The four recordings (the folders were gone from the PC when read, so their notes and logs only):

- *"broken BLUR during cutscene, subtitles flashing"*: with the PS2 filter off the end of the 3D was found by the first flat sprite
  drawn into the picture after it; the engine leaves some out (the HUD faded to nothing, the cinema bars hidden), and those were
  not seen, so the AO and the effects went on the next frame's first sprite, on the picture already shown: the depth of field came
  and went. Now the same test runs on every sprite before the engine decides to leave it out (gs.cpp `early_flat`). **The depth of
  field is off by default** (it was *in scenes*).
- *"broken compass, missing verts in NPC and geometry in certain angles"*: the soft regions' wider ring (v0.10.37) took every
  vertex near the chest at half; a rigid piece may keep its vertices in its own bone's space, so parts of a guest that only seemed
  to sit at the chest moved. The ring now takes the chest's vertices and blended ones mostly on the spine below it, nothing else.
  The picture's effects are all off by default (the contact shadows read the depth under the HUD).
- *"study making the shadow crispier and equal to the player model"*: on the roadmap (22c) with what it takes.
- *"bad performance, maybe the arrows"*: the measure taken there (Settings > Debug > GPU: measure one frame, an RTX 3060 at 3x):
  33.9 ms a frame; the drawing runs 25.2 ms (two runs of 108 large see-through triangles, about 30 screens of overdraw, 1.6 ms
  each, the biggest), the uploads and palette loads 7.6 ms (874 and 552 of them; a dispatch costs 2 us there). The uploads and
  loads alternate because the game uploads a texture and its palette, loads the palette, and uploads the next palette to the same
  place: they cannot be merged. `PS2_GPU_PRE_LOG=1` prints the order per batch (`[pre] uucuuc...`); Settings > Debug > *GPU:
  palette loads after the uploads* (`PS2_GPU_PRE_ORDER=0`) merges them where no load reads what a later upload writes (rare here).

Also asked:

- **F1 while playing opens the game's pause box with its SETTINGS page** (Shift+F1: the window's menu); the tip and the title's
  "F1 = menu" note are gone; the pause box's page falls back to the panel in the pause box's look (it took the Options screen's).
  The launcher no longer sets `PS2_MENU_SKIN=hazard` (only `japanese` for the Japanese launcher).
  The "SELECT / Tab  PC settings" box over the pause box is gone (its SETTINGS, CONTROLS and DEBUG rows are the way in); it stays
  on the game's Options screen. Checked: F1 in the flooded hall opens the box and its SETTINGS DISPLAY page, drawn by the game.
- **Noclip down**: Space up, Left Ctrl or X down (with R1 / L1); scenes told by the cinema bars, not by the HUD's absence (a faded
  HUD made noclip fly the camera). Checked with `PS2_NOCLIP_TEST=0,0,-1` (the hero goes down through the flooded hall's floor).
- **The map select's gate**: L1 / R1 (the game's own), - / + on the keyboard; the key box and the note say so.
- **The cloth in every scenario**: the coat's and skirts' springs and hair bones now also in the scenes, with the fixed cameras and
  in the first-person view (the body's own layers stay with the follow camera); `PS2_CLOTH_LOG=1` checked in all five test states.
- **A jiggle test**: Settings > Debug > Soft regions > *the nearest shaken*: the nearest character's soft regions get a kick every
  1.5 s (down, to the side, in and out) through their springs, and the debug box shows each region's offset in mm live
  (`PS2_SOFT_SHAKE=1` with `PS2_SOFT_TEST=nearest` without the window). Checked on Stephanie: each kick swings 2 to 4 mm, overshoots
  and settles in about a second, the two sides apart.

## v0.10.37: 90 degrees, the bodies, performance

- **90 degrees across by default** for the follow camera and the first-person view (keys.ini `field_of_view`, `first_person_fov`;
  `ps2` for the game's 58 at 16:9). A keys.ini line already there is kept as it is.
- `PS2_CLOTH_LOG=1`: every 10 frames, the hero's speed, thighs' swing, wetness and his six coat tails' angles, and each character
  near's chains (`[cloth] ...`). `PS2_ALL_BONES_LOG=1` prints each model's roles as read now (from its tree).
- **Fixed** (docs/ANIMATION.md, v0.10.37): no body language, cloth springs or soft regions for anyone more than 10 m up (the
  bridge), and the roles of wading or crouched characters.

## v0.10.36: the pause box's pages, the picture's effects

- **The pause box's SETTINGS, CONTROLS and DEBUG pages are drawn by the game's box code** (docs/UI.md, "The PC pages drawn by
  the game"). The DEBUG row of the box opens Settings > Debug the same way; every switch of F1's Debug tab is there.
- **New Settings > Picture rows**: Ambient occlusion *high*, Contact shadows, Bloom, Depth of field, Motion blur, Colour grade
  (docs/GRAPHICS.md, "The picture's effects"). For tests, without the window or over keys.ini:
  - `PS2_POST=B,D,M,G,C`: the five effects' values in that order (bloom 0-2, depth of field 0-2, motion blur 0-2, colour grade
    0-5, contact shadows 0-2); with it the settings do not change them.
  - `PS2_POST_MOTION=DX,DY`: a fixed motion blur in game pixels (to look at it without turning the camera).
  - `PS2_POST_LOG=1`: one line a pass (`[post] frame ... flags ...`: 1 bloom, 2 depth of field, 4 motion blur, 8 grade, 16
    contact shadows; the frame and depth buffers; the motion), and, with the PS2 filter off, which sprite started it.
  - `PS2_FLAT_LOG=FRAME`: every draw into the 3D picture in that frame (sprite or not, the depth draws so far, TEST, TEX0,
    ALPHA, the copies of the picture known): how the "first flat sprite after the 3D" was found.
  - `PS2_AO=3`: the AO's *high* without the window.
- **Fixed: with the PS2 filter off the AO ran four or five times a frame** (on the water's copies and on the HUD): docs/GRAPHICS.md.
- Taken out: the scene test hook of the native menu's research (`PS2_SCENE_TEST`).

## v0.10.35: the December 24 evening recordings

- **Performance**: the F9 recordings no longer wait for the graphics card each picture, a slow second is written to the log without a
  recording (`[slow] ...`), and the tile helper is on by default on Windows PCs with 8 threads and 16 GB (docs/GRAPHICS.md,
  "Performance (v0.10.35)").
- **The live map's empty page** ("no map texture"): after a jump (map select) the game's current page stayed the station area's,
  with the hero far below its drawing. When the hero is off the game's page, the live map takes the page of the same group that
  has him on it: a floor of the game's page first (`ATL_01_09_00_2F` for `ATL_01_09_00`), one whose visited flag (+0x14) is set
  before one whose is not (Del Ray Platform, not the station's other floor). `PS2_LIVEMAP_LOG=1`: the pages, their records, the
  hero's place on each and the marks (`[live map] ...`).
- **The wet look follows each piece of clothing**: the first worn thing is the upper body's, the second the legs'. On the recording
  the player and the partner both wore a soaked top over dry trousers; the whole body was darkened by the soaked one. Each capsule
  now carries its own share (the radius word's top byte, gs.wgsl `wet_mask`). **The partner gets wet too**: the other heroes' sets
  in the thing pool (owner = their character number, the heroes' 48 bones) have their own capsules, drawn by a second pass without the
  AO. A state loaded or a new place takes the wetness at once (it eased in from dry for many seconds). `PS2_WET_LOG=1`: `[wet]` lines
  with the top's and the legs' wetness.
- **The quick menu in the pause box's look** (keys.ini `menu_skin = pause`, the default with the game's font; Settings > Display >
  Menu look cycles hazard, Japanese, Options screen, pause box): the dark see-through box, a light frame, the title in cyan, grey lines
  and the chosen one white with the box's red arrow, in the game's own font. It is still drawn by the PC side over the game (a menu
  inside the game's own menu code would need the pause box's code to draw more pages; the game's Options screen, with its PC rows,
  is the native one).
- **The reverb works**: measured on the same state without a window, the sound chip's reverb runs on both cores (`[spu2] the reverb
  runs on core 0`, once at the start) and adds about a quarter of the signal's level; with `PS2_SPU2_REVERB=0` it is gone.
- **3D sound** (Settings > Sound, keys.ini `sound_space = off | wide | headphones`, host/space_sound.cpp): *wide* makes the
  difference between the sides a third louder for speakers; *headphones* lets each ear hear the other side late and dulled as round
  a head (a crossfeed: 0.27 ms, 700 Hz) and adds six early reflections per ear, different for each, stronger under a roof than out in
  the rain (the lens rain's guess). Off by default (the game's mix as it was).
- **The launcher's build sounds**: a failed build plays a low tone and builds with lines like errors a two-tone call, both from the
  game's menu sounds (`SE\SYSTEM.BD`, art/build_failed.wav and art/build_warnings.wav); CMake's `unused-cli` note is no longer
  counted as a warning (every build had it).

## v0.10.34: from the second December 24 recordings

- **Fixed cameras did not come back** when switched ON again (F1 > Camera): the engine now remembers that it took the place's fixed
  camera away and switches back to it at once (log: `[camera] Fixed cameras on: back to the fixed camera of this place`). Checked
  in the relief center's lobby: the follow camera, F1, Fixed cameras ON, the lobby's fixed shot.
- **The F1 settings**: values ran off the panel's right edge (they looked unchangeable); the first-person view's field of view and
  body, the car rows, fog, wet sheen and sound quality were only on the game's Options screen. F1 has seven pages now (Display,
  Picture, Sound, Camera, Controls, Game, Debug; docs/CONTROLS.md, "The quick menu"), shorter labels, and a line saying what the
  selected row does.
- **The head in first person** is folded only after the camera's blend into the eye (docs/CONTROLS.md, "The first-person view").
- **The compass cut away at some angles** (half a dial, the needle alone): it is a small 3D model projected with the game's camera
  and depth-tested against the scene, and with the wider up / down range the floor came nearer than parts of it. Its pieces are now
  drawn with their depth raised above anything the scene holds (gs.cpp, `PS2_HUD_DEPTH=0` turns it off). With the camera very low
  the dial still turns almost edge-on: it follows the camera's pitch, which goes further than the game's own range.
- **The message window's text blinking** with frame generation (the start of each line missing in some pictures): the boxes that
  keep the game's 2D still in generated pictures were 32 at most, joined only with the last one; a window's outlined text is drawn
  word by word several times over, and the words past the limit were warped with the scene. Boxes now join with any box they touch,
  and with a full list with the nearest on their line.
- **Translucent people near the camera** showing their inner polygons: the game fades a character that comes very close to the
  camera, and draws it see-through without sorting its triangles; the PS2 does the same. More often seen with the wider camera range
  and first person. Not changed.
- **The game window's icon** (Task Manager, the taskbar) was the engine's red crab: the build put both icons in as resource 1. With
  the launcher's game icon the crab is left out (CMakeLists.txt); the next build of the game shows the launcher's Enhanced Edition sign.
- **The launcher**: the window no longer stops answering while the disc tool and the compiler write thousands of lines (the log
  takes at most 300 lines a tick, in one go; Windows showed "not responding" with a blank icon), a chime from the game's own menu
  sounds when the builds are done (`SE\SYSTEM.BD`, launcher.ini `BuildSound=0` for none), and the MODERN tab lists what the
  Enhanced Edition has now.

## v0.10.33: from the December 24 recordings

- **Noclip in scenes**: while a scene plays (the game's HUD away, scene 21) noclip flies the camera: system.cpp `fly_camera`,
  after the camera's step (host call 203), adds an offset to the camera's place (+0x160) and turns its direction (+0x1B0),
  taking its own last write back first when nothing made them again. The left stick moves it along where it looks, R1 / L1
  up / down, the right stick turns it; the offset goes when noclip goes off. `PS2_NOCLIP_TEST="X,Y,RISE"` drives it in tests.
- **The developers' map select** shows its keys (a box on the left) and that it loads the place only: the story's scenes
  start from a save or a new game (the recordings "the script won't start" were maps loaded from it).
- **A tip once a session**, when play first begins: F1 opens the settings, whose Debug tab has noclip, heal, map select and
  the developers' menus.
- **The pause box**: `native_pause()` knows Raw Danger's box without `PS2_NATIVE_PAUSE` (the launcher never gave it, so
  Cross on its PC rows and Select did nothing there); the launcher gives `48F4EC=1` too. The pointer is free over it and its
  rows take clicks (rows from y 243.5, one every 17.9, x 241 to 401 in the 640 x 448 picture).
- **Notes over the game's own screens**: a note (the recording's REC, a setting changed) took the overlay's place, so the PC
  rows' words on the game's Options screen vanished while F9 recorded; the note is now laid over them.
- **Lens rain indoors**: the taxi driver's six things are none marked worn (+0x1C 0), so the lens rain never learnt he was
  under a roof and followed the map's weather (3, rain) inside the convenience store. With none marked worn every thing of the
  hero's set is watched (`hero_wet_each`), and the log says when the game tells nothing.
- **The compass menu's other views** (the equip page's model) widened in 16:9 like its first: words 0x739E74, 0x739ED8,
  0x739F3C (`lui v0,0x3F80` -> `0x3F40`, CMPSMENU at 0x738600).
- **Car steering**: `PS2_DRIVE_CAR="VEHICLE,MATRIX"` (`48FC3C,5FD690`): the car being driven (0x48FC3C) has its side at +0x30,
  front at +0x50 (it drives along +Z) and place at +0x60. The game's gas is Cross; the stick only gives the heading, seen from
  the camera. keys.ini `drive_steer`.

## v0.10.33: patch lines that change code

- A patch line (patches.txt, a pnach section, a game switch) that changes a word of the program the build translated otherwise
  parks the 16 KB unit that holds it: `[patch] 0x0026FBA0: a patch line changed code the build translated otherwise; its unit
  (16 KB) runs as memory holds it now`. The build keeps a hash of each unit's code words (`code_unit_XXXX` in table.cpp, switched
  words left out); the engine compares only when a patch line wrote a new value, so lines the build already had cost nothing.
  A parked unit's code starts by handing the call to the dispatcher (`g_parked_program`, codegen.cpp), and live translation, or
  the interpreter without it, runs it. Slower than the build's code: fine for a few functions, rebuild for many.
- `PS2_PATCH_PARK_MAX=N` (default 24) units at most; `PS2_PATCH_PARK=0` turns it off (the old behaviour: the change is not seen).
- A state's memory holds the code words of the session that saved it (a 60-step session's constants, older patches). After a state
  is read, the program's code words are put back as its file has them and the patch lines go on again (`[state] 496 code words of
  the program differed from its file ...: put back`), so the code in memory is always the file and this run's patches.

## v0.10.32: driving

- `PS2_DRIVE_BACK=POINTER,MODE,VALUE` (the launcher sets `48F4E0,3EC,17`: the active camera block's pointer, its mode word, 17
  while driving): with keys.ini `drive_back = on` (Settings > Controls > *Stick back reverses the car*) the stick pulled back
  is Square (the game's brake and reverse) with its back-and-forth at rest, in the pad latch (runtime system.cpp latch_pads),
  so it works with `--press` / `--axis` tests too. Unset: no row in Settings.
- The taxi's work area (0x1BD5740 in the test state): speed +0xAB48 (0 to 1, worked out from how far it moved), the brake and
  reverse code 0x2772D0 (Square, mask 0x80, through 0x24DF80), +0xABDC set while backing up (read at 0x27BF94 to pick the car's
  motion, 3 to 8).

## v0.10.29: the resolution switch after the merge

- **`PS2_SCALE_AT=FRAME:SCALE,FRAME:SCALE`** (a test aid, no window needed): the inner resolution changes at those frames, as the
  menu changes it. `rd.py` runs and replays can test a live switch with it (`--load-state` a state, then `PS2_SCALE_AT=8840:3,8852:2`).
- What the merge broke, found from an F9 recording: upstream's window followed a scale number that was set only when the
  graphics started, and wrote it into keys.ini every second, so the menu's resolution was undone (it looked stuck at 2x) and never
  saved. Now the menu's choice stays and is saved; `ps2::video_scale()` follows a live change.
- A live change of resolution now carries each sample over from the old one nearest to it (it took a texel's first sample):
  what the game drew once (the floor's light, the wall picture's reflection, the compass's backing) keeps its detail through 3x
  to 2x or supersampling off, and pages the game drew stay counted as drawn. Going through 1x still leaves those at 1x until the
  game draws them again (a new area): there is no detail to carry.
- **Settings > Debug > GPU (merge): …** four rows, each one of the merge's changes that runs differently on a real graphics card than
  on the software renderer the tests use, turned off while playing to find which one draws wrong on a PC: **uploads in 8 x 8
  squares** (textures already in memory stay as uploaded: go through a door or load a save), **snapshot cut to the pages read**
  (off: the one range, as before the merge), **DXC sums written as fma()** (Direct3D 12 with DXC only) and **2D edge clamp** (these
  two remake the programs, a second or so). Each change goes to the log (`[debug] GPU (merge) …`). Test runs: `PS2_GPU_SWITCH_AT=FRAME:N:0|1,…`
  (N as the rows, from 0). `PS2_SNAP_LOG=FRAME` logs every batch of that frame that reads what it draws over: its frame and box, each
  shape's texture and read rectangle, and how the copy was cut (in the relief center's rooms: five a frame, all the one range).
- Why the switches: a recording on Direct3D 12 (RTX 3060, DXC) showed the floor's shading in coarse blocks and dark dots on the
  hero's face, which stayed for minutes; the same room replayed here (Vulkan, software) is clean at every resolution, and the
  blocks a live switch through 1x leaves there clear within about 40 frames. So the cause is in what only a real card does
  differently. The live program rebuild also lost the merge's constants (EDGE_CLAMP, STRIPS, SPLIT, ROWS) and never rebuilt the
  strip programs (PS2_GPU_STRIPS): fixed, not the cause (strips are off by default).
- Also from the merge: the Display page's F11 label was on Widescreen (the pages' labels are now checked against their rows when
  building), the overscan crop is kept in keys.ini (`overscan = off, 3, 5, 7, 10`), and the overclock's budget is capped again.

- **Settings > Debug > Character light** (keys.ini `character_light`, also Settings > Options): the characters (skinned batches, and
  their rigid pieces: heads, hair) lit again with the game's own lights and a gentler falloff into the shade; the row counts the batches lit and those checked and left (their colours
  were not the game's formula's: not lit again). How: docs/MODELS.md, "Lighting".
- **Settings > Debug > Rim light** (keys.ini `rim_light = off | soft | strong`, also Settings > Options; `PS2_RIM_LIGHT` without a
  window): the characters' edges lit from behind and the side; the row counts the batches that got it. How: docs/MODELS.md,
  "Rim light".
- **The performance log's slow frames say what they waited for** (v0.10.29, `logs\<game>_performance.log`): "2793 ms (frame
  6921, code translated 2650 ms)" when the game waited for code the build does not have to be translated (ee_live), "... MB read
  from the disc" when it loaded. Neither: the frame was slow for another reason (drawing, the window, the system).
- **Settings > Debug > Developers' debug text** (v0.10.29; PS2_DEBUG_TEXT from the launcher, US): what the game still prints for
  itself every frame and never shows: the camera's direction and angle, the rail walkers' rail, nodes and speed, the animation's
  speed. In the game's debug font, big, where the game puts it. Off puts the consoles' words back. How: docs/ROADMAP.md,
  "Developers' debug text".
- **Settings > Debug > Developers' debug models** (v0.10.29; PS2_DEBUG_MODELS from the launcher): the map's collision (floors green,
  walls tan), water and event triggers, the models the developers drew for themselves, still in the game. Shown at once over the
  world in any scene; off puts the game's word back. How: docs/ROADMAP.md, "Debug collision/trigger view".
- **`PS2_POKE_AT="FRAME:ADDRESS=VALUE;..."`** (v0.10.29, tests): one write of a word at a frame (hex address and value). A patch of
  place 1 writes every frame, which a scene request cannot take (it starts the scene again every frame).
- **`PS2_WIDE_WORDS="ADDR:FOUR_THREE:WIDE,..."`** (v0.10.30, tests; the launcher sets it for the Japanese build): code or data words that take the WIDE value while the picture is 16:9 and FOUR_THREE in 4:3, written only while they hold the other one (an overlay that is not loaded is never touched). Replaces the built-in list (the character select's and the compass menu's aspect, docs/ROADMAP.md "Menu 3D models in widescreen"); `none` empties it. With `PS2_INTERP_RANGE=LO,HI` a word of the main program can be tried too (the translated program does not see a written word).
- **Settings > Debug > Wet sheen** (keys.ini `wet_sheen = on | off`, also Settings > Picture; `PS2_WET_SHEEN` without a window):
  the player's clothes glisten as they get wet; the row counts his batches given it. Shows only with the wet look on and the
  clothes wet: the wet look's forced wetness (Debug) or `PS2_WET_FORCE=1` to try it dry. How: docs/MODELS.md, "Wet sheen".
- **Settings > Debug > GPU: build the tile lists on a helper thread** (keys.ini `tile_thread = auto | on | off`, from the next
  start; `PS2_TILE_THREAD` in switches.txt counts first): the compute painter's lists of which shapes touch which screen tile
  are built on their own thread. Auto is on with Linux and off with Windows (not measured there: try on and compare the Stats).
  The row says what this run started with.
- **`PS2_PROFILE=FILE PS2_PROFILE_FROM=FRAME`** samples the emulation thread (PS2_PROFILE_ALL=1: every thread). To see which of the
  game's functions the samples in `gen::unit_XXXX` are, compile that unit again with `-g` (same flags as build.ninja's line) and
  run `addr2line -a -i` on the offsets into it: the last `unit_XXXX.cpp` line of each answer lies after a label `L_<address>`, the
  game's code address (docs/GRAPHICS.md, "Performance").
- **Settings > Debug > HUD shape** (keys.ini `hud_shape`, also Settings > Options): in widescreen the HUD's pieces are narrowed to
  3/4 towards their screen edge, keeping the 4:3 shape; the row says whether the picture is 16:9 now. `PS2_HUD_ASPECT=0` starts
  it off. Found as the dynamic HUD's draws (docs/UI.md, "The HUD").
- **Settings > Debug > Dynamic HUD** (keys.ini `hud`, also Settings > Options "HUD shows"): the game's HUD fades while the hero
  stands still, dry and warm; the row shows how visible it is now. How it finds the HUD: docs/UI.md, "The HUD".
- **`PS2_KEEP_UPLOADS=BLOCK,BLOCK`** (hex): the uploads into those blocks are kept as they pass, for the window (`ps2::kept_upload`):
  how the live map writes the floor's name in the game's own font (docs/UI.md, "The game's font"). `PS2_HUD_TEX=LO-HI` and
  `PS2_HUD_FONT=SHEET:CLUT` tell the dynamic HUD which draws are the HUD (docs/UI.md, "The HUD").
- **A new inner resolution no longer stops the game while its programs are made**: they are made on a thread of their own and the
  picture switches when they are ready (the log: `making its programs while the game goes on`, then `programs for Nx made in ...
  (beside the game)`). Before, the game and its sound stood still for the whole compile (2.5 s on Direct3D 12).
- The live map reads the disc's pictures more carefully (a picture's bytes must hold its size; offsets added in 64 bits) and leaves
  out a sprite whose numbers from the game's memory are not finite.
- **"Voice pack" is now "Extra voices"** everywhere it is shown (later in v0.10.29 the launcher's header button went: building the
  Enhanced Edition fetches them by itself, from the repository's `dub\pack\dub_pack.zip`): the launcher's messages, Settings > Sound,
  the dub kit (dub\README.md, PACK_WIZARD). keys.ini `extra_voices = on | off` (an old `ai_voices` line is read, and becomes
  `extra_voices` at the next change); launcher.ini `ExtraVoices` (an old `VoicePack` is read). The GitHub release keeps its
  name (`dub-pack`, `dub_pack.zip`; the second place the launcher looks). The Japanese voice swap (`rd.py voicepack`) is another thing and keeps its name.

## v0.10.28 (in progress): the engine on upstream's latest, profiling one thread, AI voices switch

- **The engine is merged with upstream** (exoteric33/ps2-native-recomp `be84718`, 2026-12-13: 303 changes since our base
  `9b0eef16`). Its switches that help find a slowdown:
  - **Settings > Debug > Skip pictures the game did not change** (`PS2_PRESENT_SKIP`: on by default, `0` off, `check` presents
    every picture but reads each "unchanged" one back to prove it): a picture with nothing drawn, uploaded or copied since the
    last one is not handed to the screen again (menus, pauses, loading). The row shows how many were skipped and shown. Never
    while frame generation's paced pictures or the lens rain move over a still game picture.
  - `PS2_WAIT_STATS=1`: where the emulation thread's time went, per frame: its own CPU time, how long it waited for the
    window, the vector thread and the picture pace, and the rest (the `[wait-stats]` lines at the end).
  - `PS2_EE_SPEED=<100..400>`: the EE's clock in per cent (upstream's form of our `PS2_EE_OVERCLOCK=K`, which still works:
    K x 100, up to 4).
  - `PS2_GPU_STRIPS` (lists per strip of a tile; 2: split tiles, a workgroup per two rows), `PS2_GPU_UPLOAD_BLOCKS=0`
    (uploads as before, not in 8 x 8 squares), `PS2_BLIT_SHADER=<file.wgsl>` (the present pass from a file, as `PS2_GS_SHADER`).
  - **Settings > Display > Overscan crop** (upstream's: off, 3, 5, 7, 10 %).
- **Texture packs** (docs/TEXTURE_PACKS.md): **Settings > Debug > Texture packs** (on or off at once, kept in keys.ini
  `texture_packs`; the row counts the packs, their pictures and how many were loaded), **read the folder again** (a pack added
  or changed, no restart), and **Dump the textures the game draws** (each one once, into `texture_dump\`, from that moment).
  `PS2_TEX_PACKS=<folder>` (the launcher: `textures\` next to RawDangerPC.exe), `PS2_TEX_DUMP_DIR=<folder>`,
  `PS2_TEX_PACKS_ON=0`. The log says `[gpu] indexed N pack textures from ...` and `[gpu] loaded live Nx .png texture override`.
- **Code translated ahead of time**: the build now gets all 79 code overlays of the disc (tools/rd_overlay.py images), so the
  first visit of an area, a menu or the map no longer waits for the live translation. If a wait still happens, the log says
  `[ee-live ...] no translated code at 0x...: translating it now, the game waits` with the window and image: that is code
  the images missed (send the log).
- **Game menus**: the Options screen's PC rows need no painted art any more (the window draws missing labels and values in
  the game's font); docs/UI.md has the menus, the message windows and the text functions found so far.
- **Profiling** (`PS2_PROFILE=<file> PS2_PROFILE_FROM=<frame>`, Linux) now counts only the emulation thread's own CPU time by
  default (upstream made the same change as our `PS2_PROFILE_THREAD=1`, which is gone); `PS2_PROFILE_ALL=1` counts every
  thread. Without it, on a PC with a software Vulkan (lavapipe) the driver's copies were two thirds of the samples. Measured in
  the banquet hall (300 frames from the u1 state, headless): drawing (GS) 31 %, the VU1 programs 30 %, the game's code 21 %, VU
  other 7 %, VIF/DMA 5 %; `exact_add` (which words a batch's sprites write) 5.7 %, now worked out per row (identical pictures;
  the thread's samples 3,609 to 3,379). The merge, measured the same way: the old
  translated game on the new runtime took the same time (3,044 samples against 2,998 and 3,053), and **the game ported again
  from scratch with the merged translator took 2,575 and 2,645** (about 13 % less), the same picture (graphics memory hash
  e4596308 in every merged run). Measure a fresh port with `PS2_VU_LIVE=1` and a second run: a fresh port has only the vector
  programs its exploring run saw (132 against the 271 of an old, often-played build), the rest run in the VU interpreter
  (`ps2::vu::run_fast`, 58 % of the thread) until live translation has compiled them, which a window always does and a
  headless run only with `PS2_VU_LIVE`. What the merge may gain on a real graphics card (strip lists, upload squares, skipped
  pictures) a software Vulkan cannot show (the F9 recording, Settings > Debug > Stats).
- **Settings > Sound > AI voices** (v0.10.29: renamed **Extra voices**, keys.ini `extra_voices`, the old line still read) (when a voice pack is in `dub\`; keys.ini `ai_voices = on | off`): the lines the voice pack
  gives a voice to. Off stops the voiceless lines at once; the silent English lines are part of the built disc, so the launcher
  leaves them out (or puts them back) at the next Enhanced Edition build, which reads this setting.

## v0.10.27: who the characters are, the dub of unvoiced lines

- **Settings > Debug > Dub of unvoiced lines** (not ready yet: work in progress; shown when `dub\final_text` is there, `PS2_DUB_TEXT`): on / off, with how many
  lines were played and how many had no dub; **each line's key in the log** (`PS2_TEXT_VOICE_LOG=1`): `[text-voice] en
  8C0FE2A1-00: playing` / `no dub for it`. The key is the CRC-32 of the line's US text and its speaker (the player's character
  when the record names none): the same as `dub\data\text_lines.csv`'s key column. `PS2_TEXT_VOICE="PLAYER"` (hex) is the word with
  the player's character (0x48F3E4). The line plays over the game's sound until it ends, the next line opens or a voiced one
  starts; a choice (kind 2) is never said.

- The soft regions' log names each character from the game's names table: `[soft] character 92 (17109A0, Information Clerk /
  Woman, a woman) model ...`, `character 44 (..., Waitress, a woman)`, `character 61 (..., Janitor)`; `a minor` where the game
  says so (never a bust, not even with the test rows). `PS2_SOFT_NAMES="TABLE,STRIDE"` (set by the launcher for US builds:
  "406628,14"); without it, the shape, the list and the 1.5 m height decide as in v0.10.26.

## v0.10.26: soft regions, decomp switches

- **Settings > Debug > Soft regions** (with Body language): `off` / `on` / `the nearest held up` (the nearest character within 20 m
  gets a bust whatever its model, and its regions are held 8 cm up and 4 cm forward: what moves is what the region holds) /
  `everyone's held up` (the same for everyone near). Same as `PS2_SOFT=0`, `PS2_SOFT_TEST=nearest|all|N` (N: a character's
  number), `PS2_SOFT_TEST_STILL=1` (held, not blinking twice a second as the test does in play).
- **Soft regions: give the nearest character's model a bust (again: take it away)**: the nearest character's model signature goes
  into `soft_models.txt` (next to the states, or `PS2_SOFT_MODELS=<file>`), and every model is read again. Models under 1.5 m never
  get one. Send the file with a report: its lines go into the built-in list.
- **Soft regions: each model, region and swing in the log** (`PS2_SOFT_LOG=1`): each model read (`[soft] character C model M: N
  vertices, H m, chest front: sternum S sides T (lobes L), a bust, signature X`, or why not: no chest or head bone, no skinned
  vertices), each region (`bust side on bone B: N vertices around (x, y, z)`), every half second each region's offset (mm) and
  acceleration (m/s2), and every 5 s a summary: characters soft, draws sent to copies, draws told apart by their palettes, the
  copies' size, the step's time a frame.
- `PS2_SOFT_FORCE=0,41` (tests): these characters' numbers get a bust, moving as usual (not held).
- `PS2_TRACE_DMA1=1` / `=2`: every VIF1 chain tag (and the words of short packets): where the palettes and the calls into model
  files are.
- `PS2_DUMP_VU1_ENTRY="PC,FRAME,FILE[,N]"`: the Nth time (default the first) a VU1 program starts at PC (hex) on or after FRAME,
  VU1's registers (608 bytes), its 16 KiB of data memory and its 16 KiB of program memory are written to FILE. With PC 568,
  what a character's skinning is given (docs/MODELS.md); `tools/rd_vudis.py FILE_TAIL START COUNT` disassembles the program.

## v0.10.25: what the emulation waits for

- The stats (F2) get a **Waits** row, and the `[threads]` line (F9 recordings, `PS2_THREADS_LOG=1`) ends with
  `waited a picture: VU1 X ms (N times: reg, dma, memory), window Y ms`: per picture shown, how long the emulation thread
  stood still waiting for the VU1 thread (split by why: the VU1 register CMSAR1, a DMA into the VU window, the EE touching VU1
  memory; each a full fence: the VU1 thread must finish all it was sent) and for the window thread (two pictures already
  waiting to be shown). The last recordings' dips came with VU1 busy and no thread full: this says which wait it is.

## v0.10.24: the first-person look

- `PS2_FIRST_LOOK_LOG=1`: each first-person step that turns, `[first-look] frame N: game pitch P yaw Y, mouse right R up U` (the
  game's own step from the stick, in radians, and the mouse's turn added). `PS2_FIRST_LOOK="CALL,AT,POINTER,MODE"` (hex) is set by
  the launcher ("CD,17694C,48F4E0,3EC").
- Settings > Debug > the body layers x4 shows this version's new layers too: the hands' tremor and the fingers, every character's
  footfall bounce and arms behind a turn.

## v0.10.23: the body layers after a scene load, the film's switch

- `PS2_BODY_COLD_TEST=1` (tests): every character's bones are put at one place before the first build after a state load, as a
  scene that has just loaded has them. v0.10.22 read the player's layout from where his bones were and kept the answer: after a
  load it took him for another layout and the head follow, every body layer and the coat's springs stayed off. The layout is now
  read from the bones' parents, and a model whose bones are not built yet is read again later.
- `PS2_ALL_BONES_LOG=1` prints every model's whole tree (`[models] character N (model ...): bone<parent(x,y,z)`, the places from the
  hips) and a `[body]` line when a model's roles are found or change.
- The stats' Threads row: a thread named twice is one row ("ps2 main / gpu": the window thread, which also drives the graphics card).
- `tools/rd_release_check.py` fails when two live switches of the patch file share a word (Skip opening movie had Free camera
  tilt's 0x7F08 from v0.10.3 to v0.10.22: the opening film never played with the tilt on).

## v0.10.22: tips on screen, the threads' load, every character's bones

- **Debug tips**: while a test switch of Settings > Debug changes the game, a small box says what is on and how to use it, in the
  keys' place. Noclip shows its controls (left stick: along the camera; R1 / L1: up / down; L2 held: three times as fast; switched
  off: he falls from where he is). The capsules, the x4 body layers, forced game steps and the head test are listed in a "DEBUG" box.
  The stats (F2), the menus and a note on screen go before it.
- **Stats without the lag**: the stats and the subtitles were drawn by an extra present of the window between the game's pictures
  (one each second for the stats); now the next game picture carries them, and the window presents on its own only in the menus or
  when the game has drawn nothing for 100 ms.
- **The threads' load**: the stats get a "Threads" row (each named thread's share of one core over the last second, busiest first:
  `emulation`, `ps2 vu1`, `ps2 submit`, `ps2 tiles`, the window...). With an F9 recording running (or `PS2_THREADS_LOG=1`) the log gets a
  `[threads] frame N: ...` line each second, so a recording of a slow scene says which thread holds the frame rate back.
- `PS2_ALL_BONES_LOG=1`: each character model the game draws (its bone count, the bones of 30 and up, a full tree of the small
  ones) and the roles found in it: `[body] model ...: N bones, hips, spine, chest, head, arms, chains (on the head)`. A model where
  the head or an arm is not found is left as the game makes it.
- The end-of-run picture dump (`PS2_DUMP_VRAM`, `PS2_DUMP_VRAM_RAW`) reads the graphics card from the drawing thread (from the
  emulation thread it could stop a test run at its end: `[tiles] BAD job`).

## v0.10.21: noclip again, the capsules, the bones

- **Noclip**: the game keeps the hero's place in more than one block, and the copies left alone pulled him back to where noclip
  began every few steps (the recording: his model's root jumping between the two places), with the camera jumping after it. At
  the start every float triple equal to his place, in his character, its root and the blocks their words point to, is taken as
  a copy (12 in scene 21) and each pass writes them all. Forward and right now come from the camera's world-to-screen matrix
  (kept as four columns: the depth's growth on the ground is forward), not from the camera to the hero, which turned as he moved.
- **Wet look: show the capsules**: fitted to the model's bones (the shoulders and the hands were outside them): the second capsule
  is the shoulders (17 to 24), the forearms reach the finger tips, the neck is the 13th, the clothes a little wider.
- `PS2_HERO_BONES_LOG=1`: the hero's bones once (number, parent, place from the hips) in the log.
- **The in-game Options' spinner values** could stay blank until something painted the overlay again (F9's note made them come
  back): the engine paints them again until they are shown.

## v0.10.20: noclip

Settings > Debug > *Noclip* (the developers' PLAYER MOVE, whose code is not in the released game, done by the engine): the hero
goes where the left stick says along the camera (forward is from the camera to him), **R1** up, **L1** down, **L2** held three
times as fast, through walls and floors. His place is written every pass and the game gets a still left stick (and no L1, R1,
L2) so it does not walk him; he is kept healthy and warm meanwhile. Switch it off where he should stand: the game takes over
from that place (in the air, he falls). `PS2_NOCLIP="40,48F4E0+160,5FD690"` (a character's place, the active camera block's word
and its place, the world-to-screen matrix; set by the launcher). v0.10.29: **Ctrl+N** switches it on and off while playing,
**PageUp / PageDown** change its speed (1, 2.5, 5, 8, 12, 20 m/s; 5 to start), **R2** held a third of the speed, and its box
lists the keyboard's keys beside the pad's (keys.ini). `PS2_NOCLIP_TEST="X,Y,RISE"` turns it on from the start with
that input and logs the place every second (tests).

The other developers' lines the engine already does: *Heal, warm and dry* and *Keep healthy and warm* (DEATH / DAMAGE off),
*Dry* / *Soak* (DRY_PLAYER), *Where am I* (SYS / GAME INFO), the map select (F7, MAP SELECT). Still to write: fog off, add item,
restart at the map's gate.

A crash after the map select (frame 13284, the game returning to 0x404DC735, a float written over a return address, as the
f9147 one): to catch it, press F9 before using the map select. The recording's start.state and its pad replay the run to the
crash here.

## v0.10.19: release check, quick GPU measure

- `tools/rd_release_check.py`: RawDangerPC.exe carries the version of launcher/Launcher.cs and is newer than its source, and
  launcher/art is complete. Run before packing a release (v0.10.18's launcher said 0.10.17).
- `PS2_GPU_BENCH_QUICK=1` with `PS2_GPU_BENCH=<vblank>,<repeats>`: only *everything*, *raster only* and the sprite-only runs, with
  the processor time beside the clock (on the software Vulkan driver the chip's work is the processor's; steadier on a busy
  machine). With `PS2_GS_SHADER=<file.wgsl>` it compares a changed GPU program in a minute; the `memory after the frame: hash`
  line must not change for a change meant to draw the same.

## v0.10.18: the GPU work of a frame, measured on your PC

Settings > Debug > *GPU: measure one frame's work*: the frame after next is captured and replayed on the graphics card, the game
standing still a few seconds; the log gets `[bench]` lines (the frame's work by kind: raster, uploads, palettes, the filter...)
and one `[bench-run]` line per drawing run (its time in microseconds, its tiles, shapes, texturing, blending, depth). Press F9 after
it so the report has the log, or send the log. `rd.py rec FOLDER speed` shows the game's speed around it. (The same as
`PS2_GPU_BENCH=<vblank>,<repeats>` at start.) The lens' rain says `[lens] under the rain` / `[lens] under a roof` when that changes.

## v0.10.17: F9 recordings say what was on, and cost the game less

- data.csv has two more columns after `picture`: `scale` (the inner resolution; supersampling shows as the bigger one) and `aa`
  (0 off, 1 smooth edges, 2-5 SMAA low to ultra, 6 FXAA), and `filter` at the end (the game's post-processing filter, 1 on).
- `rd.py rec FOLDER speed [N]`: the game's speed every N refreshes (default 180, 3 s) as a share of real time, the worst refresh,
  the scene and steps a second, and the settings of that stretch, so a slow stretch shows what was on. Older recordings work too
  (without the settings).
- Pictures taller than 896 lines (2x) are reduced before they are written (each pixel the average of those it covers): at 5x a
  picture was 28 MB to encode, the writer fell behind and 3 minutes took 12.6 GB. `PS2_RECORD_FULL=1` keeps the inner
  resolution. info.txt says the size drawn and kept.
- The comparison of each picture with the one before (to skip pictures shown again) runs on the writer's thread, not the game's.
- Still true: each new picture is read back from the graphics card while the game waits, so a recording at a high inner
  resolution runs slower than the game does without it. For speed questions, compare stretches inside one recording.

## v0.10.16: the launcher's start in launcher.log

The launcher writes a line before each slow step of its start, so a start that hangs shows where: `window: shown`,
`music: opening FILE` then `music: playing`, `scan: FOLDER` for each games folder, one `disc ... ->` line per image read,
`scan: not searching ...` when the folder above the program is too wide to search (a drive, the user's folder, Downloads,
Desktop, a system folder), and `scan: N disc image(s) in X ms` at the end. The search runs beside the window: the footer says
"Looking for your disc images..." until it ends.

## v0.10.15: Japanese subtitles

Settings > Sound > *Subtitles* (and the game's own Options list, keys.ini `subtitles = english / japanese`) switches the voiced
lines' subtitles; the next line shown follows. Two lines on Settings > Debug check it without reaching a dialogue:

| Line | What it does |
|---|---|
| Subtitles: show a Japanese line for 6 s | Draws one Japanese line where the game's subtitles go, each press the next (left: the one before), whatever the setting; the line's name is shown on the row and in the log |
| Subtitles: each voiced line in the log | One `[subtitles] window W line NAME (N letters): Japanese / English (...)` line each time a window starts a line; says why a line stays English (no voice name, no Japanese text for it) |

The log also says at the start `[subtitles] Japanese subtitles: N lines, M letters (path)`, or why the file was not taken. Without
the menu: `PS2_SUBTITLES_LOG=1`. The file: `games\Raw-Danger-Enhanced-Edition\prompts\subtitles_jp.bin` (the launcher makes it
with the Enhanced Edition; a plain US build uses it too). To look at one line outside the game:
`rd.py subtitles show subtitles_jp.bin MES_01_00_00_001_EVE` (prints it and writes MES_01_00_00_001_EVE.png).
If the row says the subtitles are made with the Enhanced Edition, the file is missing; if the line is in the log as English while
Japanese is chosen, the game's call is missing (the build is older than v0.10.15: rebuild).

## v0.10.14: one game at a time

A second game (or the same one again) does not open while one is: the open window comes to the front and the log of the second
says `[game] another game is already open (process N): brought to the front, this one ends` (exit code 6). For tests that need two
at once: `PS2_ALLOW_SECOND=1`. The launcher too opens once (a second RawDangerPC.exe brings the first to the front), and Play
says when a game is already open.

## v0.10.13: new lines in the log

- `[camera] the camera step runs through the host (Fixed cameras: ON|OFF)`: once, when the game first runs its camera through
  the engine. `[camera] a fixed camera left for the follow camera` / `a fixed camera kept: black bars ... drawn N ms ago`: up to
  four times each, when Fixed cameras OFF takes a fixed camera away or leaves it for a cutscene.
- A jump to code that does not exist (`[ee] no translated code at ...`, the game stops) now prints the stack from sp
  (`[ee]   stack ADDR: ...`) and `[ee]   calls under way:` (the return addresses on the stack, newest first, with where they sit).
  A return address overwritten by numbers (0x3DFD3192 in a report: a float) shows which call's frame was written over.
- `[video] resolution Nx for supersampling (smaa = ssaa)` and `[menu] anti-aliasing supersampling: resolution Nx`.
- `japanese pictures made again: ...` in launcher.log: the Japanese pictures list made again from the US and Japanese discs
  (prompts\jp_index.v3 marks it done; delete that file to make it again).

Tests only: `PS2_TEST_KEYS=<frame>:pictures` saves the next 6 presents as `pictures-f<frame>.N.ppm` in the quick-save folder
(with SMAA on, its edges and weights too).

## F9 recordings (v0.10.11)

**F9** starts a recording, **F9** again stops it ("REC m:ss  F9 stops" stays on the screen meanwhile; it is not in the recorded
pictures). **Shift+F9** is the problem report of before, at once. A recording is a folder in `reports\`,
`<date>_<time>_f<frame>_recording`:

| File | What |
|---|---|
| start.state, start.state.ps2 | the machine and the memory card when it began |
| start.state.inputs | the pad from there on (`ps2run <program> --load-state start.state --replay start.state.inputs`; replays do not hold picture for picture yet with this engine's threads and live translation, so it is the inputs, not a proof) |
| frames\NNNNNN.qoi | every new picture the game showed, named by the refresh since the start (a picture shown again, three refreshes a step at 20 steps, is written once); QOI, lossless, about 0.3 MB each |
| data.csv | one row a refresh: frame, ms, pictures so far, then the game's numbers below |
| end.state, info.txt, log.txt | the machine at the end; what was kept and left out; the last log lines |

It stops by itself after `PS2_RECORD_MINUTES` (10) or with less than 2 GB left on that disk. The pictures are read back and written
by a thread of their own: when the disk cannot keep up a picture is left out (counted in info.txt), the game is never slowed. The
data is written every second, so a crash keeps all but the last one.

data.csv's columns (Raw Danger US): scene, player (number), x y z (the player's place), root_x/y/z (the player's first bone), health,
body_temp, vblanks_a_step (G+0x24C: 3 at 20 steps, 1 at 60), vblanks_since_picture (G+0x254: a step begins where it goes back to
0), vblanks (G+0x23C), camera_yaw, camera_height, camera_mode, camera_x/y/z (the camera block's place), weather, load_done.
`PS2_RECORD_WATCH` replaces them (`+...` adds): `name=expression:type`, comma separated; an expression is an address (hex) followed
by `[A]` (plus four times the word at A: a table by number), `*` (read the word there: a pointer) and `+H`; types w, h, b, f. The
player's 6th bone, for one: `b6y=5EAC80[48F3E4]*+F0*+4*+4*+4*+4*+4*+4*+44:f`.

`rd.py rec FOLDER` sums it up (length, steps a second, how far the player went, the camera, the scenes); `rd.py rec FOLDER video`
makes video.mp4 with ffmpeg (each picture as long as the game showed it; ffmpeg 5.1 or later reads QOI); `rd.py rec FOLDER png
[A-B]` writes PNGs; **`rd.py rec FOLDER_A FOLDER_B`** puts two side by side by time since each began, a row a second (the steps in
it, how far apart the players are, how far each moved, the camera's yaw) and then, for every column, the first refresh where they
part: the same place recorded at 20 and at 60 steps, with the same presses, shows what runs at the wrong speed at 60.

## v0.10.66

- **Settings > Debug > Bodies > Faces**: off, on, or each expression in turn (docs/ANIMATION.md, "The faces").
- **Settings > Debug > Light and HUD > Water at the lens / Effects at the lens**: what near the camera reaches the lens (docs/GRAPHICS.md, "The lens").
- **"Minimap text corruption"** (f098087): not the map's font. The picture kept in the report shows the developers' debug text ("ZD =
  0.984392 0.000000 0.175") printed over the top left corner, where the map is; "motspeed 1.000" in f102714 is the same. A state saved with
  *Developers' debug text* on brought the consoles' switches back (0x709E80 + 64 n + 56). Since v0.10.65 they are cleared every frame while
  the row is off.
- The frame-rate tables have 351 more words (docs/FRAMERATE.md). A recording made before them parts ways when played back: use
  `--replay-continue`.

## v0.10.71: more in one pass, a clearer picture, drops as you like them

A survey of the full-screen steps still drawn one by one, over 86 saved states (`PS2_PIXEL_OPS_LOG=1` prints them), and what became of each:

| Step | Seen in | Now |
| --- | --- | --- |
| the finished picture copied to the screen | every state | in the pass, and **line for line**: the game stretches its 448 lines over 449 and blends neighbours, which cost up to half the vertical sharpness in the middle of the screen |
| colour and depth cleared together | nearly all | in the pass (a step can write depth, with the ambient occlusion's marks) |
| fills with a depth test, an alpha test with a known answer, or a test of the alpha's top bit | about 40 | in the pass; one that can do nothing is dropped |
| a picture's alpha through a palette (8-bit pixels in the top byte) | 11 | in the pass |
| steps in the middle of a batch | the volumes | the batch is cut there |
| the blur at 256 x 128, the half-size picture, glow laid over the screen | about 40 | as before: they read neighbouring pixels |

| Place | Drawing and all, before to after (2x, software renderer) |
| --- | --- |
| f009596 | 2,654 to 1,488 (-44 %) |
| f034672 | 4,245 to 3,170 (-25 %) |
| f032450 | 2,912 to 2,544 (-13 %) |

With the line-for-line copy off, all 32 pictures compared in six places are the same bit for bit. Vertical detail in the middle of the picture with it on
(f011736): +29 % at the console's resolution, +3 % at 3x, where a line is thinner.

New in Settings > Debug: *Finished picture line for line* (`PS2_EXACT_COPY=0`), *Lamp light: rounding of surfaces* (off to 20 cm, 11 by default,
`PS2_HAND_LIGHT_SMOOTH=METRES`). *Full-screen steps together* covers the new steps too.

**Lamps.** The surfaces' directions came from the depth, so every triangle of a person was lit flat and its edges showed. They are smoothed over 11 cm
of the surface now, without crossing from a person to the wall behind.

**Water dripping off people**: improved, the game's, or off, and *Drop size*, *Drop length*, *Drop brightness*, *Number of drops* (Settings > Picture and
Options; keys.ini `water_drips = improved / game / off`, `water_drips_size` and `_length` 25 to 300, `_light` 0 to 200, `_amount` 0 to 100, percent).
With fewer drops, one is kept or left out when it first shows and followed as it falls, so none blinks.

**The Enhanced Edition's builder.** A rebuild keeps the disc when it was made from the same images, options, extra voices and tools (`hybrid.iso.made`);
a new version only writes its number on the title screens again. The first build with this version makes the disc once more. To force it, delete
games\RawDanger-Enhanced\hybrid.iso.made. The bar moves while the disc is made, and a drive with too little room is mentioned before the build.

## v0.10.70: where the graphics card's time goes, and pixel programs

The slow moments of December 30 (M1_01_00, M1_03_00, M1_05_00) had the graphics card at its limit. `PS2_GPU_PROFILE=FROM,TO,FILE` times each pass:
80 % was drawing, and in M1_03_00 two thirds of that were 24 passes over the whole screen of a handful of shapes. They are the PlayStation 2's
way to mask what lies inside a volume: the picture's green copied into another picture's alpha (40 strips of 16-bit pixels, the byte moved by
reading the memory in another format), the green filled, the depth buffer turned over by a blend, the volume drawn, the depth turned back, two
more copies, for each such thing.

None of these steps looks at any pixel but its own, so a run of them is one pass now (gpu.cpp `px`, gs.wgsl `pixel_ops`): each pixel's words are
loaded once, taken through up to 12 steps with the game's arithmetic, and stored once. Known steps: a fill, a copy of a pixel or of the high
byte of a 16-bit half to the same place in another picture, each with a blend and a write mask, over whole pages, with no test that can fail.
Anything else ends the run and is drawn as before.

| Place | Whole-screen copies in 24 refreshes | Drawing and all, before to after (2x, software renderer) |
| --- | --- | --- |
| M1_03_00 (f11800) | 192 to 24 | 1,797 to 1,435 (-20 %) |
| M1_05_00 (f60311) | 120 to 24 | 1,570 to 1,149 (-27 %) |
| M1_01_00 (f10436) | none there | the same |

Checked in eight places (the lamps, the snow, the river, the map screen, the hotel's water): every picture compared is the same, bit for bit. Settings > Debug
> *Full-screen steps together*, or `PS2_PIXEL_OPS=0`, switches it off to compare.

New in a slow report: **gpu.txt**, four pictures timed pass by pass on the player's own card, with the sums at the end.

## v0.10.69: the December 30 night recordings

| Recording | What it was |
| --- | --- |
| "water with black shading" (f011736) | the contact shadows: sheets of water running down a pillar shaded each other. They fall on ground only now, not on upright faces |
| "what is rage a roll in the controls setup?" (f020625) | two combined keys named after another game. *Walk keys turn too* (while held, the walk keys push the right stick as well) and *L3 + R3 together*; none by default |
| "make the F1 gui larger on screen" (f026946) | *Size of this menu* (normal / large / huge, large by default). It was tiny because the panel was sized for its longest tab, and Picture had grown to 26 lines; long tabs scroll now. Debug's long readings stand in the text below the list |
| "make the wet spot dynamic on the minimap" (f064829), "dew are way too static" (f071671), "minimap/ui should react to other environments like ice" (f017193) | water that lives on them: docs/GRAPHICS.md "v0.10.69" |
| "check if these water sims are running at normal speed" (f068771) | they are. The moving textures are clips made at 60 frames a second, moved one frame a step at 60 steps (0x3221C0, speed 1.0; 3.0 at 20). The water plane's own scroll (+0x264) is divided by three with its waves since v0.10.65 |
| "improve water dripping of hero or npcs" (f073892) | *Water dripping off people*: the engine's own drop for the game's 16 x 16 white blob (sizuku_01.imd, picture 1720, key a7ed1d9e22381a10) |
| "make the mouse wheel default to camera zoom ... middle mouse resets" (f078752) | the default for a new keys.ini, and *Click of the wheel* (keys.ini `wheel_click = reset / off`). The middle button stays L2 as well |
| "weird light effect on player using the improved light source, first person should have the light also" (f085708) | the back of the one who holds the lamp was lit as if it faced it, in flat facets; the side that is seen counts now. In first person the game makes a lantern's volume 1.0 instead of 1.75, so its light was half as wide |
| "improve the water and ice mix shader" (f020276) | drops freeze and thaw one by one: docs/GRAPHICS.md "v0.10.69" |
| slow moments in M1_01_00, M1_03_00, M1_05_00 | the graphics card at its limit (85 to 123 %). Frame generation copied each picture's depth and colours, and noted every moving vertex, although the game drew all 60 pictures itself: it rests then (the same scene: 3,257 submissions instead of 3,856, depth copies down to a third). `PS2_FRAME_GEN_ALWAYS=1` keeps the old way |
| (found here) recordings at 3x were lines and depths | the picture was copied before the submit thread had handed its drawing over |

Tests: `PS2_UI_WET=WET,SNOW,WARM` lets a minute and a half of it happen on the map at once; `PS2_UI_ICE=0...1` the cold on the map and HUD.

## v0.10.68: the December 30 evening recordings

| Recording | What it was |
| --- | --- |
| the river black round the boat (f025408) | v0.10.65's shadow lift took the water's reflection layer for a shadow (docs/GRAPHICS.md, "The lens") |
| "the UI cut off the shaders on screen" (f028757) | the lens kept off whole rectangles; now off the HUD's own pixels |
| "when there is snow mixed with water" (f042127) | wet snow and slush; frost redone |
| "when the player heat his body in the save point" (f051756) | the lens, the map and the HUD react to his temperature going up |
| dark spots on the floor away from his feet (the video) | the game's own: water dripping off him. Not touched |
| snow falling inside the circus tent (the video) | he was soaked, so his clothes did not tell of the roof; the picture does now |
| "it's possible to improve the boat controls?" (f025408) | *Rowing*, docs/CONTROLS.md |
| "audit on the wording of features in menus" | one name per option in both menus and in the messages; descriptions say what one gets. keys.ini names are unchanged |

New in Settings > Debug: *Weather on map and HUD* (how wet, snowed on and stained they are, and how lately he warmed himself).

Tests: `PS2_LENS_HUD=0 / 2`, `PS2_UI_WET=WET,SNOW,WARM`, `PS2_BOAT_STEER=0`, `PS2_PAD_TEST="FRAME,X,Y;..."` (the left stick from that frame on),
`PS2_PAD_TEST_LOG=1` (the boat's place, heading and speed). The compass he wears: the byte at +0x12 of the block the word 0x490548 points to (0 to 64),
read when a map loads.

## v0.10.67: the Windows build, and an audit

- **v0.10.65 and v0.10.66 did not build on Windows**: `env_reverb.hpp` used `std::max` without `<algorithm>`; Linux's C++ library brings it
  in by itself. The error did not reach problems.log: ninja lets the files under way finish, and `scripts/runtime.sh` showed the last 30 lines
  only. It now shows every error first, and the launcher no longer lists a compiler's warning as an ERROR.
- **`tools/check_windows.sh`** compiles everything with the launcher's own compiler, on Linux, before a release (with a generated folder it links
  ps2run.exe too).
- **Found by the audit** (static analysis; the engine run with the address, undefined behaviour and thread checkers in six places):
  - Settings > Debug: the lines for the lens and the room's echo were read by the window while the emulation wrote them; could crash. Locked.
  - Quitting while the live translation compiles: ps2run stayed, without a window, until the compiler was done (it held the log's pipe). At most 2 s now.
  - The room's echo kept a value that is not a number for good, had one ever come in. Refused now.
  - Faces after a loaded state or a rewind: the added blinks could wait for minutes; a head loaded in another's place kept its shapes.

## v0.10.72: the recordings of 2026-12-31

| Asked or seen | What became of it |
| --- | --- |
| "bad performance", "cutscenes always have bad performance in later maps" (f056869, f063011, f064651, f072885, f073889, f087951) | The log: the graphics card was 31 to 60 % busy, while the drawing thread stood 6 to 12 ms a picture waiting for the next screen picture, and 1 to 5 ms more for work in hand, after 7 to 20 ms of drawing: one after the other. Now the drawing is handed over first, and a second thread waits for the screen and shows it, while the next picture is already being drawn (`post::show_late`). Pictures compared bit for bit in two places: the same. Settings > Debug > **Wait for the screen beside the drawing** (on), with the wait in ms; off is the old way, to compare. **Pictures waiting for the screen** (2 to 4) |
| "too much zoom out bugs out the camera" (f046928) | The camera's lowest angle was worked out for the old distance: farther out it ended 1.4 m under the floor. Now for the new one |
| "make car controls more fluid ... WASD without delay" (f078646) | W and D together turned the wheels only as far as a stick at 28 degrees, and the game hardly reacts below 20. Now a key turns to 63 degrees at a crawl and 41 at speed; W keeps its full push while turning; of two opposite keys the last one pressed counts, on foot too. `PS2_DRIVE_TUNE="SLOW,FAST,LEAST"` (radians), `PS2_DRIVE_LOG=1` |
| "car lighting needs the same feature flashlights have, also dynamic shadows" (f080508) | The driven car's two headlights are lamps now, and every lamp throws shadows (docs/GRAPHICS.md, The hand lamps). Settings > Picture > **Shadows from lamps** |
| "light banding is normal?" (f032156) | It is: the console lights in 256 steps. Settings > Picture > **Smooth light bands**: on keeps faint textures, strong also takes wide bands and the faintest grain of dark walls |
| "if the player is running, the shader should react" (f034959) | Above a walk the wind of the run drives the drops outward from the middle, with tails; setting off, stopping or turning hard shakes heavy ones loose |
| "react based on camera angle or first person" (f040315) | What lands depends on where the glass faces: looking down nothing new comes and the drops stop running and drip off; looking up more. In first person a third less, more while running |
| "more snow than water: the dew should freeze faster" (f044546) | The speed goes by how far snow outweighs rain, spray and standing water: up to four times as fast. Under a roof on a snowy map slowly |
| "the dirtness of the minimap, how it works?", "a way to clean it" (f055883, f058194) | Dust, smoke and soot near the camera build it; stains are left where water dried. Rain and wading wash it, a run shakes it off, time takes the rest (a fire too in this version, not since v0.10.73). Settings > Picture > **The map cleans itself** (never, slowly, sooner, quickly), and Debug > **Clean the map now** |
| "no jiggle" (f066987) | Amber Brazil. It did move: at most 1.4 cm in a run, on eight vertices under a thick jumper. Where so few are found the swing is 1.6 times as large |
| "make the recording box accept huge texts" (f082271) | 8,000 letters, broken at words, growing downwards; Shift+Enter a new line, Ctrl+V pastes |
| "some jp textures are still not applied" (f075507) | This map's all are; its shop signs are in English on the Japanese disc too. 23 of about 1,200 elsewhere are not: 8 have no counterpart, 15 share a key with another picture |

- `PS2_LENS_LOG=1` says four times a second how many drops there are, how fast he runs, where the camera looks and how cold it is.
- Snow in the air indoors after loading a state: the roof is measured within a second now (it took three).
- For tests: `PS2_LATE_ACQUIRE=0`, `PS2_INLINE_COPY=0`, `PS2_RECORD_THERE=0`, `PS2_LAMP_SHADOWS=0`, `PS2_SUBMIT_LOG=1`, `PS2_PRESENT_SLOW=ms`.
- keys.ini: `deband = off / on / strong`, `lamp_shadows = on / off`, `map_dirt = keep / slow / normal / quick`.

## v0.10.73: temporal anti-aliasing, a map for each hero

| Asked | What became of it |
| --- | --- |
| "I can't add DLAA ... a temporal anti-aliasing of our own ... go ahead" | Settings > Picture > Anti-aliasing > **temporal** (keys.ini `smaa = taa`). docs/GRAPHICS.md, Temporal anti-aliasing |
| "make it default for the fire to not clean stain/etc" | A fire dries the map, and the stains, dust and soot stay. Rain, wading, a run and time take them |
| "the minimap state follows the hero story, if you switch to another hero, it's another minimap state" | Each hero's map is their own: how wet, stained, dusty, snowed on and iced it is, each mark in its place. By the player's number (0x48F3E4: 0 Joshua, 1 Amber, 2 Isaac ...). Kept in the game's folder (`map_state.bin`), written every 15 s when something changed. **Clean the map now** wipes the map of the hero being played |

Settings > Debug:

- **Temporal AA: show**: the picture; how many pictures are in each pixel (green: all of them, red: one; blue: something thin is known there); the moves (grey: still);
  the newest picture alone (the 3D trembles: that is the part of a pixel each is drawn aside).
- **Temporal AA: pictures mixed** (4, 8, 16, 32) and **3D drawn aside**.
- `PS2_TAA=1` turns it on whatever keys.ini says, `PS2_TAA_VIEW=0..3`, `PS2_TAA_HOLD=n`, `PS2_TAA_ASIDE=0`. `PS2_FRAME_GEN_LOG=1` tells each step's shift and whether its 2D is known or guessed.
  `PS2_MAP_KEEP=seconds`: how often the heroes' maps are written.

Found on the way: where one drives the car, the 3D's window offset was taken from a flat piece drawn after it (0, 0 in place of 1728, 1824), so frame generation's moves and
the wet look's bodies were off there. It comes from the 3D itself now.


## v0.10.74: the recordings of January 2

| Recording | What became of it |
| --- | --- |
| "depth of field", "motion blur" broken (f020587, f022363) | made anew: the blur follows each pixel's own way across the picture and leaves the hero sharp; the focus is on him while playing |
| "zooming out bugs the camera" (f028806) | the game keeps its distance at 10 m or less and, there, lowers what the camera aims at, 0.1 a step, under the floor. The wheel stops at 9 |
| "free camera tilt in the camera section" (f067625) | Settings > Camera > *Camera tilt* (wide / PS2) |
| "map dirt not removable by default, an in-lore way to clean it" (f079440) | `map_dirt = keep`: nothing washes it off. On the game's own map screen, with dry clothes, he rubs it with his sleeve, and most goes |
| "walk in first person, a toggle" (f085780) | Settings > Camera > *First person* (hold / press) and *Walk in first person*, both off. |
| "dirt random" (f088414) | drops, stains, ice and bits of snow lie differently each time (`PS2_LENS_SEED=n` fixes them for tests) |
| "minimap without art" (f091965) | the page was chosen by its name alone; some places have an empty one. The page with something drawn on it is taken |
| "white dome?" (f097579) | a street lamp's cone of light ended in a hard edge where it met the road; it fades now (`PS2_HARD_CONES=1`: as before) |
| "flashlight blinking" (f098255) | with two lamps of one colour a picture could light one twice and the other not at all |
| "water should react to the camera" (f105499, f106705) | a quick turn throws the drops aside, a tilt makes them run another way; in his own eyes too |
| the taxi (f123787) | below |
| "weird black outlines" (f135585) | the ambient occlusion took far surfaces seen at a flat angle for corners (`PS2_AO_LEVEL=0`: as before) |
| "missing map text" (f141368) | this page has no writing on any of the three discs |
| "minimap should alter if the textures are JP" | with Japanese signs the live map shows the Japanese pages (26 of them differ), made with the other Japanese pictures (`rd_jp_overrides.py`, `jp_maps`). The launcher makes them at the next start when they are missing |

Not done: street lamps, police lights and lit boards (f096157) still light nothing round them. The slow streets (f18385, f41922, f56390): the
graphics card's 10 to 14 ms a picture at 3x is spread over many passes, 60 to 70 % of it drawing the game's own shapes; no single one to blame.

### The taxi

Its block is the vehicle word 0x48FC3C (its first word points back at 0x48FC38).

- **The people.** +0x2E0: up to four character numbers. 0x283BF0 shows either them and the cabin's fine parts (wheel, gauges, meter), or a flat black
  figure for each (+0x1E80, 0x280 apart). It picks by bits 2 and 3 of +0x28AC. The driving step clears bit 2 each time; bit 3 stays, and is the one set.
- **The glass.** One 256 x 128 picture (intact, cracked, smashed), nearly opaque. Its palette is known by its content (0x2EF59118B2E3B0C3) as it is sent,
  and a copy with the plain glass at 34 % goes instead (gpu.cpp `car_glass`; `PS2_CAR_GLASS=0..1`). The game's memory and saves keep their own.
- **The driver's seat.** The game stays in its driving camera (mode 17); the eye goes where its own look round the cabin has it, 1.09 m over the seat and
  16 cm ahead, leaning with the car. The camera's first 0x200 bytes are put back before the next step: with only its place and direction put back, the
  camera behind swung round after the glance and the picture left the car. The headlights' glare (+0x6130 and +0x6700, brightness +0x5CC) is
  held at 0: seen from behind, its cards pile up to a white block.
- **Steering.** The stick's angle is from the car, not the camera. Measured at speed: up to 0.5 radians nothing, 0.55 some 60 degrees a second, 0.6 110,
  0.65 170, 0.72 230. `PS2_DRIVE_TUNE=SLOW,FAST,LEAST` (0.68, 0.60, 0.51).

Tests: `PS2_CAMERA_LOG=1` (the camera, the eye, the car), `PS2_DRIVE_LOG=1`, `PS2_WALK_VIEW=1`, `PS2_WALK_EYE=AHEAD,UP`, `PS2_CAMERA_ZOOM_NOTCHES=n`, `PS2_LAMP_LOG=1`.
