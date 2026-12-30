# Character models: how Raw Danger skins them (decomp notes)

Found in v0.10.25-26 work, from memory dumps of the reception scene (the hero, model 0xACB790) and the code at 0x323C00-0x323FB0.
These are the facts the planned "soft regions" (jiggle on the body without new bones in the files) are built on.

## The bone record (0xF0 bytes, model+4 is the first, bone+4 the next)

| Offset | What |
| --- | --- |
| +0x00 | the parent bone (0: the root) |
| +0x04 | the next bone |
| +0x08 | flags (halfword: built this frame, cleared before a build) |
| +0x10 ... +0x4C | the world matrix (rows x, y, z, place), built by 0x323FB0 from the parent's world and +0x50 |
| +0x50 ... +0x8C | the local matrix (this frame's pose) |
| +0x90 | the local turn (three angles) |
| +0xA0 | the local place |
| +0xB0 | the scale |
| +0xE4 | the bone's block in the model file (0x100 bytes, below; 0 on the first four bones, which carry no skin) |

## The bone's block in the model file (0x100 bytes)

| Offset | What |
| --- | --- |
| +0x00 | four words (0x12, 0, the parent's number, the bone's own) |
| +0x10 | the bind pose, local |
| +0x50 | the bind pose in the model's space (the chest: 1.235 m above the root) |
| +0x90 | its inverse, made at load by 0x323C7C (0x2D87F0 inverts +0x50 into +0x90) |
| +0xF0 | the bone's number again, a size (the chest: 0.099) |

A vertex is skinned with **inverse bind x world**: vertices are kept in the model's own space (the bind pose).

## What VU1 is sent per frame

For each piece of a character's mesh, the game writes a small packet (double buffered, e.g. 0x8E0380 and 0x9C8960 in the reception):

```
50000000 <vertex data address> 00000000 150000AD   DMA ref to the piece's vertices; MSCAL 0xAD (the skinning program)
10000019 00000000 10000000 6C190003                DMA cnt, 25 quadwords; UNPACK V4-32, 25 qw to VU1 data 3
00000006 00000006 00000000 00000000                the palette's size (6)
6 x 4 quadwords                                    the skin matrices of the bones this piece uses,
                                                   inverse bind x world, the place relative to the character's root
```

The vertex data the ref points to (e.g. 0x010D3290) is in the model file, sent as it is every frame. It starts with a DMA
**ret** tag (the packet *calls* it) and holds batches: `UNPACK V4-32 x2` (a GIF tag whose NLOOP is the batch's vertex count, and
a second tag), then `UNPACK V4-16` (0x6D) of the vertices, then `MSCNT`. Just before it, the **piece header** (0x30 bytes):
`0x58, 0, 4, counts`, then up to 8 bone numbers (the bones' blocks' own number, block +0xC; -1 unused): the piece's palette, in
order. A character's pieces (head, torso, arms, legs, clothes) are found by scanning its model file (character +0x110) for that
header followed by a ret tag and `0x6C028000`; the file ends where the next model file starts.

## The vertex record (decoded from the VU1 program at 0x568, v0.10.26)

Skinned vertices are 5 vectors of four 16-bit values (40 bytes); rigid ones are 3 (the batch's UNPACK count / its GIF NLOOP):

| Vector | Holds | VU1 (program 0x568) |
| --- | --- | --- |
| v0 | x, y, z (integers), w: the strip's ADC flag | `itof0`, then `mulw.xyz` by v1.w: **position = v0 x v1.w / 32768** metres in the model's space (y down) |
| v1 | the normal (x, y, z / 32768), w: **the position's scale** (3 on the heroes: 1/10923 m a unit) | `itof15` |
| v2 | a constant (0, 0, 4096, 4096) | |
| v3, v4 | 8 weights, 4.12 fixed point (4096 = 1), for the piece's palette slots 0-7 | `itof12`; the loop blends `palette[k] x weight[k]` (lqi from data 4) |

Checked: the hero's highest vertex is 1.78 m above the root, his ankle vertices 0.09 m (the ankle joint 0.094 m).

VU1 data memory as the program starts (dump: `PS2_DUMP_VU1_ENTRY="568,FRAME,FILE"`): 0 screen constants (127.5, 255, -1.02,
255); 1 the character's root place; 3 the palette's size; 4... the palette (4 quadwords a matrix); 0x24-0x27 the camera's
projection. The character's root matrix is also in vf21-vf24. `tools/rd_vudis.py` disassembles the program memory (the dump's
last 16 KiB).

## Lighting (v0.10.29)

Found with `PS2_DUMP_VU1_ENTRY` and a GS log of which VU1 program sent each strip (the relief center, the hero standing):

- **Program 0x568 is not the visible character.** It skins positions and normals (palette of up to 8 bones, as above), but its
  output tag's PRIM is 0x00C (Gouraud triangle strip, **no texture**) and every vertex gets the same colour (data quadword 98:
  128, 128, 128); the normal it skins is never used. It runs from 0x580 for each batch (its prologue ends with the E bit at
  0x570), and the same program is loaded at other addresses in other code images (0x560). Painting its vertices black changes
  nothing on screen: an untextured pass of the characters drawn before the textured one, not seen as colour.
- **The textured characters are lit per vertex**, by programs like the one at 0x2F0 (run on from 0x318; the hero's head) and
  others (0x0618, 0x0A48, 0x0FD8: his body and legs). Input 192 quadwords before the packet, 3 quadwords a vertex (place, normal
  / 32768, a third), output 3 a vertex (ST, RGBAQ, XYZF2). The lighting is the classic PS2 one:
  - `d = max(0, Lmat x n)`: the **light matrix** (vf5-vf8, also in data 72-75) holds three directional lights as columns; in
    the hero's room (0, -0.905, 0.426), (-0.434, -0.788, -0.437), (0.365, -0.905, -0.219): all from above (y is down);
  - `colour = Cmat x (d, 1)`: the **colour matrix** (vf9-vf12): each light's colour, warm ((0.49, 0.46, 0.39), (0.40, 0.37,
    0.31), (0.40, 0.37, 0.31)), and the ambient (0.38, 0.35, 0.32) through w;
  - times the material (data 60: 128 each) plus an emissive (data 61: 0), clamped at 255 (MINI with I = 255).
  So the light is per room (the matrices come with the batch), Lambert, with no specular; between vertices it is only
  interpolated (Gouraud), which is what flattens the low-polygon faces.

- **The skinned characters' lit program** (e.g. 0xFE8, run on from 0x1010; the hero's body, arms and legs): 5 quadwords a vertex
  in (place, normal / 32768 with the place's scale in w, texture coordinates with the vertex's intensity in w / 4096, 8 weights),
  the normal skinned through the bone palette (data 4..., its size at 3.x) as 0x568 does, then lit with the lights at **68-70**
  (the same lights, in the palette's space; the rigid program's 72-75 are them turned into each object's own), the colour matrix
  76-79, the material 60 (times the vertex's intensity) and the emissive 61. Texture coordinates go through a matrix at 64-67.
  Out: ST, RGBAQ, XYZF2 a vertex.

**Softer character lighting** (v0.10.29, keys.ini `character_light = soft | game`, Settings > Options "Character light",
Settings > Debug with its counts; `PS2_CHAR_LIGHT=0|1` without a window): as a skinned lit batch is kicked (`vu::xgkick`), its
input and the room's light are still in VU1's memory, so the engine works the game's colour out again for every vertex and, only
when that is what the program wrote (to one step, the whole batch), lights the batch again with the same lights, colours and
material but a wrapped falloff, `max(0, (d + 0.5) / 1.5)^2` in place of `max(0, d)`: the same in full light, a gentler turn into
the shade, and over all directions the same amount of light (measured on the hero: +0.3 of 255 on average, so his rigid head
stays matched). Rigid batches are left as they are: the world is lit by the rigid program too, and a wall lit again on its own
showed a seam beside its other parts. The game's memory and programs are not changed.

**A character's rigid pieces too** (v0.10.29, later): heads, hair and what hangs on one bone are drawn by the rigid program, as the
world's lit props are. They are told apart by where their data comes from: in VIF1's chain a character's piece is reached by a DMA
**call** whose target follows a piece header (`0x58, 0, 4`) and starts with the **ret** tag that carries its batches (dmac.cpp,
`note_vif1_tag`); the kicks while that ret tag's data is sent are the piece's (`ps2::vif1_from_character`). Measured in the relief
center: 13 % of the characters' lit batches are rigid ones, every one of them matched the game's colours; doors, the window frame
and the wall panels are not touched. (Model files' sizes are not known: the map's data lies between them, so an address range would
take the world's props for a character's: tried, and the door was lit again.)

**The world's light** is left as the game made it: most of a room (walls, floors) has its light painted into its vertex colours,
with no light to soften; the few props lit like the characters (doors, frames, some panels) would show a seam against the painted
parts beside them.

**Rim light** (v0.10.29, later; keys.ini `rim_light = off | soft | strong`, soft by default; Settings > Options "Rim light",
Settings > Debug with its count; `PS2_RIM_LIGHT=0|1|2` without a window): the characters' edges lit by the room from behind and
the side, as modern games separate a figure from the background. Done in the same pass as the softer light, on the batches that
matched the game's colours, so it reaches the characters only. What it needs is the view's direction in the lights' space, and
both programs carry it: the matrix that takes a vertex to the screen keeps the depth (clip w) in its w column, a unit vector
along the camera's view. The skinned program holds the camera's at **52-55** (in the palette's space, as its lights at 68-70);
the rigid program holds the object's own at **48-51** (the camera's again at 52-55, the object's matrix at 44-47 and the view at
56-59). Checked per batch: the vector is a unit one, and for a rigid piece the angles between it and the object's lights (72-74)
are the angles between the camera's and the room's lights (68-70), true only when both are one view turned into the object's
space. Each vertex gets `(1 - n.v)^3` (n its normal, v towards the camera) times the ambient plus every light that comes from
behind or the side (`max(0, (L.F + 0.5) / 1.5)^2`, F the view's direction), times the material and the vertex's intensity, at
0.4 (soft) or 0.75 (strong). Measured in the relief center at 2x: the pixels changed lie inside the hero (none in the room),
up to 94 of 765 (soft) at his outline; the head's and hair's edges too.

**Wet sheen** (v0.10.29, later; keys.ini `wet_sheen = on | off`, on; Settings > Picture "Wet sheen" beside the wet look; Settings >
Debug with its count; `PS2_WET_SHEEN=0|1` without a window): the player's clothes glisten as they get wet. In the same pass, on the
player's skinned batches only, each of the room's lights adds a highlight (Blinn: the normal against the direction half-way
between the light and the camera, to the 12th power, only where that light reaches), as strong as the wet look's eased wetness
(1.4 x the light's colour when soaked). The vertex colour multiplies the texture on the GS, so the highlight brightens the cloth's
own colour, up to twice it. Which batches are the player's: the skinned program keeps the **character's place** at data **1**
(x, y, z, 1: the palette's matrices are the skin matrices minus it), and a batch is his when that place is within 0.75 m of his
first bone across the floor and its palette's first matrix is one of his bones' skin rotations (to 0.05). Measured in the relief
center: 43 % of the lit skinned batches there are his, the pixels changed lie inside him only (his lit side: the jacket's
shoulder and sleeve, the jeans). Tried first and dropped: the player's model file (character +0x110) as a range: the calls into
it draw none of the lit batches (his clothes are drawn from elsewhere), and his worn things hold no model pointer. None of his
pieces is drawn by the rigid program.

**The piece marks travel with the data** (v0.10.29, later): with a window, VIF1's data is run on the vector thread, later than
the DMA that marked it; the mark (a character's piece) now goes with the data in the render ring, is taken at the program's
MSCAL (and kept with a program held back until its UNPACKs are done), and is what the light pass reads at the kicks. A program
VU0 starts has none. Checked: 13.4 % of the lit batches rigid, the same with and without a window.

A per-pixel light would need the normals carried to the GS rasterizer: a bigger change.

## What is shared

**Characters of the same model share one copy of the vertex data** (the banquet hall: four guests on one file at 0x194F460,
four on another). The hero's model (0x10CC400, 6 pieces, 328 vertices) is his alone. The game finds a character's pieces
through the file's own table (file +0x1B0 on the guests' file: absolute addresses of the piece headers) from the character's
+0x110; the draw packets are made each frame (in the scratchpad, sent on by DMA: a write watch on them sees nothing).

A piece's draw in the VIF1 chain (traced with `PS2_TRACE_DMA1=2`, the banquet hall, frame 8104):

```
cnt  qwc 9    00000002 00000007 0 0          the palette: its size (2), then 2 matrices of 4 quadwords
              3F7D641C BB0097E2 3E11CE89 0   (rows 0-2: rotation, row 3: translation, w 1)
              ...
call qwc 0 -> 0x01951990                     the piece in the model file (its header + 0x30)
  ret qwc 95                                 the piece's vertex stream, back to the packet
```

**A palette matrix is the bone's skin matrix (inverse bind x world) with the character's place taken off its translation**:
for guest 38's bone 6, the rotation matches the packet's to the last digit and the translation is `IB x W`'s minus the root's
(11.9218 - 11.9154 = 0.0064, the packet's x). So the rotation alone tells which character a palette was made for, even when four
share the file: what v0.10.26's soft regions use.

## Soft regions (v0.10.26)

`soft_step` (runtime/src/system.cpp) runs once a frame when the player's first bone is built (host call 202, head_follow_call),
for each character within 20 m:

- **The model is read once** (again when its file or model changes): its pieces (headers `0x58, 0, 4`, then the ret tag and
  `UNPACK 0x6C028000`), each vertex's place in bind space and its weights on the chest and the head (rigid records: all on the
  palette's first bone), the height (the lowest vertex), and a **signature**: a hash of every piece's header, length, first
  batch's vertex count and position scale (one mesh in several sizes gives several signatures). The log line
  (`PS2_SOFT_LOG=1`, or Settings > Debug) names it: `[soft] character 17109A0 model AD8990: 1783 vertices, 1.58 m, chest front:
  sternum 0.083 sides 0.088 (lobes 0.005), a bust, signature 960483D4F1220964`.
- **Who the character is** (v0.10.27): the game's names table (docs/CHARACTERS.md, `PS2_SOFT_NAMES`) decides first. A minor
  (Paige Meyer, 16; her classmate Emily Rose; every Student and Kid; two whose ages the game leaves open) never gets a bust: not by
  shape, list or test. An adult woman by the game's label (Woman, Waitress, Female Customer, Old Lady, Information Clerk) or name
  (Stephanie, Amber, Kelly) gets one, whatever her model's size (the waitresses' meshes measure 1.40 m). A man or a crowd label
  only by hand. Characters with no entry (some never speak) fall back to the rules below.
- **A bust** where the chest's front, in a band from 14 cm above the chest bone to 8 cm below, stands out at the sides
  (|x| 5-12 cm) 3 cm or more beyond the middle (|x| < 2.5 cm): two lobes. Measured on the models seen: the banquet hall's
  48-bone woman 8.1 cm; every other model between -2.2 and +1.5 cm, women in jackets included (these meshes are flat there), so
  **a list** adds the rest: built in (the green-suited receptionist of scene 21, 960483D4F1220964) and `soft_models.txt`
  (PS2_SOFT_MODELS, or next to the states: Settings > Debug > "give the nearest character's model a bust" adds or takes away a
  signature). **Adults only**: no bust on a model under 1.5 m, listed or not (heights seen: 1.37-1.93 m). Each side's centre is
  the mean of its front-most vertices; the region an egg of 8.5 cm around it, half that upward (a collar, a bow or a badge above
  stays put), each vertex's share its chest weight times a smooth fall-off, the fullest made 1.
- **Hair**: the head's vertices (weight 0.9 or more) 6 cm or more below the head joint and 7 cm or more behind it, at least 4 of
  them, their share growing with the depth below. None of the models seen so far has hair cut that way.
- **The spring** (per region, in the bone's bind space): the region's centre is carried into the world by the bone's skin matrix
  each frame; the game steps its animation at 30 a second or less, so a frame where the bone did not move is not a stop: the
  speed is taken over the time since the last move, the acceleration from two speeds, smoothed, not taken for the first 10 moves
  (a state loaded, a model read) or across a jump faster than 10 m/s (a cut). The acceleration, turned into the bind axes, pushes
  the spring the other way: bust 2.5 Hz (stiffness 250, damping 8, a push of half the acceleration, 2.5 cm at most); hair 1.3 Hz
  (70, 5, 0.8, 6 cm). A walk's footfalls swing a bust by 1-2 cm; standing, it rests (the picture is the same as with them off,
  checked to the pixel in scene 21).
- **The game's memory is never written.** Each soft character has two copies of its model file in a window of host memory (guest
  addresses 0x0A000000-0x0BFFFFFF, read only by the DMA: dmac.cpp's `source`); each frame the pieces that hold a region are copied
  from the game's file into the copy not being shown, the region's vertices moved in it, and it becomes the shown one. In VIF1's
  chain a call into a file with copies (`soft_call`) goes to the copy of the character whose bones made the palette before it
  (the palette's first matrix against each user's skin rotation of that bone, closer than 0.02, else the game's file); pieces with
  no region stay on the game's file. Checked in the banquet hall: one of four guests on a shared file given a bust, 42,613 calls
  into the file in 5 s told apart, 10,621 (a quarter) sent to his copy, the other three unchanged. Cost: 0.13 ms a frame for 4
  soft characters; 1.3 MB of copies.

Switches: with Body language (off: everyone as made); `PS2_SOFT=0` off; Settings > Debug (docs/DEBUG.md).

## Pieces with shapes (v0.10.66)

A second kind of piece, in heads and in some hair and hats: header `0x6C, 0, 4, counts`; +0x10 eight bone numbers; +0x30 eight channels
(-1 the shape at rest, then 0, 1, 2...); +0x50 eight weights (1, 0, 0...: as made); +0x70 the number of shapes; +0x90 the ret tag, then batches
as the other pieces'. A vertex: for each shape a place and a normal (as v0 and v1 above, each with its own scale), then the texture's place,
then, for more than one bone, the weights. The packet before the call: `UNPACK V4-32 x2` to 0x5C, the weights.
