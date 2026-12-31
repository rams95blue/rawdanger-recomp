# Our fork of ps2-native-recomp

`engine\ps2-native-recomp` is rawdanger-recomp's fork of [exoteric33/ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp)
(GPL-3.0-or-later since 2026-12-17, see its `LICENSE` and `NOTICE.txt`; MIT before, `LICENSE-MIT.txt`), shipped inside the project so
`RawDangerPC.exe` needs nothing else. The project as a whole is GPL-3.0-or-later since v0.10.31 (root `LICENSE`, `NOTICE.txt`).

- Upstream base: commit `8e7b63b14a41a3b0996bb54e551362510e2cef4e` (2026-12-26), merged in v0.10.44 with 83 upstream changes since
  `9cd5c98`: VU0 programs that loop or wait stopped in time and checked against the interpreter, vector programs that call their own
  subroutines compiled, the film decoder a quarter lighter (and its texture cache), triangle strips taken a packet at a time, masked
  vertex data unpacked a quadword at a time, IOP threads in the console's order and modules placed and unloaded as the console does,
  threads that wait by yielding skipped, sceSifGetOtherData aligned, EE thread ids from a roving cursor, runtime-patched import stubs
  executed, the recompiler finding CodeWarrior constructor tables, disc files found by their first 12 characters, more texture
  replacement places (#323), an idle EE woken at once by an IOP interrupt, overlay misses rejected in O(1). Left out: netplay's
  lobby and its menu page (this game has no online play: `PS2_NETPLAY` stays off, its files are in the tree; the quick menu and the
  window are ours as before). Conflicts: the texture override's sparse-page rule (upstream's `tex_strict` with our
  PS2_TEX_OVERRIDE_ALL), the memory-card flush and pad rumble beside upstream's netplay checks, the CMake icon beside netplay's links.
  (Before: `9cd5c9878fc1c79177e2779e425a9d84530dad87` (2026-12-23), merged in v0.10.31 with 230 upstream changes since
  `be847189` (2026-12-13). In: the sound chip reads its voices like PCSX2 (the four-point filter, per-sample key on, pitch bend,
  six kernel faults), VU1 packets read as the program fills them (XGKICK), compiled VU1 programs a third lighter and programs that
  differ only in their float constants shared, the VU1's EFU and the EE's MADD/MSUB in the console's own arithmetic, a first-tier
  translator for code a build lacks while the compiler works, IOP blocks compiled live (PS2_IOP_LIVE=1), the IOP clock inside a time
  slice, real Standby/Stop/Pause/Break disc commands, the PS2's own mip steps, CLUT reads for PSMCT24, upscaled 2D samples moved to
  the centre on one axis only, an arena with eviction for replaced textures (and textures named by their own bytes when drawn larger
  than sent), a hint on the screen when the renderer is too slow, PCSX2-compatible HD texture packs (PS2_TEX_PACK), wgpu's OpenGL
  backend (PS2_GPU_BACKEND=gl), run-ahead snapshots, a SingStar USB microphone (off). Where both sides changed the same code:
  - Left out: PCSX2's renderer (`pcsx2-gs`, a second renderer). Raw Danger's picture work is in the classic renderer (the HUD's
    shape, the live map, the wet look and sheen, the fog setting, the filter pass, frame generation), so `scripts/runtime.sh` builds it
    only with `PS2_GS_PCSX2=1` and the launcher's build sets `PS2_GS_PCSX2=0`. Its source stays in the tree.
  - Kept ours: the quick menu (our tabbed Settings, upstream's new Sound and controller pages left out), our controller rebinding
    (keys.ini `controller`; upstream's `pad_*` lines and input modes are read but not used for the pad), our live 1-8x resolution,
    the present path (frame generation, SMAA, lens rain) with upstream's blended-fields word (`blend_word`).
  - Combined: our texture override features (the Japanese look's pictures, the key prompts drawn into the font, our texture packs
    from `textures\`, the watched Options sheet of issue #7) on upstream's arena: a picture of the other look is decoded again on a
    switch instead of being kept. A sparse 512 x 512 page is still replaced when an override names it (the Options word sheet).
  - The hero's light, rim and sheen (charlight) change a VU1 packet once, before the GIF reads its first part.
  - Sound quality `high` is now a Catmull-Rom curve through the same four samples as the chip's filter (`original` = upstream's
    PCSX2-exact filter, no longer a straight line).
  - Toggles in delay slots: upstream's own (`plain`); our jal switched with a nop stays.
  - Quick-key bits: our record/pictures moved to 128/256 (upstream took 16, 32, 64).
  - State files: upstream's version 13 reads 4-12; our v0.10.29 voice layout fallback is kept.
  (Before: `be847189`, merged in v0.10.28 with 303 upstream changes since `9b0eef16` of 2026-11-18; `0cc2658` of 2026-11-11 in v0.6.5.)
- **All our changes on the new base** in one patch: `patches\native\fork-on-8e7b63b.patch` (`git diff 8e7b63b` of this folder;
  `fork-on-9cd5c98.patch` is the one before the v0.10.44 merge, `fork-on-be84718.patch` the one before v0.10.31).
  The numbered patches below (0001-0069) are the history: each applies on `9b0eef16` after the ones before it.
- Our changes on top, each also kept as a patch in `patches\native\` so they can be re-applied on a newer upstream:
  - `0001-pnr-game-printf-and-sifdma-trace.patch`: syscall 0x7D prints the game's own debug text (used with
    `SLUS-21501_2905C5C6.debug.pnach`), `PS2_TRACE_SIFDMA`.
  - `0002-recomp-options-page.patch`: the F1 menu's **Recomp options** page (also F3): the game's patches from
    `games\<name>\recomp.ini` (written by RawDangerPC.exe, passed in `PS2_RECOMP_OPTIONS`); live ones (data-only, like
    widescreen) switch while the game runs and are written back, built-in ones are listed. New file host/recomp_options.cpp.
  - `0003-achievements-and-disc-remap.patch`: offline achievements (`host/achievements.cpp`: RetroAchievements-style
    conditions read from `PS2_ACHIEVEMENTS`, unlocks kept in `PS2_ACHIEVEMENTS_UNLOCKS`, a notice when one unlocks, F1 page
    **Achievements**, also F4); `ps2::disc::set_remap` (a range of disc sectors read from another range, used by the
    Enhanced Edition's live switch between Japanese and English voices: `remap_off = FROM TO COUNT` in recomp.ini);
    `PS2_TRACE_DISC_ALL=1` prints every disc read.
  - `0004-switchable-code-patches-and-achievements.patch`: code patches switchable in the game. pnach.py already turns
    a patch line guarded by a game variable into a "toggle" (two versions of one instruction, chosen at run time); the
    translator now also does this in delay slots and for a `jal` switched with a `nop`. Raw Danger's *Skip intro logos*
    and *No post-processing filter* are written that way, with their switch variables at 0x7F00 / 0x7F04 (free EE kernel
    memory), which recomp.ini writes (an option word no patch file lists becomes a per-frame patch). Achievements: the
    RetroAchievements condition syntax as rcheevos reads it (see host/achievements.hpp), unofficial ones on request
    (`PS2_ACHIEVEMENTS_UNOFFICIAL=1`), each one switchable (`<unlocks>.off`; Enter on the in-game Achievements page).
  - `0005-raw-danger-menu-perf-log-widescreen.patch`: the quick menu laid out for Raw Danger (Resume, Quick save/load, Game
    options, Graphics page, Achievements, Key card, Change keys, Quit to desktop; hazard-tape look; pause when the window
    goes to the background), `PS2_PERF_LOG` (a performance summary per run), and the widescreen fix: `--widescreen` no longer
    stands in for recomp.ini's widescreen option (it also set the console's 16:9 setting), the window opens in the chosen
    shape and changes shape with the option.
  - `0006-achievement-popup.patch`: the achievement pop-up with its picture (`PS2_ACHIEVEMENTS_ICONS=<folder>`, `<id>.bmp`
    read with SDL_LoadBMP), bottom right, in the menu's hazard look.
  - `0007-badges-master-volume.patch`: badges on the in-game Achievements page (`<id>.bmp` in colour once unlocked,
    `<id>_lock.bmp` grey until then; grey made from the colour one when there is no lock picture), a points bar and the
    highlighted achievement's description and unlock time; the Graphics page becomes *Graphics and sound* with a master
    volume (keys.ini `master_volume`, 0-100, applied in the sound callback); widescreen is listed there only (no longer
    also on the Game options page).
  - `0008-picture-settings-lens-rain.patch`: the Graphics and sound page reworked: *Internal resolution* (1x-4x or `scale = auto`,
    chosen at the start from the screen height), *Upscale filter* (the looks, renamed; **Raw pixels** is the default now),
    *Whole-number scaling* (keys.ini `integer_scale`, video option bit 3, `picture_view` in gpu.cpp), *Rain on the lens*
    (keys.ini `lens_rain`; host/lens_rain.cpp simulates the drops, `ps2::set_lens_drops` hands them to blit.wgsl's
    `drops_over`, binding 2; `PS2_LENS_WHEN=ADDRESS=VALUE` limits them to when the game is playing).
  - `0009-smaa-antialiasing.patch`: SMAA 1x (a port of the MIT reference to WebGPU compute passes, runtime/src/gs/gpu/smaa.wgsl,
    tables in third_party/smaa) on the console picture before it is enlarged; F1 -> Graphics and sound -> *Anti-aliasing*
    (off / smooth edges / SMAA 1x, keys.ini `smaa`), video option bit 4.
  - `0010-fsr1-upscale-filter.patch`: FSR 1 as a fourth upscale filter (EASU, the edge-adaptive enlargement of AMD FidelityFX
    Super Resolution 1, MIT, written out in runtime/src/gs/gpu/blit.wgsl; RCAS left out because the picture is drawn straight to
    the window). Looks 6 and 7 (`look = fsr` / `fsr_edges`, video option bits 1 and 2 together), F1 -> Graphics and sound ->
    *Upscale filter*, F2.
  - `0011-disc-remap-slots.patch`: up to 8 disc remaps at once (one per recomp.ini section), and `remap_on = FROM TO COUNT`
    (remap while the option is on; `remap_off` stays for the voices). The Enhanced Edition's Japanese textures use it:
    F1 -> Game options -> *Japanese faces and hair*, *Japanese world textures* (before v0.10.69: "Japanese signs and packets").
  - `0012-build-jobs-everywhere.patch`: the translator and unpacker builds in port.sh also take `PS2_JOBS` (the launcher sets
    it: fewer compilers at below-normal priority so the PC stays usable while building).
  - `0013-language-switch-entry.patch`: F1 -> *Language* (PS2_LANGUAGE, PS2_LANGUAGE_OTHER, PS2_LANGUAGE_SWITCH_FILE from the
    launcher): writes the file, writes the memory card, ends the game; the launcher starts the other build.
  - `0014-menu-skin.patch`: the F1 menu's Japanese skin (blue on white) next to the hazard one; Graphics and sound -> *Menu
    look*, keys.ini `menu_skin`, PS2_MENU_SKIN from the launcher. Also: only the highlighted entry shows "Enter again".
  - `0015-settings-tabs-key-prompts.patch`: F1 -> Settings in tabs (Display, Picture, Sound, Controls, Game; window size
    presets, the game's blur filter switch, reverb switch); PC keys in the game's font (PS2_PROMPT_FONT_KEY, PS2_PROMPT_CELLS,
    `ps2::set_button_prompts`, with `tools\rd_prompts.py`); key caps on the Change keys page; lens rain follows the map's
    weather (PS2_LENS_WEATHER); texture overrides sized to the device's largest buffer binding.
  - `0016-native-options-mouse-look.patch`: PC settings from the game's own Options screen (PS2_NATIVE_MENU, Select), drawn in
    that screen's look with the game's font (PS2_MENU_FONT); a third menu look (`menu_skin = game`). Mouse look
    (PS2_MOUSE_LOOK_YAW / _PITCH / _WHEN): right stick pushed just enough, the game's camera angle read back every frame;
    Settings > Controls: mouse look, mouse speed, mouse up and down.
  - `0017-live-resolution-smaa-presets-key-art.patch`: inner resolution 1x-6x and 8x and the 2D art filter changed while the game
    runs (memory read back, buffers and programs made again); SMAA presets low/medium/high/ultra; key caps in the game's own
    style (rounded outline, the game's letters, 2x font); mouse look open loop per game step, modern direction, invert switches,
    look_speed 2.0; lens drops slant with the camera's turning (PS2_LENS_YAW).
  - `0018-native-options-line-jp-live-walk-speed.patch`: the game's own Options list gets a PC settings line in place of "Adjust
    screen position" (PS2_NATIVE_ROW: the list's table pointer finds the game's cursor, the help line is rewritten in the game's
    text, Cross opens the PC settings in the screen's look); the Japanese pictures (overrides under jp/) switch at once with
    the in-game switch (ps2::set_jp_textures); readable key names (LMB, RMB, Spc, Ent...), key caps sized to the game's font,
    no key card; F6 held: fast forward; the mouse wheel sets the walk keys' speed (5 steps).
  - `0019-bars-rain-under-hud-sharpen-map-select.patch`: cutscene black bars left out on request (gs.cpp, cinema_bar: two
    untextured opaque black sprites at the screen's top and bottom edge; keys.ini black_bars); the boxes of the game's 2D
    (gs.cpp, ui: what is drawn after the full-screen passes, or at the front of the depth range) handed to blit.wgsl so the
    lens rain stays under the HUD, texts and bars; contrast-adaptive sharpening in blit.wgsl (video option bits 5-6, keys.ini
    sharpen); F7 / Settings > Game: the developers' map select (PS2_DEBUG_SCENES, the game's next-scene word); the card check
    at start answers itself (PS2_AUTO_CROSS); F1-F9 are the program's keys.
  - `0020-crisp-copies-bar-opacity-banks-card-skip.patch`: **crisp picture at every internal resolution**: the game copies
    each finished picture into the shown buffer at 449 rows from 448, and the engine read such near 1:1 copies of a rendered
    picture with the console's one-texel tent (gs.wgsl sample_scaled), a blur of about one console pixel whatever the scale;
    `PS2_RT_COPY_TENT=0` (pipeline constant RT_TENT) reads them by their own inner samples. Cutscene bars by opacity (0-100),
    the subtitles' halo fading with them (gs.cpp subtitle_shade); the lens mist no longer cut at the HUD boxes; the card
    check run unseen at full speed (`PS2_SKIP_SCENE`, blit option bit 7: black); a second disc remap per recomp.ini option
    (`remap2_off`/`remap2_on`, slots from the other half); F7 retries for 3 s and opens only from the scene given.
  - `0021-native-option-rows-host-calls.patch`: **PC rows inside the game's own Options list** (title and in-game menu):
    Resolution, Anti-aliasing, Cutscene bars, Lens rain, Mouse look. The game's list engine (OPTION.BIN) draws them, moves its
    cursor over them, takes Left / Right and shows their help line; the host only builds the row table (in memory the game
    never uses, 0x80000) and points the list at it. Each row's get / set is a **host function the game calls**: a new engine
    feature, `ps2::register_host_call` (generated.hpp): guest addresses 0x0FF00000 + 4 * n run host code and return like a
    guest function (dispatch.cpp). The rows' words are pictures painted into the game's own label sheet
    (tools/rd_options.py, a texture override of its 512 x 512 upload); their sprite entries are reached through the RAM's
    mirror at 32 MB (the game skips negative sprite indexes).
- **Upstream checks are off.** From v0.7.4 the launcher no longer compares this fork with upstream at start (`EngineCheck2=1`
  turns it back on): fixes for Raw Danger are made here, in our own patches, not waited for from upstream.
- Game fixes live in the patch files (`patches\pnach\`), not in the engine: the fast loading fix, widescreen.
- **0022-options-list-scroll-overrides-per-look-smaa-search-menu-runs-rain** (rawdanger-recomp v0.7.7): the game's Options list
  gets every PC setting as rows of its own (settings with more than two values are spinners "< value >": the game moves to the
  first or third value, the host steps the setting and the game is back on the middle one), the live recomp.ini options, eleven
  rows at a time with scrolling and scroll arrows (the game's table is the rows on screen, built again as the cursor moves; the
  records are written word by word only where they differ, as the game draws from them meanwhile); the page's fixed bars are at
  0x73D3D0 (0021 looked 4 bytes early, so they showed between the rows). Texture overrides: a texture listed with several
  pictures takes the first one of the look in force (pictures under jp/ while the Japanese look is on, the others otherwise),
  each decoded once; before, the last line decided and the Options sheet with the PC words was dropped whenever the Japanese
  list also had it (the words then came from the sheet's empty padding: noise). SMAA: SearchTex read with point filtering, as
  the reference binds it. keys.ini menu_game_runs (on by default): the game goes on behind the F1 menu (it still waits when the
  window goes to the background with pause_unfocused on). Rain on the lens: one on/off setting (rain_on_lens, on by default;
  the old lens_rain line is not read), its strength from the map's rain, eased in and out, with random gusts.
- **0023-game-colour-filter-one-pass** (rawdanger-recomp v0.7.8): Raw Danger's colour filter (its brightness tint and depth
  haze, after the bloom: the frame walked one 64 x 32 page at a time, about 2,800 small draws a frame each reading what the
  one before wrote) recognised in the GS stream (the first page of the depth copied as 16-bit into a 64-wide buffer) and done
  in one pass: the walk's draws are left out, their palettes and blend weights noted as they pass, and the formula runs over
  the frame at the end of the walk (software renderer: rdfilter in gs.cpp; GPU: the game_filter pass in gs.wgsl, every sample
  at any internal resolution). The same picture as the game's own draws to the last bit (software renderer, GPU at 1x and 2x);
  GPU batches a frame 2,065 -> 105. `PS2_GAME_FILTER_PASS=1`.
- **0024-developers-text-sjis-and-size** (rawdanger-recomp v0.7.8): `PS2_SJIS_TEXT=<texture base>`: text that a program prints
  as Shift-JIS byte by byte through an ASCII font sheet (Raw Danger's scene select, DEBSEL) is shown in ASCII (the lead byte's
  sprite left out, the trail's moved to the same character's ASCII cell, packed along its line); and, while the window says a
  developers' scene is on screen (ps2::set_debug_text), that sheet's 24-pixel letters stretched to 32 are drawn at their own size.
- **0025-direct-mouse-look** (rawdanger-recomp v0.7.9): `PS2_MOUSE_LOOK_DIRECT="WORD,CHECK=VALUE"`: with a code patch in the
  game that adds the float at WORD to its camera's turn of each step and clears it (Raw Danger: the pnach section [Direct mouse
  look], 0x7F10, the build checked at 0x176FD0), the mouse's turn is put there whenever the game has taken the last one: as
  far as the mouse moved, in one step, no top speed. A camera that leaves the word unread for two steps gets the stick push as
  before; a -0.0 probe tells when it reads it again.
- **0026-v0.8.0-menus-popups-keys-mouse** (rawdanger-recomp v0.8.0): the texture picker falls back to the ordinary picture when
  the Japanese look has none (the Options background's words); kept pictures are forgotten when the override space wraps (the
  garbled cut-out sprites after a texture switch); the F1 menu in the Options screen look by default, a bigger achievements
  page, `popup_size` (small / normal / large / huge) and `keys_on_screen` (F10) in keys.ini; direct mouse look counts unread
  time in console frames (`ps2::frame_count`), so it no longer flips to the stick at 144 Hz or on a hitch; walk step 6 holds
  Cross (the game's run); the texts' key caps follow the input last used; the post processing switch renamed.
- **0027-v0.8.1-filter-replay-texture-switch-arrows-icons-rain** (rawdanger-recomp v0.8.1): the colour filter's first page is
  drawn as the game draws it while its steps are written down, then replayed for the rest in one pass (two or three depth
  palettes, writes from palettes or a flat colour; anything else is left to the game's draws); `ps2::set_game_filter_pass` and
  keys.ini `post_processing` to compare; texture options switched in an area wait for the area load (`PS2_AREA_LOAD`); built-in
  fixes hidden; left / right and clickable arrows on the game's options; the window icon (`PS2_WINDOW_ICON`, resource 1) and
  `PS2_EXE_ICON` built into ps2run.exe; the lens rain follows the player's movement (`PS2_LENS_MOTION`) with a clearer drop.
- **0028-v0.8.2-ambient-occlusion** (rawdanger-recomp v0.8.2): `gs.wgsl` game_ao, run at the start of Raw Danger's colour filter
  on the 3D picture from the game's depth (pairs of samples: creases only), `ps2::set_ambient_occlusion`, keys.ini
  `ambient_occlusion`, F1 > Picture.
- **0029-v0.8.3-fxaa-ao-rain-mouse** (rawdanger-recomp v0.8.3): FXAA 3.11 in `smaa.wgsl` (quality 8, keys.ini `smaa = fxaa`),
  stronger ambient occlusion, the lens rain turns with the camera's view direction and leaves short marks, `look_speed` 1.0.
- **0030-v0.8.4-filter-variant-ao-walk-run** (rawdanger-recomp v0.8.4): the filter replay accepts a walk with no brightness
  stage (AREA 01's streets), ambient occlusion with fixed samples, the mouse wheel switches walk / run.
- **0031-v0.8.5-filter-camera-vu1-stats** (rawdanger-recomp v0.8.5): the filter replay keeps eight writes, PS2_CAMERA_PITCH
  reads the camera block at a fixed address ("@"), the lens rain gets heavier looking up, PS2_VU1_STATS counts VU1 programs.
- **0032-v0.8.6-fov-debug-wording** (rawdanger-recomp v0.8.6): keys.ini field_of_view through the camera's zoom factor
  (PS2_CAMERA_ZOOM), FXAA in the Options list, the filter's name in sentence case, the debug menu notes, the UNPACKs in PS2_VU1_STATS.
- **0033-v0.8.7-ao-debug-menu** (rawdanger-recomp v0.8.7): stronger ambient occlusion; the developers' debug menu drawn in
  the PC font with its cursor followed from the pad; a menu canvas fill wholly off its picture no longer writes past it.
- **0034-card-check-frames-ao-metres-texture-switch** (rawdanger-recomp v0.8.9): PS2_AUTO_CROSS answered in the game's own
  frames by ps2::latch_pads (it missed when timed by the window); ambient occlusion measured in metres (no far outlines, no near
  smears); every texture decoded again when the regional textures switch while playing.
- **0035-orbit-camera-fixed-cameras-off** (rawdanger-recomp v0.9.0): PS2_CAMERA_ORBIT (host call 200: up / down circles the
  hero through the follow camera's own words; keys.ini camera_orbit) and PS2_FREE_CAMERA (host call 201 runs the active camera,
  leaving a fixed camera for the follow one while playing and with no cutscene bars; keys.ini free_camera, off); gs
  ms_since_cinema_bars().
- **0036-first-person-mouse-where-am-i** (rawdanger-recomp v0.9.1): PS2_MOUSE_LOOK_FIRST (the mouse pushes the left stick
  while the first-person camera is active) and PS2_DEBUG_INFO (Settings > Game > Where am I).
- **0037-hero-debug-camera-defaults** (rawdanger-recomp v0.9.2): PS2_DEBUG_HERO (Heal and warm / Keep healthy and warm in
  Settings > Game); the camera calls default to Raw Danger's settings, so a build never stops for a missing one.
- **0038-menu-button-pictures** (rawdanger-recomp v0.9.3): PS2_PROMPT_PICTURES: key caps over the ringed button symbols in the
  menus' own pictures (found by tools/rd_prompts.py), in the game's letters.
- **0039-head-follows-camera** (rawdanger-recomp v0.9.4): PS2_HEAD_FOLLOW, host call 202 standing in for the call that builds
  each bone's world matrix (0x323EA4 → 0x323FB0); the player's head (bone 7) turns toward the camera's heading, eased, at most
  60 degrees, only with the follow camera while playing. Settings > Controls > Head follows camera (keys.ini head_follow, on).
- **0040-wet-look-debug-tab** (rawdanger-recomp v0.9.5): PS2_HERO_WET, how wet the player's worn clothes are (the game's thing
  pool), and the wet look: the hero's limbs projected with the game's world-to-screen matrix into capsules that the AO pass
  darkens (about 38 %) and saturates at the hero's depth, eased (Settings > Picture > Wet look, keys.ini wet_look, on). Settings
  gets a Debug tab gathering every test switch (Where am I, heal / keep, dry / soak, a forced wetness, the capsules shown, a fixed
  head turn, the developers' menus); heal also dries.
- **0041-debug-views-stats** (rawdanger-recomp v0.9.6): Settings > Debug > Picture shown (the game's, the AO alone, the depth, the
  wet look's capsules; drawn by the AO pass, its word 63) and Stats on screen (FPS, CPU / GPU, memory, scene and camera, the
  clothes' wetness, the view, the frame; in the keys' place, once a second).
- **0042-livelier-hero** (rawdanger-recomp v0.9.7): in the bone call (0039), for the player's bones: a snap of more than 23
  degrees in a bone's local turn goes half the way each step; the spine and chest get breathing standing still, a hunch when
  wet, shivering when cold and a lean into turns, turned in the world after they are built (the head and arms follow).
  Settings > Controls > Livelier hero (keys.ini anim_layers, on); Settings > Debug: the layers x4. (v0.10.21: renamed Body language.)
- **0057-rd-single-game-safe-settings** (rawdanger-recomp v0.10.14): **one game window at a time**: a window run takes the
  named mutex `Local\ps2-native-recomp.game` (Linux: a lock file in XDG_RUNTIME_DIR) and keeps its process id in the shared block
  `Local\ps2-native-recomp.game.pid`; a second game brings the open one to the front and ends with exit code 6
  (`PS2_ALLOW_SECOND=1` lets it open, for tests). keys.ini, recomp.ini and the achievements' off list are written whole and then
  put in place (os::replace_file): a crash or a power cut while writing keeps the old file, never half of one.
- **0058-rd-japanese-subtitles** (rawdanger-recomp v0.10.15): **Japanese subtitles over the English game**. Host call 204
  (`PS2_SUBTITLES_CALL=CALL,AT,ORIGINAL,WINDOWS,BLANKS`, pnach [Japanese subtitles] at 0x1D2A0C) takes the call that hands a
  message window's line to its text box: with Japanese chosen and a Japanese text for the line's voice name, the box gets the
  English line as spaces (same breaks and length: the box and the timing stay the game's; 16 places of 256 bytes at 0xFF000,
  as the box keeps the address in a list of 16) and the window draws the Japanese line over the same place
  (host/subtitles_jp.cpp: `PS2_SUBTITLES_JP=subtitles_jp.bin`, made by tools/rd_subtitles.py from the two discs, the Japanese
  disc's own 24-pixel font). Settings > Sound > Subtitles, keys.ini `subtitles`; Settings > Debug: a test line, each line in the
  log. The overlay now joins the subtitle and the menu / note into one picture.
- **0059-rd-filter-colour-walk-and-recording** (rawdanger-recomp v0.10.17): **Raw Danger's colour filter without a depth stage
  in one pass** (gs.cpp rdfilter): some maps (the offices, scene 21) start the walk by copying the 3D picture's page, not the
  depth's, have no depth palettes and blend the last writes by a fixed amount. The walk was recognised only by its depth copy,
  so there all ~2,800 draws ran (2,155 GPU commands a frame instead of 347; two thirds of full speed at 3x). Now either copy
  starts it, what the accumulator holds decides which copy-out is the depth's and which the brightness', and the one pass needs
  no depth palette when the walk has none (identical to the game's draws, every pixel). **F9 recordings**: data.csv gains
  `scale`, `aa` and `filter`; pictures taller than 2x are reduced before encoding (`PS2_RECORD_FULL=1` keeps them), compared
  with the one before on the writer thread, held back by memory (768 MB) rather than count. `ps2::smaa_quality()`.
  Settings: "smooth edges" says when the picture is bigger than the window (its reduction already smooths; the edge blend is
  not run then).
- **v0.10.28** (no numbered patch: in `fork-on-be84718.patch`): the merge above; **Settings > Sound > AI voices** (keys.ini
  `ai_voices`, shown when a voice pack is in `dub\`; the voiceless lines stop at once, the launcher reads it at the next Enhanced
  build for the silent English lines); **Settings > Debug > Skip pictures the game did not change** (upstream's
  `PS2_PRESENT_SKIP`, switchable, with its counts; not while frame generation or the lens rain moves over a still picture).
- **v0.10.28, later** (same patch): controller rebinding and the **Controls** row; the game's own message windows for
  engine messages; **pause menu rows** SETTINGS / CONTROLS / DEBUG; F9 notes and pictures off; the **engine text layer**
  (host call 206); Options rows with no painted art (the window draws their words); the **overlay images** (all 79 code
  overlays translated ahead of time, `tools/rd_overlay.py images`, run by the launcher before port.sh); **texture packs**
  with streaming and a runtime dump (docs/TEXTURE_PACKS.md); the **Map** key (M, R3); fixes: `blit.wgsl` texel helpers lost
  in the merge, the texture override sparse-page skip, the speakers of the message records (flags first).
- **v0.10.29** (same patch): the live map built from the disc's map pieces (window.cpp `livemap`, quickmenu.cpp
  `draw_live_map`); merge fixes: `show_speed` no longer undoes the menu's resolution through `ps2::video_scale()` (which
  `apply_scale_request` now keeps current), `write_state` resamples on a live scale change and keeps the drawn pages, the
  Display page's key labels (with `static_assert`s), keys.ini `overscan`, the `set_budget` cap; `PS2_SCALE_AT` (system.cpp).
  Then: Settings > Debug switches for the merge's GPU changes (`g_gpu_switch`, `set_gpu_switch`; video.hpp), `g_make_pipeline_at` with
  every constant and `remake_programs` making the strip programs too, `PS2_GPU_SWITCH_AT` (system.cpp), `PS2_SNAP_LOG` (gpu.cpp).
  Then: `apply_scale_request` makes the new resolution's programs on a thread (the game goes on); gs.cpp `hudfade` (PS2_HUD_TEX,
  PS2_HUD_FONT, `ps2::set_hud_fade`) and `keep` (PS2_KEEP_UPLOADS, `ps2::kept_upload`); window.cpp `dynhud`, `livemap::game_font`;
  keys.ini `hud`, `extra_voices` (was `ai_voices`); live map disc reads hardened; stray merged comments removed.
  Then: vu_micro.cpp `charlight` (softer character lighting at XGKICK, `ps2::set_char_light`), keys.ini `character_light`; dmac.cpp
  `note_vif1_tag` (calls to a character's piece) and system.cpp `vif1_from_character`, for its rigid pieces.
  Then: `charlight` also gives a rim light (`ps2::set_rim_light`, `rim_light_count`; keys.ini `rim_light`, PS2_RIM_LIGHT), and
  keys.ini `tile_thread` sets PS2_TILE_THREAD at the first load of keys.ini (window.cpp, a Debug row).
  Then: the wet sheen (`charlight`, `ps2::set_wet_sheen`; system.cpp `hero_pose_update` / `hero_palette`, keys.ini `wet_sheen`);
  v0.10.29, later: gs.cpp's fog table (`ps2::set_fog`, PS2_FOG, keys.ini `fog`); window.cpp's debug models and debug text switches
  (PS2_DEBUG_MODELS, PS2_DEBUG_TEXT); system.cpp's PS2_POKE_AT. Then: gs.cpp `hudaspect` (the HUD keeps its 4:3 shape in
  widescreen; `hudfade::is_hud` shared; `ps2::set_hud_aspect`, PS2_HUD_ASPECT, keys.ini `hud_shape`, an Options and a Debug row).
  Then (the December 17 recordings): system.cpp `layer_call` writes the pause rows before the box runs; gs.cpp counts the HUD's
  draws (`ps2::hud_draws_take`); spu2.cpp cubic interpolation (`ps2::set_sound_quality`, PS2_SPU2_CUBIC); window.cpp: HUD modes and
  stay, live map area fallback, stay / scenes / driving options, map with notes (`merge_picture`), noclip Ctrl+N / speeds / R2 /
  key names; keymap.cpp the new keys and the `hud_shape` writer fixed.
  the piece mark travels with VIF1's data (vif.cpp: the ring's kVif1 arg1, `vu_piece` at MSCAL, `ps2::vu1_running_piece`; cop.cpp
  clears it for programs VU0 starts).
- **0069-rd-names-text-voice** (rawdanger-recomp v0.10.27): **system.cpp**: soft regions read the game's names table
  (PS2_SOFT_NAMES): a minor never gets a bust, an adult woman by the game's label or name always; the subtitle hook (host call
  204) gives each unvoiced line's key (CRC-32 of its text, its speaker or the player's character) to set_text_voice.
  **host/text_voice.cpp** (new): plays dub\final_text\en|ja\KEY.wav (PS2_DUB_TEXT) over the game's sound, the language from the
  "Voices: Japanese" option. **window.cpp**: the mix, the Debug rows. **CMakeLists.txt**: the new file.
- **0068-rd-soft-regions** (rawdanger-recomp v0.10.26): **system.cpp**: soft regions (soft_step at the player's first bone build:
  each character within 20 m, its model read once: pieces, vertices, weights, a signature; a bust where the chest has two lobes or
  the model is listed (built in, soft_models.txt), adults only; hair hanging below and behind the head; springs in the bone's bind
  space driven by its acceleration; two copies of the model file per soft character in a host window at 0x0A000000, the moved
  pieces refreshed and moved each frame). soft_call sends a VIF1 call into a file with copies to the copy of the character whose
  bones made the palette before it. Settings > Debug rows (soft_mode, soft_mark_nearest, soft_log). **dmac.cpp**: `source` reads
  the window; a call tag on channel 1 goes through soft_call. **vu_micro.cpp**: `PS2_DUMP_VU1_ENTRY`. **window.cpp /
  quickmenu.cpp**: the Debug rows, Body language's texts.
- **0067-rd-emulation-waits** (rawdanger-recomp v0.10.25): drain_vu_thread(why) times the emulation thread's fences on the VU1
  thread by cause (cop.cpp CMSAR1, dmac.cpp the VU window, memory.cpp VU1 memory), post_present times its wait for the window
  thread; emulation_waits() and the window's Waits row / `[threads]` line.
- **0066-rd-first-look-body-lens** (rawdanger-recomp v0.10.24): **system.cpp**: host call 205 (PS2_FIRST_LOOK, pnach [First-person
  look] at 0x17694C) eases the first-person step's pitch and yaw and adds the mouse's turn (first_look_available / active,
  add_first_look); the hero's footfall bounce, wrist tremor and finger fidget; every character's exertion, hurt, cold, shiver,
  footfall bounce and arm lag. **window.cpp**: the mouse straight into the first-person view when the build has the call.
  **blit.wgsl**: the lens drops out of focus (the view through them softened), a colour fringe at the rim, a softer edge.
- **0065-rd-body-layers-after-load-threads** (rawdanger-recomp v0.10.23): **system.cpp**: player_has_hero_layout reads the bones'
  parents (v0.10.22 read places and kept a wrong answer made before the first build: every layer off after a load);
  model_roles waits for built bones, reads again a model that found no head, keys its cache by the first bone too, takes the
  head as the bone above the chest; spine-less models get the weight shift on the chest; PS2_BODY_COLD_TEST; the whole tree
  in PS2_ALL_BONES_LOG. **os.cpp**: one Threads row per thread (a thread named twice).
- **0064-rd-body-language-everyone-tips-threads** (rawdanger-recomp v0.10.22): **Body language for every character** (system.cpp:
  model_roles reads a model's bones for the hips, spine, chest, head, arms, legs and hanging chains; others_step / other_layers give
  the characters within 12 m breathing, a weight shift, a look at the player and chain springs; head chains as hair, also on the
  player; PS2_ALL_BONES_LOG). **Window**: no extra present while the game draws (the stats' lag), the debug tips box, the stats'
  Threads row and `[threads]` log lines (os::note_thread_clock / thread_loads; PS2_THREADS_LOG). **gs**: the end-of-run dumps read
  the card on the drawing thread.
- **0063-rd-body-language-noclip-capsules** (rawdanger-recomp v0.10.21): **Body language** (system.cpp, the livelier hero renamed
  and more: exertion, hurt, a momentum spring on the spine, collarbones with the breath and the cold, a glance at the nearest
  character in front, the head's drift, springs on the hanging chains' lower joints). **Noclip**: every copy of the hero's place
  (found at the start) written each pass; directions from the camera's matrix columns. **Wet capsules** refitted to the bones
  (13: the shoulders, the hands; frame generation keeps the first 12). PS2_HERO_BONES_LOG. **Native Options**: the spinners'
  values painted again until shown.
- **0062-rd-options-sheet-noclip** (rawdanger-recomp v0.10.20): **the native Options rows' words** come from a doubled word sheet
  (options_art.txt's 7th column, the picture's scale: a sprite's corners are its texels, its size on the screen the word's own);
  the game draws a row's sprites from the word sheet only, so the names once placed on the background picture were never shown.
  **Noclip** (window.cpp `noclip_step`, Settings > Debug, PS2_NOCLIP, PS2_NOCLIP_TEST): the hero's place written every pass from
  the left stick along the camera, the game given a still stick. **recomp_options**: a disc-moving section switched in the game
  says that what is loaded changes at the next area load.
- **0061-rd-gpu-refined-live-hash** (rawdanger-recomp v0.10.19): **GPU, bit-identical** (the memory fingerprint of two
  benchmarked frames of scene 21 unchanged): a triangle works out the edge sums at the pixel's centre only for a sample outside
  the bounding box of an upright rectangle's half (they were for every sample of every triangle), and its weights are the edge
  values at hand (they were worked out a second time from the same numbers); `sample_upscaled` and the HD-texture read skip the
  taps a weight of 0 would take (as `bilinear_sub` since 0060); blending reads the frame only when A, B or D is Cd or C is Ad.
  **ee_live `hash_words`**: four chains side by side (the code-window look every 8 frames was ~1.5 % of the game thread; the value
  is only compared within a run). **Bench**: `PS2_GPU_BENCH_QUICK=1` (three variants, processor time beside the clock).
- **0060-rd-remap-slots-lens-roof-bench-explore-live** (rawdanger-recomp v0.10.18): **the voice switch kept the hero
  Japanese**: each disc area a recomp.ini section moves took a slot by the section's place modulo 8 (its second area the place
  + 4); the Enhanced Edition's six areas (the voices' lines and sound banks, faces, signs, logo, opening film) collided, the
  opening film's taking the slot of the sound banks with the hero's shouts and lines. Each area now gets the next slot (16).
  **Lens drops under a roof**: they follow the game's own soaking of the hero's clothes (`ps2::hero_wet_each`), not only the
  map's weather. **GPU**: a bilinear read skips the taps a weight of 0 would take (bit-identical: the memory fingerprint of a
  benchmarked frame is unchanged; Raw Danger's 1:1-across copy of each picture into the shown buffer read twice what it used,
  920 -> 793 ms a frame on the CPU driver at 3x); Settings > Debug measures one frame's GPU work into the log
  (`ps2::gpu_bench_request`). **port.sh --explore-live**: exploring with the live translation on, one run and one build
  instead of up to 8 runs that each stop at one gap and rebuild.
- **0056-rd-fixed-cameras-ssaa-crash-stack** (rawdanger-recomp v0.10.13): **Fixed cameras: OFF** checked from the camera's step
  every step (host call 203 at 0x17DC88) as well as from the blend (0x17C9B0 runs only while +0x400 is 1, so a place already on a
  fixed camera never switched); "[camera]" lines say when a fixed camera is left or kept (bars seen). **Supersampling** in the
  anti-aliasing list (keys.ini `smaa = ssaa`): the inner resolution twice the screen's height (at most what the graphics hold),
  reduced by the window's area filter; SMAA's pass is not run with it. A jump to code that does not exist ("missing code") now
  also prints the stack from sp and the return addresses found on it (the calls under way). Test key `PS2_TEST_KEYS=N:pictures`
  (the next 6 presents saved).
- **0055-rd-recordings-and-follow** (rawdanger-recomp v0.10.11): F9 starts a recording, F9 again stops it (Shift+F9: the problem
  report at once): reports/<stamp>_recording with start.state + inputs, every new picture as QOI (a writer thread; never slows the
  game), data.csv (a row a refresh: the game's numbers, PS2_RECORD_WATCH), end.state, info.txt; PS2_RECORD_MINUTES, 2 GB floor;
  "REC m:ss" on screen. Frame generation's follow mode (3): leads as predict while the last two camera moves were alike, stays as
  smooth where they differ. The FPS limit row says when frame generation is off.
- **0054-rd-frame-generation-edge** (rawdanger-recomp v0.10.10): moving things are compared by their corners inside the picture
  (2 game pixels in) and away from the near plane (1.5 m from the eye), at least 4; a thing crossing the edge of the screen moves
  too. The moved-thing log line gives its move and the eye's.
- **0053-rd-frame-generation-hud-and-gaps** (rawdanger-recomp v0.10.9): the 3D picture's colours are taken with its depth;
  in a HUD box only the HUD's own pixels stay (its change from that picture unlike the scene's beside the box), a 2-pixel ring is
  filled. Three depth snapshots in turn and each step's picture kept: gaps take what the step before saw there (still background
  only; not round where the hero's head was). Hair rule 1.3. FPS stat = pictures shown when paced; Pictures a second says when
  frame generation is off. Settings > Debug: HUD boxes, gap filling, the HUD view; `PS2_FRAME_GEN_HUD_MASK`, `_HUD_VIEW`,
  `_FILL_BEFORE`.
- **0052-rd-frame-generation-things** (rawdanger-recomp v0.10.8): frame generation moves things that are not characters: each
  step keeps the vertices of the depth-writing 3D batches of the 640-wide picture (in the world, by the step's matrix), matches each
  with the same batch a step before, and a rigid move (Horn's fit, a tenth off at most, a game pixel or more on the screen) becomes
  a thing: its box and the matrix back (up to 128, after the bones in the bones buffer). Characters, depthless effects, screen-facing
  sprites, corners at the eye and things cut at the picture's edge are left out. Settings > Debug: the switch, the view (a colour per
  thing), the log of each thing; `PS2_FRAME_GEN_OBJECTS`, `_VIEW`, `_LOG`, `_TEST=<metres>` (the whole path checked by a slide).
- **0051-rd-paced-pictures** (rawdanger-recomp v0.10.7): more pictures a second than 60 with frame generation: keys.ini
  `fps_limit = 60 | 120 | 144 | 165 | 240 | none` (`PS2_FPS_LIMIT`), Settings > Display > Pictures a second. Above (or without) 60,
  the game's presents only take its picture; the window thread shows pictures made from it at the limit's pace, each with the
  camera and the bones of the moment by the clock. Stats: pictures shown and from the game a second.
- **0050-rd-frame-generation-bones** (rawdanger-recomp v0.10.6): frame generation moves the characters with their bones: each
  step mark also carries every character's bones (the character table's models, each bone's parent place and world matrix;
  `PS2_FRAME_GEN_BONES`), and a pixel within 35 cm of a bone moves with it between the two steps, turn included. Gaps filled from
  further out (the motion blur's trail). Settings > Debug: the bones view.
- **0049-rd-frame-generation** (rawdanger-recomp v0.10.5): frame generation (new interp.wgsl): the picture on screen moved to
  the camera of a moment between the last two game steps (smooth) or carried past the last one (predict), so the camera moves at
  60 pictures a second while the game steps 20 or 30 times. From the picture's depth (copied when its 3D is finished) and the
  game's world-to-screen matrix of each step, sent with the hero's limbs by host call 203 in order with the drawing (queue
  `kInterpMark`). keys.ini `frame_generation = off | smooth | predict`, Settings > Display, the PC options row; Settings > Debug:
  the made pictures' test views, its log, the next pictures saved (`PS2_PRESENT_DUMP=<vblank>,<base>[,<count>]`).
- **0048-rd-vulkan-scale-smaa-lookup-fov** (rawdanger-recomp v0.10.4): Settings > Display > Graphics API (keys.ini
  `graphics_api = auto | vulkan | dx12`; `PS2_GPU_BACKEND=vulkan-first | dx12-first` tries that API first and the other when it
  cannot start; auto keeps Direct3D 12 on Windows but takes Vulkan first above 4x); the inner resolution held to what the device
  binds of one buffer (Direct3D 12: 128 MB, so 4x; 5x and up failed every bind group and the game stopped or showed nothing);
  SMAA's edge test on a square-root brightness curve (the dark pictures had almost no edge past its threshold);
  `PS2_PRESENT_DUMP=<vblank>,<file.ppm>` (the picture as the window gets it, with SMAA's edges and weights); host call 203
  (`PS2_CAMERA_FRAME`, Raw Danger's own by default) runs the camera's step and tilts the view up past the ground while the orbit
  is at its lowest; the field of view in degrees across (`field_of_view = ps2 | N deg`, old per cent values converted); the wet
  look stronger (the pass runs after the colour filter since 0047).
- **0047-rd-ao-options-bars-steps** (rawdanger-recomp v0.10.3): the AO after the game's colour filter (it came out two or three
  times as dark under it), closer occluders only, gentler, once per game pixel (9x less work at 3x); the PC rows' spinner values
  drawn by the window in the game's font (the game draws a row's sprites from its word sheet only); the cutscene bars found
  while they slide in and out; the measured game steps in Settings > Debug > Stats and the log (PS2_STEPS_LOG); Pause in
  background off by default.
- **0046-rd-ease-by-time** (rawdanger-recomp v0.10.2): the hero's head turn and the wet look ease by time (the measured time
  between two of the hero's steps), so they keep their pace at 30 or 60 game steps a second.
- **0045-rd-ao-without-depth-filter** (rawdanger-recomp v0.10.1): the ambient occlusion also where the game has no depth
  filter (the tutorial: its filter is a glow made from the picture). With no depth filter for 60 frames, the AO runs when the
  finished full-width 3D picture is first read into another buffer (the 3D done, the HUD not drawn yet), once per frame.
- **0044-overclock-sway** (rawdanger-recomp v0.10.0): PS2_EE_OVERCLOCK=K (1-8): K charged cycles make one cycle of the clock
  that paces the vblanks, the timers and the IOP (PCSX2's EE cycle rate); Raw Danger at 60 steps a second needs 2. The livelier
  hero gets springs on the six hanging chains (coat tails, the skirt) and a slow weight shift standing still.
- **0043-debug-game-steps** (rawdanger-recomp v0.9.8): PS2_DEBUG_STEPS names the word of vblanks a step waits for; Settings >
  Debug forces 20, 30 or 60 steps a second (a fixed-step game: everything runs faster), for the uncapped frame rate.

## Goals of the fork

1. **Look like the real console.** Resolution x1 and "Text and menus: exact" in the F1 menu give the PS2's own picture;
   the game's post-processing filter stays on (the GPU path draws it exactly, so it is not removed).
2. **Run faster** without changing what the game does: measured first (`Performance report` in the launcher writes
   `PS2_HITCH_LOG` / `PS2_GPU_STAT` logs into `games\<name>\logs\`), then fixed where the time goes.

## Updating from upstream

Since v0.10.28: a three-way merge, as done for `be84718`. In a scratch git repository: upstream's base commit, our folder
committed on top of it, then `git merge` of upstream's newer commit; resolve the conflicts (keep ours where it is the game's
feature, add upstream's beside it), build the runtime and a game, compare a VRAM dump and a profile of the same state against
the build before (docs\DEBUG.md, v0.10.28), port the game once from scratch (the translator changes too), then write
`fork-on-<new base>.patch` with `git diff <new base>`. Before v0.10.28: the new upstream tree, then every numbered patch in order.
