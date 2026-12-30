#!/usr/bin/env python3
"""rd_framerate.py: the frame-rate constants of Raw Danger's US program, from the European one (docs/FRAMERATE.md).

The US and Japanese programs were compiled for 20 steps a second, the European one (SLES_545.87) for 30: the same code, with
the frame rate folded into constants. This compares the two programs function by function (both have 6207, in the same order)
and lists every constant whose change is a frame-rate change (x1.5, x2/3, x4/9 and the rounded counts), in the code (lui/ori
pairs, li, slti) and in the data (floats). The vblanks a step (3 -> 2) is one of them.

    rd.py framerate --us SLUS_215.01 --eu SLES_545.87 [--fps 30|60] [--pnach out.pnach]

--fps 60 extrapolates (the same law three times instead of one and a half); not right yet (docs/FRAMERATE.md).
"""
import argparse, difflib, math, struct, sys

def segments(path):
    b = open(path, "rb").read()
    ph, n = struct.unpack_from("<I", b, 0x1C)[0], struct.unpack_from("<H", b, 0x2C)[0]
    for i in range(n):
        t, off, va, pa, fs, ms = struct.unpack_from("<6I", b, ph + 32 * i)
        if t == 1 and fs:
            d = b[off:off + fs]
            return va, list(struct.unpack("<%dI" % (len(d) // 4), d[:len(d) // 4 * 4]))
    sys.exit(f"{path}: no loadable code")

def funcs(w):
    starts = [i for i, x in enumerate(w) if (x & 0xFFFF0000) == 0x27BD0000 and (x & 0x8000)]
    return list(zip(starts, starts[1:] + [len(w)]))

def mask(w):
    op = w >> 26
    if op in (2, 3): return w & 0xFC000000
    if op in (1, 4, 5, 6, 7, 0x14, 0x15, 0x16, 0x17): return w
    return w & 0xFFFF0000 if op >= 8 else w

fl = lambda v: struct.unpack("<f", struct.pack("<I", v & 0xFFFFFFFF))[0]
fw = lambda f: struct.unpack("<I", struct.pack("<f", f))[0]
RATIOS = [1.5, 2 / 3, 4 / 9, 0.467, 1.6, 1.333, 1.25, 1.429, 0.8, 1.167, 0.75]
# not frame rate: a sound or text number, a table's size, a place, a bit mask, a PAL screen size (looked at one by one)
EXCLUDE = {0x19C390, 0x19C398, 0x209670, 0x24B68C, 0x348728, 0x144FDC}
fpsish = lambda r: any(abs(r - x) < 0.012 for x in RATIOS)
isfloat = lambda v: 0x30000000 < (v & 0x7FFFFFFF) < 0x50000000

def scale(vu, ve, flt, fps):
    if fps == 30: return ve
    a, b = (fl(vu), fl(ve)) if flt else (vu, ve)
    if a == 0 or b == 0 or (a < 0) != (b < 0): return ve
    if flt and 0 < a < 1 and 0 < b < 1 and abs(math.log(b) / math.log(a) - 2 / 3) < 0.03:
        return fw(a ** (1 / 3))
    # the law behind the European value: x(30/20)^n with n = +-1 or +-2, or x(25/20)^n (a few were tuned for the PAL TV's 25);
    # the one nearest in log terms (the European ints are rounded: 5 -> 8 is x1.5 = 7.5), then the same law at 60 (x3^n, x(60/20)^n)
    r = math.log(b / a)
    laws = [(n * math.log(1.5), n) for n in (1, -1, 2, -2)] + [(n * math.log(1.25), n) for n in (1, -1)]
    _, n = min(laws, key=lambda t: abs(t[0] - r))
    v = a * 3.0 ** n
    return fw(v) if flt else int(round(v))

def code_words(ub, uw, eb, ew, fps, similar=False):
    words, notes = {}, []
    rt, rs = (lambda w: (w >> 16) & 31), (lambda w: (w >> 21) & 31)
    for (a, b), (c, d) in zip(funcs(uw), funcs(ew)):
        if b - a == d - c:
            # (overlays: when the two files' functions do not line up, a pair of the same length may still be two different functions)
            if similar and sum(mask(uw[a + k]) == mask(ew[c + k]) for k in range(b - a)) < 0.9 * (b - a): continue
            pairs = [(k, k) for k in range(b - a)]
        else:
            # v0.10.12: a pair of different lengths (the European one has a few words more or fewer) was left out whole; the
            # animation's 20 steps a second (0x16E800) is in one. Its words are lined up where they match (the immediates left
            # out), in runs of 6 or more; a frame rate number is looked for in those runs only
            if similar: continue
            mu = [mask(uw[a + k]) for k in range(b - a)]
            me = [mask(ew[c + k]) for k in range(d - c)]
            sm = difflib.SequenceMatcher(None, mu, me, autojunk=False)
            blocks = [m for m in sm.get_matching_blocks() if m.size >= 6]
            if sum(m.size for m in blocks) < 0.8 * min(b - a, d - c): continue
            pairs = [(m.a + i, m.b + i) for m in blocks for i in range(m.size)]
        lu, le = {}, {}

        def lone(r):
            # a float made by a lui alone (its low half 0, as 20.0 is 0x41A00000): v0.10.12, checked whenever the register is
            # used again for another lui, not only at the function's end (the animation's steps a second, 20.0 at 0x16E800, was
            # missed so: at 30 and 60 the characters' clips played 1.5 and 3 times too fast)
            if r not in lu or r not in le: return
            ua, uh = lu[r]
            if uh != le[r] and not 0x10 <= uh <= 0x90 and ua not in EXCLUDE:
                vu, ve = uh << 16, le[r] << 16
                if fl(vu) and isfloat(vu) and isfloat(ve) and fpsish(fl(ve) / fl(vu)):
                    nv = scale(vu, ve, True, fps)
                    words[ua] = (uw[(ua - ub) // 4] & 0xFFFF0000) | ((nv >> 16) & 0xFFFF)
                    notes.append((ua, "float %g -> %g" % (fl(vu), fl(nv & 0xFFFF0000))))

        last = None
        for k, ke in pairs:
            if last is not None and (k != last[0] + 1 or ke != last[1] + 1):   # a gap: what the registers held is not known
                for r in list(lu): lone(r)
                lu, le = {}, {}
            last = (k, ke)
            x, y = uw[a + k], ew[c + ke]
            ua = ub + 4 * (a + k)
            if x >> 26 != y >> 26: continue
            op = x >> 26
            if op == 0xF:
                if rt(x) == rt(y): lone(rt(x))
                lu[rt(x)] = (ua, x & 0xFFFF); le[rt(y)] = y & 0xFFFF
                continue
            if op in (0xD, 9) and rs(x) == rt(x) and rt(x) in lu and rs(y) == rt(y) and rt(y) in le:
                (hia, uh), eh = lu.pop(rt(x)), le.pop(rt(y))
                sx = lambda h, l: ((h << 16) + ((l ^ 0x8000) - 0x8000)) & 0xFFFFFFFF if op == 9 else (h << 16) | l
                vu, ve = sx(uh, x & 0xFFFF), sx(eh, y & 0xFFFF)
                if vu == ve or hia in EXCLUDE or not (isfloat(vu) and isfloat(ve)) or not fpsish(fl(ve) / fl(vu)): continue
                nv = scale(vu, ve, True, fps)
                nhi, nlo = (nv >> 16) & 0xFFFF, nv & 0xFFFF
                if op == 9 and nlo & 0x8000: nhi = (nhi + 1) & 0xFFFF
                words[hia] = (uw[(hia - ub) // 4] & 0xFFFF0000) | nhi
                words[ua] = (x & 0xFFFF0000) | nlo
                notes.append((hia, "float %g -> %g" % (fl(vu), fl(nv))))
                continue
            if op in (9, 0xD) and rs(x) == 0 and x != y and ua not in EXCLUDE:
                vu = (x & 0xFFFF) if op == 0xD else ((x & 0xFFFF) ^ 0x8000) - 0x8000
                ve = (y & 0xFFFF) if op == 0xD else ((y & 0xFFFF) ^ 0x8000) - 0x8000
                if vu and fpsish(ve / vu):
                    nv = scale(vu, ve, False, fps)
                    words[ua] = (x & 0xFFFF0000) | (nv & 0xFFFF); notes.append((ua, "li %d -> %d" % (vu, nv)))
                continue
            if op in (0xA, 0xB) and x != y and ua not in EXCLUDE:
                vu, ve = ((x & 0xFFFF) ^ 0x8000) - 0x8000, ((y & 0xFFFF) ^ 0x8000) - 0x8000
                if vu and fpsish(ve / vu):
                    nv = scale(vu, ve, False, fps)
                    words[ua] = (x & 0xFFFF0000) | (nv & 0xFFFF); notes.append((ua, "slti %d -> %d" % (vu, nv)))
        for r in list(lu):
            lone(r)
    return words, notes

def data_words(ub, uw, eb, ew, fps, start=0x380000, W=1024):
    words, notes = {}, []
    i, prev = (start - ub) // 4, 0
    while i + W < len(uw):
        blk, best = uw[i:i + W], None
        for off in sorted(range(-0x100, 0x101), key=lambda o: abs(o - prev)):
            j = i + off
            if j < 0 or j + W > len(ew): continue
            m = sum(1 for p, q in zip(blk, ew[j:j + W]) if p == q)
            if best is None or m > best[1]: best = (off, m)
            if m > W * 0.9: break
        off, m = best; prev = off
        if m > W * 0.5:
            for k, (a, b) in enumerate(zip(blk, ew[i + off:i + off + W])):
                if a != b and isfloat(a) and isfloat(b) and fpsish(fl(b) / fl(a)):
                    ua = ub + 4 * (i + k)
                    words[ua] = scale(a, b, True, fps); notes.append((ua, "data %g -> %g" % (fl(a), fl(words[ua]))))
        i += W
    return words, notes

def int_scale(a, b, fps):
    """A whole number in the data that changed with the frame rate (20 -> 30: a count of steps x1.5, a step's amount /1.5, the
    European one rounded up as they did: 5 -> 8, 7 -> 10, 1 -> 2): its value at `fps`, or None. (v0.10.66: until then only the
    floats of the data were compared, and some 300 waits stayed at 20 steps a second.)"""
    if not (0 < abs(a) < 100000 and 0 < abs(b) < 100000) or (a < 0) != (b < 0): return None
    if abs(b) > abs(a) and abs(b - 1.5 * a) <= 0.51 or (a, b) in ((14, 20), (10, 14)): n = 1
    elif abs(b) < abs(a) and abs(b - a / 1.5) <= 0.51 and abs(a) >= 30: n = -1
    elif (a, b) == (6, 8): n = 1
    else: return None
    return b if fps == 30 else int(round(a * 3.0 ** n))

def int_word(a, b, fps):
    """The same for a word: one whole number, or two halves (tables of shorts). None: not a frame-rate change."""
    s = lambda v: v - (1 << 32) if v >> 31 else v
    r = int_scale(s(a), s(b), fps)
    if r is not None: return r & 0xFFFFFFFF
    out, any_ = 0, False
    for sh in (0, 16):
        p, q = ((((v >> sh) & 0xFFFF) ^ 0x8000) - 0x8000 for v in (a, b))
        if p != q:
            r = int_scale(p, q, fps) if abs(p) < 4096 and abs(q) < 4096 else None
            if r is None: return None
            p, any_ = r, True
        out |= (p & 0xFFFF) << sh
    return out if any_ else None

def data_ints(ub, uw, eb, ew, fps, start=0x380000, W=48):
    """The whole numbers of the program's data (small blocks lined up one after the other: the texts' lengths move them)."""
    ptr = lambda v: 0x100000 <= v < 0x1000000
    same = lambda p, q: p == q or (ptr(p) and ptr(q) and abs(p - q) < 0x20000)
    words, notes, prev, i = {}, [], 0, (start - ub) // 4
    while i + W < len(uw):
        blk, best = uw[i:i + W], None
        if any(blk):
            for off in sorted(range(-0x900, 0x901), key=lambda o: abs(o - prev)):
                j = i + off
                if j < 0 or j + W > len(ew): continue
                m = sum(1 for p, q in zip(blk, ew[j:j + W]) if same(p, q)) - abs(off - prev) * 0.0005
                if best is None or m > best[1]: best = (off, m)
                if m > W * 0.93: break
            # (a table whose every entry changed matches nowhere: taken where the block before it lay, if all that differs there is
            # a frame-rate change)
            j = i + prev
            every = 0 <= j and j + W <= len(ew) and all(same(a, b) or int_word(a, b, fps) is not None for a, b in zip(blk, ew[j:j + W]))
            if every or best and best[1] > W * 0.6:
                if not every: prev = best[0]
                for k, (a, b) in enumerate(zip(blk, ew[i + prev:i + prev + W])):
                    if same(a, b): continue
                    v = int_word(a, b, fps)
                    if v is None and isfloat(a) and isfloat(b) and (fl(a), fl(b)) in ((17.0, 25.0), (10.0, 14.0)):
                        v = b if fps == 30 else fw(fl(a) * 3)
                    if v is not None and v != a:
                        ua = ub + 4 * (i + k)
                        words[ua] = v; notes.append((ua, "data %s -> %s" % ((("%g" % fl(a), "%g" % fl(v)) if isfloat(a) else ("%d" % a, "%d" % v) if a < 65536 else ("%X" % a, "%X" % v)))))
        i += W
    return words, notes

def overlay_words(usd, eud, fps):
    """One code overlay (MWo3, OVERLAY\\DISC\\*.BIN): {offset in the file: new word} and notes. The European overlays are the US
    ones built for 30 against the European program (their calls and pointers into it moved: those are left alone, the law below
    only takes words whose change is a frame rate one). Data: the floats in the overlay's data part, when it has the same size."""
    if usd[:4] != b"MWo3" or eud[:4] != b"MWo3":
        return {}, []
    _, _, load, text, data, _, _, _ = struct.unpack_from("<8I", usd, 0)
    _, _, eload, etext, edata, _, _, _ = struct.unpack_from("<8I", eud, 0)
    uw = list(struct.unpack("<%dI" % (len(usd) // 4), usd[:len(usd) // 4 * 4]))
    ew = list(struct.unpack("<%dI" % (len(eud) // 4), eud[:len(eud) // 4 * 4]))
    base, ebase = load + 0x40, eload + 0x40
    cw, cn = code_words(base, uw[0x10:0x10 + text // 4], ebase, ew[0x10:0x10 + etext // 4], fps, similar=True)
    words, notes = {a - load: w for a, w in cw.items()}, [(a - load, n) for a, n in cn]
    ud, ed = uw[0x10 + text // 4:], ew[0x10 + etext // 4:]
    if len(ud) == len(ed):
        for k, (x, y) in enumerate(zip(ud, ed)):
            if x != y and isfloat(x) and isfloat(y) and fpsish(fl(y) / fl(x)):
                off = 0x40 + text + 4 * k
                words[off] = scale(x, y, True, fps)
                notes.append((off, "data %g -> %g" % (fl(x), fl(words[off]))))
            elif x != y and not (0x100000 <= x < 0x2000000) and x < 0x10000 and y < 0x10000:   # (v0.10.66: the whole numbers)
                v = int_word(x, y, fps)
                if v is not None and v != x:
                    off = 0x40 + text + 4 * k
                    words[off] = v
                    notes.append((off, "data %d -> %d" % (x, v)))
    return words, notes


def apply_words(data, words):
    out = bytearray(data)
    for off, w in words.items():
        struct.pack_into("<I", out, off, w)
    return bytes(out)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--us", required=True); ap.add_argument("--eu", required=True)
    ap.add_argument("--fps", type=int, default=30, choices=(30, 60)); ap.add_argument("--pnach")
    a = ap.parse_args(argv)
    ub, uw = segments(a.us); eb, ew = segments(a.eu)
    cw, cn = code_words(ub, uw, eb, ew, a.fps)
    dw, dn = data_words(ub, uw, eb, ew, a.fps)
    iw, in_ = data_ints(ub, uw, eb, ew, a.fps)
    dw, dn = {**iw, **dw}, dn + in_
    words = {**cw, **dw}
    print(f"{len(cw)} code words, {len(dw)} data words for {a.fps} steps a second", file=sys.stderr)
    if a.pnach:
        notes = dict(cn + dn)
        with open(a.pnach, "w", newline="\r\n") as f:
            for ad in sorted(words):
                f.write("patch=1,EE,%08X,word,%08X%s\n" % (ad, words[ad], ("  // " + notes[ad]) if ad in notes else ""))
    return 0

if __name__ == "__main__":
    sys.exit(main())
