# Picture settings and modern graphics: what is in, what is next, what cannot be done

In the game: F1 -> **Settings** (tabs: Display, Picture, Sound, Controls, Options, Game, Debug; saved in `keys.ini` in the game's
folder). The older rows below still name the page they were on when they were added.

| Setting | What it does |
|---|---|
| Distance fog (Picture) | **v0.10.29**: the GS's fog as the game made it, **light** (half) or **off**. Each vertex carries a fog amount; the console's games used it to hide how short their drawing distance was. Changes at once (keys.ini `fog = game / light / off`). See "Distance fog" below. |
| Internal resolution | 640 x 448 (the console's) times 1 to 8, or **auto**: the one whose picture is at least as tall as the screen, so the window only ever shows it reduced (supersampled), never enlarged; no filter is needed then. **v0.10.40: auto also follows the graphics card**: 2 s below full rate with the card the limit, one step lower (2x at least); 12 s at full rate with the card mostly idle, one step back up (never above the screen's); a step up that is slow again within 15 s holds the lower one 2 minutes. The log says each step (`[video] auto resolution: 3x -> 2x`); `PS2_DYNAMIC_SCALE=0` keeps auto fixed. Changes at once. **Direct3D 12 holds 4x at most** (it binds 128 MB of one buffer, and the picture's working memory is 8 MB times the scale squared); higher asks are held to 4x and the menu says so (v0.10.4; before, 5x and up failed and the game stopped or showed nothing, which is what auto picked on a 4K screen). Vulkan drivers mostly allow 8x. Above 1x the engine draws everything with its compute painter (the fast drawing path needs 1x), so it costs more. |
| Frame generation (v0.10.5) | **Off** (default), **smooth** or **predict**: 60 pictures a second from the game's 20 (or 30), the camera moved between two game steps (docs/FRAMERATE.md, "Frame generation"). Smooth shows the camera between the last two steps (always where the game went; two thirds of a step behind), predict carries it on past the last step (no delay; a little off where it turns or stops). Experimental: gaps beside the hero when the camera turns fast. keys.ini `frame_generation`. |
| Pictures a second (v0.10.7) | With frame generation on: **60** (the console's, default), 120, 144, 165, 240 or no limit. Above 60 the window makes and shows pictures at that pace, each with the camera and the characters' bones of the moment it is shown; the game itself still steps 20 (or 30) times a second. Set it to your screen's refresh rate. keys.ini `fps_limit`. |
| Graphics API (v0.10.4) | **Auto** (Direct3D 12 on Windows, the faster painter on the PCs measured, but Vulkan first when the resolution asked for is above 4x), **Vulkan** or **Direct3D 12**; from the next start (keys.ini `graphics_api`). The one asked for is tried first and the other one when it cannot start, so a PC without a Vulkan driver still gets a picture. The log names the API used (`[gpu] graphics API: ...`). Which is faster depends on the card and driver: try both (Settings > Debug > Stats shows the frame time). |
| Game runs behind the F1 menu | **On** (default): the game goes on while the F1 menu is open (its input is held back); off: it waits, as before. With *Pause in background* on, leaving the window still makes it wait. |
| Anti-aliasing | Off, *smooth edges* (an edge-direction blend along jagged stairs, FXAA-like, done while enlarging) or **SMAA 1x** (on the console picture before it is enlarged: finds edges by brightness, measures each edge's length and shape, and blends just enough across it; a port of the MIT reference implementation, HIGH preset). **Temporal** (v0.10.73): over several pictures, see Temporal anti-aliasing below. |
| Upscale filter | How a smaller picture is enlarged to the window. **Raw pixels** (the default now): every console pixel stays a hard square, only the border between two pixels is blended over one screen pixel, so a window of any size shows clean, even pixels without a blur. Soft (TV): a plain blend. Sharp: a cubic enlargement with light contrast-adaptive sharpening. **FSR 1**: AMD's edge-adaptive enlargement (EASU): finds the direction and length of the edge under each screen pixel and stretches a sharp lobe along it, clamped to the nearest source pixels, so slanted edges and text grow clean without blur or halos; best for a 1x picture on a big screen. Each also with *smooth edges* (an edge-direction blend along jagged stairs, FXAA-like). |
| Integer scaling | The picture is enlarged by a whole number only (1x, 2x, 3x of the console's rows), so every row has the same height; black borders take the rest of the window. |
| Rain on the lens | **On** (default) / off: as hard as the map's rain (light, steady, heavy: the game's weather word, eased in and out), with random gusts and lulls; drops land on the camera while playing (not in menus or films: the launcher passes Raw Danger's scene word, `PS2_LENS_WHEN=0x48F488=21`), cling, run down and fade; each one shows the picture behind it flipped and drawn in, like a water bead. Our own effect, written for this project (see below). |
| Master volume | 0-100 %, 10 % steps. |
| Sound quality (v0.10.29) | **High** (default): the sound chip reads its voices between their samples on a curve (Catmull-Rom through the same four samples the chip uses): clearer highs, less metallic on pitched-up sounds. **Original**: the chip's own four-point filter, sample for sample as PCSX2 (v0.10.31, upstream's new sound chip; before, a straight line). keys.ini `sound_quality = high | original`, `PS2_SPU2_CUBIC=0 / 1`. |
| Cutscene bars | Their opacity, **0** (left out, the default since v0.10.29) to 100 % (as the game draws them). keys.ini `black_bars`. |
| Widescreen menus | The character select's and the compass menu's 3D models keep their shape in 16:9 (their own aspect word follows the widescreen switch; docs/ROADMAP.md, "Menu 3D models in widescreen"). |
| HUD and live map (Options) | docs/UI.md: the HUD's shape in widescreen, when it shows and how long it stays; the live map's size, scale, corner, turning, when it shows. |

## Anti-aliasing at a high internal resolution

SMAA works (a debug view of its passes shows the edges found, the weights and what the blend changes), but at the internal
resolution the game normally runs at (AUTO: the picture at least as tall as the screen, then reduced to the window) the picture is
already supersampled: the stair steps it would smooth are smaller than a screen pixel, so switching it shows little or nothing.
Anti-aliasing matters at 1x and 2x. v0.7.7 also reads SMAA's search table with point filtering, as the reference does.

v0.10.4, measured on the same frame (`PS2_PRESENT_DUMP=<vblank>,<file.ppm>` writes the picture as the window gets it, after
SMAA, with SMAA's edges and weights beside it): in a street at night SMAA changed 0.4 % of the pixels, and the stairs on the
hero's outline stayed. Raw Danger's pictures are dark (night, rain, the filter's haze: most pixels at 5 to 25 % brightness), and
on the plain luma almost no edge passes the reference's threshold (0.1). The edge test now compares the square root of the
brightness, which spreads the dark tones: about twice the pixels get smoothed there, bright scenes nearly as before. It stays a
light touch: SMAA 1x moves colour across an edge by a fraction of a console pixel, so at 1x on a big screen (each console pixel
a block of screen pixels) the steps are still visible. For clean edges, raise the internal resolution: 3x or 4x is real
supersampling, and it is what *auto* picks.

## Original PS2 Post Processing Filter (the game's colour filter, the old "blur filter")

In short: **on by default since v0.8.0.** It is now GPU friendly (one GPU pass instead of about 2,800 small draws a frame, the
same picture to the last bit), and the blurry picture people knew from it is fixed (v0.7.5: the blur was not the filter's
intent but the way the copy of the frame it works on was read; read crisply, only the intended glow, tint and haze remain).
Switch: F1 -> Settings -> Picture, the game's own Options list, or RawDangerPC.exe (recomp.ini `[Original PS2 Post Processing
Filter]`, on = the filter; up to v0.7.9 the section was `[No post-processing filter]`, on = no filter).

**v0.8.1: the maps differ.** The filter is not one recipe: in the banquet hall the haze comes from two depth palettes and the
last writes from palettes; in AREA 01 (MAP-01-05 and the other flooded streets) from three depth palettes, and the last writes
are a flat colour and a small constant. v0.8.0 knew only the first recipe, so AREA 01 came out grey or with untinted cut-off
parts. Since v0.8.1 the engine draws the first 64 x 32 page of the walk the game's way while it writes the steps down, then
repeats exactly those steps for the rest of the frame in one pass; a walk with a step it does not know is drawn the game's way
to the end. Tested byte for byte against the game's own draws in both recipes (the frame is identical; only the game's scratch
buffers differ). To compare yourself: F1 -> Settings -> Picture -> "drawn: one GPU pass / the game's own draws" (keys.ini
`post_processing = fast / original`; the second is slow, as before v0.7.8).

**v0.10.17: a third recipe, without the depth.** In the relief center's offices (scene 21) the walk has no depth stage at all:
its first draw copies the page of the 3D picture (not of the depth) as 16-bit, the brightness alone picks the two palettes of
the last writes, and they blend by a fixed amount (mix towards the palette by 0x2C, then add 0x0A of another). The walk was
looked for only by its depth copy, so here it was never recognised and every one of its draws was made: 2,155 GPU commands a
frame instead of 347, the game at about two thirds of its speed at 3x (an F9 recording showed it; filter off, full speed). Now
the walk is recognised by either copy and done in one pass; the software renderer's frames are identical to the game's own
draws (two frames, every pixel).

The details:

The option the PCSX2 wiki calls *problematic post-processing* (recomp.ini *No post-processing filter*; the F1 menu's *game's blur
filter*) skips two calls each frame (0x11E104 `jal 0x19A970`, 0x11E10C `jal 0x22A3B0`). What they draw, from the GS draw trace
of one gameplay frame (PS2_TRACE_DRAWS) with the filter on and off:

- The finished frame (640 x 448 at 0x1180) is walked one 64 x 32 page at a time, 140 pages. For each page: 64 sprites of 8 x 8
  copy it into a scratch page as 16-bit (a channel shuffle), two 8-bit palette (CLUT) passes per channel read it back into a
  third page with additive blending, the fixed weights 0x26, 0x4B, 0x0E (38, 75 and 14 of 128: the 0.299 / 0.587 / 0.114
  brightness weights) making the pixel's brightness; then the page is written back over the frame through four more palette
  lookups with channel write masks (alpha only, then colour only): the colour is mixed toward a tinted curve of its
  brightness by an amount the palettes give.
- Measured on the picture (same frame, filter on against off): a pure colour grade, no blur: each channel mixes 20 to 40 % of
  the brightness back in (less saturated), the blacks rise by about 9 to 12 levels, blue more than red (the misty, cold look).
  Fitting a blurred picture adds nothing (its weight comes out 0).
- The blur everybody saw came from the way the filter reads the frame: on the console (and in the engine before v0.7.5, the
  one-texel tent of patch 0020's RT_TENT) the copy-back was filtered between pixels. With the copy read crisply only the
  intended colour grade is left. The game was not broken from the start: its colour grade is made in a way that also softened
  the picture.
- What it does exactly (worked out from the draws, then checked against the game's own result to the last bit on every pixel
  of a gameplay frame, software renderer): after its bloom (a bright pass at 0x1E, three blur passes in a 256 x 128 buffer,
  added back at 10/128), per pixel: L = brightness from B, G, R with the weights 14, 75, 38 of 128 (each through palette
  34B0); d = a depth index from bytes 2 and 1 of the depth (palettes 3510 x16 and 34F0 /16); the colour mixed toward a tinted
  curve of L by a palette amount of d (35B0, a constant 0x22 here: the desaturation), then a tint of L added by another amount
  of d (35D0 into 3550, more for far pixels: the cold haze); the alpha is that amount. The palettes are built each frame
  from the scene's presets, so every scene has its own grade.
- Why it cost so much: about 2,800 small draws a frame (the frame walked one 64 x 32 page at a time, each draw reading what
  the one before wrote); the engine ran 2,065 GPU batches a frame with it against 102 without.
- **v0.7.8: one pass** (engine patch 0023, `PS2_GAME_FILTER_PASS=1`, set by the launcher): the walk is recognised in the
  GS stream, its draws are left out (their palettes and weights noted as they pass), and the formula runs once over the frame:
  one GPU pass over every sample, at any internal resolution. The same picture to the last bit (software renderer; GPU at 1x
  and 2x). GPU batches a frame 2,065 -> 105; 300 frames at 1x: 78 s -> 37.6 s (35.6 s with the filter off). With it this
  cheap, the filter stays on as the game meant it (v0.8.0: on by default).

## Rain on the lens and FusionRainDroplets

**v0.10.18: not under a roof.** A map's weather word stays "rain" in its rooms (the relief center's offices and lobby, scenes 21
and 22), so drops landed indoors. The drops now follow the game's own soaking: every half second the worn clothes' wetness is
compared; all of them getting wetter (or already soaked) is "under the rain"; any drying, or only some wetter (wading through a
flooded room wets the legs), or nothing changing for 3 s, is "under a roof". Until the game has said, no drops: they start a
moment after the hero walks out into the rain. The log says each change (`[lens] under the rain` / `under a roof`).

ThirteenAG's [FusionRainDroplets](https://github.com/ThirteenAG/FusionRainDroplets) is GPL-3.0 and hooks Direct3D/OpenGL/Vulkan
games and PCSX2 with per-game data; our engine draws with WebGPU and is MIT, so its code is not copied in. The effect here is
written from scratch in `blit.wgsl` (drops_over) and `host/lens_rain.cpp` (the drops' life). Next: drops only outdoors and
when it rains (the game's weather/indoor flag is not found yet), more drops when the camera looks up, splashes from water.

## Modern techniques

| Technique | Verdict |
|---|---|
| SMAA 1x | **In (v0.6.6).** Three compute passes on the console picture (edges, blending weights with SMAA's two lookup tables, neighbourhood blending), the reference's bilinear reads done by hand on buffers; runs before the enlargement, so it works with every upscale filter. |
| FSR 1 (EASU) | **In (v0.6.6)** as an Upscale filter (F1 -> Graphics and sound, or F2). MIT, written out in the presentation shader. RCAS, FSR's sharpening pass, is left out: it needs the enlarged picture in a texture first, and the picture goes straight to the window; EASU alone already keeps edges crisp. |
| DLAA / DLSS | **Not possible here.** NVIDIA's SDK is closed, runs only through Direct3D 11/12 or Vulkan on RTX cards, and needs motion vectors for every pixel; the PS2's drawing gives none, and our renderer is WebGPU. A temporal AA without motion vectors smears moving things. |
| TAA | Same problem (no motion vectors); not planned. |
| Ambient occlusion (SSAO / GTAO) | **Research.** It needs the scene's depth: the engine keeps the GS depth buffer at 1x, but the game also draws 2D (text, HUD) and its own post filter over the 3D, and the depth format changes between scenes, so AO would darken the HUD unless the 3D part is known. Step 1: read Raw Danger's depth buffer after the 3D and before the HUD (a GS register change marks it). |
| Higher-resolution textures | With upstream's `PS2_TEX_OVERRIDES` (in the engine update list): PNG replacements, after the engine update. |
| Rim light | **In (v0.10.29)**, characters only: their edges lit by the room from behind and the side, per vertex in the same pass as the softer character light, with the view's direction read from the game's own matrices (docs/MODELS.md, "Rim light"). Settings > Options *Rim light*: off / soft (default) / strong. |
| Japanese textures | **In (v0.6.7), Enhanced Edition.** Both versions of the 151 textures the US release redrew are on its disc; F1 -> Game options -> *Japanese faces and hair* (79: the characters as the Japanese release draws them) and *Japanese world textures* (before v0.10.69: "Japanese signs and packets") (72: the writing in the world). |

## Ambient occlusion (v0.8.2)

F1 -> Settings -> Picture -> Ambient occlusion: off / light (the default) / strong (keys.ini `ambient_occlusion`). Soft shading
where surfaces meet: feet on the floor, under tables, corners, folds. It is worked out from the game's own depth buffer, on the
3D picture just before the game's colour filter, so the filter tints the shading like the rest of the scene and the HUD is never
touched. The game's depth is about 1 / distance, which is linear across the screen on a flat surface: for pairs of points on
opposite sides of a pixel, a floor or a wall gives exactly the pixel's own depth on average, while a crease gives a nearer one.
Only that difference darkens, so flat surfaces stay clean, and points much nearer (a person far in front of a wall) do not count,
which keeps the dark halos of a plain screen-space AO away. The GPU renderer only, and it needs the PS2 picture filter
on (it runs where the filter starts: with the filter off there is no point where the 3D picture is done and the HUD not yet drawn).

v0.10.1 (engine patch 0045): the tutorial had no AO at all. Its filter is not the depth-based one (a glow made from the picture:
the 3D picture is copied into a 24-bit buffer 320 wide, then worked on a page at a time), so the place the AO waited for never
came. Now, when no depth filter has been seen for 60 frames, the AO runs when the finished 3D picture (the full-width buffer
drawn with the depth test) is first read by a textured sprite into another buffer: the 3D is done, the HUD not drawn yet. Once
a frame; a narrower 3D picture (a picture in the picture) is left alone. Checked in the tutorial's opening (the Relief Center):
Settings > Debug > Picture shown: AO alone shows it; the maps with the depth filter are unchanged (it never fires there).

v0.10.3 (reported: "too strong and spilled, clashes with the PS2 post-processing, slows the game"; engine patch 0047): the AO ran
where the filter *starts*, so the filter's colour curve (each map's haze and contrast, steep in the dark) was applied on top of
it and made it two or three times as dark: black halos round people a little in front of a wall. It now runs where the filter
ends, still before the HUD. Only what is within about 0.4 m in front darkens (was 1 m), and it is gentler (0.55, was 0.75). The
pass worked out the AO for every sample of the internal resolution, though it measures at the game's own resolution: it does it
once per game pixel now and lays it on all the samples (9 times less work at 3x, 16 at 4x).

v0.8.7: stronger, as it hardly showed (in the banquet hall, 0.3 % of the picture changed): it looks 80 pixels out at the nearest
depth (was 38, up to 40 pixels), counts creases from 0.4 % (was 0.6 %), with a gain of 3 (was 1.4); light darkens up to 66 %,
strong up to 96 %. Now feet stand on the floor and the tables' edges sit on it.

v0.8.9: measured in the world. The game's depth grows as the distance shrinks, about 131072 / metres (the banquet hall's floor
at the camera reads 68000, the far city 500), so v0.8.7's thresholds, taken relative to the
depth, broke both ways: far away one step of the depth is half a metre, and the far buildings got dark outlines and blotches;
near the camera the 40-pixel radius smeared dark patches under people and over table cloths. Now each point looks about half a
metre round it (depth / 900 pixels, at most 16), counts creases of 2 to 20 cm and only things less than a metre in front of it,
fades out between 20 and 45 m, and darkens at most 72 % (strong) or 50 % (light) of the way. Tuned on depth dumps of four
scenes (the banquet hall, a view over the city, two streets) with a copy of the shader in numpy before it went in.

## The wet look (v0.9.5)

Raw Danger keeps how wet each worn thing is (0-100, what the HUD's drops show) but the hero looks the same soaked or dry. The PC
version darkens the hero as the clothes get wet.

- **Which pixels**: no texture belongs to "the hero" in a way the GPU can see (the textures are uploaded sorted by material,
  mixed with everyone else's), so the hero is found on the screen instead. Each frame the engine takes the hero's bones (the
  bones' world places, see docs/CAMERA.md) and projects twelve limbs (torso, neck, head, arms with the hands, legs with the feet,
  the skirt or the coat tails) with the game's own world-to-screen matrix (0x5FD690) into capsules: two ends, a radius, and the
  nearest and farthest depth.
- **The look**: the AO pass darkens the pixels inside a capsule whose depth is between the capsule's nearest and farthest, with
  a soft edge, eased in and out as the wetness changes (about two seconds). v0.10.4: since v0.10.3 the pass runs after the game's
  colour filter, whose dark-end curve used to deepen the darkening two or three times over, so soaked looked almost like dry
  (measured: 0.1 of 255 on average over the frame). Now: colours 40 % richer, a steeper curve (the darks darken most, a
  highlight stays) and 40 % darker: wet hair goes dark, the sweater deep red.
- **What it misses**: a shoe or a raised hand can fall just outside the capsules.
- **The sheen** (v0.10.29): the soaked clothes glisten: a highlight of each of the room's lights on the player's own batches, as
  strong as the clothes are wet (docs/MODELS.md, "Wet shine"). Settings > Picture > Wet shine (keys.ini `wet_sheen`, on).
- Settings > Picture > Wet look (keys.ini `wet_look`, on); Settings > Debug: a forced wetness and the capsules drawn in blue.

## Debug views (v0.9.6)

Settings > Debug > Picture shown draws, in place of the 3D picture (before the HUD and the game's colour filter): the ambient
occlusion alone, to tune or report it; the depth as grey by distance (log scale, 1 m white to 60 m dark, the sky black), to see
what the AO and the wet look see; or the wet look's capsules in blue. Stats on screen puts FPS, CPU / GPU, memory and the scene
at the left of the picture.


## Performance (v0.10.29): where the time goes

Measured in the relief center (the user's save, 300 steps at 2x, Vulkan, PS2_PROFILE on the emulation thread, Linux):

- **With a window** (as played): 70 % of the emulation thread is the game's own code (`gen::unit_*`), the rest spread thin: the
  render ring's post and publish about 5 %, VIF and DMA about 3 %, the IOP 2 %, the live-translation tick 1.5 %, the replay digest
  1.2 %. The compute painter's tile lists are not on this thread: the window thread hands them to the "ps2 tiles" helper.
- **Without a window** (the test runs): the tile lists are built on the emulation thread (Builder::add and finish, 7.8 %), as no
  render ring exists; that is the test setup's cost, not the game's.
- **The game's code**: its hot parts are small vector-maths helpers run on VU0 macro instructions, each 1 to 2 %: an unnamed
  helper at 0x311AB0 (with 0x311A20 and 0x310A20, the vector length), `matrix_multiply` 0x3109A0, `matrix_inverse` 0x2D87F0
  (with 0x2D85D0), and code at 0x325934, 0x324000 and 0x323A40 (beside `model_bind_setup`). The instructions are already done four
  lanes at once with the PS2's exact float rules (vu.hpp), so what is left is the game's own amount of work.
- **Tried and kept out**: the divide on a float in place of a double (bit-exact on 80 million pairs, but 7.8 ns against 3.4 ns).

So the emulation thread has no large engine cost left to take away; the next steps would be native versions of the hot helpers
(bit-exact to the PS2's rounding, checked against the recompiled ones) or the tile helper on Windows. That one is in Settings >
Debug (`tile_thread`, from the next start) to be measured on a Windows PC before it is turned on by default there.

## Performance (v0.10.35): the December 24 evening reports

What the reports showed (an i7-12700, 64 GB, an RTX 3060 on Direct3D 12, 2x):

- **The F9 recordings slowed the game themselves.** Every recording ran at 25 to 40 fps where the same places run at 60, and the log
  said why: `waited a picture: window 17 to 30 ms`. Each recorded picture was read back from the graphics card at once
  (`gs::display`), which has the game wait until the card has finished all its work: no overlap between the processor and the card
  any more. The `[threads]` lines (what each thread did) were only written while recording, so every speed report described a
  recording, not the game. Now the pictures are read back without waiting (a copy started one picture and read two or three later,
  `gs::display_without_waiting`; `PS2_RECORD_WAIT=1` for the old way), and a picture is named by the refresh it was started at.
- **A slow second without a recording is now written down**: `[slow] frame N: fps at Nx, graphics card busy %, the drawing thread
  waited for it %, CPU %; each thread's share; what the game waited for` (at most one line in 5 s). A card near 100 % busy is the
  resolution or the effects; a thread near 100 % is the processor; the window's wait without either is the presentation.
- **The tile helper on Windows**: the compute painter's tile lists were built on the window's own thread on Windows (the helper
  thread was off there, unmeasured: it costs a few hundred MB). It is now on by default on PCs with 8 or more logical processors and
  16 GB or more (`[tiles] helper thread on by default here`), off elsewhere; keys.ini `tile_thread = off` or Settings > Debug turns
  it off.
- **Outside the recordings** the logs of the same day show 58 to 61 fps averages with 1 % lows of 44 to 48 fps (17:53, 13:33), and
  18 to 30 fps lows in sessions with many recordings. The longest frames are the start (frame 460, loading) and the first seconds
  of a newly translated window (live translation, 80 to 200 ms).
- **What to try on a slow PC**, in order: the 1x or 2x resolution (Settings > Display), the ambient occlusion off or light, Vulkan
  instead of Direct3D 12 (Settings > Display > Graphics API; wgpu's Vulkan path issues the many small compute runs of the
  painter with less overhead on some drivers), and a look at the `[slow]` lines.

## Performance (v0.10.37): the December 25 log

The log of December 25 (v0.10.36, an i7-12700 with 20 threads, 64 GB, an RTX 3060 on Direct3D 12) ran at 55 fps on average with a
1 % low of 37 fps. Every `[slow]` line of it was at 3x (after the switch from 2x at frame 16,000) and says the same: the graphics
card busy 87 to 93 %, the drawing thread waiting for it 30 to 45 % of the time, no processor thread over 70 %. At 3x in the
flooded hall the card is the limit, not the processor, the disc or the new effects.

Where the card's time goes, measured here with `PS2_GPU_BENCH=40,3` at 3x in the flooded hall (frame 17,960 of the test states;
the CPU Vulkan driver, so the times are far bigger than on a real card, but the shares hold):

| Work | Share | What it is |
|---|---|---|
| The painter's drawing runs | 93 % | The engine's compute rasteriser, per sample (9 a pixel at 3x) |
| Two runs of 778 to 788 triangles | 40 % | The flood's water: 8-bit textures, blended, alpha-tested, about 19 screens of overdraw, drawn twice (the second with the destination alpha test) |
| The sprite-only runs | 35 % | The game's own screen passes: the last picture laid back over the new one, its glow buffers (16-bit) and the depth passes |
| Uploads and palettes | 1 % | |
| Ambient occlusion, the colour filter, the new effects | a few % | One pass each a frame, per game pixel |

The PS2 filter switched off changes nothing there (the glow passes are not the filter's). So the frame rate at 3x in the flooded
scenes is set by the engine's painter, which draws exactly what the PS2 draws, overdraw included; the card path that other
emulators use (`PS2_GPU_HW=1`) is upstream's experiment and slower than the painter for now. What this version does:

- **The new effects cost less**: the picture's effects copy only what they read (the colours for bloom, depth of field and
  motion blur; the depth for depth of field and contact shadows), and the colour grade alone runs in one dispatch.
- **The AO no longer runs four or five times a frame with the PS2 filter off** (v0.10.36; it ran on every copy of the picture).
- **For a steady 60 in the flooded scenes on a card like the RTX 3060: 2x** (Settings > Display), or 3x elsewhere. The slow
  renderer's hint says so when the card holds the game back for five seconds.

The next step for the card is in the painter itself: the glow buffers drawn at the PS2's resolution (they are blurred anyway; at 3x
each of their pixels is painted nine times) and a fast path for full-screen sprites that only copy and blend. Both change the
engine's drawing core and need checks against the console's pictures; they are on the roadmap.

## More advanced graphics: what is possible (v0.10.35)

The renderer draws what the PS2's graphics chip is given: triangles and sprites already on the screen, with their depth, colour and
texture. It has no scene: no world positions of the walls, no normals, no materials and no light sources beyond what the game's own
code works out (the characters' lights are known, docs/MODELS.md "Lighting"; the camera's matrix and the characters' bones are read
from the game's memory). So effects that work on the finished picture and its depth are possible; effects that need the world are
not.

| Effect | Possible? | What it would take |
|---|---|---|
| Better ambient occlusion (ground-truth AO, normals from the depth) | Done, v0.10.36 (*high*) | 24 samples on three rings, turned per pixel; a horizon search with rebuilt normals is still a step further |
| Bloom (bright lights glowing) | Done, v0.10.36 | One gather of 16 points round each pixel (up to 10 game pixels) before the HUD; the game's own glow still runs after it |
| Depth of field in cutscenes | Done, v0.10.36 | Focus on the nearest of five points round the middle of the picture; only while the cinema bars are drawn (or *always*). The speaker's head bone as the focus is a next step |
| Contact shadows under the characters | Done, limited, v0.10.36 | A short ray up the screen (the light from above), 3 to 40 cm creases within 14 m; not the characters' real light direction |
| The hero's shadow in his own shape | ✅ v0.10.48: every character's, from its own mesh ("The characters' own shadows", below) | His limbs projected along one slanted light onto the plane under his feet, darkened where the depth is the floor's; the game's round sprite stays; one light for every place, not the place's own |
| Motion blur | Done, the camera's, v0.10.36 | From the camera's turn and tilt (its view direction, each frame); the limbs' own motion (frame generation's) is not used |
| Colour grading (looks, LUTs) | Done, v0.10.36 | Five looks worked out per pixel before the HUD (the HUD keeps its colours) |
| Reflections on wet floors (screen space) | Hard | Floors' normals guessed from the depth, the wet floors marked by hand; would show the screen's edge and the HUD's absence |
| Light shafts, volumetric fog | Hard | No light sources in the picture; would need the game's map lights read from memory first |
| Ray tracing, relighting, real shadows for the world | No | The world's geometry never reaches the renderer as a world: only screen-space triangles of each frame |
| Higher-detail textures | Yes, done | Texture packs (docs/TEXTURE_PACKS.md) |

The first six are in v0.10.36, each a switch in Settings > Picture (below).

## The picture's effects (v0.10.36)

One more GPU pass on the finished 3D picture, after the ambient occlusion and the wet look and **before the HUD** (gs.wgsl
`game_post`, gpu.cpp `game_post`, gs.cpp `run_post`). It runs in two dispatches: the first copies each game pixel's colour (its
first sample) and depth into the scratch area, the second reads its neighbours from there and blends the result into every
sample of the pixel (so the supersampling's detail stays where an effect leaves it alone). Only with the GPU renderer.

| Setting (Settings > Picture, keys.ini) | Values | What it does |
|---|---|---|
| Ambient occlusion (`ambient_occlusion`) | off, light, strong, **high** | *high*: the strong amount with 24 samples on three rings turned a different way at each pixel (interleaved gradient noise), so the rings' steps do not band |
| Contact shadows (`contact_shadows`) | off, light, strong | 8 steps up the screen, as far as half a metre at the pixel's distance (3 to 16 game pixels); a point 3 to 40 cm nearer than the pixel is something standing over it; fades with the distance to it and past 8 to 14 m |
| Characters' shadows (`hero_shadow`) | the game's, **soft**, dark | v0.10.48: each character's shadow from its own body ("The characters' own shadows"); the game's: its blob. Earlier, v0.10.42: the effects-pass shadow below is deleted (a recording: replace the game's own shadow instead); until that is finished the game's own shadow shows whatever this says (docs/DEBUG.md v0.10.42 has what was found). Before, v0.10.40: in place of the game's round shadow under him (that one is left out while this is on; the guests keep theirs), the light from nearly straight above as the game's, a crisper edge. The hero's eleven limbs (the wet look's capsules) projected along the light onto the plane under his feet; pixels within a limb's width darkened (to about half the light with soft, a quarter with dark, at the middle of a limb near the floor), only where the depth is the floor's; higher limbs wider and lighter (docs/DEBUG.md, v0.10.39) |
| Bloom (`bloom`) | off, soft, strong | the parts brighter than a threshold (180 soft, 160 strong) of 16 points on a spiral up to 10 game pixels round, added on |
| Depth of field (`depth_of_field`) | **off** (default since v0.10.37; it was *in scenes*), in scenes, always | sharp at the depth of the nearest of five points round the middle; blur grows with how far before or behind (up to 8 game pixels in scenes, 6 always); a sharp thing in front does not bleed into the blur behind it. *In scenes*: while the cinema bars were drawn in the last half second (the bars are detected even when hidden) |
| Motion blur (`motion_blur`) | off, light, strong | 8 points along how far the picture moved: the camera's turn and tilt (its view direction, 0x5FD7D0 + 0x1B0, each video frame, smoothed) times the pixels a radian makes at the field of view, over 1/30 s; a jump of more than 0.35 radians is a cut, not a turn; light 60 % and at most 16 pixels, strong at most 32 |
| Colour grade (`colour_grade`) | off, film, cold, warm, bleach, noir | film: a soft S curve, cool shadows and warm lights; cold: less colour, a blue cast; warm: late sun; bleach bypass: hard contrast, little colour; noir: black and white |

Checked on the CPU Vulkan driver here: each effect alone in the hotel's flooded hall (frame 17940 of the test states), the bridge
(6900) and the station (12400, pause box open: the box and the HUD untouched), the forced motion blur (`PS2_POST_MOTION=20,0`)
and the HUD's colours under the noir grade.

**Fixed with it: the AO ran four or five times a frame with the PS2 filter off.** Without the game's depth filter (the PS2
post-processing filter off in Settings > Picture, or the tutorial) the AO went where the finished picture was first read; in the
flooded hall the picture is read twice in the middle of the 3D (copies for the water's distortion, laid back afterwards) and
once after the HUD, and the AO ran at each read: darker each time, on the water's copies and on the HUD. The noir grade showed it
(the HUD grey, the picture far too dark). Now it runs once, before the first flat sprite drawn into the picture after its 3D (no
depth test or "always", and not a copy of the picture laid back: the HUD's first piece, alpha-tested, after 3,785 depth draws
there). The faded HUD of the dynamic HUD is still drawn (with less alpha), so the point comes in every frame. This may be the AO
"odd in some maps" and the black spots on the ground in the rain of the reports (ROADMAP 22a, 22b).

## Distance fog (v0.10.29)

The GS fogs a pixel by the amount its vertices carry (F, 0: all the fog colour, 255: none) towards one colour (FOGCOL, written once a
scene). Raw Danger fogs most of what is far, indoors too: the banquet hall's far end goes a pale warm grey. The setting turns the
game's F into the one drawn through a table, for every vertex (`vertex()` and the PACKED run of gs.cpp): **game** as made, **light**
half the fog (`255 - (255 - F) / 2`), **off** none (255). Measured in the banquet hall at 1x: game is the picture as before, byte for
byte; off differs by at most 4 levels from the picture with fog switched off in PRIM (the GS gives 255/256 of the colour at F = 255);
light lies between. With the fog off, what the game drops past its drawing distance can show as pop-in outdoors. `PS2_FOG=0|1|2`
without a window.

## The wet pillar and the AO (v0.10.32, fixed)

With Ambient occlusion *strong*, the pillar by the hotel's reception after the quake (the user's F9 recording of December 23,
frame 13303) showed stepped dark triangles; with AO off they were gone.

**What it was.** The GS memory taken where the AO runs (`PS2_GS_DUMP_AO`, the same depth in the GPU and the software renderer)
has big sawtooth "teeth" on the pillar, 10 to 18 cm in front of it. The pixel trace (`PS2_GS=cpu PS2_TRACE_DRAWS=13329
PS2_TRACE_PIXEL=505,80`) names their draw: #5171-5183, triangles textured from a 512 x 256 picture at 0x34C0 that the game drew
this frame (a copy of the screen), blended with FIX 0x80 (so the colour is the copy's) and writing depth. That is the running
water: the scene redrawn through a distorting mesh in front of the pillar. Its depth is the mesh's, and the AO took each
triangle's edge for a crease. (The water's own textured layers, #4513-4540 and #4681-4699, write no depth there; its bones are
clocked by the animation rate 0x48DC74, right at 60 steps.)

**The fix.** While the AO is on, every draw carries a state number (a hash of its texture and alpha test, flag bits 18-31) and
the raster keeps, past the console's 4 MB in the GPU's memory, the state of the draw that last wrote each depth pixel. A draw that
samples a picture drawn this frame (gpu.cpp: the texture's pages are render targets) and writes depth marks its state as a screen
effect. The AO neither darkens a pixel whose depth came from a screen effect nor takes it as an occluder. Settings > Debug's AO
view shows those pixels in red. The banquet hall's AO is unchanged (no screen effect there).

**Tried first, taken back:** marks for see-through or "depth only" writes (the mesh is drawn opaque, FIX 0x80), ignoring layers
nearer than 3-16 cm (the mesh is further out), marks from each texture's least alpha (walls and floors share palettes with
transparent entries), and marking every state whose alpha test throws texels away (whole table cloths and people lost their AO).

## How the game culls (v0.10.41, reverse engineered)

What decides what is drawn, in Raw Danger (US, SLUS_215.01), from the camera to the triangle. Addresses are the program's.

**The camera's matrices.** Each frame the camera step (0x17DD80 and, for the other camera kinds, 0x17E160) builds four sets of
matrices through 0x2D7D20, Sony's VU0 library routine that makes the view-to-screen, view-to-clip and clip-to-screen matrices
together (sceVu0ViewScreenClipMatrix's form). Its arguments: the screen distance (camera block +0x350: 768 times the zoom factor
at +0x45C, which is where Settings > Display > Field of view writes, so every set below follows the field of view), the screen's
centre and depth range (gp constants), and a small table:

| Table | Half width | Half height | Near | Far | Used for |
|---|---|---|---|---|---|
| 0x3A83E0 | 448 (320 without the 16:9 patch) | 240 | 0.01 | 30000 | the scene's set (camera +0x90 / +0xD0 / +0x280, and +0x350 on) |
| 0x3A8400 | 448 (320) | 240 | 0.01 | 20000 | two more sets (+0x110 / +0x150 / +0x190) |
| 0x3A83F0 | 2047 | 2047 | 0.01 | 50000 | the guard set (+0x250 / +0x290 / +0x2D0): the GS's whole drawing range |

The half width and height make the **clip box**: shrinking them to 100 cut the picture to a sharp rectangle round the middle (a
test), so the vector programs really clip at it, they do not drop whole triangles there. The widescreen patch's two words are this
box's width (320 to 448: the wider picture is drawn, not only stretched). Near is 1 cm and the units are metres: pushing it to 7
cut the floor in front of the camera along a clean line (the map's programs clip at the near plane) and left the hero out
entirely (a character is left out as a whole when its box is behind the near plane).

**The map.** Its pieces hang on a quadtree (0x2FD7D0 starts it each frame; 0x2FD6E0 is one node: +0 / +8 / +0x10 / +0x18 its
box on the ground, +0x20 to +0x2C its four children, the halfword +0x3C shown or not). Each node's box (the ground box, from
-1000 m - h to +1000 m + h in height: never too low) is tested with 0x2D8680 against the clip matrix copied at 0x6EA6F0: 8
corners through the matrix, two CLIPs each on VU0, and the flags kept two ways: -1 when all corners are outside one and the same
side, 1 when some are outside, 0 when all are inside. A node that is not outside has its children tested in turn; one outside
hides its whole branch (0x2FDA60 clears their flags).

**The objects.** The scene's objects are tested with 0x2D8720 (the same 8 corners, 1 when all are outside one side: left out),
called at 0x237F30 and 0x2384F4 (with a matrix copied on the stack) and 0x3112D4 (the matrix at *(gp - 0x3D90), the box in the
object's own data from +0x10).

**The triangles.** Every one of the build's 153 VU1 memory images has the CLIP instruction: the vector programs clip what they
draw against the clip matrix's box (the scene's 448 x 240, or the guard set's 2047).

**What the engine does with it (v0.10.41).** The pnach section [Culling] makes the four test calls host calls 207 (objects) and
208 (map nodes), and the game's five inline tests of its models (0x3111D8 / 0x311A94 for the characters' and the scene's models,
0x313364, 0x318C04, 0x3272FC: CLIP's six flags ANDed over 8 corners from a mask of 0x3F, the model left out when one stays) live
switches on the word at 0x7F14, which the engine writes each camera step. Settings > Debug > Culling (`PS2_CULL=0|1|2`):

| Mode | What |
|---|---|
| the game's | as on the PS2 |
| generous | the four called tests run with each box 30 % larger about its middle |
| **edges kept** (default) | generous, and the inline tests' mask is 0x30: a model is left out only when it is wholly behind the camera or past the far plane, never at the screen's sides. The boxes were made for the still model and the PS2's field of view; what animation, the cloth, the soft regions, the head turns or the 90-degree field of view push past them was cut at the screen's edges. Cost measured here: 2 to 4 % more draws, all of them off the screen; the same picture where nothing was cut |

Taking the near plane away as well (a test) drew garbage over the whole screen: the vector programs cannot draw a model that is
wholly behind the camera, so that test stays. The Debug row also counts the called tests and the boxes they left out. The
Japanese program (SLPS_256.06) has the same routines at other addresses and no [Culling] section yet. A game built before v0.10.41
lacks these words: the launcher offers to rebuild it.

**The sides kept for the characters only (v0.10.50).** "Edges kept" took the screen's sides away from all five inline tests; in a
crowded place (the City Hall party) the drawing that added overflowed the game's fixed buffers onto the characters' bones (black
screen, exploding vertices: docs/DEBUG.md v0.10.50). Each test has its own switch word now and only the characters' test (0x311224)
loses its sides; the scene's models keep the game's, tested with the camera's own matrix. The generous 30 % test no longer writes
the corners into the game's memory: the spread box is tested in the engine with the game's own rules.

**Checked to the end (v0.10.46).** Everything in the program that can leave a model or a piece of the map out was looked for and
measured:

| What | Where | Found |
|---|---|---|
| Every VU0 CLIP in the program | 14 sites | 2 in each Sony box test, the 5 inline model tests above, and 5 more (0x2F1460, 0x2F6148, 0x2F64C4, 0x300160, 0x3003EC) that are not culling: they test a point against a triangle on the ground (cross products in x and z, then CLIP against 0 with a mask of 0x15, the positive signs), the collision's floor search. They are left alone. |
| The matrix the called tests get | logged each frame (`PS2_CULL_MATRIX=1`) | The map's (copied at 0x6EA6F0 by 0x2FD890, called at 0x11DEF0 right after the camera's frame 0x17DC80, so after the free camera, the first-person eye and the orbit lift) and the objects' are the scene's world-to-clip: horizontal scale 0.952 (tan 1.05) and vertical 1.778 (tan 0.5625), the 448 x 240 box over the screen distance of Settings > Display > Field of view (426.7 at 90 degrees). The screen's edge is at 426.7 of those 448: the test is slightly wider than the picture, never narrower. |
| The inline tests' matrix | the block at *(gp - 0x3D4C) + 0x1D0 times the model's | The same world-to-clip while the scene is drawn. The compass draws itself later with its own (screen distance 768, a 4:3 box, the centre moved to the bottom right), which is what the block holds at the end of a frame. |
| The kind-4 models' test | 0x3112D4, the matrix at block + 0x540, made by 0x317860 | A camera looking straight down from about 1000 units, with a narrow view (0.98 over the render block's +0x230 and +0x234), near at +0x240: the top-down shadow camera. Models drawn into the shadow are tested against it, not against the screen. Keeping every one of them changed nothing on the screen. |
| The vector programs' own clipping | VU1 | Real clipping against the clip box (a box of half sizes 240 and 160 cut the picture along clean lines, nothing missing along them), the same with the vector programs compiled or interpreted (`PS2_VU_INTERPRET=1`): pixel for pixel over a turning camera. |
| What the tests leave out that would show | Settings > Debug > Culling "nothing in front" (`PS2_CULL=3`) | Pictures of edges kept and nothing in front compared pixel for pixel: four user states standing still (five pixels of a falling rain streak differ in one), the office corridor turning a full circle (13 429 boxes kept that edges kept leaves out), and the first-person view in the toilets turning a full circle: no pixel differs. Outdoors the runs part ways (left-out objects are also left out of the game's own work, so the game itself goes differently), but the pictures show the same things. |

So on this build culling leaves out nothing that would be on the screen. The choice "nothing in front" stays in Settings > Debug >
Culling as the test for a missing piece: if it comes back with it, culling took it; if not, something else did (the game fades a
model that comes too close to the camera, the 2D people far away are flat cards).

## How the game draws its shadows (v0.10.46, reverse engineered)

The dark shape under the hero and the people near him is not a sprite: it is a picture of the characters drawn each frame from a
light above them and projected onto the floor. Found with `PS2_RT_LOG=1` (every picture drawn into, each 120th frame) and
`PS2_DUMP_VRAM` (the picture itself).

| Step | Where | What |
|---|---|---|
| The light | 0x1DEA50, the light record at *(gp - 0x468C) | Kind +0x2C: 3 in play, the place of object +0x30 (the hero) with y less 1000 (gp - 0x74B0): a light 1000 units straight over the hero. The record's +0x10 (-500, -1000, -1000 in the office) is a second light for other kinds. |
| The eye | 0x1DF540 to 0x32B3E0 | Copied into the shadow block (*(gp - 0x3AAC) + 0x10) and the shadow's render block (scratchpad 0x70000EE0 + 0x1B0). |
| The casters | 0x32AF10, the loop from 0x32AFE8 | Every character on the shadow list (shadow block +0x48 count, +0x58 pointers; flag 1 of the model's +0x14C) has its bones built (0x323E40) and its bounds, seen from the light, added (0x317200: +0x270 to +0x288, in tangents of the view, and the depth at +0x240 / +0x244). |
| The view | 0x317CE0, 0x317990, 0x317860, 0x3174E0 | Aimed along the mean direction from the eye to the casters (straight down), fitted to their bounds (kind +0x214 = 1: +0x230 / +0x234 half the bounds, +0x3D4 / +0x3D8 their middle), a 0.98 margin; the projection at the render block +0x310, with the view +0x390. The same, times the scene's view, goes to the scene's block + 0x540 for the floor (and the kind-4 culling test). |
| The picture | 0x32ABD0 | 256 x 128, 32-bit, at 0x34C0 (frame page 0x1A6): the casters drawn flat, untextured (in the office corridor 275 strips for the hero and the partner). Its size is the shadow block's +0x40 / +0x44 (256, 128). Then one sprite copies it to 0x38C0 (page 0x1C6, 256 x 128). |
| The floor | the main picture, prim 5 (fans) | The floor pieces under the casters drawn again textured from 0x34C0 (declared 512 x 256) and from 0x38C0 (256 x 128); leaving out either leaves out the shadow. |

What that means for its look: the picture is the bodies seen from straight above, fitted round every caster together, so with the
partner near, the hero is about 33 texels across (the corridor: 3.9 m by 2.3 m in 256 x 128). The shape is his shoulders and head
seen from above, a blob round his feet, with hard edges one texel of that picture wide. Tests that did not work yet: the shadow
block's size set to 512 x 256 (the game draws its picture at 512 x 256 and copies it to page 0x026, but the floor still reads
0x38C0 at 256 x 128: the shadow moves off its place); the light's eye moved sideways at the first caster's bone
(`PS2_SHADOW_TILT=dx,dz`: the shadow fades out, the floor pieces drawn again are only those under the casters). Why the game cannot simply draw it larger (v0.10.47, later): the shadow block keeps graphics-memory places for its pictures
(+0xA44, +0xA48, +0xA4C, sized by 0x32B5B0 from +0x40 x +0x44 x 4 bytes) among the textures the game streams in every frame
(0x3725, 0x3910, ... sit right after the 256 x 128 copy at 0x38C0). At 512 x 256 the copy moved to page 0x026 and the floor read it
there (the floor follows the size), but the larger pictures run over those textures. The game's own directional shadow (0x317000:
+0x200 a direction, +0x21C on, +0x24C its weight against the mean direction to the casters, used where a light record asks for
it) set from the engine at every caster's bone (`PS2_SHADOW_TILT`) also lost the shadow instead of slanting it.

The way to a shadow in the hero's own shape that is left: the engine draws it, from the hero's own triangles. The GS sees them
already transformed (screen x, y and depth); with the camera's matrices (the world-to-screen matrix at 0x5FD690 that frame
generation already uses) each corner can be taken back to the world, laid along a light onto the floor under his feet and drawn
again dark and see-through, once per pixel. Unlike v0.10.39's capsules that is the mesh itself, in every pose.

## The game's shadow, improved (v0.10.57)

Settings > Picture > Characters' shadows: **the game's** (the default) or **improved**. Slanted, soft and dark (below) were taken
out of the settings in v0.10.57 (a note: "the slanted is so ugly and it's dupped, not usable ... an improved original option would
be enough"); their code stays for tests (`PS2_SHADOW_SLANT=1`, `PS2_MESH_SHADOW=1` or `2`).

How the game lays its shadow on the floor (found with `PS2_TRACE_DRAWS` in the office corridor): the floor pieces under the casters
are drawn twice more. The first pass reads the picture at block 0x34C0 (declared 512 x 256, 32-bit, colour only: tcc 0, modulated,
blended by the vertex's alpha). The second reads the copy at 0x38C0 (256 x 128, its alpha used: tfx highlight, so the alpha is the
picture's plus the vertex's 0x7F), passes an alpha test GREATER than 0x7F and darkens the floor to 0x60 / 0x80 of itself (ALPHA
Cd x FIX). That test is the hard, stair-stepped edge: any texel of the shape passes it, so blurring the picture alone only moved
the edge out.

Improved (gpu.cpp `kSoftShadow` on the shapes that read 0x34C0 or 0x38C0 bilinear; gs.wgsl `sample` and the alpha test): both
reads take nine taps (the centre, four at 1.1 texels on the diagonals, four at 2.2 on the axes at half weight), and in the second
pass the alpha over the reference, out of 64, is the pixel's coverage: the darkening fades with it instead of switching. The shape,
the place, the colour and the floors it falls on are the game's. `PS2_SHADOW_SOFT_ONLY=34C0` or `38C0` softens one pass alone
(tests).

## The game's shadow, slanted (v0.10.54; out of the settings since v0.10.57)

Slanted (now `PS2_SHADOW_SLANT=1` only) keeps the game's own shadow
system, which already lays its picture on the real floor pieces under the characters (so it follows stairs, ramps and uneven
floors), and slants the bodies in that picture along the place's light:

| Step | Where | What the engine does |
|---|---|---|
| The direction | the light record's +0x10 (*(gp - 0x468C)): where a second light sits from the hero, (-500, -1000, -1000) in the office | the light travels the other way: per unit of fall, x moves +0.5 and z +1.0 there; slopes capped at 1.2; with no usable record, 0.35 / 0.25 (`PS2_MESH_SHADOW_LIGHT` overrides) |
| The casters in the picture | the shadow pass's vector batches: untextured (regs 0x41), the same skinned layout as the main pass, the world-to-screen matrix at data 52 to 55 with w = 1000 at the place (the eye 1000 units straight up) | the matrix is sheared (vu_micro.cpp, meshshadow): x + kx (place y - y), z + kz (place y - y), y kept (y down), so each body point lands where its shadow falls on its place's level; the original is kept to shear again for the next character |
| The room for it | 0x317990 fits the picture to the casters' bounds (render block +0x270 / +0x274 least, +0x280 / +0x284 most, tangents from the eye) | host call 209 (pnach: the calls at 0x32AB30 and 0x32B278) widens them by the slant's reach (1.9 m times the slope) before the fit |
| The floor | 0x311250 (pass kind 4: objects against the scene block's +0x540), the floor pieces textured from 0x34C0 and 0x38C0 | unchanged: +0x540 follows the widened fit |

What it gives: each character's shadow in the shape of its body, slanted the way the place is lit, on whatever floor is under it,
in the game's own colour, cut where the floor ends (walls and the fronts of steps do not receive it). Cheaper than soft and dark
(no coverage grid on the processor). The picture stays 256 x 128, so the shadow's edges are as coarse as the game's.
Found with `PS2_SHADOW_PASS_DIAG=1` (each batch drawn from far above) and `PS2_DUMP_VRAM=38C0,4,0,256,128,FILE` (the picture).

## The characters' own shadows (v0.10.48)

Settings > Picture > Characters' shadows (keys.ini `hero_shadow`): **soft** (the default) or **dark**: every character's shadow cast
from its own body; **the game's**: the game's blob from straight above (above). Built from what the game's own vector programs
leave in VU1's memory as they kick a character's batch (vu_micro.cpp `meshshadow`, found by dumping a batch of the hero's,
`PS2_SHADOW_DUMP`, `PS2_SHADOW_DUMP_RIGID`):

| What | Where (VU1 data) | Found |
|---|---|---|
| Skinned batches (body, clothes) | input 192 quadwords before the packet, 5 a vertex | the place as integers times the normal's w / 32768 metres (3 on the heroes), 8 weights / 4096 for the palette slots at data 4 (4 quadwords a matrix: three axes and the place); the palette's space is the world's axes **centred on the character's place, data 1** |
| Rigid batches (head, hair) | 3 quadwords a vertex, only with a character's model file being sent | the piece's own space; data 44-47 takes the world to it (its inverse gives the world back) |
| The screen | data 52-55 (both programs) | the scene's world-to-clip (36-39, the matrix the culling tests use) times its clip-to-screen (40-43); x / w and y / w in the GS's pixels, z / w its depth (packed XYZF2: in bits 4-27) |

Each vertex is laid along one light (x 0.35, down 1, z 0.25: about 23 degrees from straight down, `PS2_MESH_SHADOW_LIGHT=x,z`) onto
the floor under the character (the place's height, 2 cm up, `PS2_MESH_SHADOW_LIFT`). A character's batches are gathered until
the next batch is not a character's, then its triangles are filled into a grid on the floor (1.2 cm cells, the world's grid, so
a part that comes later in the same frame, the head after another kick, leaves out what the first part darkened) and the
covered runs of each row go to the GS as quads after that kick: every pixel of the floor darkened once, however many layers of
clothing overlap there. The GS takes register 0x7E as the engine's (gs.cpp): 1 sets the shadow's blending (the floor times 1 -
alpha: 52 soft, 80 dark of 128) with the depth tested against the floor but not written and pixel alpha blending off, 0 puts
back what was set. The game's own shadow pass is left out meanwhile (the shadow block's +0x31 cleared each frame, put back when
the setting returns to the game's). Characters 30 m or more from the camera keep none.

What was tried first and why not: the strips drawn again as they are (the clothing's layers darkened the same pixel up to ten
times: black patches); the depth written and tested "nearer" (the same plane's triangles differ by a unit here and there:
speckles); the destination alpha test (the painter takes a draw's triangles together, so it does not stop a second one in the
same draw); only the triangles facing the light (the clothes are not closed shells).

## The crowd's cut-out people (v0.10.62, reverse engineered)

The far people of a crowd are not models but pictures of people on a card: the banquet hall's `NPC_PARTY_BLBSET_01` to `_08`,
`NPC_HOUDOU_006_BLB`, `NPC02_BLB` and the like ("BLB": billboard) in AREA01\M1_01_00_O02.DAT, small IMD models (one card, about
1.4 m wide and 2.6 m tall, its feet at the model's origin, y down) drawn with an atlas of people (TEX0 0x3E37, 256 x 128, and three
others in the hall).

- **How the game turns them to the camera.** Each card is sent to VU1 (the lit program run from 0x318) like any model: a
  V4-32 UNPACK of four quadwords, the card's matrix, then the model's vertices. Its three rotation rows are copied from 0x60BF60,
  the camera-to-world matrix without its place (built each frame at 0x18C5F0 from the inverse of the view, 0x60BFA0); the fourth row
  is the person's place (each card's own placement matrix, a turn round the vertical, is in a table at 0x700340 and is not used for
  the rotation). So the card always faces the camera, whatever its pitch: from above (the orbit or free camera looking down) the
  people stood up towards the camera and looked like whole figures lying on the floor ("2D sprites following the camera", recording
  f046138). Found with the draw trace (constant depth on the card's three vertices), `PS2_TRACE_DMA1=2` (the matrix in the packet
  right after the card's TEX0) and a RAM dump (the rows' other copies: 0x60B020, 0x60BF60, 0x60BFA0).
- **Upright (Settings > Picture > Distant crowd, keys.ini `crowd_cards = upright`, the default).** The engine looks at every
  four-quadword V4-32 UNPACK into VU1 (vif.cpp `crowdcards`); one whose three rows are the camera's rotation of one of the last
  four frames (the emulation thread notes it each frame, `PS2_CROWD_CAMERA=60BF60` from the launcher) is a card, and its rows are
  turned round the camera's right axis: the card's down becomes the world's down, leaning back towards the camera by at most 15
  degrees (`PS2_CROWD_LEAN`). The person stands on the same feet and turns with the camera only round the vertical, as the 3D people
  around them do; seen from above the card is foreshortened like a standing person. `face the camera` (keys.ini `crowd_cards =
  game`, `PS2_CROWD_CARDS=0`) leaves the game's matrix. Checked with the recording's state from above (only the cards change) and
  with the party scene's own camera (the back of the crowd only, a few pixels).
- **What it cannot do.** The cards are still flat: they turn round the vertical to face the camera, so circling the crowd still
  shows the same side of each person. Making them real people would mean new characters in the scene (docs/ROADMAP.md, "High-detail
  people").

## Temporal anti-aliasing (v0.10.73)

What DLAA does, without the library: every pixel made of many places inside it, gathered over several pictures in place of drawing them all at once.

1. **Drawn aside.** The 3D of each step is drawn a part of an inner pixel to the side, sixteen places in turn (Halton 2, 3). Only triangles tested against the 3D picture's
   depth; the texts, windows, shadows' pictures and the screen's own steps stay where they are (gpu.cpp `taa_draws_aside`).
2. **Brought together.** When the picture is shown, each pixel looks for itself in the pictures before: by its depth and the two cameras (one matrix made in double precision:
   in floats by way of the world a still picture blurred within sixteen steps), by the bones on a character, by the move of a car or a door (all as frame generation has them).
   The kept picture has 16 bits a colour and is read between pixels with Catmull-Rom (interp.wgsl `taa`).
3. **What does not belong goes.** What was hidden a step before (the depths disagree) starts anew; what is further from its surroundings than they spread is drawn back to them;
   a cut starts all anew; the 2D is taken as it is, known from the picture just before and just after it was drawn.
4. **Rain.** A streak is in one picture only, and as one of sixteen it would be gone: something thin that was not there lately is shown at once. A wire comes back at its place
   and is known by that.

The game lays its 2D over a picture and copies it out when the next step has begun, so the picture on the screen is one step behind the newest depth: `taa::g_out`.

At 3x it comes close to drawing at 5x and reducing, for one more pass over the picture (at 3x about 60 MB of the card's memory). On the move it is a little softer than a still
picture; the shown picture is sharpened a little for that, and *Sharpen* goes on top. With frame generation it runs first.

## The hand lamps (v0.10.63, reverse engineered)

**The table of lamps.** 14 entries of 0x610 bytes at 0x640D10; 0 to 5 go with the characters, a free one is looked for from 6 on
(0x211DE0 makes one: the kind, the holder). +0 and +4 in use, +0xC (half word) the kind, +0x30 the lamp's matrix (three rows, their
length the lamp's scale, the third row its forward; +0x60 its place), +0x110 and +0x2F0 / +0x470 the models it draws. 0x2123E0 and
0x212480 take one away.

**The kinds.** 0xD0 bytes each at 0x410140: +4 and +8 the volume's models, +0xC how it lights, +0x10 its colour (four words):

| Kind | How | Colour | What |
|---|---|---|---|
| 0, 5 | 2 | 128, 128, 128, 255 | a flashlight: the picture x3 inside a cone (0: 14.5 m long, 15 degrees to a side) |
| 1, 3 | 5 | 16, 14, 12, 64 | a lantern: this colour added inside an egg about 4 m round and 9 m long; 3 flickers |
| 2 | 5 | 8, 6, 4, 64 | a small flame, flickering |
| 4 | 1 | 255 | not met yet; left to the game |

**How the game lights with one.** The picture's alpha is put aside and cleared; the depth buffer is turned over (a sprite with
FFFFFF - depth on 0x2300); the volume is drawn into the alpha, its far side adding and its near side clearing, so only what is inside
it keeps the top bit; the depth is turned back; then one flat sprite over the whole screen (20 strips, DATE on) lays the colour where
that bit is set. So everything inside gets the same light at any distance and any angle, with a hard edge: the pale disc on the water
round a lantern, the cut ellipse in front of a flashlight.

**The soft light** (Settings > Picture > **Flashlight and lanterns**, keys.ini `hand_light = soft | game`, soft by default). The flat sprite is left
out and a pass of the engine runs in its place, when the depth has just been turned back (gs.cpp `handlamp`, gs.wgsl `hand_light`).
For every sample: its place in the world from its depth and the inverse of the game's world-to-screen matrix (0x5FD690), measured from
the lamp; the way its surface is turned, from its neighbours' depth; then a light that falls with distance, angle and that turn. The
flashlight has a bright middle, a soft rim wider than the game's cone and a little scatter round it, and reaches 26 m instead of 14.5;
the lantern lights all round, in its own colour, to about 9 m, and keeps the game's flicker (the lamp's scale). Bright surfaces keep
their picture (the light eases off towards white).

**Headlights (v0.10.72).** The car being driven (vehicle word 0x48FC3C; side +0x30, front +0x50, place +0x60) counts as two more lamps, 2.2 m
ahead of its middle and 54 cm to each side, a little towards the road, in place of the game's two cones. The rowing boat uses the same word
and is told apart by its settings at +0xFC0.

**Shadows (v0.10.72).** From each lit spot 28 steps go towards the lamp through the picture's depth: something in the way, not much thicker
than a body, and the spot is in shadow. The holder and the car itself do not count. The shadow is smoothed with the light. What is outside the
picture throws none. Settings > Picture > Shadows from lamps.

**In step with the picture.** The emulation thread notes the lamps and the matrix each frame; the engine posts a note to the drawing
side when that very matrix goes by in VIF1's stream (vif.cpp `handlamps`), so a picture is lit from the place its own camera saw.
Checked: 43 pictures in a row with the camera moving, 43 lit, none back to the flat light; a scene without a lamp is the same to the
pixel. Not done: shadows from the lamp, and the light goes through a wall to what is behind it (as the game's did).

## The lens: water, snow, and what is near (v0.10.66)

**The water** (blit.wgsl `add_water`, `drops_over`; host/lens_rain.cpp) is written from scratch: every drop and every fine bead adds to one
height, so drops that touch flow into one outline; what is seen through it is worked out once, turned over and out of focus. A drop lands
wide, draws together, clings, and runs in starts and stops when it is heavy enough, taking in what it meets and leaving beads. 256 drops,
found through 16 x 9 tiles. The idea is that of the rain-drop mods; no code is taken from them.

**The snow**: a flake lands and sticks for 3 to 13 seconds, more than a third of them against one already there, so they gather in clumps.
Then it softens. Half melt all the way to a drop that runs like the rain's; the others only partly: some lose their hold and slide down as
slush, some waste away where they are. Out of the snow, and by a fire, it goes faster. Frost grows in from the corners meanwhile.

**The game's water** near the camera (32 "WaterPlane" records of 0x280 bytes at 0x6804E0): wading, splashes by their force and distance, a
flood's chop, going under and coming up.

**The game's effects** near the camera. They are objects in one pool (a word at 0x48F5A8: +0 the pool, +0xC an object's length, +0x10 their
distance, +0x14 how many, +0x18 how many used; an object: +0x60 its place, +0x18C its model, or for a generator's particle (+0x11C 0x18F610)
+0x150 a pointer into its model's file). The models' names are in the program (numbers 2001 to 2184: `eff_fire_01`, `eff_steam_01`,
`eff_smoke_001`, `hokori_eff01` dust, `eff_yukikemuri_01` blown snow, `eff_mizusibuki_01` spray ... each pair is the number, then the name).

| Near the camera | On the lens |
| --- | --- |
| spray, falling water, leaks | drops |
| steam | fog |
| smoke, dust, falling rubble | soft specks and a dull veil, washed off by rain |
| blown snow | flakes |
| fire | the air over it shimmers; the glass dries, snow melts faster |
| a warm room after the snow | the cold glass fogs over and clears in some 15 seconds |

Left alone: blood, sparks and electricity (they would hide the picture in a fight for one's life), the three winds (not placed anywhere).

### v0.10.69: water that lives on the map and the HUD, and drops that freeze

- **The map's sheet** (host/ui_water.cpp) is a grid of 96 x 96 cells, stepped 20 times a second: drops land and soak in, the water creeps along the
  paper's fibres and a little downwards, dries from the thin places and the edges first, and leaves the brown line of what it carried where it
  stopped. In the cold, frost grows from the edges and the wet places; warmth turns it back to water. Dust and soot from a fire or a collapse
  dull it until water washes them off. How wet it all is still follows one number (Settings > Debug > *Weather on map and HUD*).
- **The beads** (sheet and HUD) have a place and a weight: they land, grow, flow together, run down in starts and off the edge, and freeze where they
  are. On the HUD each shows the piece behind it, bent (blit.wgsl `ui_weather`); at most 64.
- **Ice on the HUD** stands in from the rims of the letters and the ring; what they say stays readable.
- **Drops on the lens** each have their own ice (lens_rain.cpp `Drop::frozen`): in the cold the small ones freeze first, needles from the rim, then a
  cloudy body; out of the cold, under new water or by a fire they go back through slush, loose grains in water (blit.wgsl `frozen_over`). The frost of the
  corners grows out from frozen drops too, and running water eats a way through it with a hem of slush.

### v0.10.68: under the UI, wet snow, the stove, and the UI's own weather

**The UI is on top.** The picture at the game's own size (640 x 448) is copied just before the first piece of the game's 2D and again when it is
finished (gs.cpp `ui`, gpu.cpp `hud_picture`); the pixels that changed between the two are the HUD, and the water stays off them alone. Until
v0.10.67 it stayed off whole rectangles. It follows whatever is drawn, so any of the game's 65 compasses, tall or flat, works. The end of the 2D
is the copy of the finished picture to the screen's buffer; its beginning, the last full-screen pass over the 3D. What a drop shows is the
picture without the HUD. `PS2_LENS_HUD=2` paints what is kept in red, `0` goes back to the rectangles.

**Frost** is a body of milky, fibrous ice, closed at the rim, breaking up inwards (v0.10.66's thin feathers read as the lines of a map).
**Wet snow**: a drop that meets a flake soaks into it and is held back by it; where the two overlap there is grey, see-through slush.

**The stove at a save point** is no fire among the game's effects, so his own temperature tells (+0x370 of +0x374 in his record): it goes up by
itself only by a heat source. Slowly (he stands by it) or at once (Warm up): the wet glass steams up for some seconds and dries, snow and frost
melt, a warm unsteady light comes from below, for some 20 seconds.

**Weather on the map and the HUD** (Settings > Picture, keys.ini `ui_weather`): what he has on him gets wet in the rain and in water, snow settles
on it, a roof dries it slowly, a fire quickly. The live map's sheet soaks from its edges and in spots, darkens, goes wavy, its pencil runs a
little; pale brown edges stay for minutes when it has dried. Beads stand on the compass and the clothes icon, snow lies on their upper edges.
Names, texts and windows are never touched.

**A roof** when the clothes say nothing (already soaked): how much of the picture's top is nearer than 24 m. The circus tent has 40 %, the river 19 %.

**Water went black** round the boat from v0.10.65 to v0.10.67: the lift against flickering shadows also took the 512 x 256 picture at block 0x34C0,
which is not a shadow but the reflection under water and puddles, the first of their layers. Only the shadow's own picture (256 x 128 at 0x38C0) is lifted now.

Settings > Picture: Rain on the camera (off / light / normal / heavy), Drop size, Splashes on the camera, Weather on map and HUD. Settings > Debug:
*Water at the camera*, *Effects at the camera* and *Weather on map and HUD* say what is found. `PS2_UI_WET=WET,SNOW,WARM` (0 ... 1) sets the last. Tests: `PS2_LENS_TEST`, `PS2_SNOW_TEST` (0 ... 1), `PS2_LENS_WARM=seconds`,
`PS2_LENS_POOL=metres`, `PS2_LENS_NEAR=SPRAY,STEAM,DUST,FIRE`, `PS2_LENS_LOG=1`.
