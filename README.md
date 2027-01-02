<p align="center">
  <img src="docs/images/banner.png" alt="Raw Danger! native PC port: rawdanger-recomp" width="100%">
</p>

<p align="center">
  <a href="https://github.com/rams95blue/rawdanger-recomp/releases"><img alt="release" src="https://img.shields.io/github/v/release/rams95blue/rawdanger-recomp?style=flat-square&color=ffcc00&labelColor=141210&label=release"></a>
  <img alt="version" src="https://img.shields.io/badge/build-v0.10.74-ffcc00?style=flat-square&labelColor=141210">
  <img alt="platform" src="https://img.shields.io/badge/platform-Windows%2010%2F11%20x64-ffcc00?style=flat-square&labelColor=141210">
  <img alt="engine" src="https://img.shields.io/badge/engine-ps2--native--recomp%20fork-ffcc00?style=flat-square&labelColor=141210">
  <img alt="game data" src="https://img.shields.io/badge/game%20data-not%20included-d6281c?style=flat-square&labelColor=141210">
</p>

<p align="center">
  <b>Raw Danger!</b> (PS2, 2006) and <b>Zettai Zetsumei Toshi 2</b>, running natively on Windows.<br>
  Built from <b>your own discs</b>: the game's code is translated to C++ and compiled for your PC. No emulator, no game data included.
</p>

<p align="center">
  <a href="#quick-start">Quick start</a> ·
  <a href="#highlights">Highlights</a> ·
  <a href="#play-windows">Full guide</a> ·
  <a href="docs/ROADMAP.md">Roadmap</a> ·
  <a href="docs/CAMERA.md">How it works</a>
</p>

---

## Highlights

| | |
|---|---|
| **Enhanced Edition** | Built from your five discs: the US game with the European release's corrections (the "Survived" stamp, a missing newspaper document, dialogue typos) and the Japanese voices, faces, signs, logo and opening film, each switchable while you play, and **Japanese subtitles** for the voiced lines (F1 -> Settings -> Sound -> Subtitles, in the Japanese disc's own font). Runs at **60 FPS at the game's own speed** (its world, animations and camera step 60 times a second; 30 and the PS2's 20 under Advanced in the launcher), and **frame generation** draws pictures in between for 120 FPS and up. Its title reads ENHANCED EDITION with the build number. |
| **Any resolution, any screen** | Internal resolution 1x to 8x, widescreen, full screen, Vulkan or Direct3D 12, FSR 1, anti-aliasing (SMAA, FXAA, temporal or supersampling), sharpening, field of view 30 to 130 degrees across (90 by default, third and first person). |
| **The PS2 look, kept or cleaned** | The game's own glow, tint and haze in one cheap GPU pass; ambient occlusion (up to a finer *high*), contact shadows, bloom, depth of field in scenes, camera motion blur and five colour grades (film, cold, warm, bleach bypass, noir), each a switch in Settings > Picture; softer character lighting with a rim light; a hero who looks wet when soaked, his clothes glistening; distance fog as made, light or off; cutscene bars from none (the default) to 100 %. |
| **Weather that reaches the screen** | Drops run down the lens, snow sticks and melts, ice grows at the edges, and turning the camera throws the water off. The map and the HUD are paper and glass in the same weather: they get wet, stained, dusty and snowed on, dry by a fire, and each hero carries their own map. |
| **Light from what shines** | Flashlights, lanterns, flames and the taxi's headlights light what they fall on, softly, with shadows, in place of the PS2's flat cones. |
| **The taxi, from the inside too** | Clear windows with the real driver and passenger behind them (the PS2 hid a flat black figure behind dark glass), driving from the driver's seat with the meter, the GPS and a free look round the cabin (X or L3), and steering by W A S D from where the car points. |
| **Live map and a calmer HUD** | The game's own map, names and all, drawn in a corner while you play, in Japanese with the Japanese signs (size, scale, corner, north up or turning, when it shows); the HUD keeps its 4:3 shape in widescreen and can fade while you stand still, show only when it tells you something, or hide. |
| **Voices** | The Japanese voices as a switch, Japanese subtitles, and **Extra voices** for the 30 lines the English release left silent (AI clones of each character's English actor); sound chip voices read with cubic interpolation. |
| **A modern camera** | Mouse look in the follow and first-person views, walking in first person (off by default), an orbit camera that circles the hero, zoom on the wheel, free tilt, a hero who turns the head where you look and breathes, shivers and leans, and an option to keep your camera where the game has a fixed one. |
| **Achievements, offline** | RetroAchievements' set of 83, checked on your PC: no account, no connection, badges and progress in the game. |
| **Saves as folders** | Every save is a plain folder next to the launcher: copy it, back it up, share it. |
| **PC controls** | Rebindable keys with key caps, the PC keys shown in the game's own texts, F-key shortcuts, fast forward. |
| **Every patch is a switch** | Widescreen, intro logos, filters, regional textures: in the launcher and live in the game (F3). |
| **Cut content** | The developers' debug models (collision, water, triggers) and debug text, two cut opening films as options, and everything cut that cannot come back written down with how to find it (docs/BETA_FINDINGS.md). |

## Quick start

1. **Download** the latest release and unzip it anywhere.
2. **Run `RawDangerPC.exe`**, point it at your disc images and press **Build**: LEGACY converts one disc as it is; MODERN builds the Enhanced Edition once it has found all five (US, European, Japanese and the two Japanese demos). The first build fetches the nine free build tools from their official pages (about 330 MB) and takes a few minutes.
3. **Play.** F1 opens the PC menu in the game, F3 the game's switches, M the map, F10 shows your keys, F9 records a problem (the game's pictures and numbers, for a report). The pause menu (Start / Esc) has SETTINGS, CONTROLS and DEBUG beside CONTINUE and EXIT.

You need: Windows 10 or 11 (64-bit), a GPU with Vulkan or DirectX 12, and your own copies of the discs (Raw Danger! USA SLUS-21501; for the Enhanced Edition also Zettai Zetsumei Toshi 2, SLPS-25606, and its two demos).

## Screenshots

In the game (the Enhanced Edition, 16:9, at 60 steps a second):

<p align="center">
  <img src="docs/screenshots/gameplay-taxi-cascade-pass.jpg" width="49%" alt="Isaac's taxi on Cascade Pass, its driver and passenger behind clear windows">
  <img src="docs/screenshots/gameplay-taxi-drivers-seat.jpg" width="49%" alt="The same road from the driver's seat">
</p>
<p align="center">
  <img src="docs/screenshots/gameplay-banquet-hall.jpg" width="49%" alt="The convention center's banquet hall, with GEO the mascot">
  <img src="docs/screenshots/gameplay-convention-lobby.jpg" width="49%" alt="The lobby of the convention center">
</p>
<p align="center">
  <img src="docs/screenshots/gameplay-flooded-basement.jpg" width="49%" alt="Joshua in the flooded basement">
  <img src="docs/screenshots/gameplay-flashlight.jpg" width="49%" alt="A flashlight in the dark kitchen">
</p>
<p align="center">
  <img src="docs/screenshots/gameplay-boat-inner-park.jpg" width="49%" alt="Rowing across the flooded park">
  <img src="docs/screenshots/gameplay-circus-tent.jpg" width="49%" alt="A fire in the circus tent">
</p>
<p align="center">
  <img src="docs/screenshots/gameplay-downtown-street.jpg" width="49%" alt="Downtown at night, after the first quake">
  <img src="docs/screenshots/gameplay-station-plaza.jpg" width="49%" alt="The plaza by Downtown Station in the rain">
</p>

The launcher (RawDangerPC.exe):

<p align="center">
  <img src="docs/screenshots/modern.png" width="49%" alt="MODERN tab: the Enhanced Edition, its five discs, build speed and frame rate">
  <img src="docs/screenshots/my-games.png" width="49%" alt="Your games: play, shortcuts, options, achievements">
</p>
<p align="center">
  <img src="docs/screenshots/building.png" width="49%" alt="A build in progress with its details shown">
  <img src="docs/screenshots/done.png" width="49%" alt="The build done, ready to play">
</p>
<p align="center">
  <img src="docs/screenshots/japanese.png" width="49%" alt="The launcher in Japanese">
</p>

<sub>The cast panel on the right changes as you go: the game's characters, with their US and Japanese names.</sub>

---

# Full guide

A native Windows port of **Raw Danger!** (USA, SLUS-21501) and **Zettai Zetsumei Toshi 2** (Japan, SLPS-25606), plus
both Japanese demos, made from your own discs with our fork of
[ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp) (`engine\ps2-native-recomp`, see
`engine\FORK.md`). No game data is included. You need your own discs.

## Play (Windows)

Run **RawDangerPC.exe**. It has two tabs. **MODERN** (first, recommended) builds the **Enhanced Edition**: everything this
project adds, from your five discs. **LEGACY** converts one disc as it is, with a few options. Choose the **build speed**
(Light keeps the PC quick for other work, Balanced, Full is the fastest), build, then press Play or make a desktop shortcut.
The first build downloads the nine build tools from their official pages once (about 330 MB); already have them? **Build
tools...** lists them with their links and where they are found (docs/BUILD_TOOLS.md).

- **Games**: US, JP, JP demo Type-A, JP demo Type-B, and the **Enhanced Edition** (built from the US disc, with the
  Japanese voices, faces and signs from the JP disc and the European release's timings for 30 and 60 FPS; offered once all
  five discs are found). It starts as the US release (English voices, US
  pictures, logo and film); its title screen reads ENHANCED EDITION with the build number by the logo, in the US logo's yellow
  or the Japanese logo's white. To redraw those words: `python tools/rd_title_art_source.py psd <TITLE.DAT> us|jp out.psd`
  makes a layered PSD at 8 times the size; after editing it, `python tools/rd_title_art_source.py png edited.psd
  tools/title_art_us.png` (or `title_art_jp.png`) cuts the words out of Photoshop's own picture (layer effects included),
  and the next build uses them. The PSDs of the current words are in `launcher\art\rawdanger-title-art`.
- **Recomp options**: every patch as an option, in the launcher and in the game (F1 -> Recomp options, or F3). They
  switch while you play: widescreen, intro logos, the PS2 picture filter, and in the Enhanced Edition **Japanese / English
  voices**, **Japanese faces and hair** and **Japanese signs** (the 151 textures the US release redrew, from the JP disc).
  The Enhanced Edition has no build options: everything is in it and switched in the game.
- **Achievements** (US, Japanese and Enhanced): offline, unlock pop-up with the badge in the game, list on F1 ->
  Achievements (F4) and in the launcher, with your progress (unlocked, points, %). RetroAchievements' set (83) is kept in
  `achievements\ra\5616.json` and checked on this PC: no account, no connection. It is made for the European and Japanese
  programs; the US build and the Enhanced Edition use `5616.us.json`, the same set moved to the US program's addresses
  (`rd.py ra-port`). `rd.py ra-logic` writes what each one checks, in words. A newer set can be taken from PCSX2's RAIntegration
  copy (launcher -> Achievements). Badges from the export in `launcher\art\Raw Danger! - Achievement Icons`: in colour once
  unlocked, grey until then. Each achievement can be switched off (launcher list, or Enter on the in-game page).
- **In the game**: F1 opens the menu (Resume, Quick save/load, Settings, Achievements, Language, Quit to desktop).
  *Settings* has tabs (Tab / Q / E, L1 / R1 or the mouse): **Display** (internal resolution 1x-8x or auto, at once;
  window size, full screen, widescreen, whole-number scaling, graphics API (Vulkan or Direct3D 12), **frame generation**
  (smooth, predict or follow: pictures between the game's steps, up to 240 a second or no limit; docs/FRAMERATE.md), pause in
  the background, menu look), **Picture** (upscale filter: raw pixels, soft, sharp or FSR 1; anti-aliasing: smooth edges,
  SMAA low to ultra, FXAA, **temporal** (gathered over several pictures: near supersampling at a fraction of its cost), or **supersampling** (the game drawn at twice your screen's height and reduced: the only one that
  smooths every edge, at a cost in GPU time); **sharpen the picture** (off,
  low, medium, high; off by default: the picture is crisp by itself); text and menus; **field of view** (30 to 130 degrees across, 90 by default; the game's is 58 at 16:9); the **PS2 picture filter** (the
  game's own glow, tint and haze; on by default: now one GPU-friendly pass, as cheap as off, and without the blurry picture
  it used to bring); **cutscene black bars** by opacity, 0 (removed: the picture fills the screen; the default since v0.10.29) up to 100 % (as
  the game draws them); rain on the lens (on by default, as hard as it rains, in gusts, heavier when the camera looks up),
  which follows the map's weather and stays under the HUD, the texts and the bars), **Sound** (master volume, reverb, sound
  quality, subtitles, Extra voices), **Options** (the HUD: how it shows, how long it stays, its shape; the live map: size,
  scale, corner, when it shows, north up or turning),
  **Controls** (change keys with key caps, **mouse look** with speed and invert (since v0.7.9 the mouse turns the camera
  itself: as far as it moved, no top speed; build the game again once to get it), the PC keys shown in the game's own texts
  and in its menus' button pictures (v0.9.3) in place of the PlayStation symbols, **Camera up/down** (v0.9.0: ORBIT circles the hero at the same distance, PS2 tilts and
  zooms as on the console) and **Fixed cameras** (OFF keeps your camera in the places that have a fixed one, cutscenes keep their shots; ON by default), **Head follows camera** (the hero looks where the camera looks; on by default) and **Livelier hero** (breathing, shivering, leaning into turns; on)), **Game** (the game's other switches, and the developers' map select), **Debug** (test switches and views kept in every build: docs/DEBUG.md). Every one of
  these settings is also a **row of the game's own Options screen** (from the title and from the in-game menu's Options
  tab), with the game's live options of recomp.ini: they sit in the game's list like its own lines (the same cursor,
  Left / Right, help line; "< value >" for settings with more steps), and the list scrolls. The game **goes on behind the
  F1 menu** (Settings -> Display -> *Game runs behind this menu*; off: it waits). See docs/GRAPHICS.md.
- **Keys**: F1 menu, F2 picture look, F3 game options, F4 achievements, F5 / F8 quick save / load, **F6 held: fast
  forward** (skips through cutscenes, talks and walks at the game's top speed), **F7: the developers' map select** left on
  the disc (up / down a line, left / right its value, Cross loads the map; docs/DEBUG.md), **F9 starts a recording, F9 again stops it** (the game's pictures, its numbers and your pad, into the reports folder; Shift+F9 the problem report at once; docs/DEBUG.md), **F10 your keys on screen**, F11 full screen, **Ctrl+N** noclip (Page Up / Page Down its speed; docs/DEBUG.md). (The developers' other menu, DEBSEL, only led to the map select, so v0.8.9 dropped its Shift+F7; docs/DEBUG.md lists what else the disc still names.) The camera tilts much further up and down
  than on the PS2 (free tilt since v0.8.6, a switch in F3). The mouse wheel sets
  walk or run for the walk keys (up runs, down walks) when no button is put on the wheel, or (Settings > Camera > Mouse wheel)
  moves the camera nearer or farther, or widens and narrows the field of view. The memory-card
  check at start is not shown at all (the card is still read).
- **Language** (F1 -> Language): restarts in the other language with your saves carried over (US / Enhanced <-> the JP
  build; build both).
- **Saves without the memory card**: your saves are plain folders in `saves` beside RawDangerPC.exe (one per save; copy,
  back up or share them as folders). The game's card image is made from them at each start and written back when the game
  ends; your old card's saves are brought in the first time (docs/SAVES.md). Each run adds a performance line to `logs\<game>_performance.log`.
- **Engine**: the fork in `engine\ps2-native-recomp` (upstream `8e7b63b` of 2026-12-26, with all our changes in `patches\native\fork-on-8e7b63b.patch`) is kept for Raw Danger on its own (`engine\FORK.md`): the launcher no
  longer looks for upstream changes at start (`EngineCheck2=1` in launcher.ini turns the check back on; `rd.py engine-check`
  writes the same report by hand).
- **Builds**: the launcher shows an estimated time before and during a build (your last build of the same game, or a
  typical time), and cleans up afterwards: the translated code and compiler objects go, and the copy of an .iso disc too
  (the game reads your .iso where it is, so a game folder holds no disc image unless it came from a .cue/.bin).
- **Music**: put a music file of your own (.flac/.mp3/.wav/.wma, any name) in the art folder (`launcher\art`, with the
  cast pictures) and the launcher plays it at MusicVolume= (launcher.ini, default 0.25); a file named `music.*` wins; the
  Music button turns it off.
- Undub discs (Japanese voices modded into the US disc) are not compatible: the launcher marks them and says why.

Docs: `docs\ROADMAP.md` (what is done and what is next, and the known bugs), `docs\DEBUG.md` (the debug tab, F9 recordings,
environment switches), `docs\UI.md` (the HUD, the live map, the pause menu), `docs\CONTROLS.md`, `docs\FRAMERATE.md`,
`docs\CAMERA.md`, `docs\GRAPHICS.md`, `docs\MODELS.md`, `docs\TEXTURE_PACKS.md`, `docs\DEMOS.md`, `docs\BETA_FINDINGS.md`,
`docs\VOICE_SWAP.md`, `dub\README.md` (Extra voices), `docs\NATIVE_RECOMP.md`.

## Tools (rd.py)

Run from the project folder (`rd.bat` or `python rd.py <command>`):

| Command | What it does |
|---|---|
| `rd.py rec FOLDER [video\|png A-B\|FOLDER_B]` | an F9 recording: a summary, a video, PNGs of a range, or two recordings compared by time |
| `rd.py sym X` | what is known of an address (`0x2CBD10`) or where a named thing is (`camera`): `tools/rd_symbols.txt` and the docs |
| `rd.py subtitles make FOLDER --us-iso US.iso --jp-iso JP.iso` / `rd.py subtitles show FILE NAME` | the Japanese subtitles file (the launcher makes it with the Enhanced Edition), or one line of it printed and drawn |
| `rd.py framerate` / `rd.py eu` | the 30 / 60 steps tables made from the European program (docs/FRAMERATE.md) |
| `rd.py ra-port` / `rd.py ra-logic` | the achievements set moved to the US program / written out in words |
| `rd.py demos` | the two Japanese demo discs compared with retail |
| `rd.py voiceaudit` | every spoken line of both discs against their voice archives (the silent English lines, the unused recordings) |
| `rd.py cutfind <what>` | find cut content: `strings`, `refs`, `calls`, `words` in a program; `ovdiff` of two overlays; `rootdiff`, `pkgdiff`, `extract`, `tim2` on discs (docs/BETA_FINDINGS.md) |
| `rd.py engine-check` | what changed upstream in ps2-native-recomp, sorted by what helps Raw Danger |

The rest of `rd.py` (setup, extract, compare, analyze, ghidra, config, recomp, build, run, voicepack, overlays) is the older
ps2recomp pipeline, kept for its research: docs/PS2RECOMP_PIPELINE.md.

## Layout

```
RawDangerPC.exe, launcher/   the launcher (C#, builds with launcher/build_mono.sh or Visual Studio)
launcher/art/                the launcher's art, all of it kept in the repository and in every release: logos, icon, the cast
                             portraits (f_*.png, characters.txt), the menu music, the achievement icons (and their zip), and
                             the layered title words (rawdanger-title-art/*.psd)
engine/ps2-native-recomp/    our fork of the engine (engine/FORK.md lists the patches, patches/native the same as files)
patches/pnach/               the game's code patches as named sections (picked by the launcher by name)
patches/framerate/           the 30 and 60 steps tables (SLUS-21501_30steps.pnach, _60steps.pnach)
tools/                       disc, texture, voice, options and report tools (rd_hybrid.py makes the Enhanced Edition's disc)
achievements/                RetroAchievements' set, kept offline, and its US port
saves/                       your saves, one folder each
docs/                        ROADMAP, DEBUG, FRAMERATE, CAMERA, GRAPHICS, ANIMATION, SAVES, VERSION_DIFFERENCES and more
```

---

<p align="center"><sub>Raw Danger! and Zettai Zetsumei Toshi are trademarks of their respective owners. This is a fan project: it ships no game code or data and builds only from discs you own. The banner is original art (<code>tools/rd_readme_art.py</code>).</sub></p>

## License

GPL-3.0-or-later (`LICENSE`, `NOTICE.txt`): the engine, a fork of ps2-native-recomp, is under that license since it took in PCSX2's graphics code. Raw Danger! is Irem's; nothing of the game is in this repository.
