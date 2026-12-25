#include "space_sound.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace space_sound {
namespace {
std::atomic<int> g_mode{0};
std::atomic<int> g_sky{-1};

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
