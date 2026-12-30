# Frame rate (US, SLUS-21501): what sets the 20 steps a second

Found in v0.9.7 while putting the uncapped frame rate next to the animation work. Addresses are the US program's.

## The pacing

- The graphics block G is at `*(gp - 0x3E70)` (gp = 0x493E70, so the word 0x490000; G = 0x7007F0 here).
- The vblank interrupt (0x2DA670, installed through 0x2A61D8 by 0x2DA630) runs up to four callbacks from a table at 0x6C3060;
  the first, 0x2CBBA0, counts vblanks: G+0x23C (all of them) and G+0x254 (since the last picture), and flips when one is due.
- **G+0x24C is the number of vblanks a step waits for: 3 on the US disc** (20 steps a second); 0x2CBD10 sets it (a0), 0x2CBD00
  copies it from G+0x250. The waits are at 0x2CBA10, 0x2CBC64, 0x2CBC8C, 0x2CBCBC and 0x2CBE84 (`G+0x254 < G+0x24C`).

## What changes with it

Setting G+0x24C to 2 or 1 makes the game step 30 or 60 times a second, but it is a fixed-step game: holding forward for 120
vblanks from the same place in the hotel moved Joshua 3.6 m at 3, 5.4 m at 2 and 9.2 m at 1 (1.5 and 2.6 times as far). Every
speed, every timer and the animation are counted in steps.

The game was written for a frame rate fixed when it was compiled: the European release targets 30 (and runs at 25 on PAL TVs),
the US and Japanese ones 20. The value is folded into constants all over the program (88 places load the float 20.0 alone; many
more hold numbers worked out from it, such as speeds per step), and the scripts' sleeps are counted in steps. Souzooka's 2019
"Raw Danger! 60 FPS project" (an IPS patch for the US program, plus overlay changes for the menus) did this by hand.

## Ways to more frames

1. **More steps** (the game at 30 or 60): G+0x24C, plus every constant that holds the frame rate. The most reliable list would
   come from comparing the US program with the European one (the same code compiled for 30): every word that differs only by
   the frame rate is one of them. Then 60 is the same list again. Needs the European disc's program (SLES).
2. **In-between pictures** (the game at 20, the picture at 60): the camera and every model drawn again between two steps, with
   the places and the bones halfway (the engine already sees each bone's build and the world-to-screen matrix, 0x5FD690). Needs
   the draw task run again without the game's step, or the native renderer's own draws (docs/NATIVE_RENDERER.md).

## v0.9.9: the European program compared

The European disc (SLES_545.87, VER 1.02, PAL) has the same 6207 functions in the same order as the US program; 6198 have the
same length. Compared word by word (`rd.py framerate US_ELF EU_ELF 30`, tools/rd_framerate.py):

- **About 1150 constants change with the frame rate**: about 400 in the code (lui/ori floats such as 20.0 -> 30.0 and 0.05 ->
  0.0333, li counts such as the vblanks a step 3 -> 2, slti bounds) and about 750 floats in the data tables (per-step
  amounts like 3 -> 2, 18 -> 12, 0.18 -> 0.12). Most change by x1.5 or x2/3; accelerations by x4/9; some counts are rounded
  (5 -> 8, 6 -> 8, 7 -> 10); some angles per step were tuned for the PAL TV's 25 (pi/16 -> pi/20).
- Left out after a look at each: a sound number (0x209670), a table's size (0x24B68C), a place (0x348728), a bit mask
  (0x144FDC) and a value set with a screen size (0x19C390/98).
- The 79 code overlays (map scripts, menus) differ too, nearly all by the moved addresses of the main program's functions;
  about 120 small counts in them look like frame-rate ones (not applied yet).
- The data files are the same apart from the menus' pictures (IMENU), BOOT.DAT and one map file.

**Tested**: the US program with the European constants (patches/framerate/SLUS-21501_30steps.pnach, translated again) steps 30
times a second; after a fresh map load (the map select, the hotel), holding forward for 2 s moves Joshua 3.60 m, as the
original at 20. (From a saved state the old values copied into the characters when the map loaded stay: 5.40 m.)

**60 (extrapolated)**: the same changes applied three times instead of one and a half (x3, x1/3, x1/9, per-step factors
cubed-rooted): 2.85 m in 2 s, so not right yet; next, the walk at 20, 30 and 60 sampled step by step to find which
constants do not follow the law, and the overlays' counts.

**Not offered yet** in RawDangerPC.exe: the cutscenes, the scripts (the overlays), the menus at 30 and the PC version's own
features (the orbit camera's turn per step, the mouse look) still need checking at 30.

## v0.10.0: 60 works, with the EE overclocked

The first 60 table walked 2.85 m in 2 s. The reason was not the table: counting the pictures showed the game made only about 48
steps a second, because a step's work no longer fitted in one vblank of the emulated EE (the engine charges one cycle an
instruction; PCSX2's 60 fps patches need its EE cycle rate raised for the same reason). With PS2_EE_OVERCLOCK=2 (engine patch
0044) the same table walks 3.60 m, as at 20 and 30. The table (patches/framerate/SLUS-21501_60steps.pnach) now snaps each 20 -> 30
change to its law first (x1.5^n with n = +-1 or +-2, or x1.25^n for the few tuned to the PAL TV's 25), so a rounded count
(5 -> 8) becomes 15 at 60, not 18.

Still to do before it is an option: the overlays' counts, cutscenes, menus, and the PC version's own per-step features.

## v0.10.2: the overlays, and an option for the Enhanced Edition

- **The code overlays** (map scripts, menus, the title; `OVERLAY\DISC\*.BIN`): compared with the European ones the same way
  (tools/rd_framerate.py `overlay_words`, functions paired only when their instructions match, the calls and pointers into the
  program, which moved, left alone): **218 constants in 28 overlays** (the script waits such as 40 -> 60, 120 -> 180 vblank
  counts, the item menu's 102.4 -> 68.27 per step, the title's 0.05 -> 0.0333). None in their data. The overlays are translated
  from the disc, so the Enhanced Edition writes them into its own disc (`rd_hybrid.py --eu ... --steps 30|60`; the layout
  file says `steps = N`).
- **Checked at 30**: the tutorial from its menu (the right disc: a save state made with the Enhanced disc reads its sound banks
  past the end of the US disc's ROOT.DAT and waits for ever) to the first words of the guide: the loading, the walk-in
  cutscene and the first dialogue box come at the same moments as at 20 (within the 50-vblank samples, the 30 version a
  sample earlier from a faster load).
- **The PC version's per-step features**: the orbit camera turns by the game's own per-step stick amount (scaled with the rest);
  the livelier hero's layers already use the time between steps; the head turn and the wet look eased a fixed share a step,
  now the same pace in time (engine patch 0046).
- **The option**: RawDangerPC.exe, MODERN, **Game speed: 20 (original) / 30 / 60**, experimental. A change makes the disc and
  the program again (the disc's overlays and the program's constants, patches/framerate). 60 runs the emulated EE at twice
  its clock (PS2_EE_OVERCLOCK=2, set by the launcher when the game was built for 60).

Not checked yet: every menu at 30 and 60 (the item menu, options, the map), the cutscenes after the tutorial, 60 in the
overlays (the law extrapolated, as for the program).

## v0.10.3: named as frames a second; what 60 does

- The launcher's option is **Frame rate: 20 FPS (PS2) / 30 FPS / 60 FPS**: the PS2 game moves and draws its world 20 times a
  second (one step, one picture, every 3 vblanks); at 30 and 60 it does both 30 or 60 times a second, at the same pace. ("Game
  speed" read as how fast the game runs.)
- **Measured**: Settings > Debug > Stats shows "Game steps": the steps counted a second (once a step, as the hero's head bone is
  built) and the vblanks the game waits for a step (3, 2, 1); the same goes to the log every second while the stats show, and
  `PS2_STEPS_LOG=1` prints it every 5 s. In the tutorial at 60: 60.0 steps a second, every second.
- **What still runs fast at 60**: the tutorial's walk-in cutscene takes 300 vblanks at 60 against 400 at 20 and at 30 (the
  same disc and start, 50-vblank samples): a third quicker. The walk speed (3.60 m) and the loading are right. So some
  per-step count the European release has at 30 is extrapolated wrongly to 60 or is not among the words compared (functions
  whose length changed in the European program are skipped). 30 is the one to use.
- The 60 build's picture rate: it needs the emulated EE at twice its clock (PS2_EE_OVERCLOCK=2, set by the launcher), and the
  host CPU running it at 1.9 cores in a busy room (reported: 40-58 FPS). A frame rate above 60 (the picture drawn more often
  than the game steps) would need the pictures in between made up; not planned.


## v0.10.4: "20 FPS shown at 60 Hz", and what an uncapped frame rate takes

- **Yes, the PS2 game is 20 updates a second.** The US program waits 3 vblanks (G+0x24C) between two steps of its world, and it
  draws one picture per step: 20 pictures a second, each shown on 3 refreshes of a 60 Hz screen. The engine shows that as
  60 Hz, but only every third refresh is a new picture. The 30 and 60 options change the step itself (the European constants),
  so the world moves 30 or 60 times a second at the game's pace.
- **Uncapped (more pictures than steps), the plan**: the game stays at its step rate (20 or 30, whichever is exact) and the
  engine makes the pictures in between itself. The pieces already exist: every 3D draw goes through VU1 programs fed with the
  camera's and the bones' matrices (VIF UNPACKs), the bones are built by one function the engine already runs (host call 202),
  and the camera by another (host call 203).
  1. Record a step's VU1 packet stream (the UNPACKs and MSCALs of path 1) and its 2D draws (paths 2 and 3) once.
  2. For each picture between two steps, replay that stream with the matrices blended: the camera between its last two
     places, each bone between its last two turns (quaternions), the world positions by the same fraction.
  3. Draw the 2D (HUD, texts) from the latest step only, so menus never lag.
  4. A limiter: a frame-rate cap in the settings (60 / 120 / 144 / the screen's / off) and the presentation paced to it.
  The costs: one step of latency (the picture shows a moment between the last two steps), the replays cost a full draw each,
  particles and anything the game places without a matrix stay at the step's place, and matching each matrix to its previous
  step needs a stable key per object (the VU1 program and its data address work for most). Days of work; the first test is the
  camera alone (everything blended only by the camera), which already makes turning smooth.

## v0.10.5: frame generation (the camera between two steps)

Settings > Display > **Frame generation** (keys.ini `frame_generation = off | smooth | predict`; also a row in the game's PC
options). The game still steps 20 times a second (or 30 with the 30 FPS build); the engine makes the pictures in between, so
turning the camera, orbiting the hero and walking scroll at 60 pictures a second.

How (engine patch 0049, runtime/src/gs/gpu/interp.wgsl):

- **The matrix is exact.** Logged vertices and matrices showed that the GS's x and y (in pixels with the window offset), its depth
  and its Q are the game's world-to-screen matrix (0x5FD690) applied to the world point: x/w, y/w, z/w and 1/w, to 1 part in 10⁴.
  So a pixel with its depth goes back to the world through the inverse of the matrix it was drawn with, and onto the screen of
  any other camera. One 4 x 4 matrix per picture, no guessing.
- **Which matrix goes with which picture**: host call 203 (the camera's frame, at the start of each step) sends the matrix still in
  0x5FD690, the one the pictures before it were drawn with, in order with the drawing (a queue message; with the threads on it
  passes the vector-unit thread like the drawing does). With it go the hero's twelve limbs in the world.
- **The depth**: copied (one value per game pixel) where the AO goes, when the 3D is finished. The game reads its picture several
  times a step (a copy of the last picture at the start, with the depth just cleared; after its 3D; after the rain, whose streaks
  write their depth): the copy after the most drawing with the depth test is kept.
- **Each refresh**: smooth shows refresh k of a step with the camera (k + 1) / 3 of the way from the step before (the last one is the
  game's own picture); predict shows the game's picture first, then the camera carried on by 1/3 and 2/3 of the last step's move.
  The matrices are blended element by element (fine for the few degrees of one step).
- **The pass**: every sample is moved (2 x 2 splats, the nearest wins: no cracks where the picture stretches), the HUD's boxes stay
  where they are (the 2D drawn after the post passes, as for the lens rain), the hero moves with her torso (as one piece: moving
  each limb on its own tore the picture where the pose changes; the pose itself changes at the steps), the hair (drawn without
  depth) takes the head's depth, background samples right beside something nearer (blended edges, glow) and the rain's thin
  streaks are left out, and a gap (what was behind something that moved aside) is filled from the farthest landed neighbour to
  its left or right. A cut (the screen's middle moving more than a quarter of the picture in one step) makes no pictures.
- **Measured** (a rainy street, the camera turning at full speed: 45 game pixels a step): the background moves by 15 pixels a
  refresh instead of 45 every third; warping a picture to the step before's camera matches that step's own picture (mean
  difference 5.8 against 8.1 unmoved, the rest is the rain and the gaps).

What it does not do (yet): other characters, cars and things the game moves are shown where they were at the step (they keep
the 20-a-second motion, as before); the hero's animation stays at 20 a second; gaps beside the hero show stretched background for
a sixtieth of a second when the camera turns fast; films and menus (no camera step) are shown as the game draws them. Above 60
pictures a second (a 120 / 144 Hz screen) is the next step: the same pass at any moment, timed by the clock instead of the
refresh.

## v0.10.6: the characters' animation in the made pictures

Is a deep change to the engine needed to make the animation smooth too? A **motion buffer** (the renderer writing, for each
pixel, where it was a step earlier, as modern games do) would cover everything that moves, cars and loose things included, but it
means matching every vertex between two steps and a second output in the compute rasterizer. Raw Danger's characters take a
shorter way: the engine already sees every bone of every character being built (host call 202, the head turn), so each step mark
now also carries every character's bones (engine patch 0050):

- From the character table (0x5EAC80, 235 entries, the model at +0xF0): each model's bones, each bone's parent and its world
  matrix (rows at +0x10 .. +0x40). 337 bones in the rainy street (the hero and six others).
- Per refresh, per bone: its segment (from its parent) as drawn, and the matrix that takes a point on it from the step drawn to the
  moment shown (the inverse of the drawn matrix times the matrix blended between the two steps). Per character a sphere round its
  bones, so a pixel tests only the characters it is near.
- A pixel within 35 cm of a bone moves with that bone, turn included: arms swing, legs step and the skirt sways between the steps
  instead of jumping at them; the character stays in one piece (neighbouring bones share their joint). The hero's hair (drawn
  without depth) takes the head's depth first.
- Settings > Debug > Frame generation view **bones**: each pixel moved with a bone, tinted in that bone's colour.

Still left: things that are not characters (cars, debris, doors) move at the step rate; gaps beside a moving character can show a
thin streak.

## v0.10.7: more than 60 pictures a second (a limit)

Settings > Display > **Pictures a second** (keys.ini `fps_limit = 60 | 120 | 144 | 165 | 240 | none`), with frame generation on.
At 60 nothing changes: one picture per refresh of the console. Otherwise (engine patch 0051):

- The game's presents (60 a second, one per console refresh) only **take** its picture: the display read and SMAA, kept in a buffer.
- The **window thread** shows pictures at the limit's pace (between its other work: it now hands over after 2 ms of drawing
  instead of 8, so a picture is not late behind a long frame). Each is made from the taken picture with the camera and the bones of
  the moment it is shown, **by the clock**: the time since the step's mark over the time a step takes (measured between marks and
  smoothed, so a PC that cannot keep the console's pace gets pictures spread over its real steps, not bunched at the start).
  Smooth: a third of the way at once, the step itself two thirds of a step later, held until the next; predict: the step itself at
  once, carried on until the next.
- The pair of steps used is the one taken with the picture (a step's mark can come a moment before its picture).
- The surface already presents without waiting for the screen (immediate or mailbox), so the limit is the pace; without a limit
  the pictures come as fast as the graphics card makes them. Set the limit to the screen's refresh rate.
- Settings > Debug > Stats on screen: "Pictures a second": shown and from the game.

Measured here only on a software graphics card (about 12 pictures shown per 3 game pictures a second, the pass being the limit
there); the pacing, the moments and the pictures were checked with the log and saved pictures. A real graphics card should make the
pass far faster (not measured yet: the stats row shows it).

## v0.10.8: things that move and are not characters (a motion buffer)

Frame generation moved the camera (v0.10.5) and the characters through their bones (v0.10.6); a car, a piece of debris or a door
that moved between two steps stayed where the step drew it. Now each step keeps the 3D geometry it drew (the vertices of the
depth-tested, depth-writing batches of the game's 640-wide picture), brought back into the world with the step's exact matrix. The
same batch a step before (the same texture and setup, the same number of vertices, the nearest) is compared with it, place by place:

- a batch that moved more than the depth's precision there and at least a game pixel on the screen (once the camera's own move is
  taken out), and less than 3 m, is a thing that moved;
- its turn and shift are fitted (Horn's method), and the fit must explain the move to a tenth (rain, splashes, ripples and other
  effects change shape as they go, and do not pass);
- batches next to each other that moved alike become one thing (a car drawn in many strips): its box in the world and the matrix
  that takes it back to where it was a step before.

Up to 128 things go to the GPU each step with the bones. A made picture's pixel that is on no character's bone but inside a thing's box
is put along that thing's move, to the moment shown (between the two steps, or past the last one in "predict").

Left out, on purpose: the characters (their bones do it); what writes no depth (rain, smoke, glows); sprites set to face the screen
(one depth for all their corners: lights, flares); anything with a corner at the camera (drawn pressed to the nearest depth: it comes
back to the camera's place and would follow it); and anything cut at the picture's edge (the game's clipper makes corners there that
are not points of the thing). So a thing crossing the edge of the screen is not moved until it is all in the picture.

Checked: in the scenes at hand (two of the first chapter's, still and with the camera turning, and three more) nothing is taken for
a moving thing (0 a step, where the first version found 140 to 430: rain, clipped walls, flares, the sky pressed to the camera). The
whole path was checked with `PS2_FRAME_GEN_OBJECTS_TEST` (the scene slides in the made pictures, the hero and the HUD stay, the real
pictures are untouched). None of those scenes has a car or debris moving, so the first real one is still to be seen: Settings > Debug
has the switch (on / off, to compare), the view (a colour per thing) and the log (each thing, with why the others were not taken).

## v0.10.9: the HUD's own pixels, the gaps from the step before, the FPS shown

Looking at the made pictures as the camera turns round the hero showed what still gave them away:

- **The HUD's boxes.** The HUD stays still in a made picture, but what stayed was the rectangle of each HUD draw, and most of it is
  the scene seen round an icon or a letter: a darker or lighter box round the water drop and the compass. Now the 3D picture's
  colours are taken with its depth (before the HUD, the game's colour filter, the AO and the wet look). In a box, a pixel is the
  HUD's when its change from that picture is unlike the change at the scene just left and just right of the box on the same row
  (the filter changes all of them alike; the HUD does not). Only those stay; a 2-pixel ring round them (the soft edge, a
  see-through backing) is neither kept nor moved but filled from the scene, so no faint copy of the HUD is dragged along; the
  rest moves with the scene. A 24- or 16-bit frame buffer keeps the old whole boxes.
- **The gaps.** What was behind the hero (or anything that moved aside) was stretched from the pixels beside it: as the camera
  turned, a flat block the size of the hero beside her head. Now there are three snapshots in turn (the step shown, the one
  before it, and the next being taken), and each step's picture as shown is kept. A gap takes what the step before saw there,
  moved to the moment with that step's own matrix and depth: only its still background (nothing on a character, a moving thing,
  the HUD, nor round where the hero's head was, whose hair writes no depth). What neither picture saw is still stretched.
- **Long hair.** The hair rule (a pixel on the head's capsule farther than the head takes its depth) reaches 1.3 of the head's
  radius instead of 1.1: a faint copy of the hair's ends was left behind.
- **FPS.** Above 60 the FPS stat counted the game's 60 refreshes, not the pictures shown: with 30 steps and 120 pictures it said
  60. It now says what the screen gets ("(frame generation)"); Pictures a second still shows both. And Pictures a second above 60
  says "(FRAME GENERATION IS OFF)" when it is: without frame generation there is nothing to show between the game's own pictures.

Still at the step's rate (nothing to move them by): the game's logic and input, rain, smoke and glows (they write no depth),
lights and texture animation, water and cloth that bend without bones, the HUD's own changes, and things cut at the picture's edge.

## v0.10.10: things crossing the picture's edge

v0.10.8 left out any batch with a corner at or past the picture's edge: the game cuts what crosses it there, and those corners are
not points of the thing (taken for one, a wall cut at the edge seemed to slide with the camera). So a car half on screen was not
moved, and nearly every big piece of the scene was out (1700 of the 2000 batches of a step in the first chapter). Now each corner
is marked when it is drawn: one within 2 game pixels of the edge, or past it, has no place, and nor has one at the near plane (within
1.5 m of the eye: where the game cut what goes behind the camera, it moves with the eye). A batch is compared by its other corners
(the same ones a step before), at least 4 of them, with the same checks as before (a rigid move, a game pixel on the screen).

Checked on four saved scenes, still: none moved in three; in the first chapter's street, 5 a step: long thin strips past the wall,
below the street, sliding sideways 0.7 to 1.7 m a step while the eye stays put (with near-perfect rigid fits), the flood water
running in the river; those are moved now, as they should be. The log line of each moved thing (Settings > Debug, each moved thing
in the log) also gives its move and the eye's, to tell a thing that moves from one drawn with another step's camera.

## v0.10.11: follow, and recordings to compare 20 with 60

**Follow** (Frame generation: OFF / SMOOTH / PREDICT / FOLLOW). Smooth shows each made picture between the last two steps: never
wrong, but up to a step behind (50 ms at 20 steps). Predict carries the last move on: no delay, but past the place when a move
stops or turns. Follow takes the last three steps' matrices and looks at the screen's middle: when the last two moves were alike
(a steady turn or walk), it leads as predict; when they differ (a turn begun or stopped, a cut), it stays between the steps as
smooth; and anything between, by how alike they were. It follows the game's own step: the refreshes a step takes are counted (3 at
20, 2 at 30, 1 at 60, where there is nothing to make at 60 Hz but the pictures above 60 still are). In a camera turn in the first
chapter: two thirds of the pictures led (steady), a third stayed between (the turn's start and end). The log (Settings > Debug,
each step in the log) gives the lead of each paced picture.

**Comparing 20 with 60.** The F9 recording (docs/DEBUG.md) keeps the game's numbers every refresh; `rd.py rec A B` puts two side by
side by time and says where each number first parts. A first try, from the tutorial's state saved at 60 (Del Ray relief centre,
the talk before the walk-in), with Cross every 2 seconds in both: at 60 the camera and the hero went on at once and the hero walked
from 6.9 s; at 20 (the step forced back to 3 refreshes) the talk took until 12 s. That state was made at 60, so its scene was set
up with 60's numbers and the 20 run is not a fair one: the comparison needs a save taken before a map loads (the title, or a
quick save on the map before a door), played to the same place at 20 and at 60 with the same presses. Not found yet: which of
the 60 table's words make the walk-in cutscene a third short (v0.10.3).

## v0.10.12: the characters' animation at 30 and 60

Reported: at a higher step rate the characters' clips ran too fast, a walk cycle three times where it should be once. Found:

- The animation player (0x3221C0) moves each clip on by its speed (+4) every step, and the sampler (0x324ED0) adds it to the clip's
  time. The speed is set (0x3226C0) as the clip's rate x 60 / the steps a second, a float at gp-0x61FC (0x48DC74): the clips are made
  at 60 a second, and the game moves them 3 of their frames a step at 20.
- That float is set once, at start, by 0x16E800: `lui v0, 0x41A0` (20.0) then 0x323860. The European program sets 30.0 there
  (`lui v0, 0x41F0`). The 30 and 60 tables did not have it, for two reasons in tools/rd_framerate.py: a float made by a lui alone
  was only looked at when it was the register's last lui in the function (here v0 is used again after), and a function whose
  European one is a few words longer or shorter (this one: 316 words against 304) was left out whole.
- Both are fixed. A lone lui is checked whenever its register is used for another one; a pair of different lengths is lined up
  where its words match (immediates left out, runs of 6 or more, 80% of the shorter one at least) and those runs are looked at
  as before. The tables have 1245 words each, were 1154: 90 more, among them 21 more "20 -> 60" floats (other rates set the same
  way) and 0x16E800 (20.0 -> 30.0 or 60.0). The word 0x48DC74 itself is set too, for a state saved at another rate.

Checked from the first chapter's street, walking 4 s at 60 steps: with the old table the legs went round 31 times (0.63 m a
cycle: the feet scrambling), with the new one 10 times (1.96 m a cycle, the stride at 20). (The walk itself covered twice the
ground of one at 20 in both: the state was saved at 20 and the scene's own numbers are set when its map loads; after a fresh map
load the walk is right, v0.10.0.) The Enhanced Edition's code overlays get the same fix when it is made again (the launcher's
Enhanced Edition, rd.py hybrid), the program's words at the next start.


## v0.10.13: 60 by default

The launcher builds the Enhanced Edition at 60 steps a second unless 30 or 20 is picked under **Advanced...** (`EnhancedSteps=` and
`EnhancedStepsAdvanced=1` in launcher.ini). Why the number is still chosen before the build and not followed at run time: Raw Danger
is a fixed-step game. Its speeds, timers and animation rates are constants compiled into the program (the 1,245 words of the
tables) and copied into the maps' data when a map loads; the translated program cannot change its own code while it runs. So the
step rate is fixed per build, 60 being the one that matches a 60 Hz screen at the game's own speed. Above 60, frame generation draws
pictures between the steps (paced to the screen, up to 240 or no limit), so the picture follows the monitor while the game's world
keeps its step.

## v0.10.20: 90, 120, 240 steps a second?

Asked: frame generation is not needed, 60 steps already look smooth; can the game step 90, 120 or 240 times a second instead?
What it takes, and why it is not done:

- **The step is tied to the vblank.** The game waits G+0x24C vblanks between steps (3 at 20, 1 at 60). Below one vblank there is
  nothing to wait for: 120 would need the emulated video signal itself at 120 Hz (two vblanks in each 1/60 s), and 90 is not a
  whole number of 60 Hz vblanks at all.
- **The processor's cost goes up with the steps.** 60 already needs the emulated EE at twice a real PS2's clock
  (PS2_EE_OVERCLOCK=2), and in the reports the game thread is what limits 2x and 3x on a fast PC. 120 is twice that work a
  second, 240 four times: no PC runs the game's own code that fast through the translation (its vector maths are already in
  the fast form, v0.10.19 profile).
- **The game's feel is in about 1,245 constants** tuned for 20 and checked against the European program's 30. 60 is the same law
  taken one step further, and it is already not exact everywhere (the tutorial's walk-in cutscene runs a third quick at 60,
  v0.10.3): each doubling past that is a guess on top of a guess, and the physics, the collision and the scripts' waits were
  never made for steps that short.

So the step stays at 60 (the most a 60 Hz vblank gives, and the one checked), and the work goes into making 60 itself right:
the per-step counts that the 20 -> 30 comparison does not reach (the cutscene timing above). Pictures above 60 stay frame
generation's job; it can be left off.

## v0.10.59: the wet and cold rates

Reported: at 60 the hero got wet and cold three times as fast. The clothes' wetness (raised at 0x1B3258: the rain's rate from the
map's data x the difficulty factor at 0x3AAFF0) and the body temperature (lowered at 0x14A924: a rate made over 15.0 and 1.5 at
gp-0x7DA0 / gp-0x7DA4) are per step and outside the European table. The 30 and 60 patches scale them (x2/3 and x1/3); docs/DEBUG.md
v0.10.59 has the measurements.

## v0.10.65: the water's surface

The waves were three times as fast at 60: the stepper (0x23BDB0) takes its speed and what is left of a wave per step from the maps'
data, which no table reaches. Host calls 210 (the step) and 211 (the drops) scale them by the step rate; docs/DEBUG.md v0.10.65.

## v0.10.66: the whole numbers of the data

The comparison with the European program (`tools/rd_framerate.py`) read the code's constants and the data's floats, and left the
data's whole numbers out. Read now (`data_ints`, small blocks lined up one after the other; a table whose every entry changed is taken
where the block before it lay): **351 more words** in the program's table for 30 and 60, and the whole numbers of the menus' overlays
(the title 28, the compass menu 4, the results 4). At 60 steps a second these ran three times too fast:

- **the wait between blinks** (0x48C110 / 0x48C114: 20 to 60 steps, used at 0x143444, 0x14350C, 0x14356C): people blinked about once a
  second; now every two or three
- the time an expression takes to come in (0x3A9CF8 to 0x3A9E9C, shorts: 6 steps, the European 8)
- a count of 1200 steps (a minute) in each of the 236 characters' own record (0x3AB620, every 0xF8)
- some forty waits of what characters do (0x48C034 to 0x48C28C, read by the code at 0x127000 to 0x17FE20): 7, 10, 14, 20, 60, 140, 600
- the opening and closing of windows and menus (5, 7 and 40 steps), the title's timeline

All are constants (never written by the program). Checked: the blinks timed for 17 s, five recordings played on with the new table.
Not reached by any comparison: numbers in the maps' data, which are the same on both discs (the water's was one, v0.10.65).
