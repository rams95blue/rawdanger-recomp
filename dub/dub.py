#!/usr/bin/env python3
"""The AI dub of Raw Danger's silent lines (dub/README.md).

  python dub/dub.py export     every recorded line of both discs as WAV + lines.csv + dub_targets.csv (dub/data)
  python dub/dub.py speakers   who says what: the voices grouped, and for each line to dub, the English lines of the same
                               character to clone from (dub/data/references.csv)
  python dub/dub.py generate   the takes: dub/takes/<NAME>/take1.wav ... (and original_jp.wav to compare with)
  python dub/dub.py pick NAME N     use take N of a line: copied to dub/final/<NAME>.wav
  python dub/dub.py status     what is done
  python dub/dub.py all        export, speakers, generate
  python dub/dub.py text       (NOT READY YET: UNVOICED_LINES.bat) the unvoiced text lines (tools/rd_text_lines.py: who says each one) in English and Japanese,
                               two takes each, the better kept: dub/final_text/en|ja/KEY.wav (resumes where it stopped)
  python dub/dub.py wizard     (PACK_WIZARD.bat) listen and pick each line's take, build the pack, open GitHub to publish it
  python dub/dub.py pack       dub/dub_pack.zip: every picked line (final, final_text) for the launcher to download

The launcher builds every dub/final/<NAME>.wav into the Enhanced Edition's English voices in place of the line's silent
recording (tools/rd_hybrid.py --dub): rebuild the game after picking. Settings: dub/dub.ini (the discs, the model, takes).
"""
import argparse
import configparser
import collections
import csv
import os
import warnings

# known and harmless: speechbrain's note on symlinks on Windows (it copies instead), transformers' pad_token note once a take
warnings.filterwarnings("ignore", message=".*symlinks on Windows.*")
os.environ.setdefault("TRANSFORMERS_VERBOSITY", "error")
import re
import shutil
import subprocess
import sys
import wave

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
DATA = os.path.join(HERE, "data")
os.environ.setdefault("HF_HOME", os.path.join(HERE, "models"))
sys.path.insert(0, os.path.join(ROOT, "tools"))

DEFAULT_INI = """; the AI dub's settings (dub/README.md)
[discs]
; your disc images (the same the launcher uses)
us =
jp =

[model]
; Qwen/Qwen3-TTS-12Hz-1.7B-Base (better, about 6 GB of video memory) or Qwen/Qwen3-TTS-12Hz-0.6B-Base (lighter)
tts = Qwen/Qwen3-TTS-12Hz-1.7B-Base
takes = 4
; higher: more varied takes (0.6 ... 1.0)
temperature = 0.8

[names]
; what the name tags in the texts are said as: [PIF,n] / [PIL,n] the first / last name of the game's character n (its names
; table, docs/CHARACTERS.md); [PL] the hero being played: left empty, chapter N's hero (MES_0N_...: character N below).
; A line that is only an empty name is said as a neutral call ("Hey...!").
PL =
PIF,1 = Joshua
PIL,1 = Harwell
PIF,2 = Amber
PIL,2 = Brazil
PIF,3 = Isaac
PIL,3 = Schiller
PIF,4 = Paige
PIL,4 = Meyer
PIF,5 = Ivan
PIL,5 = Kozlov
PIF,6 = Keith
PIL,6 = Helm
"""


def settings():
    path = os.path.join(HERE, "dub.ini")
    if not os.path.exists(path):
        with open(path, "w", encoding="utf-8") as f:
            f.write(DEFAULT_INI)
    ini = configparser.ConfigParser(delimiters=("=",))
    ini.optionxform = str
    ini.read(path, encoding="utf-8")
    return ini, path


def rows(path):
    with open(path, encoding="utf-8-sig") as f:
        return list(csv.DictReader(f))


# ---- export --------------------------------------------------------------------------------------------------------------

def cmd_export(a):
    ini, path = settings()
    us, jp = ini.get("discs", "us", fallback="").strip('" '), ini.get("discs", "jp", fallback="").strip('" ')
    for label, value in (("US", us), ("Japanese", jp)):
        if not value or not os.path.exists(value):
            sys.exit(f"the {label} disc image is not set: put its path in {path} ([discs] us = / jp =)")
    subprocess.check_call([sys.executable, os.path.join(ROOT, "tools", "rd_voice_export.py"), "--us", us, "--jp", jp, "--out", DATA])


# ---- speakers ------------------------------------------------------------------------------------------------------------

def load_wav(path):
    import numpy as np
    with wave.open(path, "rb") as w:
        x = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype("float32") / 32768.0
        ch, rate = w.getnchannels(), w.getframerate()
    if ch > 1:
        x = x.reshape(-1, ch).mean(axis=1)
    return x, rate


def cmd_speakers(a):
    """Each line's voice as a vector (ECAPA speaker encoder); the Japanese lines grouped by voice. A line to dub is silent in
    English but recorded in Japanese: its Japanese voice says which character it is, and that character's other lines that
    are recorded in English are the references to clone from (the English actor's voice)."""
    import numpy as np
    import torch
    import torchaudio
    from sklearn.cluster import AgglomerativeClustering
    from speechbrain.inference.speaker import EncoderClassifier

    lines = {r["name"]: r for r in rows(os.path.join(DATA, "lines.csv")) if r["name"]}
    targets = rows(os.path.join(DATA, "dub_targets.csv"))
    device = "cuda" if torch.cuda.is_available() else "cpu"
    enc = EncoderClassifier.from_hparams(source="speechbrain/spkrec-ecapa-voxceleb", savedir=os.path.join(HERE, "models", "ecapa"),
                                         run_opts={"device": "cuda:0" if device == "cuda" else device})
    cache = os.path.join(DATA, "voices.npz")
    known = dict(np.load(cache, allow_pickle=True)) if os.path.exists(cache) else {}

    def usable(r, lang):
        s, loud = float(r["seconds_" + lang] or 0), int(r["loudest_" + lang] or 0)
        return s >= 0.8 and loud >= 330

    todo = [(lang, n) for n, r in lines.items() for lang in ("us", "jp")
            if r["recorded_" + lang] == "1" and usable(r, lang) and f"{lang}/{n}" not in known
            and not n[:1].isdigit()]   # (003_..., 190_TV_ONSEI...: sound effects kept with the voices)
    print(f"voices to read: {len(todo)} (already read: {len(known)})", flush=True)
    for i, (lang, n) in enumerate(todo, 1):
        x, rate = load_wav(os.path.join(DATA, lang, n + ".wav"))
        t = torch.from_numpy(x).unsqueeze(0)
        if rate != 16000:
            t = torchaudio.functional.resample(t, rate, 16000)
        with torch.no_grad():
            e = enc.encode_batch(t.to(device)).squeeze().cpu().numpy()
        if np.isfinite(e).all() and np.linalg.norm(e) > 1e-6:   # (a clip with no voice in it gives no print: left out)
            known[f"{lang}/{n}"] = e / np.linalg.norm(e)
        if i % 250 == 0 or i == len(todo):
            print(f"  {i}/{len(todo)}", flush=True)
            np.savez(cache, **known)

    # the Japanese voices in groups: one group, one character (an actor with two roles can share one; the English side splits them)
    jp_names = sorted(k[3:] for k in known if k.startswith("jp/"))
    J = np.stack([known["jp/" + n] for n in jp_names])
    groups = AgglomerativeClustering(n_clusters=None, metric="cosine", linkage="average", distance_threshold=a.threshold).fit_predict(J)
    group_of = dict(zip(jp_names, groups))
    print(f"Japanese voices: {len(set(groups))} groups over {len(jp_names)} lines (threshold {a.threshold})")

    def english_ok(n):
        r = lines.get(n)
        return (r is not None and f"us/{n}" in known and 1.5 <= float(r["seconds_us"] or 0) <= 12.0 and spoken(r["english"])
                and not n[:1].isdigit())

    def best_of(cand):
        """the English voices of the candidates: the biggest group of similar ones (one actor), its lines nearest its middle"""
        E = np.stack([known["us/" + n] for n in cand])
        if len(cand) >= 4:
            sub = AgglomerativeClustering(n_clusters=None, metric="cosine", linkage="average", distance_threshold=a.threshold).fit_predict(E)
            main = np.bincount(sub).argmax()
            keep = [i for i, s in enumerate(sub) if s == main]
        else:
            keep = list(range(len(cand)))
        centre = E[keep].mean(axis=0)
        return [cand[i] for i in sorted(keep, key=lambda i: -float(E[i] @ centre))[:3]]

    # who says each line: the game's message structures name the speaker (the audit's speaker column, a character's number)
    said_by = collections.defaultdict(list)
    speaker_name = {}
    for n, r in lines.items():
        for k, who in enumerate((r.get("speaker") or "").split()):
            said_by[who].append(n)
            names_here = (r.get("speaker_name") or "").split(";")
            if k < len(names_here) and names_here[k].strip():
                speaker_name.setdefault(who, names_here[k].strip())

    out_refs = os.path.join(DATA, "references.csv")
    with open(out_refs, "w", newline="", encoding="utf-8-sig") as f:
        w = csv.writer(f)
        w.writerow(["target", "speaker", "candidates", "reference_1", "reference_2", "reference_3", "reference_texts"])
        for t in targets:
            name = t["voice_file"][6:-4]
            who = (t.get("speaker") or "").split()
            label = (t.get("speaker_name") or "").split(";")[0].strip()
            # 1. the speaker's own lines in English (the game says who speaks; two speakers: the first)
            cand = [n for n in said_by.get(who[0], []) if n != name and english_ok(n)] if who else []
            how = f"{who[0]} {label}".strip() if who else ""
            near = []
            if f"jp/{name}" in known:
                v = known[f"jp/{name}"]
                near = sorted(((float(known["jp/" + n] @ v), n) for n in jp_names if n != name), reverse=True)[:40]
            # the structure's speaker is sometimes the one spoken to (Mr. Savage's lines to Paige carry Paige's number, Amber's
            # line about the detective his): where the line has words and lasts 2 seconds or more, its Japanese voice decides.
            # A name called, a breath, a cry: too little voice to tell, the game's speaker stands.
            english = t.get("english") or lines.get(name, {}).get("english", "")
            words = len(re.findall(r"[A-Za-z]{2,}", re.sub(r"\(.*?\)|\[[^\]]*\]", "", english)))
            if not english:
                words = len(re.sub(r"[\s…・。、！？!?.]+|\[[^\]]*\]", "", t.get("japanese") or "")) // 3
            long_enough = float(t.get("seconds_of_the_other_language") or 0) >= 2.0 and words >= 2
            vote = None
            if near:
                tally = collections.defaultdict(float)
                for sim, n in near[:15]:
                    for w2 in (lines[n].get("speaker") or "").split()[:1]:
                        if sim >= 0.35:
                            tally[w2] += sim
                if tally:
                    vote = max(tally, key=tally.get)
            if who and near and long_enough:
                theirs = [known["jp/" + n] for n in said_by.get(who[0], []) if n != name and f"jp/{n}" in known]
                if theirs:
                    centre = np.mean(theirs, axis=0)
                    mine = float(known[f"jp/{name}"] @ (centre / (np.linalg.norm(centre) or 1)))
                    nearest = float(np.mean([sim for sim, _ in near[:5]]))
                    if mine < nearest - 0.15 and vote and vote != who[0]:
                        cand = []
                        how = f"{vote} {speaker_name.get(vote, '')} (by voice; the game names {label or who[0]}: {mine:.2f} against {nearest:.2f})"
                        cand = [n for n in said_by.get(vote, []) if n != name and english_ok(n)]
            # 2. no speaker named: the speaker most of the nearest Japanese voices belong to, then those lines themselves
            if not cand and not who and vote:
                cand = [n for n in said_by.get(vote, []) if n != name and english_ok(n)]
                how = f"{vote} {speaker_name.get(vote, '')} (by voice; the game names no speaker)"
            if not cand and near:
                cand = [n for sim, n in near if sim >= 0.35 and english_ok(n)][:12]
                how = (how + "; " if how else "") + "nearest Japanese voices"
            if not cand:
                why = "(no Japanese recording to tell who says it: pick references by hand)" if f"jp/{name}" not in known else "(no English line of this voice: pick references by hand)"
                w.writerow([name, how, 0, "", "", "", why])
                continue
            refs = best_of(cand)
            w.writerow([name, how, len(cand)] + refs + [""] * (3 - len(refs)) + [" | ".join(lines[r]["english"] for r in refs)])
    with open(os.path.join(DATA, "speakers.csv"), "w", newline="", encoding="utf-8-sig") as f:
        w = csv.writer(f)
        w.writerow(["name", "voice_group", "english", "japanese"])
        for n in jp_names:
            w.writerow([n, group_of[n], lines[n]["english"], lines[n]["japanese"]])
    print(f"wrote {out_refs} (listen to the references of a line before trusting them) and {os.path.join(DATA, 'speakers.csv')}")


# ---- generate ------------------------------------------------------------------------------------------------------------

TAG = re.compile(r"\[(PL|PIF,\d+|PIL,\d+)\]")
CODES = re.compile(r"\[[A-Z]+(?:,[^\]]*)?\]")


# ---- what a line is: words, or a sound (a breath, a sigh, a cry) ------------------------------------------------------------
# The game writes a sound as a stage direction, "(Breathing heavily...)", with the Japanese as the sound itself ("はぁっ　はぁっ").
# Said as text the model reads the direction aloud ("Breathing heavily"); a sound is made from what it is instead, and the voice
# check (a voice print) is not asked of it: a breath has too little voice in it to say whose it is.
STAGE = re.compile(r"\(([^()]*)\)|（([^（）]*)）")
SOUNDS_EN = [   # (words of the direction, what is said for it)
    (r"breath|pant|out of breath|huff|exhausted", "Hah... hah... hah..."),
    (r"gasp", "Hah...!"),
    (r"sigh", "Haaah..."),
    (r"yawn", "Haaaaahh..."),
    (r"cough|chok", "Khh! Khh, khh!"),
    (r"laugh|chuckl|giggl", "Heh heh heh..."),
    (r"scream|shriek|yell|shout|cries out", "Aaaaah!"),
    (r"sob|cry|crying|weep|sniff", "Hnn... hic... hnn..."),
    (r"groan|moan|grunt|strain|effort|pain|hurt|wince", "Nnngh...!"),
    (r"surpris|startl|shock", "Huh?!"),
    (r"shiver|cold|freez", "Brrr..."),
    (r"mumbl|mutter|murmur", "Mmh... mm, mmh..."),
    (r"^hum", "Hmm, hm hmm..."),
    (r"throat", "Ahem."),
    (r"sneez", "Ah... choo!"),
    (r"silen|pause|\.\.\.$|nod|hesitat", "..."),
]
SOUNDS_JA = [
    (r"息|はぁ|ハァ|あえ", "はぁっ…はぁっ…"), (r"ため息|溜め息", "はぁ…"), (r"笑", "ふふっ…"), (r"泣|すすり", "うっ…ぐすっ…"),
    (r"咳", "ごほっ、ごほっ"), (r"悲鳴|叫", "きゃあああっ！"), (r"うめ|呻|痛", "うぅっ…！"), (r"驚", "えっ！？"),
]
# Japanese that is only a sound: kana of breaths and cries (はぁっ, うっ, ああ, くっ, ひっ, えっ...), no word in it
JA_SOUND = re.compile(r"^[ぁあぃいぅうぇえぉおはハぁァアイウエオっッーぐグくクひヒふフへヘほホんンきキゃャゅュょョうごゴほ…・。、！？!?〜～\s　]+$")
KANA_ROMAN = {"はぁ": "Hah", "ハァ": "Hah", "は": "Ha", "ふ": "Fu", "ひ": "Hi", "へ": "He", "ほ": "Ho", "う": "U", "あ": "A", "え": "E",
              "お": "O", "い": "I", "く": "Ku", "ぐ": "Gu", "ん": "N", "き": "Ki", "ご": "Go"}


def sound_said(direction):
    """what is said for a stage direction that is a sound ("Breathing heavily...", "Cough. Cough.", "Sigh"): None when it is not
    one (the game also writes a character's thought in parentheses: "(I should leave her alone.)" is words, said as they are)"""
    low = direction.lower().strip()
    if not low.strip(" .…"):
        return ""   # "(...)": a silence, nothing to say
    if len(re.findall(r"[a-z']+", low)) > 4:
        return None
    for pattern, said in SOUNDS_EN:
        if re.search(pattern, low):
            return said
    return None


def say_parts(text):
    """the English text with its parentheses resolved: [(kind, text)], kind "sound" (a direction made into the sound) or "words"
    (a thought's or the line's words)"""
    out = []
    pos = 0
    for m in STAGE.finditer(text):
        before = text[pos:m.start()]
        if before.strip():
            out.append(("words", before))
        inner = m.group(1) if m.group(1) is not None else m.group(2)
        said = sound_said(inner)
        if said is None:
            out.append(("words", inner))      # a thought: its words
        elif said:
            out.append(("sound", said))
        pos = m.end()
    if text[pos:].strip():
        out.append(("words", text[pos:]))
    return out


def sound_of(english, japanese=""):
    """(True, what to say, what it is) when the line is a sound and no words: a breath, a sigh, a cough ("(Breathing heavily...)",
    Japanese "はぁっ　はぁっ"); (False, "", "") when words are said (a thought in parentheses is words)"""
    t = CODES.sub("", TAG.sub("", english or "")).strip()
    if not STAGE.search(t):
        return False, "", ""
    parts = say_parts(t)
    if any(k == "words" and re.search(r"[A-Za-z]{2,}", x) for k, x in parts):
        return False, "", ""
    what = " ".join((m.group(1) if m.group(1) is not None else m.group(2)).strip() for m in STAGE.finditer(t))
    said = " ".join(x for k, x in parts if k == "sound")
    if not said and japanese and JA_SOUND.match(re.sub(r"[\s　]+", "", japanese)):
        # a direction not known: the Japanese sound read out (はぁっ はぁっ -> "Hah! Hah!")
        words = []
        for p in [p for p in re.split(r"[…・。、！？!?〜～　\s]+", japanese.strip()) if p]:
            p2 = p.replace("っ", "").replace("ッ", "").replace("ー", "")
            r = "".join(KANA_ROMAN.get(p2[i:i + 2], "") or KANA_ROMAN.get(p2[i], "") for i in range(len(p2)) if p2[i] not in "ぁァ")
            if r:
                words.append(r.capitalize() + ("!" if p.endswith(("っ", "ッ")) else "..."))
        said = " ".join(words)
    return True, said, what


def say(text, names):
    """the text as it is said: the name tags from dub.ini (or left out), the display codes ([C,5]...) dropped, line breaks spaces;
    a stage direction that is a sound becomes that sound ("(Coughing) Help..." -> "Khh! Khh, khh! Help..."), a thought in
    parentheses is said as words; a line that is only a silence "(...)" is ""."""
    def name(m):
        return names.get(m.group(1), "").strip()
    t = TAG.sub(name, text.replace(" / ", " "))
    t = CODES.sub("", t)
    if STAGE.search(t):
        t = " ".join(x.strip() for _, x in say_parts(t))
        if not t.strip():
            return ""
    t = re.sub(r"\s+", " ", t).strip()
    t = re.sub(r"^,\s*", "", t)
    if not re.search(r"[A-Za-z]", t):
        # only a name was said: a neutral call in its tone
        t = "Hey...!" if "!" in t else ("Hey..." if "." in t else "Hey!")
    return t


def names_for(names, line):
    """the names for one line: [PL], the hero being played, is in chapter N's lines (MES_0N_...) the game's character N (1
    Joshua, 2 Amber, 3 Isaac, 4 Paige, 5 Ivan, 6 Keith: the names table's order), unless dub.ini sets PL"""
    here = dict(names)
    chapter = re.match(r"MES_0(\d)_", line)
    if not here.get("PL", "").strip() and chapter:
        here["PL"] = here.get(f"PIF,{chapter.group(1)}", "")
    return here


class VoiceJudge:
    """Who a take sounds like: the ECAPA voice print (the one `speakers` uses) of a take against its speaker's own recordings.
    A cloned take can drift (another gender, another age, a flat or a shouted tone where the speaker never is): its print is
    then far from the speaker's. `bar` is what a take must reach to count as that person: the speaker's own lines' match to
    their middle, less 0.25 (some speakers vary more), never under 0.35. Same person: about 0.6-0.85; another gender: under 0.3."""

    def __init__(self, known):
        import numpy as np
        import torch
        import torchaudio
        from speechbrain.inference.speaker import EncoderClassifier
        self.np, self.torch, self.ta = np, torch, torchaudio
        device = "cuda:0" if torch.cuda.is_available() else "cpu"
        self.device = device
        self.enc = EncoderClassifier.from_hparams(source="speechbrain/spkrec-ecapa-voxceleb", savedir=os.path.join(HERE, "models", "ecapa"),
                                                  run_opts={"device": device})
        self.known = known

    def target(self, names, side):
        """the speaker's middle and the bar, from the prints of their recorded lines (names: line names, side: us / jp)"""
        np = self.np
        prints = [self.known[f"{side}/{n}"] for n in names if f"{side}/{n}" in self.known]
        if not prints:
            return None
        E = np.stack(prints)
        centre = E.mean(axis=0)
        centre /= np.linalg.norm(centre) or 1.0
        own = float(np.mean(E @ centre)) if len(prints) > 1 else 0.75
        return centre, max(0.35, own - 0.25)

    def match(self, y, sr, target):
        if target is None:
            return None
        t = self.torch.from_numpy(self.np.asarray(y, dtype="float32")).unsqueeze(0)
        if sr != 16000:
            t = self.ta.functional.resample(t, sr, 16000)
        with self.torch.no_grad():
            e = self.enc.encode_batch(t.to(self.device)).squeeze().cpu().numpy()
        n = self.np.linalg.norm(e)
        return float(e @ target[0] / n) if n > 1e-6 else 0.0


def spoken(text, lang="en"):
    """a line fit to clone a voice from: words said, not a breath, a cry or a name only ("(Breathing heavily...)", "What...!",
    "[PL]!"). The model is given the reference's text with its sound: a text that is not what the sound says (a breath written
    as words) makes it babble."""
    t = re.sub(r"\(.*?\)|\[[^\]]*\]", "", text or "")
    if lang == "en":
        return len(re.findall(r"[A-Za-z]{2,}", t)) >= 3
    t = re.sub(r"[\s　…・。、！？!?.ー～〜]+", "", t)
    return len(t) >= 5


def speaker_lines(lines, speaker, side):
    """a speaker's recorded lines in one language (the audit's speaker column)"""
    col = "recorded_us" if side == "us" else "recorded_jp"
    return [n for n, r in lines.items() if speaker in (r.get("speaker") or "").split()[:1] and r.get(col) == "1" and not n[:1].isdigit()]


def cmd_generate(a):
    import numpy as np
    import soundfile as sf
    import torch
    from qwen_tts import Qwen3TTSModel

    ini, _ = settings()
    names = {k: v for k, v in ini.items("names")} if ini.has_section("names") else {}
    model_id = ini.get("model", "tts", fallback="Qwen/Qwen3-TTS-12Hz-1.7B-Base")
    takes = a.takes or ini.getint("model", "takes", fallback=4)
    temperature = ini.getfloat("model", "temperature", fallback=0.8)
    lines = {r["name"]: r for r in rows(os.path.join(DATA, "lines.csv")) if r["name"]}
    refs = {r["target"]: r for r in rows(os.path.join(DATA, "references.csv"))}
    targets = rows(os.path.join(DATA, "dub_targets.csv"))
    if a.only:
        targets = [t for t in targets if t["voice_file"][6:-4] in a.only]
    if not a.optional:
        targets = [t for t in targets if not t["language_to_dub"].endswith("(optional)")]
    if getattr(a, "sounds", False):
        # the lines that are a sound, not words (a breath, a sigh): takes made before v0.10.29 read the direction aloud
        targets = [t for t in targets if sound_of(t["english"] or lines.get(t["voice_file"][6:-4], {}).get("english", ""), t.get("japanese", ""))[0]]
        print(f"sound lines (a breath, a sigh, a cough; not words): {len(targets)}")

    cuda = torch.cuda.is_available()
    model = Qwen3TTSModel.from_pretrained(model_id, device_map="cuda:0" if cuda else "cpu", dtype=torch.bfloat16 if cuda else torch.float32)
    known = dict(np.load(os.path.join(DATA, "voices.npz"), allow_pickle=True)) if os.path.exists(os.path.join(DATA, "voices.npz")) else {}
    judge = VoiceJudge(known)
    tries = ini.getint("model", "voice_tries", fallback=4)
    for t in targets:
        name = t["voice_file"][6:-4]
        r = refs.get(name, {})
        # who says it (references.csv: the speaker the game names, or the one its voice belongs to) and what they sound like
        who = re.match(r"(\d+)\s*(.*?)\s*(\(.*)?$", r.get("speaker", "") or "")
        speaker_id, speaker_name = (who.group(1), who.group(2).split(";")[0].strip()) if who else ("", r.get("speaker", "") or "nearest voices")
        if "nearest" in (r.get("speaker", "") or ""):
            speaker_id = ""   # (the references are the nearest voices, not a named speaker's lines: they are what it must sound like)
        picks = [r.get(f"reference_{i}", "") for i in (1, 2, 3)]
        picks = [p for p in picks if p and spoken(lines.get(p, {}).get("english", ""))]   # (a breath or a cry as a reference: babble)
        if not picks:
            print(f"{name}: no references (dub/data/references.csv): skipped")
            continue
        # the references joined (a quarter second between), at most about 15 seconds, and what they say
        audio, said, rate = [], [], None
        for p in picks:
            x, rr = load_wav(os.path.join(DATA, "us", p + ".wav"))
            rate = rate or rr
            if rr != rate:
                continue
            if sum(len(y) for y in audio) / rate + len(x) / rate > 15.0 and audio:
                break
            audio += [x, np.zeros(int(rate * 0.25), dtype=np.float32)]
            said.append(say(lines[p]["english"], names_for(names, p)))
        ref = np.concatenate(audio[:-1])
        english = t["english"] or lines.get(name, {}).get("english", "")
        text = say(english, names_for(names, name))
        # a sound and no words (a breath, a sigh: "(Breathing heavily...)"): made as the sound, not read out; a voice print
        # cannot judge it, so its takes are not checked against the speaker's voice
        sound, _, what = sound_of(english, t.get("japanese", ""))
        if not text:
            print(f"{name}: a silence ({english.strip()}): nothing to say, skipped (the Japanese original can be kept in the wizard)")
            continue
        folder = os.path.join(HERE, "takes", name)
        os.makedirs(folder, exist_ok=True)
        target = judge.target(speaker_lines(lines, speaker_id, "us") if speaker_id else picks, "us")
        jp = os.path.join(DATA, "jp", name + ".wav")
        if os.path.exists(jp):
            shutil.copyfile(jp, os.path.join(folder, "original_jp.wav"))
        prompt = model.create_voice_clone_prompt(ref_audio=(ref, rate), ref_text=" ".join(said))
        level = float(np.sqrt(np.mean(ref ** 2)) + 1e-9)
        # how long a take may be: the Japanese line's length and a half and a second (a short line, a name, can make the model
        # run on, up to its own limit of 2048 steps, about 170 s); 12 steps a second (the 12 Hz model)
        jp_seconds = float(t.get("seconds_of_the_other_language") or 0)
        limit = jp_seconds * 1.5 + 1.0 if jp_seconds > 0 else 1.5 + 0.45 * len(text.split())
        limit = min(max(limit, 1.5), 25.0)
        made = []
        # (the line it is working on first: the retries below are this line's, the summary after them)
        if sound:
            print(f"{name}: {speaker_name}: a sound, not words ({what}): making {takes} takes of \"{text}\"", flush=True)
        else:
            print(f"{name}: {speaker_name}: making {takes} takes of \"{text}\" (each must reach a voice match of {target[1]:.2f})" if target
                  else f"{name}: {speaker_name}: making {takes} takes of \"{text}\"", flush=True)
        for k in range(1, takes + 1):
            best = None
            for attempt in range(tries + 1):
                wavs, sr = model.generate_voice_clone(text=text, language="English", voice_clone_prompt=prompt,
                                                      do_sample=True, temperature=temperature, max_new_tokens=int(limit * 12.5) + 4)
                y = np.asarray(wavs[0], dtype=np.float32)
                if len(y) / sr >= limit * 0.97:
                    print(f"  take {k} ran on past {limit:.1f} s: again", flush=True)   # (it did not end by itself)
                    continue
                m = judge.match(y, sr, target)
                if best is None or (m or 0) > (best[0] or 0):
                    best = (m, y, sr)
                if m is None or m >= target[1] or sound:
                    break
                if len(y) / sr < 1.5:
                    # a cry or a name ("What...!", "Joshua!"): too short for a voice print to say who it is (the same person's
                    # short lines score 0.1-0.4 against their middle too), so retrying only costs time: kept, listen to it
                    break
                print(f"  take {k}: not close enough to {speaker_name} yet (voice {m:.2f}, needs {target[1]:.2f}): again" +
                      (" (the closest of the tries is kept)" if attempt == tries else ""), flush=True)
            if best is None:
                continue
            m, y, sr = best
            y = np.clip(y * (level / float(np.sqrt(np.mean(y ** 2)) + 1e-9)), -0.99, 0.99)   # as loud as the speaker's lines
            made.append((m, y, sr))
        # the takes in order of how much they sound like the speaker: take1 the closest
        made.sort(key=lambda x: -(x[0] or 0))
        for old_take in [f for f in os.listdir(folder) if re.fullmatch(r"take\d+\.wav", f)]:
            os.remove(os.path.join(folder, old_take))
        for k, (m, y, sr) in enumerate(made, 1):
            sf.write(os.path.join(folder, f"take{k}.wav"), y, sr, subtype="PCM_16")
        matches = " ".join(f"{k}:{m:.2f}" if m is not None else f"{k}:?" for k, (m, _, _) in enumerate(made, 1))
        with open(os.path.join(folder, "text.txt"), "w", encoding="utf-8") as f:
            f.write(f"speaker: {speaker_name}" + (f" ({speaker_id})" if speaker_id else "") + "\n"
                    + (f"kind: a sound, not words ({what}): the takes say \"{text}\"; the Japanese original (J) often fits best\n" if sound else "")
                    + f"said: {text}\nvoice match: {matches}" + (f" (the speaker's own lines: {target[1] + 0.25:.2f})" if target else "") + "\n"
                    f"references: {', '.join(picks)}\nJapanese: {t['japanese']}\n")
        print(f"  done: {len(made)} takes, best first (voice match {matches}) -> {folder}", flush=True)
    print("Listen, then: python dub/dub.py pick NAME N  (or copy the take to dub/final/NAME.wav yourself)")


# ---- text: the lines with no voice ---------------------------------------------------------------------------------------

JA_CODES = re.compile(r"\[(PL|PIF,\d+|PIL,\d+)\]")


def say_ja(text, names):
    """a Japanese text as it is said: the names (dub.ini [names_ja] readings, or the JP program's names), codes and breaks out;
    a stage direction （息を切らして） beside words left out, one alone the sound it describes"""
    t = JA_CODES.sub(lambda m: names.get(m.group(1), "").strip(), text.replace(" / ", ""))
    t = CODES.sub("", t)
    if STAGE.search(t):
        # a direction that is a sound （ため息） becomes the sound; a thought （そっとしておこう） is said as it is
        def one(m):
            inner = m.group(1) if m.group(1) is not None else m.group(2)
            if not re.sub(r"[\s　…。、・.]+", "", inner):
                return ""
            if len(inner) <= 6:
                for pattern, said in SOUNDS_JA:
                    if re.search(pattern, inner):
                        return said
            return inner
        t = STAGE.sub(one, t)
    t = re.sub(r"[\s　]+", "", t)
    return t


def cmd_text(a):
    """NOT READY YET (work in progress: the takes not checked by ear, the game's playback not heard yet).
    Every unvoiced line that someone says (dub/data/text_lines.csv, from tools/rd_text_lines.py), cloned from its speaker's
    own voiced lines in each language: two takes, the one whose length is nearest what that speaker takes for so many letters
    kept (a take that runs on is made again). Written as dub/final_text/en/KEY.wav and ja/KEY.wav (the engine plays them when
    the line's box opens); dub/final_text/done.csv says which takes were kept. Stops any time; run again to go on."""
    import numpy as np
    import soundfile as sf
    import torch
    from qwen_tts import Qwen3TTSModel

    ini, _ = settings()
    ini_us, ini_jp = ini.get("discs", "us", fallback="").strip('" '), ini.get("discs", "jp", fallback="").strip('" ')
    lines_csv = os.path.join(DATA, "text_lines.csv")
    tool = os.path.join(ROOT, "tools", "rd_text_lines.py")
    # v0.10.28: a list made before the tool read each line's own speaker (it took the next line's) is made again
    stale = os.path.exists(lines_csv) and os.path.exists(tool) and os.path.getmtime(lines_csv) < os.path.getmtime(tool)
    if not os.path.exists(lines_csv) or a.refresh or stale:
        subprocess.check_call([sys.executable, os.path.join(ROOT, "tools", "rd_text_lines.py"), "--us", ini_us, "--jp", ini_jp, "--out", DATA])
    if not os.path.exists(os.path.join(DATA, "lines.csv")) or "speaker" not in (rows(os.path.join(DATA, "lines.csv")) or [{}])[0]:
        cmd_export(a)   # (the voiced lines and their speakers: what each speaker's voice is cloned from)
    voiced = {r["name"]: r for r in rows(os.path.join(DATA, "lines.csv")) if r["name"]}
    todo = [r for r in rows(lines_csv) if r["voice"] == "1"]
    if a.only:
        todo = [r for r in todo if r["key"] in a.only or r["map"] in a.only]
    langs = ["en", "ja"] if a.lang == "both" else [a.lang]
    names_en = {k: v for k, v in ini.items("names")} if ini.has_section("names") else {}
    names_ja = {}
    for r in rows(os.path.join(DATA, "names_jp.csv")) if os.path.exists(os.path.join(DATA, "names_jp.csv")) else []:
        names_ja[f"PIF,{r['number']}"], names_ja[f"PIL,{r['number']}"] = r["first_name"], r["surname"]
    if ini.has_section("names_ja"):
        names_ja.update({k: v for k, v in ini.items("names_ja") if v.strip()})
    known = dict(np.load(os.path.join(DATA, "voices.npz"), allow_pickle=True)) if os.path.exists(os.path.join(DATA, "voices.npz")) else {}

    # each speaker's voiced lines per language (the audit's speaker column), and their pace (seconds a letter)
    by_speaker = collections.defaultdict(list)
    for n, r in voiced.items():
        for w in (r.get("speaker") or "").split()[:1]:
            by_speaker[w].append(n)

    def references(speaker, lang):
        side, col, secs = ("us", "english", "seconds_us") if lang == "en" else ("jp", "japanese", "seconds_jp")
        cand = [n for n in by_speaker.get(speaker, []) if voiced[n][f"recorded_{side}"] == "1" and spoken(voiced[n][col], lang)
                and 1.5 <= float(voiced[n][secs] or 0) <= 12.0 and int(voiced[n][f"loudest_{side}"] or 0) >= 330 and not n[:1].isdigit()]
        if not cand:
            return [], None
        if all(f"{side}/{n}" in known for n in cand):
            E = np.stack([known[f"{side}/{n}"] for n in cand])
            centre = E.mean(axis=0)
            cand = [cand[i] for i in sorted(range(len(cand)), key=lambda i: -float(E[i] @ centre))]
        pace = [float(voiced[n][secs]) / max(1, len(re.sub(r"\W", "", voiced[n][col]))) for n in cand]
        return cand[:3], float(np.median(pace))

    out_root = os.path.join(HERE, "final_text")
    done_path = os.path.join(out_root, "done.csv")
    os.makedirs(out_root, exist_ok=True)
    if os.path.exists(done_path):
        with open(done_path, encoding="utf-8-sig") as f:
            if "speaker_name" not in f.readline():
                f.close()
                os.replace(done_path, os.path.join(out_root, "done_before_voice_check.csv"))   # (an older list's columns)
    new_log = not os.path.exists(done_path)
    log = open(done_path, "a", newline="", encoding="utf-8-sig")
    logw = csv.writer(log)
    if new_log:
        logw.writerow(["key", "lang", "speaker", "speaker_name", "voice_match", "sounds_like_them", "seconds", "expected", "said", "references"])

    cuda = torch.cuda.is_available()
    model_id = ini.get("model", "tts", fallback="Qwen/Qwen3-TTS-12Hz-1.7B-Base")
    temperature = ini.getfloat("model", "temperature", fallback=0.8)
    model = Qwen3TTSModel.from_pretrained(model_id, device_map="cuda:0" if cuda else "cpu", dtype=torch.bfloat16 if cuda else torch.float32)
    judge = VoiceJudge(known)
    tries = ini.getint("model", "voice_tries", fallback=4)
    speaker_name = {}
    for n, r in voiced.items():
        for k, w in enumerate((r.get("speaker") or "").split()):
            nm = (r.get("speaker_name") or "").split(";")
            if k < len(nm) and nm[k].strip():
                speaker_name.setdefault(w, nm[k].strip())
    prompts = {}
    total = sum(1 for r in todo for lang in langs)
    made = skipped = 0
    import time
    started = time.time()
    for r in todo:
        for lang in langs:
            out = os.path.join(out_root, lang, r["key"] + ".wav")
            if os.path.exists(out):
                skipped += 1
                continue
            speaker = r["speaker"] if lang == "en" else (r.get("japanese_speaker") or r["speaker"])
            source = r["english"] if lang == "en" else r["japanese"]
            if not speaker or not source:
                skipped += 1
                continue
            if lang == "en":
                text = say(source, names_for(names_en, r["map"].replace("M", "MES_0", 1) + "_"))
            else:
                here = names_for(names_ja, r["map"].replace("M", "MES_0", 1) + "_")   # ([PL]: the chapter's hero's Japanese name)
                text = say_ja(source, here)
            if not re.search(r"\w", text):
                skipped += 1
                continue
            # a sound and no words (a breath, a sigh): its takes are not judged by voice print (too little voice to tell)
            sound = sound_of(r["english"], r["japanese"])[0] if lang == "en" else bool(JA_SOUND.match(text))
            if (speaker, lang) not in prompts:
                refs, pace = references(speaker, lang)
                if not refs:
                    prompts[(speaker, lang)] = None
                else:
                    side, col = ("us", "english") if lang == "en" else ("jp", "japanese")
                    audio, said, rate = [], [], None
                    for n in refs:
                        x, rr = load_wav(os.path.join(DATA, side, n + ".wav"))
                        rate = rate or rr
                        if rr == rate:
                            audio += [x, np.zeros(int(rate * 0.25), dtype=np.float32)]
                            said.append(say(voiced[n][col], names_en) if lang == "en" else say_ja(voiced[n][col], names_ja))
                    ref = np.concatenate(audio[:-1])
                    prompts[(speaker, lang)] = (model.create_voice_clone_prompt(ref_audio=(ref, rate), ref_text=" ".join(said)),
                                                float(np.sqrt(np.mean(ref ** 2)) + 1e-9), pace, refs,
                                                judge.target(speaker_lines(voiced, speaker, side), side))
            p = prompts[(speaker, lang)]
            if p is None:
                skipped += 1
                continue
            prompt, level, pace, refs, target = p
            who = speaker_name.get(speaker, f"character {speaker}")
            expected = max(0.6, pace * len(re.sub(r"\W", "", text)))
            limit = min(max(expected * 1.8 + 1.0, 1.5), 25.0)
            takes = []
            for k in range(a.takes):
                # a take must sound like the speaker (VoiceJudge): one that drifts (gender, tone) is made again
                best = None
                for attempt in range(tries + 1):
                    wavs, sr = model.generate_voice_clone(text=text, language="English" if lang == "en" else "Japanese", voice_clone_prompt=prompt,
                                                          do_sample=True, temperature=temperature, max_new_tokens=int(limit * 12.5) + 4)
                    y = np.asarray(wavs[0], dtype=np.float32)
                    if len(y) / sr >= limit * 0.97:
                        continue
                    m = judge.match(y, sr, target)
                    if best is None or (m or 0) > (best[0] or 0):
                        best = (m, y, sr)
                    if m is None or m >= target[1] or sound or len(y) / sr < 1.5:
                        break
                if best is not None:
                    takes.append(best)
            if not takes:
                skipped += 1
                continue
            # kept: of the takes that sound like the speaker, the one whose length fits their pace; else the closest voice
            good = [t for t in takes if t[0] is None or target is None or t[0] >= target[1] or sound]
            pool = good or [max(takes, key=lambda t: t[0] or 0)]
            m, y, sr = min(pool, key=lambda t: abs(np.log((len(t[1]) / t[2]) / expected)))
            y = np.clip(y * (level / float(np.sqrt(np.mean(y ** 2)) + 1e-9)), -0.99, 0.99)
            os.makedirs(os.path.dirname(out), exist_ok=True)
            sf.write(out, y, sr, subtype="PCM_16")
            logw.writerow([r["key"], lang, speaker, who, "%.2f" % m if m is not None else "", "yes" if good else "NO: check it",
                           "%.2f" % (len(y) / sr), "%.2f" % expected, text, " ".join(refs)])
            if not good:
                print(f"  {r['key']} {lang}: no take sounded like {who} (best {m:.2f}): kept, marked in done.csv", flush=True)
            log.flush()
            made += 1
            if made % 10 == 0 or made == 1:
                rate_s = (time.time() - started) / made
                left = total - made - skipped
                print(f"  {made + skipped}/{total} ({made} made, {skipped} skipped or done); about {left * rate_s / 3600:.1f} h left;"
                      f" last: {who} ({lang}) \"{text[:50]}\"", flush=True)
    log.close()
    print(f"text lines: {made} made, {skipped} skipped or already done -> {out_root}")


def cmd_pack(a):
    """dub/dub_pack.zip: dub/final (the silent lines' picked takes) and dub/final_text (the unvoiced lines), with a manifest:
    what the launcher downloads and unpacks into dub/ (Settings: the dub pack)."""
    import zipfile
    import json
    out = os.path.join(HERE, "dub_pack.zip")
    entries = []
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for folder in ("final",) if getattr(a, "silent_only", False) else ("final", "final_text"):
            base = os.path.join(HERE, folder)
            for root, _, files in os.walk(base):
                for f in sorted(files):
                    if f.lower().endswith((".wav", ".csv")):
                        full = os.path.join(root, f)
                        rel = os.path.relpath(full, HERE).replace(os.sep, "/")
                        z.write(full, rel)
                        entries.append(rel)
        manifest = {"format": 1, "files": len(entries),
                    "silent_lines": sum(1 for e in entries if e.startswith("final/") and e.endswith(".wav")),
                    "text_lines_en": sum(1 for e in entries if e.startswith("final_text/en/")),
                    "text_lines_ja": sum(1 for e in entries if e.startswith("final_text/ja/"))}
        z.writestr("dub_pack.json", json.dumps(manifest, indent=1))
    print(f"wrote {out}: {manifest}")


def cmd_pick(a):
    src = os.path.join(HERE, "takes", a.name, f"take{a.take}.wav")
    if not os.path.exists(src):
        sys.exit(f"{src}: no such take")
    os.makedirs(os.path.join(HERE, "final"), exist_ok=True)
    shutil.copyfile(src, os.path.join(HERE, "final", a.name + ".wav"))
    print(f"{a.name}: take {a.take} -> dub/final/{a.name}.wav (rebuild the Enhanced Edition in the launcher to hear it)")


# ---- the pack wizard (PACK_WIZARD.bat) ------------------------------------------------------------------------------------

REPO = "rams95blue/rawdanger-recomp"


def cmd_wizard(a):
    """Step by step: listen to each silent line's takes and keep one (dub/final), build dub/dub_pack.zip, open GitHub on the
    release "dub-pack" (made as a pre-release, so the game's own release stays the latest) and the zip's folder, to attach it.
    Keys: 1-4 listen to a take, J the Japanese original, Enter keep the take last heard, R remake the line's takes, S skip,
    B back, Q stop and go to the pack.
    Each line shows who says it and how much each take sounds like them (take1 the closest)."""
    import json
    import urllib.request
    import webbrowser
    try:
        import winsound
    except ImportError:
        winsound = None
    try:
        import msvcrt
        def key():
            k = msvcrt.getwch()
            return "\r" if k in "\r\n" else k.lower()
    except ImportError:
        def key():
            t = input("> ").strip().lower()
            return t[:1] if t else "\r"

    def play(path):
        if winsound:
            winsound.PlaySound(None, 0)
            winsound.PlaySound(path, winsound.SND_FILENAME | winsound.SND_ASYNC)
        else:
            print(f"   (play {path})")

    def stop():
        if winsound:
            winsound.PlaySound(None, 0)

    def line(text=""):
        print(text, flush=True)

    takes_root, final = os.path.join(HERE, "takes"), os.path.join(HERE, "final")
    names = sorted(n for n in os.listdir(takes_root) if os.path.isdir(os.path.join(takes_root, n))) if os.path.isdir(takes_root) else []
    picked = [n for n in names if os.path.exists(os.path.join(final, n + ".wav"))]
    unvoiced_en = len(os.listdir(os.path.join(HERE, "final_text", "en"))) if os.path.isdir(os.path.join(HERE, "final_text", "en")) else 0
    unvoiced_ja = len(os.listdir(os.path.join(HERE, "final_text", "ja"))) if os.path.isdir(os.path.join(HERE, "final_text", "ja")) else 0
    line("=" * 78)
    line(" EXTRA VOICES WIZARD")
    line("=" * 78)
    line(f" Silent English lines with takes: {len(names)}   picked: {len(picked)}")
    line(f" Unvoiced lines made (not ready yet): {unvoiced_en} English, {unvoiced_ja} Japanese")
    line()
    if not names:
        line(" No takes yet: run DUB.bat first.")
    else:
        todo = [n for n in names if n not in picked]
        if picked:
            line(f" Listen again to the {len(picked)} already picked too? (Y / N)")
            if key() == "y":
                todo = names
        line()
        line(" For each line: 1-4 listen to a take, J the Japanese original, Enter keep the one you heard last,")
        line("               R remake its takes (wrong voice, babble: a few minutes), S skip it, B back to the line before,")
        line("               Q stop picking and go on to the pack.")
        i = 0
        skipped_names = []
        while 0 <= i < len(todo) or (i >= len(todo) and skipped_names and not getattr(a, "_asked_skipped", False)):
            if i >= len(todo):
                a._asked_skipped = True
                line()
                line(f" {len(skipped_names)} line(s) skipped: {' '.join(skipped_names)}. Go through them again? (Y / N)")
                if key() != "y":
                    break
                todo, i, skipped_names = list(skipped_names), 0, []
                continue
            n = todo[i]
            folder = os.path.join(takes_root, n)
            takes = sorted(f for f in os.listdir(folder) if re.fullmatch(r"take\d+\.wav", f))
            info = open(os.path.join(folder, "text.txt"), encoding="utf-8").read().strip() if os.path.exists(os.path.join(folder, "text.txt")) else ""
            line()
            line(f"[{i + 1}/{len(todo)}] {n}" + ("   (picked before)" if os.path.exists(os.path.join(final, n + ".wav")) else ""))
            for t in info.splitlines():
                if t.startswith(("speaker:", "kind:", "said:", "voice match:", "Japanese:")):
                    line("   " + t)
            line(f"   takes: {' '.join(str(k + 1) for k in range(len(takes)))}" + ("   J: Japanese original" if os.path.exists(os.path.join(folder, "original_jp.wav")) else ""))
            heard = None
            if takes:
                play(os.path.join(folder, takes[0]))
                heard = 1
                line("   playing take 1")
            while True:
                k = key()
                if k.isdigit() and 1 <= int(k) <= len(takes):
                    heard = int(k)
                    play(os.path.join(folder, takes[heard - 1]))
                    line(f"   playing take {heard}")
                elif k == "j" and os.path.exists(os.path.join(folder, "original_jp.wav")):
                    play(os.path.join(folder, "original_jp.wav"))
                    heard = "j"
                    line("   playing the Japanese original (Enter keeps it: a breath, a cry or a sigh needs no English)")
                elif k == "\r" and heard:
                    stop()
                    os.makedirs(final, exist_ok=True)
                    source = os.path.join(folder, "original_jp.wav") if heard == "j" else os.path.join(folder, takes[heard - 1])
                    shutil.copyfile(source, os.path.join(final, n + ".wav"))
                    line("   kept the Japanese original" if heard == "j" else f"   kept take {heard}")
                    i += 1
                    break
                elif k == "s":
                    stop()
                    line("   skipped (S); B goes back to it, and it is offered again at the end")
                    if n not in skipped_names:
                        skipped_names.append(n)
                    i += 1
                    break
                elif k == "b":
                    stop()
                    i = max(0, i - 1)
                    break
                elif k == "r":
                    # remake this line's takes now: the references chosen again (the speaker the game names, checked by voice,
                    # spoken lines only), then the takes, each checked against that speaker's voice (a few minutes: the model loads)
                    stop()
                    line("   remaking this line's takes (the references chosen again, then the takes; a few minutes)...")
                    py = sys.executable
                    if not getattr(a, "_speakers_fresh", False):
                        subprocess.call([py, os.path.abspath(__file__), "speakers"])
                        a._speakers_fresh = True
                    subprocess.call([py, os.path.abspath(__file__), "generate", "--only", n])
                    break   # (the same line again, with its new takes)
                elif k == "q":
                    stop()
                    i = len(todo)
                    break
    picked = [n for n in names if os.path.exists(os.path.join(final, n + ".wav"))]
    line()
    line("=" * 78)
    line(f" Picked: {len(picked)} of {len(names)} silent lines.")
    if not picked and not (unvoiced_en or unvoiced_ja):
        line(" Nothing to pack yet.")
        return
    a.silent_only = True
    if unvoiced_en or unvoiced_ja:
        line(f" Put the unvoiced lines ({unvoiced_en} English, {unvoiced_ja} Japanese: NOT READY YET) in the pack too? (Y / N)")
        a.silent_only = key() != "y"
    line(" Build dub\\dub_pack.zip now? (Y / N)")
    if key() != "y":
        return
    cmd_pack(a)
    zip_path = os.path.join(HERE, "dub_pack.zip")
    line()
    line(" Publish it on GitHub, where the launcher's Extra voices button looks for it:")
    line("   the release with the tag  dub-pack , the file named  dub_pack.zip , as a pre-release")
    line("   (so the game's own release stays the latest). The page opens in your browser and the zip's folder")
    line("   next to it: drag dub_pack.zip into the page's attachments box, then Publish (or Update) release.")
    line(" Open them now? (Y / N)")
    if key() != "y":
        return
    exists = False
    try:
        with urllib.request.urlopen(urllib.request.Request(f"https://api.github.com/repos/{REPO}/releases/tags/dub-pack",
                                                           headers={"User-Agent": "rawdanger-recomp dub wizard"}), timeout=10) as r:
            exists = r.status == 200
    except Exception:
        exists = False
    if exists:
        line(" The release dub-pack is there: its edit page opens (delete the old dub_pack.zip there, attach the new one).")
        webbrowser.open(f"https://github.com/{REPO}/releases/edit/dub-pack")
    else:
        webbrowser.open(f"https://github.com/{REPO}/releases/new?tag=dub-pack&title=Voice%20pack%20(AI%20dub)&prerelease=1")
    if os.name == "nt":
        subprocess.Popen(["explorer", "/select,", zip_path])
    line(" Done here. After publishing, the launcher's Extra voices button downloads it.")


def cmd_status(a):
    targets = rows(os.path.join(DATA, "dub_targets.csv")) if os.path.exists(os.path.join(DATA, "dub_targets.csv")) else []
    final = os.path.join(HERE, "final")
    done = set(f[:-4] for f in os.listdir(final)) if os.path.isdir(final) else set()
    for t in targets:
        n = t["voice_file"][6:-4]
        takes = os.path.join(HERE, "takes", n)
        state = "picked" if n in done else ("takes ready" if os.path.isdir(takes) else "to do")
        print(f"{state:12} {n:28} {t['language_to_dub']:20} {t['english'][:60]}")
    print(f"{len(done)} of {len(targets)} picked")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("export")
    s = sub.add_parser("speakers")
    s.add_argument("--threshold", type=float, default=0.45, help="how different two voices may be and still be one (cosine distance)")
    g = sub.add_parser("generate")
    g.add_argument("--takes", type=int, default=0)
    g.add_argument("--only", nargs="*", help="these lines only (names)")
    g.add_argument("--optional", action="store_true", help="also the Japanese-only scene's lines (heard only if that scene is restored)")
    g.add_argument("--sounds", action="store_true", help="only the lines that are a sound, not words (a breath, a sigh): remakes them")
    p = sub.add_parser("pick")
    p.add_argument("name")
    p.add_argument("take", type=int)
    sub.add_parser("status")
    tx = sub.add_parser("text")
    tx.add_argument("--lang", choices=["en", "ja", "both"], default="both")
    tx.add_argument("--takes", type=int, default=2)
    tx.add_argument("--only", nargs="*", help="these keys or maps only")
    tx.add_argument("--refresh", action="store_true", help="read the discs' unvoiced lines again (text_lines.csv)")
    sub.add_parser("pack")
    sub.add_parser("wizard")
    al = sub.add_parser("all")
    al.add_argument("--threshold", type=float, default=0.45)
    al.add_argument("--takes", type=int, default=0)
    al.add_argument("--only", nargs="*")
    al.add_argument("--optional", action="store_true")
    a = ap.parse_args()
    if a.cmd == "all":
        cmd_export(a)
        cmd_speakers(a)
        cmd_generate(a)
    else:
        {"export": cmd_export, "speakers": cmd_speakers, "generate": cmd_generate, "pick": cmd_pick, "status": cmd_status,
         "text": cmd_text, "pack": cmd_pack, "wizard": cmd_wizard}[a.cmd](a)


if __name__ == "__main__":
    main()
