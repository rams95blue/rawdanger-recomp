#include "dmac.hpp"
#include "dispatch_cache.hpp"
#include "gs/gif.hpp"
#include "vif.hpp"
#include "vu_micro.hpp"
#include "gs/backend.hpp"
#include "gs/gs.hpp"
#include "gs/queue.hpp"
#include "hw.hpp"
#ifdef PS2_GPU
#include "gs/gpu/hwdraw.hpp"
#endif
#include "interp.hpp"
#include "iop/iop.hpp"
#include "iop/sif.hpp"
#include "iop/sio2.hpp"
#include "iop/spu2.hpp"
#include "ipu/ipu.hpp"
#include "ps2/crash.hpp"
#include "ps2/disc.hpp"
#include "ps2/ee_live.hpp"
#include "kernel.hpp"
#include "load_stats.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/hide_home.hpp"
#include "ps2/os.hpp"
#include "ps2/pace.hpp"
#include "ps2/state.hpp"
#include "ps2/snapshot.hpp"
#include "ps2/state_request.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"

#ifdef __EMSCRIPTEN__
#include <bit>
#include <emscripten.h>
#endif

#include <algorithm>
#include <cmath>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <dlfcn.h>
#include <pthread.h>
#endif
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <stdexcept>
#ifndef __EMSCRIPTEN__
#include <array>
#include <condition_variable>
#include <ctime>
#include <initializer_list>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#endif

int shadow_slant_mode();     // (vu_micro.cpp, v0.10.54)
float shadow_slant_reach();

namespace ps2 {

Cpu g_cpu;
Options g_options;

bool frame_capture_requested(std::uint64_t frame) {
    if (g_options.frame_every && frame % g_options.frame_every == 0) return true;
    return std::binary_search(g_options.frame_capture_frames.begin(), g_options.frame_capture_frames.end(), frame);
}

// What the game's controller port gets: the pad state of one port as the host tells it. The host (window thread) writes g_pad_in at any
// time; the emulation takes it over once per frame (latch_pads), so a run is the same however the host's timing falls. The recording
// (quick_keys.inc) notes what was taken over.
constexpr int kPads = 4;  // the host's controllers; the second pair fills a multitap's slots when PS2_MULTITAP=1

struct PadSample {
    std::uint16_t buttons = 0;
    std::uint8_t axes[4] = {0x80, 0x80, 0x80, 0x80};  // right x, right y, left x, left y (as set_pad_axis numbers them)
    std::uint8_t l2 = 0xFF, r2 = 0xFF;                // pressure of L2 and R2
    bool connected = false;
    bool operator==(const PadSample &o) const {
        return buttons == o.buttons && std::memcmp(axes, o.axes, 4) == 0 && l2 == o.l2 && r2 == o.r2 && connected == o.connected;
    }
};

// the quick keys F5, F8 and F9 (quick_keys.inc, further down in this file)
namespace quick {
// Called by vblank with the pad state the host asked for; a recording notes it, a replay replaces it by the recorded one. `apply` is the
// set of ports (bit 0 = port 1) that must be given to the game: the ones the host changed, and all of them at the first frame.
void pads_hook(PadSample (&pads)[kPads], unsigned &apply);
// every frame: the checkpoints of a recording or a replay
void frame_check();
bool vblank_tick();
void service();
void finish();
void on_present(const gs::DisplayRegs &regs);
std::string card_note(const std::filesystem::path &state_file);
}

// rawdanger-recomp v0.10.32: a host call that runs the game's code (call()) can find the game switching threads in it: the kernel
// marks the pc (kUnwind) and every translated frame returns, so the scheduler can run the other thread and later resume this one
// where it stopped. The host function must then touch nothing more: no other guest call (it would replace the marked pc), no
// register put back (they are the next thread's, or saved already). The thread finishes the game's function when it resumes, and
// that function returns to the host call's caller (its ra), as if the call had been plain. Before this, the host call went on, the
// dispatcher took ra as the next pc and the thread ran on with the inner function's stack: the "missing code at 0x00000000 (ra
// 0x00000000)" crashes (the pause box under [Engine text layer], the camera under [Free camera everywhere]).
inline bool guest_unwound(const Cpu &c) { return (c.pc & kUnwind) != 0; }

namespace {

constexpr std::int64_t kMaxSlice = 20000;

struct Event {
    int id;
    std::uint64_t at;
    std::function<void()> action;
};

std::uint64_t g_base = 0;
std::int64_t g_given = 0;
std::uint64_t g_slices = 0;  // slices begun (slice_number)
// The EE's speed against the console's clock, in percent (PS2_EE_SPEED, 50 to 400; 100 = the console). The budget counts
// guest cycles; now() moves on by (cycles given - budget left) * 100 / speed, so at 200 the EE does twice the work per
// vblank (a game that drops frames because its frame takes longer than the console allows, e.g. a 60 fps patch, keeps up).
// Everything else (vblank, timers, DMA, IOP, sound) keeps the console's timing. 100 is the console exactly.
std::int64_t g_ee_speed = 100;
std::vector<Event> g_events;
std::atomic<bool> g_halted{false};  // set by the window thread when it is closed, read by the emulation thread (and the vector unit loops)
std::string g_halt_reason;
std::uint64_t g_frames = 0;
bool g_rollback_replay = false;
bool g_rollback_yield = false;
bool g_rollback_changed = false;
bool g_rollback_lockstep = false;
// v0.10.42: who speaks now (the lip movement, talk below): the speaking character's number from the line's record (0xFF: the
// player's), whether the line is voiced, and the frame it came up and was last typed
std::atomic<int> g_talk_who{-1};
std::atomic<bool> g_talk_voiced{false};
std::atomic<std::uint64_t> g_talk_since{0}, g_talk_seen{0};
std::uint32_t g_talk_record = 0;
std::uint64_t g_iop_synced = 0;
bool g_state_request = false;
bool g_file_state_request = false;  // the request is for --save-state, not (only) for a key
bool g_resumed = false;
bool g_preempting = false;
bool g_prediction_done = false;
std::uint64_t g_prediction_target = 0;
struct Preview {
    std::vector<std::uint32_t> pixels;
    std::uint32_t width = 0, height = 0;
    bool ready = false;
} g_preview;
std::atomic<int> g_state_operation{0};
std::mutex g_state_mutex;
std::string g_state_path;
void (*g_state_complete)(bool, bool) = nullptr;

std::atomic<std::uint32_t> g_video_options{0};
std::atomic<std::uint32_t> g_video_scale{1};
std::atomic<bool> g_tex_pack_loaded{false};
std::atomic<bool> g_tex_pack_on{true};

std::uint64_t next_event_time() {
    std::uint64_t t = UINT64_MAX;
    for (const Event &e : g_events) t = std::min(t, e.at);
    return t;
}

void run_due_events() {
    sync_iop();
    for (;;) {
        const std::uint64_t t = now();
        auto it = std::min_element(g_events.begin(), g_events.end(), [](const Event &a, const Event &b) { return a.at < b.at; });
        if (it == g_events.end() || it->at > t) return;
        auto action = std::move(it->action);
        g_events.erase(it);
        ++hw::g_span_seq;  // the action may write to main memory
        action();
        if (g_prediction_done || g_rollback_yield) return;
    }
}

void refill(Cpu &c) {
    if (hw::g_store_probe.on) [[unlikely]] hw::store_probe(false);
    const std::uint64_t t = now(), next = next_event_time();
    std::int64_t slice = kMaxSlice;
    if (next != UINT64_MAX) slice = std::clamp<std::int64_t>(static_cast<std::int64_t>(next - std::min(next, t)), 1, kMaxSlice);
    set_budget(c, slice);
}

// The EE cycles from the start of field `field` (the count of V-blanks before it) to the next V-blank. PAL is 50 fields a second;
// every other mode (NTSC, the progressive and HD ones) is 60000/1001, 59.94, as on the console: a field is kEeClock * 1001 / 60000 =
// 4,920,115.2 cycles, and the fifth left over is carried, so every fifth field is a cycle longer and five fields are exactly
// 24,600,576 cycles. At 60 the pictures ran 0.1 % ahead of the sound the SPU2 makes at 48000 Hz of IOP time, and a film whose
// pictures a game counts in fields drifted against its own sound stream by about a millisecond a second.
std::uint64_t frame_cycles(std::uint64_t field) {
    if (g_options.pal) return kEeClock / 50u;
    constexpr std::uint64_t num = kEeClock * 1001u, den = 60000u;
    const std::uint64_t phase = field % 5u;  // num * 5 / den is whole, so the pattern repeats every five fields
    return (phase + 1u) * num / den - phase * num / den;
}

void dump_frame() {
    std::vector<std::uint32_t> rgba;
    std::uint32_t w = 0, h = 0;
    if (!display_frame(rgba, w, h)) return;
    char name[32];
    std::snprintf(name, sizeof name, "/frame_%05llu.ppm", static_cast<unsigned long long>(g_frames));
    std::FILE *f = os::open(g_options.frames_dir + name, "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (std::uint32_t p : rgba) {
        const std::uint8_t px[3] = {static_cast<std::uint8_t>(p), static_cast<std::uint8_t>(p >> 8), static_cast<std::uint8_t>(p >> 16)};
        std::fwrite(px, 1, 3, f);
    }
    std::fclose(f);
}

void apply_presses() {
    // Once the last press is over the pad is left alone, so the web page's live input works after a scripted start.
    std::uint64_t last = 0;
    for (const Press &p : g_options.presses) last = std::max<std::uint64_t>(last, p.frame + p.frames);
    if (!g_options.presses.empty() && g_frames <= last) {
        std::uint16_t masks[kPads] = {};
        std::uint8_t sticks[kPads] = {};
        bool scripted[kPads] = {};
        for (const Press &p : g_options.presses) {
            if (p.pad < 0 || p.pad >= kPads) continue;
            scripted[p.pad] = true;  // the pad is released between its presses too, not left holding the last one
            if (g_frames < p.frame || g_frames >= p.frame + p.frames) continue;
            masks[p.pad] |= p.buttons;
            sticks[p.pad] |= p.stick;
        }
        for (int pad = 0; pad < kPads; ++pad) {
            if (!scripted[pad]) continue;
            set_pad_connected(pad, true);  // a pad a script presses is plugged in for the whole run
            set_pad_buttons(masks[pad], pad);
            set_pad_axis(2, (sticks[pad] & 4u) ? 0x00 : (sticks[pad] & 8u) ? 0xFF : 0x80, pad);
            set_pad_axis(3, (sticks[pad] & 1u) ? 0x00 : (sticks[pad] & 2u) ? 0xFF : 0x80, pad);
        }
    }
    if (!g_options.axis_presses.empty()) {
        // Outside a hold the stick rests; within one it takes the given tilt.
        std::uint8_t axes[4] = {0x80, 0x80, 0x80, 0x80};
        for (const AxisPress &p : g_options.axis_presses)
            if (g_frames >= p.frame && g_frames < p.frame + p.frames) axes[p.axis] = p.value;
        for (int a = 0; a < 4; ++a) set_pad_axis(a, axes[a], 0);
    }
}

std::mutex g_pad_lock;
PadSample g_pad_in[kPads];
unsigned g_pad_dirty = 0;  // ports whose state the host changed since the last frame

void pad_init() {
    static const bool once = [] {
        g_pad_in[0].connected = true;  // port 1 is plugged in from the start (g_plugged in sio2.cpp), the other pad slots are not
        return true;
    }();
    (void)once;
}

std::atomic<bool> g_drive_back{true};   // v0.10.32: keys.ini drive_back (latch_pads)
std::atomic<bool> g_boat_steer{[] { const char *v = std::getenv("PS2_BOAT_STEER"); return !(v && *v == '0'); }()};   // v0.10.68: keys.ini boat_steer (latch_pads)
std::atomic<int> g_seat_look[2] = {};   // v0.10.74: the right stick while driving from the seat (x, y from the middle): his glance, walk_view_after
std::atomic<bool> g_car_windows{true};   // v0.10.74: keys.ini car_windows (car_people, gs/gpu/gpu.cpp)
std::atomic<bool> g_drive_steer{true};  // v0.10.33: keys.ini drive_steer (latch_pads)
// v0.10.42 (asked: "a warp map selection for quick navigation"): Settings > Debug "Warp". Reverse engineered: the game's map table
// is 7 pointers at 0x3BD7F0 (areas 0 to 6; area 0 is empty), each to 32-byte records until a zero word: +0 the map's data,
// +4 its file ("M2_03_00.BIN"), +8 its folder and name ("AREA02\M2_03_00"), +0x10 the area, +0x14 and +0x18 the map's two numbers
// (45 maps on the US disc). The developers' map select (scene 41, 0x1881F0) starts on the place remembered at 0x4922D0 (area, the
// two numbers, the gate: written by 0x11C720, read by its start 0x1884C0, which finds the record with 0x11C010), and its Cross
// loads it with 0x11C3E0 (area, numbers, gate), which keeps the place running at 0x4922C0. The warp writes the place chosen into
// 0x4922D0, asks for scene 41 (the next-scene word), and once it runs presses Cross for it, in the game's own frames: the game's own
// loader does the rest, as from the map select by hand. PS2_WARP="TABLE,SELECT,NEXT,NOW,MAPSEL,GAME" (the launcher, US program:
// "3BD7F0,4922D0,48F48C,48F488,41,21"); from the game itself only (scene GAME), as the map select.
namespace warp {
struct Spec { bool set = false; std::uint32_t table = 0, sel = 0, next = 0, now = 0, mapsel = 0, game = 0; };
const Spec &spec() {
    static const Spec s = [] {
        Spec r;
        unsigned long v[6] = {};
        if (const char *e = std::getenv("PS2_WARP"); e && std::sscanf(e, "%lx,%lx,%lx,%lx,%lu,%lu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 6)
            r = {true, static_cast<std::uint32_t>(v[0]), static_cast<std::uint32_t>(v[1]), static_cast<std::uint32_t>(v[2]), static_cast<std::uint32_t>(v[3]),
                 static_cast<std::uint32_t>(v[4]), static_cast<std::uint32_t>(v[5])};
        return r;
    }();
    return s;
}
std::atomic<int> g_phase{0};   // 0 idle, 1 asked, 2 waiting for the map select, 3 in it (Cross soon), 4 Cross given
std::atomic<int> g_result{0};  // 1 done, -1 not from the game, -2 the map select did not come
std::uint32_t g_area = 0, g_a = 0, g_b = 0, g_gate = 0;
std::uint64_t g_at = 0;
bool g_cross = false;
// once a frame (latch_pads): returns whether Cross is held for the game
bool request(std::uint32_t area, std::uint32_t a, std::uint32_t b, int gate);
bool step() {
    const Spec &s = spec();
    // (tests: PS2_WARP_TEST="FRAME,AREA,A,B,GATE": the warp asked for at that frame)
    if (static const char *t = std::getenv("PS2_WARP_TEST"); t && *t) {
        static bool asked = false;
        unsigned long long f = 0;
        unsigned long ar = 0, a = 0, b = 0;
        int gate = 0;
        if (!asked && std::sscanf(t, "%llu,%lu,%lu,%lu,%d", &f, &ar, &a, &b, &gate) == 5 && g_frames >= f) asked = request(ar, a, b, gate) || true;
    }
    const int ph = g_phase.load();
    if (!s.set || ph == 0) return false;
    const std::uint32_t now = ld32(s.now);
    if (ph == 1) {
        if (now != s.game) { g_phase = 0, g_result = -1; return false; }
        st32(s.sel, g_area), st32(s.sel + 4, g_a), st32(s.sel + 8, g_b), st32(s.sel + 12, g_gate);
        st32(s.next, s.mapsel);
        g_phase = 2, g_at = g_frames;
        std::fprintf(stderr, "[warp] area %u map %u-%u gate %d: asking for the map select\n", g_area, g_a, g_b, static_cast<int>(g_gate));
        return false;
    }
    if (ph == 2) {
        if (now == s.mapsel) { g_phase = 3, g_at = g_frames; return false; }
        if (g_frames - g_at > 300) { g_phase = 0, g_result = -2; return false; }
        st32(s.next, s.mapsel);
        return false;
    }
    if (ph == 3) {   // (its start and fade first: Cross from 1.5 s on, eight frames down in every 40, until it leaves)
        const std::uint64_t t = g_frames - g_at;
        if (now != s.mapsel || t > 600) g_phase = 4;
        return now == s.mapsel && t >= 90 && (t - 90) % 40 < 8;
    }
    if (now != s.mapsel || g_frames - g_at > 240) {   // (gone to the map's loading: done)
        g_result = now != s.mapsel ? 1 : -2;
        g_phase = 0;
        std::fprintf(stderr, "[warp] %s\n", now != s.mapsel ? "loading the map" : "the map select did not answer");
    }
    return false;
}
bool request(std::uint32_t area, std::uint32_t a, std::uint32_t b, int gate) {
    if (!spec().set || g_phase.load() != 0) return false;
    g_area = area, g_a = a, g_b = b, g_gate = static_cast<std::uint32_t>(gate);
    g_result = 0;
    g_phase = 1;
    return true;
}
}  // namespace warp
void latch_pads() {
    PadSample pads[kPads];
    unsigned apply;
    {
        std::lock_guard<std::mutex> hold(g_pad_lock);
        pad_init();
        for (int p = 0; p < kPads; ++p) pads[p] = g_pad_in[p];
        apply = g_pad_dirty;
        g_pad_dirty = 0;
    }
    quick::pads_hook(pads, apply);
    static const bool pad_log = std::getenv("PS2_PAD_TEST_LOG") != nullptr;
    if (pad_log && g_frames % 10 == 0) {
        const int x = static_cast<int>(pads[0].axes[2]) - 128, y = static_cast<int>(pads[0].axes[3]) - 128;
            const std::uint32_t v = ld32(0x48FC3Cu);
        const auto f = [](std::uint32_t a) { const std::uint32_t w = ld32(a); float q; std::memcpy(&q, &w, 4); return q; };
        if (v >= 0x100000u && v < 0x1FF0000u) std::fprintf(stderr, "[boat] f%llu stick %d,%d: at %.2f %.2f, heading %.1f, speed %.3f, turn %.4f, mode %u\n", static_cast<unsigned long long>(g_frames), x, y, f(v + 0xC0), f(v + 0xC8), f(v + 0x1D0C) * 57.29578f, f(v + 0x1D44), f(v + 0x1D1C), ld32(ld32(0x48F4E0u) + 0x3ECu));
    }
    // (tests: PS2_PAD_TEST="FRAME,X,Y;...": the left stick from that frame on, -127 ... 127, right and down positive)
    if (static const char *t = std::getenv("PS2_PAD_TEST"); t && *t) {
        int x = 0, y = 0;
        for (const char *p = t; p && *p; p = std::strchr(p, ';') ? std::strchr(p, ';') + 1 : nullptr) {
            unsigned long long at = 0;
            int px = 0, py = 0;
            if (std::sscanf(p, "%llu,%d,%d", &at, &px, &py) == 3 && g_frames >= at) x = px, y = py;
        }
        pads[0].axes[2] = static_cast<std::uint8_t>(128 + std::clamp(x, -128, 127)), pads[0].axes[3] = static_cast<std::uint8_t>(128 + std::clamp(y, -128, 127));
        apply |= 1u;
    }
    // rawdanger-recomp: the memory-card check at start answers itself. PS2_AUTO_CROSS="ADDRESS=VALUE" (Raw Danger: the scene word
    // 0x48F488 = 3, MCCHECK): while the game is there, Cross is down for 6 frames in every 12, counted in the game's own frames, so
    // the "Starting the game without using System data" notice of a card with no system data goes on by itself, however fast the
    // scene runs (PS2_SKIP_SCENE) and whether or not the window has the keyboard (v0.8.9: it was timed by the window's clock before,
    // and could miss)
    {
        static const auto spec = [] {
            std::pair<std::uint32_t, std::uint32_t> r{0, 0};
            if (const char *v = std::getenv("PS2_AUTO_CROSS"); v && *v) {
                unsigned long a = 0, w = 0;
                if (std::sscanf(v, "%lx=%lu", &a, &w) == 2) r = {static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(w)};
            }
            return r;
        }();
        static bool was_on = false;
        const bool here = spec.first && ps2::ld32(spec.first) == spec.second;
        if (here || was_on) {
            const bool down = here && (g_frames / 6) % 2 == 0;
            const std::uint16_t want = down ? static_cast<std::uint16_t>(pads[0].buttons | (1u << 14)) : pads[0].buttons;
            if (down != was_on) apply |= 1u;
            pads[0].buttons = want;
            was_on = down;
        }
    }
    {   // v0.10.42: the warp's Cross in the map select (warp::step above)
        const bool down = warp::step();
        if (down || warp::g_cross) {
            if (down != warp::g_cross) apply |= 1u;
            if (down) pads[0].buttons = static_cast<std::uint16_t>(pads[0].buttons | (1u << 14));
            warp::g_cross = down;
        }
    }
    // rawdanger-recomp v0.10.32: the stick pulled back reverses the car. The game steers its taxi the way the hero walks (the stick
    // gives the heading to go, from the camera), so pulling back turns the car round; its own brake and reverse is Square (held:
    // the car brakes, then backs up). PS2_DRIVE_BACK="POINTER,MODE,VALUE" (Raw Danger: the active camera block's pointer 0x48F4E0,
    // its mode word +0x3EC, 17 while driving): while driving and keys.ini drive_back is on, a stick pulled back (more back than
    // sideways) is Square with the stick's back-and-forth at rest, its sideways kept (steering while backing up).
    {
        static const auto spec = [] {
            std::array<std::uint32_t, 3> r{0, 0, 0};
            if (const char *v = std::getenv("PS2_DRIVE_BACK"); v && *v) {
                unsigned long a = 0, b = 0, c = 0;
                if (std::sscanf(v, "%lx,%lx,%lu", &a, &b, &c) == 3) r = {static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(b), static_cast<std::uint32_t>(c)};
            }
            return r;
        }();
        static bool was_back = false, was_steer = false;
        bool back = false, steer = false, driving = false;
        if (spec[0]) {
            const std::uint32_t cam = ld32(spec[0]);
            driving = cam >= 0x100000u && cam < 0x2000000u && ld32(cam + spec[1]) == spec[2];
        }
        // v0.10.74: from the driver's seat the right stick turns his head, not the camera behind the car
        static bool was_seat = false;
        const bool seat = driving && ps2::walk_view_now();
        if (seat) {
            g_seat_look[0] = static_cast<int>(pads[0].axes[0]) - 128, g_seat_look[1] = static_cast<int>(pads[0].axes[1]) - 128;
            pads[0].axes[0] = pads[0].axes[1] = 0x80;
        } else g_seat_look[0] = g_seat_look[1] = 0;
        if (seat || was_seat) apply |= 1u;
        was_seat = seat;
        const int sx = static_cast<int>(pads[0].axes[2]) - 128, sy = static_cast<int>(pads[0].axes[3]) - 128;
        if (driving && g_drive_back.load(std::memory_order_relaxed)) back = sy > 64 && std::abs(sx) <= sy + 1;   // (S with A or D too)
        if (back) {
            pads[0].buttons = static_cast<std::uint16_t>(pads[0].buttons | (1u << 15));
            pads[0].axes[3] = 0x80;
        }
        // v0.10.33: car steering (keys.ini drive_steer, on by default). PS2_DRIVE_CAR="VEHICLE,MATRIX" (Raw Danger: the word with the
        // car being driven 0x48FC3C, whose rows +0x30 (its side) and +0x50 (its front) and place +0x60 are its frame; the camera's
        // world-to-screen matrix 0x5FD690). The game's gas is Cross and its stick the heading to take, from the camera. Here forward
        // on the stick (W) is the gas, and sideways (A / D) turns from where the car points, up to 40 degrees: the stick the game
        // gets is that heading seen from the camera; neither: straight on.
        static const auto car = [] {
            std::array<std::uint32_t, 2> r{0, 0};
            if (const char *v = std::getenv("PS2_DRIVE_CAR"); v && *v) {
                unsigned long a = 0, b = 0;
                if (std::sscanf(v, "%lx,%lx", &a, &b) == 2) r = {static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(b)};
            }
            return r;
        }();
        if (driving && !back && car[0] && g_drive_steer.load(std::memory_order_relaxed)) {
            const std::uint32_t v = ld32(car[0]);
            const auto f = [](std::uint32_t a) { const std::uint32_t w = ld32(a); float x; std::memcpy(&x, &w, 4); return x; };
            if (v >= 0x100000u && v < 0x2000000u) {
                const float zx = f(v + 0x50), zz = f(v + 0x58);
                const float zl = std::sqrt(zx * zx + zz * zz);
                // v0.10.72 (a recording: "make car controls more fluid ... WASD wihtout delay"): W and D together are a stick at 45 degrees, which was
                // only seven tenths of a turn; the sideways part counts in full once the stick leans that far
                const float fwd = sy < -20 ? -sy / 127.0f : 0.0f;
                const float side = std::abs(sx) > 20 ? std::clamp(sx / 127.0f * (fwd > 0.2f ? 1.42f : 1.0f), -1.0f, 1.0f) : 0.0f;
                static const std::array<float, 3> tune = [] {   // PS2_DRIVE_TUNE="SLOW,FAST,LEAST" (tests)
                    std::array<float, 3> t{0.68f, 0.60f, 0.51f};
                    if (const char *e = std::getenv("PS2_DRIVE_TUNE")) std::sscanf(e, "%f,%f,%f", &t[0], &t[1], &t[2]);
                    return t;
                }();
                static float was[2] = {}, pace = 0.0f;
                {   // how fast it goes (metres a second, from its place)
                    const float px = f(v + 0x60), pz = f(v + 0x68), d = std::hypot(px - was[0], pz - was[1]) * 60.0f;
                    if (d < 60.0f) pace += (d - pace) * 0.1f;
                    was[0] = px, was[1] = pz;
                }
                if (static const bool log = std::getenv("PS2_DRIVE_LOG") != nullptr; log && g_frames % 6 == 0)
                    std::fprintf(stderr, "[drive] f%llu heading %.1f pace %.1f stick %d %d at %.2f %.2f\n", static_cast<unsigned long long>(g_frames), std::atan2(zx, zz) * 57.29578f, pace, sx, sy, f(v + 0x60), f(v + 0x68));
                if (zl > 0.5f && (fwd > 0.0f || side != 0.0f)) {
                    // the gas is Cross (the game drives while it is held; the stick only picks the heading): W holds it
                    if (fwd > 0.3f) pads[0].buttons = static_cast<std::uint16_t>(pads[0].buttons | (1u << 14));
                    if (side != 0.0f) {
                        // how far the stick leans, in radians (measured: up to 0.5 the car goes straight on, 0.55 turns it some 60 degrees a second, 0.6
                        // 110, 0.65 170, 0.72 230): more at a walking pace, less when it goes fast. A key leans it over a quarter of a second
                        static float lean = 0.0f;
                        static std::uint64_t leaned = 0;
                        if (g_frames > leaned + 2 || lean * side < 0.0f) lean = 0.0f;
                        leaned = g_frames;
                        lean += std::clamp(side - lean, -1.0f / 15.0f, 1.0f / 15.0f);
                        const float most = tune[0] + (tune[1] - tune[0]) * std::clamp((pace - 3.0f) / 15.0f, 0.0f, 1.0f);
                        const float angle = std::copysign(tune[2] + (most - tune[2]) * std::fabs(lean), side);
                        // v0.10.74: the stick the game gets is from where the CAR points, not the camera: up goes straight on, and how far it leans is how
                        // hard it turns. Until now it was worked out from the camera's view, which is the same only while the camera is right behind: with
                        // the camera still swinging round, or turned by the player, A did nothing at all or D turned far too hard.
                        const float across = std::sin(angle), ahead = std::cos(angle);
                        pads[0].axes[2] = static_cast<std::uint8_t>(std::clamp(128.0f + across * 127.0f, 0.0f, 255.0f));
                        pads[0].axes[3] = static_cast<std::uint8_t>(std::clamp(128.0f - ahead * 127.0f, 0.0f, 255.0f));
                    } else {
                        pads[0].axes[2] = pads[0].axes[3] = 0x80;   // straight on
                    }
                    steer = true;
                }
            }
        }
        // v0.10.68 (a recording: "it's possible to improve the boat controls?"). The rowing boat (t_boat.c; the same vehicle word; the camera's
        // mode 19, 20 while a scene moves it; its settings at +0xFC0): one tap of Cross is one stroke of the oars, about a second of push, a held Cross is only one, and
        // the stick does nothing but aim: the bow swings to the heading it gives from the camera. In the recording he taps Cross some fifteen
        // times and drifts between. Here forward on the stick rows on by itself, stroke after stroke, where the boat points; sideways turns
        // it; back rows it backwards. Cross still gives a stroke of its own.
        if (static const bool log = std::getenv("PS2_DRIVE_LOG") != nullptr; log && driving && g_frames % 6 == 0)
            std::fprintf(stderr, "[drive] the game gets stick %d %d buttons %04X; the view's way %.2f %.2f\n", pads[0].axes[2] - 128, pads[0].axes[3] - 128, pads[0].buttons, static_cast<double>(std::bit_cast<float>(ld32(car[1] + 12))), static_cast<double>(std::bit_cast<float>(ld32(car[1] + 44))));
        bool boat = false;
        {
            static bool was_boat = false;
            static float turned = 0.0f;
            static std::uint64_t since = 0;   // the frame the rowing began (the strokes are counted from it)
            const std::uint32_t cam = spec[0] ? ld32(spec[0]) : 0u, v = car[0] ? ld32(car[0]) : 0u;
            const std::uint32_t mode = cam >= 0x100000u && cam < 0x2000000u ? ld32(cam + spec[1]) : 0u;
            const auto f = [](std::uint32_t a) { const std::uint32_t w = ld32(a); float x; std::memcpy(&x, &w, 4); return x; };
            const std::uint32_t how = !driving && mode == 19u && v >= 0x100000u && v < 0x1FF0000u ? ld32(v + 0xFC0u) : 0u;
            const bool his = how >= 0x100000u && how < 0x2000000u && f(how + 0x74u) == 240.0f && f(how + 0x78u) == 120.0f;
            if (his && g_boat_steer.load(std::memory_order_relaxed)) {
                float zx = f(v + 0x50), zz = f(v + 0x58), fx = f(car[1] + 12), fz = f(car[1] + 44);
                const float zl = std::hypot(zx, zz), fl = std::hypot(fx, fz);
                const float side = std::abs(sx) > 24 ? sx / 127.0f : 0.0f, ahead_ = std::abs(sy) > 24 ? -sy / 127.0f : 0.0f;
                turned += ((side != 0.0f ? 1.0f : 0.0f) - turned) * 0.06f;   // (a turn begins softly: a quarter of a second)
                if (zl > 0.5f && fl > 1e-4f && (side != 0.0f || ahead_ != 0.0f)) {
                    zx /= zl, zz /= zl, fx /= fl, fz /= fl;
                    float rx = fz, rz = -fx;                                   // the camera's right on the ground
                    if (rx * f(car[1]) + rz * f(car[1] + 32) < 0.0f) rx = -rx, rz = -rz;
                    const bool astern = ahead_ < -0.3f && -ahead_ >= std::fabs(side) * 0.5f, rowing = astern || ahead_ > 0.3f;
                    // backwards: the stick straight behind the bow and Cross; else the stick at rest. The turn goes into the boat's heading itself
                    // (+0x1D0C, radians): the game drops small angles of the stick and swings at 115 degrees a second past them.
                    pads[0].axes[2] = static_cast<std::uint8_t>(astern ? std::clamp(128.0f - (zx * rx + zz * rz) * 127.0f, 0.0f, 255.0f) : 128.0f);
                    pads[0].axes[3] = static_cast<std::uint8_t>(astern ? std::clamp(128.0f + (zx * fx + zz * fz) * 127.0f, 0.0f, 255.0f) : 128.0f);
                    // (mostly back: straight back, or the game turns him against it)
                    if (astern && std::abs(static_cast<int>(pads[0].axes[2]) - 128) < 105 && pads[0].axes[3] > 128) pads[0].axes[2] = 128, pads[0].axes[3] = 255;
                    if (side != 0.0f && ld32(0x48F488u) == 21u) {
                        const float a = f(v + 0x1D0Cu) + side * turned * (rowing ? 0.80f : 0.95f) * (astern ? -0.7f : 1.0f) / 60.0f;   // (46 and 54 degrees a second)
                        std::uint32_t w;
                        std::memcpy(&w, &a, 4);
                        if (std::isfinite(a) && std::fabs(a) < 7.0f) st32(v + 0x1D0Cu, w);
                    }
                    if (!rowing) since = 0;
                    else {
                        if (!since) since = g_frames;
                        if ((g_frames - since) % 24 < 6) pads[0].buttons = static_cast<std::uint16_t>(pads[0].buttons | (1u << 14));
                    }
                    boat = true;
                } else since = 0;
            } else turned = 0.0f, since = 0;
            if (pad_log && boat && g_frames % 10 == 0) std::fprintf(stderr, "[boat] f%llu aim %d,%d, heading %.1f, bow %.2f %.2f, view %.2f %.2f\n", static_cast<unsigned long long>(g_frames), pads[0].axes[2] - 128, pads[0].axes[3] - 128, f(v + 0x1D0C) * 57.29578f, f(v + 0x50), f(v + 0x58), f(car[1] + 12), f(car[1] + 44));
            if (boat || boat != was_boat) apply |= 1u;
            was_boat = boat;
        }
        if (back || back != was_back || steer || steer != was_steer) apply |= 1u;
        was_back = back;
        was_steer = steer;
    }
    for (int p = 0; p < pad_count(); ++p) {
        if (!(apply & (1u << p))) continue;
        iop::sio2::set_buttons(p, pads[p].buttons);
        for (int a = 0; a < 4; ++a) iop::sio2::set_axis(p, a, pads[p].axes[a]);
        iop::sio2::set_pressure(p, 8, pads[p].l2);
        iop::sio2::set_pressure(p, 9, pads[p].r2);
        iop::sio2::set_connected(p, pads[p].connected);
    }
}

NetplayPad host_pad_sample() {
    std::lock_guard<std::mutex> hold(g_pad_lock);
    pad_init();
    const PadSample &source = g_pad_in[0];
    NetplayPad result;
    result.buttons = source.buttons;
    std::memcpy(result.axes, source.axes, sizeof result.axes);
    result.l2 = source.l2;
    result.r2 = source.r2;
    result.connected = source.connected;
    return result;
}

void apply_netplay_pads(const NetplayPad &local, const NetplayPad &remote) {
    const int local_slot = g_options.netplay_player == 2 ? 1 : 0;
    const int remote_slot = 1 - local_slot;
    const auto apply = [](int slot, const NetplayPad &pad) {
        iop::sio2::set_buttons(slot, pad.buttons);
        for (int axis = 0; axis < 4; ++axis) iop::sio2::set_axis(slot, axis, pad.axes[axis]);
        iop::sio2::set_pressure(slot, 8, pad.l2);
        iop::sio2::set_pressure(slot, 9, pad.r2);
        iop::sio2::set_connected(slot, pad.connected);
    };
    apply(local_slot, local);
    apply(remote_slot, remote);
}

// PS2_TIME=<from>[,<count>] (count 500 if not given): the wall time per frame of frames <from> to <from>+<count>, as one [time] line.
// The frame numbers are those of --press and PS2_TRACE_DRAWS, which go on after --load-state; a <from> below the run's first frame
// counts from that frame instead, so PS2_TIME=1 means "from the start of this run" with a state as without (issue #122).
void time_frames() {
    static const char *spec = std::getenv("PS2_TIME");  // read on the first frame, after switches.txt is applied
    if (!spec) return;
    static const std::uint64_t asked = std::strtoull(spec, nullptr, 10);
    static const std::uint64_t first = g_frames;  // the frame of the first call: 1 on a run from the start, the state's frame + 1 after --load-state
    static const std::uint64_t from = asked < first ? first + (asked ? asked - 1 : 0) : asked;  // 0 and 1 both: the first frame
    static const std::uint64_t count = std::strchr(spec, ',') ? std::strtoull(std::strchr(spec, ',') + 1, nullptr, 10) : 500;
    static const bool said = [] {
        std::fprintf(stderr, "[time] window frames %llu-%llu (PS2_TIME=%s, this run's first frame %llu)\n", static_cast<unsigned long long>(from),
                     static_cast<unsigned long long>(from + count), spec, static_cast<unsigned long long>(first));
        return true;
    }();
    (void)said;
    static std::chrono::steady_clock::time_point start;
    if (g_frames == from) {
        gs::flush_and_wait();
        start = std::chrono::steady_clock::now();
    } else if (g_frames == from + count) {
        gs::flush_and_wait();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::fprintf(stderr, "[time] frames %llu-%llu: %.2f ms per frame\n", static_cast<unsigned long long>(from), static_cast<unsigned long long>(from + count), ms / static_cast<double>(count));
    }
}

// A program the boot program started (LoadExecPS2, ExecPS2) runs: the boot program's translation is off.
bool g_other_program = false;
void program_after_load();

void write_patch_word(std::uint32_t address, std::uint8_t bytes, std::uint64_t value) {
    switch (bytes) {
    case 1: st8(address, static_cast<std::uint8_t>(value)); break;
    case 2: st16(address, static_cast<std::uint16_t>(value)); break;
    case 4: st32(address, static_cast<std::uint32_t>(value)); break;
    default: st64(address, value); break;
    }
}

std::uint64_t read_patch_word(std::uint32_t address, std::uint8_t bytes) {
    switch (bytes) {
    case 1: return ld8(address);
    case 2: return ld16(address);
    case 4: return ld32(address);
    default: return ld64(address);
    }
}

// The widescreen switch (Options::wide_patches). The window thread only sets the request; the emulation thread takes it in
// apply_patches, so the picture's stretch and the game's words change between the same two frames.
std::atomic<int> g_wide_request{-1};             // -1 nothing asked, 0 off, 1 on
std::vector<std::uint64_t> g_wide_original;      // per line of wide_patches: the word at boot, before any patch

// rawdanger-recomp: a patch line that changes the boot program's code (a word the build translated otherwise, e.g. a line added to
// patches.txt since) parks the unit that holds it, so the change is seen without translating the program again (engine pipeline 1,
// docs/ROADMAP.md). PS2_PATCH_PARK_MAX (default 24) caps how many units (16 KB each) go this way: past it the rest are left as built
// and the log says the program wants translating again; PS2_PATCH_PARK=0 turns it off.
std::vector<std::uint32_t> g_code_patches;   // the addresses of this pass's changed words (apply_patches), looked at after it

void park_code_patches() {
    if (g_code_patches.empty()) return;
    static const int cap = [] {
        if (const char *v = std::getenv("PS2_PATCH_PARK"); v && std::strcmp(v, "0") == 0) return 0;
        const char *m = std::getenv("PS2_PATCH_PARK_MAX");
        return m && *m ? std::max(0, std::atoi(m)) : 24;
    }();
    static int parked = 0, refused = 0;
    for (const std::uint32_t address : g_code_patches) {
        if (g_other_program || address < 0x100000u || address >= 0x2000000u) continue;
        if (parked >= cap) {
            if (cap && refused++ == 0)
                std::fprintf(stderr, "[patch] patch lines change the program's code in more than %d units: the rest wait for the program to be translated again\n", cap);
            continue;
        }
        if (!park_program_unit(address)) continue;
        ++parked;
        std::fprintf(stderr, "[patch] 0x%08X: a patch line changed code the build translated otherwise; its unit (16 KB) runs as memory holds it now\n", address);
    }
    g_code_patches.clear();
}
void note_code_patch(std::uint32_t address) {
    if (g_code_patches.size() < 4096) g_code_patches.push_back(address);
}

void apply_patches(bool boot) {
    const int wide = snapshot::speculating() ? -1 : g_wide_request.exchange(-1);
    if (wide >= 0 && (wide != 0) != g_options.widescreen) {
        g_options.widescreen = wide != 0;
        std::fprintf(stderr, "[wide] frame %llu: widescreen %s\n", static_cast<unsigned long long>(g_frames), wide ? "on" : "off");
    }
    if (g_other_program) return;   // the patches are for the boot program's memory
    if (!boot) note_crowd_camera();   // v0.10.62: the camera's rotation for the crowd's cards (vif.cpp crowdcards)
    // rawdanger-recomp v0.10.29: PS2_POKE_AT="FRAME:ADDRESS=VALUE[;FRAME:ADDRESS=VALUE...]" (decimal frame, hex address and word): one
    // write of a word at that frame (tests: a scene asked for once, e.g. 0x48F48C=9 the opening film; a patch of place 1 would ask for
    // it every frame)
    if (static const char *pokes = std::getenv("PS2_POKE_AT"); pokes && *pokes && !boot) [[unlikely]] {
        const std::uint64_t now = frame_count();
        for (const char *at = pokes; at && *at;) {
            unsigned long long frame = 0;
            unsigned long address = 0, value = 0;
            if (std::sscanf(at, "%llu:%lx=%lx", &frame, &address, &value) == 3 && frame == now) st32(static_cast<std::uint32_t>(address), static_cast<std::uint32_t>(value));
            at = std::strchr(at, ';');
            if (at) ++at;
        }
    }
    // rawdanger-recomp v0.10.30: the menus' 3D views in 16:9 (the US program's overlays; the launcher gives the Japanese program its
    // own list). The widescreen patch narrows the game camera through the aspect the camera keeps (0x48BFA8, 0.75), but two menus give the projection (0x2D7D20) an aspect of 1.0 as an immediate in their own code:
    // the character select (TITLE overlay: four views, lui v0,0x3F80 then mtc1 v0,f13) and the compass menu (CMPSMENU: lui v1,0x3F80),
    // so their models were drawn 4:3 and stretched by the 16:9 picture. These words become 0x3F40 (0.75) while the picture is 16:9 and
    // go back in 4:3; each is written only while it holds the other value, so another overlay loaded in that place is never touched (a
    // changed code word is translated again: ee_live's check words). The 1.0 also reaches the near distance (mov.s f17/f18,f13): 0.75 there
    // changes only the depth scale of that view. PS2_WIDE_WORDS="ADDR:FOUR_THREE:WIDE,..." (hex) replaces the list; "none" turns it off.
    if (!boot) {
        static const std::vector<std::array<std::uint32_t, 3>> words = [] {
            std::vector<std::array<std::uint32_t, 3>> list = {
                {0x74E27Cu, 0x3C023F80u, 0x3C023F40u}, {0x74E2E8u, 0x3C023F80u, 0x3C023F40u}, {0x74E34Cu, 0x3C023F80u, 0x3C023F40u},
                {0x74E3B0u, 0x3C023F80u, 0x3C023F40u},   // TITLE.BIN at 0x745D00: the character select
                {0x739DB0u, 0x3C033F80u, 0x3C033F40u},   // CMPSMENU.BIN at 0x738600: the compass menu
                // v0.10.33: its three other views (the equip page's model, from a recording: still 4:3 and stretched)
                {0x739E74u, 0x3C023F80u, 0x3C023F40u}, {0x739ED8u, 0x3C023F80u, 0x3C023F40u}, {0x739F3Cu, 0x3C023F80u, 0x3C023F40u},
            };
            if (const char *v = std::getenv("PS2_WIDE_WORDS"); v && *v) {
                list.clear();
                for (const char *at = v; at && *at;) {
                    unsigned long a = 0, narrow = 0, wide = 0;
                    if (std::sscanf(at, "%lx:%lx:%lx", &a, &narrow, &wide) == 3 && a >= 0x100000u && a < 0x2000000u)
                        list.push_back({static_cast<std::uint32_t>(a) & ~3u, static_cast<std::uint32_t>(narrow), static_cast<std::uint32_t>(wide)});
                    at = std::strchr(at, ',');
                    if (at) ++at;
                }   // "none" (or anything without a word) leaves the list empty
            }
            return list;
        }();
        const bool wide = g_options.widescreen;
        bool changed = false;
        for (const auto &w : words)
            if (ld32(w[0]) == (wide ? w[1] : w[2])) st32(w[0], wide ? w[2] : w[1]), changed = true;
        // (v0.10.31: upstream's translated code proves its words one per call, in turn: a word changed here was seen minutes late;
        // the code windows are looked at again, as after the game's own FlushCache)
        if (changed) invalidate_window_instances();
    }
    if (boot && g_wide_original.size() != g_options.wide_patches.size()) {
        g_wide_original.clear();
        for (const Patch &p : g_options.wide_patches) g_wide_original.push_back(read_patch_word(p.address, p.bytes));
    }
    for (const Patch &p : g_options.patches) {
        if (boot ? p.place == 1 : p.place == 0) continue;
        if (read_patch_word(p.address, p.bytes) != p.value) [[unlikely]] note_code_patch(p.address);
        write_patch_word(p.address, p.bytes, p.value);
    }
    if (!g_code_patches.empty()) [[unlikely]] park_code_patches();
    // after the plain patches, so a widescreen word wins over a plain patch of the same word (an old patches.txt with the 16:9 line)
    if (g_wide_original.size() == g_options.wide_patches.size())
        for (std::size_t i = 0; i < g_options.wide_patches.size(); ++i) {
            const Patch &p = g_options.wide_patches[i];
            write_patch_word(p.address, p.bytes, g_options.widescreen ? p.value : g_wide_original[i]);
        }
    // v0.10.36: the pause box's words (pnach [Pause menu: PC rows], its pages): the game's own sizes until a page writes others, so
    // the box is right even before the engine's frame step first runs
    if (ld32(0x182974u) == 0x8C047E40u && ld32(0x7E40u) == 0) {
        constexpr std::uint32_t kGameWords[] = {0x100, 0xC6, 0x82, 0x74, 0x11, 0xD, 0xE, 0x12, 0x10, 0x12, 0x14, 0x14, 0x16, 0xC6, 0x100};
        for (std::size_t i = 0; i < std::size(kGameWords); ++i) st32(0x7E40u + 4u * i, kGameWords[i]);
    }
}

// PS2_TRACK=address,length (hex, bytes of main memory): at every frame print the words of that range that changed since the
// last frame ("[track] frame N addr value"), the first frame prints them all. For finding what a game keeps in a state variable.
void track_words() {
    static const char *spec = std::getenv("PS2_TRACK");
    static const bool small_only = std::getenv("PS2_TRACK_SMALL") != nullptr;  // only changes between two values below 256 (state numbers, flags)
    static std::uint32_t base = 0, len = 0;
    static std::vector<std::uint32_t> last;
    static bool first = true;
    if (!spec) return;
    if (first) {
        first = false;
        if (std::sscanf(spec, "%x,%x", &base, &len) != 2) len = 0;
        len &= ~3u;
        last.assign(len / 4, 0);
    }
    for (std::uint32_t i = 0; i < len / 4; ++i) {
        const std::uint32_t v = ld32(base + i * 4);
        if (v != last[i] || g_frames == 0) {
            if (small_only && (v >= 256 || last[i] >= 256)) { last[i] = v; continue; }
            std::fprintf(stderr, "[track] frame %llu %08X %08X\n", static_cast<unsigned long long>(g_frames), base + i * 4, v);
            last[i] = v;
        }
    }
}

// PS2_IOP_LOAD=1: every 100 frames, the real time per frame the emulation thread spent on the IOP side (see load_stats.hpp)
void report_load() {
    if (!cost::on() || g_frames % 100 != 0) return;
    static std::uint64_t last_ns[cost::kParts] = {}, last_count[cost::kParts] = {}, last_cycles = 0, last_bytes = 0, last_frame = 0;
    const double frames = static_cast<double>(g_frames - last_frame);
    if (frames <= 0) return;
    auto ms = [&](int p) { return static_cast<double>(cost::g_ns[p] - last_ns[p]) / 1e6 / frames; };
    auto calls = [&](int p) { return static_cast<double>(cost::g_count[p] - last_count[p]) / frames; };
    std::fprintf(stderr,
                 "[load] frames %llu-%llu, ms per frame: sync_iop %.2f (%.0f calls) = iop run %.2f [interpreter %.2f for %.0f k cycles, jobs %.2f of which sound chip %.2f (%.0f ticks)] + sif pump %.2f; disc %.3f (%.2f reads, %.1f KB)\n",
                 static_cast<unsigned long long>(last_frame), static_cast<unsigned long long>(g_frames), ms(cost::kSync), calls(cost::kSync), ms(cost::kIopRun), ms(cost::kIopExec),
                 static_cast<double>(cost::g_exec_cycles - last_cycles) / 1000.0 / frames, ms(cost::kIopJobs), ms(cost::kSpuTick), calls(cost::kSpuTick), ms(cost::kSifPump), ms(cost::kDisc),
                 calls(cost::kDisc), static_cast<double>(cost::g_disc_bytes - last_bytes) / 1024.0 / frames);
    for (int p = 0; p < cost::kParts; ++p) {
        last_ns[p] = cost::g_ns[p];
        last_count[p] = cost::g_count[p];
    }
    last_cycles = cost::g_exec_cycles;
    last_bytes = cost::g_disc_bytes;
    last_frame = g_frames;
}

void path1_vblank_fence();
void path1_vblank_hand_on();
void vblank();
void predict();

void start_vblank_interrupts() {
    hw::vblank_start();
    iop::vblank(true);
    schedule(hw::kEventVblankEnd + 100, now() + hblank_cycles() * 22u, [] { iop::vblank(false); });
    kernel::on_vblank_start();
}

void vblank() {
    ++g_frames;
    if (g_options.netplay_frame) g_rollback_yield = true;
    if (snapshot::speculating()) {
        // Continue with the pads latched on the real frame. Never consume a
        // future replay input, poll the window, flush a card or tick a recorder.
        apply_patches(false);
        path1_vblank_fence();
        if (g_frames == g_prediction_target) {
            g_preview.ready = gs::display(g_preview.pixels, g_preview.width, g_preview.height);
            g_prediction_done = true;
            return;
        }
        path1_vblank_hand_on();
        start_vblank_interrupts();
        schedule(hw::kEventVblank, now() + frame_cycles(g_frames), vblank);
        return;
    }
    crash::test_poll(crash::Thread::Game);
    if (g_options.netplay_frame) {
        NetplayPad local = g_rollback_replay ? NetplayPad{} : host_pad_sample(), remote;
        std::uint64_t rollback_from = UINT64_MAX;
        if (!g_options.netplay_frame(g_frames, g_rollback_replay, local, remote, rollback_from)) {
            halt("Netplay disconnected or its input history was exhausted.");
            return;
        }
        if (!g_rollback_replay) {
            g_rollback_changed |= rollback_from < g_frames;
            if (g_rollback_lockstep) {
                // We cannot undo this turn. Wait here, then latch the actual
                // sample without polling the local controller a second time.
                bool changed = false;
                if (!g_options.netplay_confirm(g_frames, g_frames, changed) ||
                    !g_options.netplay_frame(g_frames, true, local, remote, rollback_from)) {
                    halt("Netplay input confirmation failed.");
                    return;
                }
            }
        }
        apply_netplay_pads(local, remote);
    }
    // Offline EE cache preparation: capture only explicitly requested frames.
    // Disabled for normal runs; the filenames retain the frame and address so
    // a headless preparer can associate each image with the scripted input.
    static const auto aot_capture = [] {
        struct Config {
            std::string dir;
            std::vector<std::uint64_t> frames;
            std::vector<std::uint32_t> bases;
        } config;
        config.dir = os::env("PS2_CAPTURE_AOT_DIR");
        const std::string list = os::env("PS2_CAPTURE_AOT_FRAMES");
        const std::string base_list = os::env("PS2_CAPTURE_AOT_BASES");
        if (config.dir.empty() || list.empty() || base_list.empty()) return config;
        const auto parse_list = [](const std::string &text, bool addresses, auto &output) {
            std::size_t at = 0;
            while (at < text.size()) {
                const std::size_t next = text.find(',', at);
                const std::string token = text.substr(at, next == std::string::npos ? next : next - at);
                const char *digits = token.c_str();
                int radix = 10;
                if (addresses && token.size() > 2 && token[0] == '0' &&
                    (token[1] == 'x' || token[1] == 'X')) {
                    digits += 2;
                    radix = 16;
                }
                char *end = nullptr;
                const auto value = std::strtoull(digits, &end, radix);
                if (end == digits || *end) { output.clear(); return false; }
                output.push_back(value);
                if (next == std::string::npos) break;
                at = next + 1;
            }
            return !output.empty();
        };
        if (!parse_list(list, false, config.frames)) {
            std::fprintf(stderr, "[aot-capture] invalid PS2_CAPTURE_AOT_FRAMES list\n");
            return config;
        }
        std::vector<std::uint64_t> parsed_bases;
        if (!parse_list(base_list, true, parsed_bases)) {
            std::fprintf(stderr, "[aot-capture] invalid PS2_CAPTURE_AOT_BASES list\n");
            config.frames.clear();
            return config;
        }
        for (const auto base : parsed_bases) {
            constexpr std::uint32_t unit = 0x4000u;
            if (base == 0 || base > kRamSize - unit || base % unit != 0) {
                std::fprintf(stderr, "[aot-capture] invalid EE RAM base: %llX\n",
                             static_cast<unsigned long long>(base));
                config.frames.clear();
                config.bases.clear();
                return config;
            }
            config.bases.push_back(static_cast<std::uint32_t>(base));
        }
        std::sort(config.frames.begin(), config.frames.end());
        config.frames.erase(std::unique(config.frames.begin(), config.frames.end()), config.frames.end());
        std::sort(config.bases.begin(), config.bases.end());
        config.bases.erase(std::unique(config.bases.begin(), config.bases.end()), config.bases.end());
        return config;
    }();
    if (!aot_capture.frames.empty() &&
        std::binary_search(aot_capture.frames.begin(), aot_capture.frames.end(), g_frames)) {
        std::error_code error;
        std::filesystem::create_directories(aot_capture.dir, error);
        if (error) std::fprintf(stderr, "[aot-capture] cannot create directory: %s\n", error.message().c_str());
        else for (const std::uint32_t base : aot_capture.bases) {
            constexpr std::uint32_t unit = 0x4000u, cap = 0x400000u;
            std::uint32_t size = 0;
            while (size < cap && base + size + unit <= kRamSize &&
                   std::any_of(g_ram + base + size, g_ram + base + size + unit,
                               [](std::uint8_t byte) { return byte != 0; })) size += unit;
            if (!size) continue;
            char filename[80];
            std::snprintf(filename, sizeof filename, "frame_%010llu_%08X.bin",
                          static_cast<unsigned long long>(g_frames), base);
            const auto path = (std::filesystem::path(aot_capture.dir) / filename).string();
            if (std::FILE *file = os::open(path, "wb")) {
                const auto written = std::fwrite(g_ram + base, 1, size, file);
                std::fclose(file);
                std::fprintf(stderr, "[aot-capture] frame %llu base %08X bytes %u written %zu\n",
                             static_cast<unsigned long long>(g_frames), base, size, written);
            } else std::fprintf(stderr, "[aot-capture] cannot write %s\n", path.c_str());
        }
    }
    report_load();
    time_frames();
    if (!g_options.netplay_frame) {
        if (g_options.before_latch) g_options.before_latch();
        apply_presses();
        latch_pads();
        quick::frame_check();
    }
    apply_patches(false);
    track_words();
    ee::live::frame_tick();   // code windows that settled are translated in the background, finished libraries come in here (docs/gvz.md)
    path1_vblank_fence();
    if (g_options.run_ahead && !g_halted && !g_options.netplay_frame) predict();
    if (g_options.on_vblank && !g_rollback_replay) g_options.on_vblank();
    path1_vblank_hand_on();
    if (!g_options.netplay_frame) iop::sio2::flush_cards();
    // rawdanger-recomp (v0.10.29, docs/DEBUG.md): PS2_SCALE_AT="FRAME:SCALE,FRAME:SCALE" changes the inner resolution at those
    // frames, as the menu does, so a live switch can be tested without a window
    {
        static std::vector<std::pair<std::uint64_t, unsigned>> at = [] {
            std::vector<std::pair<std::uint64_t, unsigned>> v;
            if (const char *e = std::getenv("PS2_SCALE_AT"))
                for (const char *p = e; *p;) {
                    char *end = nullptr;
                    const unsigned long long f = std::strtoull(p, &end, 10);
                    if (!end || *end != ':') break;
                    const unsigned long sc = std::strtoul(end + 1, &end, 10);
                    v.emplace_back(f, static_cast<unsigned>(sc));
                    p = *end == ',' ? end + 1 : end;
                }
            return v;
        }();
        for (const auto &x : at)
            if (x.first == g_frames) {
                std::fprintf(stderr, "[test] PS2_SCALE_AT: resolution %ux at frame %llu\n", x.second, static_cast<unsigned long long>(g_frames));
#ifdef PS2_GPU
                set_internal_scale(x.second);
#endif
            }
    }
    // (v0.10.29) PS2_GPU_SWITCH_AT="FRAME:N:0|1,..." sets the Debug tab's merge switch N (0 squares, 1 snapshot cut, 2 fma, 3 edge clamp)
#ifdef PS2_GPU
    {
        struct At { std::uint64_t frame; int n; bool on; };
        static std::vector<At> at = [] {
            std::vector<At> v;
            if (const char *e = std::getenv("PS2_GPU_SWITCH_AT"))
                for (const char *p = e; *p;) {
                    char *end = nullptr;
                    const unsigned long long f = std::strtoull(p, &end, 10);
                    if (!end || *end != ':') break;
                    const long n = std::strtol(end + 1, &end, 10);
                    if (!end || *end != ':') break;
                    const long on = std::strtol(end + 1, &end, 10);
                    v.push_back({f, static_cast<int>(n), on != 0});
                    p = *end == ',' ? end + 1 : end;
                }
            return v;
        }();
        for (const At &x : at)
            if (x.frame == g_frames) {
                std::fprintf(stderr, "[test] PS2_GPU_SWITCH_AT: switch %d %s at frame %llu\n", x.n, x.on ? "on" : "off", static_cast<unsigned long long>(g_frames));
                set_gpu_switch(x.n, x.on);
            }
    }
#endif
    if (g_options.trace_iop_modules && g_frames % 25 == 0) std::fprintf(stderr, "[frame] %llu prims %llu\n", static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(gs::primitives_drawn()));
    if (!g_rollback_replay && !g_options.frames_dir.empty() && frame_capture_requested(g_frames)) dump_frame();
    g_preview.ready = false;
    start_vblank_interrupts();
    if (!g_options.netplay_frame && g_options.max_frames && g_frames >= g_options.max_frames) halt("frame limit reached");
    if (!g_options.netplay_frame) {
        if (g_options.save_state_frame && g_frames == g_options.save_state_frame) g_state_request = g_file_state_request = true;
        if (quick::vblank_tick()) g_state_request = true;  // F5, F8 or F9 was pressed: served at the same safe point
    }
    schedule(hw::kEventVblank, now() + frame_cycles(g_frames), vblank);
}

void idle(Cpu &c) {
    // A game that waits for a SIGNAL or FINISH interrupt from PATH1 gets it here (gif.hpp): then its handler runs before the clock moves on
    if (gif::path1_live() && gs::path1_may_interrupt() && gif::deliver_path1_live()) return;
    std::uint64_t next = next_event_time();
    if (next == UINT64_MAX && iop::idle()) {
        halt("deadlock: every thread waits and no event is pending");
        return;
    }
    const std::uint64_t start = now();
    next = std::min(next, start + kEeClock / 2000);
    std::uint64_t target = std::max(start, next);
    // Stop advancing the IOP as soon as it raises a new EE interrupt (e.g. SIF0 RPC_END)
    // so an idle EE wakes immediately instead of letting the IOP run for the rest of the
    // 500 us idle quantum and queue follow-up commands behind RPC_END (issue #332).
    if (target > g_iop_synced) {
        const fp::HostFloats host;
        const cost::Timer whole(cost::kSync);
        const std::uint64_t ran = iop::run_until_ee_interrupt(target - g_iop_synced);
        g_iop_synced += ran;
        target = std::max(start, g_iop_synced);
    }
    g_base = target;
    g_given = 0;
    c.budget = 0;
    run_due_events();
}

}

void save_context(const Cpu &c, ThreadContext &t) {
    std::memcpy(t.r, c.r, sizeof t.r);
    t.hi = c.hi;
    t.lo = c.lo;
    t.sa = c.sa;
    t.pc = c.pc & ~kUnwind;
    std::memcpy(t.f, c.f, sizeof t.f);
    t.facc = c.facc;
    t.fcr31 = c.fcr31;
}

void load_context(Cpu &c, const ThreadContext &t) {
    std::memcpy(c.r, t.r, sizeof t.r);
    c.hi = t.hi;
    c.lo = t.lo;
    c.sa = t.sa;
    c.pc = t.pc;
    std::memcpy(c.f, t.f, sizeof t.f);
    c.facc = t.facc;
    c.fcr31 = t.fcr31;
}

std::uint64_t now() { return g_base + static_cast<std::uint64_t>((g_given - g_cpu.budget) * 100 / g_ee_speed); }
std::int64_t slice_used() { return g_given - g_cpu.budget; }
std::uint64_t slice_number() { return g_slices; }
std::uint64_t now_at(std::int64_t used) { return g_base + static_cast<std::uint64_t>(used * 100 / g_ee_speed); }

std::uint64_t rtc_seconds() {
    if (g_options.rtc_epoch) return g_options.rtc_epoch + now() / kEeClock;
    return static_cast<std::uint64_t>(std::time(nullptr));
}

// A line: 625 lines in two PAL fields, 525 in two NTSC ones (15,734 lines a second, the field rate above times 262.5)
std::uint64_t hblank_cycles() { return g_options.pal ? kEeClock * 2u / (50u * 625u) : kEeClock * 1001u * 2u / (60000u * 525u); }

void set_budget(Cpu &c, std::int64_t cycles) {
    ++g_slices;
    g_base = now();
    g_given = std::min<std::int64_t>(cycles * g_ee_speed / 100, 0x7FFFFFFF);   // (rawdanger-recomp v0.10.29: the cap our overclock had; the merge dropped it)
    if (cycles > 0 && g_given < 1) g_given = 1;  // below 100 % a slice of one cycle must still run something
    c.budget = static_cast<std::int32_t>(g_given);
}

void schedule(int event, std::uint64_t at, std::function<void()> action) {
    g_events.erase(std::remove_if(g_events.begin(), g_events.end(), [&](const Event &e) { return e.id == event; }), g_events.end());
    g_events.push_back({event, at, std::move(action)});
}

bool event_due() { return next_event_time() <= now(); }

std::uint64_t scheduled_at(int event) {
    for (const Event &e : g_events)
        if (e.id == event) return e.at;
    return UINT64_MAX;
}

bool preempt(Cpu &c) {
    const fp::HostFloats host;  // (ps2/fpu.hpp)
    const bool outer = g_preempting;
    g_preempting = true;
    run_due_events();
    g_preempting = outer;
    refill(c);
    return halted() || g_rollback_yield || g_state_request ||
           g_state_operation.load(std::memory_order_relaxed) || kernel::must_unwind();
}

void halt(const std::string &reason) {
    if (snapshot::speculating()) {
        g_prediction_done = true;
        return;
    }
    if (!g_halted) std::fprintf(stderr, "[ee] halted: %s\n", reason.c_str());
    g_halted = true;
    g_halt_reason = reason;
}

bool halted() { return g_halted || (snapshot::speculating() && g_prediction_done); }
namespace vu {
const std::atomic<bool> *g_stop = &g_halted;  // compiled VU1 loops read the flag itself (vu_ops.hpp)
}
const std::string &halt_reason() { return g_halt_reason; }

bool request_state_operation(bool loading, const char *path, void (*complete)(bool, bool)) {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    if (g_state_operation.load(std::memory_order_acquire)) return false;
    g_state_path = path;
    g_state_complete = complete;
    g_state_operation.store(loading ? 2 : 1, std::memory_order_release);
    return true;
}

void set_video_options(std::uint32_t options) { g_video_options.store(options, std::memory_order_relaxed); }
std::uint32_t video_options() { return g_video_options.load(std::memory_order_relaxed); }
void set_video_scale(std::uint32_t scale) { g_video_scale.store(scale, std::memory_order_relaxed); }
std::uint32_t video_scale() { return g_video_scale.load(std::memory_order_relaxed); }
static std::atomic<int> g_deinterlace_mode{std::getenv("PS2_NO_DEINTERLACE") != nullptr ? 1 : 0};
void set_deinterlace_mode(int mode) { g_deinterlace_mode.store(mode < 0 ? 0 : (mode > 2 ? 2 : mode), std::memory_order_relaxed); }
int deinterlace_mode() { return g_deinterlace_mode.load(std::memory_order_relaxed); }
void set_tex_pack_loaded(bool loaded) { g_tex_pack_loaded.store(loaded, std::memory_order_relaxed); }
bool tex_pack_loaded() { return g_tex_pack_loaded.load(std::memory_order_relaxed); }
void set_tex_pack_on(bool on) { g_tex_pack_on.store(on, std::memory_order_relaxed); }
bool tex_pack_on() { return g_tex_pack_on.load(std::memory_order_relaxed); }

namespace {

constexpr char kStateMagic[8] = {'P', 'S', '2', 'S', 'T', 'A', 'T', 'E'};
constexpr std::uint32_t kStateVersion = 14;

std::function<void()> event_action(int id, std::uint64_t at) {
    if (id == hw::kEventVblank) return vblank;
    if (id == hw::kEventVblankEnd + 100) return [] { iop::vblank(false); };
    if (id >= hw::kEventCount) return kernel::alarm_action(id - hw::kEventCount);
    return hw::event_action(id, at);
}

std::atomic<std::uint32_t> g_vu_fence{0};  // fences the vector thread has passed (counted here in its place without it)
std::uint32_t g_fences_posted = 0;         // the emulation thread's: fences it has posted (or counted)

void wait_vu_fence(std::uint32_t fence) {
    for (std::uint32_t passed = g_vu_fence.load(); static_cast<std::int32_t>(passed - fence) < 0; passed = g_vu_fence.load())
        gs::queue::wait(g_vu_fence, passed);
}

// A fence behind everything sent to the vector thread so far; returns its number. Without the thread VU1 runs here and has passed it
// at once. The thread that runs VU1 counts it for PATH1 too (gif::path1_fence).
std::uint32_t post_fence() {
    const std::uint32_t fence = ++g_fences_posted;
    if (gs::queue::vu_active()) {
        gs::queue::vu().post(gs::queue::kVuFence, 0, 0, nullptr, 0);
    } else {
        gif::path1_fence();
        g_vu_fence.store(fence);
    }
    return fence;
}

void sync_vu_thread() {
    if (!gs::queue::vu_active()) return;
    const std::uint32_t fence = post_fence();  // its own fence: the vblank's (below) may still be on the way
    gs::queue::vu().show();                    // in the middle of a DMA chain the fence and what is before it are in a held batch (vif::Batch)
    wait_vu_fence(fence);
}

// PATH1's SIGNAL, FINISH and LABEL at a vblank (gif.hpp): a fence closes what was sent before it, and what the fence of two vblanks ago
// closed is handed on. post_present (on_vblank) returns only once the drawing thread has shown all but the last two pictures, so the
// vector thread, which hands the drawing thread its pictures, has passed the fence posted just before the picture of two vblanks ago: the
// wait below only matters without a drawing thread to pace it (tests), where it costs nothing to speak of. The fence of the vblank before
// is not that far yet: handing on what it closed waited for the vector thread at one vblank in six in Silent Hill 2.
// [0] two vblanks ago, [1] the last vblank, [2] this one.
std::uint32_t g_path1_fences[3] = {0, 0, 0};

void path1_vblank_fence() {
    g_path1_fences[0] = g_path1_fences[1];
    g_path1_fences[1] = g_path1_fences[2];
    g_path1_fences[2] = post_fence();
}

void path1_vblank_hand_on() {
    if (!g_path1_fences[0]) return;
    wait_vu_fence(g_path1_fences[0]);
    gif::deliver_path1_before(g_path1_fences[0]);
}

} // namespace

void machine_state(state::Stream &s) {
    if (s.loading() && !s.transient()) snapshot::discard();
    char magic[8];
    std::memcpy(magic, kStateMagic, sizeof magic);
    s.bytes(magic, sizeof magic);
    std::uint32_t version = kStateVersion;
    s.pod(version);
    if (std::memcmp(magic, kStateMagic, sizeof magic) != 0) throw std::runtime_error("not a state file");
    // A state has no room for PATH1 SIGNAL, FINISH and LABEL writes not yet handed on (gif.hpp): a save hands them on first, before anything
    // is written, and a load forgets those of the run it leaves (after the vector thread below has finished its old work).
    if (s.saving() && !s.transient()) gif::save_path1();
    // Our version 4 differs from upstream's 4 (Cpu and thread layouts); 5 adds upstream's waiting HLE RPC replies; 6 adds the disc stream
    // of the IOP (sceCdSt*, where it is and whether it runs), so a state saved while a film or a music stream plays goes on streaming;
    // 7 adds the SIF RPC endpoints kept per server (guest servers, their order) and the IOP-to-EE request packet ring (SIF RPC rework, PR #27);
    // 8 adds the IOP's low-level hardware timers (AllocHardTimer, SetTimerCompare, SetTimerMode) that raise an interrupt;
    // 9 adds the count of GS FINISH events that wait until the game has cleared CSR.FINISH;
    // 10 adds the picture pace's last picture and a hold that is due (kernel.cpp, ps2/pace.hpp).
    // 11 preserves a VU0 program waiting for a VI write from the EE.
    // 12 adds the four host pads and the selected slot of the multitap (sio2.cpp); an older state has two pads and no slot.
    // 13 adds the HLE RPC calls that wait for their server's IOP thread (sif.cpp, g_hle_waiting); an older state has none.
    // 14 saves controller pressure values, which rollback restores with the rest of SIO2 state.
    if (version != kStateVersion && !(s.loading() && (version >= 4 && version < kStateVersion))) throw std::runtime_error("state file from another version");
    s.set_version(version);
    s.tag("ee");
    s.pod(g_cpu);
    if (s.loading() && !s.transient()) g_cpu.resume_pc = 0;
    s.pages(g_ram, kRamSize);
    if (s.transient()) s.bytes(g_ram + kRamSize, 64);
    s.pages(g_spr, kScratchpadSize);
    s.pod(g_base);
    s.pod(g_given);
    s.pod(g_frames);
    s.pod(g_iop_synced);
    const bool forced_rate = g_options.rate_forced, forced_pal = g_options.pal;
    s.pod(g_options.pal);
    if (forced_rate) g_options.pal = forced_pal;  // --pal / --ntsc win over the state (a 50 Hz disc can be run at 60 Hz to see what a 60 Hz one asks)
    if (s.transient()) {
        // In-process events may carry closures that have no file-state id.
        static std::vector<Event> saved;
        if (s.saving()) saved = g_events;
        else g_events.swap(saved);
        s.pod(g_slices);
        s.pod(g_prediction_done);
        s.pod(g_prediction_target);
        s.pod(g_fences_posted);
        s.pod(g_path1_fences);
        auto passed = g_vu_fence.load();
        s.pod(passed);
        if (s.loading()) g_vu_fence.store(passed);
    } else s.vec(g_events, [&s](Event &e) {
        s.pod(e.id);
        s.pod(e.at);
        if (s.loading()) e.action = event_action(e.id, e.at);
    });
    kernel::state(s);
    hw::state(s);
    dmac::state(s);
    sync_vu_thread();
    if (s.loading() && !s.transient()) {
        gif::forget_path1();
        g_path1_fences[0] = g_path1_fences[1] = g_path1_fences[2] = 0;
    }
    vif::state(s);
    vu::state(s);
    ipu::state(s);
    gs::state(s);
    gif::state(s);
    iop::state(s);
    sif::state(s);
    s.tag("end");
    if (s.loading() && !s.transient()) invalidate_window_instances();
}

bool capture_state(std::vector<std::uint8_t> &data) {
    try {
        state::Writer w;
        machine_state(w);
        std::vector<std::uint8_t> card;
        bool has_card = iop::sio2::card_image(card, true);
        std::uint64_t card_size = card.size();
        w.pod(has_card);
        w.pod(card_size);
        if (!card.empty()) w.bytes(card.data(), card.size());
        data = std::move(w.out);
        return true;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[state] cannot capture: %s\n", e.what());
        return false;
    }
}

bool save_state(const std::string &path) {
    try {
        state::Writer w;
        machine_state(w);
        // temp file + rename: a crash, a kill or a full disk during the write keeps the state that was there before
        std::string why;
        if (!os::replace_file(path, w.out.data(), w.out.size(), &why)) throw std::runtime_error(why);
        std::fprintf(stderr, "[state] saved frame %llu to %s (%zu KB)\n", static_cast<unsigned long long>(g_frames), path.c_str(), w.out.size() >> 10);
        return true;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[state] cannot save: %s\n", e.what());
        return false;
    }
}

bool load_state(const std::uint8_t *data, std::size_t size) {
    try {
        try {
            state::Reader r(data, size);
            machine_state(r);
        } catch (const std::exception &e) {
            // rawdanger-recomp: a state saved by v0.10.29 has the sound chip's voices 4 bytes longer each (a field taken back out of
            // them since, so as not to change every state again): what follows them is read out of step; read it again that way
            iop::spu2::load_v1029_layout(true);
            try {
                state::Reader r(data, size);
                machine_state(r);
            } catch (...) {
                iop::spu2::load_v1029_layout(false);
                throw std::runtime_error(e.what());   // the first reading's reason
            }
            iop::spu2::load_v1029_layout(false);
            std::fprintf(stderr, "[state] read as a v0.10.29 state\n");
        }
        program_after_load();
        // rawdanger-recomp v0.10.33: code words from the file, then every patch line again (those of the boot too): what code memory
        // holds is the file and this run's patches, never another build's (a state from a 60-step session carried its constants)
        if (!g_other_program) {
            restore_program_code();
            for (const Patch &p : g_options.patches)   // the boot's own lines over the program's code (each frame's come next)
                if (p.place == 0 && program_code_at(p.address)) write_patch_word(p.address, p.bytes, p.value);
        }
        // The state's memory may come from a build with other patches (a cave's data words, a table): put the patches that hold
        // every frame back now, before the first frame runs, not at its end.
        apply_patches(false);
        // The memory was set from the state before the patches went back, and the program's units were looked at then (machine_state):
        // a state from a build with other code patches had other words at the units' sample points, and those units stayed off.
        check_program_units();
        g_resumed = true;
        std::fprintf(stderr, "[state] loaded frame %llu\n", static_cast<unsigned long long>(g_frames));
        return true;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[state] cannot load: %s\n", e.what());
        return false;
    }
}

bool load_state(const std::string &path) {
    std::ifstream in(os::path(path), std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "[state] cannot open %s\n", path.c_str());
        return false;
    }
    const std::vector<std::uint8_t> data{std::istreambuf_iterator<char>(in), {}};
    if (!load_state(data.data(), data.size())) return false;
    quick::card_note(os::path(path));  // a state made by a quick key has a copy of its memory card beside it; says so if the card differs
    return true;
}

#ifndef __EMSCRIPTEN__
#include "quick_keys.inc"
#else
namespace quick {
void pads_hook(PadSample (&)[kPads], unsigned &) {}
void frame_check() {}
bool vblank_tick() { return false; }
void service() {}
void finish() {}
void on_present(const gs::DisplayRegs &) {}
std::string card_note(const std::filesystem::path &) { return {}; }
}
bool replay_begin() { return false; }
bool replay_active() { return false; }
int replay_status() { return 0; }
void record_begin_run() {}
void quick_request(QuickKey) {}
double quick_recording_seconds() { return -1.0; }
bool quick_notice(QuickNotice &) { return false; }
void quick_watchdog() {}
std::string quick_folder(const char *) { return {}; }
std::string quick_newest_state() { return {}; }
#endif

std::uint64_t frame_count() { return g_frames; }

bool load_elf(const std::string &path, std::uint32_t &entry) {
    std::ifstream file(os::path(path), std::ios::binary);
    if (!file) return false;
    const std::vector<std::uint8_t> data{std::istreambuf_iterator<char>(file), {}};
    return load_elf(data, entry);
}

namespace {

// What is known of the program the console booted (the first load_elf), to tell it from a program it starts later.
struct BootProgram {
    bool known = false;
    std::uint64_t hash = 0;   // of the whole file
    struct Code {
        std::uint32_t address, size;
        std::uint64_t hash;   // of the segment's file contents
    };
    std::vector<Code> code;   // its executable segments in main memory
};
BootProgram g_boot_program;

std::uint64_t fnv64(const std::uint8_t *p, std::size_t n) {
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (std::size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

void note_boot_program(std::span<const std::uint8_t> data) {
    const auto u32 = [&](std::size_t o) { std::uint32_t v; std::memcpy(&v, data.data() + o, 4); return v; };
    const auto u16 = [&](std::size_t o) { std::uint16_t v; std::memcpy(&v, data.data() + o, 2); return v; };
    g_boot_program.known = true;
    g_boot_program.hash = fnv64(data.data(), data.size());
    for (std::uint32_t i = 0; i < u16(44); ++i) {
        const std::uint64_t ph = u32(28) + std::uint64_t{i} * u16(42);
        if (ph + 32 > data.size() || u32(ph) != 1 || !(u32(ph + 24) & 1u)) continue;
        const std::uint32_t offset = u32(ph + 4), vaddr = physical(u32(ph + 8)), filesz = u32(ph + 16);
        if (!filesz || vaddr >= kRamSize || std::uint64_t{vaddr} + filesz > kRamSize || std::uint64_t{offset} + filesz > data.size()) continue;
        g_boot_program.code.push_back({vaddr, filesz, fnv64(data.data() + offset, filesz)});
    }
}

}

bool load_elf(std::span<const std::uint8_t> data, std::uint32_t &entry) {
    if (data.size() < 52 || std::memcmp(data.data(), "\x7f" "ELF", 4) != 0) return false;
    const auto u32 = [&](std::size_t o) { std::uint32_t v; std::memcpy(&v, data.data() + o, 4); return v; };
    const auto u16 = [&](std::size_t o) { std::uint16_t v; std::memcpy(&v, data.data() + o, 2); return v; };
    const bool boot_program = !g_boot_program.known;
    if (boot_program) note_boot_program(data);
    entry = u32(24);
    const std::uint32_t phoff = u32(28);
    // The zero fill of every segment comes first and the file contents after it, so a later segment's zero fill (Tekken 5's
    // overlay area is a 24 MiB segment with no file contents that lies over its own loader code) never wipes the contents of an
    // earlier one. Memory is zero at power-on, so this is what a loader that only copies the file contents gives.
    for (const bool copy : {false, true}) {
        for (std::uint32_t i = 0; i < u16(44); ++i) {
            const std::uint64_t ph = phoff + std::uint64_t{i} * u16(42);
            // The ELF comes from the disc: a program header past the end of the file, or a segment whose sums wrap round 4 GiB,
            // would read past the file or write past the 32 MiB of memory. ELF spec: p_offset + p_filesz lies inside the file and
            // the segment (p_vaddr up to p_memsz, and the p_filesz bytes copied) inside memory.
            if (ph > data.size() || data.size() - ph < 24) {
                std::fprintf(stderr, "[elf] damaged ELF: program header %u lies past the end of the file\n", i);
                return false;
            }
            if (u32(ph) != 1) continue;
            // A segment placed in the scratchpad (0x70000000..0x70003FFF) loads there instead of into main memory
            // (follows upstream 8ebb09b); the same checks apply, against the 16 KiB.
            if (const std::uint32_t at = u32(ph + 8); (at >> 14) == (kScratchpadBase >> 14)) {
                const std::uint32_t offset = u32(ph + 4), filesz = u32(ph + 16), memsz = u32(ph + 20);
                const std::uint32_t start = at & (kScratchpadSize - 1);
                if (std::uint64_t{start} + std::max(memsz, filesz) > kScratchpadSize || std::uint64_t{offset} + filesz > data.size()) {
                    std::fprintf(stderr, "[elf] damaged ELF: segment %u does not fit in the file or in the scratchpad\n", i);
                    return false;
                }
                if (copy) std::memcpy(g_spr + start, data.data() + offset, filesz);
                else if (memsz > filesz) std::memset(g_spr + start + filesz, 0, memsz - filesz);
                continue;
            }
            const std::uint32_t offset = u32(ph + 4), vaddr = physical(u32(ph + 8)), filesz = u32(ph + 16), memsz = u32(ph + 20);
            // A segment with no file contents that starts wholly outside main memory has nothing to load and nothing to clear
            // (Pro Evolution Soccer's boot ELFs end with an empty 0x800 byte entry at 0x03000000 or 0x04000000): it is left out,
            // before any write. One that has contents, or one that starts inside memory and runs past its end, stays refused.
            if (filesz == 0 && vaddr >= kRamSize) {
                if (!copy) std::fprintf(stderr, "[elf] segment %u (empty, %u bytes at 0x%08X) lies outside main memory: ignored\n", i, memsz, vaddr);
                continue;
            }
            if (std::uint64_t{vaddr} + std::max(memsz, filesz) > kRamSize || std::uint64_t{offset} + filesz > data.size()) {
                std::fprintf(stderr, "[elf] damaged ELF: segment %u does not fit in the file or in memory\n", i);
                return false;
            }
            if (copy) {
                std::memcpy(g_ram + vaddr, data.data() + offset, filesz);
                watch_span(vaddr, filesz, "boot:load_exec");
            } else if (memsz > filesz) {
                std::memset(g_ram + vaddr + filesz, 0, memsz - filesz);
            }
        }
    }
    if (boot_program) note_program_words();
    return true;
}

void sync_iop() {
    const fp::HostFloats host;  // (ps2/fpu.hpp)
    const cost::Timer whole(cost::kSync);
    const std::uint64_t t = now();
    if (t > g_iop_synced) {
        iop::run(t - g_iop_synced);
        g_iop_synced = t;
    }
    const cost::Timer pump_time(cost::kSifPump);
    sif::pump();
}

// Before the EE reads main memory through an uncached mirror (memory.cpp, load_fast). Bringing the IOP up to date costs a call
// into its interpreter, and a film player reads through the mirrors thousands of times a frame, so nothing is done while the
// IOP is at most kReadLag EE cycles (32 of its own) behind: no two writes of its code can be told apart at that distance.
void sync_iop_for_read() {
    constexpr std::uint64_t kReadLag = 256;
    if (now() > g_iop_synced + kReadLag) sync_iop();
}

// The slice in hand was cut to the event that was next when it began. An event the program itself causes in the middle of it is seen
// at its end, up to kMaxSlice cycles late, unless the slice is cut again. A slice that ends sooner stays as it is.
void cut_slice(std::int64_t cycles) {
    if (g_cpu.budget > cycles * g_ee_speed / 100) set_budget(g_cpu, cycles);
}

void request_iop_sync() { cut_slice(64); }

static void setup_ee_speed() {
    // rawdanger-recomp (v0.10.0): PS2_EE_OVERCLOCK=K (1 to 8), the launcher's for the Enhanced Edition at 60 steps a second
    // (docs/FRAMERATE.md): the same as upstream's PS2_EE_SPEED=K*100 (up to 400 here), which wins when both are set
    if (const std::string k = os::env("PS2_EE_OVERCLOCK"); !k.empty() && os::env("PS2_EE_SPEED").empty()) {
        const long v = std::clamp(std::strtol(k.c_str(), nullptr, 10), 1L, 4L) * 100;
        g_ee_speed = v;
        std::fprintf(stderr, "[ee] speed %ld %% of the console's clock (PS2_EE_OVERCLOCK)\n", v);
        return;
    }
    const std::string setting = os::env("PS2_EE_SPEED");
    if (setting.empty()) return;
    char *end = nullptr;
    const long v = std::strtol(setting.c_str(), &end, 10);
    if (!end || *end || v < 50 || v > 400) {
        std::fprintf(stderr, "[ee] PS2_EE_SPEED=%s is not a percent from 50 to 400: ignored\n", setting.c_str());
        return;
    }
    g_ee_speed = v;
    std::fprintf(stderr, "[ee] speed %ld %% of the console's clock (PS2_EE_SPEED)\n", v);
}

// The picture pace (ps2/pace.hpp): PS2_PACE (a window run sets it from the game's keys.ini, PS2_PACE_FROM names the
// file) wins over the built-in list of serials. A replay takes it from the recording instead (quick_keys.inc).
static void setup_pace() {
    const std::string serial = pace::serial_of(g_options.program_path);
    if (const std::string setting = os::env("PS2_PACE"); !setting.empty()) {
        if (const pace::Setting set = pace::parse_setting(setting); set.every) {
            const std::string from = os::env("PS2_PACE_FROM");
            kernel::pace_setup(set, (from.empty() ? "PS2_PACE=" + setting : from + ": pace = " + setting).c_str());
            return;
        }
        std::fprintf(stderr, "[pace] PS2_PACE=%s is not 30, 20, 15, 60 or off (or a number with 'copy' after it): ignored\n", setting.c_str());
    }
    if (const pace::Listed *l = pace::listed(serial)) {
        kernel::pace_setup(pace::setting_of(*l), ("built-in list for " + serial + ", " + l->why).c_str());
        return;
    }
    kernel::pace_setup({1}, "");
}

// ---------------------------------------------------------------------------------------------------------------------
// Another program: LoadExecPS2 and ExecPS2 (EE system calls 0x06 and 0x07).
//
// On the console both end the running program: the kernel stops every thread and forgets its semaphores, handlers and alarms, and
// starts the new program's main thread with the arguments. LoadExecPS2 also clears user memory and loads the ELF from the disc (that is
// why ps2sdk's wrapper copies the file name and the arguments into kernel memory first, ee/kernel/src/exit.c, AFL-2.0). The IOP keeps
// running as it is here, as it does when a game reboots it with an IOPRP image (iop/sif.cpp); the new program's start-up reboots it
// and loads its modules again.
//
// The build's units serve the boot program's addresses without looking at memory, so they are switched off while another program runs
// (set_program_units): its code is served by the build's module for it (port.sh translates a program the exploring runs saw started,
// scripts/port.sh, recomp/main.cpp --programs), translated live (ee_live.cpp) or interpreted. Which program runs is part of a save state
// without a new field: the argument list of a program another one started sits at kExecArgv, the boot program's at kBootArgv.

namespace {

constexpr std::uint32_t kBootArgv = 0x00000800u;
constexpr std::uint32_t kExecArgv = 0x00002000u;
constexpr std::uint32_t kUserMemory = 0x00080000u;   // below it: the kernel's own memory, which LoadExecPS2 keeps

// The arguments as boot() lays them out: the pointers, a null, then the strings. Returns argc.
std::uint32_t write_args(std::uint32_t argv, const std::vector<std::string> &args) {
    std::uint32_t payload = argv + 4u * static_cast<std::uint32_t>(args.size() + 1);
    for (std::size_t i = 0; i < args.size(); ++i) {
        store<std::uint32_t>(g_ram + argv + 4 * i, payload);
        std::memcpy(g_ram + payload, args[i].c_str(), args[i].size() + 1);
        payload += static_cast<std::uint32_t>(args[i].size() + 1);
    }
    store<std::uint32_t>(g_ram + argv + 4 * args.size(), 0);
    return static_cast<std::uint32_t>(args.size());
}

std::string upper_text(std::string s) {
    for (char &ch : s) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

// The name the build gives a program on the disc (scripts/port.sh, recomp/main.cpp --programs): prog_ and the file name, every
// character that is not a letter or digit made '_' ("cdrom0:\DATA\MAIN.ELF;1" is prog_MAIN_ELF).
std::string program_module_name(const std::string &path) {
    std::string name = path.substr(path.find_last_of(":\\/") + 1);
    name = upper_text(name.substr(0, name.find(';')));
    for (char &ch : name)
        if (!std::isalnum(static_cast<unsigned char>(ch))) ch = '_';
    return "prog_" + name;
}

// A file of the disc (cdrom0:\...), whole. False with why set when it is not there or is no program.
bool read_disc_program(const std::string &path, std::vector<std::uint8_t> &bytes, std::string &why) {
    const auto colon = path.find(':');
    const std::string device = colon == std::string::npos ? std::string() : upper_text(path.substr(0, colon));
    if (device == "ROM0") {
        why = path + " is a program of the console's own ROM (the console's menu or a tool in it), and there is no ROM here";
        return false;
    }
    if (device != "CDROM0" && device != "CDROM") {
        why = path + ": only programs on the disc (cdrom0:) can be started";
        return false;
    }
    if (!disc::is_open()) {
        why = path + ": no disc image is open";
        return false;
    }
    const auto entry = disc::find(path);
    if (!entry || entry->directory || entry->size < 52 || entry->size > (128u << 20)) {
        why = path + ": not found on the disc";
        return false;
    }
    const std::uint32_t sectors = (entry->size + disc::kSector - 1) / disc::kSector;
    bytes.assign(std::size_t{sectors} * disc::kSector, 0);
    if (!disc::read(entry->sector, sectors, bytes.data())) {
        why = path + ": the disc cannot be read there";
        return false;
    }
    bytes.resize(entry->size);
    if (std::memcmp(bytes.data(), "\x7f" "ELF\x01\x01", 6) != 0) {
        why = path + ": not a PS2 program (ELF)";
        return false;
    }
    return true;
}

// A copy of a started program in the game folder's programs\ (made when there is a game folder), so that the next port.sh build
// translates it ahead of time like the code windows the runner saves into overlays\ (ee_live.cpp). Game data: the folder stays local.
void keep_program_copy(const std::string &module, const std::string &path, const std::vector<std::uint8_t> &bytes) {
    if (g_options.game_dir.empty()) return;
    std::error_code error;
    const std::filesystem::path dir = os::path(g_options.game_dir) / "programs";
    std::string file = path.substr(path.find_last_of(":\\/") + 1);
    file = upper_text(file.substr(0, file.find(';')));
    const std::filesystem::path target = dir / os::path(file);
    if (std::filesystem::exists(target, error) || (!std::filesystem::create_directories(dir, error) && !std::filesystem::is_directory(dir, error))) return;
    std::ofstream(target, std::ios::binary).write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    std::fprintf(stderr, "[exec] kept a copy of %s in %s for the next build (%s)\n", path.c_str(), os::utf8(dir).c_str(), module.c_str());
}

// Is the boot program's code what memory holds now, word for word? (ExecPS2 of code already in memory: the boot program itself, or not.)
bool boot_code_in_memory() {
    if (!g_boot_program.known || g_boot_program.code.empty()) return false;
    for (const BootProgram::Code &c : g_boot_program.code)
        if (fnv64(g_ram + c.address, c.size) != c.hash) return false;
    return true;
}

bool inside_boot_code(std::uint32_t pc) {
    pc = physical(pc);
    return std::any_of(g_boot_program.code.begin(), g_boot_program.code.end(), [&](const BootProgram::Code &c) { return pc - c.address < c.size; });
}

// Which program's translation serves from now on: the boot program's (its units), or another's (ee_live is told its ELF, empty when
// only memory knows it, and the build's module name for it).
void switch_program(bool boot_itself, std::span<const std::uint8_t> elf, const std::string &module) {
    set_program_units(boot_itself);
    invalidate_window_instances();
    g_other_program = !boot_itself;
    if (boot_itself) ee::live::boot_program_runs();
    else ee::live::program_changed(elf, module);
}

void start_program(Cpu &c, std::uint32_t entry, std::uint32_t gp, const std::vector<std::string> &args, bool boot_itself) {
    const std::int32_t budget = c.budget;   // the time of this slice goes on (now() counts from it)
    const std::uint64_t pcr_at = c.pcr_at;
    kernel::reset();
    const std::uint32_t argv = boot_itself ? kBootArgv : kExecArgv;
    const std::uint32_t argc = write_args(argv, args);
    kernel::start_main_thread(entry, gp, argc, argv);
    if (&c != &g_cpu) c = g_cpu;
    c.budget = budget;
    c.pcr_at = pcr_at;
    c.pc = entry | kUnwind;   // the old program's code returns to the main loop, which runs the new one from its entry
}

}  // namespace

bool exec_file(Cpu &c, const std::string &path, const std::vector<std::string> &args, std::string &why) {
    if (snapshot::speculating()) {
        halt("program switch");
        return false;
    }
    std::vector<std::uint8_t> bytes;
    if (!read_disc_program(path, bytes, why)) return false;
    const bool boot_itself = g_boot_program.known && fnv64(bytes.data(), bytes.size()) == g_boot_program.hash;
    const std::string module = boot_itself ? std::string() : program_module_name(path);
    std::fill(g_ram + kUserMemory, g_ram + kRamSize, std::uint8_t{0});
    std::uint32_t entry = 0;
    if (!load_elf(bytes, entry)) {
        why = path + ": a damaged program (ELF)";
        return false;
    }
    std::vector<std::string> list{path};
    list.insert(list.end(), args.begin(), args.end());
    if (boot_itself)
        std::fprintf(stderr, "[exec] LoadExecPS2 started %s again, the boot program itself (entry 0x%08X, %zu arguments)\n", path.c_str(), entry, args.size());
    else
        std::fprintf(stderr, "[exec] started %s as program %s (entry 0x%08X, %zu bytes, %zu arguments): the boot program's translation is off\n", path.c_str(),
                     module.c_str(), entry, bytes.size(), args.size());
    start_program(c, entry, 0, list, boot_itself);
    switch_program(boot_itself, bytes, module);
    if (!boot_itself) keep_program_copy(module, path, bytes);
    return true;
}

void exec_entry(Cpu &c, std::uint32_t entry, std::uint32_t gp, const std::vector<std::string> &args) {
    if (snapshot::speculating()) return halt("program switch");
    const bool boot_itself = inside_boot_code(entry) && boot_code_in_memory();
    std::fprintf(stderr, "[exec] ExecPS2 starts the code at 0x%08X (gp 0x%08X, %zu arguments)%s\n", entry, gp, args.size(),
                 boot_itself ? ": the boot program itself" : ": the boot program's translation is off");
    start_program(c, entry, gp, args, boot_itself);
    // The argument list a loader passes usually names the program it loaded; a disc path gives the live translation its segments.
    std::vector<std::uint8_t> bytes;
    std::string why;
    if (!boot_itself && !args.empty() && read_disc_program(args[0], bytes, why)) switch_program(false, bytes, program_module_name(args[0]));
    else switch_program(boot_itself, {}, std::string());
}

namespace {

// After a save state is loaded: the program it was saved in decides which translation serves (the address of its argument list).
void program_after_load() {
    const bool other = kernel::boot_argv() == kExecArgv;
    if (!other && !g_other_program) return;   // the boot program, as before: nothing to do
    if (!other) {
        switch_program(true, {}, std::string());
        std::fprintf(stderr, "[exec] the state was saved in the boot program: its translation is on again\n");
        return;
    }
    std::string path;
    for (std::uint32_t at = ld32(kExecArgv), k = 0; at && k < 256; ++k) {
        const char ch = static_cast<char>(ld8(at + k));
        if (!ch) break;
        path += ch;
    }
    std::vector<std::uint8_t> bytes;
    std::string why;
    const bool known = read_disc_program(path, bytes, why);
    switch_program(false, known ? std::span<const std::uint8_t>(bytes) : std::span<const std::uint8_t>(), known ? program_module_name(path) : std::string());
    std::fprintf(stderr, "[exec] the state was saved in a program the boot program started (%s): the boot program's translation is off\n", path.empty() ? "code in memory" : path.c_str());
}

}  // namespace

void boot(std::uint32_t entry, const std::vector<std::string> &args) {
    init_watch();
    hw::reset();
    kernel::reset();
    if (!g_options.disc_path.empty() && (!g_options.disc_program || !disc::is_open()) && !disc::open(g_options.disc_path))
        std::fprintf(stderr, "[ee] cannot open disc image %s\n", g_options.disc_path.c_str());
    iop::set_trace(g_options.trace_iop_modules, g_options.trace_iop_hle);
    iop::reset();
    std::vector<std::string> guest_args = args;
    std::size_t device = guest_args.empty() ? 0 : guest_args[0].find(':');
#ifdef _WIN32
    if (device == 1) device = std::string::npos;
#endif
    if (!guest_args.empty() && device == std::string::npos) {
        std::string name = guest_args[0].substr(guest_args[0].find_last_of("/\\") + 1);
        for (char &ch : name) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        guest_args[0] = "cdrom0:\\" + name + ";1";
    }
    std::uint32_t argv = 0x00000800u, payload = argv + 4u * static_cast<std::uint32_t>(guest_args.size() + 1);
    for (std::size_t i = 0; i < guest_args.size(); ++i) {
        store<std::uint32_t>(g_ram + argv + 4 * i, payload);
        std::memcpy(g_ram + payload, guest_args[i].c_str(), guest_args[i].size() + 1);
        payload += static_cast<std::uint32_t>(guest_args[i].size() + 1);
    }
    store<std::uint32_t>(g_ram + argv + 4 * guest_args.size(), 0);
    kernel::start_main_thread(entry, 0, static_cast<std::uint32_t>(guest_args.size()), argv);
    setup_pace();
    setup_ee_speed();
    apply_patches(true);
    schedule(hw::kEventVblank, frame_cycles(g_frames), vblank);
}

// ---------------------------------------------------------------------------------------------------------------------
// Where the three threads run (Windows). The laptop has 2 fast cores (4 logical processors, 0 to 3) and 8 small ones; the
// switches below are for trying placements without a new build, and PS2_CORES=1 shows where each thread really ran.
//   PS2_QOS=1          the runner opts out of Windows' power throttling (EcoQoS) for the process and for each of its three threads
//   PS2_IDEAL=a,b,c    ideal logical processor of the emulation, vector-unit and window threads ('-' leaves one alone)
//   PS2_AFFINITY=a,b,c hex masks of the logical processors each of the same three threads may use ('-' leaves one alone)
//   PS2_PRIO=a,b,c     thread priority (-2 to 2) of the same three
//   PS2_CORES=1        every 3 s: on which logical processors each thread was, from samples taken once per frame or work item
#ifdef _WIN32
extern "C" {
void *__stdcall GetCurrentThread(void);
void *__stdcall GetCurrentProcess(void);
unsigned long __stdcall SetThreadIdealProcessor(void *, unsigned long);
unsigned long long __stdcall SetThreadAffinityMask(void *, unsigned long long);
int __stdcall SetThreadPriority(void *, int);
int __stdcall SetThreadInformation(void *, int, void *, unsigned long);
int __stdcall SetProcessInformation(void *, int, void *, unsigned long);
unsigned long __stdcall GetCurrentProcessorNumber(void);
}
#endif

namespace {

enum class Who { Emulation = 0, Vu = 1, Render = 2 };

struct CoreLog {
    std::atomic<std::uint32_t> seen[3][64];
    std::uint64_t last_print = 0;
};
CoreLog g_core_log;

#ifdef _WIN32
std::string tune_item(const char *name, int index) {
    std::string text = os::env(name);
    for (int i = 0; i < index && !text.empty(); ++i) {
        const auto comma = text.find(',');
        text = comma == std::string::npos ? std::string() : text.substr(comma + 1);
    }
    const auto comma = text.find(',');
    return comma == std::string::npos ? text : text.substr(0, comma);
}
#endif

void thread_tune(Who who) {
#ifdef _WIN32
    static const bool cores = !os::env("PS2_CORES").empty();
    (void)cores;
    struct Throttling {
        unsigned long version, control, state;
    };
    if (!os::env("PS2_QOS").empty()) {
        Throttling t{1, 1, 0};  // control EXECUTION_SPEED, state 0: never throttle
        static const bool process = SetProcessInformation(GetCurrentProcess(), 4, &t, sizeof t) != 0;  // ProcessPowerThrottling
        (void)process;
        SetThreadInformation(GetCurrentThread(), 4, &t, sizeof t);  // ThreadPowerThrottling
    }
    const std::string ideal = tune_item("PS2_IDEAL", static_cast<int>(who));
    if (!ideal.empty() && ideal != "-") SetThreadIdealProcessor(GetCurrentThread(), static_cast<unsigned long>(std::atoi(ideal.c_str())));
    const std::string mask = tune_item("PS2_AFFINITY", static_cast<int>(who));
    if (!mask.empty() && mask != "-") SetThreadAffinityMask(GetCurrentThread(), std::strtoull(mask.c_str(), nullptr, 16));
    const std::string prio = tune_item("PS2_PRIO", static_cast<int>(who));
    if (!prio.empty() && prio != "-") SetThreadPriority(GetCurrentThread(), std::atoi(prio.c_str()));
#else
    (void)who;
#endif
}

// Called once per frame (emulation thread), per work item (vector-unit thread) or per loop (window thread); cheap.
void core_sample(Who who) {
#ifdef _WIN32
    static const bool on = !os::env("PS2_CORES").empty();
    if (!on) return;
    const unsigned long cpu = GetCurrentProcessorNumber();
    g_core_log.seen[static_cast<int>(who)][cpu & 63u].fetch_add(1, std::memory_order_relaxed);
    if (who != Who::Emulation) return;
    const std::uint64_t t = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    if (t - g_core_log.last_print < 3000) return;
    if (g_core_log.last_print) {
        static const char *const kNames[3] = {"emulation", "vector units", "window"};
        for (int w = 0; w < 3; ++w) {
            std::uint32_t total = 0, n[64];
            for (int i = 0; i < 64; ++i) total += n[i] = g_core_log.seen[w][i].exchange(0);
            if (!total) continue;
            std::string line;
            for (int i = 0; i < 64; ++i)
                if (n[i] * 50 >= total) line += " #" + std::to_string(i) + ":" + std::to_string(n[i] * 100 / total) + "%";
            std::fprintf(stderr, "[cores] %-12s%s\n", kNames[w], line.c_str());
        }
    }
    g_core_log.last_print = t;
#else
    (void)who;
#endif
}

// One scheduler turn. Both timelines run the same EE, interrupts and IOP.
void step(Cpu &c) {
    g_rollback_yield = false;
    c.pc &= ~kUnwind;
    run_due_events();
    if (g_prediction_done || g_rollback_yield) return;
    kernel::service(c);
    if (halted()) return;
    if (c.pc == kIdle) return idle(c);
    if (c.budget <= 0) refill(c);
    const fp::GuestFloats guest;  // the float settings translated code runs with (ps2/fpu.hpp)
    for (;;) {
        hw::g_store_probe.live = false;
        dispatch(c, 0, 0);
        if ((c.pc & kUnwind) || c.budget <= 0 || c.pc == kIdle || c.pc == kHandlerReturn ||
            halted() || g_rollback_yield || g_state_request || g_state_operation.load(std::memory_order_relaxed) || kernel::must_unwind())
            return;
    }
}

// A translated function can straddle vblank. Save only between calls to
// step(), then replay the same scheduler turns, including the first latch.
// One reversible window bounds memory independently of the input delay.
bool run_window_checked() {
    const auto first = g_frames + 1;
    const auto rate = g_options.pal ? 50u : 60u;
    auto last = g_frames + std::min<std::uint64_t>(rate - g_frames % rate,
        std::clamp(g_options.netplay_rollback_frames, 2u, 8u));
    if (g_options.max_frames) last = std::min(last, g_options.max_frames);
    if (!g_options.netplay_confirm || last < first) return false;

    g_rollback_changed = false;
    g_rollback_lockstep = kernel::in_handler() || g_preempting || !snapshot::save(true);
    if (g_rollback_lockstep) {
        while (!g_halted && g_frames < first) step(g_cpu);
        g_rollback_lockstep = false;
    } else {
        static std::vector<std::uint8_t> card;
        bool dirty = false;
        if (!iop::sio2::card_image(card, true, &dirty)) card.clear();
        while (!g_halted && g_frames < last) step(g_cpu);
        bool changed = false;
        const bool confirmed = !g_halted && g_options.netplay_confirm(first, last, changed);
        if (!confirmed || changed || g_rollback_changed) {
            snapshot::restore();
            if (!iop::sio2::restore_card_image(card, dirty) || !confirmed) return false;
            g_rollback_replay = true;
            iop::spu2::set_output_suppressed(true);
            while (!g_halted && g_frames < last) step(g_cpu);
            iop::spu2::set_output_suppressed(false);
            g_rollback_replay = false;
            if (g_options.on_rollback) g_options.on_rollback();
        } else {
            snapshot::commit();
        }
    }
    if (g_halted) return false;
#ifndef __EMSCRIPTEN__  // the web build has no netplay, and leaves these hashes out (quick_keys.inc)
    if (g_frames % rate == 0 && g_options.netplay_check) {
        auto digest = quick::mix(quick::frame_digest(), quick::hash_bytes(g_ram, kRamSize));
        digest = quick::mix(digest, quick::hash_bytes(iop::ram_ptr(0), iop::kRamSize));
        digest = quick::mix(digest, quick::hash_bytes(gs::memory(), gs::kMemorySize));
        digest = quick::mix(digest, quick::hash_bytes(iop::spu2::ram(), 2u << 20));
        if (!g_options.netplay_check(g_frames, digest)) return false;
    }
#endif
    if (g_options.max_frames && g_frames >= g_options.max_frames) halt("frame limit reached");
    return true;
}

void predict() {
    // Older compiled units did not supply the branch target. Never guess a
    // continuation from a stale dispatch PC, or unwind a real interrupt.
    if (kernel::in_handler() || (g_preempting && !g_cpu.resume_pc)) return;
    if (!snapshot::save()) {
        std::fprintf(stderr, "[run-ahead] checkpoint failed, continuing without prediction\n");
        g_options.run_ahead = 0;
        return;
    }
    g_prediction_target = g_frames + g_options.run_ahead;
    if (g_preempting) g_cpu.pc = g_cpu.resume_pc;
    g_cpu.resume_pc = 0;
    path1_vblank_hand_on();
    start_vblank_interrupts();
    schedule(hw::kEventVblank, now() + frame_cycles(g_frames), vblank);
    while (!halted() && !g_state_operation.load(std::memory_order_relaxed)) step(g_cpu);
    snapshot::restore();
}

} // namespace

int run() {
    crash::enter_thread(crash::Thread::Game);
    thread_tune(Who::Emulation);
    Cpu &c = g_cpu;
    const std::uint64_t started_at = now();  // for the share of waiting loops skipped (hw.cpp)
    if (g_options.run_ahead)
        std::fprintf(stderr, "[run-ahead] %d frame(s), single-threaded CPU graphics\n", g_options.run_ahead);
    if (!g_resumed) set_budget(c, kMaxSlice);
    while (!g_halted) {
        core_sample(Who::Emulation);
        if (const int operation = g_state_operation.load(std::memory_order_acquire)) {
            // Request fields stay immutable until completion; never serialize
            // from the browser thread while the emulated CPUs are running.
            const bool loading = operation == 2;
            const bool success = loading ? load_state(g_state_path) : save_state(g_state_path);
            const auto complete = g_state_complete;
            g_state_operation.store(0, std::memory_order_release);
            if (complete) complete(loading, success);
            // A malformed state may have partially replaced machine memory.
            if (loading && !success) halt("Quick load failed. Reload the player to continue safely.");
            if (g_halted) break;
        }
        if (g_state_request) {
            g_state_request = false;
            if (g_file_state_request) {
                g_file_state_request = false;
                save_state(g_options.save_state_path);
            }
            if (!g_options.netplay_frame) quick::service();
        }
        if (g_options.netplay_frame) {
            if (!run_window_checked() && !g_halted) halt("Netplay synchronization failed.");
            continue;
        }
        step(c);
    }
    snapshot::discard();
    quick::finish();  // a quick save or a report that is still being written to the disk
    kernel::dump();
    iop::dump();
    sif::dump();
    if (const char *peek = std::getenv("PS2_PEEK")) {
        std::uint32_t at = 0, len = 0;
        if (std::sscanf(peek, "%x,%x", &at, &len) == 2)
            for (std::uint32_t i = 0; i < len; i += 16) {
                std::fprintf(stderr, "[peek] %08X:", at + i);
                for (std::uint32_t j = 0; j < 16 && i + j < len; j += 4) std::fprintf(stderr, " %08X", ld32(at + i + j));
                std::fprintf(stderr, "\n");
            }
    }
    if (const std::string path = os::env("PS2_DUMP"); !path.empty()) {
        if (std::FILE *f = os::open(path, "wb")) {
            std::fwrite(g_ram, 1, kRamSize, f);
            std::fwrite(iop::ram_ptr(0), 1, iop::kRamSize, f);
            std::fwrite(iop::spu2::ram(), 2, 1u << 20, f);
            std::fclose(f);
        }
    }
    gs::stats();
    kernel::pace_report();
    unmapped_report();
    ipu::stats();
    if (const std::string path = os::env("PS2_DUMP_AUDIO"); !path.empty()) iop::spu2::dump_audio(path.c_str());
    if (std::getenv("PS2_TRACE_SPU2")) iop::spu2::dump_voices();
    dmac::stats();
    gif::stats();
    vif::stats();
    if (const std::uint64_t skipped = kernel::yield_skipped_cycles())
        std::fprintf(stderr, "[spin] %llu cycles of threads that wait by yielding skipped (%.1f %% of the time since this run started)\n",
                     static_cast<unsigned long long>(skipped), 100.0 * static_cast<double>(skipped) / static_cast<double>(std::max<std::uint64_t>(1, now() - started_at)));
    if (const std::uint64_t skipped = hw::spin_skipped_cycles())
        std::fprintf(stderr, "[spin] %llu cycles of waiting loops skipped (%.1f %% of the time since this run started)\n", static_cast<unsigned long long>(skipped),
                     100.0 * static_cast<double>(skipped) / static_cast<double>(std::max<std::uint64_t>(now() - started_at, 1)));
    std::fprintf(stderr, "[ee] stopped after %llu frames, %llu cycles: %s\n",
                 static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(now()), g_halt_reason.c_str());
    return 0;
}

bool display_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    if (!g_preview.ready) return gs::display(rgba, width, height);
    rgba = g_preview.pixels;
    width = g_preview.width;
    height = g_preview.height;
    return true;
}
bool attach_window(const WindowTarget &t) { return gs::attach_window(static_cast<int>(t.kind), t.display, t.window, t.surface, t.selector, t.width, t.height); }
void resize_window(std::uint32_t width, std::uint32_t height) { gs::resize_window(width, height); }
bool present_frame() { return gs::present(); }
void read_switches() {
    kernel::g_trace_irq = std::getenv("PS2_TRACE_INTC") != nullptr;  // PS2_TRACE_INTC=1: the interrupt trace
    read_dispatch_switches();                                          // PS2_INTERP_RANGE
#ifdef PS2_GPU
    gs::gpu::hw::read_switches();                                      // PS2_GPU_HW_MEMLOG
#endif
    iop::sio2::read_switches();                                        // PS2_MULTITAP
}
void init_graphics() { gs::init(); }
void start_render_thread() { gs::start_thread(); }
void start_vu_thread() { gs::queue::vu().start(32u << 20); }

namespace {
std::mutex g_waits_mutex;
EmulationWaits g_emu_waits;
}  // namespace
EmulationWaits emulation_waits() {
    std::lock_guard lock(g_waits_mutex);
    return g_emu_waits;
}
void note_window_wait(double ms) {
    std::lock_guard lock(g_waits_mutex);
    g_emu_waits.window_ms += ms;
    ++g_emu_waits.window_times;
}

void drain_vu_thread(int why) {
    if (gs::queue::role() != gs::queue::Role::Emulation || !gs::queue::vu_active() || gs::queue::vu().empty()) return;
    const auto t0 = std::chrono::steady_clock::now();
    sync_vu_thread();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::lock_guard lock(g_waits_mutex);
    const int w = why >= 0 && why < 4 ? why : 0;
    g_emu_waits.vu_ms[w] += ms;
    ++g_emu_waits.vu_times[w];
}

std::atomic<double> g_vu_idle_ms{0.0};

double vu_thread_idle_ms() { return g_vu_idle_ms.load(); }
std::uint64_t vu1_interpreted_calls() { return vu::interpreted_calls(); }

void run_vu_thread() {
    gs::queue::role() = gs::queue::Role::Vu;
    gs::queue::Ring &in = gs::queue::vu();
    crash::enter_thread(crash::Thread::VectorUnit);
    thread_tune(Who::Vu);
    // PS2_VU_SPIN=<microseconds>: look for new work this long before going to sleep (a sleep and a wake-up cost a system call each)
    static const long spin_us = std::atol(os::env("PS2_VU_SPIN").c_str());
    // What this thread hands to the drawing thread goes in batches: the packets of the vector programs and of
    // PATH2/3 are published together when the batch reaches Ring::kBatchBytes or this thread runs out of work, every other message
    // (present, download, state, reset, ...) at once with what came before it. The order of the messages stays as it was.
    gs::queue::Ring &out = gs::queue::render();
    static const int batch = [] { const std::string v = os::env("PS2_HANDOVER_BATCH"); return v.empty() ? 2 : std::atoi(v.c_str()); }();
    // PATH3 textures and VIF1 DIRECT data go on to the drawing thread as a pointer into this thread's own queue instead of a copy;
    // PS2_HANDOVER_LEND=0 copies them as before.
    if (os::env("PS2_HANDOVER_LEND") != "0") in.lend_into(out);
    for (;;) {
        gs::queue::Header h;
        const std::uint8_t *payload = nullptr;
        core_sample(Who::Vu);
        crash::test_poll(crash::Thread::VectorUnit);
        if (batch) out.hold();
        while (in.peek(h, payload)) {
            switch (h.type) {
            case gs::queue::kVif1: set_vu_side_piece(h.arg1), vif::transfer_words(1, reinterpret_cast<const std::uint32_t *>(payload), h.arg0); break;
            case gs::queue::kVif1Write: vif::write(1, h.arg0, h.arg1); break;
            case gs::queue::kGif: gif::transfer(static_cast<int>(h.arg0), payload, h.arg1); break;
            case gs::queue::kPath3Idle: gif::vif1_idle(); break;
            case gs::queue::kGifReset:
                gif::drop_held();
                gif::reset_path1_scan();
                gs::queue::render().post(gs::queue::kGifReset, h.arg0, h.arg1, payload, h.bytes);
                break;
            case gs::queue::kVuReset:
                vif::reset_vu_side();
                vu::reset();
                break;
            case gs::queue::kVuFence:
                gif::path1_fence();
                g_vu_fence.fetch_add(1);
                gs::queue::notify(g_vu_fence);
                break;
            default: gs::queue::render().post(static_cast<gs::queue::Type>(h.type), h.arg0, h.arg1, payload, h.bytes); break;
            }
            in.pop(h);
            if (batch == 1 || (h.type != gs::queue::kVif1 && h.type != gs::queue::kVif1Write && h.type != gs::queue::kGif && h.type != gs::queue::kPath3Idle)) {
                out.flush();
                if (batch) out.hold();
            }
        }
        out.flush();
        const auto start = std::chrono::steady_clock::now();
        bool found = false;
        if (spin_us > 0) {
            const auto until = start + std::chrono::microseconds(spin_us);
            while (!(found = in.peek(h, payload)) && std::chrono::steady_clock::now() < until) {
#if defined(__x86_64__) || defined(_M_X64)
                __builtin_ia32_pause();
#endif
            }
        }
        if (!found) in.wait_for_work(50);
        g_vu_idle_ms.store(g_vu_idle_ms.load() + std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
}
void post_present() { gs::post_present(); }
std::uint32_t picture_frame() { return gs::present_frame(); }

Rendered render_pending(bool surface, const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> &copy,
                        const std::function<void()> &before_present, double budget_ms) {
    static std::vector<std::uint32_t> frame;
    static thread_local bool tuned = false;
    if (!tuned) {
        tuned = true;
        crash::enter_thread(crash::Thread::Gpu);
        thread_tune(Who::Render);
    }
    core_sample(Who::Render);
    crash::test_poll(crash::Thread::Gpu);
    return gs::render_pending([&](const gs::DisplayRegs &regs) {
        quick::on_present(regs);  // the picture for an F9 report is taken here, on the thread that may read the GPU
        if (before_present) before_present();
        if (surface) {
            gs::present(regs);
            if (!copy) return;
        }
        std::uint32_t width = 0, height = 0;
        if (copy && (g_options.sync_pictures ? gs::display(regs, frame, width, height) : gs::copy_frame(regs, frame, width, height))) copy(frame.data(), width, height);
    }, budget_ms);
}

void wait_render_work(int timeout_ms) { gs::queue::render().wait_for_work(timeout_ms); }
void wake_render_thread() { gs::queue::render().wake(); }
bool copy_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) { return gs::copy_frame(rgba, width, height); }

bool parse_press(const std::string &spec, Press &press) {
    static const char *const kNames[16] = {"select", "l3", "r3", "start", "up", "right", "down", "left",
                                           "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square"};
    // "p2:" first picks one of the host's pads; without it the press is for pad 1
    press.pad = 0;
    std::string text = spec;
    if (text.size() > 2 && text[0] == 'p' && text[1] >= '1' && text[1] <= '4' && text[2] == ':') {
        press.pad = static_cast<std::uint8_t>(text[1] - '1');
        text.erase(0, 3);
    }
    const auto colon = text.find(':');
    if (colon == std::string::npos) return false;
    press.frame = std::strtoull(text.c_str(), nullptr, 10);
    std::string rest = text.substr(colon + 1);
    press.frames = 6;
    const auto second = rest.find(':');
    if (second != std::string::npos) {
        press.frames = static_cast<std::uint32_t>(std::strtoul(rest.c_str() + second + 1, nullptr, 10));
        rest = rest.substr(0, second);
    }
    press.buttons = 0;
    press.stick = 0;
    static const char *const kStick[4] = {"lup", "ldown", "lleft", "lright"};
    std::size_t start = 0;
    while (start <= rest.size()) {
        const auto plus = rest.find('+', start);
        const std::string name = rest.substr(start, plus == std::string::npos ? std::string::npos : plus - start);
        int bit = -1;
        for (int i = 0; i < 16; ++i)
            if (name == kNames[i]) bit = i;
        int axis = -1;
        for (int i = 0; i < 4; ++i)
            if (name == kStick[i]) axis = i;
        if (bit < 0 && axis < 0) return false;
        if (bit >= 0) press.buttons |= static_cast<std::uint16_t>(1u << bit);
        else press.stick |= static_cast<std::uint8_t>(1u << axis);
        if (plus == std::string::npos) break;
        start = plus + 1;
    }
    return true;
}

bool load_patches(const std::string &path) {
    std::FILE *f = os::open(path, "r");
    if (!f) return false;
    unsigned place = 0, bytes = 0;
    unsigned long address = 0;
    unsigned long long value = 0;
    while (std::fscanf(f, "%u %lx %u %llx", &place, &address, &bytes, &value) == 4)
        g_options.patches.push_back({static_cast<std::uint8_t>(place), static_cast<std::uint8_t>(bytes), static_cast<std::uint32_t>(address), value});
    std::fclose(f);
    return true;
}

bool load_widescreen_patches(const std::string &path) {
    std::FILE *f = os::open(path, "r");
    if (!f) return false;
    unsigned place = 0, bytes = 0;
    unsigned long address = 0;
    unsigned long long value = 0;
    while (std::fscanf(f, "%u %lx %u %llx", &place, &address, &bytes, &value) == 4)
        g_options.wide_patches.push_back({static_cast<std::uint8_t>(place), static_cast<std::uint8_t>(bytes), static_cast<std::uint32_t>(address), value});
    std::fclose(f);
    return true;
}

void set_widescreen(bool on) {
    if (g_options.widescreen_built) return;   // the 16:9 patch is part of the game: only the picture would change
    g_wide_request.store(on ? 1 : 0);
}

bool widescreen_wanted() {
    const int asked = g_wide_request.load();
    return asked >= 0 ? asked != 0 : g_options.widescreen;
}

bool parse_axis(const std::string &spec, AxisPress &press) {
    static const char *const kNames[4] = {"rx", "ry", "lx", "ly"};
    std::size_t at = 0;
    const auto field = [&](std::string &out) {
        const auto colon = spec.find(':', at);
        if (colon == std::string::npos) return false;
        out = spec.substr(at, colon - at);
        at = colon + 1;
        return true;
    };
    std::string frame, axis, value;
    if (!field(frame) || !field(axis)) return false;
    const auto tail = spec.find(':', at);
    value = spec.substr(at, tail == std::string::npos ? std::string::npos : tail - at);
    press.frame = std::strtoull(frame.c_str(), nullptr, 10);
    press.axis = -1;
    for (int i = 0; i < 4; ++i)
        if (axis == kNames[i]) press.axis = i;
    if (press.axis < 0) return false;
    press.value = static_cast<std::uint8_t>(std::strtoul(value.c_str(), nullptr, 0));
    press.frames = 6;
    if (tail != std::string::npos) press.frames = static_cast<std::uint32_t>(std::strtoul(spec.c_str() + tail + 1, nullptr, 10));
    return press.frame || press.frames;
}

double gpu_busy_ms() { return gs::gpu_busy_ms(); }

#ifdef __EMSCRIPTEN__
EM_ASYNC_JS(void, ps2_browser_yield, (), {
    if (!Module.yieldPort) {
        const channel = new MessageChannel();
        Module.yieldWaiters = [];
        channel.port1.onmessage = () => Module.yieldWaiters.shift()();
        Module.yieldPort = channel.port2;
    }
    await new Promise((resolve) => { Module.yieldWaiters.push(resolve); Module.yieldPort.postMessage(0); });
});
void browser_yield() { ps2_browser_yield(); }
#else
void browser_yield() {}
#endif

std::uint64_t frames_run() { return g_frames; }
std::uint64_t primitives_drawn() { return gs::primitives_drawn(); }
// The host's pads: two controller ports, or four slots when PS2_MULTITAP=1 (the second pair fills the first port's multitap).
int pad_count() { return iop::sio2::multitap_enabled() ? kPads : 2; }
// The host's pad state waits in g_pad_in until the next frame (latch_pads); only the values that change mark a port as changed.
void set_pad_buttons(std::uint16_t pressed, int pad) {
    if (pad < 0 || pad >= kPads) return;
    std::lock_guard<std::mutex> hold(g_pad_lock);
    pad_init();
    if (g_pad_in[pad].buttons != pressed) g_pad_dirty |= 1u << pad;
    g_pad_in[pad].buttons = pressed;
}
void set_pad_axis(int axis, std::uint8_t value, int pad) {
    if (pad < 0 || pad >= kPads || axis < 0 || axis > 3) return;
    std::lock_guard<std::mutex> hold(g_pad_lock);
    pad_init();
    if (g_pad_in[pad].axes[axis] != value) g_pad_dirty |= 1u << pad;
    g_pad_in[pad].axes[axis] = value;
}
void set_pad_pressure(int button, std::uint8_t value, int pad) {
    if (pad < 0 || pad >= kPads || (button != 8 && button != 9)) return;
    std::lock_guard<std::mutex> hold(g_pad_lock);
    pad_init();
    std::uint8_t &slot = button == 8 ? g_pad_in[pad].l2 : g_pad_in[pad].r2;
    if (slot != value) g_pad_dirty |= 1u << pad;
    slot = value;
}
void set_pad_connected(int pad, bool connected) {
    if (pad < 0 || pad >= kPads) return;
    std::lock_guard<std::mutex> hold(g_pad_lock);
    pad_init();
    if (g_pad_in[pad].connected != connected) g_pad_dirty |= 1u << pad;
    g_pad_in[pad].connected = connected;
}
// rawdanger-recomp: the orbit camera. Raw Danger's follow camera (0x177480 on) puts the camera BASE + LOOK over the point it turns
// round (camera +0x354, 0.4, plus the look-at offset +0x3B8, which the mouse and the stick change) and keeps it between a nearest and
// a farthest distance along the ground (+0x360, +0x364: 5 and 6). Up / down on the right stick (the height step at 0x177270) moves
// all of them together: the distances grow by the step and the offset by 1.2 times it, so the camera goes up and back at once, a
// zoom more than a turn. With PS2_CAMERA_ORBIT="POINTER,HEIGHT,LOOK,BASE,CALL,AT" (hex: the word holding the camera block's address,
// the offsets of the height (+0x35C, with the two distances after it), of the look-at offset and of the base height, the host
// call's number and where the game's code calls it; the setting shows only when that word is the call) the pnach section
// [Orbit camera] puts a call to the host where the height step starts (the load of the camera block moved into the call's delay
// slot). The call does the load it stands in for (f2 = the height); with the setting on it reads the camera's angle and distance
// from the height over the pivot and the distance along the ground, turns the angle by the step (f20, about 0.2 a game step at full
// tilt, the game's way round: up on the stick lowers the camera, so the view looks up) and by the mouse's turn, keeps the distance,
// writes the height over the pivot and the distance back (the follow then moves the camera there smoothly, and keeps it under
// ceilings as before), and sets the step to 0 so the game's own height code that follows changes nothing. From 1.2 under the pivot
// (the pivot is the follow point, about 1.5 over the hero's feet) to 75 degrees over it.
namespace {
struct Orbit {
    bool set = false;
    std::uint32_t pointer = 0, height = 0, look = 0, base = 0, call = 0, at = 0;
};
Orbit g_orbit;
std::atomic<bool> g_orbit_on{true};
std::atomic<float> g_orbit_turn{0.0f};
// v0.10.4: looking up. The orbit's lowest place puts the camera about 1.2 m over the floor under the hero, still looking down at
// him ("blocked at ground level"); a further turn down raises the camera's aim instead, up to 75 degrees (camera_frame_call turns
// the view after the game's camera step); turning back up lowers the aim first.
std::atomic<float> g_orbit_lift{0.0f};
std::atomic<bool> g_orbit_back{false};   // v0.10.72: the zoom is to be taken back (a click of the wheel)
std::atomic<float> g_orbit_zoomed{0.0f}; // how much of the distance is the wheel's (a log), as long as the game keeps the distance written here
std::atomic<bool> g_walk_want{false}, g_walk_view{false};   // v0.10.74: walking in first person
float g_walk_pitch = 0.0f;   // radians, down is positive
bool g_walk_moved = false;   // the camera's place is his eyes' now
std::atomic<float> g_orbit_zoom{0.0f};   // v0.10.57: the wheel's zoom waiting for the next step (a log of the distance's scale)
float word_float(std::uint32_t w) { float f; std::memcpy(&f, &w, 4); return f; }
std::uint32_t float_word(float f) { std::uint32_t w; std::memcpy(&w, &f, 4); return w; }
void orbit_call(Cpu &c) {
    const std::uint32_t cam = c.r[2].w[0];   // the delay slot loaded it
    if (static const bool order = std::getenv("PS2_CAMERA_LOG") != nullptr; order && g_walk_moved) std::fprintf(stderr, "[walk] the follow camera ran on the eyes' place\n");
    if (cam < 0x100000u || cam >= 0x2000000u) return;
    if (static const bool log = std::getenv("PS2_CAMERA_LOG") != nullptr; log && frame_count() % 4 == 0)   // v0.10.74
        std::fprintf(stderr, "[camera] frame %llu: at %.2f %.2f %.2f, look %.2f base %.2f, far %.2f (%.2f to %.2f), turn %.3f zoom %.3f\n", static_cast<unsigned long long>(frame_count()), static_cast<double>(word_float(ld32(cam + 0x90u))),
                     static_cast<double>(word_float(ld32(cam + 0x94u))), static_cast<double>(word_float(ld32(cam + 0x98u))), static_cast<double>(word_float(ld32(cam + g_orbit.look))), static_cast<double>(word_float(ld32(cam + g_orbit.base))),
                     static_cast<double>(word_float(ld32(cam + g_orbit.height))), static_cast<double>(word_float(ld32(cam + g_orbit.height + 4))), static_cast<double>(word_float(ld32(cam + g_orbit.height + 8))),
                     static_cast<double>(word_float(c.f[20])), static_cast<double>(g_orbit_zoom.load()));
    c.f[2] = ld32(cam + g_orbit.height);
    const float turn_mouse = g_orbit_turn.exchange(0.0f);
    static bool tested = false;   // (PS2_CAMERA_ZOOM_TEST=step: one wheel zoom at the first step, for tests)
    if (!tested) {
        tested = true;
        if (const char *t = std::getenv("PS2_CAMERA_ZOOM_TEST")) g_orbit_zoom.store(static_cast<float>(std::atof(t)));
    }
    static const int notches = [] { const char *t = std::getenv("PS2_CAMERA_ZOOM_NOTCHES"); return t ? std::atoi(t) : 0; }();   // (v0.10.74: a notch of the wheel every 10 frames, for tests)
    static int notched = 0;
    static std::uint64_t notched_at = 0;
    if (notched < std::abs(notches) && frame_count() >= notched_at + 10) ++notched, notched_at = frame_count(), g_orbit_zoom.store(notches < 0 ? -0.12f : 0.12f);
    float zoom = g_orbit_zoom.exchange(0.0f);
    if (g_walk_view.load(std::memory_order_relaxed)) {   // v0.10.74: his own eyes: the turn tilts them, the camera behind stays where it is
        const float s = word_float(c.f[20]);
        g_walk_pitch = std::clamp(g_walk_pitch + (std::isfinite(s) ? s * 0.25f : 0.0f) + turn_mouse, -1.35f, 1.35f);
        c.f[20] = 0;
        return;
    }
    if (!g_orbit_on.load(std::memory_order_relaxed)) return;
    const float step = word_float(c.f[20]);
    const float turn = (std::isfinite(step) ? step * 0.25f : 0.0f) + turn_mouse;
    c.f[20] = 0;
    const bool take_back = g_orbit_back.exchange(false);
    if (turn == 0.0f && zoom == 0.0f && !take_back) return;
    const float base = word_float(ld32(cam + g_orbit.base)), look = word_float(ld32(cam + g_orbit.look));
    const float near_d = word_float(ld32(cam + g_orbit.height + 4)), far_d = word_float(ld32(cam + g_orbit.height + 8));
    const float over = base + look, along = (near_d + far_d) * 0.5f, slack = std::max(0.0f, (far_d - near_d) * 0.5f);
    const float game_dist = std::sqrt(over * over + along * along);
    if (!std::isfinite(game_dist) || game_dist < 0.5f || along <= 0.0f) return;
    // v0.10.57: the wheel's zoom: the same angle, the distance scaled (the follow then glides the camera there, and keeps it under
    // ceilings and off walls as before); the near and far distances keep their slack round the new one
    static float written = 0.0f;   // (the game made its own distance again: a new camera, a door)
    if (std::fabs(game_dist - written) > 0.05f) g_orbit_zoomed = 0.0f;
    if (take_back) zoom = -g_orbit_zoomed.load(std::memory_order_relaxed);
    // v0.10.74 (a recording: "zooming out the camera bugs out"): the game keeps this distance (+0x35C) at 10 or less, and at 10 its height code
    // lowers the aim 0.1 a step down to -3.2: the camera went under the floor and stayed there. The wheel stops before that (it was 12).
    constexpr float kFarthest = 9.0f;
    const float dist = zoom == 0.0f ? game_dist : take_back ? game_dist * std::exp(zoom) : std::clamp(game_dist * std::exp(zoom), std::min(game_dist, 1.5f), std::max(game_dist, kFarthest));
    const float now = std::atan2(over, along);
    const float low = -std::asin(std::min(1.2f / dist, 0.99f));
    float want = now + turn;
    float lift = g_orbit_lift.load(std::memory_order_relaxed);
    if (want < low && now <= low + 0.01f) lift = std::min(1.3f, lift + (low - want)), want = low;   // past the floor: the aim goes up
    else if (turn > 0.0f && lift > 0.0f) {                                                         // back up: the aim comes down first
        const float back = std::min(lift, turn);
        lift -= back, want = now + (turn - back);
    }
    g_orbit_lift.store(lift, std::memory_order_relaxed);
    if (zoom != 0.0f) g_orbit_zoomed = take_back ? 0.0f : g_orbit_zoomed.load(std::memory_order_relaxed) + std::log(dist / game_dist);
    written = dist;
    // v0.10.72 (a recording: "too much zoom out bugs out the camera"): the lowest angle is that of the new distance. Kept at the old one, a low camera
    // went down through the floor as the wheel took it away: 1.9 m under it at 9 m
    const float to = std::clamp(want, zoom != 0.0f ? low : std::min(low, now), std::max(1.31f, now));
    const float new_over = dist * std::sin(to), new_along = std::max(0.3f, dist * std::cos(to));
    st32(cam + g_orbit.look, float_word(new_over - base));
    st32(cam + g_orbit.height, float_word(new_along));
    st32(cam + g_orbit.height + 4, float_word(std::max(0.2f, new_along - slack)));
    st32(cam + g_orbit.height + 8, float_word(new_along + slack));
    c.f[2] = ld32(cam + g_orbit.height);
}
struct OrbitSetup {
    OrbitSetup() {
        // v0.9.2: without the setting, Raw Danger's (US) own: a build that has the call but was started without RawDangerPC.exe
        // (or by an older one) stopped at the first camera step with "missing code at 0x0FF00320"; the call only runs when the
        // game's code calls it, so it does nothing for any other program
        const char *v = std::getenv("PS2_CAMERA_ORBIT");
        if (!v || !*v) v = "48F4E0,35C,3B8,354,C8,177270";
        unsigned long p = 0, h = 0, l = 0, b = 0, n = 0, at = 0;
        if (std::sscanf(v, "%lx,%lx,%lx,%lx,%lx,%lx", &p, &h, &l, &b, &n, &at) != 6 || n >= kHostCalls) return;
        g_orbit = {true, static_cast<std::uint32_t>(p), static_cast<std::uint32_t>(h), static_cast<std::uint32_t>(l), static_cast<std::uint32_t>(b),
                   static_cast<std::uint32_t>(n), static_cast<std::uint32_t>(at)};
        register_host_call(g_orbit.call, &orbit_call);
    }
};
OrbitSetup g_orbit_setup;
}  // namespace
bool camera_orbit_available() {
    // the build has the call (an older build of the game, made before the pnach section, does not)
    return g_orbit.set && ld32(g_orbit.at) == (0x0C000000u | (((kHostCallBase + 4u * g_orbit.call) >> 2) & 0x03FFFFFFu));
}
void set_camera_orbit(bool on) { g_orbit_on = on; }
bool reset_camera_zoom() {   // v0.10.69: (true when there was a zoom to take back)
    if (!camera_orbit_available()) return false;
    const float waiting = g_orbit_zoom.exchange(0.0f, std::memory_order_relaxed);   // (v0.10.72: until now only this was taken back)
    if (std::fabs(g_orbit_zoomed.load(std::memory_order_relaxed)) > 0.01f) g_orbit_back = true;
    return g_orbit_back.load() || std::fabs(waiting) > 0.001f;
}
bool add_camera_zoom(float step) {
    if (!camera_orbit_available() || !g_orbit_on.load(std::memory_order_relaxed)) return false;
    float was = g_orbit_zoom.load(std::memory_order_relaxed);
    while (!g_orbit_zoom.compare_exchange_weak(was, std::clamp(was + step, -1.0f, 1.0f), std::memory_order_relaxed)) {}
    return true;
}

// rawdanger-recomp (v0.10.24): the first-person view's look. Raw Danger's first-person step (0x176860, the camera block of mode 1)
// reads the LEFT stick (0x2DAB80 axes 3 and 2), turns it into this step's pitch and yaw in radians (stick x the block's degrees a
// step at +0x2C x a sensitivity, VU0 into sp+0xB0 / sp+0xB4: sqc2 at 0x176948), stops the pitch at +0x30 / +0x34, turns the view
// direction (+0x1B0) by them and leaves the yaw at +0xE4 and in the player's facing. The mouse could only push that stick for a few
// frames, so it turned in uneven bursts, and the pad turns at full rate from one step to the next with no ease: both read as
// clunky beside the follow camera. PS2_FIRST_LOOK="CALL,AT,POINTER,MODE" (hex; pnach [First-person look]: "lw v1,-0x4990(gp)" at
// 0x17694C is a call to the host, which does that load) adds the mouse's turn exactly as far as it moved, and eases the pad's
// steps in and out (about a tenth of a second).
constexpr double kFirstYawSign = 1.0, kFirstPitchSign = 1.0;   // measured: the stick right and up give positive steps (2 degrees a step each)
namespace {
float at_step_rate(float share20);   // (below, with the head's turn)
struct FirstLook {
    bool set = false;
    std::uint32_t call = 0, at = 0, pointer = 0, mode = 0;
};
FirstLook g_first_look;
std::mutex g_first_look_mutex;
double g_first_right = 0.0, g_first_up = 0.0;   // the mouse's turn not taken yet (radians: right, up)
std::atomic<bool> g_first_ease{true};
std::atomic<bool> g_first_body{false};   // v0.10.32: the hero's body in the first-person view
// v0.10.32: the first-person state (0x1548B0) writes 0 to the hero's fade (character +0x10C, 1.0 shown) every step, just before its
// camera step (0x176620) calls this; 1.0 here and he is drawn this frame. The hero: the player's number (gp-0x4A8C, 0x48F3E4) in
// the character table (0x5EAC80), as [Head follows camera] finds him.
constexpr std::uint32_t kFirstBodyPlayer = 0x48F3E4u, kFirstBodyTable = 0x5EAC80u, kFirstBodyFade = 0x10Cu;
void first_body_show() {
    if (!g_first_body.load(std::memory_order_relaxed)) return;
    const std::uint32_t id = ld32(kFirstBodyPlayer);
    if (id >= 8) return;
    const std::uint32_t ch = ld32(kFirstBodyTable + 4u * id);
    if (ch < 0x100000u || ch >= 0x2000000u) return;
    st32(ch + kFirstBodyFade, 0x3F800000u);
}
// v0.10.32: with the body shown the eye is moved forward over the chest (the game's eye is at the neck: looking down showed the inside
// of the collar). The camera's place (block +0x160, the view matrix is made from it after the camera's step) goes FIRST_BODY_AHEAD
// along the ground direction looked in (+0x1B0 / +0x1B8) and a little down (y grows downward). PS2_FIRST_BODY_EYE="AHEAD,DOWN".
float g_first_ahead = 0.22f, g_first_down = 0.04f;
// v0.10.34: the head is folded only once the camera has reached the eye (a recording: switching to first person hid the head while
// the camera still blended from behind the shoulder, a headless body for a moment). Counted in camera steps since the mode became 1;
// the blend (block +0x400 = 1 while it runs, 4 steps in a recording, the place reaching the eye on the 5th) must also be over.
// Leaving, the head stays folded for 2 steps while the camera pulls out of it. PS2_FIRST_HEAD_DELAY = steps (default 5).
std::atomic<std::uint32_t> g_first_steps{0}, g_first_after{0};
bool first_head_folded() {
    if (walk_view_now()) return true;
    if (!game_first_view()) return g_first_after.load(std::memory_order_relaxed) > 0;
    static std::uint32_t delay = 0xFFFFFFFFu;
    if (delay == 0xFFFFFFFFu) {
        delay = 5;
        if (const char *v = std::getenv("PS2_FIRST_HEAD_DELAY")) delay = static_cast<std::uint32_t>(std::strtoul(v, nullptr, 10));
    }
    const std::uint32_t cam = ld32(g_first_look.pointer);
    const std::uint32_t n = g_first_steps.load(std::memory_order_relaxed);
    if (n >= 60) return true;   // never wait longer than about a second
    return n >= delay && ld32(cam + 0x400u) != 1u;
}
bool hero_head_place(float out[3]);   // (below)
// v0.10.41: the first-person eye follows the head's own motion (a recording: "first person camera is not following the player
// animations if debilitated"). The game puts the first-person camera at a fixed height over the hero's place, so a limp, a sway,
// a stagger or the bob of a hurt walk never reached the view. The head bone's offset from its own slow mean (a second and a half)
// is added to the eye: the walk's sway and bob come through, a crouch or a slow lean is left to the game. PS2_FIRST_HEAD=0 turns it off.
float g_eye_mean[3] = {}, g_eye_add[3] = {};
std::uint64_t g_eye_frame = 0;
void first_head_motion() {
    static const bool off = [] { const char *v = std::getenv("PS2_FIRST_HEAD"); return v && *v == '0'; }();
    float h[3];
    const std::uint64_t now = frame_count();
    if (off || !hero_head_place(h)) {
        g_eye_add[0] = g_eye_add[1] = g_eye_add[2] = 0.0f, g_eye_frame = 0;
        return;
    }
    const float dt = g_eye_frame ? std::min(6.0f, static_cast<float>(now - g_eye_frame)) / 60.0f : 0.0f;
    if (!g_eye_frame || dt <= 0.0f) {
        for (int k = 0; k < 3; ++k) g_eye_mean[k] = h[k];
    } else {
        const float a = std::min(1.0f, dt / 1.5f);
        for (int k = 0; k < 3; ++k) g_eye_mean[k] += (h[k] - g_eye_mean[k]) * a;
    }
    g_eye_frame = now;
    for (int k = 0; k < 3; ++k) g_eye_add[k] = std::clamp((h[k] - g_eye_mean[k]) * 0.85f, -0.25f, 0.25f);
}
void first_body_eye() {
    if (!g_first_body.load(std::memory_order_relaxed) || !game_first_view()) { g_eye_frame = 0; return; }
    first_head_motion();
    static bool parsed = false;
    if (!parsed) {
        parsed = true;
        if (const char *v = std::getenv("PS2_FIRST_BODY_EYE")) std::sscanf(v, "%f,%f", &g_first_ahead, &g_first_down);
    }
    const std::uint32_t cam = ld32(g_first_look.pointer);
    // the game may keep the place from one step to the next: the last move is taken back first when the place is still the one
    // written then (nothing made it again), so it never adds up
    static std::uint32_t last_cam = 0, written[3] = {}, before[3] = {};
    if (cam == last_cam && ld32(cam + 0x160u) == written[0] && ld32(cam + 0x164u) == written[1] && ld32(cam + 0x168u) == written[2])
        for (std::uint32_t k = 0; k < 3; ++k) st32(cam + 0x160u + 4u * k, before[k]);
    last_cam = cam;
    for (std::uint32_t k = 0; k < 3; ++k) before[k] = ld32(cam + 0x160u + 4u * k);
    const float dx = word_float(ld32(cam + 0x1B0u)), dz = word_float(ld32(cam + 0x1B8u));
    const float len = std::sqrt(dx * dx + dz * dz);
    if (!std::isfinite(len) || len < 0.05f) return;
    const float px = word_float(ld32(cam + 0x160u)), py = word_float(ld32(cam + 0x164u)), pz = word_float(ld32(cam + 0x168u));
    written[0] = float_word(px + dx / len * g_first_ahead + g_eye_add[0]), written[1] = float_word(py + g_first_down + g_eye_add[1]),
    written[2] = float_word(pz + dz / len * g_first_ahead + g_eye_add[2]);
    for (std::uint32_t k = 0; k < 3; ++k) st32(cam + 0x160u + 4u * k, written[k]);
}
// v0.10.74: walking in first person. The game's own first-person view stops him: the left stick looks round. Here the game stays in its follow
// camera, so he walks, runs and climbs as always, along the camera's direction; after the camera's step its place goes to his eyes and
// its direction to the eyes' own tilt (g_walk_pitch), and before the next step the game's place and direction are put back, so its
// camera never notices. The eyes: his head bone's place from his feet, eased over a tenth of a second (a run's bob would shake the
// view), a little ahead. His body is left out while it faces more than about 80 degrees away (walking backwards he turns round).
float g_walk_kept[6] = {}, g_walk_eye[3] = {};
std::uint32_t g_walk_wrote[6] = {}, g_walk_cam = 0;
std::uint64_t g_walk_frame = 0;
std::uint32_t walk_word(std::uint32_t cam, std::uint32_t k) { return cam + (k < 3 ? 0x160u + 4u * k : 0x1B0u + 4u * (k - 3)); }
// v0.10.74 (a recording: "add the feature to show the driver and passenger inside the taxi, looks like a optimization to hide the models with a
// darker screen glass and make the models black"): so it is. The taxi's block (the vehicle word 0x48FC3C) has its people's numbers at +0x2E0
// and a flat black figure for each seat; its step 0x283BF0 shows the real people and the cabin's fine parts (wheel, gauges, meter) only for a
// view from inside: bit 2 of +0x28AC (the game's own look round the cabin) or bit 3 (set by nothing seen so far), the black figures otherwise.
// With clear windows, or from the driver's seat, bit 3 is set while driving. The glass: gs/gpu/gpu.cpp, car_glass.
void car_people() {
    const std::uint32_t cam = ld32(0x48F4E0u), v = ld32(0x48FC3Cu);
    if (ld32(0x48F488u) != 21u || cam < 0x100000u || cam >= 0x2000000u || ld32(cam + 0x3ECu) != 17u || v < 0x100000u || v >= 0x1FF0000u || ld32(v) != 0x48FC38u) return;
    const std::uint32_t was = ld32(v + 0x28ACu), now = (was & ~8u) | (walk_view_now() || g_car_windows.load(std::memory_order_relaxed) ? 8u : 0u);
    if (now != was) st32(v + 0x28ACu, now);
    // from the seat: the glare of the two headlights (cards of light, one behind the other) is seen from behind and piles up to a white block.
    // The game fades it out for its own look round the cabin (0x280340); here its brightness is held under 0, which the step makes 0.
    if (walk_view_now())
        for (const std::uint32_t lamp : {0x6130u, 0x6700u})
            if (const std::uint32_t kind = ld32(v + lamp + 0x28Cu) & 0xFFu; kind == 0x13u || kind == 0x14u) st32(v + lamp + 0x5CCu, float_word(-1.0f));
    if (static const bool log = std::getenv("PS2_CAMERA_LOG") != nullptr; log && frame_count() % 15 == 0)
        std::fprintf(stderr, "[car] frame %llu: %X -> %X, lamps' glare %.2f %.2f\n", static_cast<unsigned long long>(frame_count()), was, now, static_cast<double>(word_float(ld32(v + 0x66FCu))), static_cast<double>(word_float(ld32(v + 0x6CCCu))));
}
std::uint32_t g_seat_block[0x200 / 4] = {};   // (from the driver's seat: the game's whole camera block, its first 0x200 bytes: the driving camera keeps more
bool g_seat_kept = false;                     // copies of its direction than the one after him on foot, and swung round after the driver's glance)
void walk_view_before() {
    if (!g_walk_moved) return;
    g_walk_moved = false;
    if (g_seat_kept) {
        g_seat_kept = false;
        if (ld32(g_walk_cam + 0x3ECu) == 17u) {
            for (std::uint32_t k = 0; k < 0x200u / 4u; ++k) if (ld32(g_walk_cam + 4u * k) != g_seat_block[k]) st32(g_walk_cam + 4u * k, g_seat_block[k]);
            for (const std::uint32_t copy : {0x90u, 0xD0u})   // (made of the place when the picture was: of the game's own)
                for (std::uint32_t k = 0; k < 3; ++k) st32(g_walk_cam + copy + 4u * k, float_word(g_walk_kept[k]));
            return;
        }
    }
    for (std::uint32_t k = 0; k < 6; ++k)
        if (ld32(walk_word(g_walk_cam, k)) == g_walk_wrote[k]) st32(walk_word(g_walk_cam, k), float_word(g_walk_kept[k]));
    for (const std::uint32_t copy : {0x90u, 0xD0u})   // (the places the next step starts from: copies the game made of the one written here)
        for (std::uint32_t k = 0; k < 3; ++k)
            if (ld32(g_walk_cam + copy + 4u * k) == g_walk_wrote[k]) st32(g_walk_cam + copy + 4u * k, float_word(g_walk_kept[k]));
}
// the taxi's own lean (rows of its frame: +0x40 down, +0x50 its front): the cabin leans with it on a slope, so does the eye in it
void seat_frame(std::uint32_t ch, float down[3], float nose[3]) {
    const std::uint32_t v = ld32(0x48FC3Cu);
    if (v < 0x100000u || v >= 0x1FF0000u || ld32(v) != 0x48FC38u) return;
    float d[3], n[3];
    for (std::uint32_t k = 0; k < 3; ++k) d[k] = word_float(ld32(v + 0x40u + 4u * k)), n[k] = word_float(ld32(v + 0x50u + 4u * k));
    const float ld = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), ln = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    const float same = n[0] * word_float(ld32(ch + 0x70u)) + n[2] * word_float(ld32(ch + 0x78u));
    if (!(ld > 0.9f && ld < 1.1f && ln > 0.9f && ln < 1.1f && d[1] > 0.3f && same > 0.3f)) return;
    for (int k = 0; k < 3; ++k) down[k] = d[k] / ld, nose[k] = n[k] / ln;
}
constexpr float kSeatSide = 1.0f;   // the right stick to the right: right
void walk_view_after() {
    static const bool test = std::getenv("PS2_WALK_VIEW") != nullptr;   // (=1: always on, for tests)
    const std::uint32_t cam = ld32(g_first_look.pointer ? g_first_look.pointer : 0x48F4E0u), id = ld32(kFirstBodyPlayer);
    const std::uint32_t ch = id < 8u ? ld32(kFirstBodyTable + 4u * id) : 0u;
    const bool was = g_walk_view.load(std::memory_order_relaxed);
    float head[3];
    const bool seat = cam >= 0x100000u && cam < 0x2000000u && ld32(cam + 0x3ECu) == 17u;   // (driving: the taxi's own camera)
    const bool on = (test || g_walk_want.load(std::memory_order_relaxed)) && cam >= 0x100000u && cam < 0x2000000u && (seat || ld32(cam + 0x3ECu) == 0u) && ch >= 0x100000u && ch < 0x2000000u &&
                    ms_since_cinema_bars() > 1000 && hero_head_place(head);
    g_walk_view = on;
    if (static const bool why = std::getenv("PS2_CAMERA_LOG") != nullptr; why && !on && (test || g_walk_want.load(std::memory_order_relaxed)) && frame_count() % 30 == 0)
        std::fprintf(stderr, "[walk] not now: camera %X mode %u, hero %u at %X, bars %lld ms ago, head %d\n", cam, cam >= 0x100000u && cam < 0x2000000u ? ld32(cam + 0x3ECu) : 99u, id, ch, static_cast<long long>(ms_since_cinema_bars()), hero_head_place(head) ? 1 : 0);
    if (!on) {
        if (was) g_first_after = 2u, st32(ch + kFirstBodyFade, 0x3F800000u);
        return;
    }
    float at[3], was_dir[3], seat_up[3] = {0.0f, 1.0f, 0.0f}, seat_nose[3] = {};
    for (std::uint32_t k = 0; k < 3; ++k) at[k] = word_float(ld32(ch + 0x40u + 4u * k)), was_dir[k] = word_float(ld32(cam + 0x1B0u + 4u * k));
    const float flat = std::sqrt(was_dir[0] * was_dir[0] + was_dir[2] * was_dir[2]);
    if (!std::isfinite(flat) || flat < 1e-3f) return;
    const std::uint64_t now = frame_count();
    const float dt = g_walk_frame && now > g_walk_frame ? std::min(6.0f, static_cast<float>(now - g_walk_frame)) / 60.0f : 0.0f;
    const float k_ease = !was ? 1.0f : 1.0f - std::exp(-dt / 0.1f);
    g_walk_frame = now;
    if (!was) g_walk_pitch = 0.0f;
    if (seat) {
        // the driver's seat: the view goes with the car (it was along the camera behind it), turned by his glance: the right stick or the
        // mouse, up to 110 degrees aside; let go, his eyes come back to the road once the car rolls
        static float glance = 0.0f, tilt = 0.0f, rest = 0.0f, pace = 0.0f, place[2] = {};
        if (!was) glance = tilt = rest = 0.0f;
        const auto axis = [](int v) { return std::abs(v) < 20 ? 0.0f : std::clamp(static_cast<float>(v) / 127.0f, -1.0f, 1.0f); };
        const float x = axis(g_seat_look[0].load()), y = axis(g_seat_look[1].load());
        const float d = std::hypot(at[0] - place[0], at[2] - place[1]);
        if (dt > 0.0f && d < 3.0f) pace += (d / dt - pace) * 0.1f;
        place[0] = at[0], place[1] = at[2];
        glance = std::clamp(glance + x * 2.6f * dt, -1.92f, 1.92f), tilt = std::clamp(tilt + y * 1.5f * dt, -0.6f, 0.8f);
        rest = x != 0.0f || y != 0.0f ? 0.0f : rest + dt;
        if (rest > 0.7f && pace > 2.0f) glance *= std::exp(-dt / 0.25f), tilt *= std::exp(-dt / 0.25f);
        float nose[3] = {word_float(ld32(ch + 0x70u)), word_float(ld32(ch + 0x74u)), word_float(ld32(ch + 0x78u))};
        seat_frame(ch, seat_up, nose);
        const float yaw = std::atan2(nose[0], nose[2]) + glance * kSeatSide;
        was_dir[0] = std::sin(yaw) * flat, was_dir[2] = std::cos(yaw) * flat;
        g_walk_pitch = tilt + 0.06f + std::asin(std::clamp(nose[1], -0.7f, 0.7f)) * std::cos(glance);   // (uphill he looks uphill)
        for (int k = 0; k < 3; ++k) seat_nose[k] = nose[k];
    }
    for (int k = 0; k < 3; ++k) g_walk_eye[k] += (head[k] - at[k] - g_walk_eye[k]) * k_ease;
    const float fx = was_dir[0] / flat, fz = was_dir[2] / flat, cp = std::cos(g_walk_pitch), sp = std::sin(g_walk_pitch);
    static float ahead = 0.16f, up = 0.10f;   // (PS2_WALK_EYE)
    static const bool tuned = [] { const char *v = std::getenv("PS2_WALK_EYE"); return v && std::sscanf(v, "%f,%f", &ahead, &up) == 2; }();
    (void)tuned;
    float next[6] = {at[0] + g_walk_eye[0] + fx * ahead, at[1] + g_walk_eye[1] - up, at[2] + g_walk_eye[2] + fz * ahead, fx * cp, sp, fz * cp};
    if (seat) {   // where the game's own look round the cabin puts it: 1.09 m over the seat, 16 cm ahead (along the car, not the glance); a little of his head's motion
        static float mean = 0.0f;
        mean = was ? mean + (g_walk_eye[1] - mean) * std::min(1.0f, dt / 1.5f) : g_walk_eye[1];
        const float high = 1.09f - std::clamp((g_walk_eye[1] - mean) * 0.5f, -0.05f, 0.05f);
        for (int k = 0; k < 3; ++k) next[k] = at[k] - seat_up[k] * high + seat_nose[k] * 0.16f;
    }
    if (seat) {
        for (std::uint32_t k = 0; k < 0x200u / 4u; ++k) g_seat_block[k] = ld32(cam + 4u * k);
        g_seat_kept = true;
    }
    for (std::uint32_t k = 0; k < 6; ++k) {
        g_walk_kept[k] = word_float(ld32(walk_word(cam, k)));
        g_walk_wrote[k] = float_word(next[k]);
        st32(walk_word(cam, k), g_walk_wrote[k]);
    }
    g_walk_cam = cam, g_walk_moved = true;
    // the body: shown while it faces about the way he looks
    const float yaw = std::atan2(word_float(ld32(ch + 0x70u)), word_float(ld32(ch + 0x78u))), turned = std::cos(yaw - std::atan2(fx, fz));
    static const bool log = std::getenv("PS2_CAMERA_LOG") != nullptr;
    if (log && now % 3 == 0) std::fprintf(stderr, "[walk] frame %llu: hero %.2f %.2f %.2f eye %.2f %.2f %.2f facing %.2f view %.2f, the game's camera %.2f %.2f %.2f dir %.2f %.2f %.2f pivot %.2f %.2f %.2f near %.2f %.2f %.2f\n", static_cast<unsigned long long>(now), at[0], at[1], at[2], next[0], next[1], next[2], yaw, std::atan2(fx, fz), g_walk_kept[0], g_walk_kept[1], g_walk_kept[2], g_walk_kept[3], g_walk_kept[4], g_walk_kept[5],
        word_float(ld32(cam + 0x310u)), word_float(ld32(cam + 0x314u)), word_float(ld32(cam + 0x318u)), word_float(ld32(cam + 0x90u)), word_float(ld32(cam + 0x94u)), word_float(ld32(cam + 0x98u)));
    const float shown = g_first_body.load(std::memory_order_relaxed) ? std::clamp((turned - 0.1f) * 4.0f, 0.0f, 1.0f) : 0.0f;
    st32(ch + kFirstBodyFade, float_word(shown));
}
// v0.10.33: noclip's camera in cutscenes (host/window.cpp gives the sticks). While a scene plays the hero is the scene's, so noclip
// flies the camera instead: after the camera's step its place (+0x160) gets an offset that the left stick moves along where it
// looks (R1 / L1 up and down) and its direction (+0x1B0, a unit vector, y down) turns by the right stick; the view is made from
// those two afterwards. Each pass takes its own last write back first when nothing made the place again (as first_body_eye).
std::atomic<bool> g_fly_on{false};
std::atomic<float> g_fly_in[6] = {};   // left stick x, y (-1..1), rise (-1, 0, 1), metres a second, right stick x, y
float g_fly_off[3] = {}, g_fly_yaw = 0.0f, g_fly_pitch = 0.0f;
std::uint64_t g_fly_frame = 0;
void fly_camera() {
    static std::uint32_t last_cam = 0, written[6] = {}, before[6] = {};
    static bool wrote = false;
    const std::uint32_t cam = ld32(g_first_look.pointer ? g_first_look.pointer : 0x48F4E0u);
    if (cam < 0x100000u || cam >= 0x2000000u) return;
    if (wrote && cam == last_cam) {
        bool same = true;
        for (std::uint32_t k = 0; k < 3; ++k) same = same && ld32(cam + 0x160u + 4u * k) == written[k] && ld32(cam + 0x1B0u + 4u * k) == written[3 + k];
        if (same)
            for (std::uint32_t k = 0; k < 3; ++k) st32(cam + 0x160u + 4u * k, before[k]), st32(cam + 0x1B0u + 4u * k, before[3 + k]);
    }
    wrote = false;
    last_cam = cam;
    // v0.10.66 (tests): PS2_LOOK_FACE="CHARACTER,BONE,METRES[,DEGREES]": the camera held before that bone's front (-1: the player)
    static const struct Look { int who = -2, bone = 0; float far = 0.6f, turn = 0.0f; } look = [] {
        Look l;
        if (const char *v = std::getenv("PS2_LOOK_FACE")) std::sscanf(v, "%d,%d,%f,%f", &l.who, &l.bone, &l.far, &l.turn);
        return l;
    }();
    if (look.who > -2) {
        const auto ram = [](std::uint32_t v) { return v >= 0x100000u && v < 0x2000000u; };
        const std::uint32_t ch = ld32(0x5EAC80u + 4u * (look.who < 0 ? ld32(0x48F3E4u) : static_cast<std::uint32_t>(look.who)));
        std::uint32_t b = ram(ch) && ram(ld32(ch + 0xF0u)) ? ld32(ld32(ch + 0xF0u) + 4u) : 0u;
        for (int k = 0; k < 96 && ram(b); ++k, b = ld32(b + 4u))
            if (ram(ld32(b + 0xE4u)) && ld32(ld32(b + 0xE4u) + 12u) == static_cast<std::uint32_t>(look.bone)) {
                const float a = std::atan2(-word_float(ld32(b + 0x30u)), -word_float(ld32(b + 0x38u))) + look.turn * 0.0174533f;
                const float at[3] = {word_float(ld32(b + 0x40u)), word_float(ld32(b + 0x44u)) - 0.10f, word_float(ld32(b + 0x48u))};
                for (int k2 = 0; k2 < 3; ++k2) {
                    const float n = k2 == 0 ? std::sin(a) : k2 == 2 ? std::cos(a) : 0.0f;
                    st32(cam + 0x160u + 4u * k2, float_word(at[k2] + n * look.far)), st32(cam + 0x1B0u + 4u * k2, float_word(-n));
                }
                return;
            }
    }
    if (!g_fly_on.load(std::memory_order_relaxed)) {
        g_fly_off[0] = g_fly_off[1] = g_fly_off[2] = g_fly_yaw = g_fly_pitch = 0.0f;
        g_fly_frame = 0;
        return;
    }
    const std::uint64_t now = frame_count();
    const float dt = g_fly_frame ? std::min(6.0f, static_cast<float>(now - g_fly_frame)) / 60.0f : 0.0f;
    g_fly_frame = now;
    for (std::uint32_t k = 0; k < 3; ++k) before[k] = ld32(cam + 0x160u + 4u * k), before[3 + k] = ld32(cam + 0x1B0u + 4u * k);
    float dx = word_float(before[3]), dy = word_float(before[4]), dz = word_float(before[5]);
    const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!std::isfinite(len) || len < 1e-3f) return;
    dx /= len, dy /= len, dz /= len;
    g_fly_yaw += g_fly_in[4].load() * 1.8f * dt;     // radians a second at a full push
    g_fly_pitch = std::clamp(g_fly_pitch + g_fly_in[5].load() * 1.2f * dt, -1.3f, 1.3f);
    const float yaw = std::atan2(dx, dz) + g_fly_yaw, pitch = std::clamp(std::asin(std::clamp(dy, -1.0f, 1.0f)) + g_fly_pitch, -1.45f, 1.45f);
    const float nx = std::cos(pitch) * std::sin(yaw), ny = std::sin(pitch), nz = std::cos(pitch) * std::cos(yaw);
    const float gl = std::sqrt(nx * nx + nz * nz);
    const float fx = gl > 1e-4f ? nx / gl : 0.0f, fz = gl > 1e-4f ? nz / gl : 1.0f;   // forward on the ground
    const float speed = g_fly_in[3].load() * dt, sx = g_fly_in[0].load(), sy = -g_fly_in[1].load();
    // right is square to forward; which way is the screen's (the world-to-screen matrix's x column, as noclip)
    float rx = fz, rz = -fx;
    static const std::uint32_t matrix = [] {   // the world-to-screen matrix: PS2_NOCLIP's last field (Raw Danger 0x5FD690)
        unsigned long a = 0, b = 0, c = 0, d = 0;
        const char *v = std::getenv("PS2_NOCLIP");
        return v && std::sscanf(v, "%lx,%lx+%lx,%lx", &a, &b, &c, &d) == 4 ? static_cast<std::uint32_t>(d) : 0u;
    }();
    if (matrix && rx * word_float(ld32(matrix)) + rz * word_float(ld32(matrix + 32)) < 0.0f) rx = -rx, rz = -rz;
    g_fly_off[0] += (nx * sy + rx * sx) * speed;
    g_fly_off[1] += ny * sy * speed - g_fly_in[2].load() * speed;   // y grows downwards: R1 (rise +1) goes up
    g_fly_off[2] += (nz * sy + rz * sx) * speed;
    for (std::uint32_t k = 0; k < 3; ++k) written[k] = float_word(word_float(before[k]) + g_fly_off[k]);
    written[3] = float_word(nx), written[4] = float_word(ny), written[5] = float_word(nz);
    for (std::uint32_t k = 0; k < 6; ++k) st32(cam + (k < 3 ? 0x160u + 4u * k : 0x1B0u + 4u * (k - 3)), written[k]);
    wrote = true;
}
void first_look_call(Cpu &c) {
    c.r[3].sd[0] = static_cast<std::int32_t>(ld32(c.r[28].w[0] - 0x4990u));   // the load the call stands in for
    first_body_show();
    const std::uint32_t sp = c.r[29].w[0];
    const float pitch = word_float(ld32(sp + 0xB0u)), yaw = word_float(ld32(sp + 0xB4u));
    if (!std::isfinite(pitch) || !std::isfinite(yaw)) return;
    static float eased_pitch = 0.0f, eased_yaw = 0.0f;
    static std::uint64_t last = 0;
    const std::uint64_t now = frame_count();
    if (now - last > 10) eased_pitch = eased_yaw = 0.0f;   // a new look: no turn carried over
    last = now;
    if (g_first_ease.load(std::memory_order_relaxed)) {
        const float k = at_step_rate(0.55f);
        eased_pitch += (pitch - eased_pitch) * k, eased_yaw += (yaw - eased_yaw) * k;
        if (pitch == 0.0f && std::fabs(eased_pitch) < 1e-4f) eased_pitch = 0.0f;
        if (yaw == 0.0f && std::fabs(eased_yaw) < 1e-4f) eased_yaw = 0.0f;
    } else {
        eased_pitch = pitch, eased_yaw = yaw;
    }
    double right = 0.0, up = 0.0;
    {
        std::lock_guard lock(g_first_look_mutex);
        right = g_first_right, up = g_first_up;
        g_first_right = g_first_up = 0.0;
    }
    static const bool log = std::getenv("PS2_FIRST_LOOK_LOG") != nullptr;
    if (log && (pitch != 0.0f || yaw != 0.0f || right != 0.0 || up != 0.0))
        std::fprintf(stderr, "[first-look] frame %llu: game pitch %.5f yaw %.5f, mouse right %.5f up %.5f\n", static_cast<unsigned long long>(now), pitch, yaw, right, up);
    st32(sp + 0xB0u, float_word(eased_pitch + static_cast<float>(kFirstPitchSign * up)));
    st32(sp + 0xB4u, float_word(eased_yaw + static_cast<float>(kFirstYawSign * right)));
}
struct FirstLookSetup {
    FirstLookSetup() {
        const char *v = std::getenv("PS2_FIRST_LOOK");
        if (!v || !*v) v = "CD,17694C,48F4E0,3EC";   // Raw Danger (US): a build that has the call but was started without the launcher
        unsigned long n = 0, at = 0, p = 0, m = 0;
        if (std::sscanf(v, "%lx,%lx,%lx,%lx", &n, &at, &p, &m) != 4 || n >= kHostCalls) return;
        g_first_look = {true, static_cast<std::uint32_t>(n), static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(p), static_cast<std::uint32_t>(m)};
        register_host_call(g_first_look.call, &first_look_call);
    }
};
FirstLookSetup g_first_look_setup;
}  // namespace
bool first_look_available() {
    return g_first_look.set && ld32(g_first_look.at) == (0x0C000000u | (((kHostCallBase + 4u * g_first_look.call) >> 2) & 0x03FFFFFFu));
}
bool first_view_available() { return g_first_look.set; }
// v0.10.32: the first-person view is on (the active camera block's mode is 1), with or without [First-person look] in the build
bool follow_camera_now() {
    const std::uint32_t cam = ld32(0x48F4E0u);
    const std::uint32_t block = cam >= 0x100000u && cam < 0x2000000u ? cam : 0x5FD7D0u;   // (the pointer is 0 between the game's camera steps)
    return ld32(block + 0x3ECu) == 0u && ms_since_cinema_bars() > 1000;
}
void set_walk_view(bool on) { g_walk_want = on; }
bool walk_view_now() { return g_walk_view.load(std::memory_order_relaxed); }
bool first_view_now() { return walk_view_now() || game_first_view(); }
namespace {
std::mutex g_seen_lock;
float g_seen_view[6] = {};
std::uint64_t g_seen_at = 0;
void view_seen() {   // (the game's thread, at the end of the camera's step)
    const std::uint32_t cam = ld32(0x48F4E0u), id = ld32(0x48F3E4u), ch = id < 235u ? ld32(0x5EAC80u + 4u * id) : 0u;
    if (cam < 0x100000u || cam >= 0x2000000u || ch < 0x100000u || ch >= 0x2000000u) return;
    std::lock_guard<std::mutex> hold(g_seen_lock);
    for (std::uint32_t k = 0; k < 3; ++k) g_seen_view[k] = word_float(ld32(cam + 0x1B0u + 4u * k)), g_seen_view[3 + k] = word_float(ld32(ch + 0x40u + 4u * k));
    g_seen_at = frame_count();
}
}  // namespace
void view_seen_now() { view_seen(); }
bool camera_view(float dir[3], float hero[3]) {
    std::lock_guard<std::mutex> hold(g_seen_lock);
    if (!g_seen_at || frame_count() > g_seen_at + 30u) return false;
    for (int k = 0; k < 3; ++k) dir[k] = g_seen_view[k], hero[k] = g_seen_view[3 + k];
    return true;
}
bool game_first_view() {
    if (!g_first_look.set) return false;
    const std::uint32_t cam = ld32(g_first_look.pointer);
    return cam >= 0x100000u && cam < 0x2000000u && ld32(cam + g_first_look.mode) == 1u;
}
bool first_look_active() {
    if (!first_look_available()) return false;
    const std::uint32_t cam = ld32(g_first_look.pointer);
    return cam >= 0x100000u && cam < 0x2000000u && ld32(cam + g_first_look.mode) == 1u;
}
void add_first_look(double right, double up) {
    std::lock_guard lock(g_first_look_mutex);
    g_first_right = std::clamp(g_first_right + right, -1.5, 1.5);
    g_first_up = std::clamp(g_first_up + up, -1.0, 1.0);
}
void set_first_look_ease(bool on) { g_first_ease = on; }
void set_first_person_body(bool on) { g_first_body = on; }
bool first_person_body_on() { return g_first_body.load(std::memory_order_relaxed); }

// rawdanger-recomp: the follow camera everywhere. Raw Danger keeps one camera block per camera mode (0x5FD7D0 + mode * 0x490, the
// active one's address at POINTER, its mode at +MODE) and switches between them in one function (SETMODE, 0x17F610: a0 the mode,
// f12 the blend); the places that show the scene from a fixed spot use mode 10, set from the map's data, and so do the cutscenes'
// shots. PS2_FREE_CAMERA="CALL,AT,RUN,SETMODE,POINTER,MODE,FIXED,WHEN=VALUE" (hex): the pnach section [Free camera everywhere] makes
// the call that runs the active camera each frame (AT, "jal RUN" with a nop after it) a call to the host, which runs RUN itself;
// before it, with the setting on, while the game is playing (the word WHEN holds VALUE) and the active camera is FIXED, and no
// cutscene bars were drawn for a second (the cutscenes keep their shots), it switches to the follow camera (mode 0) the way the
// game does. Off by default.
namespace {
struct FreeCamera {
    bool set = false;
    std::uint32_t call = 0, at = 0, run = 0, setmode = 0, pointer = 0, mode = 0, fixed = 0, when = 0, when_value = 0;
    std::uint32_t also = 8;   // v0.10.59: a second fixed kind (PS2_FREE_CAMERA_ALSO, 0 none): Raw Danger's rooms seen from a corner are mode 8
    bool fixed_mode(std::uint32_t m) const { return m == fixed || (also && m == also); }
};
FreeCamera g_free_camera;
std::atomic<std::uint32_t> g_left_mode{0};   // v0.10.59: the fixed kind left (put back when the setting goes off)
std::atomic<bool> g_free_camera_on{false};
// v0.10.13: the switch itself, before the camera's step. The call at AT (0x17C9B0) only runs while the camera blends from one
// mode to another (0x17C960 leaves at once unless +0x400 is 1): a place already on a fixed camera, a loaded state or the scene the
// game starts in, never blended, so "Fixed cameras: OFF" did nothing there (a recording in scene 21 stayed on mode 10 for minutes).
// The check now also runs from the camera's step every step (the call at 0x17DC88, camera_frame_call), and from the blend as before.
// v0.10.34: the fixed camera this switch left (its mode), so that turning Fixed cameras back on returns to it at once instead of
// at the next place's camera (a recording: "fixed cameras not working" after switching them on). Forgotten when the game blends
// to another camera itself (free_camera_call runs during its blends) or another camera mode takes over.
std::atomic<bool> g_left_fixed{false};
void free_camera_check(Cpu &c) {
    if (g_free_camera.set && g_left_fixed.load(std::memory_order_relaxed) && !g_free_camera_on.load(std::memory_order_relaxed) &&
        ld32(g_free_camera.when) == g_free_camera.when_value) {
        const std::uint32_t cam = ld32(g_free_camera.pointer);
        g_left_fixed = false;
        if (cam >= 0x100000u && cam < 0x2000000u && ld32(cam + g_free_camera.mode) == 0u) {   // (a scene's bars too: its shot was this one)
            std::fprintf(stderr, "[camera] Fixed cameras on: back to the fixed camera of this place\n");
            const std::uint32_t back = c.r[31].w[0];
            const std::uint64_t a0 = c.r[4].sd[0];
            const float f12 = c.f[12];
            c.r[4].sd[0] = static_cast<std::int64_t>(g_left_mode.load(std::memory_order_relaxed) ? g_left_mode.load(std::memory_order_relaxed) : g_free_camera.fixed);
            c.f[12] = 0;
            call(c, g_free_camera.setmode, 1);
            if (guest_unwound(c)) return;
            c.r[4].sd[0] = static_cast<std::int64_t>(a0);
            c.f[12] = f12;
            c.r[31].sd[0] = static_cast<std::int32_t>(back);
        }
        return;
    }
    if (!g_free_camera.set || !g_free_camera_on.load(std::memory_order_relaxed) || ld32(g_free_camera.when) != g_free_camera.when_value) return;
    const std::uint32_t cam = ld32(g_free_camera.pointer);
    if (cam >= 0x100000u && cam < 0x2000000u && g_left_fixed.load(std::memory_order_relaxed)) {
        const std::uint32_t m = ld32(cam + g_free_camera.mode);
        if (m != 0u && !g_free_camera.fixed_mode(m)) g_left_fixed = false;   // another camera since (first person, the car): the one left is old
    }
    // (v0.10.59, a recording: "fixed cameras option to disable fixed cameras is not working": in the rooms seen from a corner the
    // camera is mode 8, not the fixed one (10) the switch looked for; both are left now)
    if (cam < 0x100000u || cam >= 0x2000000u || !g_free_camera.fixed_mode(ld32(cam + g_free_camera.mode))) return;
    const std::uint32_t leaving = ld32(cam + g_free_camera.mode);
    const std::int64_t bars = ms_since_cinema_bars();
    if (bars <= 1000) {   // said why a fixed camera stays (a few times), for reports
        static std::uint32_t kept = 0;
        if (kept < 4) ++kept, std::fprintf(stderr, "[camera] a fixed camera kept: black bars across the screen were drawn %lld ms ago (a cutscene)\n", static_cast<long long>(bars));
        return;
    }
    static std::uint32_t told = 0;
    if (told < 4) ++told, std::fprintf(stderr, "[camera] a fixed camera left for the follow camera (Fixed cameras: OFF)\n");
    const std::uint32_t back = c.r[31].w[0];
    const std::uint64_t a0 = c.r[4].sd[0];
    const float f12 = c.f[12];
    c.r[4].sd[0] = 0;
    c.f[12] = 0;
    g_left_fixed = true;
    g_left_mode = leaving;
    call(c, g_free_camera.setmode, 1);
    if (guest_unwound(c)) return;   // v0.10.32: the game switched threads inside it (see guest_unwound)
    c.r[4].sd[0] = static_cast<std::int64_t>(a0);
    c.f[12] = f12;
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
}
void free_camera_call(Cpu &c) {
    const std::uint32_t back = c.r[31].w[0];
    free_camera_check(c);
    if (guest_unwound(c)) return;
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
    call(c, g_free_camera.run, 1);
    if (guest_unwound(c)) return;
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
}
// v0.10.4: the camera's frame. During play the game makes the camera once a step in 0x17DC80: its first call (at 0x17DC88) is the
// camera's step (0x17D210), which leaves the direction it looks in at +0x1B0 (a unit vector, y pointing down); the view matrix is
// then made from that direction. PS2_CAMERA_FRAME="CALL,AT,STEP,POINTER,MODE" (hex): the pnach section [Orbit camera] makes the
// call at AT a call to the host, which runs STEP and then, with the orbit's lift (looking up), tilts that direction up. Only the
// follow camera (mode 0) and with no cutscene bars for a second; anything else ends the lift. (v0.10.0 raised the point looked at
// instead, +0x310, after the step: too late, the direction was already made from it.)
int hero_limbs_world(float *out);   // v0.10.5 (frame generation): the hero's limbs, below
void all_bones_world(std::vector<float> &out);   // v0.10.6 (frame generation): every character's bones, below
struct CameraFrame { bool set = false; std::uint32_t call = 0, at = 0, step = 0, pointer = 0, mode = 0, matrix = 0; };
CameraFrame g_camera_frame;
// rawdanger-recomp v0.10.28: a message of the engine's own in the game's message window (docs/UI.md). Raw Danger's window
// (0x629720: the list of windows; the one at 0x629740) types lines from a ring of 32 slots; a map script queues one with
// 0x1D0E30(window id, record, mode, a3, t0) and closes the window with 0x1D0940(id). A record is 8 words: the flags (byte 0 the
// speaker, 0xFF none; byte 2 the kind, 0 said), the text, the voice name, voiced, a number, three zeros. The engine writes one
// in memory nothing uses (0xF0000 on: the program starts at 0x100000) and queues it from the camera's step (host call 203, every
// frame while playing) when the window is idle, then closes it when the line has been shown.
// PS2_GAME_MESSAGE="QUEUE,CLOSE,WINDOWS,AREA" (hex; Raw Danger US's by default). Text: ASCII, '\n' starts a line. Closed when the
// player presses Cross on it (the window's own wait) or after a reading time (2 s and 1/20 s a letter, 8 s at most).
namespace pause_rows {   // v0.10.28: the rows of the game's pause box (pnach [Pause menu: PC rows]; host/window.cpp takes Cross on them)
constexpr std::uint32_t kList[1] = {0xF4040u}, kOriginal[1] = {0x3A86B0u};   // (the tutorial's box, 0x3A86D0, stays as it is)
constexpr std::uint32_t kRecords = 0xF4100u, kTexts = 0xF4300u;
constexpr std::uint32_t kCounts[1] = {0x48BFF4u}, kObject = 0x48F504u, kPatched = 0x182AC0u, kPatchedWord = 0x24C64040u;
struct Row { const char *text, *help; };
// (v0.10.40: short, the box's help line shows about 30 letters; F1 is the window's own menu now)
constexpr Row kRows[] = {{"SETTINGS", "Picture, sound and options."},
                         {"CONTROLS", "Keys and controller buttons."},
                         {"DEBUG", "Test switches and logs."},
                         {"QUIT TO DESKTOP", "Close the game (saves stay)."}};   // v0.10.42: Cross twice (host/window.cpp)
std::atomic<bool> g_quit_armed{false};   // v0.10.42: the first Cross on QUIT TO DESKTOP: its row asks again
// v0.10.42: QUIT TO DESKTOP only in a build whose EXIT check is on the sixth row (0x183454 "addiu v1, zero, 5"); an older build keeps
// its three PC rows and EXIT fifth
int pc_rows() { return ld32(0x183454u) == 0x24030005u ? static_cast<int>(std::size(kRows)) : 3; }
// the pnach section is in the program (its word in memory: the program is loaded patched)
bool on() { return ld32(kPatched) == kPatchedWord; }

// v0.10.36: the box's pages. With the section's newer words in the program (pages_patched) the box reads its frame, its rows' place
// and its text sizes from words at 0x7E40 (geometry() writes the game's own values there, or a page's); a page is the PC settings'
// current page (host/window.cpp, quickmenu::Menu::lines), its rows and help lines written as the box's own records, its title over
// the box's PAUSE (the title record's text pointer, 0x3D9F84, put back when the page closes). The box's cursor is set from the page.
constexpr std::uint32_t kVars = 0x7E40u, kTitleText = 0x3D9F84u;
constexpr std::uint32_t kPageList = 0xF4040u /* the box's list (the section's words point the box there) */, kPageRecords = 0xF4900u, kPageTitle = 0xF4BC0u, kPageTexts = 0xF4C00u, kPageTextsEnd = 0xF6000u;
constexpr int kPageRows = 7;
bool pages_patched() { return ld32(0x182974u) == 0x8C047E40u; }
std::mutex g_page_lock;
struct Page {
    bool on = false;
    std::string title;
    std::vector<std::string> text, help;
    int cursor = 0;
} g_page;
std::uint32_t g_title_was = 0;   // the PAUSE record's own text pointer while a page shows (0: not moved)
// the box's frame (x, y, width, height: the inside; the game draws its border about 15 pixels round it), the rows' column and
// first line (text cells), the title's line, the glyph and advance of the title and rows, and of the help line
// (and the cursor's x: its line is the game's own, (cursor + 13) * 18, so a page keeps the first line 13 and 18 pixels a line)
struct Geometry { std::uint32_t x, y, w, h, column, first, glyph_w, glyph_h, step_x, step_y, help_glyph, help_step_x, help_step_y, title_y, cursor_x; };
// (v0.10.42: six rows, CONTINUE to EXIT with QUIT TO DESKTOP: 18 pixels taller, and wide enough for its 15 letters (16 pixels a
// letter: the box from x 176 to 464, the rows from 192, the cursor at the box's left as before); it was 0x82 x 0x74 at x 256)
constexpr Geometry kGame = {0xB0, 0xC6, 0x120, 0x86, 0xC, 0xD, 0xE, 0x12, 0x10, 0x12, 0x14, 0x14, 0x16, 0xC6, 0xB0};
void put_geometry(const Geometry &g) {
    const std::uint32_t words[] = {g.x, g.y, g.w, g.h, g.column, g.first, g.glyph_w, g.glyph_h, g.step_x, g.step_y, g.help_glyph, g.help_step_x, g.help_step_y, g.title_y, g.cursor_x};
    for (std::size_t i = 0; i < std::size(words); ++i)
        if (ld32(kVars + 4u * i) != words[i]) st32(kVars + 4u * i, words[i]);
}
// the box's font has the printable ASCII letters: anything else becomes a space or its nearest letter, and a line longer than the
// box takes is cut with ".."
std::string box_text(const std::string &s, std::size_t most) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(s[i]);
        if (ch >= 0x20 && ch < 0x7F) out += static_cast<char>(ch);
        else if (ch >= 0xC0) {   // a UTF-8 letter: its lead byte stands for a space, its continuation bytes are dropped
            out += ' ';
        }
    }
    if (out.size() > most) {
        std::size_t cut = out.rfind(' ', most - 2);
        if (cut == std::string::npos || cut < most / 2) cut = most - 2;
        out = out.substr(0, cut) + "..";
    }
    return out;
}
bool write_page() {
    std::lock_guard<std::mutex> hold(g_page_lock);
    if (!g_page.on || g_page.text.empty()) return false;
    const Page &p = g_page;
    const int n = std::min(static_cast<int>(p.text.size()), kPageRows);
    // the rows' size: 12 x 17 glyphs, 12 pixels a letter cell, 18 a line (the game's own: 14 x 18, 16, 18); the font is narrower than
    // its cells (about 9 pixels a letter at 12), so the box is sized by that
    // v0.10.40: the letters nearer the box's own (14 x 18, a cell of 13; they were 12 x 17 in 12, and looked small beside PAUSE)
    constexpr int kStepX = 13, kStepY = 18, kFirst = 13, kMostLetters = 44, kHelpLetters = 52;
    constexpr float kLetterW = 10.0f;
    std::size_t longest = box_text(p.title, kMostLetters).size();
    std::vector<std::string> rows(static_cast<std::size_t>(n)), helps(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        rows[static_cast<std::size_t>(i)] = box_text(p.text[static_cast<std::size_t>(i)], kMostLetters);
        helps[static_cast<std::size_t>(i)] = box_text(i < static_cast<int>(p.help.size()) ? p.help[static_cast<std::size_t>(i)] : "", kHelpLetters);
        longest = std::max(longest, rows[static_cast<std::size_t>(i)].size());
    }
    const int text_w = static_cast<int>(static_cast<float>(longest) * kLetterW) + 8;
    const int column = std::max(2, (640 - text_w) / 2 / kStepX);
    const int left = column * kStepX - 4, width = std::max(text_w + 8, 130);
    const int top = kFirst * kStepY - 30, bottom = (kFirst + n) * kStepY;
    put_geometry({static_cast<std::uint32_t>(left), static_cast<std::uint32_t>(top), static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(bottom - top + 2),
                  static_cast<std::uint32_t>(column), kFirst, 14, 18, kStepX, kStepY, 12, 11, 16, static_cast<std::uint32_t>(top), static_cast<std::uint32_t>(column * kStepX - 16)});
    // the texts, the records (the game's form: flags, text, voice, voiced, number, three zeros) and the list
    std::uint32_t text = kPageTexts;
    const auto put = [&](const std::string &s) {
        const std::uint32_t at = text;
        for (char ch : s) if (text < kPageTextsEnd - 1) st8(text++, static_cast<std::uint8_t>(ch));
        st8(text++, 0);
        text = (text + 3u) & ~3u;
        return at;
    };
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < 2; ++k) {
            const std::uint32_t rec = kPageRecords + static_cast<std::uint32_t>(i * 2 + k) * 0x20u;
            st32(rec, 0x0100FFFFu);
            st32(rec + 4, put(k ? helps[static_cast<std::size_t>(i)] : rows[static_cast<std::size_t>(i)]));
            for (std::uint32_t o = 8; o < 0x20; o += 4) st32(rec + o, o == 0x10 ? 0xFFFFFFFFu : 0u);
            st32(kPageList + 8u * static_cast<std::uint32_t>(i) + 4u * static_cast<std::uint32_t>(k), rec);
        }
    // the title
    {
        const std::string t = box_text(p.title, kMostLetters);
        std::uint32_t at = kPageTitle;
        for (char ch : t) st8(at++, static_cast<std::uint8_t>(ch));
        st8(at, 0);
        if (!g_title_was) g_title_was = ld32(kTitleText);
        if (ld32(kTitleText) != kPageTitle) st32(kTitleText, kPageTitle);
    }
    for (std::uint32_t c : kCounts) st32(c, static_cast<std::uint32_t>(n));
    const std::uint32_t box = ld32(kObject);
    if (box >= 0x100000u && box < 0x2000000u) st32(box + 0x84, static_cast<std::uint32_t>(std::clamp(p.cursor, 0, n - 1)));
    return true;
}
bool page_list_now() { std::lock_guard<std::mutex> hold(g_page_lock); return g_page.on && !g_page.text.empty(); }


// each frame of the window while the box can show: the lists (the game's own rows copied in, they hold the help that fits the form)
void write() {
    if (!on()) return;
    if (pages_patched()) {
        if (write_page()) return;
        // v0.10.64 (a recording: "exit button is bugged"): "Do you wish to exit?" (the box's state 2, +0x8C) has a frame of its own size
        // but its Yes and No go through the same drawer as the list: with the wider list's column they stood left of the frame. The
        // game's own column and arrow while it asks
        const std::uint32_t box = ld32(kObject);
        const bool asking = box >= 0x100000u && box < 0x2000000u && ld32(box + 0x8C) == 2u;
        Geometry g = kGame;
        if (asking) g.column = 0x11, g.first = 0xD, g.cursor_x = 0x100;
        put_geometry(g);   // (also before the box first shows: the words are 0 until written)
        if (g_title_was) st32(kTitleText, g_title_was), g_title_was = 0;
    }
    static bool texts = false;
    static bool armed_was = false;
    const bool armed = g_quit_armed.load(std::memory_order_relaxed);
    if (armed != armed_was) texts = false, armed_was = armed;   // (the QUIT row's words changed: written again)
    std::uint32_t text = kTexts;
    const auto put = [&](const char *s) {
        const std::uint32_t at = text;
        for (std::uint32_t i = 0; s[i]; ++i) st8(text++, static_cast<std::uint8_t>(s[i]));
        st8(text++, 0);
        text = (text + 3u) & ~3u;
        return at;
    };
    const int rows = pc_rows(), kCount = 2 + rows;
    for (int r = 0; r < rows; ++r) {
        for (int k = 0; k < 2; ++k) {   // a record: flags, text, voice, voiced, number, three zeros (the game's own form)
            const std::uint32_t rec = kRecords + static_cast<std::uint32_t>(r * 2 + k) * 0x20u;
            const bool asking = armed && r == 3;
            const std::uint32_t t = put(k ? (asking ? "Cross again to close the game." : kRows[r].help) : (asking ? "QUIT? CROSS AGAIN" : kRows[r].text));
            if (texts) continue;
            st32(rec, 0x0100FFFFu);
            st32(rec + 4, t);
            for (std::uint32_t o = 8; o < 0x20; o += 4) st32(rec + o, o == 0x10 ? 0xFFFFFFFFu : 0u);
        }
    }
    texts = true;
    for (int f = 0; f < 1; ++f) {
        const std::uint32_t list = kList[f], orig = kOriginal[f];
        st32(list + 0, ld32(orig + 0));   // CONTINUE
        st32(list + 4, ld32(orig + 4));
        for (int r = 0; r < rows; ++r) {
            st32(list + 8 + 8u * r, kRecords + static_cast<std::uint32_t>(r * 2) * 0x20u);
            st32(list + 12 + 8u * r, kRecords + static_cast<std::uint32_t>(r * 2 + 1) * 0x20u);
        }
        st32(list + 8u * (kCount - 1), ld32(orig + 8));   // EXIT
        st32(list + 8u * (kCount - 1) + 4, ld32(orig + 12));
    }
    for (std::uint32_t c : kCounts)
        if (ld32(c) != static_cast<std::uint32_t>(kCount)) st32(c, static_cast<std::uint32_t>(kCount));
}
}  // namespace pause_rows

// rawdanger-recomp v0.10.28: the game's own text drawing (docs/UI.md), called from the engine on the game's thread. Raw Danger US:
// 0x3304C0(font 0-9), 0x330060(w, h) the glyph size, 0x330020(w, h) the advance, 0x3300F0(r, g, b, a) the colour (0-255), 0x3304A0
// the opacity, 0x3304B0 a layer (the Options screen's sprites cover this pass: the window draws its words there), 0x330AF0(n, x, y, w, h) the clip, 0x330460(x, y) the place (640 x 448), 0x32FB20(text) its width,
// 0x32FE70(text) draws it, 0x330530() ends the batch. The text must be in the game's memory: written in the engine's area first.
namespace gtext {
std::uint32_t call5(Cpu &c, std::uint32_t fn, std::uint32_t a0 = 0, std::uint32_t a1 = 0, std::uint32_t a2 = 0, std::uint32_t a3 = 0, std::uint32_t t0 = 0) {
    if (guest_unwound(c)) return 0;   // v0.10.32: an earlier call switched threads: nothing more runs here (see guest_unwound)
    Reg128 keep[8];
    for (int i = 0; i < 8; ++i) keep[i] = c.r[2 + i];
    const std::uint32_t back = c.r[31].w[0];
    c.r[4].sd[0] = static_cast<std::int32_t>(a0), c.r[5].sd[0] = static_cast<std::int32_t>(a1), c.r[6].sd[0] = static_cast<std::int32_t>(a2);
    c.r[7].sd[0] = static_cast<std::int32_t>(a3), c.r[8].sd[0] = static_cast<std::int32_t>(t0);
    call(c, fn, 1);
    if (guest_unwound(c)) return 0;
    const std::uint32_t v0 = c.r[2].w[0];
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
    for (int i = 0; i < 8; ++i) c.r[2 + i] = keep[i];
    return v0;
}
constexpr std::uint32_t kArea = 0xF6000u;   // texts written here for the game to read (4 KB)
std::uint32_t g_used = 0;
std::uint32_t put(const std::string &s) {
    if (g_used + s.size() + 1 > 0x1000u) g_used = 0;
    const std::uint32_t at = kArea + g_used;
    for (std::size_t i = 0; i < s.size(); ++i) st8(at + static_cast<std::uint32_t>(i), static_cast<std::uint8_t>(s[i]));
    st8(at + static_cast<std::uint32_t>(s.size()), 0);
    g_used += static_cast<std::uint32_t>((s.size() + 4) & ~3u);
    return at;
}
// PS2_TEXT_TEST=1: a line drawn with the game's text every frame (to see the calls work)
void test(Cpu &c) {
    static const bool on = std::getenv("PS2_TEXT_TEST") != nullptr;
    if (!on) return;
    g_used = 0;
    const std::uint32_t t = put("ENGINE TEXT IN THE GAME'S OWN FONT");
    call5(c, 0x3304C0u, 5);
    call5(c, 0x3304B0u, 1);
    call5(c, 0x330AF0u, 5, 0, 0, 0x280, 0x1F8);
    call5(c, 0x330060u, 0xE, 0x12);
    call5(c, 0x330020u, 0x10, 0x12);
    call5(c, 0x3304A0u, 0x80);
    call5(c, 0x3300F0u, 0xFF, 0xE0, 0x40, 0x80);
    call5(c, 0x330460u, 40, 40);
    call5(c, 0x32FE70u, t);
    call5(c, 0x330530u);
}
// the engine's text layer: host call 206 in place of the scene step's call of the pause box (pnach [Engine text layer]):
// PS2_TEXT_LAYER="CALL,AT,ORIGINAL" (hex; Raw Danger US's by default)
struct LayerSetup { bool set = false; std::uint32_t call = 0xCE, at = 0x11E408, original = 0x182370; } g_layer;
std::vector<void (*)(Cpu &)> g_painters;   // what draws in it (the HUD, ...), in order
std::mutex g_lines_lock;
std::map<int, std::vector<LayerText>> g_lines;
void draw_lines(Cpu &c) {
    std::map<int, std::vector<LayerText>> lines;
    {
        std::lock_guard<std::mutex> hold(g_lines_lock);
        lines = g_lines;
    }
    if (lines.empty()) return;
    int font = -1;
    call5(c, 0x3304B0u, 1);
    call5(c, 0x330AF0u, 5, 0, 0, 0x280, 0x1F8);
    call5(c, 0x3304A0u, 0x80);
    for (const auto &[channel, list] : lines)
        for (const LayerText &l : list) {
            if (l.text.empty()) continue;
            if (l.font != font) {
                font = l.font;
                call5(c, 0x3304C0u, static_cast<std::uint32_t>(font));
                call5(c, 0x330060u, 0xE, 0x12);
                call5(c, 0x330020u, 0x10, 0x12);
            }
            const std::uint32_t t = put(l.text);
            int x = l.x;
            if (l.align) {
                const int w = static_cast<int>(call5(c, 0x32FB20u, t));
                x -= l.align == 1 ? w / 2 : w;
            }
            call5(c, 0x3300F0u, l.rgba >> 24, (l.rgba >> 16) & 0xFFu, (l.rgba >> 8) & 0xFFu, l.rgba & 0xFFu);
            call5(c, 0x330460u, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(l.y));
            call5(c, 0x32FE70u, t);
        }
    call5(c, 0x330530u);
}
// v0.10.74: the view for depth of field and motion blur (ps2/video.hpp set_post_view), once a step, after the camera's: the
// world-to-screen matrix (0x5FD690) of this step and the last one, and where the hero stands in the picture
bool invert_view(const float *m, double *out) {
    double a[4][8];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 8; ++j) a[i][j] = j < 4 ? m[i * 4 + j] : (j - 4 == i ? 1.0 : 0.0);
    for (int c = 0; c < 4; ++c) {
        int p = c;
        for (int r = c + 1; r < 4; ++r) if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
        if (std::fabs(a[p][c]) < 1e-12) return false;
        if (p != c) for (int j = 0; j < 8; ++j) std::swap(a[p][j], a[c][j]);
        const double d = a[c][c];
        for (int j = 0; j < 8; ++j) a[c][j] /= d;
        for (int r = 0; r < 4; ++r) {
            if (r == c) continue;
            const double f = a[r][c];
            if (f != 0.0) for (int j = 0; j < 8; ++j) a[r][j] -= f * a[c][j];
        }
    }
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) out[i * 4 + j] = a[i][j + 4];
    return true;
}
void post_view_step() {
    if (!post_effect(1) && !post_effect(2) && ambient_occlusion() <= 0) return;
    const std::uint32_t matrix = g_camera_frame.matrix;
    if (!matrix) return;
    static float last[16] = {};
    static std::uint64_t last_frame = 0;
    float m[16], back[16] = {}, hero[5] = {};
    for (int i = 0; i < 16; ++i) m[i] = word_float(ld32(matrix + 4u * static_cast<std::uint32_t>(i)));
    const std::uint64_t now = frame_count();
    double inv[16];
    const bool can = invert_view(m, inv);
    for (int i = 0; i < 4; ++i) back[i * 5] = 1.0f;   // (no move)
    if (can && now > last_frame && now - last_frame < 12) {
        double d[16], moved = 0.0;
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) {
                d[r * 4 + c] = 0.0;
                for (int k = 0; k < 4; ++k) d[r * 4 + c] += inv[r * 4 + k] * last[k * 4 + c];
            }
        // how far the picture's middle went, 8 metres away: more than a third of the picture is a cut, not a turn
        const double at[4] = {2048.0, 2048.0, 16384.0, 1.0};
        double h[4] = {};
        for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r) h[c] += at[r] * d[r * 4 + c];
        moved = std::fabs(h[3]) > 1e-12 ? std::hypot(h[0] / h[3] - at[0], h[1] / h[3] - at[1]) : 1e9;
        if (std::isfinite(moved) && moved < 210.0) for (int i = 0; i < 16; ++i) back[i] = static_cast<float>(d[i]);
    }
    const float seconds = last_frame && now > last_frame ? static_cast<float>(std::min<std::uint64_t>(now - last_frame, 6)) / (g_options.pal ? 50.0f : 60.0f) : 1.0f / 30.0f;
    std::memcpy(last, m, sizeof last), last_frame = now;
    const std::uint32_t id = ld32(kFirstBodyPlayer), ch = id < 8u ? ld32(kFirstBodyTable + 4u * id) : 0u;
    if (!first_view_now() && ch >= 0x100000u && ch < 0x2000000u) {
        const float w[2][3] = {{word_float(ld32(ch + 0x40u)), word_float(ld32(ch + 0x44u)) - 0.9f, word_float(ld32(ch + 0x48u))}, {0, 0, 0}};
        float h[2][4];
        for (int p = 0; p < 2; ++p)
            for (int c = 0; c < 4; ++c) h[p][c] = w[0][0] * m[c] + (w[0][1] + (p ? 1.0f : 0.0f)) * m[4 + c] + w[0][2] * m[8 + c] + m[12 + c];
        if (h[0][3] > 1e-4f && h[1][3] > 1e-4f) {
            const float z = h[0][2] / h[0][3], metre = std::hypot(h[1][0] / h[1][3] - h[0][0] / h[0][3], h[1][1] / h[1][3] - h[0][1] / h[0][3]);
            hero[0] = h[0][0] / h[0][3], hero[1] = h[0][1] / h[0][3], hero[2] = z > 64.0f ? 131072.0f / z : 0.0f;
            const float across = std::max(metre, 131072.0f / std::max(z, 64.0f) > 0.0f ? std::min(600.0f, 320.0f / std::max(hero[2], 0.5f)) : 0.0f);
            hero[3] = across * 0.9f, hero[4] = across * 1.25f;
        }
    }
    float horizon = 0.0f;   // (a point infinitely far along the ground, where the camera looks)
    if (const std::uint32_t cam = ld32(g_camera_frame.pointer); cam >= 0x100000u && cam < 0x2000000u) {
        const float dx = word_float(ld32(cam + 0x1B0u)), dz = word_float(ld32(cam + 0x1B8u)), hw = dx * m[3] + dz * m[11];
        if (std::fabs(hw) > 1e-6f) horizon = (dx * m[1] + dz * m[9]) / hw;
        if (!std::isfinite(horizon)) horizon = 0.0f;
    }
    static const bool log = std::getenv("PS2_POST_LOG") != nullptr;
    if (log) std::fprintf(stderr, "[post] view of frame %llu: hero at %.0f %.0f, %.2f m, %.0f x %.0f, step %.4f s, horizon %.0f\n", static_cast<unsigned long long>(now), hero[0], hero[1], hero[2], hero[3], hero[4], seconds, horizon);
    set_post_view(back, hero, seconds, horizon);
}
void layer_call(Cpu &c) {
    const std::uint32_t back = c.r[31].w[0];
    // v0.10.29: the pause box's PC rows written here too, before the box runs: they were written only from the follow camera's step
    // (host call of [Orbit camera]), which does not run in every place (a new game's first scenes, fixed cameras): there the box had
    // the patched list unwritten, no PC rows, and EXIT (checked on the last row) did nothing
    post_view_step();     // v0.10.74
    if (static const bool log = std::getenv("PS2_CAMERA_LOG") != nullptr; log && frame_count() % 15 == 0) {   // v0.10.74: the view's kind (17 driving), place and way
        const std::uint32_t cam = ld32(0x48F4E0u), id = ld32(0x48F3E4u), ch = id < 8u ? ld32(0x5EAC80u + 4u * id) : 0u;
        const auto f = [](std::uint32_t a) { return static_cast<double>(word_float(ld32(a))); };
        if (cam >= 0x100000u && cam < 0x2000000u && ch >= 0x100000u && ch < 0x2000000u)
{
            float vm[16]; double vi[16];
            for (int k = 0; k < 16; ++k) vm[k] = word_float(ld32(g_camera_frame.matrix + 4u * static_cast<std::uint32_t>(k)));
            if (invert_view(vm, vi)) std::fprintf(stderr, "[view] the picture's own eye %.2f %.2f %.2f; +90 %.2f %.2f %.2f +D0 %.2f %.2f %.2f, kind %u %u\n", vi[8] / vi[11], vi[9] / vi[11], vi[10] / vi[11], f(cam + 0x90u), f(cam + 0x94u), f(cam + 0x98u), f(cam + 0xD0u), f(cam + 0xD4u), f(cam + 0xD8u), ld32(cam + 0x400u), ld32(cam + 0x3F0u));
            std::fprintf(stderr, "[view] frame %llu: camera %X mode %u at %.2f %.2f %.2f way %.2f %.2f %.2f; hero %.2f %.2f %.2f facing %.2f %.2f fade %.2f\n", static_cast<unsigned long long>(frame_count()), cam, ld32(cam + 0x3ECu),
                         f(cam + 0x160u), f(cam + 0x164u), f(cam + 0x168u), f(cam + 0x1B0u), f(cam + 0x1B4u), f(cam + 0x1B8u), f(ch + 0x40u), f(ch + 0x44u), f(ch + 0x48u), f(ch + 0x70u), f(ch + 0x78u), f(ch + 0x10Cu));
            }
    }
    car_people();
    walk_view_before();   // v0.10.74: after the picture, before the player's step (which runs the follow camera from its last place)
    pause_rows::write();
    call(c, g_layer.original, 1);
    if (guest_unwound(c)) return;   // v0.10.32: the box's code switched threads (a crash: see guest_unwound)
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
    g_used = 0;
    test(c);
    draw_lines(c);
    for (auto *p : g_painters) p(c);
    if (guest_unwound(c)) return;
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
}
struct LayerInstall {
    LayerInstall() {
        if (const char *v = std::getenv("PS2_TEXT_LAYER"); v && *v) {
            unsigned long n = 0, at = 0, original = 0;
            if (std::sscanf(v, "%lx,%lx,%lx", &n, &at, &original) != 3 || n >= kHostCalls) return;
            g_layer.call = static_cast<std::uint32_t>(n), g_layer.at = static_cast<std::uint32_t>(at), g_layer.original = static_cast<std::uint32_t>(original);
        }
        g_layer.set = true;
        register_host_call(g_layer.call, &layer_call);
    }
} g_layer_install;
}  // namespace gtext

namespace gmsg {
void test_at_frame();
struct Setup { std::uint32_t queue = 0x1D0E30, close = 0x1D0940, windows = 0x629720, area = 0xF0000, wait_step = 0x1D2230, next_step = 0x1D2EA0; };
Setup g_setup = [] {
    Setup s;
    if (const char *v = std::getenv("PS2_GAME_MESSAGE"); v && *v) {
        unsigned long q = 0, c = 0, w = 0, a = 0;
        if (std::sscanf(v, "%lx,%lx,%lx,%lx", &q, &c, &w, &a) == 4)
            s.queue = static_cast<std::uint32_t>(q), s.close = static_cast<std::uint32_t>(c), s.windows = static_cast<std::uint32_t>(w), s.area = static_cast<std::uint32_t>(a);
    }
    return s;
}();
std::mutex g_mutex;
std::deque<std::pair<std::string, int>> g_pending;   // text, speaker (-1 none)
std::atomic<int> g_count{0};
std::uint32_t g_shown_id = 0, g_shown_seq = 0;      // the message on screen: its window and line number (0: none)
int g_shown_frames = 0, g_read_frames = 0, g_read_needed = 0;   // frames on screen, frames typed and waiting, the reading time
unsigned g_next = 0;
std::atomic<unsigned long long> g_total{0};
bool ram(std::uint32_t a) { return a >= 0x100000u && a < 0x2000000u; }

// once each game frame, on the game's thread, inside the camera's step (the registers a call may change are the game's to lose)
void step(Cpu &c) {
    const std::uint32_t w = ld32(g_setup.windows);
    if (!ram(w)) return;
    const std::uint32_t id = ld32(w + 0x10);
    const auto save = [&](Reg128 (&r)[8]) { for (int i = 0; i < 8; ++i) r[i] = c.r[2 + i]; };
    const auto restore = [&](const Reg128 (&r)[8]) { for (int i = 0; i < 8; ++i) c.r[2 + i] = r[i]; };
    if (g_shown_id) {
        // shown: the window has typed it and waits with nothing more queued (or someone else's lines came: the game's own
        // conversation took the window, leave it be)
        ++g_shown_frames;
        const bool other = id != g_shown_id || ld32(w + 0x64) > g_shown_seq + 1;
        if (other) { g_shown_id = 0; return; }
        // the window's steps (Raw Danger US): 0x1D2740 types, 0x1D2230 waits for the reader (Cross), 0x1D2EA0 waits for the next line
        const std::uint32_t at = ld32(w + 0x24);
        if (at == g_setup.wait_step) ++g_read_frames;
        const bool pressed = ld32(w + 0x74) == 0 && at == g_setup.next_step && g_shown_frames > 30;   // the player went on with Cross
        const bool read = g_read_frames > g_read_needed;
        if (!pressed && !read && g_shown_frames < 60 * 30) return;
        const bool done = pressed || read;
        Reg128 r[8];
        save(r);
        const std::uint32_t back = c.r[31].w[0];
        c.r[4].sd[0] = static_cast<std::int32_t>(id);
        call(c, g_setup.close, 1);
        if (guest_unwound(c)) { g_shown_id = 0; return; }
        c.r[31].sd[0] = static_cast<std::int32_t>(back);
        restore(r);
        std::fprintf(stderr, "[message] window %u closed after %d frames (%s)\n", id, g_shown_frames, done ? "read" : "timed out");
        g_shown_id = 0;
        return;
    }
    if (g_count.load(std::memory_order_relaxed) == 0) return;
    // the window idle: closed (state 0), nothing queued
    if (ld32(w + 0x18) != 0 || ld32(w + 0x74) != 0) return;
    std::pair<std::string, int> m;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_pending.empty()) return;
        m = std::move(g_pending.front());
        g_pending.pop_front();
        g_count.store(static_cast<int>(g_pending.size()), std::memory_order_relaxed);
    }
    const std::uint32_t slot = g_setup.area + (g_next++ % 8u) * 0x400u, text = slot + 0x40u;
    const std::size_t n = std::min<std::size_t>(m.first.size(), 0x3BF);
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char ch = static_cast<unsigned char>(m.first[i]);
        st8(text + static_cast<std::uint32_t>(i), ch == '\n' || (ch >= 32 && ch < 127) ? ch : '?');
    }
    st8(text + static_cast<std::uint32_t>(n), 0);
    const std::uint32_t speaker = m.second < 0 ? 0xFFu : static_cast<std::uint32_t>(m.second) & 0xFFu;
    st32(slot + 0x00, 0x0100FF00u | speaker);   // kind 0 (said), the 0x01 and 0xFF the game's records carry
    st32(slot + 0x04, text);
    st32(slot + 0x08, 0);                       // no voice
    st32(slot + 0x0C, 0);
    st32(slot + 0x10, 0xFFFFFFFFu);
    for (std::uint32_t k = 0x14; k < 0x20; k += 4) st32(slot + k, 0);
    Reg128 r[8];
    save(r);
    const std::uint32_t back = c.r[31].w[0];
    c.r[4].sd[0] = static_cast<std::int32_t>(id);
    c.r[5].sd[0] = static_cast<std::int32_t>(slot);
    c.r[6].sd[0] = 0;                           // mode 0, as the game's conversations
    c.r[7].sd[0] = -1;
    c.r[8].sd[0] = -1;                          // t0
    call(c, g_setup.queue, 1);
    if (guest_unwound(c)) return;
    const std::uint32_t seq = c.r[2].w[0];
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
    restore(r);
    g_shown_id = seq ? id : 0;
    g_shown_seq = seq;
    g_shown_frames = 0;
    g_read_frames = 0;
    g_read_needed = std::min(8 * 60, 2 * 60 + static_cast<int>(n) * 3);   // 2 s, and a twentieth of a second a letter, 8 s at most
    g_total.fetch_add(1, std::memory_order_relaxed);
    std::fprintf(stderr, "[message] in the game's window %u (line %u): %s\n", id, seq, m.first.c_str());
}
}  // namespace gmsg

// PS2_GAME_MESSAGE_TEST="FRAME:TEXT" (tests): queued at that frame ('|' starts a line)
void gmsg::test_at_frame() {
    // "FRAME:TEXT" or "FRAME@SPEAKER:TEXT" (a character's number: its name on the line)
    static int speaker = -1;
    static const std::pair<unsigned long long, std::string> t = [] {
        std::pair<unsigned long long, std::string> r{0, {}};
        if (const char *v = std::getenv("PS2_GAME_MESSAGE_TEST"); v && *v) {
            char *end = nullptr;
            r.first = std::strtoull(v, &end, 10);
            if (end && *end == '@') speaker = static_cast<int>(std::strtol(end + 1, &end, 10));
            if (end && *end == ':') r.second = end + 1;
            for (char &ch : r.second) if (ch == '|') ch = '\n';
        }
        return r;
    }();
    static bool done = false;
    if (done || t.second.empty() || frame_count() < t.first) return;
    done = true;
    show_game_message(t.second, speaker);
}

}  // namespace (v0.10.28: these three are public)

void set_fly_camera(bool on, float lx, float ly, float rise, float speed, float rx, float ry) {   // v0.10.33 (fly_camera)
    g_fly_on = on;
    g_fly_in[0] = lx, g_fly_in[1] = ly, g_fly_in[2] = rise, g_fly_in[3] = speed, g_fly_in[4] = rx, g_fly_in[5] = ry;
}
void set_layer_texts(int channel, std::vector<LayerText> lines) {
    std::lock_guard<std::mutex> hold(gtext::g_lines_lock);
    if (lines.empty()) gtext::g_lines.erase(channel);
    else gtext::g_lines[channel] = std::move(lines);
}
// the pnach word is in the program (loaded patched): 0x11E408 is the host call
bool text_layer_on() { return ld32(gtext::g_layer.at) == (0x0C000000u | ((kHostCallBase + 4u * gtext::g_layer.call) >> 2 & 0x3FFFFFFu)); }

void show_game_message(const std::string &text, int speaker) {
    std::lock_guard<std::mutex> lock(gmsg::g_mutex);
    if (gmsg::g_pending.size() >= 16) gmsg::g_pending.pop_front();
    gmsg::g_pending.emplace_back(text, speaker);
    gmsg::g_count.store(static_cast<int>(gmsg::g_pending.size()), std::memory_order_relaxed);
}
int game_messages_waiting() { return gmsg::g_count.load(std::memory_order_relaxed); }
unsigned long long game_messages_shown() { return gmsg::g_total.load(std::memory_order_relaxed); }

namespace {

void cull_switch_word();   // (v0.10.41, below)
void shadow_light_tilt();   // (v0.10.46, below)
void shadow_eye_tilt();
// v0.10.46 (test): the shadow light's place. Raw Danger's hero shadow is a picture of the characters seen from a light 1000 units
// straight over the hero (the light record at *(gp - 0x468C) + 0: the hero's x and z, y -1000, made by 0x1DEA50 each frame), 256 x 128
// at 0x34C0, projected onto the floor pieces under them; straight over, the picture is the body seen from above: a blob round the feet.
// The shadow pass (0x32AF10) takes the light's eye into its render block (scratchpad 0x70000EE0 + 0x1B0, 0x32B3E0) before it builds
// its casters' bones, and aims and fits its view after them, so the eye moved at the first bone moves the whole shadow consistently.
// PS2_SHADOW_TILT="dx,dz" moves it that far sideways (in units of the light's height).
// v0.10.48: while the characters' own shadows are on (Settings > Picture), the game's shadow pass is left out: its enable byte (the
// shadow block's +0x31, read by 0x32AF10 and 0x32AE70) cleared each frame, so no picture is drawn and no floor drawn again with it
void shadow_light_tilt() {
    static std::uint32_t held_block = 0;
    static std::uint8_t held = 0;
    const std::uint32_t sb = ld32(0x493E70u - 0x3AACu);
    if (!mesh_shadow_mode()) {   // (back to the game's: its byte as it was)
        if (held_block && held_block == sb && ld8(sb + 0x31u) == 0) st8(sb + 0x31u, held);
        held_block = 0;
        return;
    }
    if (sb >= 0x100000u && sb < 0x2000000u && ld8(sb + 0x31u) != 0) held = ld8(sb + 0x31u), held_block = sb, st8(sb + 0x31u, 0);
    if (static const char *v = std::getenv("PS2_SHADOW_OFF_TEST"); v && sb >= 0x100000u && sb < 0x2000000u) st32(sb + std::strtoul(v, nullptr, 16), 0);   // (tests)
}
void shadow_eye_tilt() {
    static float dx = 0.0f, dz = 0.0f;
    static bool parsed = false;
    if (!parsed) {
        parsed = true;
        if (const char *v = std::getenv("PS2_SHADOW_TILT")) std::sscanf(v, "%f,%f", &dx, &dz);
    }
    if (dx == 0.0f && dz == 0.0f) return;
    const std::uint32_t rb = ld32(0x493E70u - 0x3B44u);
    if ((rb & 0xF0000000u) != 0x70000000u) return;
    // the game's own directional shadow (0x317000, used where a place's light record asks for it): +0x200 the direction, +0x21C on,
    // +0x24C its weight against the mean direction to the casters; the pass clears it at its start (0x316FE0), so it is set again
    // at every caster's bone
    const float l = std::sqrt(dx * dx + 1.0f + dz * dz);
    st32(rb + 0x200u, float_word(dx / l)), st32(rb + 0x204u, float_word(1.0f / l)), st32(rb + 0x208u, float_word(dz / l)), st32(rb + 0x20Cu, 0);
    st32(rb + 0x21Cu, 1u), st32(rb + 0x24Cu, float_word(1.0f));
}
struct ViewSeen { ~ViewSeen() { ps2::view_seen_now(); } };
void camera_frame_call(Cpu &c) {
    const ViewSeen seen;   // (however it ends)
    if (g_camera_frame.matrix && motion_wanted()) {   // v0.10.5: frame generation: the matrix the pictures before this step used
        // the matrix, the hero's limbs (how many, then each: its number, both ends, its radius), then every character's bones
        // (how many, then kBoneFloats each: see all_bones_world)
        static std::vector<float> m;
        m.assign(16 + 1 + 12 * 8, 0.0f);
        for (int i = 0; i < 16; ++i) m[i] = word_float(ld32(g_camera_frame.matrix + 4u * i));
        const int limbs = hero_limbs_world(m.data() + 17);
        m[16] = static_cast<float>(limbs);
        m.resize(17 + static_cast<std::size_t>(limbs) * 8);
        all_bones_world(m);
        frame_step(m.data(), static_cast<int>(m.size()));
    }
    const std::uint32_t back = c.r[31].w[0];
    if (game_first_view()) {
        first_body_show();   // v0.10.32: also here, for a build made before [First-person look]
        const std::uint32_t n = g_first_steps.load(std::memory_order_relaxed);
        if (n < 1000) g_first_steps = n + 1;
        g_first_after = n >= 5 ? 2u : 0u;
    } else {
        g_first_steps = 0;
        const std::uint32_t a = g_first_after.load(std::memory_order_relaxed);
        if (a) g_first_after = a - 1;
    }
    cull_switch_word();     // v0.10.41: the inline culling tests' live switch (mode off)
    free_camera_check(c);   // v0.10.13: Fixed cameras: OFF where the camera never blends (see free_camera_check)
    if (guest_unwound(c)) return;
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
    walk_view_before();   // v0.10.74
    call(c, g_camera_frame.step, 1);
    if (guest_unwound(c)) return;
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
    walk_view_after();
    first_body_eye();   // v0.10.32
    shadow_light_tilt();   // v0.10.46
    fly_camera();       // v0.10.33
    {   // v0.10.28: the engine's messages in the game's window (the camera step's result, v0, kept)
        const Reg128 v0 = c.r[2], v1 = c.r[3];
        gmsg::test_at_frame();
        gmsg::step(c);
        pause_rows::write();
        c.r[2] = v0, c.r[3] = v1;
        c.r[31].sd[0] = static_cast<std::int32_t>(back);
    }
    const float lift = g_orbit_lift.load(std::memory_order_relaxed);
    if (lift <= 0.0f || walk_view_now()) return;
    const std::uint32_t cam = ld32(g_camera_frame.pointer);
    if (cam < 0x100000u || cam >= 0x2000000u) return;
    if (!g_orbit_on.load(std::memory_order_relaxed) || ld32(cam + g_camera_frame.mode) != 0 || ms_since_cinema_bars() < 1000) {
        g_orbit_lift.store(0.0f, std::memory_order_relaxed);
        return;
    }
    const float fx = word_float(ld32(cam + 0x1B0)), fy = word_float(ld32(cam + 0x1B4)), fz = word_float(ld32(cam + 0x1B8));
    const float h = std::hypot(fx, fz);
    if (!std::isfinite(h) || h < 1e-4f) return;
    const float pitch = std::atan2(fy, h);                          // + down
    const float to = std::max(pitch - lift, -1.48f);               // up to about 85 degrees over the horizon
    st32(cam + 0x1B0, float_word(fx / h * std::cos(to)));
    st32(cam + 0x1B4, float_word(std::sin(to)));
    st32(cam + 0x1B8, float_word(fz / h * std::cos(to)));
}
struct CameraFrameSetup {
    CameraFrameSetup() {
        const char *v = std::getenv("PS2_CAMERA_FRAME");   // without it, Raw Danger's (US) own, as for the free camera
        if (!v || !*v) v = "CB,17DC88,17D210,48F4E0,3EC,5FD690";
        unsigned long n = 0, at = 0, step = 0, pointer = 0, mode = 0, matrix = 0;
        // v0.10.5: a sixth value, the game's world-to-screen matrix (frame generation); Raw Danger's (0x5FD690) when left out
        const int got = std::sscanf(v, "%lx,%lx,%lx,%lx,%lx,%lx", &n, &at, &step, &pointer, &mode, &matrix);
        if (got < 5 || n >= kHostCalls) return;
        if (got < 6) matrix = 0x5FD690;
        g_camera_frame = {true, static_cast<std::uint32_t>(n), static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(step),
                          static_cast<std::uint32_t>(pointer), static_cast<std::uint32_t>(mode), static_cast<std::uint32_t>(matrix)};
        register_host_call(g_camera_frame.call, &camera_frame_call);
    }
};
CameraFrameSetup g_camera_frame_setup;

// rawdanger-recomp v0.10.41: the game's culling (docs/GRAPHICS.md, "How the game culls"). Raw Danger (US) tests boxes against the camera
// with two routines of Sony's VU0 library: 0x2D8720 (a matrix and 8 corners, 16 bytes apart: 1 when every corner is outside one and the
// same side of the clip box, the object is left out; 0 otherwise), called for the scene's objects at 0x237F30, 0x2384F4 and 0x3112D4; and
// 0x2D8680 (the same, three answers: -1 outside, 1 partly in, 0 inside), called for each node of the map's quadtree at 0x2FD754 (the
// children of a node that is not outside are tested in turn; a node outside hides its whole branch). The pnach section [Culling] makes
// those four calls host calls 207 and 208. Mode (Settings > Debug > Culling, PS2_CULL): 0 the game's; 1 generous:
// each box is tested 30 % larger about its middle, so what animation, the cloth, the soft regions or a wider field of view push past a
// box the game made for the still model is not left out at the screen's edge; 2 edges kept (the default): the game's inline tests no longer leave a
// model out at the screen's sides, only behind the camera or past the far plane (cull_switch_word; a test: if a missing piece comes
// back with it, culling took it). Taking the near plane away as well drew garbage: the vector programs need models behind the camera
// left out.
std::atomic<int> g_cull_mode{2};   // (the default: no model left out at the screen's sides; +2 to 4 % of the draws, all off screen)
std::atomic<std::uint64_t> g_cull_tests{0}, g_cull_hidden{0};
// v0.10.50: the generous test (modes 1 to 3) no longer touches the game's memory. Before, the eight corners were spread by 1.3 in
// place, the game's test ran, and the corners were written back after it; but the game can switch threads inside that call, and while
// a map loads its loader reuses that memory for the new models: the write-back then put 24 old floats over a model just read
// (0x43000000 = 128.0 where a pointer was), the bones went wild, VIF1 lost its stream and the picture went black (the warp to
// M1_01_00, user report f3925). Now the game's test runs on its own corners as they are (its registers as it leaves them), and the
// spread box is tested here with the same rules: 0x2D8720 (objects): out (1) when all eight corners are outside one side of
// vclipw (beyond +|w| or -|w| on x, y or z); 0x2D8680 (map nodes): -1 when all are outside one side (x > w ... x < -w, w as it
// is), 1 when some corner is outside some side, 0 when all are inside.
namespace {
int cull_box_here(std::uint32_t matrix, const float (&corner)[8][4], bool tree) {
    float m[16];
    for (int k = 0; k < 16; ++k) m[k] = word_float(ld32(matrix + 4u * k));
    unsigned all = 0x3Fu, any = 0;
    for (int i = 0; i < 8; ++i) {
        const float x = corner[i][0], y = corner[i][1], z = corner[i][2], w = corner[i][3];
        const float c[4] = {m[0] * x + m[4] * y + m[8] * z + m[12] * w, m[1] * x + m[5] * y + m[9] * z + m[13] * w,
                            m[2] * x + m[6] * y + m[10] * z + m[14] * w, m[3] * x + m[7] * y + m[11] * z + m[15] * w};
        const float lim = tree ? c[3] : std::fabs(c[3]);
        unsigned f = 0;
        for (int k = 0; k < 3; ++k) {
            if (c[k] > lim) f |= 1u << (2 * k);
            if (c[k] < -lim) f |= 2u << (2 * k);
        }
        all &= f, any |= f;
    }
    if (tree) return all ? -1 : (any ? 1 : 0);
    return all ? 1 : 0;
}
}  // namespace

void cull_call(Cpu &c, std::uint32_t routine, bool tree) {
    const std::uint32_t back = c.r[31].w[0];
    const int mode = g_cull_mode.load(std::memory_order_relaxed);
    g_cull_tests.fetch_add(1, std::memory_order_relaxed);
    // (mode 2, sides off, still runs these tests as generous: a box wholly behind the camera must stay out, and here the corners are
    // in the world, not along the camera; the inline tests take the sides away, cull_switch_word)
    const std::uint32_t corners = c.r[5].w[0], matrix = c.r[4].w[0];   // (the routine moves both: kept for mode 3)
    const bool matrix_ok = (matrix & 0xF0000000u) == 0x70000000u || (matrix >= 0x100000u && matrix + 0x40u < 0x2000000u);
    float grown[8][4];
    bool grow = mode >= 1 && matrix_ok && corners >= 0x100000u && corners + 0x80u < 0x2000000u;
    if (grow) {   // (read only: the spread box is kept here)
        float mid[3] = {0, 0, 0};
        for (int i = 0; i < 8; ++i)
            for (int k = 0; k < 4; ++k) {
                grown[i][k] = word_float(ld32(corners + 16u * i + 4u * k));
                grow = grow && std::isfinite(grown[i][k]);
                if (k < 3) mid[k] += grown[i][k] * 0.125f;
            }
        if (grow)
            for (int i = 0; i < 8; ++i)
                for (int k = 0; k < 3; ++k) grown[i][k] = mid[k] + (grown[i][k] - mid[k]) * 1.3f;
    }
    static const bool log_matrix = std::getenv("PS2_CULL_MATRIX") != nullptr;
    if (log_matrix) {   // (a test: the matrix each kind of call is given, every 120 frames)
        static std::uint64_t told_m[2] = {};
        if (frame_count() >= told_m[tree] + 120) {
            told_m[tree] = frame_count();
            std::fprintf(stderr, "[cull-m] frame %llu %s from %08X matrix %08X:", static_cast<unsigned long long>(frame_count()),
                         tree ? "node" : "object", back - 8u, matrix);
            for (int k = 0; k < 16; ++k) std::fprintf(stderr, " %.4g", word_float(ld32(matrix + 4u * k)));
            std::fprintf(stderr, "\n");
        }
    }
    // the spread box is tested before the game's call: what the call reads and leaves is its own (nothing written in between)
    const int here = grow ? cull_box_here(matrix, grown, tree) : 0;
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
    call(c, routine, 1);
    if (guest_unwound(c)) return;
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
    static const bool check = std::getenv("PS2_CULL_CHECK") != nullptr;
    if (check && grow) {   // (a test: the rules here on the game's own corners give the game's own answer)
        float plain[8][4];
        for (int i = 0; i < 8; ++i)
            for (int k = 0; k < 4; ++k) plain[i][k] = word_float(ld32(corners + 16u * i + 4u * k));
        static std::uint64_t same = 0, differ = 0;
        const int mine = cull_box_here(matrix, plain, tree), game = static_cast<std::int32_t>(c.r[2].w[0]);
        (mine == game ? same : differ)++;
        if ((same + differ) % 20000 == 0 || (mine != game && differ < 10))
            std::fprintf(stderr, "[cull-check] %llu same, %llu differ (last: %s here %d, game %d)\n", (unsigned long long)same, (unsigned long long)differ, tree ? "node" : "object", mine, game);
    }
    if (grow) c.r[2].sd[0] = here;
    std::int32_t v0 = static_cast<std::int32_t>(c.r[2].w[0]);
    // (mode 3, a test: a box the game left out is kept when any corner is in front of the camera and short of the far plane, by the
    // same matrix: what still differs on the screen from mode 2 is what the called tests cut there)
    if (mode >= 3 && (tree ? v0 < 0 : v0 != 0) && corners >= 0x100000u && corners + 0x80u < 0x2000000u) {
        const std::uint32_t m = matrix;
        const bool scratch = (m & 0xF0000000u) == 0x70000000u;
        if (scratch || (m >= 0x100000u && m + 0x40u < 0x2000000u)) {
            float mm[16];
            for (int k = 0; k < 16; ++k) mm[k] = word_float(ld32(m + 4u * k));
            bool front = false;
            for (int i = 0; i < 8 && !front; ++i) {
                const float x = word_float(ld32(corners + 16u * i)), y = word_float(ld32(corners + 16u * i + 4u)),
                            z = word_float(ld32(corners + 16u * i + 8u));
                const float cz = mm[2] * x + mm[6] * y + mm[10] * z + mm[14], cw = mm[3] * x + mm[7] * y + mm[11] * z + mm[15];
                front = std::isfinite(cz) && std::isfinite(cw) && cw > 0.0f && std::fabs(cz) <= cw;
                static int shown = 0;
                static const bool log_corners = std::getenv("PS2_CULL_LOG3") != nullptr;
                if (log_corners && shown < 40) {
                    ++shown;
                    const float cx = mm[0] * x + mm[4] * y + mm[8] * z + mm[12], cy = mm[1] * x + mm[5] * y + mm[9] * z + mm[13];
                    std::fprintf(stderr, "[cull3] %s corner %d: clip %.2f %.2f %.2f w %.2f\n", tree ? "node" : "object", i, cx, cy, cz, cw);
                }
            }
            if (front) {
                v0 = tree ? 1 : 0;
                c.r[2].sd[0] = v0;
                static std::atomic<std::uint64_t> kept{0};
                kept.fetch_add(1, std::memory_order_relaxed);
                static const bool log3 = std::getenv("PS2_CULL_LOG") != nullptr;
                static std::uint64_t told3 = 0;
                if (log3 && frame_count() >= told3 + 60) {
                    told3 = frame_count();
                    std::fprintf(stderr, "[cull] mode 3: %llu boxes kept that the game left out (%s, called from %08X)\n",
                                 static_cast<unsigned long long>(kept.load()), tree ? "map node" : "object", back - 8u);
                }
            }
        }
    }
    if (tree ? v0 < 0 : v0 != 0) g_cull_hidden.fetch_add(1, std::memory_order_relaxed);
    static const bool log = std::getenv("PS2_CULL_LOG") != nullptr;
    static std::uint64_t told = 0;
    if (log && frame_count() >= told + 60) {
        told = frame_count();
        std::fprintf(stderr, "[cull] frame %llu: %llu tests, %llu boxes left out (mode %d)\n", static_cast<unsigned long long>(told),
                     static_cast<unsigned long long>(g_cull_tests.load()), static_cast<unsigned long long>(g_cull_hidden.load()), mode);
    }
}
// The game's own per-object tests, written inline (8 corners, a flag set to 1 when all are outside one side: 0x311224 and 0x311AE8 for
// the characters' and the scene's models, 0x3133B0, 0x318C50, 0x327348), are live switches of the pnach section [Culling]: while the
// 16-bit word at 0x7F14 is 1 the flag is set to 0 instead, so nothing is left out; the engine writes it each camera step (mode off).
// v0.10.50: one word per test (0x7F14, 0x7F16, 0x7F18, 0x7F1A, 0x7F1C for the five in that order), so each can be kept or not, and
// only the characters' test (0x311224) loses its sides now. With all five open, a crowded place (the City Hall party, M1_01_00, as
// warped to or played) made more drawing than the game's fixed buffers hold: the overflow ran over the characters' bone records (a
// pointer walk read 0x10000000 and 0x43000000), the bones exploded, VIF1 lost its stream, the picture went black and the game thread
// spun on the DMA registers (the slowdown and the broken sound of user report f3925). Found by testing the five one at a time after the
// warp: any one or two are fine there, the scene's models (0x311AE8), 0x3133B0 and 0x327348 together overflow. The scene's models
// are tested with the camera's own matrix (it follows the field of view), so the game's sides are right for them; the characters are
// what animation, cloth and hair push past their boxes. (tests: PS2_CULL_SIDES=MASK, bit n for the n-th test, default 0x01)
unsigned cull_sides_mask();
void cull_switch_word() {
    const bool on = g_cull_mode.load(std::memory_order_relaxed) >= 2;
    const unsigned mask = cull_sides_mask();
    for (unsigned i = 0; i < 5; ++i) {
        const std::uint16_t want = on && (mask >> i & 1u) ? 1u : 0u;
        if (ld16(0x7F14u + 2u * i) != want) st16(0x7F14u + 2u * i, want);
    }
}
unsigned cull_sides_mask() {
    static const unsigned m = [] {
        unsigned r = 0x01u;   // (v0.10.50: the characters' test only, see above)
        if (const char *e = std::getenv("PS2_CULL_SIDES"); e && *e) r = static_cast<unsigned>(std::strtoul(e, nullptr, 0)) & 0x1Fu;
        return r;
    }();
    return m;
}
// v0.10.54: the slanted shadow's room. The game fits its shadow picture (and the floor pieces it lays it on) to the casters seen from
// straight above: 0x317990 takes their bounds, in tangents of the view from the eye 1000 units up, from the render block's +0x270 /
// +0x274 (least) and +0x280 / +0x284 (most). Slanted along the light (vu_micro.cpp, meshshadow), a body's shadow reaches past
// them by its height times the light's slope, so the bounds are widened by that much each way before the fit (host call 209, the
// pnach's [Characters' shadows: slanted] makes the two calls of 0x317990, at 0x32AB30 and 0x32B278, go here).
void shadow_fit_call(Cpu &c) {
    const std::uint32_t back = c.r[31].w[0];
    static const bool fit_log = std::getenv("PS2_SHADOW_FIT_LOG") != nullptr;
    if (fit_log) {
        static std::uint64_t told = 0;
        const std::uint32_t rb0 = ld32(0x493E70u - 0x3B44u);
        if (frame_count() >= told + 60 && rb0)
            told = frame_count(), std::fprintf(stderr, "[shadow fit] frame %llu block %08X kind %u bounds %g %g .. %g %g slant %d\n", (unsigned long long)frame_count(), rb0, ld32(rb0 + 0x214u),
                                               word_float(ld32(rb0 + 0x270u)), word_float(ld32(rb0 + 0x274u)), word_float(ld32(rb0 + 0x280u)), word_float(ld32(rb0 + 0x284u)), ::shadow_slant_mode());
    }
    if (::shadow_slant_mode()) {
        const std::uint32_t rb = ld32(0x493E70u - 0x3B44u);
        if (rb) {
            const float m = ::shadow_slant_reach() / 1000.0f;   // metres at the casters' distance from the eye, as tangents
            const auto add = [&](std::uint32_t at, float d) { const float v = word_float(ld32(rb + at)); if (std::isfinite(v)) st32(rb + at, float_word(v + d)); };
            add(0x270u, -m), add(0x274u, -m), add(0x280u, m), add(0x284u, m);
            // (a test: PS2_SHADOW_WINDOW=metres, the picture held to that far round the hero, whom the eye is straight over)
            static const float win = [] { const char *v = std::getenv("PS2_SHADOW_WINDOW"); return v && *v ? std::strtof(v, nullptr) / 1000.0f : 0.0f; }();
            if (win > 0.0f) {
                const auto clampw = [&](std::uint32_t at, bool lo) { float v = word_float(ld32(rb + at)); if (std::isfinite(v)) st32(rb + at, float_word(lo ? std::max(v, -win) : std::min(v, win))); };
                clampw(0x270u, true), clampw(0x274u, true), clampw(0x280u, false), clampw(0x284u, false);
            }
        }
    }
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
    call(c, 0x317990u, 1);
    if (guest_unwound(c)) return;
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
}
// v0.10.65 (a recording: "check if water physics needs an adjustment due to high fps engine modification"; it did): the water's
// surface is a grid of heights moved on by the wave equation once a step (0x23BDB0 for each piece of water: +0 how far a wave goes in a
// step, +4 what is left of it after one, +0xC its drag, +0x14 the grid's spacing; the steppers get f12 = (speed / spacing)^2, f13 the
// drag). The numbers are the maps' data (0.02 and 0.97 in the hotel's kitchen), which the 60-step tables do not reach, so at 60 steps the
// waves ran and died three times as fast, with three times the drops falling in. The 30 and 60 patches make the stepper's call (0x23BE08,
// host call 210) and the drop's (0x23BD6C, host call 211) go here: a third of the way a step, a third of the drops. What is left after a
// step is multiplied into the whole of the sum, which makes it a spring as much as a drag (1 - left is the square of its swing a step):
// a ninth of it a step keeps the swing's time, and the drag that is then missing is taken from the heights' speed after the step.
float water_steps() {   // how many of our steps make one of the game's own (20 a second)
    static const char *forced = std::getenv("PS2_WATER_STEPS");
    if (forced && *forced) return std::max(1.0f, std::strtof(forced, nullptr));
    const std::uint32_t g = ld32(0x490000u);
    const std::uint32_t vblanks = g >= 0x100000u && g < 0x2000000u ? ld32(g + 0x24Cu) : 0u;
    return vblanks == 1 ? 3.0f : vblanks == 2 ? 1.5f : 1.0f;
}
void water_step_call(Cpu &c) {
    const std::uint32_t back = c.r[31].w[0], stepper = c.r[3].w[0], piece = c.r[4].w[0], left = ld32(piece + 4u);
    const float n = water_steps(), kept = word_float(left);
    if (n > 1.0f) {
        c.f[12] = float_word(word_float(c.f[12]) / (n * n)), c.f[13] = float_word(word_float(c.f[13]) / n);
        if (kept > 0.0f && kept < 1.0f) st32(piece + 4u, float_word(1.0f - (1.0f - kept) / (n * n)));
    }
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
    call(c, stepper, 1);
    if (n > 1.0f) st32(piece + 4u, left);
    if (guest_unwound(c)) return;
    if (n > 1.0f && kept > 0.0f && kept < 1.0f) {   // the rest of the waves' dying away (see above)
        const std::uint32_t now = ld32(piece + 0x3Cu), next = ld32(piece + 0x40u);
        if (now >= 0x100000u && now < 0x1FFFF00u && next >= 0x100000u && next < 0x1FFFF00u) {
            const bool part = (ld32(now) & 1u) != 0;
            const std::uint32_t width = ld32(part ? now + 0x88u : piece + 0x18u), height = ld32(part ? now + 0x8Cu : piece + 0x1Cu), stride = ld32(now + 0x7Cu) & ~3u;
            const std::uint32_t from = ld32(now + (part ? 0x9Cu : 0x84u)), to = ld32(next + (part ? 0x9Cu : 0x84u));
            const float drag = (1.0f - kept) * (1.0f / n - 1.0f / (n * n));
            const std::uint64_t bytes = static_cast<std::uint64_t>(stride) * height;
            if (width >= 3 && width <= 256 && height >= 3 && height <= 256 && stride >= width * 4u && stride <= 4096u && from >= 0x100000u && to >= 0x100000u && from + bytes < kRamSize && to + bytes < kRamSize)
                for (std::uint32_t y = 1; y + 1 < height; ++y)
                    for (std::uint32_t x = 1; x + 1 < width; ++x) {
                        const std::uint32_t at = to + y * stride + 4u * x;
                        const float h = word_float(ld32(at)), was = word_float(ld32(from + y * stride + 4u * x));
                        st32(at, float_word(h - drag * (h - was)));
                    }
        }
    }
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
}
// v0.10.66: what falls into or wades through the water, for the water on the lens (host/lens_rain.cpp): the last ones, with their place
// on the piece's grid and their force. The ones the water makes by itself (its own ripples: called from 0x23B8C8) are marked.
std::mutex g_water_lock;
std::vector<ps2::WaterHit> g_water_hits;
void water_drop_call(Cpu &c) {
    {
        const std::uint32_t piece = c.r[18].w[0];   // (the piece's wave block, 0x2C into its record)
        if (piece >= 0x6804E0u + 0x2Cu && piece < 0x6804E0u + 32u * 0x280u) {
            std::lock_guard<std::mutex> lock(g_water_lock);
            if (g_water_hits.size() < 64)
                g_water_hits.push_back({static_cast<int>((piece - 0x2Cu - 0x6804E0u) / 0x280u), static_cast<int>(c.r[17].w[0]), static_cast<int>(c.r[16].w[0]),
                                        word_float(c.f[12]), ld32(c.r[29].w[0] + 0x40u) == 0x23B8D0u});
        }
    }
    static float due = 0.0f;
    const float n = water_steps();
    due += 1.0f;
    if (due < n) { c.f[0] = 0u; return; }
    due -= n;
    const std::uint32_t back = c.r[31].w[0];
    call(c, 0x23E430u, 1);
    if (guest_unwound(c)) return;
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
}
void object_cull_call(Cpu &c) { cull_call(c, 0x2D8720u, false); }
void tree_cull_call(Cpu &c) { cull_call(c, 0x2D8680u, true); }
struct CullSetup {
    CullSetup() {
        register_host_call(207, &object_cull_call);
        register_host_call(208, &tree_cull_call);
        register_host_call(209, &shadow_fit_call);
        register_host_call(210, &water_step_call);
        register_host_call(211, &water_drop_call);
        if (const char *m = std::getenv("PS2_CULL"); m && *m >= '0' && *m <= '3') g_cull_mode = *m - '0';
    }
};
CullSetup g_cull_setup;

struct FreeCameraSetup {
    FreeCameraSetup() {
        const char *v = std::getenv("PS2_FREE_CAMERA");   // without it, Raw Danger's (US) own, as for the orbit camera
        if (!v || !*v) v = "C9,17C9B0,17C250,17F610,48F4E0,3EC,A,48F488=15";
        unsigned long n = 0, at = 0, run = 0, sm = 0, p = 0, m = 0, f = 0, w = 0, wv = 0;
        if (std::sscanf(v, "%lx,%lx,%lx,%lx,%lx,%lx,%lx,%lx=%lx", &n, &at, &run, &sm, &p, &m, &f, &w, &wv) != 9 || n >= kHostCalls) return;
        auto u = [](unsigned long x) { return static_cast<std::uint32_t>(x); };
        g_free_camera = {true, u(n), u(at), u(run), u(sm), u(p), u(m), u(f), u(w), u(wv)};
        register_host_call(g_free_camera.call, &free_camera_call);
        if (const char *also = std::getenv("PS2_FREE_CAMERA_ALSO")) g_free_camera.also = static_cast<std::uint32_t>(std::strtoul(also, nullptr, 16));
        if (const char *on = std::getenv("PS2_FREE_CAMERA_ON"); on && *on == '1') g_free_camera_on = true;   // runs without a window (tests)
    }
};
FreeCameraSetup g_free_camera_setup;
}  // namespace
// v0.10.36: the pause box's pages (see pause_rows)
// v0.10.38: the hero's shadow capsules for the picture's effects pass (empty when they are older than a few frames)
namespace { std::vector<float> shadow_copy(); bool feet_copy(float &x, float &y); }
std::vector<float> hero_shadow_capsules() { return shadow_copy(); }
bool hero_shadow_feet(float &x, float &y) { return feet_copy(x, y); }
void set_cull_mode(int mode) { g_cull_mode.store(std::clamp(mode, 0, 3)); }
int cull_mode() { return g_cull_mode.load(); }
void cull_counts(std::uint64_t &tests, std::uint64_t &hidden) { tests = g_cull_tests.load(), hidden = g_cull_hidden.load(); }
bool pause_pages_available() { return pause_rows::on() && pause_rows::pages_patched(); }
void set_quit_armed(bool on) { pause_rows::g_quit_armed.store(on); }
std::vector<WarpMap> warp_maps() {
    std::vector<WarpMap> out;
    const warp::Spec &s = warp::spec();
    if (!s.set) return out;
    const auto text = [](std::uint32_t p) {
        std::string t;
        for (int i = 0; i < 40 && p >= 0x100000u && p < kRamSize; ++i, ++p) {
            const char c = static_cast<char>(ld8(p));
            if (!c) break;
            t += c;
        }
        return t;
    };
    for (std::uint32_t k = 0; k < 7; ++k) {
        std::uint32_t r = ld32(s.table + 4u * k);
        for (int n = 0; n < 99 && r >= 0x100000u && r + 0x20u < kRamSize && ld32(r); ++n, r += 0x20u)
            out.push_back({ld32(r + 0x10), ld32(r + 0x14), ld32(r + 0x18), text(ld32(r + 8))});
    }
    return out;
}
bool warp_available() { return warp::spec().set; }
// v0.10.43: the map running now (the place the game keeps 16 bytes before the map select's: area and the map's numbers), by the
// table's name ("AREA02\\M2_03_00"), "" where unknown
std::string map_now() {
    const warp::Spec &s = warp::spec();
    if (!s.set) return {};
    const std::uint32_t area = ld32(s.sel - 0x10), a = ld32(s.sel - 0x0C), b = ld32(s.sel - 0x08);
    for (const WarpMap &m : warp_maps())
        if (m.area == area && m.a == a && m.b == b) return m.name + " (gate " + std::to_string(static_cast<std::int32_t>(ld32(s.sel - 0x04))) + ")";
    return "area " + std::to_string(area) + " map " + std::to_string(a) + "-" + std::to_string(b);
}
#ifndef __EMSCRIPTEN__
bool request_report(const std::string &folder, const std::string &note) {   // v0.10.43: the slow watchdog
    {
        std::lock_guard<std::mutex> hold(quick::g_report_named_lock);
        if (!quick::g_report_named.empty()) return false;
        quick::g_report_named = folder, quick::g_report_note = note;
    }
    quick_request(QuickKey::report);
    return true;
}
std::string reports_path() { return os::utf8(quick::reports_dir()); }
#else
bool request_report(const std::string &, const std::string &) { return false; }
std::string reports_path() { return {}; }
#endif
bool request_warp(const WarpMap &m, int gate) { return warp::request(m.area, m.a, m.b, gate); }
int warp_state() { const int p = warp::g_phase.load(); return p ? p : warp::g_result.load() == 0 ? 0 : 10 + warp::g_result.load(); }
int pause_pc_rows() { return pause_rows::pc_rows(); }
void set_pause_page(bool on, const std::string &title, const std::vector<std::string> &text, const std::vector<std::string> &help, int cursor) {
    std::lock_guard<std::mutex> hold(pause_rows::g_page_lock);
    pause_rows::g_page.on = on;
    if (!on) return;
    pause_rows::g_page.title = title, pause_rows::g_page.text = text, pause_rows::g_page.help = help, pause_rows::g_page.cursor = cursor;
}
bool free_camera_available() {
    return g_free_camera.set && ld32(g_free_camera.at) == (0x0C000000u | (((kHostCallBase + 4u * g_free_camera.call) >> 2) & 0x03FFFFFFu));
}
void set_free_camera(bool on) { g_free_camera_on = on; }

// rawdanger-recomp: the hero's head follows the camera. Raw Danger keeps each model as a list of bones (the model at character
// +MODEL, its next-bone link at +4, each bone's parent at +0, the world matrix's rows at +0x10..+0x40); one function (0x323E40)
// walks a model's list and builds each bone's world matrix from its parent's and its own (FN, 0x323FB0). The pnach section [Head
// follows camera] makes that call (AT, "jal FN" with the bone's address set in its delay slot) a call to the host, which builds the
// matrix itself and then, for the hero's head (bone INDEX of the player's model, a bone with no children), turns the head's axes in
// the world toward where the camera looks: by the difference between the camera's heading (the active camera block's place +PLACE
// to the point it looks at +PIVOT) and the head's own (its -Z axis), at most 60 degrees each way and none when the camera looks at
// the hero's face, and up or down by half the camera's pitch, eased over a few frames. Only while playing (WHEN = VALUE) with the
// follow camera (the block's +MODE 0) and no cutscene bars. PS2_HEAD_FOLLOW="CALL,AT,FN,TABLE,PLAYER,MODEL,INDEX,POINTER,MODE,
// PLACE,PIVOT,WHEN=VALUE" (hex), without it Raw Danger's (US) own. On by default (keys.ini head_follow).
namespace {
struct HeadFollow {
    bool set = false;
    std::uint32_t call = 0, at = 0, fn = 0, table = 0, player = 0, model = 0, index = 0, pointer = 0, mode = 0, place = 0, pivot = 0, when = 0, when_value = 0;
};
HeadFollow g_head;
std::atomic<bool> g_head_on{true};
float g_head_yaw = 0.0f, g_head_pitch = 0.0f;
std::atomic<float> g_head_test{0.0f};   // debug (Debug tab): a fixed turn in radians, 0 the camera's
void rotate_rows(std::uint32_t bone, const float axis[3], float angle) {
    const float s = std::sin(angle), co = std::cos(angle);
    for (int r = 0; r < 3; ++r) {
        const std::uint32_t a = bone + 0x10u + 0x10u * r;
        const float v[3] = {word_float(ld32(a)), word_float(ld32(a + 4)), word_float(ld32(a + 8))};
        const float d = axis[0] * v[0] + axis[1] * v[1] + axis[2] * v[2];
        const float x[3] = {axis[1] * v[2] - axis[2] * v[1], axis[2] * v[0] - axis[0] * v[2], axis[0] * v[1] - axis[1] * v[0]};
        for (int i = 0; i < 3; ++i) st32(a + 4u * i, float_word(v[i] * co + x[i] * s + axis[i] * d * (1.0f - co)));
    }
}
// rawdanger-recomp (v0.9.5): how wet the hero is, and the wet look. Raw Danger keeps the characters' things in a pool (the word ROOT
// holds its address): sets at ROOT + SETS (a list: +0 the entries, +4 an entry's size, +0xC how many), one per character (+0xE the
// character's number, +0xD 0 when in use), each with a chain of things (+0x14 their list, +FIRST the first, +NEXT the next in the
// chain, -1 at the end); a thing worn has +WORN 1 and its wetness at +WET (0 ... MOST: the HUD shows "Dry" at 0 and drops above).
// PS2_HERO_WET="ROOT,SETS,FIRST,ITEMS,NEXT,WORN,WET,PLAYER,MOST,MATRIX,POINTER,PLACE" (hex; MATRIX the game's world-to-screen matrix,
// POINTER / PLACE the active camera block and its place), Raw Danger's (US) own without it.
struct HeroWet {
    bool set = false;
    std::uint32_t root = 0, sets = 0, first = 0, items = 0, next = 0, worn = 0, wet = 0, player = 0, most = 0, matrix = 0, pointer = 0, place = 0;
};
const HeroWet &hero_wet_setup() {
    static const HeroWet h = [] {
        HeroWet r;
        const char *v = std::getenv("PS2_HERO_WET");
        if (!v || !*v) v = "48F730,5C38,24,14,8,1C,30,48F3E4,64,5FD690,48F4E0,160";
        unsigned long x[12] = {};
        if (std::sscanf(v, "%lx,%lx,%lx,%lx,%lx,%lx,%lx,%lx,%lx,%lx,%lx,%lx", &x[0], &x[1], &x[2], &x[3], &x[4], &x[5], &x[6], &x[7], &x[8], &x[9], &x[10],
                        &x[11]) == 12) {
            auto u = [&](int i) { return static_cast<std::uint32_t>(x[i]); };
            r = {true, u(0), u(1), u(2), u(3), u(4), u(5), u(6), u(7), u(8), u(9), u(10), u(11)};
        }
        return r;
    }();
    return h;
}
bool in_ram(std::uint32_t a) { return a >= 0x100000u && a < 0x2000000u; }
// calls `fn(address of the thing)` for each thing the player has; false when there is no player's set
bool head_call_in_place();
template <typename F> bool for_hero_things(F fn) {
    const HeroWet &h = hero_wet_setup();
    // Raw Danger's own addresses only for its US release: given by RawDangerPC.exe, or with [Head follows camera] in place
    static const bool given = std::getenv("PS2_HERO_WET") != nullptr;
    if (!h.set || (!given && !head_call_in_place())) return false;
    const std::uint32_t root = ld32(h.root);
    if (!in_ram(root)) return false;
    const std::uint32_t list = root + h.sets, base = ld32(list), size = ld32(list + 4), count = ld32(list + 0xC);
    const std::uint32_t pid = ld32(h.player);
    if (!in_ram(base) || size == 0 || size > 0x1000 || count > 256) return false;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t e = base + size * i;
        if (ld8(e + 0xD) != 0 || static_cast<std::uint32_t>(static_cast<std::int16_t>(ld16(e + 0xE))) != pid) continue;
        const std::uint32_t ib = ld32(e + h.items), isz = ld32(e + h.items + 4);
        if (!in_ram(ib) || isz == 0 || isz > 0x1000) return false;
        std::uint32_t n = ld32(e + h.first);
        for (int guard = 0; n != 0xFFFFFFFFu && n < 0x1000u && guard < 64; ++guard) {
            fn(ib + isz * n);
            n = ld32(ib + isz * n + h.next);
        }
        return true;
    }
    return false;
}
std::atomic<float> g_wet_force{[] { const char *v = std::getenv("PS2_WET_FORCE"); return v && *v ? static_cast<float>(std::atof(v)) : -1.0f; }()};   // debug: a wetness forced (0 ... 1), -1 the game's
std::atomic<bool> g_wet_look_on{true};
std::atomic<bool> g_wet_show{[] { const char *v = std::getenv("PS2_WET_SHOW"); return v && *v == '1'; }()};   // debug: the capsules drawn plainly
float g_wet_shown = 0.0f;                   // eased
// the hero's limbs: bone pairs (from, to: the list's order, 0 the model's first bone) and the radius in metres
struct Limb { int from, to; float radius; };
// The time between two of the hero's steps (the head's bone built once a step), for the amounts tuned at 20 steps a second: the
// game steps 30 or 60 times a second with the frame-rate constants (rawdanger-recomp docs/FRAMERATE.md, v0.10.2).
float g_step_dt = 1.0f / 20.0f;
std::uint64_t g_step_frame = 0;
std::atomic<std::uint64_t> g_steps{0};   // v0.10.3: the hero's steps so far (Settings > Debug > Stats: game steps a second)
void note_step() {
    g_steps.fetch_add(1, std::memory_order_relaxed);
    const std::uint64_t now = frame_count();
    static const bool log = std::getenv("PS2_STEPS_LOG") != nullptr;   // v0.10.3: the steps counted every 5 s of vblanks (tests, reports)
    static std::uint64_t log_from = 0, log_steps = 0;
    if (log) {
        if (!log_from) log_from = now, log_steps = g_steps.load();
        else if (now >= log_from + 300) {
            std::fprintf(stderr, "[steps] vblanks %llu-%llu: %llu steps (%.1f a second)\n", static_cast<unsigned long long>(log_from),
                         static_cast<unsigned long long>(now), static_cast<unsigned long long>(g_steps.load() - log_steps),
                         static_cast<double>(g_steps.load() - log_steps) * 60.0 / static_cast<double>(now - log_from));
            log_from = now, log_steps = g_steps.load();
        }
    }
    if (g_step_frame != 0 && now > g_step_frame && now - g_step_frame < 30)
        g_step_dt += (std::clamp(static_cast<float>(now - g_step_frame) / 60.0f, 1.0f / 60.0f, 0.25f) - g_step_dt) * 0.25f;
    g_step_frame = now;
}
// a share of the way made each step at 20 steps a second, as the share for the current step's length (the same pace in time)
float at_step_rate(float share20) { return 1.0f - std::pow(1.0f - share20, g_step_dt * 20.0f); }
// v0.10.21 (the capsules drawn, Settings > Debug: the shoulders and the hands were outside them): fitted to the model's bones
// (PS2_HERO_BONES_LOG=1; y down, from the hips: the shoulders 17 / 24 at 0.41 up and 0.2 out, the finger tips 21 / 28, the toes 11 / 15).
// The second is now the shoulders, the forearms reach the finger tips, and the neck comes 13th (the wet look's pass takes 13;
// frame generation the first 12, the head third as before).
constexpr Limb kLimbs[] = {{4, 6, 0.21f}, {17, 24, 0.11f}, {7, -1, 0.14f}, {16, 18, 0.085f}, {18, 21, 0.065f}, {23, 25, 0.085f}, {25, 28, 0.065f},
                           {8, 9, 0.10f},  {9, 11, 0.09f}, {12, 13, 0.10f}, {13, 15, 0.09f}, {4, -2, 0.24f}, {6, 7, 0.09f}};
constexpr int kFrameGenLimbs = 12;
// v0.10.5: frame generation. The hero's limbs in the world (the wet look's twelve: each its number, both ends, its radius), from the
// bones of the step just drawn (read as the next step begins: all of them built). Frame generation moves the pixels on them with
// the hero, the rest of the picture with the camera only. 0 when the hero is not known.
// PS2_HERO_BONES_LOG=1: the hero's bones once (number, parent's number, place from bone 4), to fit the limbs to the model
void log_hero_bones() {
    static bool done = false;
    if (done || !g_head.player || !g_head.table) return;
    const std::uint32_t pid = ld32(g_head.player);
    if (pid > 64) return;
    const std::uint32_t ch = ld32(g_head.table + 4u * pid);
    if (!in_ram(ch)) return;
    const std::uint32_t model = ld32(ch + g_head.model);
    if (!in_ram(model)) return;
    std::uint32_t bones[64] = {};
    int count = 0;
    for (std::uint32_t n = ld32(model + 4u); count < 64 && in_ram(n); n = ld32(n + 4u)) bones[count++] = n;
    if (count < 5) return;
    done = true;
    float o[3];
    for (int k = 0; k < 3; ++k) o[k] = word_float(ld32(bones[4] + 0x40u + 4u * k));
    for (int i = 0; i < count; ++i) {
        const std::uint32_t parent = ld32(bones[i]);
        int pi = -1;
        for (int j = 0; j < count; ++j) if (bones[j] == parent) pi = j;
        std::fprintf(stderr, "[bones] %2d parent %2d at %7.3f %7.3f %7.3f\n", i, pi, word_float(ld32(bones[i] + 0x40u)) - o[0],
                     word_float(ld32(bones[i] + 0x44u)) - o[1], word_float(ld32(bones[i] + 0x48u)) - o[2]);
    }
}
// PS2_ALL_BONES_LOG=1: every character's model once (its number, how many bones, the parents of the bones past the body's 30 and
// any bone hung on the head), to see which models have chains (a skirt, a coat, hair) and where they hang
void log_all_models() {
    static bool done = false;
    if (done || !g_head.table) return;
    done = true;
    for (std::uint32_t c = 0; c < 235; ++c) {
        const std::uint32_t ch = ld32(g_head.table + 4u * c);
        if (!in_ram(ch)) continue;
        const std::uint32_t model = ld32(ch + g_head.model);
        if (!in_ram(model)) continue;
        std::uint32_t bones[96] = {};
        int n = 0;
        for (std::uint32_t b = ld32(model + 4u); n < 96 && in_ram(b); b = ld32(b + 4u)) bones[n++] = b;
        std::string text;
        int par[96], kids[96] = {}, hips = 0;
        for (int i = 0; i < n; ++i) {
            par[i] = -1;
            for (int j = 0; j < n; ++j) if (bones[j] == ld32(bones[i])) par[i] = j;
            if (par[i] >= 0) ++kids[par[i]];
        }
        for (int i = n - 1; i >= 0; --i) if (kids[i] >= 3) hips = i;
        // v0.10.23: every model's whole tree, each place from its hips (x right, y down, z: the model's own axes as built in the world)
        for (int i = 0; i < n; ++i) {
            char at[64];
            std::snprintf(at, sizeof at, "(%.2f,%.2f,%.2f)", word_float(ld32(bones[i] + 0x40u)) - word_float(ld32(bones[hips] + 0x40u)),
                          word_float(ld32(bones[i] + 0x44u)) - word_float(ld32(bones[hips] + 0x44u)), word_float(ld32(bones[i] + 0x48u)) - word_float(ld32(bones[hips] + 0x48u)));
            text += " " + std::to_string(i) + "<" + std::to_string(par[i]) + at;
        }
        std::fprintf(stderr, "[models] character %u (model %06X): %d bones;%s\n", c, model, n, text.c_str());
    }
}
int hero_limbs_world(float *out) {
    static const bool bones_log = std::getenv("PS2_HERO_BONES_LOG") != nullptr;
    if (bones_log) log_hero_bones();
    if (!g_head.player || !g_head.table) return 0;
    std::uint32_t bones[48] = {};
    {
        const std::uint32_t pid = ld32(g_head.player);
        if (pid > 64) return 0;
        const std::uint32_t ch = ld32(g_head.table + 4u * pid);
        if (!in_ram(ch)) return 0;
        const std::uint32_t model = ld32(ch + g_head.model);
        if (!in_ram(model)) return 0;
        std::uint32_t n = ld32(model + 4u);
        for (int i = 0; i < 48 && in_ram(n); ++i) bones[i] = n, n = ld32(n + 4u);
    }
    const auto place = [&](int i, float p[3]) {
        if (i < 0 || i >= 48 || !in_ram(bones[i])) return false;
        for (int k = 0; k < 3; ++k) p[k] = word_float(ld32(bones[i] + 0x40u + 4u * k));
        return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
    };
    int got = 0, index = 0;
    for (const Limb &l : kLimbs) {
        float a[3], b[3];
        const int number = index++;
        if (number >= kFrameGenLimbs) break;
        if (!place(l.from, a)) continue;
        if (l.to == -1) b[0] = a[0], b[1] = a[1] - 0.2f, b[2] = a[2];
        else if (l.to == -2) {
            float sum[3] = {0, 0, 0};
            int n = 0;
            for (int t = 32; t < 48; t += 3) {
                float e[3];
                if (place(t, e)) sum[0] += e[0], sum[1] += e[1], sum[2] += e[2], ++n;
            }
            if (!n) continue;
            b[0] = sum[0] / n, b[1] = sum[1] / n, b[2] = sum[2] / n;
        } else if (!place(l.to, b)) continue;
        float *o = out + got * 8;
        o[0] = static_cast<float>(number), o[1] = a[0], o[2] = a[1], o[3] = a[2], o[4] = b[0], o[5] = b[1], o[6] = b[2], o[7] = l.radius;
        ++got;
    }
    return got;
}
// v0.10.6: frame generation of the animation. Every character's bones as they were drawn (read as the next step begins, like the
// hero's limbs): the character table (PS2_FRAME_GEN_BONES="TABLE,COUNT,MODEL", hex; Raw Danger's 0x5EAC80, 235 entries, the model
// at +0xF0 as for the head), each model's bone list (+4, then each bone's +4), each bone's parent (+0) and its world matrix (rows at
// +0x10, +0x20, +0x30, the place at +0x40). Appends: how many bones, then kBoneFloats each: the bone's address (its bits), the
// character's number, the parent's place, the 16 numbers of the matrix. Frame generation moves a pixel on a bone with that bone,
// rotation included, between two steps.
constexpr int kBoneFloats = 21;
void all_bones_world(std::vector<float> &out) {
    static const auto setup = [] {
        struct { std::uint32_t table, count, model; } r{0x5EAC80u, 235u, 0xF0u};
        if (const char *v = std::getenv("PS2_FRAME_GEN_BONES"); v && *v) {
            unsigned long t = 0, n = 0, m = 0;
            if (std::sscanf(v, "%lx,%lx,%lx", &t, &n, &m) == 3) r = {static_cast<std::uint32_t>(t), static_cast<std::uint32_t>(n), static_cast<std::uint32_t>(m)};
        }
        return r;
    }();
    const std::size_t at = out.size();
    out.push_back(0.0f);
    if (!setup.table || !in_ram(setup.table)) return;
    int bones = 0;
    std::uint32_t seen[64] = {};
    int seen_n = 0;
    for (std::uint32_t c = 0; c < setup.count && bones < 2048; ++c) {
        const std::uint32_t ch = ld32(setup.table + 4u * c);
        if (!in_ram(ch)) continue;
        const std::uint32_t model = ld32(ch + setup.model);
        if (!in_ram(model)) continue;
        bool dup = false;   // two entries for one model: once
        for (int i = 0; i < seen_n; ++i) dup |= seen[i] == model;
        if (dup) continue;
        if (seen_n < 64) seen[seen_n++] = model;
        std::uint32_t b = ld32(model + 4u);
        for (int i = 0; i < 64 && in_ram(b); ++i, b = ld32(b + 4u)) {
            float rec[kBoneFloats];
            std::memcpy(&rec[0], &b, 4);
            rec[1] = static_cast<float>(c);
            const std::uint32_t parent = ld32(b);
            const std::uint32_t from = in_ram(parent) ? parent : b;
            bool ok = true;
            for (int k = 0; k < 3; ++k) ok &= std::isfinite(rec[2 + k] = word_float(ld32(from + 0x40u + 4u * k)));
            for (int r = 0; r < 4; ++r)
                for (int k = 0; k < 4; ++k) ok &= std::isfinite(rec[5 + r * 4 + k] = word_float(ld32(b + 0x10u + 0x10u * r + 4u * k)));
            if (!ok) continue;
            out.insert(out.end(), rec, rec + kBoneFloats);
            ++bones;
        }
    }
    out[at] = static_cast<float>(bones);
}
void log_hero_bones();
void log_all_models();
// v0.10.35: the worn things of one character (the owner of a set in the thing pool): their wetness (0 ... 1), in the set's order.
// The first worn thing is the upper body's (the rain soaks it first), the second the legs' (wading): on the December 24 recording
// both the player and the partner wore a soaked top (100) over dry trousers (0), and the wet look darkened the whole body by the
// most of the two ("not representative").
int worn_wetness(std::int32_t owner, float *out, int most) {
    const HeroWet &h = hero_wet_setup();
    const std::uint32_t root = ld32(h.root);
    if (!h.set || !in_ram(root)) return 0;
    const std::uint32_t list = root + h.sets, base = ld32(list), size = ld32(list + 4), count = ld32(list + 0xC);
    if (!in_ram(base) || size == 0 || size > 0x1000 || count > 256) return 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t e = base + size * i;
        if (ld8(e + 0xD) != 0 || static_cast<std::int16_t>(ld16(e + 0xE)) != owner) continue;
        const std::uint32_t ib = ld32(e + h.items), isz = ld32(e + h.items + 4);
        if (!in_ram(ib) || isz == 0 || isz > 0x1000) return 0;
        int n = 0;
        std::uint32_t k = ld32(e + h.first);
        for (int guard = 0; k != 0xFFFFFFFFu && k < 0x1000u && guard < 64 && n < most; ++guard) {
            const std::uint32_t t = ib + isz * k;
            if (ld8(t + h.worn) == 1) {
                const float w = word_float(ld32(t + h.wet)) / static_cast<float>(h.most ? h.most : 100);
                out[n++] = std::isfinite(w) ? std::clamp(w, 0.0f, 1.0f) : 0.0f;
            }
            k = ld32(t + h.next);
        }
        return n;
    }
    return 0;
}
// the limbs that are the legs' (kLimbs: the thighs and shins); the rest is the upper body's (the head too: the hair)
bool lower_limb(int i) { return i >= 7 && i <= 10; }
// a model's 48 bones in its list's order (0: not a model with the heroes' layout)
bool model_bones(std::uint32_t ch, std::uint32_t bones[48]) {
    if (!in_ram(ch)) return false;
    const std::uint32_t model = ld32(ch + g_head.model);
    if (!in_ram(model)) return false;
    std::uint32_t n = ld32(model + 4u);
    int i = 0;
    for (; i < 48 && in_ram(n); ++i) bones[i] = n, n = ld32(n + 4u);
    return i == 48 && !in_ram(n);   // exactly 48: the heroes' layout (the limbs are fitted to it)
}
// the capsules of one model (8 floats each: both ends on the screen, the radius, the nearest and farthest depth, how wet), each limb
// as wet as the thing over it
void model_capsules(const std::uint32_t bones[48], float upper, float lower, std::vector<float> &caps, int most_limbs) {
    const HeroWet &h = hero_wet_setup();
    float m[16];
    for (int i = 0; i < 16; ++i) m[i] = word_float(ld32(h.matrix + 4u * i));
    const std::uint32_t cam = ld32(h.pointer);
    if (!in_ram(cam)) return;
    const float cx = word_float(ld32(cam + h.place)), cy = word_float(ld32(cam + h.place + 4)), cz = word_float(ld32(cam + h.place + 8));
    struct P { float x, y, z; bool ok; };
    const auto project = [&](float x, float y, float z) {
        const float px = x * m[0] + y * m[4] + z * m[8] + m[12], py = x * m[1] + y * m[5] + z * m[9] + m[13];
        const float pz = x * m[2] + y * m[6] + z * m[10] + m[14], pw = x * m[3] + y * m[7] + z * m[11] + m[15];
        if (!(pw > 0.05f) || !std::isfinite(px) || !std::isfinite(py)) return P{0, 0, 0, false};
        return P{px / pw, py / pw, pz / pw, true};
    };
    const auto place = [&](int i, float out[3]) {
        if (i < 0 || i >= 48 || !in_ram(bones[i])) return false;
        for (int k = 0; k < 3; ++k) out[k] = word_float(ld32(bones[i] + 0x40u + 4u * k));
        return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
    };
    int li = -1, made = 0;
    for (const Limb &l : kLimbs) {
        ++li;
        if (made >= most_limbs) break;
        const float amount = lower_limb(li) ? lower : upper;
        if (amount < 0.02f) continue;
        float a[3], b[3];
        if (!place(l.from, a)) continue;
        if (l.to == -1) b[0] = a[0], b[1] = a[1] - 0.2f, b[2] = a[2];   // the head: from the neck up (y points down)
        else if (l.to == -2) {                                            // the skirt or the coat: down to the tails' ends
            float sm[3] = {0, 0, 0};
            int got = 0;
            for (int t = 32; t < 48; t += 3) {
                float e[3];
                if (place(t, e)) sm[0] += e[0], sm[1] += e[1], sm[2] += e[2], ++got;
            }
            if (!got) continue;
            b[0] = sm[0] / got, b[1] = sm[1] / got, b[2] = sm[2] / got;
        } else if (!place(l.to, b)) continue;
        P pa = project(a[0], a[1], a[2]), pb = project(b[0], b[1], b[2]);
        if (!pa.ok || !pb.ok) continue;
        // the radius on the screen, and the depths from the nearest to the farthest side
        float dir[3] = {a[0] - cx, a[1] - cy, a[2] - cz};
        const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        if (!(dl > 0.1f)) continue;
        for (float &v : dir) v /= dl;
        float side[3] = {dir[2], 0.0f, -dir[0]};
        const float sl = std::sqrt(side[0] * side[0] + side[2] * side[2]);
        if (sl > 1e-3f) side[0] /= sl, side[2] /= sl; else side[0] = 1.0f, side[2] = 0.0f;
        const P ps = project(a[0] + side[0] * l.radius, a[1], a[2] + side[2] * l.radius);
        if (!ps.ok) continue;
        const float r = std::hypot(ps.x - pa.x, ps.y - pa.y);
        float znear = 0.0f, zfar = 1e30f;
        for (const float *e : {a, b})
            for (const float sgn : {-1.0f, 1.0f}) {
                const P q = project(e[0] + dir[0] * l.radius * sgn, e[1] + dir[1] * l.radius * sgn, e[2] + dir[2] * l.radius * sgn);
                if (q.ok) znear = std::max(znear, q.z), zfar = std::min(zfar, q.z);
            }
        if (!(zfar < znear)) continue;
        caps.insert(caps.end(), {pa.x, pa.y, pb.x, pb.y, r, znear, zfar, amount});
        ++made;
    }
}
// v0.10.38: the hero's shadow in his own shape (Settings > Picture "Hero's shadow"; docs/GRAPHICS.md). His limbs (the wet look's,
// without the coat's capsule and the neck) are laid along the light onto the floor under his feet, and each is put on the screen
// there: two ends, its radius and the depth at each end. The picture's effects pass (gs.wgsl game_post) darkens the floor's pixels
// inside them, softer and lighter the higher the limb is over the floor. 8 floats a capsule, as the wet look's.
std::mutex g_shadow_lock;
std::vector<float> g_shadow_caps;
std::uint64_t g_shadow_frame = 0;
// v0.10.40: where the game's round shadow of the hero lies (the point under his hips on the floor, on the screen in the GS's pixels
// with the context's offset): the GS leaves out the round shadow drawn there while the hero's own shadow is on (gs.cpp heroblob)
std::atomic<float> g_feet_x{0.0f}, g_feet_y{0.0f};
std::atomic<std::uint64_t> g_feet_frame{0};
void update_hero_shadow(const std::uint32_t bones[48]) {
    const HeroWet &h = hero_wet_setup();
    float m[16];
    for (int i = 0; i < 16; ++i) m[i] = word_float(ld32(h.matrix + 4u * i));
    struct P { float x, y, z; bool ok; };
    const auto project = [&](const float *v) {
        const float px = v[0] * m[0] + v[1] * m[4] + v[2] * m[8] + m[12], py = v[0] * m[1] + v[1] * m[5] + v[2] * m[9] + m[13];
        const float pz = v[0] * m[2] + v[1] * m[6] + v[2] * m[10] + m[14], pw = v[0] * m[3] + v[1] * m[7] + v[2] * m[11] + m[15];
        if (!(pw > 0.05f) || !std::isfinite(px) || !std::isfinite(py)) return P{0, 0, 0, false};
        return P{px / pw, py / pw, pz / pw, true};
    };
    const auto place = [&](int i, float out[3]) {
        if (i < 0 || i >= 48 || !in_ram(bones[i])) return false;
        for (int k = 0; k < 3; ++k) out[k] = word_float(ld32(bones[i] + 0x40u + 4u * k));
        return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
    };
    // the floor: under the lower foot (the toes and ankles: bones 10, 11, 14, 15; y points down), 6 cm under the toe bone
    float floor_y = -1e9f;
    for (int b : {10, 11, 14, 15}) {
        float f[3];
        if (place(b, f)) floor_y = std::max(floor_y, f[1]);
    }
    std::vector<float> caps;
    if (floor_y > -1e8f) {
        floor_y += 0.06f;
        // v0.10.40: the light from nearly straight above, as the game's own round shadow (asked: "at the same position of the
        // original"); v0.10.39 had it about 50 degrees up, which threw the shape well to one side next to the game's sprite
        float L[3] = {0.12f, 1.0f, 0.08f};
        {   // the point under his hips: where the game puts its round shadow
            float hp[3];
            if (place(kLimbs[0].from, hp)) {
                hp[1] = floor_y;
                const P q = project(hp);
                if (q.ok) g_feet_x.store(q.x), g_feet_y.store(q.y), g_feet_frame.store(frame_count());
            }
        }
        const float ll = std::sqrt(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
        for (float &v : L) v /= ll;
        static const int kShadowLimbs[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10};   // (kLimbs: the torso, the shoulders, the head, the arms, the legs)
        for (int li : kShadowLimbs) {
            const Limb &l = kLimbs[li];
            float a[3], b[3];
            if (!place(l.from, a)) continue;
            if (l.to == -1) b[0] = a[0], b[1] = a[1] - 0.2f, b[2] = a[2];
            else if (!place(l.to, b)) continue;
            float fa[3], fb[3];
            const float ha = std::max(0.0f, floor_y - a[1]), hb = std::max(0.0f, floor_y - b[1]);   // how high over the floor
            for (int k = 0; k < 3; ++k) fa[k] = a[k] + L[k] * ha / L[1], fb[k] = b[k] + L[k] * hb / L[1];
            fa[1] = fb[1] = floor_y;
            const P pa = project(fa), pb = project(fb);
            if (!pa.ok || !pb.ok) continue;
            const float side[3] = {fa[0] + l.radius * 1.1f, floor_y, fa[2]};
            const float side2[3] = {fa[0], floor_y, fa[2] + l.radius * 1.1f};
            const P ps = project(side), ps2 = project(side2);
            if (!ps.ok || !ps2.ok) continue;
            const float r = std::max(std::hypot(ps.x - pa.x, ps.y - pa.y), std::hypot(ps2.x - pa.x, ps2.y - pa.y));
            const float high = 0.5f * (ha + hb);
            const float strength = std::clamp(1.1f - high / 4.0f, 0.65f, 1.0f);   // (the head's shadow a little lighter than the feet's)
            caps.insert(caps.end(), {pa.x, pa.y, pb.x, pb.y, r * (1.0f + 0.06f * high), pa.z, pb.z, strength});
        }
    }
    static const bool log = std::getenv("PS2_SHADOW_LOG") != nullptr;
    if (log && frame_count() % 60 == 0) {
        std::fprintf(stderr, "[shadow] frame %llu: floor y %.2f, %zu limbs:", static_cast<unsigned long long>(frame_count()), floor_y, caps.size() / 8);
        for (std::size_t i = 0; i + 8 <= caps.size(); i += 8)
            std::fprintf(stderr, " (%.0f,%.0f)-(%.0f,%.0f) r%.1f z%.0f/%.0f s%.2f", caps[i], caps[i + 1], caps[i + 2], caps[i + 3], caps[i + 4], caps[i + 5], caps[i + 6], caps[i + 7]);
        std::fprintf(stderr, "\n");
    }
    std::lock_guard<std::mutex> hold(g_shadow_lock);
    g_shadow_caps.swap(caps);
    g_shadow_frame = frame_count();
}
bool feet_copy(float &x, float &y) {
    if (frame_count() > g_feet_frame.load(std::memory_order_relaxed) + 10) return false;
    x = g_feet_x.load(std::memory_order_relaxed), y = g_feet_y.load(std::memory_order_relaxed);
    return true;
}
std::vector<float> shadow_copy() {
    std::lock_guard<std::mutex> hold(g_shadow_lock);
    if (frame_count() > g_shadow_frame + 10) return {};
    return g_shadow_caps;
}
bool hero_head_place(float out[3]) {   // (v0.10.41: the first-person eye) the player's head bone in the world
    // (v0.10.74: by walking the model's list: Amber's has 50 bones, her skirt, and the test for the men's 48 left her without)
    const std::uint32_t pid = ld32(g_head.player);
    if (pid > 7u) return false;
    const std::uint32_t ch = ld32(g_head.table + 4u * pid), model = in_ram(ch) ? ld32(ch + g_head.model) : 0u;
    std::uint32_t b = in_ram(model) ? ld32(model + 4u) : 0u;
    for (std::uint32_t k = 0; k < g_head.index && in_ram(b); ++k) b = ld32(b + 4u);
    if (!in_ram(b)) return false;
    for (int k = 0; k < 3; ++k) out[k] = word_float(ld32(b + 0x40u + 4u * static_cast<std::uint32_t>(k)));
    return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
}
void update_wet_look(std::uint32_t head) {
    static const bool bones_log = std::getenv("PS2_HERO_BONES_LOG") != nullptr;
    if (bones_log) log_hero_bones();
    static const bool models_log = std::getenv("PS2_ALL_BONES_LOG") != nullptr;
    if (models_log) log_all_models();
    const HeroWet &h = hero_wet_setup();
    if (!h.set) return;
    const std::uint32_t pid = ld32(g_head.player);
    if (static const bool reshape = std::getenv("PS2_SHADOW_RESHAPE") != nullptr; reshape || mesh_shadow_mode() > 0) {   // v0.10.38: the hero's shadow (v0.10.57: tests)
        std::uint32_t sb[48] = {};
        if (model_bones(ld32(g_head.table + 4u * pid), sb) && sb[g_head.index < 48 ? g_head.index : 0] == head) update_hero_shadow(sb);
    }
    float things[8] = {};
    int nthings = worn_wetness(static_cast<std::int32_t>(pid), things, 8);
    if (nthings == 0) nthings = hero_wet_each(things, 8);   // (the set by its owner not found: every thing, as before)
    float upper = nthings > 0 ? things[0] : 0.0f, lower = nthings > 1 ? things[1] : upper;
    // the eased amounts: the most of the two drives the darkening, each limb's share is its thing's over that
    if (const float forced = g_wet_force.load(std::memory_order_relaxed); forced >= 0.0f) upper = lower = forced;
    if (!g_wet_look_on.load(std::memory_order_relaxed)) upper = lower = 0.0f;
    static float shown_upper = 0.0f, shown_lower = 0.0f;
    // v0.10.35: a big step (a state loaded, a new place) is taken at once; the soaking itself still eases in
    static std::uint64_t last_frame = 0;
    const std::uint64_t now = frame_count();
    const bool jump = last_frame == 0 || now < last_frame || now > last_frame + 30;
    last_frame = now;
    const float rate = at_step_rate(0.05f);
    shown_upper = jump ? upper : shown_upper + (upper - shown_upper) * rate;
    shown_lower = jump ? lower : shown_lower + (lower - shown_lower) * rate;
    g_wet_shown = std::max(shown_upper, shown_lower);
    if (static const bool log = std::getenv("PS2_WET_LOG") != nullptr; log) {
        static int n = 0;
        if (++n % 60 == 1)
            std::fprintf(stderr, "[wet] frame %llu: the player's top %.2f, legs %.2f (shown %.2f / %.2f, %d worn)\n", static_cast<unsigned long long>(now), upper, lower,
                         shown_upper, shown_lower, nthings);
    }
    const bool show = g_wet_show.load(std::memory_order_relaxed);
    std::vector<float> caps;
    if (g_wet_shown >= 0.01f || show) {
        std::uint32_t bones[48] = {};
        const std::uint32_t ch = ld32(g_head.table + 4u * pid);
        if (!model_bones(ch, bones) || bones[g_head.index < 48 ? g_head.index : 0] != head) return;   // (another model's head)
        const float most = std::max(g_wet_shown, 1e-3f);
        model_capsules(bones, show ? 1.0f : shown_upper / most, show ? 1.0f : shown_lower / most, caps, 13);
    }
    // v0.10.35: the other heroes (the partner): their own things' wetness, their own capsules (a second pass, up to 13 limbs), eased
    // each; only characters with the heroes' 48 bones (the people around have other skeletons and no wetness)
    std::vector<float> others;
    float others_most = 0.0f;
    static float shown_npc[8][2] = {};
    if (g_wet_look_on.load(std::memory_order_relaxed)) {
        for (std::uint32_t id = 0; id < 8; ++id) {
            if (id == pid) continue;
            float t[8] = {};
            const int n = worn_wetness(static_cast<std::int32_t>(id), t, 8);
            const float up = n > 0 ? t[0] : 0.0f, lo = n > 1 ? t[1] : up;
            float &su = shown_npc[id][0], &sl = shown_npc[id][1];
            su = jump ? up : su + (up - su) * rate, sl = jump ? lo : sl + (lo - sl) * rate;
            if (std::max(su, sl) < 0.02f) continue;
            std::uint32_t bones[48] = {};
            if (!model_bones(ld32(g_head.table + 4u * id), bones)) continue;
            const int before = static_cast<int>(others.size() / 8);
            if (before >= 13) break;
            model_capsules(bones, su, sl, others, 13 - before);
            others_most = std::max(others_most, std::max(su, sl));
        }
        for (std::size_t i = 7; i < others.size(); i += 8) others[i] /= std::max(others_most, 1e-3f);   // each limb's share of the most
    }
    set_wet_look(show ? -1.0f : g_wet_shown, caps.data(), static_cast<int>(caps.size() / 8));
    set_wet_look_others(others_most, others.data(), static_cast<int>(others.size() / 8));
}
// rawdanger-recomp (v0.9.7): the hero's animation, livelier. The same call builds every bone; for the player's bones (the model's
// list, cached when its first bone comes) it adds, on the game's own animation:
//  - smoothing: a bone whose local turn jumps by more than 23 degrees in one step (a clip that snaps to the next) goes half the
//    way at each step instead;
//  - layers on the chest and the spine, turned in the world after they are built so the head and the arms follow: breathing
//    standing still, a hunch when the clothes are wet, shivering when cold (the body temperature, character +0x370), a lean
//    into turns when running.
// Only while playing with the follow camera (as the head turn). Settings > Controls > Body language (keys.ini anim_layers, on;
// v0.10.21 renamed from "Livelier hero", and more: out of breath after running, hurt, carried on by starts and stops, the shoulders
// with the breath and the cold, a glance at someone near, the head's small wandering, the hanging chains' lower joints).
std::atomic<bool> g_anim_on{[] { const char *v = std::getenv("PS2_ANIM_LAYERS"); return !(v && *v == '0'); }()};
struct HeroBones {
    std::uint32_t first = 0, lo = 0, hi = 0;
    std::uint32_t list[48] = {};
    int count = 0;
    float prev_local[48][9] = {};   // the local turn given last step (smoothing)
    bool have_prev[48] = {};
    float hips_prev[3] = {}, yaw_prev = 0.0f;
    std::uint64_t frame_prev = 0;
    float breath_phase = 0.0f, shiver_phase = 0.0f, shift_phase = 0.0f;
    float vel[3] = {}, acc[3] = {};                         // the hips' speed and its change (metres a second, eased)
    float sway_ang[6][2] = {}, sway_spd[6][2] = {};         // v0.10.0: the six hanging chains (bones 30-47 in threes): two angles each
    float idle = 0.0f, lean = 0.0f, wet = 0.0f, cold = 0.0f;   // eased
    float crouch = 0.0f;                                    // v0.10.42: how crouched (the hips over the toes), eased
    float right[3] = {1, 0, 0}, forward[3] = {0, 0, -1};    // the body's, from the shoulders (last step)
    // v0.10.21, Body language: what the body keeps from the last seconds
    float exertion = 0.0f;                                  // out of breath after running (0 ... 1, builds in ~8 s of running, ~12 s to go)
    float hurt = 0.0f;                                      // from the health under half (eased)
    float mom_ang = 0.0f, mom_spd = 0.0f;                   // the upper body carried on by a start or a stop (a spring)
    float chain_ang[6][2][2] = {}, chain_spd[6][2][2] = {}; // the hanging chains' lower two joints: a spring each, after the one above
    float gaze = 0.0f, gaze_at[3] = {};                     // glancing at someone near (weight, eased; their head)
    float idle_for = 0.0f;                                  // seconds standing
    float drift_phase[2] = {0.0f, 1.7f};                    // the head's small wandering standing still
    // v0.10.24: the body's soft parts follow the steps: the upper body gives a little with each footfall and landing (a spring
    // pushed by the hips' up and down change of speed); the hands: a tremor when cold, hurt or out of breath, the fingers' fidget
    float vy = 0.0f, bounce = 0.0f, bounce_spd = 0.0f, finger_phase = 0.0f, tremor_phase = 0.0f;
    // v0.10.37: each hanging chain moved by its own top's acceleration (a turn on the spot swings the tails, a spin flares them),
    // kicked by the thigh on its side, heavier when soaked, a breath of air standing
    float pivot_prev[6][3] = {}, pivot_vel[6][3] = {}, pivot_acc[6][3] = {};
    bool have_pivot = false;
    float breeze_phase = 0.0f;
    float thigh_avg[2] = {};   // the thighs' slow mean: only their swing kicks (sitting or crouched they stay forward, still)
};
HeroBones g_hb;
// v0.10.37: what moves a hanging chain, from the body around it (the hero's and every character's): its top's acceleration in the
// body's frame, the thigh on its side, how wet. want: the chain's top pitch (positive: the hem trails behind) and roll (positive:
// the hem toward the body's right)
struct ChainPush { float pitch, roll; };
ChainPush chain_push(const float top_acc[3], const float top_off[3], const float *forward, const float *right, float fwd_speed,
                     const float thigh_swing[2], float wet, float breeze, int c) {
    const float fa = top_acc[0] * forward[0] + top_acc[2] * forward[2];
    const float sa = top_acc[0] * right[0] + top_acc[2] * right[2];
    const float ox = top_off[0] * right[0] + top_off[2] * right[2], oz = top_off[0] * forward[0] + top_off[2] * forward[2];
    const float ol = std::sqrt(ox * ox + oz * oz);
    const float front = ol > 0.01f ? oz / ol : 0.0f, side = ol > 0.01f ? ox / ol : 0.0f;
    // the thigh on the chain's side (both for one in the middle): one swinging forward pushes a front tail forward (the hem out:
    // negative pitch), one swinging back pushes a back tail back
    const float leg = side > 0.35f ? thigh_swing[1] : side < -0.35f ? thigh_swing[0] : 0.5f * (thigh_swing[0] + thigh_swing[1]);
    float kick = 0.0f;
    if (front > 0.3f) kick = -0.9f * std::max(0.0f, leg - 0.12f) * front;
    else if (front < -0.3f) kick = 0.9f * std::max(0.0f, -leg - 0.12f) * -front;
    const float heavy = 1.0f - 0.4f * std::clamp(wet, 0.0f, 1.0f);   // soaked cloth hangs: smaller swings
    ChainPush p;
    p.pitch = std::clamp((0.06f * fwd_speed + 0.035f * fa) * heavy + kick + breeze * 0.012f * std::sin(c * 1.9f), -0.35f, 0.55f);
    p.roll = std::clamp(-0.03f * sa * heavy + breeze * 0.015f * std::sin(c * 2.7f + 1.0f), -0.3f, 0.3f);
    return p;
}
// v0.10.41: the legs as the skirt's colliders (a recording: "skirt clipping player, need to account for the legs"). The tails were only
// pulled toward a goal by a spring: walking, the trail behind (up to 0.55) pushed a front tail into the thigh swinging forward, and
// the spring's swing went past its goal. Now a front tail's pitch toward the body has a ceiling that comes down as the thigh on its
// side swings forward (0.3 standing, below 0 with the knee ahead), a back tail's a floor that goes up as the thigh swings back; the
// tail is held there (its speed stopped). Side tails keep their range. thigh_swing: the swing past the thigh's slow mean, as above.
struct PitchRange { float lo, hi; };
PitchRange leg_range(const float top_off[3], const float *forward, const float *right, const float thigh_swing[2]) {
    const float ox = top_off[0] * right[0] + top_off[2] * right[2], oz = top_off[0] * forward[0] + top_off[2] * forward[2];
    const float ol = std::sqrt(ox * ox + oz * oz);
    const float front = ol > 0.01f ? oz / ol : 0.0f, side = ol > 0.01f ? ox / ol : 0.0f;
    const float leg = side > 0.35f ? thigh_swing[1] : side < -0.35f ? thigh_swing[0] : std::max(thigh_swing[0], thigh_swing[1]);
    const float leg_back = side > 0.35f ? thigh_swing[1] : side < -0.35f ? thigh_swing[0] : std::min(thigh_swing[0], thigh_swing[1]);
    PitchRange r{-0.6f, 0.6f};
    if (front > 0.3f) r.hi = std::max(-0.55f, 0.3f - 1.4f * std::max(0.0f, leg) * front);
    if (front < -0.3f) r.lo = std::min(0.55f, -0.3f + 1.4f * std::max(0.0f, -leg_back) * -front);
    return r;
}
std::atomic<float> g_anim_gain{[] { const char *v = std::getenv("PS2_ANIM_GAIN"); return v && *v ? static_cast<float>(std::atof(v)) : 1.0f; }()};   // debug (Settings > Debug): the layers made bigger to see them
int hero_bone_index(std::uint32_t bone) {
    const std::uint32_t pid = ld32(g_head.player);
    if (pid > 7u) return -1;
    const std::uint32_t ch = ld32(g_head.table + 4u * pid);
    if (!in_ram(ch)) return -1;
    const std::uint32_t model = ld32(ch + g_head.model);
    if (!in_ram(model)) return -1;
    const std::uint32_t first = ld32(model + 4u);
    if (bone == first) {
        // a new step of the player's model: the list again (a costume change or another hero changes it)
        if (first != g_hb.first) std::fill(std::begin(g_hb.have_prev), std::end(g_hb.have_prev), false);
        g_hb.first = first, g_hb.count = 0, g_hb.lo = 0xFFFFFFFFu, g_hb.hi = 0;
        for (std::uint32_t n = first; in_ram(n) && g_hb.count < 48; n = ld32(n + 4u)) {
            g_hb.list[g_hb.count++] = n;
            g_hb.lo = std::min(g_hb.lo, n), g_hb.hi = std::max(g_hb.hi, n);
        }
        return 0;
    }
    if (first != g_hb.first || bone < g_hb.lo || bone > g_hb.hi) return -1;
    for (int i = 0; i < g_hb.count; ++i)
        if (g_hb.list[i] == bone) return i;
    return -1;
}
// v0.10.37: the cloth (the hanging chains, hair bones) in every scenario: the follow camera, the fixed cameras, the first-person
// view and the scenes, the player and everyone near; the body's own layers (breath, leans, glances...) stay with anim_live
bool physics_live() { return g_anim_on.load(std::memory_order_relaxed) && ld32(g_head.when) == g_head.when_value; }
bool anim_live() {
    if (!g_anim_on.load(std::memory_order_relaxed) || ld32(g_head.when) != g_head.when_value) return false;
    const std::uint32_t cam = ld32(g_head.pointer);
    return in_ram(cam) && ld32(cam + g_head.mode) == 0 && ms_since_cinema_bars() > 1000;
}
void bone_place(int i, float out[3]) {
    for (int k = 0; k < 3; ++k) out[k] = i < g_hb.count ? word_float(ld32(g_hb.list[i] + 0x40u + 4u * k)) : 0.0f;
}
// before the build: a snap in the bone's local turn (+0x50, +0x60, +0x70: its axes) is taken half the way
void smooth_local(int i, std::uint32_t bone) {
    float m[9];
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k) m[r * 3 + k] = word_float(ld32(bone + 0x50u + 0x10u * r + 4u * k));
    for (float v : m)
        if (!std::isfinite(v)) return;
    float *p = g_hb.prev_local[i];
    if (g_hb.have_prev[i]) {
        // the angle between the two turns: trace(P^T M) = 1 + 2 cos(angle), the rows' lengths taken out
        float tr = 0.0f, len[3];
        for (int r = 0; r < 3; ++r) {
            len[r] = std::sqrt(m[r * 3] * m[r * 3] + m[r * 3 + 1] * m[r * 3 + 1] + m[r * 3 + 2] * m[r * 3 + 2]);
            const float pl = std::sqrt(p[r * 3] * p[r * 3] + p[r * 3 + 1] * p[r * 3 + 1] + p[r * 3 + 2] * p[r * 3 + 2]);
            if (len[r] < 1e-4f || pl < 1e-4f) { g_hb.have_prev[i] = false; break; }
            tr += (m[r * 3] * p[r * 3] + m[r * 3 + 1] * p[r * 3 + 1] + m[r * 3 + 2] * p[r * 3 + 2]) / (len[r] * pl);
        }
        const float angle = std::acos(std::clamp((tr - 1.0f) * 0.5f, -1.0f, 1.0f));
        if (g_hb.have_prev[i] && angle > 0.4f && angle < 2.8f) {
            // half way: the rows mixed, then made square again (Gram-Schmidt), each at its own length
            float o[9];
            for (int k = 0; k < 9; ++k) o[k] = (m[k] + p[k]) * 0.5f;
            float *a = o, *b = o + 3, *c = o + 6;
            auto norm = [](float *v) { const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (l > 1e-6f) v[0] /= l, v[1] /= l, v[2] /= l; };
            norm(a);
            const float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
            for (int k = 0; k < 3; ++k) b[k] -= a[k] * d;
            norm(b);
            const float cr[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
            if (cr[0] * c[0] + cr[1] * c[1] + cr[2] * c[2] < 0.0f) for (int k = 0; k < 3; ++k) c[k] = -cr[k];
            else for (int k = 0; k < 3; ++k) c[k] = cr[k];
            for (int r = 0; r < 3; ++r)
                for (int k = 0; k < 3; ++k) {
                    m[r * 3 + k] = o[r * 3 + k] * len[r];
                    st32(bone + 0x50u + 0x10u * r + 4u * k, float_word(m[r * 3 + k]));
                }
        }
    }
    std::copy(m, m + 9, p);
    g_hb.have_prev[i] = true;
}
// once a step (at the hips, bone 4, built first of the body): how fast the hero goes and turns, how wet and cold
void others_step(float dt, const float player[3]);
void hero_hair_step(float dt, bool fresh);
bool player_has_hero_layout();
void anim_step() {
    const std::uint64_t now = frame_count();
    const float dt = std::clamp(static_cast<float>(now - g_hb.frame_prev) / 60.0f, 1.0f / 60.0f, 0.25f);
    const bool fresh = g_hb.frame_prev != 0 && now > g_hb.frame_prev && now - g_hb.frame_prev < 30;
    g_hb.frame_prev = now;
    if (!fresh) g_hb.have_pivot = false;   // (a gap: the chains' tops measured again from here)
    float hips[3];
    bone_place(4, hips);
    float l[3], r[3];
    bone_place(17, l), bone_place(24, r);
    float rx = r[0] - l[0], rz = r[2] - l[2];
    const float rl = std::sqrt(rx * rx + rz * rz);
    if (rl > 0.05f) {
        rx /= rl, rz /= rl;
        // forward is the right turned a quarter about the up axis; which way: toward the head's facing (its -Z axis)
        float fx = -rz, fz = rx;
        const std::uint32_t head = g_head.index < static_cast<std::uint32_t>(g_hb.count) ? g_hb.list[g_head.index] : 0;
        if (head && fx * -word_float(ld32(head + 0x30)) + fz * -word_float(ld32(head + 0x38)) < 0.0f) fx = -fx, fz = -fz, rx = -rx, rz = -rz;
        g_hb.right[0] = rx, g_hb.right[1] = 0.0f, g_hb.right[2] = rz;
        g_hb.forward[0] = fx, g_hb.forward[1] = 0.0f, g_hb.forward[2] = fz;
    }
    const float yaw = std::atan2(g_hb.forward[0], g_hb.forward[2]);
    float speed = 0.0f, turn = 0.0f;
    if (fresh) {
        const float dx = hips[0] - g_hb.hips_prev[0], dz = hips[2] - g_hb.hips_prev[2];
        speed = std::sqrt(dx * dx + dz * dz) / dt;
        float dy = yaw - g_hb.yaw_prev;
        while (dy > 3.14159265f) dy -= 6.28318531f;
        while (dy < -3.14159265f) dy += 6.28318531f;
        turn = dy / dt;
    }
    if (fresh) {
        float v[3] = {(hips[0] - g_hb.hips_prev[0]) / dt, 0.0f, (hips[2] - g_hb.hips_prev[2]) / dt};
        for (int k = 0; k < 3; k += 2) {
            if (!std::isfinite(v[k]) || std::fabs(v[k]) > 20.0f) v[k] = 0.0f;
            const float before = g_hb.vel[k];
            g_hb.vel[k] += (v[k] - g_hb.vel[k]) * std::min(1.0f, dt * 8.0f);
            g_hb.acc[k] = (g_hb.vel[k] - before) / dt;
        }
        // the hanging chains: a spring each, pushed back by the speed and by the acceleration of the chain's own top (v0.10.37:
        // was the hips': a turn on the spot left the tails still; now the tails lag a turn and flare out in a spin), kicked by the
        // thighs, heavier when soaked, a breath of air standing
        const float fwd_speed = g_hb.vel[0] * g_hb.forward[0] + g_hb.vel[2] * g_hb.forward[2];
        float thigh[2] = {0.0f, 0.0f};   // (the left and right thigh's swing: knee ahead of the hip, over the thigh's length)
        for (int s = 0; s < 2 && g_hb.count >= 16; ++s) {
            float hp[3], kn[3];
            bone_place(8 + 4 * s, hp), bone_place(9 + 4 * s, kn);
            const float d[3] = {kn[0] - hp[0], kn[1] - hp[1], kn[2] - hp[2]};
            const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            const float side = (hp[0] - hips[0]) * g_hb.right[0] + (hp[2] - hips[2]) * g_hb.right[2];
            if (l > 0.05f && std::isfinite(l)) thigh[side > 0.0f ? 1 : 0] = (d[0] * g_hb.forward[0] + d[2] * g_hb.forward[2]) / l;
        }
        for (int s = 0; s < 2; ++s) {
            g_hb.thigh_avg[s] += (thigh[s] - g_hb.thigh_avg[s]) * std::min(1.0f, dt * (g_hb.have_pivot ? 1.2f : 1000.0f));
            thigh[s] -= g_hb.thigh_avg[s];
        }
        g_hb.breeze_phase = std::fmod(g_hb.breeze_phase + dt * 0.8f, 6.28318531f);
        const float breeze = g_hb.idle * (0.5f + 0.5f * std::sin(g_hb.breeze_phase) * std::sin(g_hb.breeze_phase * 0.37f + 1.0f));
        const float wet_cloth = g_hb.wet;
        for (int c = 0; c < 6 && 30 + 3 * c < g_hb.count; ++c) {
            float top[3];
            bone_place(30 + 3 * c, top);
            for (int k = 0; k < 3; ++k) {
                float v = g_hb.have_pivot ? (top[k] - g_hb.pivot_prev[c][k]) / dt : 0.0f;
                if (!std::isfinite(v) || std::fabs(v) > 20.0f) v = 0.0f;
                const float before = g_hb.pivot_vel[c][k];
                g_hb.pivot_vel[c][k] += (v - g_hb.pivot_vel[c][k]) * std::min(1.0f, dt * 8.0f);
                g_hb.pivot_acc[c][k] = g_hb.have_pivot ? std::clamp((g_hb.pivot_vel[c][k] - before) / dt, -40.0f, 40.0f) : 0.0f;
                g_hb.pivot_prev[c][k] = top[k];
            }
            const float off[3] = {top[0] - hips[0], top[1] - hips[1], top[2] - hips[2]};
            const ChainPush push = chain_push(g_hb.pivot_acc[c], off, g_hb.forward, g_hb.right, fwd_speed, thigh, wet_cloth,
                                              breeze + 0.6f * std::sin(g_hb.breath_phase + c) * g_hb.idle, c);
            const float want[2] = {push.pitch, push.roll};
            for (int k = 0; k < 2; ++k) {
                // stiffness 40, damping 7: a swing of about a second that settles (soaked: damped more, it settles sooner)
                const float force = (want[k] - g_hb.sway_ang[c][k]) * 40.0f - g_hb.sway_spd[c][k] * (7.0f + 4.0f * wet_cloth);
                g_hb.sway_spd[c][k] += force * dt;
                g_hb.sway_ang[c][k] = std::clamp(g_hb.sway_ang[c][k] + g_hb.sway_spd[c][k] * dt, -0.6f, 0.6f);
            }
            const PitchRange legs = leg_range(off, g_hb.forward, g_hb.right, thigh);   // v0.10.41: the thighs hold the tail out
            if (g_hb.sway_ang[c][0] > legs.hi) g_hb.sway_ang[c][0] = legs.hi, g_hb.sway_spd[c][0] = std::min(g_hb.sway_spd[c][0], 0.0f);
            if (g_hb.sway_ang[c][0] < legs.lo) g_hb.sway_ang[c][0] = legs.lo, g_hb.sway_spd[c][0] = std::max(g_hb.sway_spd[c][0], 0.0f);
        }
        g_hb.have_pivot = true;
        static const bool cloth_log = std::getenv("PS2_CLOTH_LOG") != nullptr;
        if (cloth_log && now % 10 == 0)
            std::fprintf(stderr, "[cloth] frame %llu hero: speed %.2f thighs %+.2f %+.2f wet %.2f, tails pitch %+.3f %+.3f %+.3f %+.3f %+.3f %+.3f roll %+.3f %+.3f\n",
                         static_cast<unsigned long long>(now), fwd_speed, thigh[0], thigh[1], wet_cloth, g_hb.sway_ang[0][0], g_hb.sway_ang[1][0],
                         g_hb.sway_ang[2][0], g_hb.sway_ang[3][0], g_hb.sway_ang[4][0], g_hb.sway_ang[5][0], g_hb.sway_ang[0][1], g_hb.sway_ang[1][1]);
    }
    if (fresh) {
        // v0.10.24: the hips' up and down (y down): a footfall or a landing pushes the upper body's spring
        float vy = (hips[1] - g_hb.hips_prev[1]) / dt;
        if (!std::isfinite(vy) || std::fabs(vy) > 15.0f) vy = 0.0f;
        const float before = g_hb.vy;
        g_hb.vy += (vy - g_hb.vy) * std::min(1.0f, dt * 10.0f);
        const float ay = (g_hb.vy - before) / dt;
        const float force = (std::clamp(0.0035f * ay, -0.05f, 0.05f) - g_hb.bounce) * 70.0f - g_hb.bounce_spd * 8.0f;
        g_hb.bounce_spd += force * dt;
        g_hb.bounce = std::clamp(g_hb.bounce + g_hb.bounce_spd * dt, -0.06f, 0.06f);
    }
    g_hb.finger_phase = std::fmod(g_hb.finger_phase + dt * 0.9f, 6.28318531f);
    g_hb.tremor_phase = std::fmod(g_hb.tremor_phase + dt * 6.28318531f * 9.0f, 6.28318531f);
    std::copy(hips, hips + 3, g_hb.hips_prev);
    g_hb.yaw_prev = yaw;
    if (!std::isfinite(speed) || speed > 20.0f) speed = 0.0f;
    if (!std::isfinite(turn)) turn = 0.0f;
    const float ease = std::min(1.0f, dt * 3.0f);
    g_hb.idle += ((speed < 0.25f ? 1.0f : 0.0f) - g_hb.idle) * ease;
    {   // v0.10.42 (asked: "crouch animations have body language applied?"): the hips' height over the lowest toe (y down); standing
        // about 0.9 m, crouched 0.5 m or less
        float toe = -1e9f;
        for (int b : {10, 11, 14, 15})
            if (b < g_hb.count) { float p[3]; bone_place(b, p); if (std::isfinite(p[1])) toe = std::max(toe, p[1]); }
        const float h = toe > -1e8f ? toe - hips[1] : 1.0f;
        const float want = std::isfinite(h) ? std::clamp((0.78f - h) / 0.26f, 0.0f, 1.0f) : 0.0f;
        g_hb.crouch += (want - g_hb.crouch) * std::min(1.0f, dt * 4.0f);
    }
    g_hb.lean += (std::clamp(turn * std::min(speed, 6.0f) * 0.02f, -0.14f, 0.14f) - g_hb.lean) * ease;
    const float w = hero_wetness();
    g_hb.wet += ((w > 0.0f ? w : 0.0f) - g_hb.wet) * std::min(1.0f, dt * 0.5f);
    // the body temperature: 30000 warm; the HUD's arrow is blue from about two thirds down
    const std::uint32_t pid = ld32(g_head.player), ch = ld32(g_head.table + 4u * pid);
    const float temp = in_ram(ch) ? word_float(ld32(ch + 0x370)) : 30000.0f;   // (v0.10.66: a float, as the health: read as a whole number until now, so nobody was ever cold or hurt here)
    g_hb.cold += (std::clamp((24000.0f - temp) / 10000.0f, 0.0f, 1.0f) - g_hb.cold) * std::min(1.0f, dt * 0.5f);
    // v0.10.21, Body language. Out of breath: running (over 2.5 m/s) builds it, standing or walking lets it go
    const float fwd_speed_now = g_hb.vel[0] * g_hb.forward[0] + g_hb.vel[2] * g_hb.forward[2];
    const float fwd_acc_now = g_hb.acc[0] * g_hb.forward[0] + g_hb.acc[2] * g_hb.forward[2];
    if (speed > 2.5f) g_hb.exertion = std::min(1.0f, g_hb.exertion + dt * 0.12f * std::min(speed / 4.0f, 1.5f));
    else g_hb.exertion = std::max(0.0f, g_hb.exertion - dt / 12.0f);
    g_hb.idle_for = speed < 0.25f ? g_hb.idle_for + dt : 0.0f;
    // hurt: the health (character +0x368) under half its most (+0x36C)
    {
        const float hp = in_ram(ch) ? word_float(ld32(ch + 0x368)) : 0.0f, most = in_ram(ch) ? word_float(ld32(ch + 0x36C)) : 0.0f;
        const float want = most > 0.5f && most < 1e6f && hp >= 0.0f ? std::clamp((0.5f - hp / most) / 0.4f, 0.0f, 1.0f) : 0.0f;
        g_hb.hurt += (want - g_hb.hurt) * std::min(1.0f, dt * 0.7f);
    }
    // the upper body carried on by a start or a stop: a spring pushed by the change of speed (a stop tips it forward, a start back)
    if (fresh) {
        const float push = std::clamp(-0.012f * fwd_acc_now, -0.06f, 0.09f);
        const float force = (push - g_hb.mom_ang) * 55.0f - g_hb.mom_spd * 9.0f;
        g_hb.mom_spd += force * dt;
        g_hb.mom_ang = std::clamp(g_hb.mom_ang + g_hb.mom_spd * dt, -0.12f, 0.15f);
        // the hanging chains' lower joints: each follows the joint above it, later and looser (the hem whips, then settles)
        for (int c = 0; c < 6; ++c)
            for (int j = 0; j < 2; ++j)
                for (int k = 0; k < 2; ++k) {
                    const float above = j == 0 ? g_hb.sway_ang[c][k] : g_hb.chain_ang[c][0][k];
                    const float stiff = j == 0 ? 26.0f : 18.0f, damp = j == 0 ? 5.0f : 4.0f;
                    const float force2 = (above * 0.55f - g_hb.chain_ang[c][j][k]) * stiff - g_hb.chain_spd[c][j][k] * damp;
                    g_hb.chain_spd[c][j][k] += force2 * dt;
                    g_hb.chain_ang[c][j][k] = std::clamp(g_hb.chain_ang[c][j][k] + g_hb.chain_spd[c][j][k] * dt, -0.5f, 0.5f);
                }
    }
    (void)fwd_speed_now;
    // a glance at someone near: standing a moment, the nearest character within 3.5 m and in front (not behind)
    {
        float best = 3.5f * 3.5f, at[3] = {};
        bool found = false;
        if (g_hb.idle_for > 1.2f && g_head.table && in_ram(ch)) {
            for (std::uint32_t n = 0; n < 235; ++n) {
                const std::uint32_t o = ld32(g_head.table + 4u * n);
                if (!in_ram(o) || o == ch || !in_ram(ld32(o + g_head.model))) continue;
                const float ox = word_float(ld32(o + 0x40)), oy = word_float(ld32(o + 0x44)), oz = word_float(ld32(o + 0x48));
                if (!std::isfinite(ox) || !std::isfinite(oz)) continue;
                const float dx = ox - hips[0], dz = oz - hips[2], d2 = dx * dx + dz * dz;
                if (d2 < 0.25f || d2 >= best) continue;
                if ((dx * g_hb.forward[0] + dz * g_hb.forward[2]) < -0.2f * std::sqrt(d2)) continue;   // behind him
                best = d2, at[0] = ox, at[1] = oy - 1.5f, at[2] = oz, found = true;
            }
        }
        if (found) std::copy(at, at + 3, g_hb.gaze_at);
        g_hb.gaze += ((found ? 0.75f : 0.0f) - g_hb.gaze) * std::min(1.0f, dt * 1.5f);
    }
    g_hb.drift_phase[0] = std::fmod(g_hb.drift_phase[0] + dt * 0.37f, 6.28318531f);
    g_hb.drift_phase[1] = std::fmod(g_hb.drift_phase[1] + dt * 0.23f, 6.28318531f);
    // v0.10.22: the characters near, and the player's hair where the model has it
    others_step(dt, hips);
    hero_hair_step(dt, fresh);
    // breathing: faster and deeper out of breath, hurt or cold (a breath every 4.2 s standing, down to about 1.3)
    const float period = std::max(1.3f, 4.2f - 1.6f * g_hb.cold - 2.4f * g_hb.exertion - 0.8f * g_hb.hurt);
    g_hb.breath_phase = std::fmod(g_hb.breath_phase + dt * 6.28318531f / period, 6.28318531f);
    g_hb.shiver_phase = std::fmod(g_hb.shiver_phase + dt * 6.28318531f * 7.3f, 6.28318531f);
    g_hb.shift_phase = std::fmod(g_hb.shift_phase + dt * 6.28318531f / 7.0f, 6.28318531f);   // a shift of weight every 7 s
}
// a turn of the bone's axes about the body's right axis (pitch: positive leans forward), its forward axis (roll) and up (yaw)
void body_turn_axes(std::uint32_t bone, const float *right, const float *forward, float pitch, float roll, float yaw);
void body_turn(std::uint32_t bone, float pitch, float roll, float yaw) { body_turn_axes(bone, g_hb.right, g_hb.forward, pitch, roll, yaw); }
void body_turn_axes(std::uint32_t bone, const float *right, const float *forward, float pitch, float roll, float yaw) {
    if (std::fabs(pitch) > 1e-5f) {
        // which way is forward: the up direction (y down: (0,-1,0)) turned by a small positive angle must move forward
        const float *ax = right;
        const float up[3] = {0.0f, -1.0f, 0.0f};
        const float moved[3] = {ax[1] * up[2] - ax[2] * up[1], ax[2] * up[0] - ax[0] * up[2], ax[0] * up[1] - ax[1] * up[0]};
        const float sign = moved[0] * forward[0] + moved[2] * forward[2] >= 0.0f ? 1.0f : -1.0f;
        rotate_rows(bone, ax, pitch * sign);
    }
    if (std::fabs(roll) > 1e-5f) {
        // positive roll: the top toward the side the heading turns to when its angle grows, (cos, -sin) of it = (forward z, -forward x)
        const float *ax = forward;
        const float up[3] = {0.0f, -1.0f, 0.0f};
        const float moved[3] = {ax[1] * up[2] - ax[2] * up[1], ax[2] * up[0] - ax[0] * up[2], ax[0] * up[1] - ax[1] * up[0]};
        const float sign = moved[0] * forward[2] - moved[2] * forward[0] >= 0.0f ? 1.0f : -1.0f;
        rotate_rows(bone, ax, roll * sign);
    }
    if (std::fabs(yaw) > 1e-5f) {
        const float up[3] = {0.0f, 1.0f, 0.0f};
        rotate_rows(bone, up, yaw);
    }
}
// a turn of the bone about `axis` that moves the point `to` (from the bone's place) toward `dir` for a positive amount
void turn_toward(std::uint32_t bone, const float axis[3], const float to[3], const float dir[3], float amount) {
    if (std::fabs(amount) < 1e-5f) return;
    const float m[3] = {axis[1] * to[2] - axis[2] * to[1], axis[2] * to[0] - axis[0] * to[2], axis[0] * to[1] - axis[1] * to[0]};
    rotate_rows(bone, axis, m[0] * dir[0] + m[1] * dir[1] + m[2] * dir[2] >= 0.0f ? amount : -amount);
}
float breath_now() {   // -1 ... 1 scaled: how far into a breath (deeper out of breath, hurt or cold; smaller walking)
    return std::sin(g_hb.breath_phase) * (0.4f + 0.6f * std::max(g_hb.idle, g_hb.exertion)) * (1.0f + 0.5f * g_hb.cold + 1.6f * g_hb.exertion + 0.6f * g_hb.hurt);
}
void anim_layers(int i, std::uint32_t bone) {
    const float g = g_anim_gain.load(std::memory_order_relaxed);
    if (i == 5) {   // the spine: the lean into turns, half the hunch, the weight shifting standing still, carried on by starts and stops
        // (v0.10.42, crouched: the standing weight shift mostly gone, a small balancing sway from foot to foot instead, a little
        // quicker and uneven, and the breath seen in the back)
        const float c = g_hb.crouch;
        const float shift = std::sin(g_hb.shift_phase) * 0.025f * g_hb.idle * (1.0f - 0.75f * c);
        const float balance = c * g_hb.idle * (0.010f * std::sin(g_hb.drift_phase[1] * 9.0f) + 0.005f * std::sin(g_hb.drift_phase[0] * 13.0f));
        const float back_breath = c * breath_now() * 0.010f;
        body_turn(bone, (0.05f * g_hb.wet + g_hb.mom_ang + 0.05f * g_hb.hurt + 0.03f * g_hb.exertion * g_hb.idle + back_breath) * g, (g_hb.lean + shift + balance) * g, 0.0f);
    } else if (i >= 30 && i < 48) {   // a hanging chain (coat tails, the skirt): its first joint's spring, then the two below it
        const int c = (i - 30) / 3, j = (i - 30) % 3;
        if (j == 0) body_turn(bone, g_hb.sway_ang[c][0] * g, g_hb.sway_ang[c][1] * g, 0.0f);
        else body_turn(bone, g_hb.chain_ang[c][j - 1][0] * g, g_hb.chain_ang[c][j - 1][1] * g, 0.0f);
    } else if (i == 6) {   // the chest: breathing, the hunch, the shiver
        const float breath = breath_now() * 0.018f;
        // v0.10.42 (a recording: "trembiling should be more subtle"): under half as wide (0.012 rad before), and in waves: a burst
        // every four seconds or so, nearly still between, as a body shivers
        const float wave = 0.5f + 0.5f * std::sin(g_hb.drift_phase[0] * 4.0f + 0.7f * std::sin(g_hb.drift_phase[1] * 5.0f));
        const float shiver = g_hb.cold * 0.005f * (0.25f + 0.75f * wave * wave);
        body_turn(bone, (breath + g_hb.bounce + 0.06f * g_hb.wet + 0.04f * g_hb.cold + 0.06f * g_hb.hurt) * g, shiver * g * std::sin(g_hb.shiver_phase * 1.7f),
                  shiver * g * std::sin(g_hb.shiver_phase));
    } else if (i == 16 || i == 23) {   // the collarbones: the shoulders rise with each breath, and are drawn up when cold
        float a[3], b[3];
        bone_place(i, a), bone_place(i + 1, b);
        const float to[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
        const float up[3] = {0.0f, -1.0f, 0.0f};   // (y down)
        const float lift = (0.035f * std::max(0.0f, breath_now()) * (0.3f + g_hb.exertion) + 0.06f * g_hb.cold) * g;
        turn_toward(bone, g_hb.forward, to, up, lift);
    } else if (i == 19 || i == 26) {   // v0.10.24, the wrists: a fine tremor when cold, hurt or out of breath (about 9 a second)
        // (v0.10.42: subtler, about 40 % of v0.10.24's, coming and going with the chest's shiver waves)
        const float wave = 0.5f + 0.5f * std::sin(g_hb.drift_phase[0] * 4.0f + 0.7f * std::sin(g_hb.drift_phase[1] * 5.0f));
        const float amount = (0.008f * g_hb.cold * (0.3f + 0.7f * wave) + 0.005f * g_hb.hurt + 0.0025f * g_hb.exertion) * g;
        if (amount > 1e-4f) {
            float axis[3] = {word_float(ld32(bone + 0x10)), word_float(ld32(bone + 0x14)), word_float(ld32(bone + 0x18))};
            const float l = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
            if (l > 0.5f && std::isfinite(l)) {
                for (float &a : axis) a /= l;
                rotate_rows(bone, axis, amount * std::sin(g_hb.tremor_phase + (i == 26 ? 1.3f : 0.0f)));
            }
        }
    } else if (i == 20 || i == 27) {   // v0.10.24, the fingers: a slow fidget standing (a few degrees, each hand its own time)
        const float amount = 0.07f * g_hb.idle * (1.0f - 0.7f * g_hb.cold) * g;
        if (amount > 1e-4f) {
            float axis[3] = {word_float(ld32(bone + 0x10)), word_float(ld32(bone + 0x14)), word_float(ld32(bone + 0x18))};
            const float l = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
            if (l > 0.5f && std::isfinite(l)) {
                for (float &a : axis) a /= l;
                const float t = g_hb.finger_phase + (i == 27 ? 2.1f : 0.0f);
                rotate_rows(bone, axis, amount * (0.6f * std::sin(t) + 0.4f * std::sin(t * 2.3f + 0.7f)));
            }
        }
    }
}
// rawdanger-recomp v0.10.22: Body language for every character near the player, the other heroes included when they are the player.
// The models differ (the heroes: 48 bones; the guests: 20 to 27; a few: 11), so each model's parts are found from its tree once:
// the hips (a root with three or more children), the spine up to the head (from the hips, the child highest up, to the end), the
// chest (the spine bone the arms hang from), the arms' first bones, and the hanging chains: the hips' children that are not legs
// or the spine (a skirt, coat tails) and the head's children (hair, where a model has it: the heroes have none; a model whose hair
// hangs on bones gets it swinging). Each character near (12 m, up to 24) gets breathing, a weight shift standing, a glance at the
// player when he is close and in front, and springs on its chains (moved by its own speed, the hair also by the head's turn).
struct Roles {
    bool ok = false;
    std::uint64_t read_at = 0;   // the frame it was read (one that found no head or arms is read again a second later)
    std::uint32_t first = 0;   // the first bone's address (a model loaded later at the same address is read again)
    int count = 0, hips = -1, spine = -1, chest = -1, head = -1, arm_l = -1, arm_r = -1;
    std::vector<std::vector<int>> chains;   // each: its bones from the top
    std::vector<int> hair;                  // which chains hang from the head
    int leg[2][2] = {{-1, -1}, {-1, -1}};   // v0.10.37: the two legs' first two bones (the thigh: hip, knee)
};
std::unordered_map<std::uint32_t, Roles> g_roles;   // by the model's address
const Roles &model_roles(std::uint32_t model) {
    auto it = g_roles.find(model);
    std::uint32_t bones[96] = {};
    int n = 0;
    for (std::uint32_t b = ld32(model + 4u); n < 96 && in_ram(b); b = ld32(b + 4u)) bones[n++] = b;
    if (it != g_roles.end() && it->second.count == n && it->second.first == bones[0] && (it->second.ok || frame_count() - it->second.read_at < 60))
        return it->second;
    Roles r;
    r.count = n;
    r.first = bones[0];
    r.read_at = frame_count();
    int parent[96];
    std::vector<int> kids[96];
    for (int i = 0; i < n; ++i) {
        parent[i] = -1;
        const std::uint32_t pb = ld32(bones[i]);
        for (int j = 0; j < n; ++j) if (bones[j] == pb) parent[i] = j;
        if (parent[i] >= 0) kids[parent[i]].push_back(i);
    }
    const auto y = [&](int i) { return word_float(ld32(bones[i] + 0x44u)); };   // (y down)
    // v0.10.23: the roles are read from where the bones are; a model seen before its bones were built (a scene that has just loaded:
    // every bone at the same place) is read again later, not kept as "no head, no arms" (v0.10.22 kept it: the layers went off)
    {
        // v0.10.37: the bones left at the model's origin (the roots before the hips: x and z exactly 0) are not counted. They made
        // the span the height the character stands at: on the bridge (14.7 m up) every model was "not built yet" for good, and
        // everyone above 10 m lost the layers, the skirts' springs and the soft regions
        float lo = 1e9f, hi = -1e9f;
        int counted = 0;
        for (int i = 0; i < n; ++i) {
            const float v = y(i), vx = word_float(ld32(bones[i] + 0x40u)), vz = word_float(ld32(bones[i] + 0x48u));
            if (!std::isfinite(v) || !std::isfinite(vx) || !std::isfinite(vz)) { lo = 1e9f; break; }
            if (vx == 0.0f && vz == 0.0f) continue;
            lo = std::min(lo, v), hi = std::max(hi, v), ++counted;
        }
        if (!(counted * 2 >= n && hi - lo > 0.3f && hi - lo < 10.0f)) {
            static Roles not_yet;
            not_yet = Roles{};
            not_yet.count = -1;
            return not_yet;
        }
    }
    // v0.10.37: the roles from the tree alone (v0.10.23-v0.10.36 took "up" from where the bones were: a hero wading or crouched
    // in the flooded hall had his head taken for an arm, the partner no spine at all, and both lost their layers there)
    int size[96];
    for (int i = n - 1; i >= 0; --i) {   // (a bone's subtree: itself and below; children come after their parent in the list)
        size[i] = 1;
        for (int k : kids[i]) size[i] += k > i ? size[k] : 1;
    }
    const auto has_branch = [&](int top) {   // a bone with three or more children in the subtree (the chest)
        std::vector<int> todo{top};
        for (std::size_t q = 0; q < todo.size() && q < 96; ++q) {
            if (kids[todo[q]].size() >= 3) return true;
            for (int k : kids[todo[q]]) todo.push_back(k);
        }
        return false;
    };
    for (int i = 0; i < n && r.hips < 0; ++i) {
        if (kids[i].size() < 3) continue;
        int branches = 0;
        for (int k : kids[i]) branches += has_branch(k) ? 1 : 0;
        if (branches == 1) r.hips = i;   // (one of its children leads to the chest; a root over the hips has the hips below)
    }
    if (r.hips >= 0) {
        // the spine: from the hips, the child that leads to the chest, then on to the chest (a bone with three or more children);
        // the head is the chest's child with the smallest subtree (the arms have five or more bones; a head with hair, a few)
        std::vector<int> spine;
        int at = -1;
        for (int k : kids[r.hips]) if (has_branch(k)) at = k;
        for (int guard = 0; guard < 8 && at >= 0; ++guard) {
            spine.push_back(at);
            if (kids[at].size() >= 3) {
                int head = -1;
                for (int k : kids[at]) if (head < 0 || size[k] < size[head]) head = k;
                if (head >= 0) spine.push_back(head);
                break;
            }
            int next = -1;
            for (int k : kids[at]) if (has_branch(k)) next = k;
            at = next;
        }
        for (int k : spine) if (kids[k].size() >= 3 && r.chest < 0) r.chest = k;
        if (r.chest >= 0 && spine.size() >= 2) {
            const auto at_chest = std::find(spine.begin(), spine.end(), r.chest);
            r.head = (at_chest != spine.end() && at_chest + 1 != spine.end()) ? *(at_chest + 1) : -1;
            for (int k : spine) { if (k == r.chest) break; r.spine = k; }
            for (int k : kids[r.chest]) {
                if (k == r.head || std::find(spine.begin(), spine.end(), k) != spine.end()) continue;
                if (r.arm_l < 0) r.arm_l = k; else if (r.arm_r < 0) r.arm_r = k;
            }
            // chains: the hips' children that are not the spine and do not reach the feet; the head's children
            const auto chain_from = [&](int top) {
                std::vector<int> c{top};
                for (int guard = 0; guard < 6 && kids[c.back()].size() == 1; ++guard) c.push_back(kids[c.back()][0]);
                return c;
            };
            // the legs: the two longest chains of three or more bones from the hips (a hero's coat tails are three bones too, but
            // shorter); the rest hang
            const auto length = [&](const std::vector<int> &c) {
                float l = 0.0f;
                int from = r.hips;
                for (int b : c) {
                    float d2 = 0.0f;
                    for (int k = 0; k < 3; ++k) {
                        const float d = word_float(ld32(bones[b] + 0x40u + 4u * k)) - word_float(ld32(bones[from] + 0x40u + 4u * k));
                        d2 += d * d;
                    }
                    l += std::sqrt(d2), from = b;
                }
                return l;
            };
            std::vector<std::pair<float, std::vector<int>>> below;
            for (int k : kids[r.hips]) {
                if (std::find(spine.begin(), spine.end(), k) != spine.end()) continue;
                std::vector<int> c = chain_from(k);
                if (c.size() == 1 && !kids[k].empty()) continue;  // something with branches
                below.push_back({c.size() >= 3 ? length(c) : 0.0f, c});
            }
            std::sort(below.begin(), below.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
            for (std::size_t b = 0; b < below.size(); ++b)
                if (b >= 2 || below[b].first <= 0.0f) r.chains.push_back(below[b].second);
                else if (below[b].second.size() >= 2) r.leg[b][0] = below[b].second[0], r.leg[b][1] = below[b].second[1];
            if (r.head >= 0)
                for (int k : kids[r.head]) {
                    r.hair.push_back(static_cast<int>(r.chains.size()));
                    r.chains.push_back(chain_from(k));
                }
            if (r.chains.size() > 12) r.chains.resize(12);
            r.ok = r.head >= 0 && r.arm_l >= 0 && r.arm_r >= 0;
        }
    }
    static const bool log = std::getenv("PS2_ALL_BONES_LOG") != nullptr;
    if (log && (it == g_roles.end() || it->second.ok != r.ok || it->second.first != r.first))
        std::fprintf(stderr, "[body] model %06X: %d bones, hips %d spine %d chest %d head %d arms %d/%d, %zu chains (%zu on the head)%s\n", model, n, r.hips,
                     r.spine, r.chest, r.head, r.arm_l, r.arm_r, r.chains.size(), r.hair.size(), r.ok ? "" : ": left as the game makes it");
    return g_roles[model] = r;
}
// v0.10.42 (asked: "lip dubbing"): the lips of whoever speaks. Reverse engineered: the message windows (a list from 0x629720,
// +4 the next) keep the line shown at +0x6C, how many wait at +0x74 and the lines at +0x78 (0x58 bytes each, +4 the record: +0 the
// flags, low byte the speaking character's number, 0xFF the player's, byte 2 the kind, 2 a choice; +4 the text; +8 the voice's
// name). A new record starts the line; the mouth then follows its text letter by letter at a speaking pace (about 14 letters a
// second, a pause at a comma and a longer one at a full stop): open on a vowel (a most, i least), shut on m, b and p, nearly shut
// on f and v, half on the other consonants, almost shut between words. It works for voiced and unvoiced (dubbed) lines alike; a
// line waiting for Cross keeps the mouth shut once its text is said. PS2_TALK="WINDOWS,PLAYER" (Raw Danger US: "629720,48F3E4").
namespace talk {
struct Spec { bool set = false; std::uint32_t windows = 0, player = 0; };
const Spec &spec() {
    static const Spec s = [] {
        Spec r;
        unsigned long a = 0, b = 0;
        if (const char *e = std::getenv("PS2_TALK"); e && std::sscanf(e, "%lx,%lx", &a, &b) == 2) r = {true, static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(b)};
        return r;
    }();
    return s;
}
struct Line { std::uint32_t record = 0; int who = -1; std::string text; std::vector<float> at; std::uint64_t start = 0; };
Line g_line;
std::uint64_t g_polled = ~0ull;
void poll() {
    const Spec &s = spec();
    if (!s.set || g_polled == g_frames) return;
    g_polled = g_frames;
    std::uint32_t w = ld32(s.windows);
    for (int n = 0; n < 4 && w >= 0x100000u && w < 0x2000000u; ++n, w = ld32(w + 4)) {
        const std::uint32_t line = ld32(w + 0x6C);
        if (ld32(w + 0x74) == 0 || line >= 32) continue;
        const std::uint32_t rec = ld32(w + 0x78 + line * 0x58 + 4);
        if (rec < 0x100000u || rec >= 0x2000000u) continue;
        const std::uint32_t flags = ld32(rec);
        if (((flags >> 16) & 0xFFu) == 2u) continue;   // (a choice: shown, not said)
        if (rec == g_line.record) return;
        Line l;
        l.record = rec, l.start = g_frames;
        l.who = static_cast<int>((flags & 0xFFu) == 0xFFu ? ld32(s.player) & 0xFFu : flags & 0xFFu);
        const std::uint32_t t = ld32(rec + 4);
        for (std::uint32_t i = 0; i < 300 && t >= 0x100000u && t + i < 0x2000000u; ++i) {
            const char ch = static_cast<char>(ld8(t + i));
            if (!ch) break;
            l.text.push_back(ch);
        }
        float when = 0.0f;   // (seconds: each letter's start)
        for (char ch : l.text) {
            l.at.push_back(when);
            when += (ch == '.' || ch == '!' || ch == '?') ? 0.30f : (ch == ',' || ch == ';' || ch == ':') ? 0.18f : ch == '\n' ? 0.05f : 1.0f / 14.0f;
        }
        l.at.push_back(when);
        g_line = std::move(l);
        static const bool log = std::getenv("PS2_TALK_LOG") != nullptr;
        if (log) std::fprintf(stderr, "[talk] frame %llu character %d says (%.1f s): %s\n", static_cast<unsigned long long>(g_frames), g_line.who, when, g_line.text.c_str());
        return;
    }
}
float shape(char ch) {
    switch (ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch) {
    case 'a': return 1.0f;
    case 'o': return 0.85f;
    case 'e': return 0.7f;
    case 'u': return 0.55f;
    case 'i': case 'y': return 0.5f;
    case 'm': case 'b': case 'p': return 0.0f;
    case 'f': case 'v': return 0.15f;
    case ' ': return 0.1f;
    case '.': case ',': case '!': case '?': case ';': case ':': case '\n': case '-': return 0.0f;
    default: return ch >= 0 && std::isalpha(static_cast<unsigned char>(ch)) ? 0.35f : 0.1f;
    }
}
// how open this character's mouth should be now (0 ... 1)
float mouth(int who) {
    if (who < 0 || who != g_line.who || g_line.text.empty()) return 0.0f;
    const float t = static_cast<float>(g_frames - g_line.start) / 60.0f - 0.15f;   // (the window opens first)
    if (t < 0.0f || t >= g_line.at.back()) return 0.0f;
    const std::size_t i = static_cast<std::size_t>(std::upper_bound(g_line.at.begin(), g_line.at.end(), t) - g_line.at.begin()) - 1;
    if (i >= g_line.text.size()) return 0.0f;
    const float span = g_line.at[i + 1] - g_line.at[i], f = span > 0.0f ? (t - g_line.at[i]) / span : 0.0f;
    const float a = shape(g_line.text[i]), b = i + 1 < g_line.text.size() ? shape(g_line.text[i + 1]) : 0.0f;
    return a + (b - a) * f * f;   // (held on the letter, moving to the next at its end)
}
// v0.10.66 (faces.inc): whether this character's line is being said now, and the mark it ends with
bool speaking(int who) {
    if (who < 0 || who != g_line.who || g_line.text.empty()) return false;
    return static_cast<float>(g_frames - g_line.start) / 60.0f < g_line.at.back() + 0.4f;
}
char ends() {
    for (auto it = g_line.text.rbegin(); it != g_line.text.rend(); ++it)
        if (*it == '!' || *it == '?' || *it == '.') return *it;
    return 0;
}
}  // namespace talk
// v0.10.45: models whose head is part of the chest's piece (nothing on the head bone: the low-poly "Man" models), found by the
// soft regions' read (soft_build); their head's turns go on the chest bone instead (a recording: "add body language support for
// theses low poly static npcs")
std::unordered_set<std::uint32_t> g_headless_models;
struct Other {
    std::uint32_t model = 0, ch = 0;
    int index = -1;                       // v0.10.42: the character's number (the speaker's nods)
    float speak = 0.0f, talking = 0.0f;   // v0.10.42: the mouth's opening followed, and whether it speaks now (eased)
    std::uint32_t bones[96] = {};
    float hips_prev[3] = {}, vel[3] = {}, acc[3] = {};
    float right[3] = {1, 0, 0}, forward[3] = {0, 0, -1};
    float breath = 0.0f, shift = 0.0f, idle = 1.0f, gaze = 0.0f, yaw_prev = 0.0f, yaw_rate = 0.0f;
    float ang[12][4][2] = {}, spd[12][4][2] = {};   // the chains' joints (up to 4 each): two angles, a spring each
    // v0.10.24: as the hero: out of breath, hurt and cold (their own health and temperature), the shiver, the upper body giving with
    // each footfall, the arms a little behind a turn
    bool partner = false;                 // v0.10.45: a hero beside the player (the heroes' layouts keep worn things: the partner)
    float look_at[3] = {};                // v0.10.45: where the head turns when it looks (the player, or whoever speaks)
    float concern = 0.0f;                 // v0.10.45: the partner's worry for a hurt, cold or soaked player (eased)
    float wet = 0.0f, wet_want = 0.0f, wet_check = 0.0f;   // v0.10.42: their top's wetness (the heroes' layouts keep worn things; the people around none), eased
    float exertion = 0.0f, hurt = 0.0f, cold = 0.0f, shiver = 0.0f, vy = 0.0f, bounce = 0.0f, bounce_spd = 0.0f, arm = 0.0f, arm_spd = 0.0f;
    float pivot_prev[12][3] = {}, pivot_vel[12][3] = {}, pivot_acc[12][3] = {};   // v0.10.37: each chain's top (as the hero's)
    bool have_pivot = false;
    float thigh_avg[2] = {};
    bool fresh = false;
    std::uint64_t seen = 0;
    // v0.10.41, body language: attention comes and goes (looking at the player for a while, then away, at random), the head looks
    // round while idle, a small tilt now and then, and a start when the player runs close by
    bool att_on = false;
    float att_t = 0.0f, look_yaw = 0.0f, wander = 0.0f, tilt = 0.0f, tilt_want = 0.0f, tilt_t = 0.0f, startle = 0.0f;
    std::uint32_t seed = 0;
};
std::vector<Other> g_others;
float other_random(Other &o) {   // (each character its own sequence: a number from 0 to 1)
    if (!o.seed) o.seed = (o.ch * 2654435761u) ^ 0x9E3779B9u;
    o.seed ^= o.seed << 13, o.seed ^= o.seed >> 17, o.seed ^= o.seed << 5;
    return static_cast<float>(o.seed & 0xFFFFFFu) / 16777216.0f;
}
std::unordered_map<std::uint32_t, std::uint32_t> g_other_bone;   // bone -> (slot << 8) | its number
float g_player_speed = 0.0f;   // v0.10.41: how fast the player moves (m/s, eased): a run close by draws the guests' looks
void others_step(float dt, const float player[3]) {
    const std::uint64_t now = frame_count();
    {
        static float last[3] = {};
        static bool have = false;
        if (have && dt > 0.0f) {
            const float v = std::hypot(player[0] - last[0], player[2] - last[2]) / dt;
            if (std::isfinite(v) && v < 30.0f) g_player_speed += (v - g_player_speed) * std::min(1.0f, dt * 4.0f);
        }
        std::copy(player, player + 3, last);
        have = true;
    }
    const std::uint32_t pid = ld32(g_head.player);
    g_other_bone.clear();
    std::vector<std::pair<float, std::uint32_t>> near;
    const bool player_too = !player_has_hero_layout();
    for (std::uint32_t c = 0; c < 235; ++c) {
        if (c == pid && !player_too) continue;
        const std::uint32_t ch = ld32(g_head.table + 4u * c);
        if (!in_ram(ch) || !in_ram(ld32(ch + g_head.model))) continue;
        // where the character is: its hips' bone (a character's own place word is not every model's)
        const std::uint32_t model = ld32(ch + g_head.model);
        const Roles &r = model_roles(model);
        if (!r.ok) continue;
        std::uint32_t b = ld32(model + 4u);
        for (int i = 0; i < r.hips && in_ram(b); ++i) b = ld32(b + 4u);
        if (!in_ram(b)) continue;
        const float dx = word_float(ld32(b + 0x40)) - player[0], dz = word_float(ld32(b + 0x48)) - player[2], d2 = dx * dx + dz * dz;
        if (std::isfinite(d2) && d2 < 144.0f) near.push_back({d2, ch});
    }
    std::sort(near.begin(), near.end());
    if (near.size() > 24) near.resize(24);
    std::vector<Other> next;
    for (const auto &[d2, ch] : near) {
        const std::uint32_t model = ld32(ch + g_head.model);
        const Roles &r = model_roles(model);
        if (!r.ok) continue;
        Other o;
        for (const Other &p : g_others) if (p.model == model) { o = p; break; }
        const bool known = o.model == model;
        o.model = model, o.ch = ch;
        int n = 0;
        for (std::uint32_t b = ld32(model + 4u); n < 96 && in_ram(b); b = ld32(b + 4u)) o.bones[n++] = b;
        if (n != r.count) continue;
        const auto place = [&](int i, float out[3]) { for (int k = 0; k < 3; ++k) out[k] = word_float(ld32(o.bones[i] + 0x40u + 4u * k)); };
        float hips[3], l[3], rr[3];
        place(r.hips, hips), place(r.arm_l, l), place(r.arm_r, rr);
        float rx = rr[0] - l[0], rz = rr[2] - l[2];
        const float rl = std::sqrt(rx * rx + rz * rz);
        if (rl > 0.05f && std::isfinite(rl)) {
            rx /= rl, rz /= rl;
            float fx = -rz, fz = rx;
            const std::uint32_t head = o.bones[r.head];
            if (fx * -word_float(ld32(head + 0x30)) + fz * -word_float(ld32(head + 0x38)) < 0.0f) fx = -fx, fz = -fz, rx = -rx, rz = -rz;
            o.right[0] = rx, o.right[1] = 0, o.right[2] = rz, o.forward[0] = fx, o.forward[1] = 0, o.forward[2] = fz;
        }
        const float yaw = std::atan2(o.forward[0], o.forward[2]);
        o.fresh = known && o.seen + 30 > now;
        if (!known) o.breath = static_cast<float>(model % 628) / 100.0f, o.shift = static_cast<float>((model / 7) % 628) / 100.0f;
        float speed = 0.0f;
        if (o.fresh) {
            for (int k = 0; k < 3; k += 2) {
                float v = (hips[k] - o.hips_prev[k]) / dt;
                if (!std::isfinite(v) || std::fabs(v) > 20.0f) v = 0.0f;
                const float before = o.vel[k];
                o.vel[k] += (v - o.vel[k]) * std::min(1.0f, dt * 8.0f);
                o.acc[k] = (o.vel[k] - before) / dt;
            }
            speed = std::sqrt(o.vel[0] * o.vel[0] + o.vel[2] * o.vel[2]);
            float dy = yaw - o.yaw_prev;
            while (dy > 3.14159265f) dy -= 6.28318531f;
            while (dy < -3.14159265f) dy += 6.28318531f;
            o.yaw_rate += (std::clamp(dy / dt, -8.0f, 8.0f) - o.yaw_rate) * std::min(1.0f, dt * 6.0f);
        }
        if (o.fresh) {
            float vy = (hips[1] - o.hips_prev[1]) / dt;
            if (!std::isfinite(vy) || std::fabs(vy) > 15.0f) vy = 0.0f;
            const float before = o.vy;
            o.vy += (vy - o.vy) * std::min(1.0f, dt * 10.0f);
            const float ay = (o.vy - before) / dt;
            o.bounce_spd += ((std::clamp(0.0035f * ay, -0.05f, 0.05f) - o.bounce) * 70.0f - o.bounce_spd * 8.0f) * dt;
            o.bounce = std::clamp(o.bounce + o.bounce_spd * dt, -0.06f, 0.06f);
            o.arm_spd += ((std::clamp(-0.06f * o.yaw_rate, -0.25f, 0.25f) - o.arm) * 30.0f - o.arm_spd * 6.0f) * dt;
            o.arm = std::clamp(o.arm + o.arm_spd * dt, -0.3f, 0.3f);
        }
        if (speed > 2.5f) o.exertion = std::min(1.0f, o.exertion + dt * 0.12f * std::min(speed / 4.0f, 1.5f));
        else o.exertion = std::max(0.0f, o.exertion - dt / 12.0f);
        {
            const float hp = word_float(ld32(ch + 0x368)), most = word_float(ld32(ch + 0x36C));
            const float want = most > 0.5f && most < 1e6f && hp >= 0.0f && hp <= most ? std::clamp((0.5f - hp / most) / 0.4f, 0.0f, 1.0f) : 0.0f;
            o.hurt += (want - o.hurt) * std::min(1.0f, dt * 0.7f);
            const float temp = word_float(ld32(ch + 0x370));   // (0 where the game keeps none: warm)
            const float cold = temp > 1000.0f && temp <= 30000.0f ? std::clamp((24000.0f - temp) / 10000.0f, 0.0f, 1.0f) : 0.0f;
            o.cold += (cold - o.cold) * std::min(1.0f, dt * 0.5f);
            // v0.10.42 (a recording: "phsycs in general should change depending on the dampness"): a hero's top as wet as the game
            // keeps it (read twice a second: the pool walk is not free), soaked cloth swinging less and settling sooner
            if ((o.wet_check -= dt) <= 0.0f) {
                float t[8];
                o.wet_check = 0.5f, o.wet_want = 0.0f;
                for (std::uint32_t c = 0; c < 235; ++c)
                    if (ld32(g_head.table + 4u * c) == ch) {
                        const int nw = worn_wetness(static_cast<std::int32_t>(c), t, 8);
                        if (nw > 0) o.wet_want = std::clamp(t[0], 0.0f, 1.0f);
                        o.partner = nw > 0;
                        break;
                    }
            }
            o.wet += (o.wet_want - o.wet) * std::min(1.0f, dt * 0.5f);
            // v0.10.42: speaking (talk): the head nods a little on the open syllables, in scenes too (other_layers)
            if (o.index < 0)
                for (std::uint32_t c = 0; c < 235; ++c)
                    if (ld32(g_head.table + 4u * c) == ch) { o.index = static_cast<int>(c); break; }
            const float mo = talk::mouth(o.index);
            o.speak += (mo - o.speak) * std::min(1.0f, dt * 10.0f);
            o.talking += ((mo > 0.05f ? 1.0f : 0.0f) - o.talking) * std::min(1.0f, dt * (mo > 0.05f ? 4.0f : 1.0f));
        }
        o.shiver = std::fmod(o.shiver + dt * 6.28318531f * 7.0f, 6.28318531f);
        std::copy(hips, hips + 3, o.hips_prev);
        o.yaw_prev = yaw;
        o.seen = now;
        o.idle += ((speed < 0.3f ? 1.0f : 0.0f) - o.idle) * std::min(1.0f, dt * 3.0f);
        o.breath = std::fmod(o.breath + dt * 6.28318531f / std::max(1.3f, 4.0f - 2.2f * o.exertion - 0.8f * o.hurt - 1.2f * o.cold), 6.28318531f);
        o.shift = std::fmod(o.shift + dt * 6.28318531f / 8.0f, 6.28318531f);
        // a glance at the player (v0.10.41: attention that comes and goes). A recording: "some chars are not following the camera
        // vision, maybe because they already have a idle animation? make it random, dynamic and immersive to switch between the two".
        // Within 4 m and not behind: spells of looking (1.5 to 5 s) and of not (2.5 to 6.5 s) at random, more often the nearer he is;
        // a player running past within 5 m draws a look at once (a start); away from him the head looks round a little while idle,
        // and tilts now and then
        // v0.10.45 (asked: "refine body language ... RE player and partner system"): two more. (1) Listening: while someone speaks
        // a line (talk: the message window's speaker) within 6 m, the others turn their heads to him or her, not to the player, in
        // spells as long as the line; the speaker's own head is left to the nods. (2) The partner (a hero beside the player: the
        // heroes' layouts are the ones with worn things in the thing pool) watches the player from farther (8 m), more often, and
        // longer when the player is hurt, cold or soaked (the concern rises with the player's own state, the hero's body layers').
        float target[3] = {player[0], player[1], player[2]};
        bool listening = false;
        if (talk::g_line.who >= 0 && talk::g_line.who != o.index && talk::mouth(talk::g_line.who) > 0.0f) {
            const std::uint32_t sp = ld32(g_head.table + 4u * static_cast<std::uint32_t>(talk::g_line.who));
            if (in_ram(sp)) {
                const float sx = word_float(ld32(sp + 0x40)), sy = word_float(ld32(sp + 0x44)), sz = word_float(ld32(sp + 0x48));
                const float ex = sx - hips[0], ez = sz - hips[2];
                if (std::isfinite(sx) && ex * ex + ez * ez < 36.0f && ex * ex + ez * ez > 0.09f) target[0] = sx, target[1] = sy, target[2] = sz, listening = true;
            }
        }
        o.concern += (((o.partner ? 1.0f : 0.0f) * std::clamp(g_hb.hurt + 0.6f * g_hb.cold + 0.3f * g_hb.wet, 0.0f, 1.0f)) - o.concern) * std::min(1.0f, dt * 0.4f);
        std::copy(target, target + 3, o.look_at);
        {
            const float dx = target[0] - hips[0], dz = target[2] - hips[2], d = std::sqrt(dx * dx + dz * dz);
            const float reach = listening ? 6.0f : o.partner ? 8.0f : 4.0f;
            const bool can = (o.idle > 0.3f || listening) && d < reach && d > 0.3f && (dx * o.forward[0] + dz * o.forward[2]) > -0.2f * d;
            o.att_t -= dt;
            if (o.att_t <= 0.0f) {
                const float r = other_random(o);
                if (o.att_on) {
                    o.att_on = false, o.att_t = 2.5f + 4.0f * r;
                    o.look_yaw = (other_random(o) - 0.5f) * 1.1f;   // (where the eyes go next, looking round)
                } else {
                    o.att_on = other_random(o) < std::min(1.0f, (d < 2.0f ? 0.8f : d < 4.0f ? 0.5f : 0.2f) + (o.partner ? 0.25f + 0.4f * o.concern : 0.0f));
                    o.att_t = o.att_on ? (1.5f + 3.5f * r) * (1.0f + o.concern) : (1.0f + 2.0f * r) * (1.0f - 0.5f * o.concern);
                }
            }
            if (g_player_speed > 3.0f && d < 5.0f && o.startle < 0.05f) o.startle = 1.0f, o.att_on = true, o.att_t = std::max(o.att_t, 2.0f);
            o.startle = std::max(0.0f, o.startle - dt * 0.5f);
            if (listening) o.att_on = true, o.att_t = std::max(o.att_t, 0.5f);
            const float want = can && o.att_on ? std::min(0.95f, 0.55f + 0.3f * o.startle + 0.15f * o.concern + (listening ? 0.2f : 0.0f)) : 0.0f;
            o.gaze += (want - o.gaze) * std::min(1.0f, dt * (o.startle > 0.5f ? 4.0f : 1.2f));
            o.wander += ((o.att_on ? 0.0f : o.look_yaw * o.idle) - o.wander) * std::min(1.0f, dt * 0.8f);
            o.tilt_t -= dt;
            if (o.tilt_t <= 0.0f) o.tilt_t = 3.0f + 5.0f * other_random(o), o.tilt_want = (other_random(o) < 0.4f ? (other_random(o) - 0.5f) * 0.16f : 0.0f) * o.idle;
            o.tilt += (o.tilt_want - o.tilt) * std::min(1.0f, dt * 1.5f);
        }
        // the chains: pushed back by the speed and by their own top's acceleration (v0.10.37, as the hero's: a turn swings them,
        // a spin flares a skirt), kicked by the thighs; the hair also swings against the head's turn
        const float fwd_speed = o.vel[0] * o.forward[0] + o.vel[2] * o.forward[2];
        const float fwd_acc = o.acc[0] * o.forward[0] + o.acc[2] * o.forward[2];
        const float side_acc = o.acc[0] * o.right[0] + o.acc[2] * o.right[2];
        float thigh[2] = {0.0f, 0.0f};
        for (int s = 0; s < 2; ++s) {
            if (r.leg[s][0] < 0) continue;
            float hp[3], kn[3];
            place(r.leg[s][0], hp), place(r.leg[s][1], kn);
            const float d[3] = {kn[0] - hp[0], kn[1] - hp[1], kn[2] - hp[2]};
            const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            const float side = (hp[0] - hips[0]) * o.right[0] + (hp[2] - hips[2]) * o.right[2];
            if (l > 0.05f && std::isfinite(l)) thigh[side > 0.0f ? 1 : 0] = (d[0] * o.forward[0] + d[2] * o.forward[2]) / l;
        }
        if (!o.fresh) o.have_pivot = false;
        for (int s = 0; s < 2; ++s) {
            o.thigh_avg[s] += (thigh[s] - o.thigh_avg[s]) * std::min(1.0f, dt * (o.have_pivot ? 1.2f : 1000.0f));
            thigh[s] -= o.thigh_avg[s];
        }
        for (std::size_t c = 0; c < r.chains.size() && c < 12; ++c) {
            const bool hair = std::find(r.hair.begin(), r.hair.end(), static_cast<int>(c)) != r.hair.end();
            float top[3];
            place(r.chains[c][0], top);
            for (int k = 0; k < 3; ++k) {
                float v = o.have_pivot ? (top[k] - o.pivot_prev[c][k]) / dt : 0.0f;
                if (!std::isfinite(v) || std::fabs(v) > 20.0f) v = 0.0f;
                const float before = o.pivot_vel[c][k];
                o.pivot_vel[c][k] += (v - o.pivot_vel[c][k]) * std::min(1.0f, dt * 8.0f);
                o.pivot_acc[c][k] = o.have_pivot ? std::clamp((o.pivot_vel[c][k] - before) / dt, -40.0f, 40.0f) : 0.0f;
                o.pivot_prev[c][k] = top[k];
            }
            const float off[3] = {top[0] - hips[0], top[1] - hips[1], top[2] - hips[2]};
            const ChainPush push = hair ? ChainPush{std::clamp(0.06f * fwd_speed + 0.03f * fwd_acc, -0.3f, 0.5f), std::clamp(-0.025f * side_acc - 0.05f * o.yaw_rate, -0.3f, 0.3f)}
                                        : chain_push(o.pivot_acc[c], off, o.forward, o.right, fwd_speed, thigh, o.wet, 0.4f * o.idle * (0.5f + 0.5f * std::sin(o.shift * 3.0f + c)), static_cast<int>(c));
            for (std::size_t j = 0; j < r.chains[c].size() && j < 4; ++j) {
                for (int k = 0; k < 2; ++k) {
                    float want;
                    if (j == 0) {
                        want = k == 0 ? push.pitch : push.roll;
                    } else {
                        want = o.ang[c][j - 1][k] * 0.55f;
                    }
                    // (wet, v0.10.42: hair heavier and slower, cloth clinging; both damped more)
                    const float stiff = (j == 0 ? 40.0f : 24.0f) * (hair ? 1.0f - 0.3f * o.wet : 1.0f + 0.2f * o.wet), damp = (j == 0 ? 7.0f : 4.5f) * (1.0f + 0.9f * o.wet);
                    if (o.fresh) {
                        o.spd[c][j][k] += ((want - o.ang[c][j][k]) * stiff - o.spd[c][j][k] * damp) * dt;
                        o.ang[c][j][k] = std::clamp(o.ang[c][j][k] + o.spd[c][j][k] * dt, -0.5f, 0.5f);
                        if (j == 0 && k == 0 && !hair) {   // v0.10.41: the thighs hold a skirt's tail out (leg_range)
                            const PitchRange legs = leg_range(off, o.forward, o.right, thigh);
                            if (o.ang[c][0][0] > legs.hi) o.ang[c][0][0] = legs.hi, o.spd[c][0][0] = std::min(o.spd[c][0][0], 0.0f);
                            if (o.ang[c][0][0] < legs.lo) o.ang[c][0][0] = legs.lo, o.spd[c][0][0] = std::max(o.spd[c][0][0], 0.0f);
                        }
                    }
                }
                g_other_bone[o.bones[r.chains[c][j]]] = (static_cast<std::uint32_t>(next.size()) << 8) | static_cast<std::uint32_t>(r.chains[c][j]);
            }
        }
        o.have_pivot = true;
        static const bool cloth_log = std::getenv("PS2_CLOTH_LOG") != nullptr;
        if (cloth_log && now % 10 == 0 && !r.chains.empty())
            std::fprintf(stderr, "[cloth] frame %llu character %06X: speed %.2f thighs %+.2f %+.2f, %zu chains, first pitch %+.3f roll %+.3f, last %+.3f %+.3f\n",
                         static_cast<unsigned long long>(now), ch, fwd_speed, thigh[0], thigh[1], r.chains.size(), o.ang[0][0][0], o.ang[0][0][1],
                         o.ang[std::min<std::size_t>(r.chains.size(), 12) - 1][0][0], o.ang[std::min<std::size_t>(r.chains.size(), 12) - 1][0][1]);
        for (int part : {r.spine, r.chest, r.head, r.arm_l, r.arm_r})
            if (part >= 0) g_other_bone[o.bones[part]] = (static_cast<std::uint32_t>(next.size()) << 8) | static_cast<std::uint32_t>(part);
        next.push_back(o);
    }
    g_others.swap(next);
}
// after a character's bone is built: its layer
void other_layers(std::uint32_t bone, std::uint32_t where, bool body) {
    const std::size_t slot = where >> 8;
    const int i = static_cast<int>(where & 0xFF);
    if (slot >= g_others.size()) return;
    Other &o = g_others[slot];
    const auto it = g_roles.find(o.model);
    if (it == g_roles.end()) return;
    const Roles &r = it->second;
    const float g = g_anim_gain.load(std::memory_order_relaxed);
    // v0.10.45: a model with its head on the chest's piece: the head's turns (looking, listening, nodding, tilting) go on the chest
    // bone, at 60 % (the whole upper body turns a little: its head cannot alone)
    const bool headless = g_headless_models.count(o.model) != 0;
    if (headless && i == r.chest && body) {
        const float k = 0.6f * g;
        if (o.talking > 0.01f) body_turn_axes(bone, o.right, o.forward, (o.speak - 0.35f) * 0.06f * o.talking * k, std::sin(o.shift * 3.0f) * 0.025f * o.talking * k, 0.0f);
        if (std::fabs(o.tilt) > 1e-3f) body_turn_axes(bone, o.right, o.forward, 0.0f, o.tilt * k, 0.0f);
        const float up[3] = {0.0f, 1.0f, 0.0f};
        if (std::fabs(o.wander) * (1.0f - o.gaze) > 1e-3f) rotate_rows(bone, up, o.wander * (1.0f - o.gaze) * k);
        if (o.gaze > 0.01f) {
            const float hx = -word_float(ld32(bone + 0x30)), hz = -word_float(ld32(bone + 0x38));
            const float px = word_float(ld32(bone + 0x40)), pz = word_float(ld32(bone + 0x48));
            float d = std::atan2(o.look_at[0] - px, o.look_at[2] - pz) - std::atan2(hx, hz);
            while (d > 3.14159265f) d -= 6.28318531f;
            while (d < -3.14159265f) d += 6.28318531f;
            if (std::fabs(d) < 1.6f && hx * hx + hz * hz > 0.01f) rotate_rows(bone, up, std::clamp(d, -0.6f, 0.6f) * o.gaze * k);
        }
    }
    // v0.10.42: whoever speaks nods a little with the open syllables and tilts the head slowly (a few degrees; in scenes too)
    if (i == r.head && o.talking > 0.01f) {
        const float nod = (o.speak - 0.35f) * 0.06f * o.talking, tilt = std::sin(o.shift * 3.0f) * 0.025f * o.talking;
        body_turn_axes(bone, o.right, o.forward, nod * g, tilt * g, 0.0f);
    }
    if (!body) {   // (v0.10.37: a scene, a fixed camera, the first-person view: the chains only, the body as the game makes it)
        for (std::size_t c = 0; c < r.chains.size() && c < 12; ++c)
            for (std::size_t j = 0; j < r.chains[c].size() && j < 4; ++j)
                if (r.chains[c][j] == i) {
                    body_turn_axes(bone, o.right, o.forward, o.ang[c][j][0] * g, o.ang[c][j][1] * g, 0.0f);
                    return;
                }
        return;
    }
    if (i == r.chest) {
        // (a model with no spine bone between the hips and the chest takes the weight shift here as well)
        const float wave = 0.5f + 0.5f * std::sin(o.shift * 2.0f + 1.3f * std::sin(o.shift));   // (v0.10.42: subtler, in waves)
        const float shiver = 0.0042f * o.cold * g * (0.25f + 0.75f * wave * wave);
        body_turn_axes(bone, o.right, o.forward,
                       (std::sin(o.breath) * (0.014f + 0.02f * o.exertion) * (0.4f + 0.6f * o.idle) + o.bounce + 0.05f * o.hurt + 0.03f * o.cold) * g,
                       (r.spine < 0 ? std::sin(o.shift) * 0.02f * o.idle * g : 0.0f) + shiver * std::sin(o.shiver), shiver * std::sin(o.shiver * 1.7f));
    } else if (i == r.arm_l || i == r.arm_r) {   // v0.10.24: the arms a little behind a turn
        if (std::fabs(o.arm) > 1e-4f) body_turn_axes(bone, o.right, o.forward, 0.0f, 0.0f, o.arm * g);
    } else if (i == r.spine) {
        body_turn_axes(bone, o.right, o.forward, 0.0f, std::sin(o.shift) * 0.02f * o.idle * g, 0.0f);
    } else if (i == r.head) {
        if (o.hurt > 0.01f) body_turn_axes(bone, o.right, o.forward, 0.1f * o.hurt * g, 0.0f, 0.0f);   // v0.10.24: hurt, the head a little down
        if (std::fabs(o.tilt) > 1e-3f) body_turn_axes(bone, o.right, o.forward, 0.0f, o.tilt * g, 0.0f);   // v0.10.41: a small tilt
        if (std::fabs(o.wander) * (1.0f - o.gaze) > 1e-3f) {   // v0.10.41: looking round while idle
            const float up[3] = {0.0f, 1.0f, 0.0f};
            rotate_rows(bone, up, o.wander * (1.0f - o.gaze) * g);
        }
        if (o.gaze > 0.01f) {
            float pl[3] = {o.look_at[0], o.look_at[1], o.look_at[2]};   // (v0.10.45: the player's hips, or whoever speaks)
            const float hx = -word_float(ld32(bone + 0x30)), hz = -word_float(ld32(bone + 0x38));
            const float px = word_float(ld32(bone + 0x40)), pz = word_float(ld32(bone + 0x48));
            float d = std::atan2(pl[0] - px, pl[2] - pz) - std::atan2(hx, hz);
            while (d > 3.14159265f) d -= 6.28318531f;
            while (d < -3.14159265f) d += 6.28318531f;
            if (std::fabs(d) < 1.6f && hx * hx + hz * hz > 0.01f) {
                const float up[3] = {0.0f, 1.0f, 0.0f};
                rotate_rows(bone, up, std::clamp(d, -0.8f, 0.8f) * o.gaze * g);
            }
        }
    } else {
        for (std::size_t c = 0; c < r.chains.size() && c < 12; ++c)
            for (std::size_t j = 0; j < r.chains[c].size() && j < 4; ++j)
                if (r.chains[c][j] == i) {
                    body_turn_axes(bone, o.right, o.forward, o.ang[c][j][0] * g, o.ang[c][j][1] * g, 0.0f);
                    return;
                }
    }
}
// the player's own hair, where his or her model hangs hair on bones (the head's children): springs moved by the head's turn and
// the body's speed (the heroes measured have none: their hair is in the head's mesh)
struct HeroHair { std::uint32_t model = 0; float ang[8][4][2] = {}, spd[8][4][2] = {}; float yaw_prev = 0.0f, yaw_rate = 0.0f; };
HeroHair g_hair;
void hero_hair_step(float dt, bool fresh) {
    const std::uint32_t pid = ld32(g_head.player), ch = ld32(g_head.table + 4u * pid);
    if (!in_ram(ch)) return;
    const std::uint32_t model = ld32(ch + g_head.model);
    if (!in_ram(model)) return;
    const Roles &r = model_roles(model);
    if (g_hair.model != model) g_hair = HeroHair{}, g_hair.model = model;
    if (r.hair.empty() || r.head < 0) return;
    const std::uint32_t head = r.head < g_hb.count ? g_hb.list[r.head] : 0;
    if (!head) return;
    const float yaw = std::atan2(-word_float(ld32(head + 0x30)), -word_float(ld32(head + 0x38)));
    if (fresh) {
        float dy = yaw - g_hair.yaw_prev;
        while (dy > 3.14159265f) dy -= 6.28318531f;
        while (dy < -3.14159265f) dy += 6.28318531f;
        g_hair.yaw_rate += (std::clamp(dy / dt, -8.0f, 8.0f) - g_hair.yaw_rate) * std::min(1.0f, dt * 6.0f);
    }
    g_hair.yaw_prev = yaw;
    const float fwd_speed = g_hb.vel[0] * g_hb.forward[0] + g_hb.vel[2] * g_hb.forward[2];
    const float fwd_acc = g_hb.acc[0] * g_hb.forward[0] + g_hb.acc[2] * g_hb.forward[2];
    const float side_acc = g_hb.acc[0] * g_hb.right[0] + g_hb.acc[2] * g_hb.right[2];
    for (std::size_t h = 0; h < r.hair.size() && h < 8; ++h) {
        const std::vector<int> &chain = r.chains[static_cast<std::size_t>(r.hair[h])];
        for (std::size_t j = 0; j < chain.size() && j < 4; ++j)
            for (int k = 0; k < 2; ++k) {
                const float want = j == 0 ? (k == 0 ? std::clamp(0.07f * fwd_speed + 0.03f * fwd_acc + 0.02f * std::sin(g_hb.breath_phase), -0.35f, 0.5f)
                                                    : std::clamp(-0.03f * side_acc - 0.06f * g_hair.yaw_rate, -0.4f, 0.4f))
                                          : g_hair.ang[h][j - 1][k] * 0.6f;
                // (wet, v0.10.42: the hair heavier, slower and damped more, clumped: it hangs instead of swinging)
                const float stiff = (j == 0 ? 30.0f : 20.0f) * (1.0f - 0.3f * g_hb.wet), damp = (j == 0 ? 5.0f : 3.5f) * (1.0f + 0.9f * g_hb.wet);
                if (fresh) {
                    g_hair.spd[h][j][k] += ((want - g_hair.ang[h][j][k]) * stiff - g_hair.spd[h][j][k] * damp) * dt;
                    g_hair.ang[h][j][k] = std::clamp(g_hair.ang[h][j][k] + g_hair.spd[h][j][k] * dt, -0.6f, 0.6f);
                }
            }
    }
}
bool hero_hair_layer(int i, std::uint32_t bone) {
    if (!g_hair.model) return false;
    const auto it = g_roles.find(g_hair.model);
    if (it == g_roles.end()) return false;
    const Roles &r = it->second;
    const float g = g_anim_gain.load(std::memory_order_relaxed);
    for (std::size_t h = 0; h < r.hair.size() && h < 8; ++h) {
        const std::vector<int> &chain = r.chains[static_cast<std::size_t>(r.hair[h])];
        for (std::size_t j = 0; j < chain.size() && j < 4; ++j)
            if (chain[j] == i) {
                body_turn(bone, g_hair.ang[h][j][0] * g, g_hair.ang[h][j][1] * g, 0.0f);
                return true;
            }
    }
    return false;
}
// The player's model has the heroes' 48-bone layout when its tree says so: the spine 4-5-6-7 and the collarbones 16 and 23 on the chest.
// Read from the bones' parents only (v0.10.23): v0.10.22 read it from where the bones were, and a model met before its first build
// (every scene load) was taken for another layout for good: no head follow, no layers, no coat springs.
bool player_has_hero_layout() {
    static std::uint32_t model_seen = 0, first_seen = 0;
    static bool ok = true;
    static std::uint64_t checked = ~0ull;
    const std::uint32_t pid = ld32(g_head.player);
    if (pid > 64) return true;
    const std::uint32_t ch = ld32(g_head.table + 4u * pid);
    if (!in_ram(ch)) return true;
    const std::uint32_t model = ld32(ch + g_head.model);
    if (!in_ram(model)) return true;
    const std::uint32_t first = ld32(model + 4u);
    if (model == model_seen && first == first_seen && (ok || checked == frame_count())) return ok;
    std::uint32_t bones[96] = {};
    int n = 0;
    for (std::uint32_t b = first; n < 96 && in_ram(b); b = ld32(b + 4u)) bones[n++] = b;
    const auto parent_is = [&](int i, int p) { return i < n && p < n && ld32(bones[i]) == bones[p]; };
    const bool now_ok = n >= 30 && parent_is(5, 4) && parent_is(6, 5) && parent_is(7, 6) && parent_is(16, 6) && parent_is(23, 6);
    checked = frame_count();
    if (model != model_seen || first != first_seen || now_ok != ok)
        std::fprintf(stderr, "[body] the player's model %06X (%d bones): %s\n", model, n, now_ok ? "the heroes' layout (every layer)" : "another layout (the layers every character gets)");
    model_seen = model, first_seen = first, ok = now_ok;
    return ok;
}
// ---- v0.10.26: soft regions (docs/MODELS.md, docs/ANIMATION.md) ------------------------------------------------------------
// The game skins a character from its model file's vertex data: each mesh piece's draw is a DMA call into the file, after the
// piece's palette of skin matrices. A soft region is a set of vertices on one bone (each side of a bust, long hair below the head)
// moved together by a spring: the bone's acceleration, seen in the bone's own bind space, pushes the spring the other way (the soft
// part lags, overshoots and settles), and each vertex takes its share of the offset (its weight on the bone, faded to nothing at
// the region's edge). The game's memory is never written: each soft character has two copies of its model file in a window of
// the host's memory (guest addresses 0x0A000000.., read only by the DMA, dmac.cpp), refreshed from the game's file and moved each
// frame, and the DMA call into the file is sent to the copy. Several characters can share one file (a crowd's four guests): the
// call is then given to the one whose bones made the palette (the palette's first matrix is that bone's skin matrix, its rotation
// as the bones have it). Which models: a bust where the chest's front has two lobes (a measured shape, adults only: the model 1.5
// m or taller), or a model listed (built in, soft_models.txt); hair where the head's vertices hang below and behind it.
namespace {
struct SoftVert {
    std::uint32_t at;          // the vertex's v0 (x, y, z: 16-bit)
    std::int16_t orig[3];
    float gain;                // its share of the offset, in units (the offset in metres x gain = the change in its integers)
    float scale;               // metres a unit
};
inline float scale_of(const SoftVert &v) { return v.scale; }
struct SoftRegion {
    int bone = -1, kind = 0;   // kind 0 a side of a bust, 1 hair
    float centre[3] = {};      // in the model's bind space (metres, y down)
    float d[3] = {}, v[3] = {};   // the spring's offset and speed (bind space)
    float p1[3] = {}, p2[3] = {}, a[3] = {};   // the centre in the world at its last move, its speed then, its smoothed acceleration
    float since = 0.0f;       // seconds since the centre last moved
    int have = 0, warm = 0;
    float more = 1.0f;        // v0.10.72: few vertices found by the second, looser reading (a woman whose top covers her shape): the swing larger, or nobody sees it
    std::vector<SoftVert> verts;
};
struct SoftModel {
    std::uint32_t model = 0, file = 0, header = 0;   // header: the first piece's header address (checked each frame)
    std::vector<SoftRegion> regions;
    bool applied = false;     // a copy is shown (the DMA sent to it)
    std::uint32_t copy[2] = {0, 0};   // the two copies' offsets in the window (0: none)
    int live = 0;             // which copy the DMA is sent to (the other is the one written)
    std::unordered_map<std::uint32_t, int> first_bone;   // a piece's call (its offset in the file) -> its palette's first bone
    std::vector<std::pair<std::uint32_t, std::uint32_t>> moved;   // the pieces with a region's vertices: (offset of the call, bytes)
    std::uint64_t seen = 0, failed = 0;
    std::uint32_t span = 0;   // the model file's length (to the next one)
    std::vector<std::uint32_t> bones;
    float wet = 0.0f, wet_want = 0.0f, wet_check = 0.0f;   // v0.10.42: the top's wetness (heroes' layouts; 0 for the people around), eased
    int index = -1;                                         // v0.10.42: the character's number (the speaker's lips)
    float jaw = 0.0f, jaw_spd = 0.0f;                       // v0.10.42: the mouth's opening (0 ... 1), a quick spring
    float head_prev[3] = {}, head_speed = 0.0f, exert = 0.0f, breath = 0.0f;   // v0.10.60: running out of breath (the jaw below)
    bool head_seen = false;
    float sigh_at = 0.0f, sigh_wait = 0.0f, chatter = 0.0f;   // v0.10.65: sighs, chattering teeth
    std::uint32_t sigh_n = 1;
};
std::unordered_map<std::uint32_t, SoftModel> g_soft;   // by the character's record
std::atomic<bool> g_soft_on{[] { const char *v = std::getenv("PS2_SOFT"); return !(v && *v == '0'); }()};
int g_soft_test = [] {   // PS2_SOFT_TEST: a character's number, nearest (-2) or all (999); -1 none
    const char *v = std::getenv("PS2_SOFT_TEST");
    if (!v || !*v) return -1;
    return std::strcmp(v, "all") == 0 ? 999 : std::strcmp(v, "nearest") == 0 ? -2 : std::atoi(v);
}();
const bool g_soft_test_still = std::getenv("PS2_SOFT_TEST_STILL") != nullptr;
// v0.10.37: Settings > Debug "the nearest shaken": its regions are not held up but pushed through their springs, a kick every second
// and a half (down, then to the side, then in and out), so the swing, the overshoot and the settling show; the debug box says
// how far each region is moved (g_soft_status, read by the window's thread)
std::atomic<bool> g_soft_shake{std::getenv("PS2_SOFT_SHAKE") != nullptr};
std::mutex g_soft_status_lock;
std::string g_soft_status;
std::atomic<bool> g_soft_log{std::getenv("PS2_SOFT_LOG") != nullptr};   // (Settings > Debug: each region and its swing in the log)
std::uint32_t g_soft_nearest = 0;   // the character nearest the player (Settings > Debug: show / mark it)
std::atomic<std::uint64_t> g_soft_nearest_sig{0};   // its model's signature (read by the window's thread)
std::mutex g_soft_lock;             // (the list is changed from the window's thread)
std::vector<std::uint64_t> g_soft_marked_now;   // signatures to add or take away at the next step
std::vector<std::uint64_t> g_soft_listed;   // soft_models.txt: model signatures that get a bust without the measured lobes
constexpr std::uint32_t kSoftWindow = 0x0A000000u, kSoftWindowSize = 32u << 20;
std::unique_ptr<std::uint8_t[]> g_soft_window;
std::uint32_t g_soft_window_used = 16;   // (a bump: given back all at once, when every model is read again)
struct SoftGroup {
    std::uint32_t file = 0, end = 0;
    std::vector<std::pair<std::uint32_t, SoftModel *>> users;   // (the character, its model) shown from a copy
};
std::vector<SoftGroup> g_soft_groups;   // this frame's files with copies (the DMA's call looks here)
std::uint32_t g_soft_calls_sent = 0, g_soft_calls_matched = 0;
std::uint32_t soft_alloc(std::uint32_t bytes) {
    bytes = (bytes + 15u) & ~15u;
    if (!g_soft_window) g_soft_window = std::make_unique<std::uint8_t[]>(kSoftWindowSize), g_soft_window_used = 16;
    if (g_soft_window_used + bytes > kSoftWindowSize) return 0;
    const std::uint32_t at = g_soft_window_used;
    g_soft_window_used += bytes;
    return at;
}

// Who a character is, from the game's own table of names (PS2_SOFT_NAMES="TABLE,STRIDE", US program: 0x406628, 0x14 bytes an
// entry: the label shown before the name is known ("Man", "Woman", "Waitress"...), the surname, the first name, flags, and the
// character's number + 1; docs/CHARACTERS.md). Character 92 is "Woman / Information Clerk", 6 is Stephanie McMurrough, the banquet
// hall's four shared models are the waiters, the waitresses and the guards. A minor never gets a bust, whatever the model, a list
// or a test says: Paige Meyer (16) and her classmate Emily Rose, every student and kid, and the few named women whose age the
// game leaves open (Maya Randall, Beth Callaway). Adult women: the labels Woman, Waitress, Female Customer, Old Lady,
// Information Clerk, and Stephanie, Amber, Kelly (a student teacher).
enum SoftWho { kWhoUnknown = 0, kWhoWoman = 1, kWhoOther = 2, kWhoMinor = 3 };
struct SoftName { int who = kWhoUnknown; std::string label; };
const SoftName &soft_name(std::uint32_t index) {
    static std::unordered_map<std::uint32_t, SoftName> names;
    static bool read = false;
    static const SoftName none;
    if (!read) {
        read = true;
        unsigned long table = 0, stride = 0;
        const char *v = std::getenv("PS2_SOFT_NAMES");
        if (v && std::sscanf(v, "%lx,%lx", &table, &stride) == 2 && stride >= 20)
            for (std::uint32_t a = static_cast<std::uint32_t>(table), n = 0; n < 400 && in_ram(ld32(a)); a += static_cast<std::uint32_t>(stride), ++n) {
                const auto text = [](std::uint32_t p) {
                    std::string t;
                    for (std::uint32_t k = 0; k < 48 && in_ram(p + k); ++k) {
                        const char c = static_cast<char>(ld8(p + k));
                        if (!c) break;
                        t += c;
                    }
                    while (!t.empty() && t.back() == ' ') t.pop_back();
                    return t;
                };
                const std::string label = text(ld32(a)), surname = text(ld32(a + 4)), first = text(ld32(a + 8));
                const std::uint32_t id = ld32(a + 16);
                if (!id || id > 1000) continue;
                const auto any = [&](const char *word) { return label.find(word) != std::string::npos || surname.find(word) != std::string::npos || first.find(word) != std::string::npos; };
                const auto first_is = [&](std::initializer_list<const char *> list) {
                    for (const char *x : list) if (first == x) return true;
                    return false;
                };
                SoftName e;
                e.label = first == surname || first.empty() ? surname : first + " " + surname;   // ("Waitress"; "Sophia Briggs")
                if (label != surname && !label.empty()) e.label += " / " + label;                  // ("Sophia Briggs / Woman")
                if (any("Student") || any("Kid") || any("Girl") || any("Boy") || first_is({"Paige", "Emily", "Maya", "Beth"}) || surname == "Beth Callaway")
                    e.who = kWhoMinor;
                else if (label == "Woman" || any("Waitress") || any("Female") || any("Old Lady") || any("Information Clerk") || first_is({"Stephanie", "Amber", "Kelly"}))
                    e.who = kWhoWoman;
                // v0.10.41: a man only when the table says so (the label "Man", a man's trade or a named man); the crowd's labels that
                // say nothing of who wears them (Officer, Patient, Refugee, Citizen, Medical Crew, Clerk, Teacher, Group, Caster...)
                // are left to the model's shape, as an unnamed one: a recording, "some females dont have jiggle mechanics" (a woman
                // officer, a refugee or a nurse had a crowd label and was taken for a man)
                else if (label == "Man" || any("Male") || any("Waiter") || any("Old Man") || any("Mr.") || any("Guard") || any("Butler") ||
                         any("Driver") || any("Ringmaster") || any("Mayor") || any("Detective") || any("Chef") || any("Janitor") ||
                         any("Station Manager") || any("Construction") || static_cast<unsigned char>(label.empty() ? 0 : label[0]) >= 0x80 ||
                         first_is({"Joshua", "Isaac", "Ivan", "Keith", "Gavin", "Aidan", "Jaden", "Desmon", "John", "Jasper", "Michael", "Richard"}))
                    e.who = kWhoOther;
                else
                    e.who = kWhoUnknown;
                names[id - 1] = e;
            }
    }
    const auto it = names.find(index);
    return it == names.end() ? none : it->second;
}

std::uint64_t soft_signature(std::uint32_t file, std::uint32_t span) {
    // the model by its pieces' headers (bones, counts), lengths and first batches (vertex count, position scale): not the vertices
    // themselves, which are what moves. A body's sizes made from one mesh differ in their lengths and scales.
    std::uint64_t h = 1469598103934665603ull;
    const auto mix = [&](std::uint32_t v) { h = (h ^ v) * 1099511628211ull; };
    for (std::uint32_t a = file; a + 0x80 < file + span; a += 4) {
        if (ld32(a) == 0x58u && ld32(a + 4) == 0u && ld32(a + 8) == 4u && (ld32(a + 0x30) >> 28) == 6u && ld32(a + 0x4C) == 0x6C028000u) {
            for (std::uint32_t k = 0; k < 12; ++k) mix(ld32(a + 12 + 4 * k));
            mix(ld32(a + 0x30) & 0xFFFFu);   // (the piece's length)
            mix(ld32(a + 0x50));             // (the first batch's GIF tag: its vertex count)
            mix(ld32(a + 0x70) >> 16);       // (its first record's position scale)
        }
    }
    return h;
}

void soft_restore(SoftModel &m) { m.applied = false; }   // (the DMA goes to the game's file again; nothing of the game's was written)

// the bind-space place of bone i's block (+0x80: the bind pose's translation)
bool soft_bind_place(std::uint32_t bone, float out[3]) {
    const std::uint32_t blk = ld32(bone + 0xE4);
    if (!in_ram(blk)) return false;
    for (int k = 0; k < 3; ++k) out[k] = word_float(ld32(blk + 0x80 + 4u * k));
    return true;
}

bool soft_build(SoftModel &m, std::uint32_t ch, std::uint32_t span) {
    const std::uint32_t model = ld32(ch + g_head.model), file = ld32(ch + 0x110);
    m = SoftModel{};
    m.model = model, m.file = file, m.span = span;
    const Roles &r = model_roles(model);
    const bool log = g_soft_log.load(std::memory_order_relaxed);
    if (!r.ok || r.chest < 0 || r.head < 0) {
        if (log) std::fprintf(stderr, "[soft] character %06X model %06X: no chest/head (roles %s, chest %d, head %d)\n", ch, model, r.ok ? "ok" : "not ok", r.chest, r.head);
        return false;
    }
    for (std::uint32_t b = ld32(model + 4u); m.bones.size() < 96 && in_ram(b); b = ld32(b + 4u)) m.bones.push_back(b);
    std::unordered_map<std::uint32_t, int> own;   // block number -> bone
    for (std::size_t i = 0; i < m.bones.size(); ++i)
        if (const std::uint32_t blk = ld32(m.bones[i] + 0xE4); in_ram(blk)) own[ld32(blk + 0xC)] = static_cast<int>(i);
    float chest[3], head[3];
    if (!soft_bind_place(m.bones[r.chest], chest) || !soft_bind_place(m.bones[r.head], head)) return false;
    struct V { std::uint32_t at; float p[3]; float scale; float wc, wh, ws = 0.0f; };   // ws (v0.10.37): the weight on the spine bone below the chest (blended records only)
    std::vector<V> all;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> pieces;   // (call, end)
    float lowest = 0.0f;
    for (std::uint32_t a = file; a + 0x50 < file + span; a += 4) {
        if (!(ld32(a) == 0x58u && ld32(a + 4) == 0u && ld32(a + 8) == 4u && (ld32(a + 0x30) >> 28) == 6u && ld32(a + 0x4C) == 0x6C028000u)) continue;
        if (!m.header) m.header = a;
        int slot_bone[8];
        for (int k = 0; k < 8; ++k) {
            const std::uint32_t n = ld32(a + 0x10 + 4u * k);
            const auto it = own.find(n);
            slot_bone[k] = n != 0xFFFFFFFFu && it != own.end() ? it->second : -1;
        }
        m.first_bone[a + 0x30 - file] = slot_bone[0];
        pieces.push_back({a + 0x30, a + 0x30 + 16u + (ld32(a + 0x30) & 0xFFFFu) * 16u});
        const std::uint32_t ref = a + 0x30, end = ref + 16u + (ld32(ref) & 0xFFFFu) * 16u;
        std::uint32_t nloop = 0;
        for (std::uint32_t p = ref + 8; p < end;) {
            const std::uint32_t code = ld32(p), cmd = (code >> 24) & 0x7Fu, num = ((code >> 16) & 0xFFu) ? ((code >> 16) & 0xFFu) : 256u;
            p += 4;
            if (cmd >= 0x60u) {
                const std::uint32_t vn = (cmd >> 2) & 3u, vl = cmd & 3u, size = (vl == 0 ? 4u : vl == 1 ? 2u : vl == 2 ? 1u : 2u) * (vn + 1u);
                if (cmd == 0x6Cu) nloop = ld32(p) & 0x7FFFu;
                if (cmd == 0x6Du && nloop && num / nloop == 3u)   // rigid records: all on the palette's first bone
                    for (std::uint32_t k = 0; k < nloop; ++k) {
                        const std::uint32_t at = p + k * 24u;
                        const float scale = static_cast<float>(static_cast<std::int16_t>(ld16(at + 14))) / 32768.0f;
                        if (scale <= 0.0f) continue;
                        V v{at, {}, scale, slot_bone[0] == r.chest ? 1.0f : 0.0f, slot_bone[0] == r.head ? 1.0f : 0.0f};
                        for (int c = 0; c < 3; ++c) v.p[c] = static_cast<float>(static_cast<std::int16_t>(ld16(at + 2u * c))) * scale;
                        lowest = std::min(lowest, v.p[1]);
                        all.push_back(v);
                    }
                if (cmd == 0x6Du && nloop && num / nloop == 5u) {
                    for (std::uint32_t k = 0; k < nloop; ++k) {
                        const std::uint32_t at = p + k * 40u;
                        const float scale = static_cast<float>(static_cast<std::int16_t>(ld16(at + 14))) / 32768.0f;
                        if (scale <= 0.0f) continue;
                        V v{at, {}, scale, 0.0f, 0.0f};
                        for (int c = 0; c < 3; ++c) v.p[c] = static_cast<float>(static_cast<std::int16_t>(ld16(at + 2u * c))) * scale;
                        for (int s = 0; s < 8; ++s) {
                            const float wt = static_cast<float>(static_cast<std::int16_t>(ld16(at + 24u + 2u * s))) / 4096.0f;
                            if (slot_bone[s] == r.chest) v.wc += wt;
                            if (slot_bone[s] == r.head) v.wh += wt;
                            if (r.spine >= 0 && slot_bone[s] == r.spine) v.ws += wt;
                        }
                        lowest = std::min(lowest, v.p[1]);
                        all.push_back(v);
                    }
                }
                p += (num * size + 3u) / 4u * 4u;
            } else if (cmd == 0x30u || cmd == 0x31u) {
                p += 16;
            } else if (cmd == 0x20u) {
                p += 4;
            }
        }
    }
    if (all.empty() || !m.header) {
        if (log) std::fprintf(stderr, "[soft] character %06X model %06X: no skinned vertices found in %06X..%06X\n", ch, model, file, file + span);
        return false;
    }
    const float height = -lowest;   // (y down: the highest vertex)
    // models face -z in their own space (the feet's ankle-to-toe, checked on the heroes and the guests)
    const auto front = [](const float p[3]) { return -p[2]; };
    // the bust: the chest's vertices in a band around the chest bone, the front-most in the middle (the sternum) and at the sides
    bool bust = false;
    float side_c[2][3] = {}, side_n[2] = {};
    // v0.10.42 (a recording: "amber brazil dont have jiggle ... RE THIS"): Amber Brazil's model (430 vertices) puts the front of her
    // bust on the spine bone alone, a point 8 cm below the chest bone, (+-0.063, -1.145, -0.117) in its own space; in the chest's band
    // no vertex was on the chest at 0.6 (the most 0.50, half on the spine, and those at her back), so her regions were never made
    // though the name made her a bust. When the strict test finds no sides, the band is read again a little lower, taking the chest's
    // and the spine's vertices together, in front of the chest bone only.
    bool loose = false;
    const auto chesty = [&](const auto &v) {
        if (!loose) return v.wc >= 0.6f && v.p[1] >= chest[1] - 0.14f && v.p[1] <= chest[1] + 0.08f;
        return v.wc + v.ws >= 0.6f && front(v.p) > front(chest) + 0.02f && v.p[1] >= chest[1] - 0.14f && v.p[1] <= chest[1] + 0.11f;
    };
    for (int pass = 0; pass < 2; ++pass) {
        loose = pass == 1;
        if (loose && (!bust || (side_n[0] >= 2.0f && side_n[1] >= 2.0f))) break;
        for (int s = 0; s < 2; ++s) side_c[s][0] = side_c[s][1] = side_c[s][2] = side_n[s] = 0.0f;
        float sternum = -1e9f, side = -1e9f;
        if (log && !loose) {   // (v0.10.42: what the chest's band holds, to see a model whose chest weights went elsewhere)
            int band = 0, heavy = 0;
            float best_wc = 0.0f, best_ws = 0.0f, ymin = 1e9f, ymax = -1e9f;
            for (const V &v : all) {
                ymin = std::min(ymin, v.p[1]), ymax = std::max(ymax, v.p[1]);
                if (v.p[1] < chest[1] - 0.14f || v.p[1] > chest[1] + 0.08f) continue;
                ++band, heavy += v.wc >= 0.6f;
                best_wc = std::max(best_wc, v.wc), best_ws = std::max(best_ws, v.ws);
            }
            if (std::getenv("PS2_SOFT_DUMP"))
                for (const V &v : all)
                    if (v.p[1] > chest[1] - 0.30f && v.p[1] < chest[1] + 0.25f && std::fabs(v.p[0]) < 0.22f)
                        std::fprintf(stderr, "[softv] %+.3f %+.3f %+.3f wc %.2f ws %.2f wh %.2f\n", v.p[0], v.p[1], v.p[2], v.wc, v.ws, v.wh);
            {
                int nh = 0;
                float hy0 = 1e9f, hy1 = -1e9f, hz0 = 1e9f, hz1 = -1e9f;
                for (const V &v : all)
                    if (v.wh >= 0.9f) ++nh, hy0 = std::min(hy0, v.p[1]), hy1 = std::max(hy1, v.p[1]), hz0 = std::min(hz0, v.p[2]), hz1 = std::max(hz1, v.p[2]);
                std::fprintf(stderr, "[soft]   head bone at y %.3f z %.3f: %d vertices on it, y %.3f..%.3f z %.3f..%.3f\n", head[1], head[2], nh, hy0, hy1, hz0, hz1);
            }
            std::fprintf(stderr, "[soft]   chest y %.3f (bone %d, spine %d, head %d): %d vertices in its band, %d on the chest, the most on it %.2f, on the spine %.2f; vertices y %.2f..%.2f\n",
                         chest[1], r.chest, r.spine, r.head, band, heavy, best_wc, best_ws, ymin, ymax);
        }
        for (const V &v : all) {
            if (!chesty(v)) continue;
            const float ax = std::fabs(v.p[0]);
            if (ax < 0.025f) sternum = std::max(sternum, front(v.p));
            if (ax >= 0.05f && ax < 0.12f) side = std::max(side, front(v.p));
        }
        const std::uint64_t sig = soft_signature(file, span);
        const bool listed = std::find(g_soft_listed.begin(), g_soft_listed.end(), sig) != g_soft_listed.end();
        std::uint32_t index = 0xFFFFFFFFu;
        for (std::uint32_t c = 0; c < 235 && index == 0xFFFFFFFFu; ++c) if (ld32(g_head.table + 4u * c) == ch) index = c;
        const SoftName &who = soft_name(index);
        bool tested = g_soft_test == 999 || (g_soft_test == -2 && ch == g_soft_nearest);
        if (const char *v = std::getenv("PS2_SOFT_FORCE"); v && *v)   // (tests: these characters' numbers get a bust, moving as usual)
            for (const char *at = v; *at;) {
                char *end = nullptr;
                const long n = std::strtol(at, &end, 10);
                if (end == at) break;
                if (n >= 0 && n < 235 && ld32(g_head.table + 4u * static_cast<std::uint32_t>(n)) == ch) tested = true;
                at = *end ? end + 1 : end;
            }   // (PS2_SOFT_TEST: that character gets a bust whatever its shape, to see the region)
        for (std::uint32_t c = 0; c < 235 && !tested; ++c) tested = ld32(g_head.table + 4u * c) == ch && g_soft_test == static_cast<int>(c);
        const bool lobes = sternum > -1e8f && side > -1e8f && side - sternum >= 0.03f;
        if (loose) {}                                                             // (the second read only finds the sides: who gets a bust is the first's)
        else if (who.who == kWhoMinor) bust = false;                                   // (never: not a list, not a test)
        else if (who.who == kWhoWoman) bust = true;                               // (the game says so; its models' sizes vary: no height test)
        else if (who.who == kWhoOther) bust = height >= 1.5f && (listed || tested);   // (a man or a crowd label: only by hand)
        else bust = height >= 1.5f && (lobes || listed || tested);                // (no name: the shape or a list, adults' sizes only)
        if (bust) {
            for (const V &v : all) {
                if (!chesty(v)) continue;
                const float ax = std::fabs(v.p[0]);
                if (ax < 0.03f || ax > 0.14f || front(v.p) < side - 0.05f) continue;
                const int s = v.p[0] > 0.0f ? 0 : 1;
                for (int c = 0; c < 3; ++c) side_c[s][c] += v.p[c];
                side_n[s] += 1.0f;
            }
        }
        if (log)
            std::fprintf(stderr, "[soft] character %u (%06X, %s%s) model %06X: %zu vertices, %.2f m, chest front%s: sternum %.3f sides %.3f (lobes %.3f)%s (sides %.0f/%.0f), signature %016llX\n",
                         index, ch, who.label.empty() ? "no name" : who.label.c_str(),
                         who.who == kWhoWoman ? ", a woman" : who.who == kWhoMinor ? ", a minor" : "", model, all.size(), height, loose ? " (blended)" : "", sternum, side, side - sternum,
                         bust ? ", a bust" : "", side_n[0], side_n[1], static_cast<unsigned long long>(sig));
    }
    for (int s = 0; s < 2 && bust; ++s) {
        if (side_n[s] < 2.0f) continue;
        SoftRegion reg;
        reg.bone = r.chest, reg.kind = 0, reg.more = loose ? 1.6f : 1.0f;
        for (int c = 0; c < 3; ++c) reg.centre[c] = side_c[s][c] / side_n[s];
        // v0.10.37: 11 cm (was 8.5) and the torso's vertices on other bones too (at half): the women's models are low (Stephanie's
        // side of the bust is one point, its four strip copies; the ring round it, 7 to 9 cm away, is on the spine): the ring now
        // follows a little, so the point no longer moves alone like a tent pole
        const float radius = 0.11f;
        for (const V &v : all) {
            // (the chest's, or a blended vertex mostly on the spine just below it: the ring under the bust. Not any other: a rigid
            // piece's vertices may be kept in its own bone's space, so a hand or a leg could seem to sit at the chest; v0.10.37's first
            // cut took every vertex near and moved some of the guests' other parts, "missing vertices" in the recordings)
            if (v.wc < 0.3f && v.ws < 0.5f) continue;
            // (an egg: half the reach upward, so a collar, a bow or a badge above stays put; y is down)
            const float dx = v.p[0] - reg.centre[0], dy = (v.p[1] - reg.centre[1]) * (v.p[1] < reg.centre[1] ? 2.0f : 1.0f), dz = v.p[2] - reg.centre[2];
            const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (dist >= radius || front(v.p) < front(reg.centre) - 0.06f) continue;
            const float t = 1.0f - dist / radius;
            const float g = std::max(v.wc, 0.5f * v.ws) * t * t * (3.0f - 2.0f * t);
            if (g < 0.02f) continue;
            reg.verts.push_back({v.at, {static_cast<std::int16_t>(ld16(v.at)), static_cast<std::int16_t>(ld16(v.at + 2)), static_cast<std::int16_t>(ld16(v.at + 4))}, g / v.scale, v.scale});
        }
        // the share made 1 at the region's fullest vertex (the offset is then the region's own movement, in metres)
        float most = 0.0f;
        for (const SoftVert &v : reg.verts) most = std::max(most, v.gain * scale_of(v));
        if (most > 0.0f)
            for (SoftVert &v : reg.verts) v.gain /= most;
        if (!reg.verts.empty()) m.regions.push_back(std::move(reg));
    }
    // long hair: the head's vertices hanging well below the head bone and behind it
    {
        SoftRegion reg;
        reg.bone = r.head, reg.kind = 1;
        float c[3] = {}, n = 0.0f;
        for (const V &v : all) {
            if (v.wh < 0.9f || v.p[1] < head[1] + 0.06f || front(v.p) - front(head) > -0.07f) continue;
            const float depth = std::clamp((v.p[1] - (head[1] + 0.06f)) / 0.15f, 0.2f, 1.0f);
            reg.verts.push_back({v.at, {static_cast<std::int16_t>(ld16(v.at)), static_cast<std::int16_t>(ld16(v.at + 2)), static_cast<std::int16_t>(ld16(v.at + 4))}, v.wh * depth / v.scale, v.scale});
            for (int k = 0; k < 3; ++k) c[k] += v.p[k];
            n += 1.0f;
        }
        if (reg.verts.size() >= 4) {
            for (int k = 0; k < 3; ++k) reg.centre[k] = c[k] / n;
            m.regions.push_back(std::move(reg));
        }
    }
    // v0.10.42: the low-poly people (the "Man" models: 1,200 vertices, no spine) have nothing on the head bone: the head is part of
    // the chest's piece. For them the head is what lies above the head bone's height on the chest bone, and their short hair and jaw
    // regions go on the chest bone (it carries the head's mesh)
    int head_bone = r.head;
    std::vector<float> head_w(all.size());
    {
        int on_head = 0;
        for (std::size_t q = 0; q < all.size(); ++q) head_w[q] = all[q].wh, on_head += all[q].wh >= 0.9f;
        if (on_head < 8 && r.chest >= 0) {
            g_headless_models.insert(model);
            head_bone = r.chest;
            for (std::size_t q = 0; q < all.size(); ++q) head_w[q] = all[q].wc >= 0.9f && all[q].p[1] <= head[1] + 0.02f ? 1.0f : 0.0f;
        }
    }
    // v0.10.42 (a recording: "hair physics should works on every person"): short hair. Most models have no long hair (nothing
    // hangs below and behind the head) and no hair bones: their hair is the back and the crown of the head's own mesh. Those
    // vertices (on the head bone, behind its middle, from the nape up) are a region of their own, kind 2: a few millimetres at most,
    // stiffer and quicker than long hair, the farther back and the higher the more, the face never (nothing in front of the bone)
    if (std::none_of(m.regions.begin(), m.regions.end(), [](const SoftRegion &g) { return g.kind == 1; })) {
        SoftRegion reg;
        reg.bone = head_bone, reg.kind = 2;
        float c[3] = {}, n = 0.0f;
        for (std::size_t q = 0; q < all.size(); ++q) {
            const V &v = all[q];
            const float behind = front(head) - 0.01f - front(v.p), up = head[1] + 0.07f - v.p[1];   // (y down)
            if (head_w[q] < 0.9f || behind <= 0.0f || up <= 0.0f || v.p[1] < head[1] - 0.32f) continue;
            const float g = std::clamp(behind / 0.08f, 0.0f, 1.0f) * (0.35f + 0.65f * std::clamp(up / 0.22f, 0.0f, 1.0f));
            if (g < 0.05f) continue;
            reg.verts.push_back({v.at, {static_cast<std::int16_t>(ld16(v.at)), static_cast<std::int16_t>(ld16(v.at + 2)), static_cast<std::int16_t>(ld16(v.at + 4))}, g / v.scale, v.scale});
            for (int k = 0; k < 3; ++k) c[k] += v.p[k];
            n += 1.0f;
        }
        if (reg.verts.size() >= 4) {
            for (int k = 0; k < 3; ++k) reg.centre[k] = c[k] / n;
            float most = 0.0f;   // (the fullest vertex moves the region's whole offset)
            for (const SoftVert &v : reg.verts) most = std::max(most, v.gain * scale_of(v));
            if (most > 0.0f)
                for (SoftVert &v : reg.verts) v.gain /= most;
            m.regions.push_back(std::move(reg));
        }
    }
    // v0.10.42 (asked: "a better facial expressions system and lip dubbing"): the jaw. The faces are painted (no face bones, the mouth
    // is in the head's texture), so the lips are moved as the head's mesh: its front vertices in the lowest third of the face (the
    // chin and the lower lip's row) are a region of their own, kind 3, moved down and a little back as the mouth opens (talk below)
    {
        float ymin = 1e9f, ymax = -1e9f;
        for (std::size_t q = 0; q < all.size(); ++q)
            if (const V &v = all[q]; head_w[q] >= 0.9f && front(v.p) - front(head) > 0.02f && v.p[1] > head[1] - 0.32f && v.p[1] < head[1] + 0.10f) ymin = std::min(ymin, v.p[1]), ymax = std::max(ymax, v.p[1]);
        SoftRegion reg;
        reg.bone = head_bone, reg.kind = 3;
        const float face = ymax - ymin;
        if (log) std::fprintf(stderr, "[soft]   the face's front: y %.3f..%.3f (%.3f)\n", ymin, ymax, face);
        if (static const bool flog = std::getenv("PS2_FACE_LOG") != nullptr; flog)   // (each front vertex: across, down the face 0 ... 1, forward)
            for (std::size_t q = 0; q < all.size(); ++q)
                if (const V &v = all[q]; head_w[q] >= 0.9f && front(v.p) - front(head) > 0.02f && v.p[1] >= ymin && v.p[1] <= ymax)
                    std::fprintf(stderr, "[face] %08X %.3f %.2f %.3f\n", file, v.p[0] - head[0], (v.p[1] - ymin) / std::max(face, 0.001f), front(v.p) - front(head));
        if (face > 0.04f && face < 0.40f) {
            float c[3] = {}, n = 0.0f;
            for (std::size_t q = 0; q < all.size(); ++q) {
            const V &v = all[q];
                if (head_w[q] < 0.9f || front(v.p) - front(head) <= 0.02f || v.p[1] < ymin || v.p[1] > ymax) continue;
                const float low = (v.p[1] - (ymax - 0.34f * face)) / (0.34f * face);   // (0 at two thirds down the face, 1 at the chin; y down)
                if (low <= 0.0f) continue;
                // (the chin most, about 60 % down the zone; the neck's ring under it little: it stretches, it does not talk)
                const float gain = std::clamp(1.0f - std::fabs(std::clamp(low, 0.0f, 1.0f) - 0.6f) / 0.6f, 0.15f, 1.0f);
                reg.verts.push_back({v.at, {static_cast<std::int16_t>(ld16(v.at)), static_cast<std::int16_t>(ld16(v.at + 2)), static_cast<std::int16_t>(ld16(v.at + 4))}, gain / v.scale, v.scale});
                for (int k = 0; k < 3; ++k) c[k] += v.p[k];
                n += 1.0f;
            }
            if (reg.verts.size() >= 2) {
                for (int k = 0; k < 3; ++k) reg.centre[k] = c[k] / n;
                float most = 0.0f;
                for (const SoftVert &v : reg.verts) most = std::max(most, v.gain * scale_of(v));
                if (most > 0.0f)
                    for (SoftVert &v : reg.verts) v.gain /= most;
                m.regions.push_back(std::move(reg));
            }
        }
    }
    for (const auto &[call, end] : pieces) {
        bool has = false;
        for (const SoftRegion &reg : m.regions)
            for (const SoftVert &v : reg.verts) has = has || (v.at >= call && v.at < end);
        if (has) m.moved.push_back({call - file, end - call});
    }
    if (log)
        for (const SoftRegion &reg : m.regions)
            std::fprintf(stderr, "[soft]   %s on bone %d: %zu vertices around (%.3f, %.3f, %.3f)\n", reg.kind == 0 ? "bust side" : reg.kind == 1 ? "hair" : reg.kind == 2 ? "short hair" : "jaw", reg.bone,
                         reg.verts.size(), reg.centre[0], reg.centre[1], reg.centre[2]);
    return true;
}

// the region's centre in the world: centre (bind) x inverse bind x world, the bone's
void soft_world(const SoftModel &m, const SoftRegion &r, float out[3], float rot[3][3]) {
    const std::uint32_t bone = m.bones[r.bone], blk = ld32(bone + 0xE4);
    float ib[4][4], wm[4][4];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) ib[i][j] = word_float(ld32(blk + 0x90 + 16u * i + 4u * j)), wm[i][j] = word_float(ld32(bone + 0x10 + 16u * i + 4u * j));
    float s[4][4];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) s[i][j] = ib[i][0] * wm[0][j] + ib[i][1] * wm[1][j] + ib[i][2] * wm[2][j] + ib[i][3] * wm[3][j];
    for (int j = 0; j < 3; ++j) out[j] = r.centre[0] * s[0][j] + r.centre[1] * s[1][j] + r.centre[2] * s[2][j] + s[3][j];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) rot[i][j] = s[i][j];
}

// the models given a bust by hand: the built-in ones (found in the game: adult women whose chests the shape test does not tell
// from a man's, the game's meshes being flat there) and soft_models.txt (PS2_SOFT_MODELS, or the states' folder: one signature a
// line, in hex, # for a note; Settings > Debug > "Soft regions: mark the nearest character" adds or takes away the nearest one's)
constexpr std::uint64_t kSoftBuiltIn[] = {
    0x960483D4F1220964ull,   // scene 21 (the office lobby): the receptionist in the green suit, 1.58 m
};
std::filesystem::path soft_list_path() {
    if (const char *v = std::getenv("PS2_SOFT_MODELS"); v && *v) return os::path(v);
    return quick::base_dir() / "soft_models.txt";
}
std::vector<std::uint64_t> g_soft_file;   // (what the file holds: only these are written back)
void soft_read_list() {
    static bool read = false;
    if (read) return;
    read = true;
    for (const std::uint64_t v : kSoftBuiltIn) g_soft_listed.push_back(v);
    if (std::FILE *f = os::open(os::utf8(soft_list_path()), "r")) {
        char line[160];
        while (std::fgets(line, sizeof line, f))
            if (line[0] != '#')
                if (const unsigned long long v = std::strtoull(line, nullptr, 16)) g_soft_listed.push_back(v), g_soft_file.push_back(v);
        std::fclose(f);
        std::fprintf(stderr, "[soft] %zu models listed in %s\n", g_soft_file.size(), os::utf8(soft_list_path()).c_str());
    }
}
void soft_write_list() {
    std::vector<std::uint64_t> mine;
    for (const std::uint64_t v : g_soft_listed)
        if (std::find(std::begin(kSoftBuiltIn), std::end(kSoftBuiltIn), v) == std::end(kSoftBuiltIn)) mine.push_back(v);
    if (std::FILE *f = os::open(os::utf8(soft_list_path()), "w")) {
        std::fprintf(f, "# Raw Danger: models given a bust (soft regions, Settings > Debug). One signature a line; the log's [soft] lines name them.\n");
        for (const std::uint64_t v : mine) std::fprintf(f, "%016llX\n", static_cast<unsigned long long>(v));
        std::fclose(f);
    }
    g_soft_file = mine;
}

std::int64_t g_soft_ns = 0;   // (the log: the steps' time)
void soft_step_inner(float dt);
void soft_step(float dt) {
    const auto start = std::chrono::steady_clock::now();
    soft_step_inner(dt);
    g_soft_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count();
}
void soft_step_inner(float dt) {
    if (static const bool talk_log = std::getenv("PS2_TALK_LOG") != nullptr; talk_log && g_frames % 10 == 0) {
        float lv[4];
        iop::spu2::levels(lv);
        std::fprintf(stderr, "[talk] frame %llu who %d (since %llu, seen %llu) levels in0 %.4f v0 %.4f in1 %.4f v1 %.4f\n", static_cast<unsigned long long>(g_frames), g_talk_who.load(),
                     static_cast<unsigned long long>(g_talk_since.load()), static_cast<unsigned long long>(g_talk_seen.load()), lv[0], lv[1], lv[2], lv[3]);
    }
    const bool on = g_soft_on.load(std::memory_order_relaxed) && g_anim_on.load(std::memory_order_relaxed) && ld32(g_head.when) == g_head.when_value;
    if (!on) {
        for (auto &[ch, m] : g_soft) soft_restore(m);
        g_soft_groups.clear();
        return;
    }
    soft_read_list();
    {
        std::lock_guard<std::mutex> hold(g_soft_lock);
        if (!g_soft_marked_now.empty()) {   // (Settings > Debug: a model marked or unmarked: the list written, every model read again)
            for (const std::uint64_t sig : g_soft_marked_now) {
                if (!sig) continue;
                const auto at = std::find(g_soft_listed.begin(), g_soft_listed.end(), sig);
                if (at != g_soft_listed.end()) g_soft_listed.erase(at);
                else g_soft_listed.push_back(sig);
            }
            const bool changed = std::any_of(g_soft_marked_now.begin(), g_soft_marked_now.end(), [](std::uint64_t v) { return v != 0; });
            g_soft_marked_now.clear();
            if (changed) soft_write_list();
            g_soft_groups.clear();
            g_soft.clear();
            g_soft_window_used = 16;
        }
    }
    const std::uint64_t now = frame_count();
    const std::uint32_t pid = ld32(g_head.player), pch = ld32(g_head.table + 4u * pid);
    const float px = word_float(ld32(pch + 0x40)), pz = word_float(ld32(pch + 0x48));
    if (g_soft_shake.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> hold(g_soft_status_lock);
        g_soft_status.clear();
    }
    // the characters with a model, and how many share each model file
    std::vector<std::pair<std::uint32_t, std::uint32_t>> chars;   // (record, file)
    std::unordered_map<std::uint32_t, int> users;
    for (std::uint32_t c = 0; c < 235; ++c) {
        const std::uint32_t ch = ld32(g_head.table + 4u * c);
        if (!in_ram(ch) || !in_ram(ld32(ch + g_head.model)) || !in_ram(ld32(ch + 0x110))) continue;
        chars.push_back({ch, ld32(ch + 0x110)});
        ++users[ld32(ch + 0x110)];
    }
    std::vector<std::uint32_t> files;
    for (const auto &[ch, file] : chars) files.push_back(file);
    std::sort(files.begin(), files.end());
    const float g = g_anim_gain.load(std::memory_order_relaxed);
    {
        float best = 400.0f;
        g_soft_nearest = 0;
        for (const auto &[ch, file] : chars) {
            const float dx = word_float(ld32(ch + 0x40)) - px, dz = word_float(ld32(ch + 0x48)) - pz;
            if (ch != pch && dx * dx + dz * dz < best) best = dx * dx + dz * dz, g_soft_nearest = ch;
        }
    }
    for (const auto &[ch, file] : chars) {
        const float dx = word_float(ld32(ch + 0x40)) - px, dz = word_float(ld32(ch + 0x48)) - pz;
        auto it = g_soft.find(ch);
        if (dx * dx + dz * dz >= 400.0f) {   // (more than 20 m away: too small to see it)
            if (it != g_soft.end()) soft_restore(it->second);
            continue;
        }
        const std::uint32_t model = ld32(ch + g_head.model);
        const bool stale = it != g_soft.end() && (it->second.model != model || it->second.file != file ||
                                                  (it->second.header ? ld32(it->second.header) != 0x58u : it->second.failed + 60 < now));
        if (it == g_soft.end() || stale) {
            if (it != g_soft.end()) { soft_restore(it->second); g_soft.erase(it); }
            const auto nx = std::upper_bound(files.begin(), files.end(), file);
            const std::uint32_t span = nx != files.end() ? std::min<std::uint32_t>(*nx - file, 0x100000u) : 0x100000u;
            SoftModel m;
            if (!soft_build(m, ch, span)) {   // (kept, so it is read again only a second later: its bones may not be built yet)
                m = SoftModel{};
                m.model = model, m.file = file, m.failed = now, m.span = span;
            }
            it = g_soft.emplace(ch, std::move(m)).first;
        }
        SoftModel &m = it->second;
        m.seen = now;
        if (ch == g_soft_nearest) g_soft_nearest_sig = m.span ? soft_signature(m.file, m.span) : 0;
        if (m.regions.empty()) continue;
        if ((m.wet_check -= dt) <= 0.0f) {   // (twice a second: the character's number, its worn things)
            m.wet_check = 0.5f, m.wet_want = 0.0f;
            for (std::uint32_t c = 0; c < 235; ++c)
                if (ld32(g_head.table + 4u * c) == ch) {
                    float t[8];
                    m.index = static_cast<int>(c);
                    if (worn_wetness(static_cast<std::int32_t>(c), t, 8) > 0) m.wet_want = std::clamp(t[0], 0.0f, 1.0f);
                    break;
                }
            if (const float forced = g_wet_force.load(std::memory_order_relaxed); forced >= 0.0f) m.wet_want = std::clamp(forced, 0.0f, 1.0f);
        }
        m.wet += (m.wet_want - m.wet) * std::min(1.0f, dt * 0.5f);
        if (!m.copy[0]) {   // the two copies, made once (the window full: every model is read again, and this one waits)
            m.copy[0] = soft_alloc(m.span), m.copy[1] = m.copy[0] ? soft_alloc(m.span) : 0;
            if (!m.copy[1]) {
                m.copy[0] = 0;
                std::lock_guard<std::mutex> hold(g_soft_lock);
                g_soft_marked_now.push_back(0);
                continue;
            }
        }
        // the copy not shown this frame: the game's file as it is now, then the regions moved in it
        const int write = m.live ^ 1;
        std::uint8_t *const copy = g_soft_window.get() + m.copy[write];
        const std::uint8_t *src = fast<const std::uint8_t>(m.file);
        if (!src || m.file + m.span > kRamSize) continue;
        for (const auto &[off, bytes] : m.moved) std::memcpy(copy + off, src + off, bytes);   // (only these pieces are drawn from it)
        const bool test = g_soft_test == 999 || (g_soft_test == -2 && ch == g_soft_nearest) ||
                          [&] { for (std::uint32_t c = 0; c < 235; ++c) if (ld32(g_head.table + 4u * c) == ch) return g_soft_test == static_cast<int>(c); return false; }();
        talk::poll();
        for (SoftRegion &r : m.regions) {
            if (r.kind == 3) {   // v0.10.42: the jaw (talk above): a quick, well damped spring toward the mouth's opening
                float want = talk::mouth(m.index);
                // v0.10.60 (a recording: "player and partners and npcs should have a more alive facial expression doing stuff in game,
                // for example running"): out of breath. The head's speed over the ground (its region's centre, smoothed): running
                // (above about 3 m/s) builds up an effort that fades over some seconds once they slow down; with it the mouth opens
                // and closes with each breath (faster the harder), under any line spoken (the talk wins when it opens wider)
                {
                    float hw[3], hr[3][3];
                    soft_world(m, r, hw, hr);
                    if (std::isfinite(hw[0]) && std::isfinite(hw[1]) && std::isfinite(hw[2]) && dt > 0.0f) {
                        if (m.head_seen) {
                            const float dx = hw[0] - m.head_prev[0], dz = hw[2] - m.head_prev[2];
                            const float v = std::min(12.0f, std::sqrt(dx * dx + dz * dz) / dt);   // (a jump, a cut: not a run)
                            m.head_speed += (v - m.head_speed) * std::min(1.0f, dt * 4.0f);
                        }
                        for (int k = 0; k < 3; ++k) m.head_prev[k] = hw[k];
                        m.head_seen = true;
                    }
                    const float run = std::clamp((m.head_speed - 2.4f) / 2.0f, 0.0f, 1.0f);
                    m.exert = run > m.exert ? m.exert + (run - m.exert) * std::min(1.0f, dt * 0.35f) : m.exert - std::min(m.exert, dt * 0.12f);
                    m.breath = std::fmod(m.breath + dt * (0.55f + 0.75f * m.exert), 1.0f);
                    if (static const bool blog = std::getenv("PS2_BREATH_LOG") != nullptr; blog) {   // (tests: each model's run and effort, twice a second)
                        static std::uint64_t told = 0;
                        if (g_frames / 30 != told) told = g_frames / 30, std::fprintf(stderr, "[breath] frame %llu model %d: speed %.2f m/s, effort %.2f, mouth %.2f\n",
                                                                                          static_cast<unsigned long long>(g_frames), m.index, m.head_speed, m.exert, m.jaw);
                    }
                    if (m.exert > 0.05f && g_anim_on.load(std::memory_order_relaxed)) {
                        const float in_out = 0.5f - 0.5f * std::cos(m.breath * 6.2831853f);   // (0 shut, 1 open, each breath)
                        want = std::max(want, m.exert * (0.15f + 0.35f * in_out));
                    }
                }
                // v0.10.65 (a recording: "add more lively facial expressions across the whole player/partner/npc poll"): the faces are a
                // drawing on six to eight points (forehead, cheeks, chin), so the mouth is what can move. At rest each person now
                // sighs now and then (every 14 to 50 seconds, each at their own time, longer after a run), the lips part a little as
                // they wait, and the hero's teeth chatter when he is cold
                if (g_anim_on.load(std::memory_order_relaxed) && dt > 0.0f) {
                    if (m.sigh_wait <= 0.0f) m.sigh_wait = 4.0f + static_cast<float>((m.model * 2654435761u >> 8) % 3000u) / 100.0f;
                    m.sigh_at += dt;
                    if (m.sigh_at > m.sigh_wait) {
                        const float t = (m.sigh_at - m.sigh_wait) / 1.7f;   // in (a third of it), held, out
                        if (t < 1.0f) want = std::max(want, 0.30f * std::min(1.0f, t * 3.0f) * std::min(1.0f, (1.0f - t) * 2.0f));
                        else {
                            m.sigh_n = m.sigh_n * 1103515245u + 12345u + m.model;
                            m.sigh_at = 0.0f, m.sigh_wait = (14.0f + static_cast<float>((m.sigh_n >> 16) % 3600u) / 100.0f) * (1.0f - 0.5f * m.exert);
                        }
                    }
                    want = std::max(want, 0.05f + 0.04f * std::sin(m.sigh_at * 0.9f + static_cast<float>(m.model % 628u) / 100.0f));
                    if (static_cast<std::uint32_t>(m.index) == ld32(g_head.player) && g_hb.cold > 0.45f) {
                        m.chatter = std::fmod(m.chatter + dt * 8.5f, 1.0f);
                        const float gust = 0.5f + 0.5f * std::sin(m.sigh_at * 1.7f) * std::sin(m.sigh_at * 0.63f + 1.0f);   // (in fits, not all the time)
                        want = std::max(want, (g_hb.cold - 0.3f) * 0.45f * gust * std::fabs(std::sin(m.chatter * 6.2831853f)));
                    }
                }
                m.jaw_spd += ((want - m.jaw) * 900.0f - m.jaw_spd * 50.0f) * dt;
                m.jaw = std::clamp(m.jaw + m.jaw_spd * dt, -0.1f, 1.2f);
                const float off[3] = {0.0f, 0.0075f * m.jaw, 0.0025f * m.jaw};   // (down and back: y down, the front is -z)
                for (const SoftVert &v : r.verts)
                    for (int k = 0; k < 3; ++k) {
                        const float moved = static_cast<float>(v.orig[k]) + off[k] * v.gain;
                        const std::int16_t nv = static_cast<std::int16_t>(std::clamp(std::lround(moved), -32768l, 32767l));
                        std::memcpy(copy + (v.at - m.file) + 2u * k, &nv, 2);
                    }
                continue;
            }
            float w[3], rot[3][3];
            soft_world(m, r, w, rot);
            if (!std::isfinite(w[0]) || !std::isfinite(w[1]) || !std::isfinite(w[2])) continue;
            // the acceleration from the bone's moves: the game steps its animation 30 times a second (or less), so a frame with no
            // move is not a stop: the speed is taken over the time since the last move
            r.since += dt;
            const bool moved = r.have == 0 || w[0] != r.p1[0] || w[1] != r.p1[1] || w[2] != r.p1[2];
            if (moved) {
                if (r.have >= 1 && r.since > 0.0f) {
                    float vel[3];
                    for (int k = 0; k < 3; ++k) vel[k] = (w[k] - r.p1[k]) / r.since;
                    if (vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2] > 100.0f) {   // (faster than 10 m/s: a cut or a jump, not a move)
                        for (int k = 0; k < 3; ++k) vel[k] = 0.0f, r.d[k] = r.v[k] = r.a[k] = 0.0f;
                        r.warm = 0;
                    }
                    if (r.have >= 2 && r.since < 0.2f && ++r.warm > 10)   // (not the first moves: a state loaded, a model built, a cut)
                        for (int k = 0; k < 3; ++k) {
                            const float acc = std::clamp((vel[k] - r.p2[k]) / r.since, -60.0f, 60.0f);
                            r.a[k] += (acc - r.a[k]) * 0.6f;
                        }
                    for (int k = 0; k < 3; ++k) r.p2[k] = vel[k];   // (p2: the last speed)
                    r.have = 2;
                } else {
                    r.have = 1;
                }
                for (int k = 0; k < 3; ++k) r.p1[k] = w[k];
                r.since = 0.0f;
            } else if (r.since > 0.2f) {
                for (int k = 0; k < 3; ++k) r.a[k] *= 0.5f, r.p2[k] = 0.0f;   // (still: a pause, or the game stopped)
            }
            // the world's acceleration in the bone's bind space (the rotation's rows are the bind axes in the world)
            float ab[3];
            for (int i = 0; i < 3; ++i) ab[i] = r.a[0] * rot[i][0] + r.a[1] * rot[i][1] + r.a[2] * rot[i][2];
            const bool shake = test && g_soft_shake.load(std::memory_order_relaxed);
            if (shake) {   // (the kicks in the bone's own directions: 30 m/s2 for a tenth of a second)
                const std::uint64_t ph = now % 270;
                if (ph < 6) ab[1] += 30.0f;
                else if (ph >= 90 && ph < 96) ab[0] += 30.0f;
                else if (ph >= 180 && ph < 186) ab[2] += 30.0f;
            }
            // v0.10.37: gravity as the bone is turned from upright (the model is made upright, its shape already hanging): bending
            // over, lying, a head tilted: the soft part sags or the hair hangs toward the ground (y down: gravity +9.8 in y)
            const float sag = r.kind == 0 ? 0.6f : r.kind == 2 ? 0.15f : 0.5f * (1.0f + 0.6f * m.wet);   // (v0.10.42: wet hair hangs heavier)
            for (int i = 0; i < 3; ++i) ab[i] -= 9.8f * rot[i][1] * sag - (i == 1 ? 9.8f * sag : 0.0f);
            // a bust: about 2.5 Hz, lightly damped (it swings two or three times after a step); hair: about 1.3 Hz, softer
            // (a walk's footfalls, 2-4 m/s2 at the chest about twice a second, swing a bust by 1-2 cm; a run's, up to the limit).
            // v0.10.37: a bust per axis (up and down the softest, 2 Hz; side to side the stiffest, 2.8 Hz; in and out between), and
            // the two sides a few per cent apart, so they drift out of step after a few swings instead of moving as one block
            // v0.10.42 (a recording: "jiggle physics and phsycs in general should change depending on the dampness"): a soaked top
            // clings, so a bust is held closer (stiffer, damped more, less reach); soaked hair is heavier and clumps (slower, damped
            // more, a shorter swing, hanging lower)
            const float wet = m.wet;
            const float side_tune = r.kind == 0 ? (r.centre[0] > 0.0f ? 1.04f : 0.96f) : 1.0f;
            const float wet_k = r.kind == 0 ? 1.0f + 0.5f * wet : 1.0f - 0.3f * wet, wet_reach = 1.0f - 0.35f * wet;
            // (short hair, kind 2: about 2 Hz, 4 to 6 mm at most)
            static constexpr float kStiff[3][3] = {{310.0f, 165.0f, 240.0f}, {70.0f, 60.0f, 75.0f}, {170.0f, 150.0f, 170.0f}};
            static constexpr float kLimit[3][3] = {{0.016f, 0.03f, 0.022f}, {0.06f, 0.05f, 0.06f}, {0.006f, 0.004f, 0.006f}};
            static constexpr float kDamp[3] = {7.0f, 5.0f, 6.0f}, kPush[3] = {0.5f, 0.8f, 0.3f};
            const int kd = std::clamp(r.kind, 0, 2);
            const float stiff3[3] = {kStiff[kd][0] * wet_k, kStiff[kd][1] * wet_k, kStiff[kd][2] * wet_k};
            const float damp = kDamp[kd] * (1.0f + 0.8f * wet), push = kPush[kd];
            const float limit3[3] = {kLimit[kd][0] * wet_reach, kLimit[kd][1] * wet_reach, kLimit[kd][2] * wet_reach};
            const int sub = 4;
            const float h = dt / sub;
            for (int n = 0; n < sub; ++n)
                for (int k = 0; k < 3; ++k) {
                    r.v[k] += (-stiff3[k] * side_tune * r.d[k] - damp * r.v[k] - push * ab[k]) * h;
                    r.d[k] += r.v[k] * h;
                }
            // (an ellipsoid limit: each axis its own reach; the speed halved where it is met, a soft stop)
            const float e = std::sqrt((r.d[0] / limit3[0]) * (r.d[0] / limit3[0]) + (r.d[1] / limit3[1]) * (r.d[1] / limit3[1]) + (r.d[2] / limit3[2]) * (r.d[2] / limit3[2]));
            if (e > 1.0f) for (int k = 0; k < 3; ++k) r.d[k] /= e, r.v[k] *= 0.5f;
            float off[3] = {r.d[0] * g * r.more, r.d[1] * g * r.more, r.d[2] * g * r.more};
            if (shake) {
                char line[160];
                std::snprintf(line, sizeof line, "%s%s %+5.1f %+5.1f %+5.1f mm", g_soft_status.empty() ? "" : ";", r.kind == 0 ? (r.centre[0] > 0.0f ? "bust left" : "bust right") : r.kind == 1 ? "long hair" : "short hair",
                              r.d[0] * 1000.0f, r.d[1] * 1000.0f, r.d[2] * 1000.0f);
                std::lock_guard<std::mutex> hold(g_soft_status_lock);
                g_soft_status += line;
            }
            if (test && !shake) {   // (PS2_SOFT_TEST: the region pushed up, and a bust's also forward, to see which vertices move)
                // v0.10.57 (a note: "can't test soft regions"): 8 cm was a few pixels from the play camera (a party test: 11 pixels
                // changed); 20 cm up and 12 forward, on and off every half second, reads from anywhere
                const float swing = std::sin(static_cast<float>(now) * 0.2f) > 0.0f ? 1.0f : 0.0f;
                off[0] = 0.0f, off[1] = -0.2f * swing, off[2] = r.kind == 0 ? -0.12f * swing : 0.0f;
                if (g_soft_test_still) off[1] = -0.2f, off[2] = r.kind == 0 ? -0.12f : 0.0f;
            }
            for (const SoftVert &v : r.verts)
                for (int k = 0; k < 3; ++k) {
                    const float moved = static_cast<float>(v.orig[k]) + off[k] * v.gain;
                    const std::int16_t n = static_cast<std::int16_t>(std::clamp(std::lround(moved), -32768l, 32767l));
                    std::memcpy(copy + (v.at - m.file) + 2u * k, &n, 2);
                }
        }
        m.live = write;
        m.applied = true;
        const bool log = g_soft_log.load(std::memory_order_relaxed);
        if (log && now % 30 == 0)
            for (const SoftRegion &r : m.regions)
                std::fprintf(stderr, "[soft] frame %llu character %06X %s: offset (%+.1f %+.1f %+.1f) mm, acceleration (%+.1f %+.1f %+.1f) m/s2\n",
                             static_cast<unsigned long long>(now), ch, r.kind == 0 ? "bust" : r.kind == 1 ? "hair" : "short hair", r.d[0] * 1000.0f, r.d[1] * 1000.0f, r.d[2] * 1000.0f, r.a[0], r.a[1], r.a[2]);
    }
    // characters gone (a scene left): forgotten (their copies' room comes back when every model is read again)
    for (auto it = g_soft.begin(); it != g_soft.end();) {
        if (it->second.seen + 120 < now) it = g_soft.erase(it);
        else ++it;
    }
    if (g_soft_log.load(std::memory_order_relaxed) && now % 300 == 0) {
        std::size_t soft = 0;
        for (const auto &[ch, m] : g_soft) soft += m.applied ? 1 : 0;
        std::fprintf(stderr, "[soft] frame %llu: %zu characters soft, %u draws sent to their copies (%u told apart by their palettes) in 5 s, %u KB of copies, %.3f ms a frame\n",
                     static_cast<unsigned long long>(now), soft, g_soft_calls_sent, g_soft_calls_matched, g_soft_window_used >> 10, static_cast<double>(g_soft_ns) / 300.0 / 1e6);
        g_soft_calls_sent = g_soft_calls_matched = 0;
        g_soft_ns = 0;
    }
    // the files shown from copies, for the DMA's calls this frame
    g_soft_groups.clear();
    for (auto &[ch, m] : g_soft) {
        if (!m.applied) continue;
        auto at = std::find_if(g_soft_groups.begin(), g_soft_groups.end(), [&](const SoftGroup &x) { return x.file == m.file; });
        if (at == g_soft_groups.end()) g_soft_groups.push_back({m.file, m.file + m.span, {}}), at = g_soft_groups.end() - 1;
        at->users.push_back({ch, &m});
    }
    // two characters on one file and only one of them soft: the other's calls must stay on the game's file, so the group keeps
    // every character drawn from it (a user with no copy sends the call back to the file)
    for (SoftGroup &grp : g_soft_groups)
        for (const auto &[ch, file] : chars)
            if (file == grp.file && std::none_of(grp.users.begin(), grp.users.end(), [&](const auto &u) { return u.first == ch; }))
                grp.users.push_back({ch, nullptr});
}

// the skin matrix's rotation of bone `bone` (inverse bind x world, the rows 0-2 of the 3x3)
void soft_skin_rotation(std::uint32_t bone, float out[9]) {
    const std::uint32_t blk = ld32(bone + 0xE4);
    float ib[9], wm[9];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) ib[3 * i + j] = word_float(ld32(blk + 0x90 + 16u * i + 4u * j)), wm[3 * i + j] = word_float(ld32(bone + 0x10 + 16u * i + 4u * j));
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) out[3 * i + j] = ib[3 * i] * wm[j] + ib[3 * i + 1] * wm[3 + j] + ib[3 * i + 2] * wm[6 + j];
}
}  // namespace
}  // namespace (the public part of the soft regions, ps2/system.hpp)
// rawdanger-recomp (v0.10.29, docs/MODELS.md "Lighting"): whether the data VIF1 is sent now is a character's piece, for the softer
// character lighting's rigid pieces. dmac.cpp tells each tag of VIF1's chain: a call whose target follows a piece header (0x30 bytes:
// 0x58, 0, 4, ...) and starts with a ret tag is a character's piece (a model file or a soft region's copy of one); the ret tag there
// carries its batches (UNPACKs and MSCNTs), so VU1's kicks while it is sent are that piece's. Any other tag ends it. (Model files'
// sizes are not known: between them lies map data, which a range would take for a character's.)
bool g_vif1_from_char = false, g_call_is_piece = false;
// The player's pose (v0.10.29, the wet sheen): his bones' skin rotations (what a skinned piece's palette starts with) and their
// places, taken each step and read by the character light pass, which may run on the
// vector thread a step behind: two copies, the one written and the one shown.
struct HeroPose { int count = 0; float skin[96][9], pos[96][3]; };
HeroPose g_pose[2];
std::atomic<int> g_pose_live{0};
void hero_pose_update() {
    HeroPose &p = g_pose[g_pose_live.load(std::memory_order_relaxed) ^ 1];
    p.count = 0;
    if (g_head.player && g_head.table) {
        const std::uint32_t pid = ld32(g_head.player);
        const std::uint32_t ch = pid < 235u ? ld32(g_head.table + 4u * pid) : 0u;
        const std::uint32_t model = in_ram(ch) ? ld32(ch + g_head.model) : 0u;
        if (in_ram(model))
            for (std::uint32_t b = ld32(model + 4u); p.count < 96 && in_ram(b); b = ld32(b + 4u)) {
                if (!in_ram(ld32(b + 0xE4))) continue;
                const int k = p.count;
                soft_skin_rotation(b, p.skin[k]);
                for (int i = 0; i < 3; ++i) p.pos[k][i] = word_float(ld32(b + 0x40 + 4u * i));
                bool fine = std::isfinite(p.pos[k][0]) && std::isfinite(p.pos[k][2]);
                for (int i = 0; i < 9; ++i) fine = fine && std::isfinite(p.skin[k][i]);
                if (fine) ++p.count;
            }
    }
    g_pose_live.fetch_xor(1, std::memory_order_release);
}
void note_vif1_tag(std::uint32_t id, bool call_to_piece) {
    if (id == 5) g_call_is_piece = call_to_piece, g_vif1_from_char = false;
    else if (id == 6) g_vif1_from_char = g_call_is_piece, g_call_is_piece = false;
    else g_vif1_from_char = false;
}
std::atomic<std::uint64_t> g_stall_code_us{0}, g_stall_disc{0};
void stall_code_ms(double ms) { g_stall_code_us.fetch_add(static_cast<std::uint64_t>(ms * 1000.0), std::memory_order_relaxed); }
void stall_disc_bytes(std::uint64_t bytes) { g_stall_disc.fetch_add(bytes, std::memory_order_relaxed); }
void stall_take(double &code_ms, std::uint64_t &disc_bytes) {
    code_ms = static_cast<double>(g_stall_code_us.exchange(0, std::memory_order_relaxed)) / 1000.0;
    disc_bytes = g_stall_disc.exchange(0, std::memory_order_relaxed);
}
std::uint32_t vif1_piece_flags() { return g_vif1_from_char ? 1u : 0u; }
// A skinned piece is the player's when the character's place it is drawn at (the skinned program's data 1) is within 0.75 m of his
// first bone, across the floor, and its palette starts with one of his skin rotations (to 0.05: the light pass may see the step
// before the one taken last). (The player's pieces measured are all skinned: none is drawn by the rigid program.)
bool hero_palette(const float m[9], const float place[3]) {
    const HeroPose &p = g_pose[g_pose_live.load(std::memory_order_acquire)];
    if (!p.count || std::hypot(p.pos[0][0] - place[0], p.pos[0][2] - place[2]) > 0.75f) return false;
    for (int k = 0; k < p.count; ++k) {
        float err = 0.0f;
        for (int i = 0; i < 9 && err < 0.05f; ++i) err = std::max(err, std::fabs(p.skin[k][i] - m[i]));
        if (err < 0.05f) return true;
    }
    return false;
}
float hero_wet_shown() { return g_wet_shown; }

#include "faces.inc"

// dmac.cpp: a DMA call on VIF1's channel into a model file with copies: the copy of the character whose bones made the palette
// before it (tag_at: the call's tag), or the file itself
std::uint32_t soft_call(std::uint32_t target, std::uint32_t tag_at) {
    if (g_soft_groups.empty()) return target;
    for (const SoftGroup &grp : g_soft_groups) {
        if (target < grp.file || target >= grp.end) continue;
        const SoftModel *pick = nullptr;
        if (grp.users.size() == 1) {
            pick = grp.users[0].second;
        } else {
            // the palette: a quadword (count, ...) then count matrices, ending at the call's tag
            const auto any = std::find_if(grp.users.begin(), grp.users.end(), [](const auto &u) { return u.second != nullptr; });
            if (any == grp.users.end() || tag_at >= kRamSize) return target;
            if (std::none_of(any->second->moved.begin(), any->second->moved.end(), [&](const auto &x) { return x.first == target - grp.file; })) return target;
            const auto fb = any->second->first_bone.find(target - grp.file);
            if (fb == any->second->first_bone.end() || fb->second < 0) return target;
            const int bone = fb->second;
            float seen[9] = {};
            bool found = false;
            for (std::uint32_t count = 1; count <= 8 && !found; ++count) {
                const std::uint32_t head = tag_at - 64u * count - 16u;
                if (head >= kRamSize || ld32(head) != count) continue;
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j) seen[3 * i + j] = word_float(ld32(head + 16u + 16u * i + 4u * j));
                found = true;
            }
            if (!found) return target;
            float best = 0.02f;   // (a closer match than this, or the game's file: two crowd members in step look the same anyway)
            for (const auto &[ch, m] : grp.users) {
                const std::uint32_t model = ld32(ch + g_head.model);
                std::uint32_t b = ld32(model + 4u);
                for (int k = 0; k < bone && in_ram(b); ++k) b = ld32(b + 4u);
                if (!in_ram(b) || !in_ram(ld32(b + 0xE4))) continue;
                float rot[9];
                soft_skin_rotation(b, rot);
                float err = 0.0f;
                for (int k = 0; k < 9; ++k) err = std::max(err, std::fabs(rot[k] - seen[k]));
                if (err < best) best = err, pick = m;
            }
            ++g_soft_calls_matched;
        }
        if (!pick || !pick->applied) return target;
        const std::uint32_t off = target - grp.file;
        if (std::none_of(pick->moved.begin(), pick->moved.end(), [&](const auto &x) { return x.first == off; })) return target;
        ++g_soft_calls_sent;
        return kSoftWindow + pick->copy[pick->live] + (target - grp.file);
    }
    return target;
}
const std::uint8_t *soft_window(std::uint32_t address) {
    if (!g_soft_window) return nullptr;
    return g_soft_window.get() + ((address - kSoftWindow) & (kSoftWindowSize - 16u));
}
bool soft_window_on() { return !g_soft_groups.empty(); }

// Settings > Debug: 0 off, 1 on, 2 the nearest character's regions held up (to see them), 3 everyone's
int soft_mode() { return !g_soft_on.load() ? 0 : g_soft_test == -2 ? (g_soft_shake.load() ? 4 : 2) : g_soft_test == 999 ? 3 : 1; }
std::string soft_status() {   // v0.10.37: the nearest character's regions, as moved now (with soft_mode 4)
    std::lock_guard<std::mutex> hold(g_soft_status_lock);
    return g_soft_status;
}
void set_soft_mode(int mode) {
    g_soft_shake = mode == 4;
    g_soft_test = mode == 2 || mode == 4 ? -2 : mode == 3 ? 999 : -1;
    g_soft_on = mode != 0;
    std::lock_guard<std::mutex> hold(g_soft_lock);
    g_soft_marked_now.push_back(0);   // (0: nothing to toggle, but every model is read again, so a test bust comes and goes)
}
bool soft_log() { return g_soft_log.load(); }
void set_soft_log(bool on) { g_soft_log = on; }
// the nearest character's model given a bust, or taken off the list; what was done, for the note
std::string soft_mark_nearest() {
    const std::uint64_t sig = g_soft_nearest_sig.load();
    if (!sig) return "Soft regions: no one near (only while playing, within 20 m, with Body language on)";
    const bool built_in = std::find(std::begin(kSoftBuiltIn), std::end(kSoftBuiltIn), sig) != std::end(kSoftBuiltIn);
    if (built_in) return "Soft regions: the nearest character's model is in the built-in list";
    bool had;
    {
        std::lock_guard<std::mutex> hold(g_soft_lock);
        had = std::find(g_soft_listed.begin(), g_soft_listed.end(), sig) != g_soft_listed.end();
        g_soft_marked_now.push_back(sig);
    }
    char text[200];
    std::snprintf(text, sizeof text, "Soft regions: the nearest character's model (%016llX) %s soft_models.txt", static_cast<unsigned long long>(sig), had ? "taken out of" : "added to");
    std::fprintf(stderr, "[soft] %s\n", text);
    return text;
}
namespace {

void head_follow_call(Cpu &c) {
    const std::uint32_t back = c.r[31].w[0];
    const std::uint32_t bone = c.r[4].w[0];
    // v0.10.44 (a report: the first level loaded from the developers' map select while the opening played: "graphics turn all black
    // and it crashed"): the game's bone loop handed its bone builder pointers that were floats (0x10000000, 0x43250000, 0xBB3F7F40:
    // a model's chain read after its memory was used again), and the builder wrote its matrices there: into the DMA and VIF
    // registers (0x10E52780...), so VIF1 lost its stream and the picture stopped. A bone outside main memory is not built: the
    // registers stay whole and the game goes on (the stale character is left out until the game itself drops it).
    if (bone != 0 && (bone < 0x100000u || bone >= 0x2000000u || (bone & 0xFu) != 0u)) {
        static int told = 0;
        if (told++ < 5) std::fprintf(stderr, "[body] the game asked for bone %08X (not in main memory): not built (frame %llu)\n", bone, static_cast<unsigned long long>(frame_count()));
        c.r[2].sd[0] = 0;
        return;
    }
    shadow_eye_tilt();   // v0.10.46: the shadow light's eye, moved before the shadow's casters are built (below)
    // tests: PS2_BODY_COLD_TEST=1 puts every character's bones at one place before the first build after a state load, as a scene
    // that has just loaded has them (the v0.10.22 layers went off for good after one)
    if (static bool cold = std::getenv("PS2_BODY_COLD_TEST") != nullptr; cold && g_head.table) {
        cold = false;
        for (std::uint32_t ch_i = 0; ch_i < 235; ++ch_i) {
            const std::uint32_t ch = ld32(g_head.table + 4u * ch_i);
            if (!in_ram(ch) || !in_ram(ld32(ch + g_head.model))) continue;
            int n = 0;
            for (std::uint32_t b = ld32(ld32(ch + g_head.model) + 4u); n < 96 && in_ram(b); b = ld32(b + 4u), ++n)
                for (std::uint32_t k = 0; k < 3; ++k) st32(b + 0x40u + 4u * k, 0);
        }
        std::fprintf(stderr, "[body] cold test: every bone at one place\n");
    }
    // v0.10.26: the soft regions, once a frame, at the player's first bone
    if (bone && g_head.table) {
        const std::uint32_t pch = ld32(g_head.table + 4u * ld32(g_head.player));
        if (in_ram(pch) && in_ram(ld32(pch + g_head.model)) && ld32(ld32(pch + g_head.model) + 4u) == bone) {
            static std::uint64_t last = 0;
            const std::uint64_t now = frame_count();
            if (now != last) {
                const float dt = std::clamp(static_cast<float>(now - last) / 60.0f, 1.0f / 60.0f, 0.1f);
                last = now;
                face_step(dt);   // v0.10.66: before the regions (faces.inc)
                soft_step(dt);
            }
        }
    }
    int idx = bone ? hero_bone_index(bone) : -1;
    // v0.10.22: the layers by bone number (and the head's turn) only for a player whose model has the heroes' layout; another
    // layout gets the layers every character gets (its parts found from its tree)
    if (idx >= 0 && !player_has_hero_layout()) {
        // the step for the others then comes at the player's first bone (the heroes' layout: at the hips, in anim_step)
        if (idx == 0 && physics_live()) {
            static std::uint64_t last = 0;
            const std::uint64_t now = frame_count();
            const float dt = std::clamp(static_cast<float>(now - last) / 60.0f, 1.0f / 60.0f, 0.25f);
            last = now;
            const std::uint32_t pid = ld32(g_head.player), ch = ld32(g_head.table + 4u * pid);
            const float at[3] = {word_float(ld32(ch + 0x40)), word_float(ld32(ch + 0x44)), word_float(ld32(ch + 0x48))};
            others_step(dt, at);
        }
        idx = -1;
    }
    const bool lively = idx >= 0 && anim_live();
    const bool phys = idx >= 0 && physics_live();   // (v0.10.37: the cloth in every scenario)
    if (lively) smooth_local(idx, bone);
    call(c, g_head.fn, 1);
    if (guest_unwound(c)) return;
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
    if (phys && idx == 4) anim_step();
    if (lively && !hero_hair_layer(idx, bone) && (idx == 5 || idx == 6 || idx == 16 || idx == 23 || idx == 19 || idx == 20 || idx == 26 || idx == 27 || (idx >= 30 && idx < 48))) anim_layers(idx, bone);
    else if (!lively && phys && !hero_hair_layer(idx, bone) && idx >= 30 && idx < 48) anim_layers(idx, bone);   // (the coat's tails only)
    if (idx < 0 && bone && !g_other_bone.empty() && physics_live()) {   // v0.10.22: another character's bone
        const auto it = g_other_bone.find(bone);
        if (it != g_other_bone.end()) other_layers(bone, it->second, anim_live());
    }
    if (bone == 0 || idx < 0 || static_cast<std::uint32_t>(idx) != g_head.index) return;
    // v0.10.32: the body in the first-person view: the eye is inside the head, so the head bone is folded to its joint (its three
    // axes scaled to almost nothing); what hangs from it (hair, face) is made from it after this and folds with it
    if (g_first_body.load(std::memory_order_relaxed) && first_head_folded()) {
        for (std::uint32_t r = 0; r < 3; ++r)
            for (std::uint32_t k = 0; k < 3; ++k) {
                const std::uint32_t a = bone + 0x10u + 0x10u * r + 4u * k;
                st32(a, float_word(word_float(ld32(a)) * 0.001f));
            }
    }
    note_step();
    hero_pose_update();   // v0.10.29: the player's pose, for the wet sheen
    update_wet_look(bone);
    float want_yaw = 0.0f, want_pitch = 0.0f;
    const std::uint32_t cam = ld32(g_head.pointer);
    const bool live = g_head_on.load(std::memory_order_relaxed) && ld32(g_head.when) == g_head.when_value && cam >= 0x100000u &&
                      cam < 0x2000000u && ld32(cam + g_head.mode) == 0 && ms_since_cinema_bars() > 1000;
    if (live) {
        const float cx = word_float(ld32(cam + g_head.pivot)) - word_float(ld32(cam + g_head.place));
        const float cy = word_float(ld32(cam + g_head.pivot + 4)) - word_float(ld32(cam + g_head.place + 4));
        const float cz = word_float(ld32(cam + g_head.pivot + 8)) - word_float(ld32(cam + g_head.place + 8));
        const float hx = -word_float(ld32(bone + 0x30)), hz = -word_float(ld32(bone + 0x38));
        const float ground = std::sqrt(cx * cx + cz * cz);
        if (std::isfinite(ground) && ground > 0.05f && hx * hx + hz * hz > 0.01f) {
            float d = std::atan2(cx, cz) - std::atan2(hx, hz);
            while (d > 3.14159265f) d -= 6.28318531f;
            while (d < -3.14159265f) d += 6.28318531f;
            const float limit = 1.05f;
            // past 60 degrees the head stays at the limit; past 120 (the camera in front of the hero) it comes back to the middle
            const float fade = 1.0f - std::clamp((std::fabs(d) - 2.0f) / 0.6f, 0.0f, 1.0f);
            want_yaw = std::clamp(d, -limit, limit) * fade;
            // y grows downward in Raw Danger: a camera looking down has the pivot under (greater y than) its place
            want_pitch = std::clamp(std::atan2(cy, ground) * 0.5f, -0.35f, 0.35f) * fade;
        }
    }
    // v0.10.21, Body language: a glance at someone near (standing a moment), the head down a little when hurt or out of breath,
    // and its small wandering standing still (the head's own turn, so it works with [Head follows camera] off as well)
    if (lively) {
        const float hx = -word_float(ld32(bone + 0x30)), hz = -word_float(ld32(bone + 0x38));
        if (g_hb.gaze > 0.01f && hx * hx + hz * hz > 0.01f) {
            const float px = word_float(ld32(bone + 0x40)), pz = word_float(ld32(bone + 0x48));
            float d = std::atan2(g_hb.gaze_at[0] - px, g_hb.gaze_at[2] - pz) - std::atan2(hx, hz);
            while (d > 3.14159265f) d -= 6.28318531f;
            while (d < -3.14159265f) d += 6.28318531f;
            if (std::fabs(d) < 1.75f) want_yaw += (std::clamp(d, -1.0f, 1.0f) - want_yaw) * g_hb.gaze;
        }
        const float idle = std::min(1.0f, g_hb.idle_for / 2.0f);
        want_yaw += 0.035f * std::sin(g_hb.drift_phase[0]) * idle;
        want_pitch += 0.025f * std::sin(g_hb.drift_phase[1]) * idle + 0.12f * g_hb.hurt + 0.05f * g_hb.exertion * g_hb.idle;
    }
    // 12 % of the way a step at 20 steps a second; the same pace in time at 30 or 60 (the European constants, docs/FRAMERATE.md)
    const float ease = at_step_rate(0.12f);
    g_head_yaw += (want_yaw - g_head_yaw) * ease;
    g_head_pitch += (want_pitch - g_head_pitch) * ease;
    if (const char *t = std::getenv("PS2_HEAD_TEST")) {   // tests: a fixed turn "yaw,pitch" in radians
        float y = 0, p = 0;
        if (std::sscanf(t, "%f,%f", &y, &p) == 2) g_head_yaw = y, g_head_pitch = p;
    }
    if (const float t = g_head_test.load(std::memory_order_relaxed); t != 0.0f) g_head_yaw = t, g_head_pitch = 0.0f;   // debug: a fixed turn
    if (std::fabs(g_head_yaw) < 1e-4f && std::fabs(g_head_pitch) < 1e-4f) return;
    const float up[3] = {0.0f, 1.0f, 0.0f};
    rotate_rows(bone, up, g_head_yaw);
    float right[3] = {word_float(ld32(bone + 0x10)), 0.0f, word_float(ld32(bone + 0x18))};
    const float rl = std::sqrt(right[0] * right[0] + right[2] * right[2]);
    if (rl > 0.1f) {
        right[0] /= rl, right[2] /= rl;
        rotate_rows(bone, right, g_head_pitch);
    }
}
struct HeadFollowSetup {
    HeadFollowSetup() {
        const char *v = std::getenv("PS2_HEAD_FOLLOW");
        if (!v || !*v) v = "CA,323EA4,323FB0,5EAC80,48F3E4,F0,7,48F4E0,3EC,160,310,48F488=15";
        unsigned long x[13] = {};
        if (std::sscanf(v, "%lx,%lx,%lx,%lx,%lx,%lx,%lx,%lx,%lx,%lx,%lx,%lx=%lx", &x[0], &x[1], &x[2], &x[3], &x[4], &x[5], &x[6], &x[7], &x[8],
                        &x[9], &x[10], &x[11], &x[12]) != 13 || x[0] >= kHostCalls)
            return;
        auto u = [&](int i) { return static_cast<std::uint32_t>(x[i]); };
        g_head = {true, u(0), u(1), u(2), u(3), u(4), u(5), u(6), u(7), u(8), u(9), u(10), u(11), u(12)};
        register_host_call(g_head.call, &head_follow_call);
        if (const char *on = std::getenv("PS2_HEAD_FOLLOW_ON"); on && *on == '0') g_head_on = false;
    }
};
HeadFollowSetup g_head_setup;
}  // namespace
std::uint64_t hero_steps() { return g_steps.load(std::memory_order_relaxed); }

float hero_wetness() {
    const HeroWet &h = hero_wet_setup();
    float wet = -1.0f;
    for_hero_things([&](std::uint32_t t) {
        if (ld8(t + h.worn) == 1) wet = std::max(wet, word_float(ld32(t + h.wet)) / static_cast<float>(h.most ? h.most : 100));
    });
    return wet;
}
// v0.10.18: each worn thing's wetness (0 ... 1), up to `most` of them; the count (0: no hero, or the game does not say)
int hero_wet_each(float *out, int most) {
    const HeroWet &h = hero_wet_setup();
    int n = 0;
    for_hero_things([&](std::uint32_t t) {
        if (n < most && ld8(t + h.worn) == 1) out[n++] = std::clamp(word_float(ld32(t + h.wet)) / static_cast<float>(h.most ? h.most : 100), 0.0f, 1.0f);
    });
    // v0.10.33: none marked worn (the taxi driver's six things in the convenience store, all 0 at +0x1C): every thing of his set,
    // whose wetness the game keeps all the same (the lens rain's "under a roof" needs them; without any its drops fell indoors)
    if (n == 0)
        for_hero_things([&](std::uint32_t t) {
            if (n < most) out[n++] = std::clamp(word_float(ld32(t + h.wet)) / static_cast<float>(h.most ? h.most : 100), 0.0f, 1.0f);
        });
    return n;
}
bool set_hero_wetness(float amount) {
    const HeroWet &h = hero_wet_setup();
    const float v = std::clamp(amount, 0.0f, 1.0f) * static_cast<float>(h.most ? h.most : 100);
    bool any = false;
    for_hero_things([&](std::uint32_t t) {
        if (ld8(t + h.worn) == 1) st32(t + h.wet, float_word(v)), any = true;
    });
    return any;
}
std::vector<WaterHit> take_water_hits() {
    std::lock_guard<std::mutex> lock(g_water_lock);
    std::vector<WaterHit> out;
    out.swap(g_water_hits);
    return out;
}
void set_wet_look_on(bool on) { g_wet_look_on = on; }
void set_wet_force(float amount) { g_wet_force = amount; }
float wet_force() { return g_wet_force.load(); }
void set_wet_show(bool on) { g_wet_show = on; }
bool wet_show() { return g_wet_show.load(); }
bool head_follow_available() {
    return g_head.set && ld32(g_head.at) == (0x0C000000u | (((kHostCallBase + 4u * g_head.call) >> 2) & 0x03FFFFFFu));
}
// rawdanger-recomp v0.10.15: Japanese subtitles (host/subtitles_jp.cpp draws them). A message window of Raw Danger hands its line
// to the text box with one call (0x1D2A0C: jal 0x197C30, a0 = the box, a1 = the speaker, a2 = the text, a3 = its style; the
// window is s1). PS2_SUBTITLES_CALL="CALL,AT,ORIGINAL,WINDOWS,BLANKS" (hex; the pnach section [Japanese subtitles] puts the call
// in) makes it a host call: with Japanese chosen and a Japanese text known for the line's name, the box gets the English text as
// spaces (the same lines and lengths, so the game's timing and box stay as they are) and the window drawing lays the Japanese
// line over it. The box keeps the text's address (a list of 16, 0x194DB0), so the blanks go in 16 places of 256 bytes in memory
// the game leaves alone (BLANKS, below its program; the longest line is 93 letters). The windows: a list from WINDOWS, +4 the
// next; +0x6C the line shown (0-31; moved on when it ends, 0x1D21AC), +0x74 how many are waiting, +0x78 the lines (0x58 bytes
// each: +4 the message record: +4 its text, +8 its voice's name).
namespace {
struct SubtitleSetup { bool set = false; std::uint32_t call = 0, at = 0, original = 0, windows = 0, blanks = 0; };
constexpr std::uint32_t kBlankSlots = 16, kBlankSize = 256;
std::uint32_t g_sub_next = 0;
SubtitleSetup g_sub;
std::atomic<bool> g_sub_on{false};
std::mutex g_sub_mutex;
std::string g_sub_name;            // the line now in a box with its English blanked ("" none)
std::uint32_t g_sub_window = 0, g_sub_record = 0;
bool (*g_sub_has)(const std::string &) = nullptr;
std::atomic<std::uint64_t> g_sub_changes{0};
std::atomic<bool> g_sub_log{std::getenv("PS2_SUBTITLES_LOG") != nullptr};   // Settings > Debug: each line in the log
// v0.10.27: the dub of unvoiced lines. A line whose record has no voice name gets a key, the CRC-32 of its text and its speaker
// (the record's flags +0x20: low byte the speaking character, 0xFF none: then the player's character; byte 2 the kind: 2 a
// choice, not said), handed to the window (host/text_voice.cpp), which plays dub\final_text\en|ja\KEY.wav (tools/rd_text_lines.py).
void (*g_text_voice)(const char *key) = nullptr;
std::uint32_t g_text_voice_player = 0x48F3E4;   // (PS2_TEXT_VOICE="PLAYER": the word with the player's character number)
std::uint32_t crc32_of(std::uint32_t a, std::size_t most, std::size_t &length) {
    static std::uint32_t table[256];
    static bool made = false;
    if (!made) {
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        made = true;
    }
    std::uint32_t crc = 0xFFFFFFFFu;
    length = 0;
    for (; length < most; ++length) {
        const std::uint8_t b = ld8(a + static_cast<std::uint32_t>(length));
        if (!b) break;
        crc = table[(crc ^ b) & 0xFF] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

std::string guest_string(std::uint32_t a, std::size_t most) {
    std::string out;
    for (std::size_t i = 0; i < most; ++i) {
        const char ch = static_cast<char>(ld8(a + static_cast<std::uint32_t>(i)));
        if (!ch) break;
        out.push_back(ch);
    }
    return out;
}

void subtitle_call(Cpu &c) {
    const std::uint32_t back = c.r[31].w[0];
    const std::uint32_t window = c.r[17].w[0], text = c.r[6].w[0];
    std::string name;
    std::uint32_t record = 0;
    if (window >= 0x100000u && window < 0x2000000u) {
        const std::uint32_t line = ld32(window + 0x6C);
        if (line < 32) {
            record = ld32(window + 0x78 + line * 0x58 + 4);
            if (record >= 0x100000u && record < 0x2000000u && ld32(record + 4) == text) {
                const std::uint32_t n = ld32(record + 8);
                if (n >= 0x100000u && n < 0x2000000u) name = guest_string(n, 40);
            }
        }
    }
    if (record >= 0x100000u && record < 0x2000000u) {   // v0.10.42: the speaker, for the lips
        const std::uint32_t flags = ld32(record);
        if (((flags >> 16) & 0xFFu) != 2u) {
            std::uint32_t who = flags & 0xFFu;
            if (who == 0xFFu) who = ld32(g_text_voice_player) & 0xFFu;
            if (record != g_talk_record) g_talk_record = record, g_talk_since = g_frames;
            g_talk_who = static_cast<int>(who);
            g_talk_voiced = !name.empty() || (g_text_voice != nullptr);
            g_talk_seen = g_frames;
        }
    }
    // an unvoiced line, once each time it comes up: its key to the window, which plays the dub if there is one (a voiced line
    // stops one still playing)
    if (g_text_voice) {
        static std::uint32_t told_record = 0, told_window = 0;
        if (record != told_record || window != told_window) {
            told_record = record, told_window = window;
            if (name.empty() && record >= 0x100000u && record < 0x2000000u && text >= 0x100000u && text < 0x2000000u) {
                const std::uint32_t flags = ld32(record);   // v0.10.28: the record's own flags come first (+0x20 was the next line's)
                std::uint32_t speaker = flags & 0xFFu;
                if (((flags >> 16) & 0xFFu) != 2u) {   // (a choice is shown, not said)
                    if (speaker == 0xFFu) speaker = ld32(g_text_voice_player) & 0xFFu;
                    std::size_t length = 0;
                    const std::uint32_t crc = crc32_of(text, 512, length);
                    char key[24];
                    std::snprintf(key, sizeof key, "%08X-%02X", crc, speaker);
                    g_text_voice(length ? key : "");
                }
            } else {
                g_text_voice("");
            }
        }
    }
    const std::string english = name.empty() ? std::string() : guest_string(text, kBlankSize);
    const bool japanese = g_sub_on.load(std::memory_order_relaxed) && !name.empty() && english.size() < kBlankSize && g_sub_has && g_sub_has(name);
    {
        std::lock_guard<std::mutex> lock(g_sub_mutex);
        g_sub_name = japanese ? name : std::string();
        g_sub_window = window;
        g_sub_record = record;
    }
    g_sub_changes.fetch_add(1, std::memory_order_relaxed);
    if (g_sub_log.load(std::memory_order_relaxed)) {
        // once per line (the call comes each step while the line is typed)
        static std::uint32_t last_record = 0, last_window = 0;
        if (record != last_record || window != last_window)
            std::fprintf(stderr, "[subtitles] window %08X line %s (%zu letters): %s\n", window, name.empty() ? "(no name)" : name.c_str(), english.size(),
                         japanese ? "Japanese" : (name.empty() ? "English (no voice name)" : g_sub_on.load() ? "English (no Japanese text for it)" : "English"));
        last_record = record, last_window = window;
    }
    if (!japanese) {
        call(c, g_sub.original, 1);
        if (guest_unwound(c)) return;
        c.r[31].sd[0] = static_cast<std::int32_t>(back);
        return;
    }
    // the English text as spaces, its line breaks kept (the next of the 16 places: the box's list holds no more)
    const std::uint32_t blank = g_sub.blanks + (g_sub_next++ % kBlankSlots) * kBlankSize;
    for (std::size_t i = 0; i < english.size(); ++i) st8(blank + static_cast<std::uint32_t>(i), english[i] == '\n' ? '\n' : ' ');
    st8(blank + static_cast<std::uint32_t>(english.size()), 0);
    c.r[6].sd[0] = static_cast<std::int32_t>(blank);
    call(c, g_sub.original, 1);
    if (guest_unwound(c)) return;
    c.r[31].sd[0] = static_cast<std::int32_t>(back);
}
struct SubtitleCallSetup {
    SubtitleCallSetup() {
        const char *v = std::getenv("PS2_SUBTITLES_CALL");
        // v0.10.18: Raw Danger's when nothing says (port.sh's exploring runs have no launcher to set it: without the call the run
        // stopped at the first subtitle, "missing code at 0x0FF00330"); the call only ever runs where [Japanese subtitles] put it
        if (!v || !*v) v = "CC,1D2A0C,197C30,629720,FF000";
        unsigned long n = 0, at = 0, original = 0, windows = 0, blanks = 0;
        if (std::sscanf(v, "%lx,%lx,%lx,%lx,%lx", &n, &at, &original, &windows, &blanks) != 5 || n >= kHostCalls || !blanks ||
            blanks + kBlankSlots * kBlankSize > 0x2000000u)
            return;
        g_sub = {true, static_cast<std::uint32_t>(n), static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(original), static_cast<std::uint32_t>(windows),
                 static_cast<std::uint32_t>(blanks)};
        register_host_call(g_sub.call, &subtitle_call);
    }
};
SubtitleCallSetup g_sub_setup;
}  // namespace

void set_text_voice(void (*play)(const char *key)) {
    if (const char *v = std::getenv("PS2_TEXT_VOICE"); v && *v) g_text_voice_player = static_cast<std::uint32_t>(std::strtoul(v, nullptr, 16));
    g_text_voice = play;
}
void set_subtitle_log(bool on) { g_sub_log = on; }
bool subtitle_log() { return g_sub_log.load(); }
bool subtitles_available() {
    return g_sub.set && ld32(g_sub.at) == (0x0C000000u | (((kHostCallBase + 4u * g_sub.call) >> 2) & 0x03FFFFFFu));
}
void set_subtitles_japanese(bool on, bool (*has_line)(const std::string &)) {
    g_sub_has = has_line;
    g_sub_on = on;
}
// the line whose Japanese text is to be drawn now ("" none): it stays while its window still shows that record
std::string subtitle_now() {
    std::lock_guard<std::mutex> lock(g_sub_mutex);
    if (g_sub_name.empty() || !g_sub_on.load(std::memory_order_relaxed)) return {};
    const std::uint32_t w = g_sub_window;
    if (w < 0x100000u || w >= 0x2000000u || static_cast<std::int32_t>(ld32(w + 0x74)) <= 0) return {};
    const std::uint32_t line = ld32(w + 0x6C);
    if (line >= 32 || ld32(w + 0x78 + line * 0x58 + 4) != g_sub_record) return {};
    // the window must still be in the game's list (a closed one is taken out)
    bool listed = false;
    for (std::uint32_t at = ld32(g_sub.windows), guard = 0; at >= 0x100000u && at < 0x2000000u && guard < 64; at = ld32(at + 4), ++guard)
        if (at == w) { listed = true; break; }
    return listed ? g_sub_name : std::string();
}

namespace {
bool head_call_in_place() { return head_follow_available(); }
}  // namespace
void set_head_follow(bool on) { g_head_on = on; }
void set_head_test(float radians) { g_head_test = radians; }
void set_anim_layers(bool on) { g_anim_on = on; }
void set_anim_gain(float gain) { g_anim_gain = gain; }
float anim_gain() { return g_anim_gain.load(); }
float head_test() { return g_head_test.load(); }
void add_camera_orbit_turn(float radians) {
    float now = g_orbit_turn.load();
    while (!g_orbit_turn.compare_exchange_weak(now, std::clamp(now + radians, -0.6f, 0.6f))) {}
}

// For tests without a running emulation (host/pad_test.cpp): take over the host's pad state now, as the next frame boundary would.
void latch_pads_now() { latch_pads(); }
void set_drive_back(bool on) { g_drive_back = on; }   // v0.10.32 (latch_pads)
void set_boat_steer(bool on) { g_boat_steer = on; }   // v0.10.68
void set_car_windows(bool clear) { g_car_windows = clear; }   // v0.10.74
bool car_windows_clear() { return g_car_windows.load(std::memory_order_relaxed); }
void set_drive_steer(bool on) { g_drive_steer = on; }   // v0.10.33
bool drive_steer_available() { const char *v = std::getenv("PS2_DRIVE_CAR"); return v && *v; }
bool drive_back_available() { const char *v = std::getenv("PS2_DRIVE_BACK"); return v && *v; }
std::uint16_t pad_rumble(int pad) {
    if (g_options.netplay_frame && g_options.netplay_player == 2 && pad == 0) return iop::sio2::rumble(1);
    return iop::sio2::rumble(pad);
}
void set_audio_sink(std::function<void(const std::int16_t *, std::size_t)> sink) { iop::spu2::set_sink(std::move(sink)); }


// ---------------------------------------------------------------------------------------------------------------- crash information

#ifdef _WIN32
extern "C" {
void *__stdcall GetModuleHandleW(const wchar_t *);
void *__stdcall GetProcAddress(void *, const char *);
void *__stdcall GetCurrentThread();
int __cdecl _close(int);
}
#endif
namespace crash {

namespace {

// the name for the crash report and the shorter one the system shows (Linux keeps 15 characters)
struct ThreadInfo {
    const char *report;
    const char *system;
    const char *test;  // the name PS2_CRASH_TEST uses
};
constexpr ThreadInfo kThreads[] = {
    {"main (window)", "ps2 main", "main"},
    {"emulation (EE)", "ps2 emulation", "game"},
    {"vector unit (VU1)", "ps2 vu1", "vu"},
    {"window and drawing (GPU)", "ps2 gpu", "gpu"},
    {"sound", "ps2 sound", "sound"},
    {"live compiler (EE code)", "ps2 live-ee", "live-ee"},
    {"live compiler (VU programs)", "ps2 live-vu", "live-vu"},
    {"log copy", "ps2 log", "tee"},
    {"watchdog", "ps2 watchdog", "watchdog"},
    {"drawing helper (tiles)", "ps2 tiles", "tiles"},
};
static_assert(sizeof kThreads / sizeof kThreads[0] == static_cast<std::size_t>(Thread::Count));

thread_local const char *t_name = nullptr;
void (*g_hook)() = nullptr;

enum class Kind { access, read, stack, divide, illegal, abort, thrown, param, live };
std::uint64_t g_test_frame = 0;
Kind g_test_kind = Kind::access;
std::string g_test_here;  // main, emu or tee: PS2_CRASH_TEST's thread when it is one of the fixed places

constexpr int kMaxLive = 1024;
LiveLibrary g_live[kMaxLive];
std::atomic<int> g_live_count{0};
std::mutex g_live_mutex;  // only between two loaders; the report reads without it

[[gnu::noinline]] int recurse(int depth) {
    // A frame this big is probed from the top down, so the overflow is found while most of a page is still left (under Wine the
    // handler has no room at all when the last bytes are used up one small frame after the other).
    volatile char pad[1000000];  // not a power of two: the last level then ends well above the limit
    pad[0] = static_cast<char>(depth);
    return recurse(depth + 1) + pad[0];
}

[[noreturn]] void fail(Kind kind) {
    switch (kind) {
    case Kind::access: *reinterpret_cast<volatile int *>(static_cast<std::uintptr_t>(g_test_frame & 0)) = 1; break;
    case Kind::read: {
        volatile int value = *reinterpret_cast<volatile int *>(static_cast<std::uintptr_t>(g_test_frame & 0));
        (void)value;
        break;
    }
    case Kind::stack: std::exit(recurse(0)); break;
    case Kind::divide: {
        volatile int zero = 0, some = 7;  // both unknown: 1 / x alone is turned into a comparison by the compiler, without a division
        std::exit(some / zero);
        break;
    }
    case Kind::illegal: __builtin_trap();
    case Kind::abort: std::abort();
    case Kind::thrown: throw std::runtime_error("PS2_CRASH_TEST");
    case Kind::live: {
        // a fault inside live-compiled code: the newest live library's init function (ps2_ee_live_init / ps2_vu_live_init) is called
        // with null pointers, which it writes through (test_fire waits until a library is loaded)
        int count = 0;
        const LiveLibrary *libraries = live_libraries(count);
        if (count > 0) {
            using InitFn = const void *(*)(const void *, std::uint32_t *);
            std::fprintf(stderr, "%p\n", reinterpret_cast<InitFn>(const_cast<void *>(libraries[count - 1].inside))(nullptr, nullptr));
        }
        break;
    }
    case Kind::param:
#ifdef _WIN32
        _close(12345);  // the C runtime calls its invalid-parameter handler for a file number that is not open
#endif
        break;
    }
    std::abort();  // a kind that did not end the program here (param outside Windows)
}

}  // namespace

int g_test_thread = -1;
std::atomic<std::uint64_t> g_last_syscall{0};

void set_thread_hook(void (*hook)()) { g_hook = hook; }

const char *thread_name() { return t_name; }

void enter_thread(Thread thread) {
    const ThreadInfo &info = kThreads[static_cast<std::size_t>(thread)];
    t_name = info.report;
#ifdef _WIN32
    // SetThreadDescription (Windows 10 1607 on) names the thread for debuggers and profilers; looked up so older systems still start
    using SetDescription = long(__stdcall *)(void *, const wchar_t *);
    if (void *kernel = GetModuleHandleW(L"kernel32.dll"))
        if (const auto set = reinterpret_cast<SetDescription>(GetProcAddress(kernel, "SetThreadDescription"))) {
            wchar_t wide[32];
            std::size_t i = 0;
            for (; info.system[i] && i < 31; ++i) wide[i] = static_cast<unsigned char>(info.system[i]);
            wide[i] = 0;
            set(GetCurrentThread(), wide);
        }
#elif !defined(__EMSCRIPTEN__) && defined(__linux__)
    pthread_setname_np(pthread_self(), info.system);
#elif defined(__APPLE__)
    pthread_setname_np(info.system);  // macOS names only the calling thread
#endif
    os::note_thread_clock(info.system);   // v0.10.22: its processor time for the stats
    if (g_hook) g_hook();
}

Where where() {
    const std::uint64_t call = g_last_syscall.load(std::memory_order_relaxed);
    return Where{g_frames, g_cpu.pc, g_cpu.r[31].w[0], g_cpu.r[29].w[0], kernel::current_thread(), static_cast<std::uint32_t>(call >> 32),
                 static_cast<std::uint32_t>(call), call != 0};
}

void note_live_library(Thread kind, const void *inside) {
    std::lock_guard lock(g_live_mutex);
    const int n = g_live_count.load(std::memory_order_relaxed);
    if (n >= kMaxLive) return;
    std::uint64_t base = 0;
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    Dl_info info{};
    if (dladdr(inside, &info) && info.dli_fbase) base = reinterpret_cast<std::uint64_t>(info.dli_fbase);
#endif
    g_live[n] = LiveLibrary{base, inside, kind};
    g_live_count.store(n + 1, std::memory_order_release);
}

const LiveLibrary *live_libraries(int &count) {
    count = g_live_count.load(std::memory_order_acquire);
    return g_live;
}

void test_parse(const char *spec) {
    if (!spec || !*spec) return;
    const char *colon = std::strchr(spec, ':');
    const std::string key = colon ? std::string(spec, colon) : std::string(spec);
    const char *second = colon ? std::strchr(colon + 1, ':') : nullptr;
    const std::string what = colon ? (second ? std::string(colon + 1, second) : std::string(colon + 1)) : std::string();
    g_test_frame = second ? std::strtoull(second + 1, nullptr, 10) : 0;
    static const std::pair<const char *, Kind> kinds[] = {{"access", Kind::access}, {"write", Kind::access}, {"read", Kind::read},
                                                          {"stack", Kind::stack},   {"divide", Kind::divide}, {"illegal", Kind::illegal},
                                                          {"abort", Kind::abort},   {"throw", Kind::thrown},  {"param", Kind::param},
                                                          {"live", Kind::live}};
    bool known_kind = what.empty();
    for (const auto &[name, kind] : kinds)
        if (what == name) {
            g_test_kind = kind;
            known_kind = true;
        }
    int which = -1;
    if (key == "main" || key == "emu" || key == "tee") g_test_here = key;
    else if (key == "window") which = static_cast<int>(Thread::Gpu);
    else
        for (std::size_t i = 0; i < sizeof kThreads / sizeof kThreads[0]; ++i)
            if (key == kThreads[i].test) which = static_cast<int>(i);
    if ((which < 0 && g_test_here.empty()) || !known_kind) {
        g_test_here.clear();
        std::fprintf(stderr, "[crash-test] PS2_CRASH_TEST=%s not understood: <thread>:<kind>[:<frame>], thread main, emu, game, vu, gpu, sound, live-ee, "
                             "live-vu, tee; kind access, read, stack, divide, illegal, abort, throw, param, live\n", spec);
        return;
    }
    g_test_thread = which;
    if (which >= 0)
        std::fprintf(stderr, "[crash-test] the %s thread will fail on purpose at frame %llu or later (PS2_CRASH_TEST=%s)\n", kThreads[which].report,
                     static_cast<unsigned long long>(g_test_frame), spec);
}

void test_fire(Thread thread) {
    if (g_frames < g_test_frame) return;
    if (g_test_kind == Kind::live && g_live_count.load(std::memory_order_acquire) == 0) return;  // no live library yet
    g_test_thread = -1;  // once
    std::fprintf(stderr, "[crash-test] the %s thread fails on purpose now, frame %llu\n", kThreads[static_cast<std::size_t>(thread)].report,
                 static_cast<unsigned long long>(g_frames));
    std::fflush(stderr);
    fail(g_test_kind);
}

void test_here(const char *where) {
    if (g_test_here.empty() || g_test_here != where) return;
    g_test_here.clear();
    std::fprintf(stderr, "[crash-test] fails on purpose now at %s\n", where);
    std::fflush(stderr);
    fail(g_test_kind);
}

}


}
