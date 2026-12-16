# Texture packs

Since v0.10.28 the PC port replaces the game's textures with pictures from packs, at the game's size or 2, 4 or 8 times
larger.

## Where they go

`textures\` next to RawDangerPC.exe. Each folder in it with a `textures_index.tsv` is a pack. Packs are read in name order, after
the port's own pictures (the key prompts in the game's font, the Japanese look's pictures, the Options sheet), which keep their
place. A folder whose name starts with `-` or `_` is left out (an easy way to turn one pack off).

## Making one

1. **Settings > Debug > Dump the textures the game draws.** Play the places you want to change: each texture the game draws
   is written once to `texture_dump\` as `<key>.png`, listed in `texture_dump\textures_index.tsv`.
2. Copy the pictures you want into a folder and edit them. Keep the file names. A larger picture must be exactly 2, 4 or 8
   times the width and the height (the engine says nothing and uses the game's own picture otherwise; `rd.py texpack check`
   tells). PNG, 8 bits per channel, not interlaced.
3. `rd.py texpack make texture_dump EDITED textures\MyPack` copies them and writes the pack's index. `x2`, `x4` or `x8` at the
   end enlarges the pictures still at the game's size (Lanczos), a start for a high-resolution pack.
4. **Settings > Debug > Texture packs: read the folder again**, or start the game again.

`rd.py texpack list textures` shows the packs in the order the engine reads them.

## How the engine uses them

- A pack's picture is used whatever its file date and size (unlike a dumped picture, which counts only once it was changed).
- **Streaming:** a pack's picture is decoded in a thread as soon as the game uploads the texture, so drawing never waits for a
  PNG. Until it is ready (usually the same frame or the next), the game's own picture is drawn.
- The pictures share 112 MB of the graphics card's memory (`[gpu] texture overrides: N MB` in the log when the card allows
  less). When it is full, it is emptied and the pictures in use load again.
- Packs on or off: **Settings > Debug > Texture packs**, or the game's **Options > Texture packs** row once a pack is there
  (kept in keys.ini, `texture_packs = on`).

## What a pack cannot do

A pack changes pictures only. The game lights its world the PS2's way: colours per vertex, worked out by the vector unit
programs, with no per-pixel lighting. Normal, specular or roughness maps have nothing to plug into, so "new shading" would
mean writing a new lighting stage for every model; it is not part of texture packs.

## For the engine

`PS2_TEX_PACKS=<folder>`, `PS2_TEX_DUMP_DIR=<folder>` (the Debug dump), `PS2_TEX_PACKS_ON=0`; `PS2_TEX_DUMP=<folder>` still
dumps from the start. Code: `runtime/src/gs/gpu/gpu.cpp` (`load_tex_packs`, `stream_tex`, `apply_tex_requests`), the switches in
`include/ps2/video.hpp` (`set_texture_packs`, `reload_textures`, `set_texture_dump`, `texture_counts`).
