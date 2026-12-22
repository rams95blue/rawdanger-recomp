# Extra voices (the AI dub): voices for the lines the English release left silent

The US disc has **30 voice lines that are silence** (1- or 2-second placeholders) where the Japanese disc has a real
recording: a nurse, a guest, the restroom gag, and most often someone calling the hero's name. `tools/rd_voice_audit.py`
found them (docs/VOICE_SWAP.md). This folder clones the English voice of each line's character from the game's own
recordings and builds the result into the Enhanced Edition, in place of the silence.

Everything runs on your computer, from your own discs; nothing of the discs is in this project. The finished pack (the
made lines only, `dub\pack\dub_pack.zip`) is, so players get it without running the kit.

## What you need

- An NVIDIA graphics card with 8 GB or more (an RTX 3060 12 GB is fine). Without one it works on the processor, very slowly.
- About 10 GB of disc space (Python, PyTorch, the models) and 2 GB for the exported voices.
- The US and the Japanese disc images (the ones the launcher uses).

## Steps

1. **SETUP.bat** (once): installs [uv](https://docs.astral.sh/uv/) for your user, Python 3.12 in `dub\.venv`, PyTorch for
   the graphics card, [Qwen3-TTS](https://github.com/QwenLM/Qwen3-TTS) (Apache 2.0) and a speaker encoder, and downloads
   the models into `dub\models`. Nothing goes outside this folder but uv.
2. Put the two disc images' paths in **dub\dub.ini** (it is made the first time `dub.py` runs): `[discs] us = ...`, `jp = ...`.
   Optionally the names said for the name tags (`[names]`); left empty, a line that is only a name becomes a neutral call.
3. **DUB.bat**, which runs, in order:
   - `dub.py export`: every recorded line of both discs as a WAV in `dub\data\us` and `dub\data\jp`, with `lines.csv` (the
     texts, the lengths) and `dub_targets.csv` (the lines to dub).
   - `dub.py speakers`: who says what. The game's own message records name each line's speaker (a character's number,
     with the name from the game's names table: `speaker` / `speaker_name` in `lines.csv`), so a silent English line is cloned
     from **the same character's other lines that ARE recorded in English** (the English actor). Every line's voice is also
     turned into a voice print: it checks that the named speaker's Japanese voice is the one in the line (the record sometimes
     names the character the scene is about), and for a line with no speaker, or the wrong one, the lines whose Japanese voice
     is nearest are used instead. `dub\data\references.csv` lists the references and how they were chosen; `speakers.csv` is
     every line with its voice group.
     **v0.10.28: run `DUB.bat` from the start again (export, speakers, generate).** The tools before it read each line's
     speaker from the next line's record, so in a conversation about half the lines were cloned from the other person's voice
     (the gender and tone jumping from one take to the next). The record's own speaker comes first, before its text
     (docs/UI.md); takes already made keep the old references until they are made again (wizard: R).
   - `dub.py generate`: 4 takes of each line (`dub\takes\NAME\take1.wav` ...), as loud as the character's other lines, with
     `original_jp.wav` (the Japanese performance, for the tone and the length) and `text.txt` (what was said, from which
     references).
   - **Sounds are not words** (v0.10.29): the game writes a breath, a sigh or a cough as a stage direction, `(Breathing
     heavily...)`, with the Japanese as the sound itself (`はぁっ　はぁっ`). Such a line is made as the sound ("Hah... hah...
     hah...", "Haaah...", "Khh! Khh, khh!"), not read aloud; a direction beside words becomes its sound before them ("(Coughing)
     Help..."), a thought in parentheses ("(I should leave her alone.)") is said as words, and `(...)` is a silence (skipped).
     A sound's takes are not checked against the speaker's voice print (a breath has too little voice in it to tell whose it
     is); `text.txt` and the wizard say `kind: a sound, not words`, and the wizard can keep the Japanese original for it (J, then
     Enter). Takes made before read the direction aloud: `dub.py generate --sounds` makes those lines again.
4. Listen, and pick the best take of each line: `dub\.venv\Scripts\python dub\dub.py pick NAME 2` (or copy the WAV to
   `dub\final\NAME.wav` yourself; any 16-bit WAV works, a recording of your own as well).
5. In the launcher, build the Enhanced Edition again: it sees the new lines in `dub\final` and puts them in the English
   voices (tools/rd_hybrid.py --dub). With Japanese voices on, nothing changes (those lines were never silent there).

`dub.py status` says which lines are done. `dub.py generate --only NAME ...` makes takes again for some lines only;
`--takes 8` makes more. If a line's references are wrong, put other line names in `references.csv` by hand (`dub\data\lines.csv` has every
line's text and speaker, `speakers.csv` its voice group) and run `generate` again (not `all`: that makes references.csv anew).

## The lines

| Count | What |
|---|---|
| 30 | English recording is silence, Japanese is real: dubbed by default |
| 11 | Japanese-only lines of a scene the US release rewrote (area 4): `generate --optional`; heard only if that scene is ever restored |

Name calls: the game plays one file for whichever hero you play, which is likely why the English release left them silent.
A neutral call ("Hey...!") fits everyone; a name in `dub.ini` fits one hero.

## Good to know

- Speech models can mispronounce or add sounds: listen to each take before picking it.
- The voices belong to the game's actors. Keep the dub for your own game: share the tool, not the audio or a trained voice.

## Messages that are not errors

- `SoX could not be found!` (and Windows saying `sox` is not a command): qwen-tts looks for the SoX program at start; it is
  not used for cloning. The takes are made without it.
- `flash-attn is not installed`: an optional speed-up that does not install easily on Windows; the plain PyTorch path is used.
- `Japanese voices: N groups`: the voice groups written to `speakers.csv`; the references come from each line's speaker
  (`references.csv` says how each was chosen).

## The lines with no voice (UNVOICED_LINES.bat): NOT READY YET

**Work in progress.** The pieces below are written but not finished: the takes are not checked by ear yet, the engine's
playback of these lines has not been heard in the game, and the published pack holds none of them (only the 30 silent lines).
Use it to try it, not to rely on it.

About 1,840 of the game's texts are said by someone but have no recording at all: the heroes' thoughts on what they examine,
NPCs' talk. `UNVOICED_LINES.bat` (`dub.py text`) makes them in English and Japanese:

- **Who says each line** comes from the game itself (`tools/rd_text_lines.py`, `dub\data\text_lines.csv`): a message record's
  speaker; with none, in a chapter's maps, that chapter's hero (M1 Joshua, M2 Amber, M3 Isaac, M4 Paige, M5 Ivan, M6 Keith).
  Not said: the choices offered on screen, announcements, signs and notices. The Japanese text and its speaker come from the
  Japanese disc's record at the same place; in Japanese the heroes have their original names (篠原一弥, 佐伯優子...: the
  Japanese program's names table, `names_jp.csv`; `dub.ini [names_ja]` can give readings, e.g. `PIF,1 = かずや`).
- **The voice**: that speaker's own recorded lines in the same language. Two takes, the one whose length fits that speaker's
  pace kept; a take that runs on is made again. `dub\final_text\en|ja\KEY.wav`, `done.csv` lists what was kept.
- It asks how many takes a line gets: **1** is the fastest (about half the time), 2 keeps the better of two, 3 the best of
  three. It resumes: stop it any time, run it again. `UNVOICED_LINES.bat --lang en` (or `ja`) for one language, `--only M1_01_00` for one map.
- At the end, `dub\dub_pack.zip`: `final\` (the picked silent lines) and `final_text\`. Put it in the repository as
  `dub\pack\dub_pack.zip` (on main); the launcher downloads it into `dub\` by itself when it builds the Enhanced Edition.

In the game the engine plays `final_text` when a line with no voice opens its box (the English or Japanese file, as the voices
are set). Settings > Debug: the dub of unvoiced lines on / off, and each line's key in the log.

## Publishing Extra voices (PACK_WIZARD.bat)

`PACK_WIZARD.bat` does it step by step:

1. Each silent line with takes: the takes play one by one as you press **1-4** (**J** the Japanese original), **Enter** keeps the
   one you heard last, a take or the Japanese original (copied to `dub\final`), **R** remakes the line's takes (a wrong voice, babble: the references chosen
   again from the speaker's spoken lines, each take checked against their voice), **S** skips (offered again at the end),
   **B** goes back, **Q** stops picking.
2. It asks whether the unvoiced lines go in too (not ready yet: No by default), then builds `dub\dub_pack.zip`.
3. It copies the zip to `dub\pack\dub_pack.zip` and opens GitHub's upload page for that folder and the zip's folder: commit
   and push it to main (or drag it into the page and commit there).

The launcher downloads it (by itself, when it builds the Enhanced Edition; there is no button) from the repository,
`https://raw.githubusercontent.com/rams95blue/rawdanger-recomp/main/dub/pack/dub_pack.zip` (the release **dub-pack**'s
`dub_pack.zip` is a second place), into `dub\`. A line a newer pack no longer has is taken out again (`dub\pack_files.txt`
lists what the last pack put in; the kit's own picks are never touched). The zip holds
`final\NAME.wav` (the silent lines, NAME the game's voice file; `NAME.jp.wav` a Japanese one), `final_text\en|ja\KEY.wav` (the
unvoiced lines, keys in `dub\data\text_lines.csv`) and `dub_pack.json`; any 16-bit PCM WAV works.

Players do not have to press anything: when the launcher builds the Enhanced Edition it asks GitHub for that zip and, if it
is there and not already unpacked (same file), puts it in `dub\` before the build. When neither place has the zip, or there is no
network, the build goes on without a word. In the game, **Settings > Sound > Extra voices** turns them on or off:
the voiceless lines at once, the silent English lines at the next Enhanced build (they are written into the disc).
launcher.ini `ExtraVoices=0` (`VoicePack=0` before v0.10.29) stops the automatic fetch.

## Who is speaking, and does the take sound like them

Every take is checked against **its speaker's own voice**: the speaker the game names for the line (`references.csv`, the
`speaker` column), and their voice print (the same ECAPA print `speakers` makes) from all their recorded lines in that
language. A cloned take can drift: another gender, another age, a tone the character never has. Its print is then far from
the speaker's, and the take is made again (up to 4 more tries, `dub.ini [model] voice_tries`); the closest is kept.

- The bar: the speaker's own lines' match to their middle, less 0.25, never under 0.35. The same person usually scores 0.6-0.85;
  another gender under 0.3.
- **Silent lines** (DUB.bat): `take1.wav` is always the closest to the speaker; `text.txt` says who speaks
  (`speaker: Stephanie McMurrough (6)`), and each take's match (`voice match: 1:0.82 2:0.77 3:0.71 4:0.64`). The wizard shows both.
- **Unvoiced lines** (UNVOICED_LINES.bat): of the takes that sound like the speaker, the one whose length fits their pace is
  kept. `dub\final_text\done.csv` lists the speaker's name, the match, and `NO: check it` where no take reached the bar (kept
  anyway, the closest): listen to those first. The run's progress line names the last speaker.
