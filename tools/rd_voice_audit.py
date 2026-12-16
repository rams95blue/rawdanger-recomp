#!/usr/bin/env python3
"""Which spoken lines of Raw Danger have a recording, on each disc (v0.10.25).

Every line a character says is a message record in its map's program (OVERLAY\\...\\*.BIN): a 0x20-byte structure holding a
pointer to the text, a pointer to the voice's name (MES_aa_bb_cc_nnn_EVE, ..._LOOK, HY_..., or none), the value 1, a number,
and flags. The game plays VOICE\\<name>.VOI from the disc's voice archive (STR\\STR.FAT / STR.DAT) when the record names one.
This tool reads every map program of both discs, follows the structures, and checks each named line against each disc's
voice index:

  voiced on both        the line is heard in both languages
  US only / JP only     a recording exists in one language only
  silent in US / JP     the script of that version uses the line, its disc has no recording for it
  no voice name         a line the game never voices (written to be read)

It writes voice_audit.csv (one row a line: name, the maps that use it, recorded on US / JP, used by US / JP, the English and
the Japanese text) and prints the counts. The CSV is the list of lines to dub: the text to say, in which language, and the
name the recording must have (VOICE\\<name>.VOI in STR.DAT) for the game to find it.

  python tools/rd_voice_audit.py --us US.iso --jp JP.iso --out FOLDER
"""
import argparse
import collections
import csv
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rd_hybrid import Iso, read_fat, voi_info  # noqa: E402
import numpy as np  # noqa: E402
from rd_subtitles import NAME_RE, texty, read_file  # noqa: E402
import rd_jp_overrides  # noqa: E402


def overlay_base(data):
    """the address a map program is loaded at. The message structures hold a text pointer, then a name pointer, then 1: the
    base is the value that puts the most name pointers on a voice name AND their text pointers on a spoken line (with names
    alone, a base one string off also scores: the strings alternate text, name, text, name)"""
    names = [o for o in range(0, len(data) - 4, 4) if data[o:o + 4] == b"MES_" or data[o:o + 3] == b"HY_"]
    if not names:
        return None
    words = struct.unpack_from("<%dI" % (len(data) // 4), data)
    pairs = [(words[i], words[i + 1]) for i in range(len(words) - 2)
             if words[i + 2] == 1 and 0x100000 < words[i + 1] < 0x2000000 and 0 < words[i + 1] - words[i] < 0x400]
    votes = collections.Counter()
    for _, p in pairs:
        for o in names:
            votes[p - o] += 1
    best, best_n = None, 0
    for base, _ in votes.most_common(8):
        n = 0
        for t, p in pairs:
            text, name = cstring(data, t - base), cstring(data, p - base)
            if text and name and texty(text) and NAME_RE.fullmatch(name + b"\0"):
                n += 1
        if n > best_n:
            best, best_n = base, n
    return best if best_n >= 3 else None


def cstring(data, offset):
    if not 0 <= offset < len(data):
        return None
    end = data.find(b"\0", offset)
    return data[offset:end] if end >= 0 else None


def messages(data, speakers=False):
    """(voice name or None, text bytes) for each message structure of one map program (with speakers=True, also the speaker:
    the low byte of the structure's first word, the flags before its text, is the speaking character's number in the characters'
    table, 0xFF none; docs/CHARACTERS.md, docs/UI.md. Before v0.10.28 the word after the structure was read, the next line's
    flags: about half the lines of a conversation got the next speaker)"""
    base = overlay_base(data)
    if base is None:
        return []
    out = []
    words = struct.unpack_from("<%dI" % (len(data) // 4), data)
    for i in range(1, len(words) - 8):
        if words[i + 2] != 1:
            continue
        text = cstring(data, words[i] - base)
        if text is None or not texty(text) or NAME_RE.fullmatch(text + b"\0"):
            continue
        name = None
        if words[i + 1]:
            n = cstring(data, words[i + 1] - base)
            if n is None or not NAME_RE.fullmatch(n + b"\0"):
                continue          # not a message structure
            name = n.decode("ascii")
        out.append((name, text, words[i - 1] & 0xFF) if speakers else (name, text))
    return out


def names_table(path):
    """The US program's table of character names (0x406628, 0x14 bytes an entry: label, surname, first name, flags, number =
    character + 1): {character: "First Surname / Label"}. Empty for a disc whose program does not have it there."""
    iso = Iso(path)
    files = {p.upper(): (ext, size) for p, ext, size, _ in iso.files()}
    hit = files.get("/SLUS_215.01")
    if not hit:
        return {}
    elf = iso.bytes(*hit)
    phoff, phnum = struct.unpack_from("<I", elf, 0x1C)[0], struct.unpack_from("<H", elf, 0x2C)[0]
    segs = []
    for k in range(phnum):
        ptype, off, vaddr, _, filesz = struct.unpack_from("<5I", elf, phoff + 32 * k)
        if ptype == 1:
            segs.append((vaddr, off, filesz))

    def at(v):
        for vaddr, off, filesz in segs:
            if vaddr <= v < vaddr + filesz:
                return off + v - vaddr
        return None

    def text(v):
        o = at(v)
        if o is None:
            return None
        e = elf.find(b"\0", o)
        return elf[o:e].decode("latin-1").strip()

    out = {}
    a = 0x406628
    while True:
        o = at(a)
        if o is None:
            break
        label_p, sur_p, first_p, _, number = struct.unpack_from("<5I", elf, o)
        label, sur, first = text(label_p), text(sur_p), text(first_p)
        if label is None or sur is None or first is None:
            break
        if 0 < number < 1000:
            who = sur if first in ("", sur) or first in sur else first + " " + sur
            out[number - 1] = who + (" / " + label if label and label != sur else "")
        a += 0x14
    return out


def disc(path):
    iso = Iso(path)
    files = {p.upper(): (ext, size) for p, ext, size, _ in iso.files()}
    ext, size = files["/STR/STR.FAT"]
    voiced = {}                              # name -> (seconds, loudest sample 0 ... 32767)
    dat_ext, _ = files["/STR/STR.DAT"]
    for name, off, length in read_fat(iso.bytes(ext, size), path):
        n = name.upper()
        if not (n.startswith("VOICE\\") and n.endswith(".VOI")):
            continue
        iso.f.seek(dat_ext * 2048 + off)
        data = iso.f.read(length)
        info = voi_info(data[:12])
        seconds, peak = 0.0, 0
        if info:
            ch, samples, flag = info
            pcm = np.frombuffer(data[2048:2048 + (len(data) - 2048) // 2 * 2], dtype="<i2")
            peak = int(np.abs(pcm.astype(np.int32)).max()) if pcm.size else 0
            seconds = samples / ch / (48000.0 if flag == 0 else 24000.0)
        voiced[name[6:-4]] = (seconds, peak)
    used = collections.defaultdict(set)      # name -> maps
    text = {}
    speaker = collections.defaultdict(set)   # name -> the characters who say it
    unnamed = []                             # (map, text) with no voice name
    arc = rd_jp_overrides.Iso(path)          # the map programs are in the game's ROOT archive (ROOT.FAT / ROOT.DAT)
    ents, de = rd_jp_overrides.root(arc)
    for p in sorted(ents):
        if not (p.upper().startswith("OVERLAY\\") and p.upper().endswith(".BIN")):
            continue
        m = p.split("\\")[-1][:-4]
        for name, t, who in messages(read_file(arc, ents, de, p), speakers=True):
            if name is None:
                unnamed.append((m, t))
            else:
                used[name].add(m)
                text.setdefault(name, t)
                if who != 0xFF:
                    speaker[name].add(who)
    disc.speakers = getattr(disc, "speakers", {})
    for n, w in speaker.items():
        disc.speakers.setdefault(n, set()).update(w)
    return voiced, used, text, unnamed


def decode(t, jp):
    if t is None:
        return ""
    try:
        return t.decode("shift_jis" if jp else "latin-1").replace("\n", " / ")
    except UnicodeDecodeError:
        return t.decode("latin-1", "replace").replace("\n", " / ")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--us", required=True)
    ap.add_argument("--jp", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    who = names_table(a.us)
    us_voiced, us_used, us_text, us_unnamed = disc(a.us)
    jp_voiced, jp_used, jp_text, jp_unnamed = disc(a.jp)
    os.makedirs(a.out, exist_ok=True)
    names = sorted(set(us_used) | set(jp_used) | set(us_voiced) | set(jp_voiced))
    counts = collections.Counter()
    path = os.path.join(a.out, "voice_audit.csv")
    with open(path, "w", newline="", encoding="utf-8-sig") as f:
        w = csv.writer(f)
        w.writerow(["name", "status", "recorded_us", "recorded_jp", "used_by_us", "used_by_jp", "seconds_us", "seconds_jp", "loudest_us", "loudest_jp", "maps", "english", "japanese",
                    "speaker", "speaker_name"])
        spk = getattr(disc, "speakers", {})
        for n in names:
            rus, rjp = n in us_voiced, n in jp_voiced
            uus, ujp = n in us_used, n in jp_used
            if uus and not rus:
                status = "silent in US" + (" (JP has it)" if rjp else "")
            elif ujp and not rjp:
                status = "silent in JP" + (" (US has it)" if rus else "")
            elif not uus and not ujp:
                status = "recorded, used by neither script"
            elif rus and rjp:
                status = "voiced on both"
            elif rus:
                status = "English only"
            else:
                status = "Japanese only"
            # a recording that is there but says nothing: under a fifth of a second, or never louder than about -40 dB
            for lang, rec, used in (("US", us_voiced.get(n), uus), ("JP", jp_voiced.get(n), ujp)):
                if rec and used and (rec[0] < 0.2 or rec[1] < 330):
                    status += "; %s recording near silent" % lang
            counts[status] += 1
            su, sj = us_voiced.get(n, (0, 0)), jp_voiced.get(n, (0, 0))
            w.writerow([n, status, int(rus), int(rjp), int(uus), int(ujp), "%.2f" % su[0], "%.2f" % sj[0], su[1], sj[1], " ".join(sorted(us_used.get(n, set()) | jp_used.get(n, set()))),
                        decode(us_text.get(n), False), decode(jp_text.get(n), True),
                        " ".join(str(x) for x in sorted(spk.get(n, ()))), "; ".join(who.get(x, "") for x in sorted(spk.get(n, ())))])
        for lang, rows in (("US", us_unnamed), ("JP", jp_unnamed)):
            for m, t in rows:
                counts["no voice name (%s)" % lang] += 1
                w.writerow(["", "no voice name (%s)" % lang, 0, 0, int(lang == "US"), int(lang == "JP"), "", "", "", "", m,
                            decode(t, False) if lang == "US" else "", decode(t, True) if lang == "JP" else ""])
    # the lines to dub: what a script uses and its disc does not say (no recording, or a silent one)
    dub = os.path.join(a.out, "dub_targets.csv")
    with open(path, encoding="utf-8-sig") as f, open(dub, "w", newline="", encoding="utf-8-sig") as g:
        rows = list(csv.DictReader(f))
        w = csv.writer(g)
        w.writerow(["language_to_dub", "voice_file", "why", "maps", "english", "japanese", "seconds_of_the_other_language", "notes", "speaker", "speaker_name"])
        for r in rows:
            if not r["name"]:
                continue
            if "US recording near silent" in r["status"] or r["status"].startswith("silent in US"):
                w.writerow(["English", "VOICE\\%s.VOI" % r["name"], "the US disc's recording is silent" if r["recorded_us"] == "1" else "no US recording",
                            r["maps"], r["english"], r["japanese"], r["seconds_jp"],
                            "[PL] / [PIF,n] / [PIL,n] in the text are the hero's or a character's name, chosen in play" if "[P" in r["english"] else "",
                            r["speaker"], r["speaker_name"]])
            elif "JP recording near silent" in r["status"] or r["status"].startswith("silent in JP"):
                w.writerow(["Japanese", "VOICE\\%s.VOI" % r["name"], "the JP disc's recording is silent" if r["recorded_jp"] == "1" else "no JP recording",
                            r["maps"], r["english"], r["japanese"], r["seconds_us"], "", r["speaker"], r["speaker_name"]])
            elif r["status"] == "Japanese only" and r["used_by_jp"] == "1":
                w.writerow(["English (optional)", "VOICE\\%s.VOI" % r["name"], "a Japanese scene the US release rewrote (its US script never plays this name)",
                            r["maps"], "", r["japanese"], r["seconds_jp"], "would need the Japanese scene restored to be heard", r["speaker"], r["speaker_name"]])
    print("wrote", dub)
    for k, v in sorted(counts.items(), key=lambda x: -x[1]):
        print("%6d  %s" % (v, k))
    print("wrote", path)


if __name__ == "__main__":
    main()
