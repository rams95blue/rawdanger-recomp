#!/usr/bin/env python3
"""rd_symbols.py: what is known about an address of Raw Danger's US program (SLUS-21501), or where a word is.

    rd.py sym 0x2CBD10        the symbol at or before it (tools/rd_symbols.txt) and every line of docs/*.md that names it
    rd.py sym camera          the symbols whose name or note has the word, and the docs' lines with an address and the word
    rd.py sym list            the whole map, by address
    rd.py sym unnamed         addresses the docs name that the map does not have yet (to add to tools/rd_symbols.txt)

The map is kept by hand (address, name, note: tab-separated); the docs are read each time, so nothing goes stale.
"""
import glob, os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ADDR = re.compile(r"0x([0-9A-Fa-f]{5,8})\b")
LO, HI = 0x100000, 0x800000   # the program, its data and the overlays' place: not offsets into a block or IOP addresses


def load_map():
    syms = []
    for line in open(os.path.join(ROOT, "tools", "rd_symbols.txt"), encoding="utf-8"):
        if not line.startswith("0x"): continue
        parts = line.rstrip("\n").split("\t")
        syms.append((int(parts[0], 16), parts[1] if len(parts) > 1 else "", parts[2] if len(parts) > 2 else ""))
    return sorted(syms)


def doc_lines():
    for f in sorted(glob.glob(os.path.join(ROOT, "docs", "*.md"))):
        for n, line in enumerate(open(f, encoding="utf-8"), 1):
            yield os.path.basename(f), n, line.rstrip("\n")


def mentions(line):
    return [int(m.group(1), 16) for m in ADDR.finditer(line) if LO <= int(m.group(1), 16) < HI]


def short(line, at=None, width=150):
    line = line.strip()
    if at is None or len(line) <= width: return line[:width]
    i = max(0, line.lower().find(at.lower()) - width // 3)
    return ("..." if i else "") + line[i:i + width] + ("..." if i + width < len(line) else "")


def by_address(a, syms):
    exact = [s for s in syms if s[0] == a]
    before = [s for s in syms if s[0] <= a]
    if exact:
        for s in exact: print(f"0x{s[0]:08X}  {s[1]}  {s[2]}")
    elif before:
        s = before[-1]
        print(f"not in the map; the nearest before it: 0x{s[0]:08X} {s[1]} (+0x{a - s[0]:X}: the same function only if it is that long)")
    else:
        print("not in the map")
    hits = [(f, n, l) for f, n, l in doc_lines() if a in mentions(l)]
    print(f"\n{len(hits)} line(s) of the docs name it:" if hits else "\nthe docs do not name it")
    for f, n, l in hits: print(f"  {f}:{n}  {short(l, '%X' % a)}")


def by_word(w, syms):
    lw = w.lower()
    found = [s for s in syms if lw in s[1].lower() or lw in s[2].lower()]
    for s in found: print(f"0x{s[0]:08X}  {s[1]}  {s[2]}")
    if not found: print("no symbol has it")
    hits = [(f, n, l) for f, n, l in doc_lines() if lw in l.lower() and mentions(l)]
    print(f"\n{len(hits)} line(s) of the docs have it next to an address:" if hits else "\nno line of the docs has it next to an address")
    for f, n, l in hits[:60]: print(f"  {f}:{n}  {short(l, w)}")
    if len(hits) > 60: print(f"  ... and {len(hits) - 60} more")


def unnamed(syms):
    known = {s[0] for s in syms}
    first = {}
    for f, n, l in doc_lines():
        for a in mentions(l):
            if a not in known and a not in first: first[a] = (f, n, l)
    for a in sorted(first):
        f, n, l = first[a]
        print(f"0x{a:08X}  {f}:{n}  {short(l, '%X' % a, 110)}")
    print(f"\n{len(first)} address(es) named in the docs and not in tools/rd_symbols.txt")


def main(argv):
    syms = load_map()
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__); return 0
    if argv[0] in ("--list", "list"):
        for s in syms: print(f"0x{s[0]:08X}  {s[1]:<24} {s[2]}")
        print(f"\n{len(syms)} symbols"); return 0
    if argv[0] in ("--unnamed", "unnamed"):
        unnamed(syms); return 0
    q = argv[0]
    try:
        a = int(q, 16)
        if q.lower().startswith("0x") or re.fullmatch(r"[0-9A-Fa-f]{5,8}", q):
            by_address(a, syms); return 0
    except ValueError:
        pass
    by_word(" ".join(argv), syms)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
