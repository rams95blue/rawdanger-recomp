# Character models: how Raw Danger skins them (decomp notes)

Found in v0.10.25 work, from memory dumps of the reception scene (the hero, model 0xACB790) and the code at 0x323C00-0x323FB0.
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

The vertex data the ref points to (e.g. 0x010D3290) is in the model file, sent as it is every frame: a VIF stream (STCYCL,
UNPACK V4-16 0x6D...) of records with 16-bit positions in the model's space, then 4.12 fixed-point weights (0x1000 = 1.0) and
the texture place. A vertex names its matrix in the piece's palette (0 ... 5).

## What this allows (planned)

The game does not keep a copy of the vertices: moving a vertex's 16-bit position in the file's data moves it on screen from the
next frame, under the same skinning. A soft region (a centre and a radius in one bone's bind space, a mass, a stiffness, a damping)
can then move its vertices each frame by a spring's offset, faded to nothing at its edge: soft tissue, a coat's front, the hair
in the heads' mesh. Still to learn: the full record of the V4-16 stream (which half-words are the position, which the matrix
index), whether characters of the same model share one copy of the data (then they would move together), and where the file's
data is loaded (character +0x110).
