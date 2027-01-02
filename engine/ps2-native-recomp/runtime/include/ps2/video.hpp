#pragma once
#include <vector>
#include <string>
#include <cstdint>

namespace ps2 {
// Display-only options, independent of emulated GS state and save states.
// bit 0: edge antialiasing.
// bit 2: sharp enlargement (cubic plus light contrast-adaptive sharpening), the other two bits are not used with it.
// bit 1: soft enlargement (a smooth blend everywhere) instead of the sharp one (hard pixels, only their borders blend).
void set_video_options(std::uint32_t options);
std::uint32_t video_options();
// bit 3 (rawdanger-recomp): whole-number scaling, every console row the same height in the window.
// rawdanger-recomp: rain drops on the lens (count drops of x, y, radius, opacity; up to 48), drawn over the picture
// rawdanger-recomp: rain on the lens (host/lens_rain.cpp): count drops of 8 floats (x, y, radius, opacity, trail, stretch, seed,
// 0), how misted the lens is (0 ... 1) and a clock in seconds
void set_lens_drops(const float *drops, unsigned count, float mist, float clock, float beads, float bead_size, float frost);   // (up to 256; beads: how thick the fine ones lie, 0 ... 1)
void set_lens_ui_beads(const float *beads, unsigned count);   // v0.10.69: the beads on the game's HUD (host/ui_water.cpp): x, y (0 ... 1 of the picture), radius (of its height), ice * 50 + seed; at most 64
int lens_ui_corners(float box[2][4]);   // v0.10.69: where the HUD's two bottom corner pieces are (x0 y0 x1 y1, 0 ... 1): bit 0 the left, bit 1 the right
void set_lens_pattern(float n);   // v0.10.74: a whole number, 0 ... 250: which pattern the frost, the dust and the mist have
void set_lens_ui_ice(float ice, float grime);   // v0.10.69: ice on the HUD, dust and soot on it (0 ... 1)
void set_lens_ui(float wet, float snow, float warm);   // v0.10.68: how wet the game's HUD looks, the snow on it, a fire's warm light (0 ... 1)
void set_lens_air(float dust, const float heat[12]);   // v0.10.66: dust on it (0 ... 1); three fires' hot air (x, y, reach, strength; 0 none, the first ones first)
// rawdanger-recomp: the sound chip's reverb (the game's echo of rooms and tunnels), on unless the player switches it off
void set_reverb(bool on);
void set_sound_quality(int cubic);   // v0.10.29: 1 cubic interpolation of the voices (clearer), 0 linear (as before)
// rawdanger-recomp: the inner resolution while the game runs (1 to 8 times the console's), at the next picture; no restart
void set_internal_scale(unsigned scale);
unsigned internal_scale();
// rawdanger-recomp (v0.10.4): the highest inner resolution the graphics device can hold (Direct3D 12: 4x), and the graphics API in use
// ("Direct3D 12", "Vulkan", ...; "none" before the GPU started or without it)
unsigned max_internal_scale();
const char *graphics_api();
// rawdanger-recomp: the SMAA preset when SMAA is on: 1 low, 2 medium, 3 high, 4 ultra
void set_smaa_quality(unsigned quality);
// rawdanger-recomp v0.10.28: upstream's skip of a picture the game did not change (PS2_PRESENT_SKIP; not while frame generation or the
// lens rain moves things over a still picture), and its counts (pictures shown, skipped)
void set_present_skip(bool on);
bool present_skip();
void present_skip_counts(unsigned long long &shown, unsigned long long &skipped);
// rawdanger-recomp (v0.10.29): the merge's GPU changes, each turned off while playing (Settings > Debug): 0 uploads in 8 x 8 squares,
// 1 the snapshot cut to the pages read, 2 DXC's sums written as fma() (applies only with DXC), 3 the 2D edge clamp
// rawdanger-recomp (v0.10.29): the dynamic HUD: how visible the game's HUD is (0 hidden .. 1 as the game draws it); known: PS2_HUD_TEX says
// which textures it is
void set_hud_fade(float visible);
// rawdanger-recomp (v0.10.29): softer character lighting: the game's per-vertex light with a wrapped falloff (vu_micro.cpp, charlight),
// only on batches whose colours it can work out to what the game wrote. 0 as the game, 1 soft; counts: batches lit again, checked
// and left as they were
void set_char_light(int mode);
int char_light();
void char_light_counts(unsigned long long &lit, unsigned long long &other);
void char_light_rigid(unsigned long long &rigid);   // of those lit, the rigid pieces (heads, hair)
void set_rim_light(int mode);        // v0.10.29: the characters' rim light, 0 off, 1 soft, 2 strong
int rim_light();
unsigned long long rim_light_count();   // batches given a rim light
void set_fog(int mode);              // v0.10.29: the GS's distance fog: 0 the game's, 1 light (half), 2 off
int fog();
void set_wet_sheen(int on);          // v0.10.29: the player's highlights as the clothes get wet
int wet_sheen();
unsigned long long wet_sheen_count();   // the player's batches given the sheen
// rawdanger-recomp (v0.10.29): an upload the game made into block `bp` with buffer width `bw` (one PS2_KEEP_UPLOADS names), as passed:
// raster order, an index (4 or 8 bits) or a colour (32) per pixel, on a canvas the buffer's width; serial changes with each upload into it
bool kept_upload(std::uint32_t bp, std::uint32_t bw, std::uint32_t &psm, std::uint32_t &width, std::uint32_t &height, std::vector<std::uint32_t> &px,
                 std::uint64_t *serial = nullptr);
bool hud_fade_known();
void set_hud_aspect(bool on);          // v0.10.29: the HUD keeps its 4:3 shape in widescreen (PS2_HUD_ASPECT=0 starts it off)
std::uint32_t hud_draws_take();        // v0.10.29: pieces of the game's HUD drawn since the last call (none while a scene plays)
bool gpu_switch(int which);
bool gpu_switch_applies(int which);
void set_gpu_switch(int which, bool on);
unsigned smaa_quality();
// v0.10.18: measure the GPU work of the frame after next, by kind and per drawing run, into the log ([bench], [bench-run]);
// the same as PS2_GPU_BENCH=<vblank>,<repeats> but asked while the game runs (Settings > Debug)
void gpu_bench_request(unsigned reps);   // v0.10.17 (the F9 recording's aa column): 1 ... 4, 8 FXAA
// rawdanger-recomp: the filter of upscaled 2D art (0 soft, 1 sharp, 2 sharpest), at the next picture
void set_sharp_2d(unsigned sharp);
// rawdanger-recomp: the Japanese release's pictures (texture overrides under jp/) on or off, at once
void set_jp_textures(bool on);
bool jp_textures();
// rawdanger-recomp v0.10.28: texture packs (PS2_TEX_PACKS: a folder of packs, each a folder with a textures_index.tsv), on or off at
// once; read again (a pack added or changed); the dump of the textures the game draws (into dir, or PS2_TEX_DUMP_DIR) from now on;
// counts for the menus: packs, their pictures, pictures dumped, pack pictures decoded beside the game (streamed)
void set_texture_packs(bool on);
bool texture_packs();
void reload_textures();
void set_texture_dump(bool on, const std::string &dir = {});
bool texture_dump();
void texture_counts(unsigned &packs, unsigned &pictures, unsigned &dumped, unsigned &streamed);
bool texture_replacing();   // the engine replaces textures at all (else packs and the dump need a start with PS2_TEX_PACKS)
// v0.10.30: one texture override the host watches (by its key in the overrides' list), and how many drawings have used its picture since
void watch_texture_override(std::uint64_t key);
std::uint32_t texture_override_uses();
// rawdanger-recomp: the opacity of the cutscenes' black bars (full-width untextured black sprites at the top and bottom edge),
// 0 (left out: the picture fills the screen) to 100 (as the game draws them)
void set_bar_opacity(unsigned percent);
// rawdanger-recomp: milliseconds since the cutscenes' black bars were last drawn (a large number when never; the first call starts the watch)
std::int64_t ms_since_cinema_bars();
// rawdanger-recomp: note where the game's 2D lies (HUD, texts) so the rain on the lens stays under it (on while drops fall)
void set_ui_boxes(bool on);
// rawdanger-recomp (v0.10.5): frame generation: 0 off, 1 smooth (the camera between the last two game steps), 2 predict (carried on
// past the last step). frame_step: a game step began; data: the world-to-screen matrix (16 floats, row-major, row vectors) the pictures
// before it were drawn with, then the hero's limbs (a count, then 8 floats each: number, both ends, radius); n floats in all.
void set_frame_generation(int mode);
int frame_generation();
void frame_step(const float *data, int n);
// v0.10.73: temporal anti-aliasing: the 3D of each step drawn a fraction of a sample aside and brought together with the pictures before
// (gpu.cpp taa). Settings > Debug: view (0 the picture, 1 how many pictures are in each pixel, 2 the moves), the most mixed, drawn aside at all
void set_temporal_aa(bool on);
bool temporal_aa();
bool motion_wanted();   // that or frame generation: the steps are told (frame_step)
void set_temporal_aa_debug(int view, int hold, bool aside);
void temporal_aa_debug(int &view, int &hold, bool &aside);
// Settings > Debug: what frame generation draws (0 the picture, 1 the places nothing landed on in magenta, 2 the depth moved, 3 the
// pixels moved with a bone, a colour each), its log
// lines, and the next presents saved as the window gets them (base.0.ppm, base.1.ppm, ...: after SMAA and frame generation, with
// SMAA's edges and weights, frame generation's depth and keys beside them)
void set_frame_generation_view(int view);
int frame_generation_view();
void set_frame_generation_log(bool on);
bool frame_generation_log();
void dump_presents(const char *base, int count);
// rawdanger-recomp (v0.10.7): more pictures a second than the console's 60. With frame generation on and a limit other than 60
// (0: none), the game's presents only take its picture and the window thread shows pictures made from it at the limit's pace, each
// with the camera of the moment by the clock (present_paced, from the window's loop; set_paced_threads: the window runs the game on
// its own threads, the only case where it can keep a pace). paced_counts: pictures shown and game pictures taken so far.
void set_fps_limit(int fps);
// v0.10.8, Settings > Debug: frame generation moves the things that moved (cars, debris, doors; on by default)
void set_frame_generation_objects(bool on);
bool frame_generation_objects();
// Settings > Debug: each thing found to have moved, one line in the log (where, how far, how far off a rigid move)
void set_frame_generation_objects_list(bool on);
// v0.10.9, Settings > Debug: in the made pictures only the HUD's own pixels stay (on), or its boxes whole (off, to compare)
void set_frame_generation_hud_mask(bool on);
bool frame_generation_hud_mask();
// v0.10.9, Settings > Debug: the gaps behind what moved aside filled from the step before's picture (on), or only stretched from beside them
void set_frame_generation_fill_before(bool on);
bool frame_generation_fill_before();
bool frame_generation_objects_list();
int fps_limit();
void set_paced_threads(bool on);
bool paced_presents();
bool present_paced();
void paced_counts(std::uint64_t &made, std::uint64_t &taken);
void set_debug_text(bool on);
// rawdanger-recomp: Raw Danger's colour filter done in one pass (1, PS2_GAME_FILTER_PASS=1) or drawn the game's way (0, slow); from
// the next frame
void set_game_filter_pass(int mode);
// rawdanger-recomp: ambient occlusion from the game's depth before its colour filter (0 off, 1 light, 2 strong; the GPU only)
void set_ambient_occlusion(int level);   // 0 off, 1 light, 2 strong, 3 high (v0.10.36)
int ambient_occlusion();
// v0.10.36: the picture's effects after the 3D: 0 bloom (0 off, 1 soft, 2 strong), 1 depth of field (0 off, 1 in scenes, 2 always),
// 2 motion blur (0 off, 1 light, 2 strong), 3 colour grade (0 off, 1 film, 2 cold, 3 warm, 4 bleach bypass, 5 noir), 4 contact
// shadows (0 off, 1 light, 2 strong)
void set_post_effect(int which, int value);
int post_effect(int which);
// rawdanger-recomp v0.10.62: the crowd's cut-out people (cards that face the camera) stand upright (1) or face the camera as the game
// draws them (0); vif.cpp crowdcards. note_crowd_camera: the emulation thread, once a frame
void set_crowd_cards(int mode);
// v0.10.63: the hand lamps' light: 0 the game's (flat inside a volume), 1 soft (per pixel: by distance, angle and surface)
void gpu_profile(const std::string &path);   // v0.10.70: the next pictures timed pass by pass on the graphics card, into this file (the slow watchdog)
// v0.10.72: the wait for the screen's next picture on the submit thread, beside the next picture's drawing; how many pictures may wait for the screen
void set_lamp_shadows(bool on);   // v0.10.72: shadows from the hand lamps and the headlights
bool lamp_shadows();
void set_late_present(bool on);
bool late_present();
void late_present_time(std::uint64_t &ns, std::uint64_t &n);
void set_picture_queue(int pictures);
int picture_queue();
void set_exact_copy(bool on);   // v0.10.71: the finished picture goes to the screen line for line, not stretched by one line and blended
bool exact_copy();
void set_pixel_ops(bool on);   // v0.10.70: the game's full-screen steps done together in one pass (Settings > Debug)
bool pixel_ops();
void pixel_op_counts(std::uint64_t &steps, std::uint64_t &passes);
void set_hand_light_smooth(float metres);   // v0.10.71: how far the lamps' light rounds flat triangles
float hand_light_smooth();
// v0.10.71: style 0 the game's, 1 the engine's, 2 none; size, length, light and amount in percent
void set_water_drips(int style, int size, int length, int light, int amount);   // v0.10.69: the drops that fall off wet people (Raw Danger's sizuku picture)
bool water_drips_available();
bool hand_light_available();
void set_hand_light(int mode);
int hand_light();
int crowd_cards();
void note_crowd_camera();
void note_crowd_camera_sent();   // v0.10.64: the emulation thread, as the game starts VIF1's transfer
void crowd_cards_counts(std::uint64_t &seen, std::uint64_t &turned);
int mesh_shadow_mode();   // rawdanger-recomp v0.10.48: the characters' own shadows (0 the game's, 1 soft, 2 dark; vu_micro.cpp)
bool far_shares(float (&all)[16], float (&top)[16]);   // v0.10.65: how much of the picture (its top third) lies at 1 m x 2^(i/2); false: no graphics card
void set_rain(const float *v);   // v0.10.65: eleven numbers (the last: snow, 0 ... 1): how hard (0 none ... 1), time, yaw, pitch, pixels a slope across / down, slant, the camera's x y z
// v0.10.74: what depth of field and motion blur need of the view, each game step: back: from this picture's screen (x, y, depth, 1; row vectors) to the
// last one's; hero: his middle on the screen (with the window's offset), his distance, half his width and height there in game pixels (0: none:
// his own eyes); seconds: the step's length; horizon: its line on the screen (with the offset; 0 none)
void set_post_view(const float back[16], const float hero[5], float seconds, float horizon);
// rawdanger-recomp: the wet look: how wet the hero is (0 to 1) and the hero's limbs as capsules in GS window coordinates, 7 floats
// each (x0, y0, x1, y1, radius, nearest depth, farthest depth); darkened in the AO pass (the GPU only)
void set_wet_look(float amount, const float *capsules, int count);   // v0.10.35: 8 floats a capsule (the 8th: its share of `amount`, 0 ... 1)
void set_wet_look_others(float amount, const float *capsules, int count);   // v0.10.35: the other heroes' (the partner), the same way
// rawdanger-recomp (v0.9.6, Settings > Debug): what the 3D picture shows: 0 itself, 1 the AO alone (white: none, dark: shaded),
// 2 the depth (near white, far dark, the sky black), 3 the wet look's capsules on the picture (the GPU only)
void set_debug_view(int view);
int debug_view();
int game_filter_pass();   // rawdanger-recomp: a developers' scene is on screen: its font drawn at its own size (gs.cpp, sjis)
// rawdanger-recomp: the keys shown instead of the PlayStation symbols in the game's font (cross, circle, square, triangle; short
// names of 1 to 3 letters, "" keeps the symbol); see gpu.cpp, draw_prompt_caps
void set_button_prompts(const std::string labels[4]);
bool reverb();
void set_video_scale(std::uint32_t scale);
std::uint32_t video_scale();
// Deinterlace mode for the Classic GPU present pass: 0 = auto (an interlaced picture's two fields
// blended), 1 = off (the field alone), 2 = blend (each picture blended over three of its own lines).
void set_deinterlace_mode(int mode);
int deinterlace_mode();
// The PCSX2 texture pack: whether one was loaded at start-up, and whether its replacements are drawn (the F1 menu switches it live).
void set_tex_pack_loaded(bool loaded);
bool tex_pack_loaded();
void set_tex_pack_on(bool on);
bool tex_pack_on();
}
