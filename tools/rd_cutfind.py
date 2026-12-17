#!/usr/bin/env python3
"""rd_cutfind.py - the methods behind docs/BETA_FINDINGS.md, one subcommand each, so every finding there can be found again.

    python rd.py cutfind <command> ...          (or python tools/rd_cutfind.py <command> ...)

Programs are the boot ELF (SLUS_215.01, SLPS_256.06, a demo's SLPM_...) or an area/map code overlay (OVERLAY\\DISC\\*.BIN, an
"MWo3" file: it loads at the address in its word 2, file offset 0 there). Discs are .iso (2048-byte sectors) or .cue/.bin (raw).

  strings PROGRAM REGEX            printable strings matching REGEX, with their address and the code that loads that address
  refs PROGRAM ADDRESS [...]       code that loads ADDRESS (lui + addiu/lw/sw... pairs) and the jal calls to ADDRESS, with the
                                   string a call passes in a0 when there is one (how a debug print's call sites were found)
  calls PROGRAM ADDRESS            every jal to ADDRESS and the string or number each passes in a0 (a print, a scene request)
  words PROGRAM ADDRESS [COUNT]    COUNT words (default 16) from ADDRESS, with the strings they point at (tables of names)
  ovdiff A.BIN B.BIN               instruction differences between two copies of one overlay (US against Japanese), with the
                                   addresses that move between versions masked (jal targets, lui/addiu of data): what is left
                                   is changed logic and changed constants
  rootdiff DISC_A DISC_B           ROOT.FAT: the files only one disc has, and those both have with different bytes (pictures apart)
  pkgdiff DISC_A DISC_B NAME       the same inside one map package (a ROOT file that is itself a "FAT " table, AREAxx\\Mx_xx_xx.DAT)
  extract DISC NAME OUT            one file out of a disc's ROOT.DAT (names as ROOT.FAT has them, AREA03\\ATL_03_03_00_B1.DAT)
  tim2 FILE OUTDIR                 every TIM2 picture in FILE (4/8-bit with its palette, or 32-bit) as a PNG, over a light grey
"""
import argparse
import os
import re
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rd_demos  # noqa: E402  (its Disc reads .iso and raw .bin/.cue, and ROOT.FAT in both layouts)

LOAD_STORE = {0x09, 0x20, 0x21, 0x23, 0x24, 0x25, 0x27, 0x28, 0x29, 0x2B, 0x31, 0x39, 0x37, 0x3F, 0x1E, 0x1F, 0x36, 0x3E}


# ---- programs ---------------------------------------------------------------------------------------------------------------
class Program:
    """A boot ELF or an MWo3 overlay as (address, bytes) segments."""

    def __init__(self, path):
        d = open(path, "rb").read()
        self.path = path
        self.segs = []
        if d[:4] == b"\x7fELF":
            phoff, n = struct.unpack_from("<I", d, 28)[0], struct.unpack_from("<H", d, 44)[0]
            for i in range(n):
                t, off, va, _pa, fs, _ms, _fl, _al = struct.unpack_from("<8I", d, phoff + 32 * i)
                if t == 1 and fs:
                    self.segs.append((va, d[off:off + fs]))
        elif d[:3] == b"MWo":
            self.segs.append((struct.unpack_from("<I", d, 8)[0], d))
        else:
            sys.exit(f"{path}: neither an ELF nor an MWo3 overlay")

    def read(self, addr, n):
        for va, data in self.segs:
            if va <= addr < va + len(data):
                return data[addr - va:addr - va + n]
        return None

    def string(self, addr):
        b = self.read(addr, 128)
        if not b:
            return None
        z = b.find(b"\0")
        t = b[:z if z >= 0 else len(b)]
        return t.decode("latin-1") if len(t) >= 2 and all(32 <= c < 127 or c in (9, 10) for c in t) else None

    def words(self):
        for va, data in self.segs:
            yield va, struct.unpack("<%dI" % (len(data) // 4), data[:len(data) // 4 * 4])


def loads_of(prog, targets):
    """(address of the instruction, target) for each lui rX,hi followed (12 instructions at most) by an I-type on rX whose
    hi << 16 + imm is one of targets."""
    out = []
    for va, w in prog.words():
        for i, x in enumerate(w):
            if x >> 26 != 0xF:
                continue
            rt, hi = (x >> 16) & 31, x & 0xFFFF
            for j in range(i + 1, min(i + 13, len(w))):
                y = w[j]
                if (y >> 21) & 31 == rt and y >> 26 in LOAD_STORE:
                    imm = y & 0xFFFF
                    a = ((hi << 16) + (imm - 0x10000 if imm & 0x8000 else imm)) & 0xFFFFFFFF
                    if a in targets or any(lo <= a < hi for lo, hi in getattr(targets, "ranges", ())):
                        out.append((va + 4 * j, a))
                if y >> 26 == 0xF and (y >> 16) & 31 == rt:
                    break
    return out


def a0_at(prog, w, i):
    """What a0 holds at the jal w[i] (the 8 instructions before it and the delay slot): an address or a small number."""
    hi = lo = None
    small = None
    for j in range(max(0, i - 8), min(len(w), i + 2)):
        y = w[j]
        op, rt, rs = y >> 26, (y >> 16) & 31, (y >> 21) & 31
        if op == 0xF and rt == 4:
            hi, lo = y & 0xFFFF, None
        elif op == 0x09 and rt == 4 and rs == 4 and hi is not None:
            lo = y & 0xFFFF
        elif op == 0x09 and rt == 4 and rs == 0:
            small = y & 0xFFFF
    if hi is not None:
        return ((hi << 16) + ((lo - 0x10000 if lo & 0x8000 else lo) if lo is not None else 0)) & 0xFFFFFFFF, None
    return None, small


def calls_to(prog, target):
    jal = 0x0C000000 | ((target >> 2) & 0x03FFFFFF)
    out = []
    for va, w in prog.words():
        for i, x in enumerate(w):
            if x == jal:
                out.append((va + 4 * i,) + a0_at(prog, w, i))
    return out


def cmd_strings(a):
    prog = Program(a.program)
    rx = re.compile(a.regex.encode("latin-1"))
    for va, data in prog.segs:
        for m in re.finditer(rb"[\x20-\x7e]{3,}\x00", data):
            s = m.group()[:-1]
            if rx.search(s):
                addr = va + m.start()
                users = sorted({x for x, _ in loads_of(prog, {addr})})
                print(f"{addr:08X}  {s.decode('latin-1')[:90]!r}  loaded by: {' '.join(f'{u:08X}' for u in users) or '-'}")


class Targets(set):
    def __init__(self):
        super().__init__()
        self.ranges = []


def cmd_refs(a):
    prog = Program(a.program)
    targets = Targets()
    for x in a.addresses:                                     # ADDR, or a range ADDR-END / ADDR+LENGTH (hex): a table's rows
        if "-" in x or "+" in x:
            lo, sep, hi = x.partition("-") if "-" in x else x.partition("+")
            lo, hi = int(lo, 16), int(hi, 16)
            targets.ranges.append((lo, hi if sep == "-" else lo + hi))
        else:
            targets.add(int(x, 16))
    for at, t in loads_of(prog, targets):
        print(f"{at:08X}  loads {t:08X}")
    for va, w in prog.words():                                # data words that point at it (tables of pointers)
        for i, x in enumerate(w):
            if x in targets or any(lo <= x < hi for lo, hi in targets.ranges):
                print(f"{va + 4 * i:08X}  points at {x:08X}")
    for t in sorted(targets):
        for at, addr, small in calls_to(prog, t):
            arg = f"a0 = {addr:08X} {prog.string(addr)!r}" if addr is not None else (f"a0 = {small}" if small is not None else "")
            print(f"{at:08X}  jal {t:08X}  {arg}")


def cmd_calls(a):
    a.addresses = [a.address]
    cmd_refs(a)


def cmd_words(a):
    prog = Program(a.program)
    addr = int(a.address, 16)
    for k in range(a.count):
        b = prog.read(addr + 4 * k, 4)
        if not b or len(b) < 4:
            break
        w = struct.unpack("<I", b)[0]
        s = prog.string(w)
        f = struct.unpack("<f", b)[0]
        print(f"{addr + 4 * k:08X}  {w:08X}  {'' if s is None else repr(s)}{'' if s or not (1e-4 < abs(f) < 1e7) else f'  ({f:g})'}")


# ---- overlay diff -----------------------------------------------------------------------------------------------------------
def norm(w):
    op = w >> 26
    if op in (2, 3):
        return op << 26                                       # j / jal: the target moves between builds
    if op == 0xF:
        v = w & 0xFFFF
        return w if (v < 0x40 or v > 0xA0) else w & 0xFFFF0000  # lui of a data address moves; of a float or small value it does not
    if op in LOAD_STORE or op in (1, 4, 5, 6, 7, 0x14, 0x15, 0x16, 0x17):
        return w & 0xFFFF0000                                 # offsets and branch distances move
    return w


def cmd_ovdiff(a):
    import difflib
    da, db = open(a.a, "rb").read(), open(a.b, "rb").read()
    la, lb = struct.unpack_from("<I", da, 8)[0], struct.unpack_from("<I", db, 8)[0]
    wa = struct.unpack("<%dI" % (len(da) // 4), da[:len(da) // 4 * 4])
    wb = struct.unpack("<%dI" % (len(db) // 4), db[:len(db) // 4 * 4])
    sm = difflib.SequenceMatcher(None, [norm(x) for x in wa], [norm(x) for x in wb], autojunk=False)
    ptr = lambda x: 0x700000 <= x < 0x900000
    print(f"{a.a}: loads at {la:08X}, {len(da)} bytes; {a.b}: at {lb:08X}, {len(db)} bytes")
    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        if tag == "equal" or (i1 < 64 and j1 < 64):
            continue
        if i2 - i1 > 400 or j2 - j1 > 400:
            print(f"{tag:7s} {la + 4 * i1:08X}+{4 * (i2 - i1):X} / {lb + 4 * j1:08X}+{4 * (j2 - j1):X}: a large block (data or text)")
            continue
        if all(ptr(x) for x in wa[i1:i2]) and all(ptr(x) for x in wb[j1:j2]):
            continue                                          # pointer tables, moved
        sa = " ".join(f"{x:08X}" for x in wa[i1:min(i2, i1 + 8)])
        sb = " ".join(f"{x:08X}" for x in wb[j1:min(j2, j1 + 8)])
        print(f"{tag:7s} {la + 4 * i1:08X} | {lb + 4 * j1:08X}   {sa} | {sb}")


# ---- discs ------------------------------------------------------------------------------------------------------------------
def root_dat(disc):
    for name, ext, ln in disc.records(struct.unpack_from("<I", disc.root, 2)[0], struct.unpack_from("<I", disc.root, 10)[0]):
        if name.upper() == "ROOT.DAT":
            return ext
    sys.exit(f"{disc.path}: no ROOT.DAT")


def fat_base(fat):
    return struct.unpack_from("<I", fat, 0xFC)[0] if len(fat) > 0x100 else 0


def disc_file(disc, name):
    ent = disc.fat_entries()
    if name.upper() not in ent:
        return None
    off, size = ent[name.upper()]
    pos = off + fat_base(disc.file("ROOT.FAT"))
    lba = root_dat(disc) + pos // 2048
    return disc.read(lba, (pos % 2048 + size + 2047) // 2048)[pos % 2048:pos % 2048 + size]


def package(data):
    """A map package ("FAT " table with its files after it): NAME -> bytes."""
    n = struct.unpack_from("<I", data, 4)[0]
    first, names_at, base = struct.unpack_from("<III", data, 0xF4)
    wide = n and (names_at - first) // n >= 16
    out = {}
    for i in range(n):
        if wide:
            off, size, _, no = struct.unpack_from("<IIiI", data, first + 16 * i)
        else:
            off, size, no = struct.unpack_from("<III", data, first + 12 * i)
        at = no if no >= names_at else names_at + no
        out[data[at:data.index(b"\0", at)].decode("latin-1").upper()] = data[base + off:base + off + size]
    return out


def cmd_rootdiff(a):
    da, db = rd_demos.Disc(a.a), rd_demos.Disc(a.b)
    ea, eb = da.fat_entries(), db.fat_entries()
    only_a = sorted(k for k in ea if k not in eb)
    only_b = sorted(k for k in eb if k not in ea)
    print(f"{len(ea)} files on {a.a}, {len(eb)} on {a.b}")
    print(f"\nonly on {a.a} ({len(only_a)}):")
    for k in only_a:
        print(f"  {k}  {ea[k][1]} bytes")
    print(f"\nonly on {a.b} ({len(only_b)}):")
    for k in only_b:
        print(f"  {k}  {eb[k][1]} bytes")
    if a.bytes:
        print("\non both, different bytes (pictures left out):")
        for k in sorted(set(ea) & set(eb)):
            if k.endswith(".TM2") or ea[k][1] > (64 << 20):
                continue
            if disc_file(da, k) != disc_file(db, k):
                print(f"  {k}  {ea[k][1]} / {eb[k][1]} bytes")


def cmd_pkgdiff(a):
    pa = package(disc_file(rd_demos.Disc(a.a), a.name) or sys.exit(f"{a.name} not on {a.a}"))
    pb = package(disc_file(rd_demos.Disc(a.b), a.name) or sys.exit(f"{a.name} not on {a.b}"))
    print(f"{a.name}: {len(pa)} files / {len(pb)} files")
    for k in sorted(set(pa) | set(pb)):
        if k not in pb:
            print(f"  only in the first:  {k}  {len(pa[k])} bytes")
        elif k not in pa:
            print(f"  only in the second: {k}  {len(pb[k])} bytes")
        elif pa[k] != pb[k] and not k.endswith(".TM2"):
            print(f"  different:          {k}  {len(pa[k])} / {len(pb[k])} bytes")


def cmd_extract(a):
    data = disc_file(rd_demos.Disc(a.disc), a.name)
    if data is None:
        sys.exit(f"{a.name}: not in that disc's ROOT.FAT")
    open(a.out, "wb").write(data)
    print(f"{a.out}: {len(data)} bytes")


# ---- TIM2 pictures ----------------------------------------------------------------------------------------------------------
def png_bytes(w, h, rgb_rows):
    raw = b"".join(b"\0" + bytes(r) for r in rgb_rows)
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def tim2_pictures(d):
    """(width, height, rows of RGBA tuples) for each picture of each TIM2 in d. 4- and 8-bit (palette of 16/24/32-bit colours,
    the 8-bit palettes in the PS2's swizzled order unless the header says linear) and 32-bit pictures."""
    out = []
    at = d.find(b"TIM2")
    while at >= 0:
        count = struct.unpack_from("<H", d, at + 6)[0]
        p = at + 16
        for _ in range(count):
            total, clut_size, image_size, header, _ncol = struct.unpack_from("<IIIHH", d, p)
            ctype, itype = d[p + 18], d[p + 19]
            w, h = struct.unpack_from("<HH", d, p + 20)
            img = d[p + header:p + header + image_size]
            clut = d[p + header + image_size:p + header + image_size + clut_size]
            if itype in (4, 5):
                bpp = ctype & 0x1F
                cols = []
                if bpp == 3:
                    cols = [tuple(clut[i:i + 4]) for i in range(0, len(clut) - 3, 4)]
                elif bpp == 2:
                    cols = [tuple(clut[i:i + 3]) + (128,) for i in range(0, len(clut) - 2, 3)]
                elif bpp == 1:
                    for i in range(0, len(clut) - 1, 2):
                        v = struct.unpack_from("<H", clut, i)[0]
                        cols.append(((v & 31) << 3, ((v >> 5) & 31) << 3, ((v >> 10) & 31) << 3, 128 if v >> 15 else 0))
                if itype == 5 and not ctype & 0x80 and len(cols) >= 256:
                    for b in range(0, 256, 32):
                        cols[b + 8:b + 16], cols[b + 16:b + 24] = cols[b + 16:b + 24], cols[b + 8:b + 16]
                idx = list(img) if itype == 5 else [v for byte in img for v in (byte & 15, byte >> 4)]
                px = [cols[i] if i < len(cols) else (0, 0, 0, 0) for i in idx[:w * h]]
            elif itype == 3:
                px = [tuple(img[i:i + 4]) for i in range(0, w * h * 4, 4)]
            else:
                px = None
            if px:
                out.append((w, h, [px[r * w:(r + 1) * w] for r in range(h)]))
            p += total
        at = d.find(b"TIM2", at + 4)
    return out


def cmd_tim2(a):
    os.makedirs(a.outdir, exist_ok=True)
    stem = os.path.splitext(os.path.basename(a.file))[0]
    for k, (w, h, rows) in enumerate(tim2_pictures(open(a.file, "rb").read())):
        bg = 235
        rgb = []
        for row in rows:
            line = []
            for r, g, b, al in row:
                t = min(al * 2, 255) / 255.0
                line += [int(r * t + bg * (1 - t)), int(g * t + bg * (1 - t)), int(b * t + bg * (1 - t))]
            rgb.append(line)
        out = os.path.join(a.outdir, f"{stem}_{k}.png")
        open(out, "wb").write(png_bytes(w, h, rgb))
        print(f"{out}: {w} x {h}")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("strings"); p.add_argument("program"); p.add_argument("regex"); p.set_defaults(fn=cmd_strings)
    p = sub.add_parser("refs"); p.add_argument("program"); p.add_argument("addresses", nargs="+"); p.set_defaults(fn=cmd_refs)
    p = sub.add_parser("calls"); p.add_argument("program"); p.add_argument("address"); p.set_defaults(fn=cmd_calls)
    p = sub.add_parser("words"); p.add_argument("program"); p.add_argument("address"); p.add_argument("count", nargs="?", type=int, default=16)
    p.set_defaults(fn=cmd_words)
    p = sub.add_parser("ovdiff"); p.add_argument("a"); p.add_argument("b"); p.set_defaults(fn=cmd_ovdiff)
    p = sub.add_parser("rootdiff"); p.add_argument("a"); p.add_argument("b")
    p.add_argument("--bytes", action="store_true", help="also compare the files both have (slow: reads them all)"); p.set_defaults(fn=cmd_rootdiff)
    p = sub.add_parser("pkgdiff"); p.add_argument("a"); p.add_argument("b"); p.add_argument("name"); p.set_defaults(fn=cmd_pkgdiff)
    p = sub.add_parser("extract"); p.add_argument("disc"); p.add_argument("name"); p.add_argument("out"); p.set_defaults(fn=cmd_extract)
    p = sub.add_parser("tim2"); p.add_argument("file"); p.add_argument("outdir"); p.set_defaults(fn=cmd_tim2)
    a = ap.parse_args(argv)
    a.fn(a)


if __name__ == "__main__":
    main()
