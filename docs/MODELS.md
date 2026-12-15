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

## What is shared

**Characters of the same model share one copy of the vertex data** (the banquet hall: four guests on one file at 0x194F460,
four on another). Moving a vertex moves it on all of them. The hero's model (0x10CC400, 6 pieces, 328 vertices) is his alone.

## Soft regions: where this stands

Moving vertices after the bones are built works for a model drawn once. For shared models each character needs its own copy
of the vertex data (the packet's ref pointed at a copy), which is the next step. The meshes are low-poly (the hero's chest
band: 14 vertices; NPCs' 50-350), so a soft region moves a handful of vertices; telling a body shape from the geometry alone
(a woman's chest from a jacket's lapels) proved unreliable on these meshes: which models get which regions will be a list
(by model), not a guess.
