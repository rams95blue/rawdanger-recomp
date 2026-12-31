#include "space_sound.hpp"

#include <mutex>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "ps2/env_reverb.hpp"
#include "ps2/video.hpp"

namespace space_sound {
std::atomic<int> g_sky{-1};
namespace {
std::atomic<int> g_mode{0};

constexpr float kRate = 48000.0f;
constexpr int kRing = 2048;   // past samples kept (43 ms): the crossfeed's delay and the reflections

struct State {
    float ring[2][kRing] = {};
    int at = 0;
    float cross_lp[2] = {};   // the other side, dulled (one pole)
    float room_lp[2] = {};    // what the walls give back, dulled (each ear)
    float room = 0.7f;        // how much of a room, eased (indoors 1, in the rain 0.35)
};
State g_s;

// the reflections: delays in ms and gains, different for each ear (so they do not sit in the middle), signs mixed
struct Tap { float ms, gain; };
constexpr Tap kLeft[] = {{5.3f, 0.13f}, {9.7f, -0.10f}, {13.1f, 0.08f}, {17.9f, -0.06f}, {23.3f, 0.045f}, {29.6f, -0.03f}};
constexpr Tap kRight[] = {{6.1f, -0.12f}, {8.9f, 0.10f}, {14.3f, -0.075f}, {19.7f, 0.06f}, {24.9f, -0.04f}, {31.2f, 0.03f}};

inline std::int16_t clip(float v) {
    // a soft knee above 28000 instead of a hard clip
    const float a = std::fabs(v);
    if (a > 28000.0f) {
        const float over = a - 28000.0f;
        v = std::copysign(28000.0f + 4767.0f * std::tanh(over / 4767.0f), v);
    }
    return static_cast<std::int16_t>(std::clamp(v, -32768.0f, 32767.0f));
}
}  // namespace

void set_mode(int mode) { g_mode.store(std::clamp(mode, 0, 2), std::memory_order_relaxed); }
int mode() { return g_mode.load(std::memory_order_relaxed); }
void set_exposure(int sky) { g_sky.store(sky, std::memory_order_relaxed); }

void process(std::int16_t *samples, std::size_t frames) {
    const int m = g_mode.load(std::memory_order_relaxed);
    if (m == 0) return;
    State &s = g_s;
    if (m == 1) {
        // wide: middle and side, the side a third louder
        for (std::size_t i = 0; i < frames; ++i) {
            const float l = samples[2 * i], r = samples[2 * i + 1];
            const float mid = (l + r) * 0.5f * 0.96f, side = (l - r) * 0.5f * 1.35f;
            samples[2 * i] = clip(mid + side);
            samples[2 * i + 1] = clip(mid - side);
        }
        return;
    }
    // headphones
    const int sky = g_sky.load(std::memory_order_relaxed);
    const float room_want = sky == 0 ? 1.0f : sky == 1 ? 0.35f : 0.7f;
    const float cross_a = 1.0f - std::exp(-2.0f * 3.14159265f * 700.0f / kRate);    // the head's shadow: about 700 Hz
    const float room_a = 1.0f - std::exp(-2.0f * 3.14159265f * 4500.0f / kRate);    // walls give back less of the highs
    constexpr int kCrossDelay = 13;                                                   // 0.27 ms: round the head
    constexpr float kCross = 0.36f, kDirect = 1.0f / (1.0f + kCross * 0.35f);
    int tl[6], tr[6];
    for (int k = 0; k < 6; ++k) tl[k] = static_cast<int>(kLeft[k].ms * kRate / 1000.0f), tr[k] = static_cast<int>(kRight[k].ms * kRate / 1000.0f);
    for (std::size_t i = 0; i < frames; ++i) {
        const float l = samples[2 * i], r = samples[2 * i + 1];
        s.at = (s.at + 1) & (kRing - 1);
        s.ring[0][s.at] = l, s.ring[1][s.at] = r;
        s.room += (room_want - s.room) * 0.00002f;   // over a few seconds
        const float dl = s.ring[0][(s.at - kCrossDelay) & (kRing - 1)], dr = s.ring[1][(s.at - kCrossDelay) & (kRing - 1)];
        s.cross_lp[0] += (dr - s.cross_lp[0]) * cross_a;   // into the left ear: the right side, late and dull
        s.cross_lp[1] += (dl - s.cross_lp[1]) * cross_a;
        float ol = (l + s.cross_lp[0] * kCross) * kDirect, or_ = (r + s.cross_lp[1] * kCross) * kDirect;
        // the room: the reflections of what both sides played, dulled
        float el = 0.0f, er = 0.0f;
        for (int k = 0; k < 6; ++k) {
            const int a = (s.at - tl[k]) & (kRing - 1), b = (s.at - tr[k]) & (kRing - 1);
            el += (s.ring[0][a] * 0.7f + s.ring[1][a] * 0.3f) * kLeft[k].gain;
            er += (s.ring[1][b] * 0.7f + s.ring[0][b] * 0.3f) * kRight[k].gain;
        }
        s.room_lp[0] += (el - s.room_lp[0]) * room_a;
        s.room_lp[1] += (er - s.room_lp[1]) * room_a;
        ol += s.room_lp[0] * s.room;
        or_ += s.room_lp[1] * s.room;
        samples[2 * i] = clip(ol);
        samples[2 * i + 1] = clip(or_);
    }
}
}  // namespace space_sound

namespace surroundings {
namespace {
struct Kind { const char *word; const char *name; float hard; float wet; };   // hard: 0 cloth and carpet ... 1 bare tiles and concrete
constexpr Kind kKinds[] = {
    {"kitchen", "tiles", 0.72f, 1.0f}, {"restroom", "tiles", 0.95f, 1.15f}, {"toilet", "tiles", 0.95f, 1.15f}, {"bath", "tiles", 0.95f, 1.15f},
    {"tunnel", "tunnel", 1.0f, 1.35f}, {"underground", "concrete", 0.95f, 1.25f}, {"subway", "concrete", 0.9f, 1.2f}, {"platform", "concrete", 0.85f, 1.15f},
    {"station", "concrete", 0.8f, 1.1f}, {"parking", "concrete", 0.95f, 1.2f}, {"garage", "concrete", 0.95f, 1.2f}, {"sewer", "tunnel", 1.0f, 1.35f},
    {"stair", "concrete", 0.9f, 1.15f}, {"corridor", "corridor", 0.6f, 1.0f}, {"hall", "hall", 0.5f, 1.0f}, {"lobby", "hall", 0.6f, 1.0f},
    {"church", "stone", 0.95f, 1.3f}, {"gym", "hall", 0.8f, 1.2f}, {"warehouse", "concrete", 0.85f, 1.2f}, {"factory", "concrete", 0.8f, 1.15f},
    {"hotel", "carpet", 0.35f, 0.8f}, {"room", "furnished", 0.35f, 0.8f}, {"office", "furnished", 0.35f, 0.8f}, {"store", "furnished", 0.45f, 0.85f},
    {"house", "furnished", 0.35f, 0.8f}, {"apartment", "furnished", 0.35f, 0.8f}, {"convention", "hall", 0.5f, 1.0f}, {"center", "furnished", 0.45f, 0.9f}};
float g_all[16] = {}, g_top[16] = {};
float g_next = 0.0f;
std::string g_text = "not measured yet", g_said;
}  // namespace

float g_inside = 0.0f, g_cover = 0.0f;
float cover() { return g_cover; }   // v0.10.68: how much of the picture's top is nearer than 24 m
float inside() { return g_inside; }
std::mutex g_text_lock;   // v0.10.67: measured on the emulation's thread, read by the settings on the window's
std::string text() { std::lock_guard<std::mutex> hold(g_text_lock); return g_text; }
void say(std::string t) { std::lock_guard<std::mutex> hold(g_text_lock); g_text = std::move(t); }

void frame(float seconds, bool on, const std::string &floor, bool driving) {
    float all[16], top[16];
    static const bool log = std::getenv("PS2_ECHO_LOG") != nullptr;
    if (!on) ps2::env_reverb::set({}), say("off");
    if (!ps2::far_shares(all, top)) {
        ps2::env_reverb::set({});
        say("no graphics card picture to measure");
        return;
    }
    // the last three seconds or so, whichever way the camera looked
    // (v0.10.72: in a place just entered or loaded sooner: for seconds after it still snowed on the lens inside the circus tent)
    static std::string place;
    static float here = 0.0f;
    if (floor != place) place = floor, here = 0.0f;
    here += seconds;
    const float ease = 1.0f - std::exp(-seconds / std::clamp(here, 0.1f, 3.0f));
    for (int i = 0; i < 16; ++i) g_all[i] += (all[i] - g_all[i]) * ease, g_top[i] += (top[i] - g_top[i]) * ease;
    if ((g_next -= seconds) > 0.0f) return;
    g_next = 0.25f;
    float sum = 0.0f, high = 0.0f, far_ = 0.0f, roof = 0.0f, mean = 0.0f;
    for (int i = 0; i < 16; ++i) {
        const float metres = std::exp2(i * 0.5f + 0.25f);
        const float w = i < 3 ? 0.35f : 1.0f;   // (nearer than three metres is mostly people and tables)
        sum += g_all[i] * w, high += g_top[i], mean += g_all[i] * w * std::log(std::min(metres, 90.0f));
        if (metres > 34.0f) far_ += g_all[i] * w;
        if (metres < 24.0f) roof += g_top[i];
    }
    if (sum < 2000.0f) { ps2::env_reverb::set({}); say("nothing to measure"); return; }
    const float walls = std::exp(mean / sum), open = far_ / sum, cover = high > 1000.0f ? roof / high : 0.0f;
    g_cover = cover;
    const int sky = space_sound::g_sky.load(std::memory_order_relaxed);
    float inside = std::clamp((cover - 0.35f) / 0.4f, 0.0f, 1.0f) * std::clamp(1.35f - open * 1.6f, 0.0f, 1.0f);
    if (sky == 1) inside = 0.0f;                              // rained on: no roof, whatever the picture says
    else if (sky == 0) inside = std::max(inside, 0.45f);      // raining, and he stays dry
    g_inside = inside;
    if (!on) return;
    std::string low = floor;
    for (char &c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    Kind kind{"", "plain", 0.5f, 0.95f};
    for (const Kind &k : kKinds)
        if (low.find(k.word) != std::string::npos) { kind = k; break; }
    ps2::env_reverb::Place p;
    const char *name = kind.name;
    if (driving) {   // in a car: a small dull box
        p = {0.05f, 0.30f, 0.22f, 2600.0f, 1.0f}, name = "car";
    } else {
        // inside: the tail by Sabine's rule for a box with walls that far (volume / surface grows with it), the harder the longer;
        // outside: hardly a tail, a clear slap from walls near by, less from far ones
        const float size = std::clamp(walls, 2.0f, 40.0f), soak = 0.40f - 0.31f * kind.hard;
        const float tail = std::clamp(0.161f * size * 0.42f / soak, 0.25f, 3.8f);
        const float in_wet = (0.10f + 0.16f * kind.hard) * kind.wet, in_early = 0.34f + 0.22f * kind.hard;
        const float out_wet = 0.035f * (1.0f - open), out_early = 0.16f * std::clamp(1.0f - open * 1.3f, 0.0f, 1.0f);
        p.wet = out_wet + (in_wet - out_wet) * inside, p.early = out_early + (in_early - out_early) * inside;
        p.seconds = 0.9f + (tail - 0.9f) * inside;
        p.bright = (2200.0f + 4200.0f * kind.hard) * (sky == 1 ? 0.7f : 1.0f);
        p.metres = size;
        if (inside < 0.3f) name = open > 0.5f ? "open" : "street";
    }
    ps2::env_reverb::set(p);
    char line[200];
    std::snprintf(line, sizeof line, "%s, walls %.0f m, %.0f %% inside: echo %.2f, tail %.1f s", name, walls, driving ? 100.0f : inside * 100.0f, p.wet, p.seconds);
    say(line);
    if (log && g_text != g_said) g_said = g_text, std::fprintf(stderr, "[echo] %s: %s (far %.2f, cover %.2f)\n", floor.c_str(), line, open, cover);
}
}  // namespace surroundings
