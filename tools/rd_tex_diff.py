#!/usr/bin/env python3
"""rd_tex_diff.py - every picture the Japanese disc has that the US disc does not draw the same way, and whether the Enhanced
Edition's Japanese look uses it.

  python tools/rd_tex_diff.py --us US.iso --jp JP.iso [--out report.tsv]

Both discs keep their files in ROOT.DAT, named in ROOT.FAT. For every name on either disc this compares the TIM2 pictures in
order and sorts each Japanese picture that differs into what takes it:

  tex        a TEX\\ file swapped whole by rd_hybrid.py (listed in tools/jp_textures.txt)
  tex-missed a TEX\\ file that differs and is not in jp_textures.txt (nothing shows the Japanese one)
  override   a picture inside a map or shared motion that rd_jp_overrides.py pairs with the US one it redraws (by look: at the
             same place or a few on, or anywhere in the file; another kind or size is fine) and writes as a texture override
  unpaired   a Japanese picture of a map or motion that nothing on the US disc looks like (no override: nothing to put it on)
  shared     a paired picture whose key the US disc uses for other pictures too (an override there would change those as well)
  model-tex  a texture a Japanese character model points to where the US model points to its own copy, missing from
             jp_textures.txt (the model's material records: 1, 0, then the texture's number)
  screen     a picture of a menu, a document or another screen (rd_jp_overrides.py leaves them: the US program's English
             words and layout are drawn on them)
  jp-only    a file only the Japanese disc has

A tab-separated line per picture (--out), and a summary per kind and per folder.
"""
import argparse, collections, os, sys, zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rd_hybrid import Iso, SECTOR  # noqa: E402
from rd_jp_overrides import root, tims, has_look, unsafe_keys, match_file  # noqa: E402
import re, struct  # noqa: E402
from rd_prompts import content_key  # noqa: E402


def listed():
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "jp_textures.txt")
    us, jp = set(), set()
    for line in open(path, encoding="utf-8"):
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        parts = line.split("\t")
        us.add(parts[0].replace("/", "\\").upper())
        jp.add((parts[2] if len(parts) > 2 else parts[0]).strip().replace("/", "\\").upper())
    return us, jp


def pairs_listed():
    """{US name: the Japanese name its pictures come from} of jp_textures.txt"""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "jp_textures.txt")
    out = {}
    for line in open(path, encoding="utf-8"):
        line = line.split("#", 1)[0].strip()
        if line:
            parts = line.split("\t")
            u = parts[0].replace("/", "\\").upper()
            out[u] = (parts[2] if len(parts) > 2 and parts[2].strip() else parts[0]).strip().replace("/", "\\").upper()
    return out


MATERIAL = re.compile(rb"\x01\x00\x00\x00\x00\x00\x00\x00(..)\x00\x00", re.S)


def materials(d):
    """the texture numbers of a model's material records (1, 0, then the number of TEX\\<number>.TM2)"""
    return [v for v in (struct.unpack("<H", m.group(1))[0] for m in MATERIAL.finditer(d) if m.start() % 4 == 0) if 10000 <= v < 30000]


def model_pairs(us, ude, ue, jp, jde, je):
    """(US texture, Japanese texture, model) where a model both discs have points to other textures, record by record"""
    seen = set()
    for name in sorted(je):
        if name not in ue or not name.endswith(".IMD"):
            continue
        a, b = read(us, ude, ue[name]), read(jp, jde, je[name])
        if a == b:
            continue
        ma, mb = materials(a), materials(b)
        if len(ma) != len(mb):
            continue
        for x, y in zip(ma, mb):
            if x != y and (x, y) not in seen:
                seen.add((x, y))
                yield x, y, name


def read(iso, de, ent):
    iso.f.seek(de * SECTOR + ent[0])
    return iso.f.read(ent[1])


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--us", required=True)
    ap.add_argument("--jp", required=True)
    ap.add_argument("--out", default="")
    a = ap.parse_args()
    us, jp = Iso(a.us), Iso(a.jp)
    ue, ude = root(us)
    je, jde = root(jp)
    tex_us, tex_jp = listed()
    tex_jp_of = pairs_listed()
    bad = unsafe_keys(us)
    rows = []   # (kind, name, picture index, w, h, note)
    files = collections.Counter()
    for name in sorted(set(ue) | set(je)):
        if name not in ue:
            b = read(jp, jde, je[name]) if je[name][1] <= 64 << 20 else b""
            n = len(tims(b)) if b"TIM2" in b else 0
            used = ""
            if name.startswith("TEX\\"):
                used = ", in jp_textures.txt" if name in tex_jp else ", NOT USED: no US model draws it"
            rows.append(("jp-only", name, -1, 0, 0, "%d pictures%s" % (n, used)))
            continue
        if name not in je:
            continue
        if ue[name][1] > 64 << 20 or je[name][1] > 64 << 20:
            continue
        ad, bd = read(us, ude, ue[name]), read(jp, jde, je[name])
        if ad == bd or (b"TIM2" not in bd):
            continue
        ta, tb = tims(ad), tims(bd)
        if name.startswith("TEX\\"):
            kind = "tex" if (name in tex_us or name in tex_jp) else "tex-missed"
            changed = sum(1 for k in range(min(len(ta), len(tb))) if (ta[k][2], ta[k][3]) != (tb[k][2], tb[k][3])) + abs(len(ta) - len(tb))
            if changed:
                rows.append((kind, name, -1, tb[0][1][0] if tb else 0, tb[0][1][1] if tb else 0, "%d of %d pictures differ" % (changed, len(tb))))
            continue
        if not has_look(name):
            for k in range(min(len(ta), len(tb))):
                if (ta[k][2], ta[k][3]) != (tb[k][2], tb[k][3]):
                    rows.append(("screen", name, k, tb[k][1][0], tb[k][1][1], ""))
            if len(ta) != len(tb):
                rows.append(("screen", name, -1, 0, 0, "US %d pictures, JP %d" % (len(ta), len(tb))))
            continue
        paired = set()
        for ku, kj, _, score in match_file(ad, ta, bd, tb):
            paired.add(kj)
            ha, hb = ta[ku][1], tb[kj][1]
            note = "US picture %d, score %.0f" % (ku, score)
            if ha[:3] != hb[:3]:
                note += ", US %dx%d type %d" % (ha[0], ha[1], ha[2])
            rows.append(("shared" if content_key(ta[ku][2]) in bad else "override", name, kj, hb[0], hb[1], note))
        ids_a = {(t[1][:2], zlib.crc32(t[2]), zlib.crc32(t[3])) for t in ta}
        for kj, t in enumerate(tb):
            if kj not in paired and (t[1][:2], zlib.crc32(t[2]), zlib.crc32(t[3])) not in ids_a:
                rows.append(("unpaired", name, kj, t[1][0], t[1][1], ""))
    # the character models: the textures they point to (models_pairs)
    for u, j, model in model_pairs(us, ude, ue, jp, jde, je):
        if tex_jp_of.get("TEX\\%d.TM2" % u) != "TEX\\%d.TM2" % j:
            rows.append(("model-tex", "TEX\\%d.TM2" % j, -1, 0, 0, "the US model %s draws TEX\\%d.TM2" % (model, u)))
    kinds = collections.Counter(r[0] for r in rows)
    print("pictures (or files) the Japanese disc draws otherwise, by what takes them:")
    for kind in ("tex", "override", "tex-missed", "model-tex", "unpaired", "shared", "screen", "jp-only"):
        folders = collections.Counter(r[1].split("\\")[0] for r in rows if r[0] == kind)
        print("  %-10s %5d   %s" % (kind, kinds[kind], ", ".join("%s %d" % f for f in folders.most_common(8))))
    for kind in ("tex-missed", "model-tex", "jp-only"):
        for r in rows:
            if r[0] == kind:
                print("  %s: %s %s" % (kind, r[1], r[5]))
    if a.out:
        with open(a.out, "w", newline="\n", encoding="utf-8") as f:
            f.write("kind\tfile\tpicture\tw\th\tnote\n")
            for r in rows:
                f.write("%s\t%s\t%d\t%d\t%d\t%s\n" % r)
        print("written:", a.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
