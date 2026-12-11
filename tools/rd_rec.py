#!/usr/bin/env python3
"""rd_rec.py: an F9 recording (reports/<date>_<time>_f<frame>_recording, v0.10.11) made readable.

    rd.py rec FOLDER                 what it holds: length, pictures, game steps a second, how far the player went, the camera
    rd.py rec FOLDER video           FOLDER/video.mp4 from the pictures, each shown as long as the game showed it (needs ffmpeg)
    rd.py rec FOLDER png [A-B]       FOLDER/png/<refresh>.png for the pictures of refreshes A to B (all if left out)
    rd.py rec FOLDER speed [N]       the game's speed every N refreshes (default 180, 3 s): real time it took against what it should,
                                     with the scene, the steps a second, and (v0.10.17 recordings) the inner resolution, the
                                     anti-aliasing and the post-processing filter, so a slow stretch shows what was on
    rd.py rec FOLDER_A FOLDER_B      the two side by side by time since each began (the same scene at 20 and at 60 steps, say):
                                     where the player, the camera and the steps part, second by second

data.csv has one row a refresh (60 a second): the frame, the milliseconds since the start, the pictures so far, then the game's
numbers (PS2_RECORD_WATCH in the runner, docs/DEBUG.md). frames/<refresh>.qoi is each new picture, named by the refresh it came at.
"""
import csv, glob, math, os, shutil, struct, subprocess, sys, zlib


def load(folder):
    path = os.path.join(folder, "data.csv")
    if not os.path.exists(path):
        sys.exit(f"{folder}: no data.csv (is it an F9 recording folder?)")
    rows = list(csv.DictReader(open(path, newline="", encoding="utf-8")))
    if not rows:
        sys.exit(f"{folder}: data.csv has no rows (the recording was cut short before its first second was written)")
    for r in rows:
        for k, v in r.items():
            try:
                r[k] = float(v) if v not in ("", None) else None
            except ValueError:
                pass
    return rows


def frames(folder):
    out = []
    for f in glob.glob(os.path.join(folder, "frames", "*.qoi")):
        try:
            out.append((int(os.path.splitext(os.path.basename(f))[0]), f))
        except ValueError:
            pass
    return sorted(out)


def steps(rows):
    """The game's steps: a step begins where the refreshes since its last picture go back to 0."""
    # (at 60 steps a second it stays 0: every refresh is a step)
    marks = [i for i in range(1, len(rows)) if rows[i].get("vblanks_since_picture") is not None
             and rows[i - 1].get("vblanks_since_picture") is not None and rows[i]["vblanks_since_picture"] <= rows[i - 1]["vblanks_since_picture"]]
    return marks


def dist(a, b, keys=("x", "y", "z")):
    if any(a.get(k) is None or b.get(k) is None for k in keys): return None
    return math.sqrt(sum((a[k] - b[k]) ** 2 for k in keys))


def summary(folder):
    rows, pics = load(folder), frames(folder)
    n = len(rows)
    if not n:
        print("no rows"); return
    secs = n / 60.0
    marks = steps(rows)
    print(f"{folder}")
    print(f"  {n} refreshes ({secs:.1f} s of game time at 60 a second), {len(pics)} pictures kept")
    if len(marks) > 1:
        per = (marks[-1] - marks[0]) / (len(marks) - 1)
        print(f"  {len(marks)} game steps: one every {per:.2f} refreshes ({60.0 / per:.1f} a second); vblanks a step (the game's word): "
              f"{sorted(set(int(r['vblanks_a_step']) for r in rows if r.get('vblanks_a_step') is not None))}")
    if "x" in rows[0]:
        path = sum(d for d in (dist(rows[i - 1], rows[i]) for i in range(1, n)) if d is not None and d < 5)
        d0 = dist(rows[0], rows[-1])
        print(f"  the player went {path:.2f} m ({path / secs:.2f} m/s), {d0:.2f} m from where it began" if d0 is not None else "")
    if "camera_yaw" in rows[0]:
        print(f"  camera yaw {rows[0]['camera_yaw']:.3f} -> {rows[-1]['camera_yaw']:.3f} rad, mode {rows[0].get('camera_mode')}")
    scenes = []
    for r in rows:
        if not scenes or scenes[-1] != r.get("scene"): scenes.append(r.get("scene"))
    print(f"  scenes: {', '.join(str(int(s)) for s in scenes if s is not None)}")
    if os.path.exists(os.path.join(folder, "info.txt")):
        for line in open(os.path.join(folder, "info.txt"), encoding="utf-8"):
            if line.startswith(("pictures left out", "shown again", "ended:")): print("  " + line.strip())


def compare(fa, fb):
    a, b = load(fa), load(fb)
    ma, mb = steps(a), steps(b)
    print(f"A {fa}: {len(a)} refreshes, {len(ma)} steps;  B {fb}: {len(b)} refreshes, {len(mb)} steps")
    keys = [k for k in a[0].keys() if k in b[0] and k not in ("frame", "ms", "picture", "vblanks")]
    print("\nsecond  " + "  ".join(f"{k:>12}" for k in ("A steps", "B steps", "player apart", "A moved", "B moved", "yaw A-B")))
    sa = sb = 0
    for sec in range(0, min(len(a), len(b)) // 60):
        i0, i1 = sec * 60, sec * 60 + 59
        na = len([m for m in ma if i0 <= m <= i1]); nb = len([m for m in mb if i0 <= m <= i1])
        apart = dist(a[i1], b[i1]); mva = dist(a[i0], a[i1]); mvb = dist(b[i0], b[i1])
        yaw = (a[i1].get("camera_yaw") or 0) - (b[i1].get("camera_yaw") or 0)
        fmt = lambda v: f"{v:12.3f}" if isinstance(v, float) else f"{str(v):>12}"
        print(f"{sec:6d}  " + "  ".join(fmt(v) for v in (na, nb, apart, mva, mvb, yaw)))
    # the first refresh where each number parts by more than a little
    print("\nfirst refresh where they part (beyond 1% or 0.01):")
    for k in keys:
        for i in range(min(len(a), len(b))):
            va, vb = a[i].get(k), b[i].get(k)
            if not isinstance(va, float) or not isinstance(vb, float): continue
            if abs(va - vb) > max(0.01, 0.01 * max(abs(va), abs(vb))):
                print(f"  {k:<24} refresh {i} ({i / 60:.2f} s): A {va:g}, B {vb:g}")
                break


def ffmpeg():
    return os.environ.get("FFMPEG") or shutil.which("ffmpeg")


def video(folder):
    pics = frames(folder)
    if not pics: sys.exit("no pictures in frames/")
    exe = ffmpeg()
    if not exe:
        sys.exit("ffmpeg was not found (put ffmpeg.exe on the PATH, or name it with FFMPEG=...); `rd.py rec FOLDER png` needs nothing")
    rows = load(folder)
    end = len(rows)
    listing = os.path.join(folder, "frames", "list.txt")
    with open(listing, "w", encoding="utf-8") as f:
        f.write("ffconcat version 1.0\n")
        for i, (no, path) in enumerate(pics):
            nxt = pics[i + 1][0] if i + 1 < len(pics) else max(end, no + 1)
            f.write(f"file '{os.path.basename(path)}'\nduration {max(1, nxt - no) / 60.0:.6f}\n")
        f.write(f"file '{os.path.basename(pics[-1][1])}'\n")
    out = os.path.join(folder, "video.mp4")
    for codec in (["-c:v", "libx264", "-crf", "16", "-preset", "veryfast"], ["-c:v", "mpeg4", "-q:v", "2"]):
        cmd = [exe, "-y", "-hide_banner", "-loglevel", "error", "-f", "concat", "-safe", "0", "-i", listing,
               "-vf", "fps=60", "-pix_fmt", "yuv420p", *codec, out]
        if subprocess.call(cmd) == 0:
            print(f"written {out}"); return
    sys.exit("ffmpeg could not make the video (an ffmpeg older than 5.1 cannot read QOI: use `png`)")


def qoi_decode(data):
    if data[:4] != b"qoif": raise ValueError("not QOI")
    w, h = struct.unpack(">II", data[4:12])
    px = bytearray(w * h * 3)
    idx = [(0, 0, 0, 0)] * 64
    r = g = b = 0; a = 255
    p, o, run = 14, 0, 0
    n = w * h
    for i in range(n):
        if run:
            run -= 1
        else:
            c = data[p]; p += 1
            if c == 0xFE:
                r, g, b = data[p], data[p + 1], data[p + 2]; p += 3
            elif c == 0xFF:
                r, g, b, a = data[p], data[p + 1], data[p + 2], data[p + 3]; p += 4
            elif c >> 6 == 0:
                r, g, b, a = idx[c]
            elif c >> 6 == 1:
                r = (r + ((c >> 4) & 3) - 2) & 255; g = (g + ((c >> 2) & 3) - 2) & 255; b = (b + (c & 3) - 2) & 255
            elif c >> 6 == 2:
                d = data[p]; p += 1
                dg = (c & 63) - 32
                r = (r + dg + ((d >> 4) & 15) - 8) & 255; g = (g + dg) & 255; b = (b + dg + (d & 15) - 8) & 255
            else:
                run = c & 63
            idx[(r * 3 + g * 5 + b * 7 + a * 11) % 64] = (r, g, b, a)
        px[o] = r; px[o + 1] = g; px[o + 2] = b; o += 3
    return w, h, bytes(px)


def png(w, h, rgb):
    raw = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")


def pngs(folder, span):
    pics = frames(folder)
    lo, hi = 0, 1 << 62
    if span:
        lo_s, _, hi_s = span.partition("-")
        lo, hi = int(lo_s or 0), int(hi_s or (1 << 62))
    out = os.path.join(folder, "png")
    os.makedirs(out, exist_ok=True)
    chosen = [(no, p) for no, p in pics if lo <= no <= hi]
    exe = ffmpeg()
    for k, (no, path) in enumerate(chosen):
        target = os.path.join(out, f"{no:06d}.png")
        if exe and subprocess.call([exe, "-y", "-hide_banner", "-loglevel", "error", "-i", path, target]) == 0:
            continue
        w, h, rgb = qoi_decode(open(path, "rb").read())   # slow without ffmpeg: a second or two a picture
        open(target, "wb").write(png(w, h, rgb))
        print(f"\r{k + 1}/{len(chosen)}", end="", flush=True)
    print(f"\n{len(chosen)} picture(s) in {out}")


AA_NAMES = {"0": "off", "1": "smooth edges", "2": "SMAA low", "3": "SMAA medium", "4": "SMAA high", "5": "SMAA ultra", "6": "FXAA"}


def speed(folder, every=180):
    """Each stretch of `every` refreshes: how long it took (ms) against its time at 60 a second, as a percentage of real time."""
    rows = load(folder)
    num = lambda v: int(v) if isinstance(v, float) else v
    print(f"{'frames':>13} {'speed':>6} {'worst ms':>8}  scene  steps/s  settings")
    slow = []
    for i in range(0, len(rows) - 1, every):
        part = rows[i:i + every + 1]
        if len(part) < 2:
            break
        took = part[-1]["ms"] - part[0]["ms"]
        should = (len(part) - 1) * 1000.0 / 60.0
        pct = 100.0 * should / took if took > 0 else 0.0
        worst = max(b["ms"] - a["ms"] for a, b in zip(part, part[1:]))
        vb = part[0].get("vblanks_a_step")
        sps = str(60 // int(vb)) if isinstance(vb, float) and vb > 0 else "?"
        bits = []
        if "scale" in part[0]:
            bits.append("scale " + "/".join(str(x) for x in sorted({num(r["scale"]) for r in part})) + "x")
            bits.append("aa " + "/".join(AA_NAMES.get(str(x), str(x)) for x in sorted({num(r["aa"]) for r in part})))
        if "filter" in part[0]:
            bits.append("filter " + "/".join("on" if x == 1 else "off" for x in sorted({num(r["filter"]) for r in part})))
        line = f"{num(part[0]['frame']):>6}-{num(part[-1]['frame']):<6} {pct:5.0f}% {worst:8.1f}  {num(part[0].get('scene', 0)):>5}  {sps:>7}  {', '.join(bits)}"
        print(line)
        if pct < 90:
            slow.append(line)
    print()
    print(f"{len(slow)} stretch(es) under 90% of real time" + (": the settings column says what was on" if slow and "scale" in rows[0] else ""))
    if "scale" not in rows[0]:
        print("(a recording made before v0.10.17: it has no scale / aa / filter columns)")
    return 0


def main(argv):
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__); return 0
    if len(argv) >= 2 and argv[1] == "video":
        video(argv[0])
    elif len(argv) >= 2 and argv[1] == "speed":
        return speed(argv[0], int(argv[2]) if len(argv) >= 3 else 180)
    elif len(argv) >= 2 and argv[1] == "png":
        pngs(argv[0], argv[2] if len(argv) > 2 else "")
    elif len(argv) >= 2 and os.path.isdir(argv[1]):
        compare(argv[0], argv[1])
    else:
        summary(argv[0])
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
