# Reverse engineering targets

Functions and systems of Raw Danger! (SLUS-21501) that are worth understanding, what is already known, and what each would unlock.
Addresses are the US program's. "Known" means enough to hook it; "to find" means the code is not located yet. The game's gp is
0x493E70. Tools: `/tmp/re/edis.py` style disassembly (EE with COP2/VU0 macros), `PS2_WATCH=ADDR,LEN` (writes with pc and ra),
`PS2_PEEK=ADDR,LEN`, `PS2_TRAP_UNMAPPED=1` (registers at the first bad access), `PS2_RT_LOG=1` (render targets), `PS2_DUMP_VRAM`.

## Findings so far (v0.10.55)

**The v0.10.50 overflow was not a full buffer.** The bad pointers came from the character draw (0x3288F0, via 0x30E130 / 0x30D9D0)
walking a model's bone records (0xF0 bytes each, the walk's cursor at 0x700670 / 0x700674) past its end. At the map load (frame
39074 in the test) the object at 0x49C6A0 was given a new model (0x150E000, its +0x20) with more bones than the bone array it
already had; the next object of the pool sits right after that array (0x11371C fills it in: 0x49B5F0 at 0xAA5EA0). The game builds
bones only for what it is going to draw, so with the screen's sides taken from the scene's tests the object was drawn before its
update and the walk ran into the next object (0x10000000, then 0x43000000 as pointers). The 1 KB buffers at 0x6FE670 and the
packet cursor (gp - 0x4040, which several buffers share: 0x6A4E00, 0x8D1B00, 0x9BBB00, 0xDF5630 ...) were not overrun. So "edges
kept" stays on the characters' test only: relaxing the others needs the draw to wait for the update (a hook before 0x3288F0 that
skips a model whose bone count is more than its array's).

**The bone-ready guard, tried (v0.10.57) and taken back.** The one jal to the model draw (0x3288F0) is at 0x32CDFC (host call
211 was put there); drawn models keep a bone list at +0x1B0 (the crashing object 0x49C6A0: 0xAA6440), but the byte at +0x1B6 is 0
at draw time for every model, so it is not a "built this frame" flag (the bone builder's own byte is at +6 of the structure it is
given, which for the drawn objects is not obj + 0x100). And the crashing object went through that call once, 30 frames before
the crash: the draw that broke came another way (a pointer call into 0x3288F0). Left: the route of that draw, and where an object
keeps its bone count and capacity.

**No free RAM found.** In the office corridor 7.7 MB at 0x1848000 to 0x1FD6000 is all zeros, but a map load fills it (file reads,
the bone builders): it is the map's load area. Smaller zero runs (0x7DD000 392 KB, 0xB68000 772 KB, 0xD02000 552 KB) are not
checked yet.

**The shadow picture's sharpness.** Fitted round every caster, the 256 x 128 picture is about 1.5 cm a texel in the office (3.9 m
by 2.3 m with the partner): enough for the slanted shadow; a bigger picture would need GS pages the streamed textures use.

**The floor height.** The collision code is at 0x2F1000 to 0x300500: 0x2F1350 is the floor's height on a triangle at a point
(barycentric weights in x, z from three corners, the corners' heights weighted: the result in f0), 0x2F1400 the point-in-triangle
test (VU0 CLIP on the three edges), 0x2F4D80 and 0x2F4FF0 the per-triangle steps that use them (their working area at 0x6E8F40 to
0x6E90A0, where 0x2F6778 writes the probe point), called from 0x2F5E80, 0x2F62C0 and 0x2F6710 through function pointers (handlers
per kind of triangle). Left: the mesh's layout and the search that picks the triangles, so the engine can ask "the floor under
x, z" itself.

**The per-triangle clip is the screen, not a guard band.** Each main-pass batch carries at data 36 to 39 a clip matrix (its z
column is its w column: only the sides count), apart from the screen matrix (48 to 55, the viewport and the 2048 centre folded in)
and the viewport (40 to 43: 336 x 225.6 half sizes at 1x). Worked out, the box is exactly the screen: the programs leave out a
triangle wholly off one side, which is culling. So the triangles missing very near the camera are the near plane's: a corner
behind the lens drops the whole triangle (the programs do not cut triangles at the near plane). Fixing that needs near-plane
clipping in the vector programs or after them, not a constant. `PS2_VU_DATA_DUMP=1` prints a batch's 64 data quadwords.

## Highest value

| System | Where | Known | Why it is worth it |
|---|---|---|---|
| The drawing buffers and their limits | per-object 1 KB buffers at 0x6FE670 + index x 0x400 (index from the model's +0x170), the cursor table at 0x700670, the packet cursor at gp - 0x4040; written by 0x329930, 0x237810 | v0.10.50: "edges kept" on every inline test overflowed them in the City Hall party and broke the characters' bones | Their sizes and who allocates them. With the limits known, the scenery's side culling could be relaxed again safely, the engine could warn before an overflow, and larger crowds would be possible |
| The game's heap | models loaded around 0x150E000 (a SIF read, then relocated by 0x30E2A0) | blocks are reused when a map loads (the cause of v0.10.50's write-back damage) | Where the free space is: bigger shadow pictures, more streamed textures, larger buffers without running over something |
| The shadow pictures' graphics memory | 0x32B5B0 (sizes the shadow block's +0xA44 / +0xA48 / +0xA4C from +0x40 x +0x44), streamed textures right after 0x38C0 (0x3725, 0x3910, ...) | 256 x 128 at 0x34C0, copied to 0x38C0 by 0x32D560; 512 x 256 runs over the streamed textures | A sharper slanted shadow (now a texel is 1.5 to 3 cm): find free GS pages or move the streamed textures |
| The floor pieces under the shadow | 0x311250 (pass kind 4 at the render block's +0x1A0: each object's box against the scene block's +0x540), 0x32D1E0 (the floor's texture setup from +0xA4C) | v0.10.54: they follow the floor; walls and steps' fronts are not among them | Shadows on walls and on the risers of stairs, and where the game decides what receives a shadow |
| Collision and the floor under a point | to find (the hero's fall and step code, the partner's path) | the floor height is known to the game every step | Footstep effects, shadows on any surface, the camera not passing through walls, noclip that lands on floors |
| The vector programs' per-triangle clip | the VU1 microprograms (games/RD-Merge/vu1-live); not the clip-box table 0x3A83E0 (tested: changing it changes no pixel) | triangles with a corner past the GS's range are dropped | The triangles missing very near the camera at wide fields of view |

## Graphics and look

| System | Where | Known | Why |
|---|---|---|---|
| The light record | 0x1DEA50, *(gp - 0x468C) | kind +0x2C (3 in play: above the hero), +0x10 a second light from the hero (the slanted shadow's direction since v0.10.54) | The other kinds (cutscenes, outdoors), a per-place colour of light for character lighting |
| The hand lamps | the table 0x640D10 (14 of 0x610), the kinds 0x410140 (0xD0 each), made by 0x211DE0 | done in v0.10.63 (docs/GRAPHICS.md) | Shadows from the lamp, light bounced off what it hits (screen space), the kind 4 |
| The shadow pass | 0x32AF10, casters 0x317200, fit 0x317990 (host call 209), projection 0x317860, picture 0x32ABD0 | docs/GRAPHICS.md | Soft edges (the picture is one colour), more casters, contact darkening |
| Culling's three unnamed inline tests | 0x3133B0, 0x318C50, 0x327348 (switch words 0x7F18, 0x7F1A, 0x7F1C) | together with the scene's models they overflow the buffers | Which objects each one is; whichever is cheap could keep its sides relaxed |
| The camera's matrices | 0x17DC88 (camera frame, hooked), 0x2D7D20 (matrices from the table at 0x3A83E0 / 0x3A8400) | 448 x 240 half sizes, near 0.01, far 30000 / 20000, clip 2047 | Far plane per map (draw distance), an exact frustum for the engine's own effects |
| Water | 0x119D94 ("WaterPlane (PackNo %d)"), 0x11AA60; the flow itself: to find (likely the area's code or a texture animation) | the water plane's code has no per-step constant | The flood water too fast at 60 steps, reflections, wet floors that follow the real water level |
| Facial textures | to find (the faces are swapped textures) | the Japanese faces pack replaces them | Expressions and lip movement with more frames, eyes that blink |
| The game's colour filter | the depth filter and the tutorial's glow (docs/GRAPHICS.md) | done in one GPU pass | Per-map grading, an HDR-like bloom from the game's own masks |

## Characters and animation

| System | Where | Known | Why |
|---|---|---|---|
| The bone builders | 0x323E40, 0x323FB0, 0x323B64 (hooked by head follow at 0x323EA4) | v0.10.50's corruption went through them | Safer body language: a pose layer the game itself blends, more bones for cloth and hair |
| The character draw | 0x3288F0 (the model +0x158, else +0x20), 0x30E130, 0x30D9D0 | | Level of detail, characters drawn farther, per-character effects without guessing from the screen |
| The partner and NPC behaviour | to find (follow, talk, flee) | the partner system's places (docs) | Better body language, partners that avoid the camera, crowds that react |
| Characters' clothes and wetness | 0x48F730 (+0x5C38, the hero's wet state) | the wet look reads it | Wetness for the partner and NPCs, drying by place |

## Game flow, timing and maps

| System | Where | Known | Why |
|---|---|---|---|
| Event scripts | in the map files, not the program | the tutorial's walk-in is a third quick at 60 steps | Cutscene timing at 60, skipping or replaying scenes, cut content |
| The map table and loading | 0x3BD7F0 (map select), 0x4922D0 (next map), overlays at 0x744000 | the warp | Loading screens, faster loads, map-specific fixes |
| The live map's pages and marks | 0x67C294 / 0x67C298, the map screen's sprite draw 0x220E58 | docs/UI.md | Maps missing from the minimap, marks for items and survivors |
| Steps and constants | G + 0x24C (vblanks a step), 1245 words in the 60-step table | docs/FRAMERATE.md | The counts 60 gets wrong |
| Saving | the memory card code | to find | Quick saves the game itself can load, more slots |

## Text, sound and menus

| System | Where | Known | Why |
|---|---|---|---|
| Subtitles and messages | 0x1D2A0C (subtitles call), 0x197C30, gtext / gmsg (system.cpp) | the engine text layer | Text at any size, other languages, the keys in every message |
| The font picture | TEX\1001.TM2 (384 x 384, 4 bits, in a 512 x 512 page) | v0.10.51: matched after state loads | More key caps (mouse buttons, the triggers) |
| Sound and voices | the IOP's sound driver, the voice streams | Japanese voices swap | Volume per kind, reverb per place, voices for the cut content |
| The pause box | pause rows (system.cpp, pause_rows) | PC rows added | More native menus instead of the engine's |
