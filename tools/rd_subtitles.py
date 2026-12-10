#!/usr/bin/env python3
"""Japanese subtitles for the Enhanced Edition (v0.10.15).

Every voiced line of Raw Danger has a record in its map's program (OVERLAY\\DISC\\Mx_xx_xx.BIN on both discs): the line's name
(MES_aa_bb_cc_nnn_EVE, HY_..., 32 bytes) and then its text. The US records hold the English text, the Japanese ones the
Japanese text (Shift-JIS) under the same names. This tool pairs them by name and writes, for the engine:

  subtitles_jp.bin   "RDSUBJP1", then the glyphs and the lines (below)

The glyphs come from the Japanese disc's own font (FONT\\FONTALL.TBL / .DAT: 3,481 glyphs of 24 x 24 pixels, 2 bits a pixel,
after a 32-byte header; the table maps a Shift-JIS code to a glyph), only those the lines use, so the subtitles are drawn in
the game's Japanese lettering. Nothing of the discs is shipped: the file is made from the player's discs when the Enhanced
Edition is built.

File layout (little endian):
  8   magic "RDSUBJP1"
  4   glyph count G, then G times: 4 codepoint (Unicode), 1 advance (pixels), 576 alpha (24 x 24, 0-255, row by row)
  4   line count L, then L times: 2 name length, name (ASCII), 2 text length, text (UTF-8, "\\n" is a line break)

  python tools/rd_subtitles.py make --us US.iso --jp JP.iso --out FOLDER
  python tools/rd_subtitles.py show FOLDER\\subtitles_jp.bin NAME      (a line, and a PNG of it drawn: FOLDER\\NAME.png)
"""
import argparse
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rd_jp_overrides import Iso, root, SECTOR  # noqa: E402

NAME_RE = re.compile(rb"((?:MES|HY|H|HNY|Han)_[A-Za-z0-9_]{2,27})\x00")
CELL = 24


def read_file(iso, ents, de, name):
    off, size = ents[name]
    iso.f.seek(de * SECTOR + off)
    return iso.f.read(size)


IDENT = re.compile(rb"[A-Za-z0-9_.%\\]+")


def texty(t):
    """a line someone says (English or Shift-JIS), not a name, a file or a format"""
    if len(t) < 2 or IDENT.fullmatch(t) or b"%" in t:
        return False
    return any(c >= 0x80 for c in t) or b" " in t or t.endswith((b".", b"!", b"?", b"\xe2\x80\xa6"))


def strings(data):
    """the 4-byte aligned strings of a map program's data, in order: (offset, bytes)"""
    out, at, n = [], 0, len(data)
    while at < n:
        if data[at] == 0:
            at += 4
            continue
        end = data.find(b"\x00", at)
        if end < 0:
            break
        out.append((at, data[at:end]))
        at = (end + 4) & ~3
    return out


def records(data):
    """name -> text bytes, for the message records of one map program: a line's name (MES_aa_bb_cc_nnn_EVE...) and, next to it
    in the program's strings, the text said: the string just before the name (the scripts' message tables pair them that way:
    +0xC the text, +0x10 the voice's name, after a 0x0100FFFF word), the one after it where there is none before"""
    out = {}
    s = strings(data)
    for i, (at, t) in enumerate(s):
        m = NAME_RE.fullmatch(t + b"\x00")
        if not m:
            continue
        name = m.group(1).decode("ascii")
        nxt = s[i + 1][1] if i + 1 < len(s) and s[i + 1][0] - (at + len(t)) < 32 else b""
        prv = s[i - 1][1] if i > 0 and at - (s[i - 1][0] + len(s[i - 1][1])) < 32 else b""
        if texty(prv) and not NAME_RE.fullmatch(prv + b"\x00"):
            out.setdefault(name, prv)
        elif texty(nxt):
            out.setdefault(name, nxt)
    return out


def all_records(iso):
    ents, de = root(iso)
    out = {}
    for name in sorted(ents):
        if name.startswith("OVERLAY\\") and name.upper().endswith(".BIN"):
            for k, v in records(read_file(iso, ents, de, name)).items():
                out.setdefault(k, v)
    return out


def sjis_index(code):
    lead, trail = code >> 8, code & 0xFF
    row = lead - 0x81 if lead < 0xA0 else lead - 0xC1
    return 256 + row * 188 + trail - 0x40 - (1 if trail > 0x7F else 0)


def font(iso):
    ents, de = root(iso)
    table = read_file(iso, ents, de, "FONT\\FONTALL.TBL")
    data = read_file(iso, ents, de, "FONT\\FONTALL.DAT")
    index = struct.unpack_from("<%dH" % (len(table) // 2), table)

    def glyph_of(ch):
        raw = ch.encode("cp932", errors="strict")
        idx = raw[0] if len(raw) == 1 else sjis_index(int.from_bytes(raw, "big"))
        if idx >= len(index) or index[idx] == 0xFFFF:
            return None
        g = index[idx]
        b = data[32 + g * 144:32 + g * 144 + 144]
        if len(b) < 144:
            return None
        alpha = bytearray()
        for byte in b:
            for k in range(4):
                alpha.append(((byte >> (2 * k)) & 3) * 85)
        return bytes(alpha)
    return glyph_of


def advance(ch, alpha):
    if ord(ch) >= 0x3000 or ord(ch) >= 0xFF00:
        return CELL
    cols = [x for x in range(CELL) if any(alpha[y * CELL + x] for y in range(CELL))]
    return (max(cols) + 3) if cols else 10   # a half-width letter: its ink and a little air; the space 10


def make(us_path, jp_path, out):
    us, jp = Iso(us_path), Iso(jp_path)
    us_lines, jp_lines = all_records(us), all_records(jp)
    pairs = {}
    for name, text in jp_lines.items():
        if name not in us_lines:
            continue   # a line the US script has no place for
        try:
            pairs[name] = text.decode("cp932")
        except UnicodeDecodeError:
            continue
    glyph_of = font(jp)
    chars = sorted({c for t in pairs.values() for c in t if c != "\n"} | {" "})
    glyphs = []
    missing = set()
    for c in chars:
        try:
            a = glyph_of(c)
        except UnicodeEncodeError:
            a = None
        if a is None:
            missing.add(c)
            continue
        glyphs.append((c, advance(c, a), a))
    os.makedirs(out, exist_ok=True)
    blob = bytearray(b"RDSUBJP1")
    blob += struct.pack("<I", len(glyphs))
    for c, adv, a in glyphs:
        blob += struct.pack("<IB", ord(c), adv) + a
    blob += struct.pack("<I", len(pairs))
    for name in sorted(pairs):
        n, t = name.encode("ascii"), pairs[name].encode("utf-8")
        blob += struct.pack("<H", len(n)) + n + struct.pack("<H", len(t)) + t
    path = os.path.join(out, "subtitles_jp.bin")
    with open(path, "wb") as f:
        f.write(blob)
    print("subtitles_jp.bin: %d lines (of %d US and %d Japanese records), %d glyphs%s"
          % (len(pairs), len(us_lines), len(jp_lines), len(glyphs),
             (", %d characters with no glyph: %s" % (len(missing), "".join(sorted(missing))[:40])) if missing else ""))
    return 0


def load(path):
    d = open(path, "rb").read()
    assert d[:8] == b"RDSUBJP1", "not a subtitles file"
    at = 8
    (g,) = struct.unpack_from("<I", d, at)
    at += 4
    glyphs = {}
    for _ in range(g):
        cp, adv = struct.unpack_from("<IB", d, at)
        glyphs[chr(cp)] = (adv, d[at + 5:at + 5 + CELL * CELL])
        at += 5 + CELL * CELL
    (n,) = struct.unpack_from("<I", d, at)
    at += 4
    lines = {}
    for _ in range(n):
        (ln,) = struct.unpack_from("<H", d, at)
        name = d[at + 2:at + 2 + ln].decode("ascii")
        at += 2 + ln
        (lt,) = struct.unpack_from("<H", d, at)
        lines[name] = d[at + 2:at + 2 + lt].decode("utf-8")
        at += 2 + lt
    return glyphs, lines


def show(path, name):
    glyphs, lines = load(path)
    text = lines.get(name)
    if text is None:
        print("no line named", name)
        return 1
    print(text)
    try:
        from PIL import Image
    except ImportError:
        return 0
    rows = text.split("\n")
    width = max(sum(glyphs.get(c, (CELL, None))[0] for c in r) for r in rows)
    im = Image.new("L", (max(1, width), CELL * len(rows)))
    for y, r in enumerate(rows):
        x = 0
        for c in r:
            adv, a = glyphs.get(c, (CELL, None))
            if a:
                g = Image.frombytes("L", (CELL, CELL), a)
                im.paste(g, (x, y * CELL), g)
            x += adv
    im.save(os.path.join(os.path.dirname(path), name + ".png"))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    mk = sub.add_parser("make")
    mk.add_argument("--us", required=True)
    mk.add_argument("--jp", required=True)
    mk.add_argument("--out", required=True)
    sh = sub.add_parser("show")
    sh.add_argument("file")
    sh.add_argument("name")
    a = ap.parse_args()
    return make(a.us, a.jp, a.out) if a.cmd == "make" else show(a.file, a.name)


if __name__ == "__main__":
    sys.exit(main())
