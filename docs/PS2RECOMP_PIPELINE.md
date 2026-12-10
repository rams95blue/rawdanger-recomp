# The older ps2recomp pipeline (superseded)

Moved out of the README in v0.10.13: the project now builds with the native engine (`engine\ps2-native-recomp`, RawDangerPC.exe). Kept for its research.

## Status (ps2recomp pipeline, superseded)

| Area | State |
|---|---|
| Disc extraction (US + JP), ELF CRC/serial | ✅ working (`rd.py extract`) |
| US vs JP asset measurement (audio rates, textures, FMV bitrate, compression) | ✅ working (`rd.py compare`) |
| ELF analysis: IRX list, SDK versions, hard-coded disc TOC detection | ✅ working (`rd.py analyze`) |
| ps2recomp config generation, merged with Ghidra/analyzer output | ✅ working, validated against the real `ps2_recomp` parser |
| Code patches baked at recompile time (`no_post_filter`) | ✅ wired (verified `Applied patch at …` in ps2_recomp) |
| Runtime data patches (widescreen), verified against original bytes | ✅ wired in game module |
| Host display aspect 4:3 / 16:9 | ✅ via runtime patch `0001-rawdanger-runtime-hooks.patch` |
| Original-ISO mount for raw-sector (LBA) reads | ✅ wired |
| JP voice switch: hybrid `STR.FAT`/`STR.DAT` built from your discs, served at runtime | ✅ `rd voicepack` (index format decoded from your discs; tested on your real indexes) |
| ps2recomp + our patch + game module build, link and run | ✅ `ps2EntryRunner` built; module matched the ELF, mounted the ISO, applied patches, loaded voice routes at boot (synthetic ELF) |
| Raw Danger itself booting in the recomp | ⏳ not attempted yet — first real milestone |
| MWo3 overlay modules recompiled | ⏳ needs format RE (see ROADMAP) |
| GPU renderer / internal resolution upscaling | ⏳ needs a GPU `GSRasterBackend` (runtime GS is CPU-only today) |

Everything marked ✅ was tested end-to-end on synthetic discs/ELFs built to
match the real layout, with a real build of ps2recomp at the pinned commit.
None of it has touched your real discs yet, because I couldn't read 1.6 GB+ ISOs
from this session — that's step 1 below.

License: ps2recomp is GPL-3.0 and this project patches and links it, so GPL-3.0
is the natural choice if you publish it.

## Quick start (Windows)

Requirements: Git, CMake ≥ 3.21, Visual Studio 2022 (Desktop C++), Python ≥ 3.11.
Recommended: Ghidra 12.2 (JDK 25) + [ghidra-emotionengine-reloaded](https://github.com/chaoticgd/ghidra-emotionengine-reloaded) built for the same version.

```bat
cd "RAW DANGER DECOMP\rawdanger-recomp"
rd extract      :: both ISOs -> work\us, work\jp   (~4 GB of disk)
rd compare      :: -> work\reports\report.md   <- answers "which version is better"
rd analyze      :: -> work\reports\elf_us.md, elf_jp.md + patch-site verification
rd setup        :: clone ps2recomp @ pinned commit, apply our patches, build tools
rd ghidra       :: headless Ghidra (found next to this folder) -> work\ghidra\*.toml/.csv
rd config       :: -> recomp\out\config.toml
rd recomp       :: generate C++ into ps2recomp\ps2xRuntime\src\runner
rd build        :: -> ps2EntryRunner.exe
rd run
```

`rd all` runs setup → build in one go.

`rd build` turns OFF whole-program optimization (`/GL` + `/LTCG`): over ~1M
recompiled instructions it exhausts MSVC's heap (C1002 / LNK1257) even with
64 GB. `--ltcg` turns it back on, `--unity-batch 8` lowers per-file memory, and
`--jobs N` limits parallel compiles. `rd voicepack` builds the JP voice pack
(see [docs/VOICE_SWAP.md](docs/VOICE_SWAP.md)).

**Send me back** `work/reports/report.md`, `elf_us.md`, `elf_jp.md` and the
`rd analyze` console output. Those decide the next steps: which version's assets
to use, whether the game needs the ISO mounted, and where the voices live.

## Settings — `rawdanger.ini` (next to the ELF)

```ini
[disc]     image = <path to Raw Danger (USA).iso>
[display]  aspect = 16:9            ; 4:3 | 16:9 | 16:10 | native
[patches]  widescreen = true        ; runtime data patches from patchdb.json
[audio]    voice_language = en      ; en | jp
[debug]    log = true
```

Code patches (e.g. `no_post_filter`) are compiled in; choose them with
`rd config --code-patches widescreen,no_post_filter`.

## Layout

```
rd.py / rd.bat             pipeline
tools/rd_iso.py            ISO9660 extractor (stdlib, streams multi-GB images, LBA manifest)
tools/rd_scan.py           asset scanner + US/JP comparison report
tools/rd_elf.py            ELF analysis + patch-site verification
tools/rd_mkconfig.py       config.toml + game-module headers generator (cleans the Ghidra map)
tools/ghidra/RdExportPS2.java  headless wrapper for ps2recomp's Ghidra export script
tools/rd_strpack.py        hybrid JP voice archive builder (STR.FAT/STR.DAT)
tools/rd_voicepack.py      generic per-file voice routes
patches/patchdb.json       patch database (sources cited per patch)
patches/ps2recomp/*.patch  small runtime hooks applied on top of ps2recomp
recomp/game/               game module compiled into ps2EntryRunner
recomp/rawdanger.ini       default settings
docs/                      WORKFLOW, VERSION_DIFFERENCES, VOICE_SWAP, ROADMAP
```

