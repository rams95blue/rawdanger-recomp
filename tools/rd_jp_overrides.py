#!/usr/bin/env python3
"""rd_jp_overrides.py - the Japanese look for the pictures inside the game's other files (maps, characters, models).

  python tools/rd_jp_overrides.py make --us US.iso --jp JP.iso --out FOLDER
  python tools/rd_jp_overrides.py selftest

The Enhanced Edition's "Japanese faces" switch swaps the 151 TEX\\*.TM2 files the US release redrew (rd_hybrid.py). But many
characters (people in the maps, some of the cast) keep their pictures inside bigger files - AREAxx\\*.DAT, MOTCMN\\*.DAT and the
like - which also hold the maps and models made for each release's own program, so they cannot be swapped whole.

This compares every file both discs have under the same name, picture by picture (the TIM2 pictures in order); where a picture
has the same size on both but other pixels or other colours, the Japanese one is written as a texture override of the US one
(the engine knows a picture by the key of its pixels, as gpu.cpp's content_key computes it):

  FOLDER\\jp\\<key>.png          the Japanese picture, at the size the game draws it (a power of two each way)
  FOLDER\\jp_index.tsv           its lines for textures_index.tsv (the launcher adds them while the Japanese faces are on)

v0.10.61: the pictures of a map are matched by look (match_file), not only place by place: a US picture the Japanese file still
has (anywhere) is unchanged; the others go to the Japanese pictures the US file lacks, at the same place or up to three on (the
8 maps with a picture more or less), then anywhere in the file (AREA04\\M4_03_00 keeps part of its pictures in another order),
the most alike first. Another kind (4-bit for 8-bit: 174 signs) or size is fine: the Japanese picture is drawn at the US size.
A face listed in tools\\jp_textures.txt also goes where the character select screen draws the very same picture.

v0.10.13: only the maps and the shared motions (AREAxx\\, MOTCMN\\) are compared. The menus, the documents, the title and the
other screens (IMENU\\, OPTION\\, CHARSEL\\, RELATE\\, TTBL\\, MEMORIES\\ ...), and in the maps the map screens
(ATL_*) and the item pictures (*_Inn.DAT), have the US program's English words and layout drawn
on them: their Japanese pictures made the in-game menu's tabs Japanese and overlapping, and its letters (WEIGHT, the item names)
boxes. A list made before is pruned the same way:

  python tools/rd_jp_overrides.py prune --iso HYBRID.iso --index FOLDER\\jp_index.tsv

takes out every key that is a picture of those screens on the disc (only the US pictures are needed: the keys are theirs), and
writes FOLDER\\jp_index.v2 (the launcher prunes a list without it at the next start).
"""
import argparse, os, re, struct, sys, zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rd_hybrid import Iso, SECTOR, FAT_HDR, unswizzle8  # noqa: E402
from rd_prompts import content_key, png  # noqa: E402


def root(iso):
    """{name: (offset in ROOT.DAT, size)}, and ROOT.DAT's first sector"""
    fe, fs, _ = iso.find("/ROOT.FAT")
    de, ds, _ = iso.find("/ROOT.DAT")
    fat = iso.bytes(fe, fs)
    n = struct.unpack_from("<I", fat, 4)[0]
    first, names_at = struct.unpack_from("<II", fat, FAT_HDR - 12)
    out = {}
    for i in range(n):
        off, size, no = struct.unpack_from("<III", fat, first + 12 * i)
        at = no if no >= names_at else names_at + no
        out[fat[at:fat.index(b"\0", at)].decode("latin-1").upper()] = (off, size)
    return out, de


def tims(d):
    """(position, header fields, pixels, palette) of each TIM2 picture in a file, in order"""
    out, i = [], 0
    while True:
        i = d.find(b"TIM2", i)
        if i < 0 or i + 64 > len(d):
            return out
        tot, clsz, imsz, hdr, clc, fmt, mip, cltype, imtype, w, h = struct.unpack_from("<IIIHHBBBBHH", d, i + 16)
        if 0 < w <= 1024 and 0 < h <= 1024 and 0 < tot <= len(d) - i - 16 and hdr >= 48:
            pix = d[i + 16 + hdr:i + 16 + hdr + imsz]
            pal = d[i + 16 + hdr + imsz:i + 16 + hdr + imsz + clsz]
            out.append((i, (w, h, imtype, cltype, clc), pix, pal))
            i += 16 + tot
        else:
            i += 4


def colour(v, bits):
    if bits == 16:
        r, g, b, a = (v & 31) << 3, ((v >> 5) & 31) << 3, ((v >> 10) & 31) << 3, 255 if v & 0x8000 else 0
        return r, g, b, a
    if bits == 24:
        return v & 255, (v >> 8) & 255, (v >> 16) & 255, 255
    return v & 255, (v >> 8) & 255, (v >> 16) & 255, min(255, ((v >> 24) & 255) * 2)


def decode(head, pix, pal):
    """RGBA rows of a TIM2 picture (4/8-bit with a palette, 16/24/32-bit direct), or None for kinds not handled"""
    w, h, imtype, cltype, clc = head
    cbits = {1: 16, 2: 24, 3: 32}.get(cltype & 0x3F, 32)
    palette = []
    if imtype in (4, 5):
        step = cbits // 8
        palette = [colour(int.from_bytes(pal[k * step:k * step + step], "little"), cbits) for k in range(len(pal) // step)]
        if imtype == 5 and len(palette) == 256 and not (cltype & 0x80):
            # the GS stores 256-colour palettes in blocks of 8: entries 8-15 and 16-23 of each 32 are swapped
            fixed = list(palette)
            for k in range(256):
                b = k & 0x18
                j = (k & ~0x18) | (0x10 if b == 0x08 else 0x08 if b == 0x10 else b)
                fixed[k] = palette[j]
            palette = fixed
    rows = []
    for y in range(h):
        row = []
        for x in range(w):
            k = y * w + x
            if imtype == 4:
                b = pix[k >> 1] if (k >> 1) < len(pix) else 0
                c = palette[(b >> 4) if k & 1 else (b & 15)] if palette else (0, 0, 0, 0)
            elif imtype == 5:
                c = palette[pix[k]] if k < len(pix) and pix[k] < len(palette) else (0, 0, 0, 0)
            elif imtype == 1:
                c = colour(int.from_bytes(pix[k * 2:k * 2 + 2], "little"), 16)
            elif imtype == 2:
                c = colour(int.from_bytes(pix[k * 3:k * 3 + 3], "little"), 24)
            elif imtype == 3:
                c = colour(int.from_bytes(pix[k * 4:k * 4 + 4], "little"), 32)
            else:
                return None
            row.append(c)
        rows.append(row)
    return rows


def pow2(n):
    p = 1
    while p < n:
        p *= 2
    return p


def write_png(path, rows, w, h):
    tw, th = pow2(w), pow2(h)
    raw = bytearray()
    for y in range(th):
        raw += b"\0"
        if y < h:
            for (r, g, b, a) in rows[y]:
                raw += bytes((r, g, b, a))
            raw += bytes(4 * (tw - w))
        else:
            raw += bytes(4 * tw)
    png(path, tw, th, bytes(raw))
    return tw, th


# the files whose pictures can take the Japanese look: the maps and the motions shared by all (characters inside them)
LOOK_DIRS = ("AREA", "MOTCMN")


def has_look(name):
    if "\\" not in name or not name.split("\\")[0].startswith(LOOK_DIRS):
        return False
    base = name.split("\\")[-1]
    return not base.startswith("ATL_") and not re.search(r"_I\d\d\.DAT$", base)


def unsafe_keys(iso, split=False):
    """The keys an override must not have, from every picture of the disc: the pictures of the menus and other screens
    (has_look), and the keys shared by pictures that differ (other pixels with the same key: the engine's key samples 64
    places; or the same pixels with another palette, as the crowd's clothes in other colours): an override there would
    put its picture on the others too (v0.10.13: the noise on clothes, the Japanese words on English screens)."""
    ents, de = root(iso)
    seen, bad, clash = {}, set(), set()
    for name in sorted(ents):
        off, size = ents[name]
        if size > 16 << 20:
            continue
        iso.f.seek(de * SECTOR + off)
        d = iso.f.read(size)
        if b"TIM2" not in d:
            continue
        look = name.startswith("TEX\\") or has_look(name)
        for (_, _, pix, pal) in tims(d):
            key = content_key(pix)
            if not look:
                bad.add(key)
            what = (zlib.crc32(pix), len(pix), zlib.crc32(pal))
            if seen.setdefault(key, what) != what:
                clash.add(key)
    # split (v0.10.61): the keys of the screens' pictures apart from the keys shared by pictures that differ. A face the US models
    # draw is also on the character select screen, as the very same picture (CHARSEL.DAT pictures 26, 28 and 30 are TEX\22013,
    # 22025 and 22123): the Japanese head may go there too, a face has no words
    if split:
        return bad - clash, clash
    return bad | clash


def prune(iso_path, index):
    bad = {"%016x" % k for k in unsafe_keys(Iso(iso_path))}
    lines = open(index, encoding="utf-8").read().splitlines(True)
    kept = [l for l in lines if l.split("\t", 1)[0].strip().lower() not in bad]
    with open(index, "w", newline="\n", encoding="utf-8") as f:
        f.writelines(kept)
    with open(os.path.splitext(index)[0] + ".v2", "w") as f:
        f.write("pruned: %d of %d lines were pictures of the menus and other screens, or keys shared by other pictures\n" % (len(lines) - len(kept), len(lines)))
    print("jp_index.tsv: %d of %d lines taken out (pictures of the menus and other screens, or keys shared by other pictures), %d kept" % (len(lines) - len(kept), len(lines), len(kept)))
    return 0


def psm_at(d, i):
    """the GsTex0 pixel format of the TIM2 picture at i (its picture header is 16 bytes on)"""
    return (struct.unpack_from("<Q", d, i + 16 + 24)[0] >> 20) & 0x3F



# v0.10.61: the pictures of a map are matched by look, not by their place in the file. The Japanese release keeps some of a map's
# pictures in another order (AREA04\M4_03_00: the pictures from 110 on), with one more or one less (8 maps), or in another kind
# (4-bit where the US one is 8-bit, 174 signs: "SAFETY FIRST", "DANGER", the bank signs...) or another size: compared place by
# place, 229 Japanese signs were never used and a reordered picture could be put on another one.
MATCH_SCORE = 48.0   # the most two 16x16 thumbnails may differ, on average per channel (0-255), to be the same picture redrawn
PLACE_SCORE = 110.0  # the same, for a picture at the same place (or one to three on): a redrawn face or sign is far in colour


def norm_pixels(d, i, head, pix):
    """the pixels in rows: an 8-bit picture the Japanese release keeps in the GS's 32-bit layout unswizzled. Its 4-bit pictures
    with that format in their header (827 in the maps) are in rows already: they decode to the US pictures as they are"""
    if psm_at(d, i) == 0 and head[2] == 5:
        return unswizzle8(pix, head[0], head[1])
    return pix


def fit(rows, w, h):
    """rows resampled to w x h (nearest)"""
    sh, sw = len(rows), len(rows[0])
    if (sw, sh) == (w, h):
        return rows
    return [[rows[y * sh // h][x * sw // w] for x in range(w)] for y in range(h)]


def thumb(rows):
    """a 16x16 thumbnail of the picture's colours (the mean of each cell)"""
    h, w = len(rows), len(rows[0])
    out = []
    for cy in range(16):
        y0, y1 = cy * h // 16, max(cy * h // 16 + 1, (cy + 1) * h // 16)
        for cx in range(16):
            x0, x1 = cx * w // 16, max(cx * w // 16 + 1, (cx + 1) * w // 16)
            n, r, g, b = 0, 0, 0, 0
            for y in range(y0, y1):
                row = rows[y]
                for x in range(x0, x1):
                    p = row[x]
                    r += p[0]; g += p[1]; b += p[2]; n += 1
            out += (r / n, g / n, b / n)
    return out


def match_file(a, ta, b, tb):
    """(US picture, Japanese picture, the Japanese rows at the US size, score) for each picture of a file the Japanese release
    redrew. A US picture the Japanese file still has (anywhere, same pixels and colours) is unchanged; the others are paired with
    the Japanese pictures the US file does not have, by how alike they look (the same shape, MATCH_SCORE), the closest first and
    the same place preferred."""
    def ident(d, t):
        pix = norm_pixels(d, t[0], t[1], t[2])
        return None if pix is None else (t[1][0], t[1][1], zlib.crc32(pix), zlib.crc32(t[3]))
    ids_a = [ident(a, t) for t in ta]
    ids_b = [ident(b, t) for t in tb]
    set_a, set_b = set(ids_a), set(ids_b)
    changed = [k for k in range(len(ta)) if ids_a[k] not in set_b]
    fresh = [k for k in range(len(tb)) if ids_b[k] is not None and ids_b[k] not in set_a]
    if not changed or not fresh:
        return []
    cache = {}

    def rows_of(side, k):
        if (side, k) not in cache:
            d, t = (a, ta[k]) if side == 0 else (b, tb[k])
            pix = norm_pixels(d, t[0], t[1], t[2])
            r = decode(t[1], pix, t[3]) if pix is not None else None
            cache[(side, k)] = (r, thumb(r) if r else None)
        return cache[(side, k)]
    used_a, used_b, out = set(), set(), []

    def take(ku, kj, score):
        used_a.add(ku)
        used_b.add(kj)
        out.append((ku, kj, fit(rows_of(1, kj)[0], ta[ku][1][0], ta[ku][1][1]), score))

    def score_of(ku, kj, any_shape=False):
        wa, ha = ta[ku][1][:2]
        wb, hb = tb[kj][1][:2]
        if wa * hb != wb * ha and not (wb == pow2(wa) and hb == pow2(ha)) and not any_shape:
            return None   # another shape, unless the Japanese picture fills the whole power of two the US one has a part of (64x48 in 64x64)
        qa, qb = rows_of(0, ku)[1], rows_of(1, kj)[1]
        if not qa or not qb:
            return None
        return sum(abs(x - y) for x, y in zip(qa, qb)) / 768.0
    fresh_set = set(fresh)
    # the same place, or a place or three on where the Japanese file has a picture more or less: the picture redrawn (a face
    # with black hair, a sign in Japanese: far apart in colour), unless nothing alike at all; the closest first, a place off
    # counting as a little less alike (two shifted sheets go each to its own, not to the one at the same place)
    near = []
    for ku in changed:
        for kj in range(ku - 3, ku + 4):
            if kj in fresh_set:
                sc = score_of(ku, kj)
                if sc is not None and sc <= PLACE_SCORE:
                    near.append((sc + 6.0 * abs(ku - kj), sc, ku, kj))
                elif sc is None and kj == ku:
                    # the same place in another shape: the same picture only when very alike (the construction notices, 128x64 in
                    # the US release and 64x64 in the Japanese one, drawn over the same board)
                    sc = score_of(ku, kj, True)
                    if sc is not None and sc <= MATCH_SCORE:
                        near.append((sc + 12.0, sc, ku, kj))
    near.sort()
    for _, sc, ku, kj in near:
        if ku not in used_a and kj not in used_b:
            take(ku, kj, sc)
    # the rest by look alone (a file in another order), the closest first
    pairs = []
    for ku in changed:
        if ku in used_a:
            continue
        for kj in fresh:
            if kj in used_b:
                continue
            sc = score_of(ku, kj)
            if sc is not None and sc <= MATCH_SCORE:
                pairs.append((sc, ku, kj))
    pairs.sort()
    for score, ku, kj in pairs:
        if ku not in used_a and kj not in used_b:
            take(ku, kj, score)
    return sorted(out)

def jp_rows(a, ia, ha, b, ib, hb, pb, cb):
    """the Japanese picture's pixels as rows (unswizzled when the Japanese release keeps it in the GS's 32-bit layout,
    v0.10.13), in its own kind (v0.10.61: a 4-bit or 32-bit Japanese picture where the US one is 8-bit, as TEX\\22016, 11198
    and 11508)"""
    return decode(hb, norm_pixels(b, ib, hb, pb), cb)


def make(us_path, jp_path, out):
    us, jp = Iso(us_path), Iso(jp_path)
    ue, ude = root(us)
    je, jde = root(jp)
    os.makedirs(os.path.join(out, "jp"), exist_ok=True)
    lines, seen, files = [], set(), 0
    screens, clash = unsafe_keys(us, split=True)
    bad = screens | clash

    def add(a_pix, head_jp, rows, face=False):
        key = content_key(a_pix)
        if key in seen or key in clash or (key in screens and not face):
            return False
        if rows is None:
            return False
        seen.add(key)
        tw, th = write_png(os.path.join(out, "jp", "%016x.png" % key), rows, head_jp[0], head_jp[1])
        lines.append("%016x\t%d\t%d\t0\t0\tjp/%016x.png\n" % (key, tw, th, key))
        return True

    # the TEX\ pictures the US release redrew (jp_textures.txt), and its US-only copies paired with a Japanese one (third column):
    # as overrides too, so the look changes at once in the game (the disc's swap needs the game to load the picture again)
    listing = os.path.join(os.path.dirname(os.path.abspath(__file__)), "jp_textures.txt")
    tex = 0
    if os.path.exists(listing):
        for line in open(listing, encoding="utf-8"):
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            parts = line.split("\t")
            face = len(parts) > 1 and parts[1].strip().lower() == "faces"
            uname = parts[0].replace("/", "\\").upper()
            jname = (parts[2] if len(parts) > 2 else parts[0]).strip().replace("/", "\\").upper()
            if uname not in ue or jname not in je:
                continue
            us.f.seek(ude * SECTOR + ue[uname][0])
            a = us.f.read(ue[uname][1])
            jp.f.seek(jde * SECTOR + je[jname][0])
            b = jp.f.read(je[jname][1])
            ta, tb = tims(a), tims(b)
            if not ta or len(ta) != len(tb):
                continue
            for (ia, ha, pa, ca), (ib, hb, pb, cb) in zip(ta, tb):
                if ha[:2] != hb[:2] or (pa, ca) == (pb, cb):
                    continue
                rows = jp_rows(a, ia, ha, b, ib, hb, pb, cb)
                if add(pa, hb, rows, face):
                    tex += 1
                # a disc made before v0.10.13 holds these Japanese pixels still in the 32-bit layout under the US header: the
                # same picture for what the game then sends (so that disc needs no new build)
                if rows is not None and hb[2] == 5 and psm_at(b, ib) == 0 and psm_at(a, ia) != 0 and pb != pa:
                    add(pb, hb, rows, face)
    for name in sorted(ue):
        if name.startswith("TEX\\") or name not in je or not has_look(name):
            continue   # TEX\ is swapped whole by rd_hybrid.py; the menus and screens keep the US pictures (v0.10.13)
        uoff, usize = ue[name]
        joff, jsize = je[name]
        if usize > 16 << 20 or jsize > 16 << 20:
            continue
        us.f.seek(ude * SECTOR + uoff)
        a = us.f.read(usize)
        jp.f.seek(jde * SECTOR + joff)
        b = jp.f.read(jsize)
        if a == b or b"TIM2" not in a:
            continue
        ta, tb = tims(a), tims(b)
        changed = 0
        for ku, kj, rows, score in match_file(a, ta, b, tb):
            ha = ta[ku][1]
            if add(ta[ku][2], ha, rows):
                changed += 1
        if changed:
            files += 1
    # v0.10.74 (asked: "minimap should alter if the textures are JP"): the map's drawings with other writing on the two discs (AREAxx\ATL_*). Their
    # Japanese files, whole, for the live map (the same pictures by number and size), and as overrides for the game's map screen
    pages = 0
    folder = os.path.join(out, "jp_maps")
    os.makedirs(folder, exist_ok=True)
    for name in sorted(ue):
        if not re.match(r"AREA\d\d\\ATL_", name) or name not in je:
            continue
        us.f.seek(ude * SECTOR + ue[name][0])
        a = us.f.read(ue[name][1])
        jp.f.seek(jde * SECTOR + je[name][0])
        b = jp.f.read(je[name][1])
        ta, tb = tims(a), tims(b)
        if a == b or len(ta) != len(tb) or any(x[1][:2] != y[1][:2] for x, y in zip(ta, tb)):
            continue
        with open(os.path.join(folder, name.split("\\")[-1]), "wb") as f:
            f.write(b)
        pages += 1
        for (ia, ha, pa, ca), (ib, hb, pb, cb) in zip(ta, tb):
            if (pa, ca) != (pb, cb):
                add(pa, hb, jp_rows(a, ia, ha, b, ib, hb, pb, cb), True)
    print(f"{pages} Japanese map sheets in {folder}")
    with open(os.path.join(out, "jp_index.tsv"), "w", newline="\n") as f:
        f.writelines(lines)
    with open(os.path.join(out, "jp_index.v3"), "w") as f:
        f.write("made with the maps and motions only, the 32-bit layout pictures put back in rows (v0.10.13)\n")
    with open(os.path.join(out, "jp_index.v4"), "w") as f:
        f.write("the maps' pictures matched by look, other kinds and sizes and orders included (v0.10.61)\n")
    with open(os.path.join(out, "jp_index.v5"), "w") as f:
        f.write("the map sheets too (v0.10.74)\n")
    print("%d pictures (%d from TEX\\, the rest from %d other files) written to %s" % (len(lines), tex, files, out))
    return 0


def selftest():
    head = (2, 1, 4, 3, 16)
    pal = struct.pack("<16I", *([0x80FFFFFF] + [0] * 15))
    rows = decode(head, bytes([0x10]), pal)
    assert rows[0][0] == (255, 255, 255, 255) and rows[0][1][3] == 0
    assert pow2(72) == 128 and pow2(64) == 64
    print("selftest ok")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    m = sub.add_parser("make")
    m.add_argument("--us", required=True)
    m.add_argument("--jp", required=True)
    m.add_argument("--out", required=True)
    pr = sub.add_parser("prune")
    pr.add_argument("--iso", required=True)
    pr.add_argument("--index", required=True)
    sub.add_parser("selftest")
    a = ap.parse_args()
    if a.cmd == "prune":
        return prune(a.iso, a.index)
    return make(a.us, a.jp, a.out) if a.cmd == "make" else selftest()


if __name__ == "__main__":
    sys.exit(main())
