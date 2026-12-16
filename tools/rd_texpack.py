#!/usr/bin/env python3
"""
rd_texpack.py - texture packs for the PC port (v0.10.28).

The engine replaces any texture the game draws with a picture from a pack. A pack is a folder in textures\\ (next to
RawDangerPC.exe; the launcher hands it to the game as PS2_TEX_PACKS) holding PNG files and a textures_index.tsv that
names, per line, the texture's key, its size in the game, and the file. The picture may be the same size or 2, 4 or 8
times larger (high resolution). Packs are read in name order; a folder whose name starts with '-' or '_' is left out.
Settings > Debug turns the packs on or off, reads the folder again, and dumps the textures the game draws.

How to make one:
  1. Settings > Debug > "Dump the textures the game draws": play the places you want; every texture lands once in
     texture_dump\\ as <key>.png, listed in texture_dump\\textures_index.tsv.
  2. Copy the PNGs you want to change into a folder and edit them (keep the file names; a larger picture must keep the
     shape: 2, 4 or 8 times the width and the height).
  3. rd.py texpack make texture_dump EDITED textures\\MyPack
  4. Settings > Debug > "Texture packs: read the folder again" (or start the game again).

  rd_texpack.py make DUMP EDITED PACK [x2|x4|x8]
      copies every PNG of EDITED whose name holds a dumped key into PACK and writes PACK\\textures_index.tsv. With x2 /
      x4 / x8, pictures still at the game's size are enlarged that much (Lanczos; a start for a high-resolution pack).
  rd_texpack.py check PACK
      reads a pack's index and tells what the engine will use and what it will skip.
  rd_texpack.py list TEXTURES
      the packs in a textures folder, in the order the engine reads them.

Texture packs change pictures only. The game's lighting is the PS2's (vertex colours, no per-pixel shading), so normal
or specular maps have nothing to plug into; a pack cannot add new shading.
"""
from __future__ import annotations

import os
import re
import shutil
import struct
import sys

KEY = re.compile(r"([0-9a-fA-F]{16})")
SCALES = (1, 2, 4, 8)


def png_size(path):
    with open(path, "rb") as f:
        head = f.read(24)
    if head[:8] != b"\x89PNG\r\n\x1a\n" or head[12:16] != b"IHDR":
        return None
    return struct.unpack(">II", head[16:24])


def png_ok(path):
    """The engine's PNG reader takes 8 bits per channel, not interlaced (it says why when not)."""
    with open(path, "rb") as f:
        head = f.read(33)
    if len(head) < 29:
        return "not a PNG"
    depth, colour, interlace = head[24], head[25], head[28]
    if depth != 8:
        return f"{depth} bits per channel (8 needed)"
    if interlace:
        return "interlaced (save it without interlacing)"
    if colour not in (0, 2, 3, 4, 6):
        return "unknown colour type"
    return None


def read_index(folder):
    """{key: (w, h, file)} of a textures_index.tsv."""
    out = {}
    path = os.path.join(folder, "textures_index.tsv")
    if not os.path.exists(path):
        return out
    for line in open(path, encoding="utf-8", errors="replace"):
        if not line.strip() or line.startswith("#"):
            continue
        parts = line.rstrip("\r\n").split("\t")
        if len(parts) < 6:
            continue
        try:
            out[parts[0].lower()] = (int(parts[1]), int(parts[2]), parts[5])
        except ValueError:
            continue
    return out


def scale_of(size, orig):
    w, h = size
    for s in SCALES:
        if (w, h) == (orig[0] * s, orig[1] * s):
            return s
    return None


def cmd_make(dump, edited, pack, upscale=1):
    index = read_index(dump)
    if not index:
        sys.exit(f"{dump}: no textures_index.tsv (turn on Settings > Debug > Dump the textures the game draws, and play)")
    os.makedirs(pack, exist_ok=True)
    lines, skipped, enlarged = [], [], 0
    for root, _, files in os.walk(edited):
        for name in sorted(files):
            if not name.lower().endswith(".png"):
                continue
            m = KEY.search(name)
            src = os.path.join(root, name)
            if not m or m.group(1).lower() not in index:
                skipped.append((name, "no dumped key in the name"))
                continue
            key = m.group(1).lower()
            w, h, _ = index[key]
            size = png_size(src)
            bad = png_ok(src) if size else "not a PNG"
            if bad:
                skipped.append((name, bad))
                continue
            s = scale_of(size, (w, h))
            if s is None:
                skipped.append((name, f"{size[0]}x{size[1]}: not 1, 2, 4 or 8 times {w}x{h}"))
                continue
            dst_name = f"{key}.png"
            dst = os.path.join(pack, dst_name)
            if s == 1 and upscale > 1:
                from PIL import Image
                im = Image.open(src).convert("RGBA")
                im.resize((w * upscale, h * upscale), Image.LANCZOS).save(dst)
                enlarged += 1
            elif os.path.abspath(src) != os.path.abspath(dst):
                shutil.copyfile(src, dst)
            lines.append(f"{key}\t{w}\t{h}\t0\t0\t{dst_name}")
    with open(os.path.join(pack, "textures_index.tsv"), "w", encoding="utf-8", newline="\n") as f:
        f.write("# key_hex\twidth\theight\tmtime_ns\tsize_bytes\trel_path  (a pack: date and size are not compared)\n")
        f.write("\n".join(lines) + ("\n" if lines else ""))
    print(f"{len(lines)} pictures in {pack}" + (f" ({enlarged} enlarged x{upscale})" if enlarged else ""))
    for name, why in skipped[:40]:
        print(f"  skipped {name}: {why}")
    if len(skipped) > 40:
        print(f"  ... and {len(skipped) - 40} more skipped")
    return 0 if lines else 1


def cmd_check(pack):
    index = read_index(pack)
    if not index:
        sys.exit(f"{pack}: no textures_index.tsv")
    used, problems = 0, []
    for key, (w, h, rel) in sorted(index.items()):
        path = os.path.join(pack, rel)
        if not os.path.exists(path):
            problems.append(f"{key}: {rel} is missing")
            continue
        size = png_size(path)
        bad = png_ok(path) if size else "not a PNG"
        if bad:
            problems.append(f"{key}: {rel}: {bad}")
            continue
        if scale_of(size, (w, h)) is None:
            problems.append(f"{key}: {rel} is {size[0]}x{size[1]}, not 1, 2, 4 or 8 times {w}x{h} (the game's own picture is used)")
            continue
        used += 1
    print(f"{pack}: {used} of {len(index)} pictures will be used")
    for p in problems:
        print("  " + p)
    return 0 if not problems else 1


def cmd_list(textures):
    if not os.path.isdir(textures):
        sys.exit(f"{textures}: no such folder")
    for name in sorted(os.listdir(textures)):
        d = os.path.join(textures, name)
        if not os.path.isdir(d):
            continue
        n = len(read_index(d))
        state = "left out (name starts with - or _)" if name[:1] in "-_." else (f"{n} pictures" if n else "no textures_index.tsv: not a pack")
        print(f"  {name}: {state}")
    return 0


def main(argv):
    if len(argv) >= 4 and argv[0] == "make":
        up = 1
        if len(argv) >= 5:
            if argv[4].lower() not in ("x2", "x4", "x8"):
                sys.exit("the enlargement is x2, x4 or x8")
            up = int(argv[4][1:])
        return cmd_make(argv[1], argv[2], argv[3], up)
    if len(argv) == 2 and argv[0] == "check":
        return cmd_check(argv[1])
    if len(argv) == 2 and argv[0] == "list":
        return cmd_list(argv[1])
    sys.exit(__doc__)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
