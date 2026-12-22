# RawDangerPC.exe, the launcher

Turns your Raw Danger! / Zettai Zetsumei Toshi 2 disc images into native PC games, and starts them. The ps2-native-recomp
engine is inside the project (`engine\ps2-native-recomp`, MIT licence), so nothing else is needed.

## Use

1. Unzip `rawdanger-recomp` next to your disc folders (or anywhere, and use **Browse for a disc image...**):
   ```
   RAW DANGER DECOMP\
     GAME US\Raw Danger (USA).iso
     GAME EU\... (Europe).iso
     GAME JP\... (Japan).iso
     GAME JP\DEMO\... (Taikenban Type-A).cue/.bin, ... (Type-B).cue/.bin
     rawdanger-recomp\RawDangerPC.exe        <- start this
   ```
   The folders searched are kept in `launcher.ini` (`GameFolders=`).
2. **MODERN** (the first tab, recommended) builds the **Enhanced Edition** once all five discs are found. **LEGACY** builds
   one disc as it is (US, JP, either JP demo), with a few options.
3. Choose the **build speed** (Light keeps the PC quick for other work, Balanced, Full is the fastest) and press **Build**.
   The first build downloads the nine build tools from their official pages once (about 330 MB); **Build tools...** lists
   them, their links and where they were found (docs/BUILD_TOOLS.md). A build shows its steps, an estimated time and, on
   request, its details; it can be stopped.
4. **Your games**: Play, Desktop shortcut (`RawDangerPC.exe --play <name>`), Recomp options, Achievements, **Make it faster**
   (builds again with the code the game ran while you played, so it stutters less), Performance report, Build again, Open
   its folder.

If anything goes wrong, `launcher.log` (next to the exe) and `engine\ps2-native-recomp\games\<name>\build.log` say why.

## Enhanced Edition

Built from the US disc into `games\RawDanger-Enhanced`, with the European release's corrections and the Japanese disc's
voices, faces, signs, logo and films, each a switch in the game (README, "Highlights"). It runs at 60 steps a second by
default (30 and the PS2's 20 under **Advanced**), and its title screen reads ENHANCED EDITION with the version. Building it
also fetches the **Extra voices** (the 30 lines the English release left silent, dub\README.md) from the project's GitHub,
without asking, when they are new or changed (`ExtraVoices=0` in launcher.ini stops it).

## Language

The **日本語 / English** button in the header switches the whole launcher; the choice is kept in `launcher.ini`
(`Language=jp` or `en`). With no choice saved it follows the Windows display language.

## The cast

The characters cycle on the right of the window on every page, including while a game builds: a picture, the US and
Japanese names, chapter, age, job and a short background. Hover to hold one, click for the next (right-click: back).
The text is `launcher\art\characters.txt` (built into the exe; a `characters.txt` next to the pictures replaces it). The
pictures are read where they are on your PC: `art\characters\` next to the exe, a folder named `charlaunch` (or
`MODPHOTOS`) near it, the folder in `CastPictures=` in `launcher.ini`, or a saved character-guide page (`*_files` folder
with `f_shinohara.jpg` ...) within two folders of it. A character without a picture shows a plain sign.

## Music

A music file of your own (.flac/.mp3/.wav/.wma, any name) in `launcher\art` plays at `MusicVolume=` (launcher.ini); a file
named `music.*` wins. The Music button turns it off.

## Recomp options (launcher and in game)

Each build writes `games\<name>\recomp.ini`, one entry per patch. *Recomp options* in "Your games" and the game's F1 menu
(*Recomp options*, or F3 in the game) read and write the same file. Live options (data-only patches such as widescreen,
marked `// recomp: live` in the .pnach) switch at once, even while playing; built-in ones (code patches) change by building
again. The Enhanced Edition has no build options: everything is built in and switched in the game.

## Icons and names

`RawDangerPC.exe` uses the launcher's warning sign as its icon. Each desktop shortcut gets its own sign with the version
written on it (US, JP, JP TYPE A, JP TYPE B, EX), saved as `games\<name>\<name>.ico`.

## Windows' "unknown publisher" question

The exe is not signed, and Windows marks every file unpacked from a downloaded zip as coming from the internet. On its first
start the launcher takes that mark off the programs and scripts in its folder, so the game and the tools stop asking; its own
first start can still ask (Run, or Properties > Unblock on the zip before unpacking it).

## After a build

Temporary files are removed: `generated\<name>`, the compiler's objects in `build\native-<name>` (the game program and its
DLLs stay), the test-run state, and the copy of an .iso disc image (the game then reads your original image). Never delete
`games\<name>`: it holds the settings, recordings, quick saves and caches (the saves themselves are in `saves\`).

## Build the exe yourself

`launcher\build.cmd` compiles the `.cs` files with the csc.exe of .NET Framework 4 that Windows 10/11 already has (C# 5, no
extra DLLs) into `RawDangerPC.exe`; `launcher/build_mono.sh` does the same on Linux with Mono. The art in `launcher\art`
(logos, icon, characters.txt) is built into the exe; everything in `launcher\art` is kept in the repository and in every
release.
