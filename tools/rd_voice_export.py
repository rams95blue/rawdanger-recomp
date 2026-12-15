#!/usr/bin/env python3
"""Every recorded voice line of both discs as a WAV file, with its text: the material for the AI dub (dub/README.md).

  python tools/rd_voice_export.py --us US.iso --jp JP.iso --out dub/data

writes
  dub/data/us/<NAME>.wav, dub/data/jp/<NAME>.wav   each line as it is on the disc (16-bit, mono or stereo, 24 or 48 kHz)
  dub/data/lines.csv                               name, the English and Japanese text, the maps, each recording's length and
                                                   loudest sample, and "silent" where a disc holds a silent placeholder
  dub/data/dub_targets.csv                         the lines to dub (tools/rd_voice_audit.py)

A .VOI is a 2048-byte header (channels, samples, rate: 1 is 24 kHz, 0 is 48 kHz) and then 16-bit samples; a stereo line
holds its two channels in blocks (the channel's next 128 samples at 24 kHz, 256 at 48 kHz). Nothing of the discs leaves the
computer the discs are on: the files are made there, from the player's own discs.
"""
import argparse
import csv
import os
import struct
import sys
import wave

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rd_hybrid import Iso, read_fat, voi_info  # noqa: E402
import rd_voice_audit  # noqa: E402

HEADER = 2048


def voi_to_pcm(data):
    """(samples as an int16 array of shape (frames, channels), rate) of a .VOI, or None"""
    info = voi_info(data[:12])
    if not info:
        return None
    ch, samples, flag = info
    rate = 24000 if flag == 1 else 48000
    pcm = np.frombuffer(data[HEADER:HEADER + samples * 2], dtype="<i2")
    if ch == 1:
        return pcm.reshape(-1, 1), rate
    block = 128 if flag == 1 else 256
    whole = len(pcm) // (2 * block) * (2 * block)
    blocks = pcm[:whole].reshape(-1, 2, block)            # [block][channel][sample]
    return blocks.transpose(0, 2, 1).reshape(-1, 2), rate


def pcm_to_voi(pcm, rate):
    """a mono 16-bit line at 24 or 48 kHz as a .VOI (the format of the English dialogue: mono, 24 kHz)"""
    mono = pcm if pcm.ndim == 1 else pcm.mean(axis=1).astype(np.int16)
    head = struct.pack("<III", 1, len(mono), 1 if rate == 24000 else 0).ljust(HEADER, b"\0")
    body = mono.astype("<i2").tobytes()
    return head + body + b"\0" * ((-len(body)) % 2048)


def write_wav(path, pcm, rate):
    with wave.open(path, "wb") as w:
        w.setnchannels(pcm.shape[1])
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(pcm.astype("<i2").tobytes())


def read_wav(path):
    """(mono int16 samples, rate) of a 16-bit PCM WAV (the AI's takes)"""
    with wave.open(path, "rb") as w:
        if w.getsampwidth() != 2:
            sys.exit(f"{path}: only 16-bit WAV files are read")
        data = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2")
        ch, rate = w.getnchannels(), w.getframerate()
    if ch > 1:
        data = data.reshape(-1, ch).mean(axis=1).astype(np.int16)
    return data, rate


def resample(x, rate, to):
    """a plain windowed-sinc resampler (no extra packages): good enough for speech"""
    if rate == to:
        return x.astype(np.int16)
    f = x.astype(np.float64)
    n_out = int(round(len(f) * to / rate))
    t = np.arange(n_out) * (rate / to)
    cutoff = min(1.0, to / rate)
    half = 16
    out = np.zeros(n_out)
    base = np.floor(t).astype(np.int64)
    for k in range(-half + 1, half + 1):
        idx = base + k
        ok = (idx >= 0) & (idx < len(f))
        d = t - idx
        win = 0.5 + 0.5 * np.cos(np.pi * np.clip(d / half, -1, 1))
        out[ok] += f[idx[ok]] * cutoff * np.sinc(cutoff * d[ok]) * win[ok]
    return np.clip(np.round(out), -32768, 32767).astype(np.int16)


def export(iso_path, folder):
    iso = Iso(iso_path)
    files = {p.upper(): (e, s) for p, e, s, _ in iso.files()}
    ext, size = files["/STR/STR.FAT"]
    dat, _ = files["/STR/STR.DAT"]
    os.makedirs(folder, exist_ok=True)
    count = 0
    for name, off, length in read_fat(iso.bytes(ext, size), iso_path):
        if not (name.upper().startswith("VOICE\\") and name.upper().endswith(".VOI")):
            continue
        out = os.path.join(folder, name[6:-4] + ".wav")
        if os.path.exists(out) and os.path.getsize(out) > 44:   # (written by an earlier run: the discs do not change)
            count += 1
            continue
        iso.f.seek(dat * 2048 + off)
        got = voi_to_pcm(iso.f.read(length))
        if got is None:
            continue
        write_wav(out, got[0], got[1])
        count += 1
    return count


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--us", required=True)
    ap.add_argument("--jp", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    for lang, path in (("us", a.us), ("jp", a.jp)):
        print(f"{lang}: {export(path, os.path.join(a.out, lang))} lines written to {os.path.join(a.out, lang)}", flush=True)
    # the texts and the statuses: the audit's two tables
    sys.argv = [sys.argv[0], "--us", a.us, "--jp", a.jp, "--out", a.out]
    rd_voice_audit.main()
    os.replace(os.path.join(a.out, "voice_audit.csv"), os.path.join(a.out, "lines.csv"))
    print("lines.csv: every line, its texts and both recordings' lengths")


if __name__ == "__main__":
    main()
