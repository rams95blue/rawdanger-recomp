#pragma once

#include "../gs.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ps2::gs::gpu {

enum class Mode { off, mirror, primary };

struct DisplaySource {
    std::uint32_t fbp, fbw, psm, dbx, dby, width, height;
    bool halved;
    DisplayOverlay overlay;
};

struct SurfaceTarget {
    enum Kind { X11, Wayland, Canvas, Win32, Metal } kind;
    void *display;
    std::uint64_t window;
    void *surface;
    const char *selector;
    std::uint32_t width, height;
};

extern Mode g_current_mode;  // set by init(); read through mode() on every shape, so it is not a call
inline Mode mode() { return g_current_mode; }
bool init(Mode m, std::uint32_t scale = 0);  // scale 0: PS2_SCALE
// The same with real graphics chips only: false, and nothing kept open, when every API offers only a software adapter (Direct3D's WARP,
// "Microsoft Basic Render Driver") or none. gs.cpp asks this first when another renderer is built in (it may have a real chip on Direct3D 11).
bool init_hardware_only(Mode m);
// Windows: whether Direct3D 11 opens on a real graphics chip, named in `adapter` (d3d11_probe.cpp). Elsewhere false.
bool hardware_d3d11(std::string &adapter);
void draw(const State &s, const Vertex *v, int count);
void draw_strip(const State &s, const Vertex *v, int verts, std::uint64_t draw_mask);
void image_begin(const State &s);
void image_data(const std::uint8_t *data, std::size_t bytes);
void local_copy(const State &s);
void game_filter(const std::uint32_t *p, std::uint32_t n);
// rawdanger-recomp (v0.10.5): frame generation (interp.wgsl)
void picture_out();          // v0.10.73: the finished picture is copied to the screen's buffer
bool hud_picture_wanted();   // v0.10.68: the picture before and after the game's 2D, for the water on the lens
void hud_picture(int stage, std::uint32_t fbp, std::uint32_t bw, std::uint32_t psm);
void interp_capture(std::uint32_t zbp, std::uint32_t zpsm, std::uint32_t bw, std::uint32_t w, std::uint32_t h, float ofx, float ofy, std::uint32_t draws,
                    std::uint32_t fbp = 0, std::uint32_t fpsm = 0);
void set_frame_generation_hud_mask(bool on);
void set_frame_generation_fill_before(bool on);
bool frame_generation_fill_before();
bool frame_generation_hud_mask();
void interp_mark(const float *data, int n);
bool frame_generation_rests();   // v0.10.69: the game makes every picture itself: nothing is copied or noted for made ones
void interp_objects(const float *data, int n, const std::uint64_t *stats);
void set_frame_generation_objects(bool on);
bool frame_generation_objects();
void set_frame_generation(int mode);
int frame_generation();
bool motion_wanted();        // v0.10.73: frame generation or the temporal anti-aliasing: the steps' depth, cameras and moves are taken
void set_temporal_aa(bool on);
bool temporal_aa();
void set_temporal_aa_debug(int view, int hold, bool aside);
void temporal_aa_debug(int &view, int &hold, bool &aside);
void set_frame_generation_view(int view);
// rawdanger-recomp (v0.10.7): pictures at the window's pace (frame generation on, a limit other than 60; 0 none)
void set_fps_limit(int fps);
int fps_limit();
void set_paced_threads(bool on);
bool paced();
bool present_paced();
void paced_counts(std::uint64_t &made, std::uint64_t &taken);
int frame_generation_view();
void set_frame_generation_log(bool on);
bool frame_generation_log();
void dump_presents(const std::string &base, int count);
void game_post(const std::uint32_t *p);   // rawdanger-recomp (v0.10.36): bloom, depth of field, motion blur, colour grade, shadow (64 words)
void far_shares(float (&all)[16], float (&top)[16]);   // v0.10.65
void hand_light(const std::uint32_t *p);   // rawdanger-recomp v0.10.63: a hand lamp's light from the depth (64 words)
void game_ao(const std::uint32_t *p);   // rawdanger-recomp: ambient occlusion from the game's depth, before its colour filter, and the wet look (64 words)   // rawdanger-recomp: the game's colour filter in one pass (gs.cpp rdfilter; n words)
void load_clut(std::uint64_t tex0, std::uint64_t texclut);
// Where the upload under way stands: false when none is; else the pixel it is at, counted from the rectangle's corner, and the bytes of that
// pixel that came already (below one pixel's). image_resume goes on from such a place in a memory that write_state has filled.
bool image_progress(std::uint32_t &x, std::uint32_t &y, std::uint8_t (&part)[4], std::uint32_t &part_bytes);
void image_resume(const State &s, std::uint32_t x, std::uint32_t y, const std::uint8_t *part, std::uint32_t part_bytes);
void flush();
void texflush();
// Waits for the work already handed to the GPU. submit_pending false leaves the batch in the making alone, so the caller can reuse a
// range of the texture arena while the draws of the frames before still read from it.
void wait_idle(bool submit_pending = true);
void download(std::uint8_t *memory, std::uint32_t offset = 0, std::uint32_t bytes = kMemorySize);
bool download_async(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes, std::uint32_t serial);
bool finish_download(std::uint32_t serial);
// The depth round trip: trip_save copies graphics memory offset..offset+bytes (every sample) into one of
// kTripSlots copies, trip_restore puts it back in place of the upload under way (false, and nothing done, unless that upload has had
// no data yet), trip_read gives the copy's bytes as a download would have. trip_supported: the compute path only, not PS2_GPU_HW.
inline constexpr std::uint32_t kTripSlots = 4;
bool trip_supported();
void trip_save(std::uint32_t slot, std::uint32_t offset, std::uint32_t bytes);
bool trip_restore(std::uint32_t slot, std::uint32_t offset, std::uint32_t bytes);
void trip_read(std::uint32_t slot, std::uint32_t bytes, std::uint8_t *out);
void read_state(std::vector<std::uint32_t> &vram, std::uint32_t &scale, std::vector<std::uint32_t> &clut);
void write_state(const std::vector<std::uint32_t> &vram, std::uint32_t scale, const std::vector<std::uint32_t> &clut);
bool display(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
bool display_async(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
bool attach_surface(const SurfaceTarget &target);
void resize_surface(std::uint32_t width, std::uint32_t height);
bool has_surface();
void detach_surface();  // gives the window back, so that another renderer can draw into it (attach_surface takes it again)
// Another renderer takes over while the game runs (gs.cpp, use_backend): suspend gives the graphics chip's memory back and turns drawing
// off; the device and the compiled programs stay, so resume only makes empty memory at `scale` (write_state fills it). can_suspend: not
// while the card path (PS2_GPU_HW), the bench or a profile holds the memory.
bool can_suspend();
void suspend();
bool suspended();
bool resume(std::uint32_t scale);
bool present(const DisplaySource &src);
std::uint32_t scale();
void set_scale(std::uint32_t s);
double busy_ms();
void stats();

}
