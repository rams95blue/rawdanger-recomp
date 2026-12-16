#!/usr/bin/env python3
"""The game's text lines that have no voice, with who says them: for the AI dub of unvoiced lines (dub/dub.py text).

NOT READY YET: the dub of unvoiced lines (dub/UNVOICED_LINES.bat) is work in progress.

A message record of a map program (OVERLAY\\*.BIN in the ROOT archive) is 8 words: the flags, the text, the voice file's name
(0: none), 1 (voiced) or 0, a number (-1 for most unvoiced ones) and three zeros (v0.10.28: the flags come FIRST, before the text;
read from the game's message window, docs/UI.md. Before v0.10.28 this tool took the next record's flags, which gave about half the
lines of a conversation the next speaker). The flags' low byte is the speaking
character's number in the characters' table (docs/CHARACTERS.md), 0xFF none; the next byte 0xFF goes with it; byte 2 is the
kind: 0 a line said or thought (an examined thing, a talk), 2 a choice (the answers offered on screen: not said), 1 others
(announcements, notices). Measured on the US disc: 2,825 unvoiced records, 1,209 kind 0 with no speaker, 842 kind 0 with one,
589 choices.

Who says a line:
  - the record's speaker, when it has one (Joshua's thoughts, Stephanie, the customers, Sophia, Sierra...);
  - kind 0 with no speaker: the hero being played. In map Mn_.. that is chapter n's hero, character n-1 (1 Joshua 0, 2 Amber 1,
    3 Isaac 2, 4 Paige 3, 5 Ivan 4, 6 Keith 5: the maps' own examined lines carry those numbers). In the AREA maps (shared by
    the heroes) it is left to the game: the engine looks the line up for whoever is played;
  - not said: choices, announcements and notices ("Please proceed to...", "... obtained", signs in quotes), lines with no
    letters.

Each line's key is the CRC-32 of its US text (the bytes the US program shows) and the speaker's number: KEY = CCCCCCCC-SS,
SS the record's speaker or, for "the hero being played", the hero's number. The engine computes the same key when the box
opens (the record's speaker, or the player's number when it has none) and plays dub\\final_text\\en|ja\\KEY.wav.

The Japanese text of each line comes from the Japanese disc's record at the same place: the two discs' unvoiced records of a
map, lined up by their kinds and speakers.

  python tools/rd_text_lines.py --us US.iso --jp JP.iso --out dub/data
writes text_lines.csv (key, map, kind, speaker, speaker_name, how, english, japanese, voice) and prints a summary.
"""
import argparse
import collections
import csv
import difflib
import os
import re
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rd_jp_overrides  # noqa: E402
from rd_subtitles import NAME_RE, texty, read_file  # noqa: E402
from rd_voice_audit import overlay_base, cstring, names_table, decode  # noqa: E402

HEROES = {1: 0, 2: 1, 3: 2, 4: 3, 5: 4, 6: 5}          # chapter -> the hero's character number
NOT_SAID = re.compile(r"^\s*\"|^\s*\[\[|obtained|^Please proceed|evacuation (is|was) (issued|ordered)|^Attention|^\[C,\d+\]", re.I)


def unvoiced(path):
    """map -> [(record's word index, flags, text bytes)] in the program's order"""
    arc = rd_jp_overrides.Iso(path)
    ents, de = rd_jp_overrides.root(arc)
    out = collections.OrderedDict()
    for p in sorted(ents):
        if not (p.upper().startswith("OVERLAY\\") and p.upper().endswith(".BIN")):
            continue
        data = read_file(arc, ents, de, p)
        base = overlay_base(data)
        if base is None:
            continue
        words = struct.unpack_from("<%dI" % (len(data) // 4), data)
        rows = []
        for i in range(1, len(words) - 8):
            if words[i + 1] or words[i + 2] or words[i + 3] != 0xFFFFFFFF:
                continue
            if not (base <= words[i] < base + len(data)):
                continue
            t = cstring(data, words[i] - base)
            if t is None or not texty(t) or NAME_RE.fullmatch(t + b"\0"):
                continue
            rows.append((i, words[i - 1], t))   # the record's own flags: the word before its text
        out[p.split("\\")[-1][:-4]] = rows
    return out


def names_jp(path):
    """the Japanese program's table of names (the same 5-word entries as the US one, found by its first two entries' flags and
    numbers): {number: (surname, first name)} in Shift-JIS. In the Japanese original the heroes have Japanese names (Joshua
    is 篠原一弥, Amber 佐伯優子, Stephanie 藤宮春香...)."""
    from rd_hybrid import Iso
    iso = Iso(path)
    files = {p.upper(): (e, s) for p, e, s, _ in iso.files()}
    prog = next((k for k in files if re.fullmatch(r"/SLPS_\d{3}\.\d{2}", k)), None)
    if not prog:
        return {}
    elf = iso.bytes(*files[prog])
    phoff, phnum = struct.unpack_from("<I", elf, 0x1C)[0], struct.unpack_from("<H", elf, 0x2C)[0]
    segs = [struct.unpack_from("<5I", elf, phoff + 32 * k) for k in range(phnum)]
    segs = [(va, off, fs) for t, off, va, _, fs in segs if t == 1]

    def at(v):
        for va, off, fs in segs:
            if va <= v < va + fs:
                return off + v - va
        return None

    def text(v):
        o = at(v)
        return elf[o:elf.find(b"\0", o)].decode("shift_jis", "replace").strip() if o is not None else None

    w = lambda o: struct.unpack_from("<I", elf, o)[0]
    for o in range(0, len(elf) - 0x40, 4):
        if w(o + 12) == 0xF and w(o + 16) == 1 and w(o + 32) == 0xF and w(o + 36) == 2:
            out = {}
            while o + 20 <= len(elf):
                sur, first = text(w(o + 4)), text(w(o + 8))
                if sur is None or first is None:
                    break
                if 0 < w(o + 16) < 1000:
                    out[w(o + 16)] = (sur, first)
                o += 0x14
            return out
    return {}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--us", required=True)
    ap.add_argument("--jp", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    who = names_table(a.us)
    us, jp = unvoiced(a.us), unvoiced(a.jp)
    os.makedirs(a.out, exist_ok=True)
    counts = collections.Counter()
    seen = set()
    path = os.path.join(a.out, "text_lines.csv")
    with open(path, "w", newline="", encoding="utf-8-sig") as f:
        w = csv.writer(f)
        w.writerow(["key", "map", "kind", "speaker", "speaker_name", "how", "english", "japanese", "voice", "japanese_speaker"])
        for m, rows in us.items():
            other = jp.get(m, [])
            # the Japanese records of the same map, lined up by (kind, speaker)
            sm = difflib.SequenceMatcher(a=[(fl >> 16 & 0xFF, fl & 0xFF) for _, fl, _ in rows],
                                         b=[(fl >> 16 & 0xFF, fl & 0xFF) for _, fl, _ in other], autojunk=False)
            pair = {}
            for tag, i1, i2, j1, j2 in sm.get_opcodes():
                if tag == "equal" or (tag == "replace" and i2 - i1 == j2 - j1):
                    for k in range(i2 - i1):
                        pair[i1 + k] = j1 + k
            chapter = re.match(r"M(\d)_", m)
            for k, (_, fl, t) in enumerate(rows):
                kind, spk = fl >> 16 & 0xFF, fl & 0xFF
                english = decode(t, False)
                japanese = decode(other[pair[k]][2], True) if k in pair else ""
                # the Japanese record's own speaker (it sometimes differs: the two releases changed who says a few lines)
                jfl = other[pair[k]][1] if k in pair else fl
                jspk = jfl & 0xFF
                if jspk == 0xFF and chapter and int(chapter.group(1)) in HEROES:
                    jspk = HEROES[int(chapter.group(1))]
                if kind == 2:
                    how, voice, speaker = "a choice (not said)", 0, spk
                elif kind != 0 and spk == 0xFF:
                    how, voice, speaker = "a notice (not said)", 0, spk
                elif not re.search(r"[A-Za-z]", english) or NOT_SAID.search(english):
                    how, voice, speaker = "an announcement, a sign or a notice (not said)", 0, spk
                elif spk != 0xFF:
                    how, voice, speaker = "the record's speaker", 1, spk
                elif chapter and int(chapter.group(1)) in HEROES:
                    speaker = HEROES[int(chapter.group(1))]
                    how, voice = f"the hero being played (chapter {chapter.group(1)})", 1
                else:
                    how, voice, speaker = "the hero being played (a shared map: no chapter to tell who)", 0, spk
                key = "%08X-%02X" % (zlib.crc32(t) & 0xFFFFFFFF, speaker)
                if key in seen:
                    counts["the same line again (one key)"] += 1
                    continue
                seen.add(key)
                counts[how] += 1
                if voice:
                    counts["to dub"] += 1
                w.writerow([key, m, kind, speaker if speaker != 0xFF else "", who.get(speaker, ""), how, english, japanese, voice,
                            jspk if jspk != 0xFF else ""])
    # the Japanese names, for [PL] / [PIF,n] / [PIL,n] in the Japanese texts (dub.ini [names_ja] can give their readings)
    with open(os.path.join(a.out, "names_jp.csv"), "w", newline="", encoding="utf-8-sig") as f:
        w = csv.writer(f)
        w.writerow(["number", "surname", "first_name"])
        for n, (sur, first) in sorted(names_jp(a.jp).items()):
            w.writerow([n, sur, first])
    for k, v in sorted(counts.items(), key=lambda x: -x[1]):
        print("%6d  %s" % (v, k))
    print("wrote", path)


if __name__ == "__main__":
    main()
