// rawdanger-recomp v0.10.69 (recordings: "make the wet spot dynamic on the minimap", "dew are way too static on ui elements", "minimap/ui
// should react to other envirioments like ice"). Before, the stains and beads were a fixed noise that only grew and shrank with one number:
// every wetting looked the same and nothing ever moved. Now there is a little water on them:
//   the sheet   a grid of 96 x 96 cells: drops land where they land, soak in, creep along the paper's fibres (a little more downwards), dry
//               from the edges and the thin places first and leave the brown line of what they carried where the wet stopped; in the cold,
//               frost grows from the edges and from the wet places, and turns to water again when it is warm
//   the beads   (sheet and HUD) land, grow, take in what they touch, and when they are too heavy run down in starts and drop off the lower
//               edge; they freeze where they are in the cold
// How wet it all is follows lens_rain's one number (it can still be read and tested there); where the water is, is worked out here.
#include "ui_water.hpp"

#include "ps2/video.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <random>

namespace ui_water {
namespace {
std::mutex g_lock;
Sheet g_sheet;
std::array<float, kGrid * kGrid> g_grain{}, g_next{};
std::mt19937 g_random{20061108u};
float uniform(float a, float b) { return std::uniform_real_distribution<float>(a, b)(g_random); }
constexpr int at(int x, int y) { return y * kGrid + x; }

void make_grain() {   // the paper: some places take water up faster than others
    static bool made = false;
    if (made) return;
    made = true;
    std::array<float, kGrid * kGrid> a{};
    for (float &v : a) v = uniform(0.0f, 1.0f);
    for (int round_ = 0; round_ < 3; ++round_) {   // longer along the fibres (across) than down
        for (int y = 0; y < kGrid; ++y)
            for (int x = 0; x < kGrid; ++x) {
                const int l = std::max(x - 1, 0), r = std::min(x + 1, kGrid - 1), u = std::max(y - 1, 0), d = std::min(y + 1, kGrid - 1);
                g_grain[at(x, y)] = 0.30f * a[at(x, y)] + 0.25f * (a[at(l, y)] + a[at(r, y)]) + 0.10f * (a[at(x, u)] + a[at(x, d)]);
            }
        a = g_grain;
    }
    float lo = 1.0f, hi = 0.0f;
    for (float v : g_grain) lo = std::min(lo, v), hi = std::max(hi, v);
    for (float &v : g_grain) v = (v - lo) / std::max(hi - lo, 1e-3f);
}

void blot(float cx, float cy, float r, float much) {   // water taken up round a place
    const int x0 = std::max(0, static_cast<int>((cx - r) * kGrid)), x1 = std::min(kGrid - 1, static_cast<int>((cx + r) * kGrid));
    const int y0 = std::max(0, static_cast<int>((cy - r) * kGrid)), y1 = std::min(kGrid - 1, static_cast<int>((cy + r) * kGrid));
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            const float dx = ((x + 0.5f) / kGrid - cx) / r, dy = ((y + 0.5f) / kGrid - cy) / r, d = dx * dx + dy * dy;
            if (d < 1.0f) g_sheet.soak[at(x, y)] = std::min(1.0f, g_sheet.soak[at(x, y)] + much * (1.0f - d));
        }
}

// beads on a surface `wide` x `tall` (the unit is the same as their radius); `heavy`: the radius at which one runs
struct Pool {
    std::vector<Bead> beads;
    std::vector<float> goal, hold;   // the size each settles at; seconds it still clings
    void add(float x, float y, float r, float first) {
        beads.push_back({x, y, r * first, 0.0f, uniform(0.0f, 1.0f), 0.0f}), goal.push_back(r), hold.push_back(uniform(0.4f, 3.0f));
    }
    void drop(std::size_t i) {
        beads[i] = beads.back(), goal[i] = goal.back(), hold[i] = hold.back();
        beads.pop_back(), goal.pop_back(), hold.pop_back();
    }
    // `on_run`: the wet it leaves as it runs
    template <class F> void step(float dt, float clock, float heavy, float aspect, const Weather &w, float dries, F on_run) {
        for (std::size_t i = 0; i < beads.size();) {
            Bead &b = beads[i];
            if (w.cold > 0.02f) b.ice = std::min(1.0f, b.ice + dt * w.cold * (0.10f + 0.16f * b.seed) * (b.vel > 0.02f ? 0.3f : 1.0f));
            else b.ice = std::max(0.0f, b.ice - dt * (0.10f + 0.8f * w.heat + 0.15f * w.falling));
            const float loose = 1.0f - b.ice;
            hold[i] -= dt;
            goal[i] += dt * (0.02f * w.wet * w.falling * heavy - (dries + 0.35f * w.heat) * goal[i] * (0.4f + 0.6f * b.seed)) * loose;
            b.r += (goal[i] - b.r) * std::min(1.0f, dt * 7.0f);
            // too heavy: it goes in starts, wandering a little
            const float want = b.r > heavy * (0.85f + 0.35f * b.seed) && hold[i] <= 0.0f
                                   ? heavy * 9.0f * std::clamp(0.45f + 0.9f * std::sin(clock * 1.7f + b.seed * 97.0f) + 0.3f * std::sin(clock * 4.1f + b.seed * 41.0f), 0.0f, 1.3f) * loose
                                   : 0.0f;
            b.vel += (want - b.vel) * std::min(1.0f, dt * (want > b.vel ? 4.0f : 8.0f));
            if (b.vel > heavy * 0.05f) {
                b.y += b.vel * dt, b.x += b.vel * dt * 0.22f * std::sin(b.y / heavy * 0.35f + b.seed * 50.0f) / aspect;
                goal[i] -= goal[i] * 0.10f * dt;
                on_run(b);
            }
            if (b.r < heavy * 0.07f || b.y - b.r > 1.0f) { drop(i); continue; }
            ++i;
        }
        for (std::size_t a = 0; a < beads.size(); ++a)
            for (std::size_t c = 0; c < beads.size(); ++c) {
                if (a == c || a >= beads.size() || beads[c].r > beads[a].r || (beads[c].r == beads[a].r && c < a) || beads[a].ice > 0.5f || beads[c].ice > 0.5f) continue;
                const float dx = (beads[c].x - beads[a].x) * aspect, dy = beads[c].y - beads[a].y, touch = (beads[a].r + beads[c].r) * 0.80f;
                if (dx * dx + dy * dy >= touch * touch) continue;
                const float m = std::pow(goal[a], 3.0f), n = std::pow(goal[c], 3.0f), s = std::max(m + n, 1e-12f);
                beads[a].x += (beads[c].x - beads[a].x) * n / s, beads[a].y += (beads[c].y - beads[a].y) * n / s;
                goal[a] = std::min(std::cbrt(m + n), heavy * 2.0f), hold[a] = std::min(hold[a], 0.4f);
                drop(c);
                if (a == beads.size()) a = c;   // (the last one took its place)
                --c;
            }
    }
};
Pool g_on_sheet, g_on_hud[2];
float g_clock = 0.0f, g_since = 0.0f, g_mean = 0.0f;
bool g_dirty = false;
float g_fade = 1.0f;   // v0.10.72: how quickly the stains go (keys.ini map_dirt)

void step_sheet(const Weather &w, float dt) {
    make_grain();
    Sheet &s = g_sheet;
    const float shows = std::clamp(w.wet, 0.0f, 1.0f);
    // how much of the sheet should be soaked by now, and how much is: what is missing lands as drops, small ones and now and then a big one
    const float missing = shows * 0.96f - g_mean;
    if (missing > 0.004f) {
        for (float n = dt * (3.0f + 60.0f * std::min(missing, 0.4f)); n > 0.0f; n -= 1.0f) {
            if (n < 1.0f && uniform(0.0f, 1.0f) >= n) break;
            const float u = uniform(0.0f, 1.0f), r = 0.018f + 0.075f * u * u;
            float x = uniform(0.0f, 1.0f), y = uniform(0.0f, 1.0f);
            if (uniform(0.0f, 1.0f) < 0.35f) {   // the edges are where it gets in first
                const float in = uniform(0.0f, 0.06f);
                if (uniform(0.0f, 1.0f) < 0.6f) x = uniform(0.0f, 1.0f) < 0.5f ? in : 1.0f - in; else y = uniform(0.0f, 1.0f) < 0.5f ? in : 1.0f - in;
            }
            blot(x, y, r * 0.55f, uniform(0.5f, 0.95f));
            if (g_on_sheet.beads.size() < 46 && uniform(0.0f, 1.0f) < 0.45f) g_on_sheet.add(x, y, r * uniform(0.18f, 0.36f), 1.5f);
        }
    }
    // it creeps: between neighbours, further along the fibres, a little downwards; what is thin dries first
    const float creep = std::min(0.20f, dt * 1.5f), dry = (missing < -0.004f ? std::min(0.5f, 0.012f + 0.35f * -missing) : 0.0f) + 0.20f * w.heat;
    float sum = 0.0f, change = 0.0f;
    for (int y = 0; y < kGrid; ++y)
        for (int x = 0; x < kGrid; ++x) {
            const int i = at(x, y), l = at(std::max(x - 1, 0), y), r = at(std::min(x + 1, kGrid - 1), y), u = at(x, std::max(y - 1, 0)), d = at(x, std::min(y + 1, kGrid - 1));
            const float c = s.soak[i], gx = s.soak[r] - s.soak[l], gy = s.soak[d] - s.soak[u], slope = std::sqrt(gx * gx + gy * gy);
            const float in = 1.15f * std::max(s.soak[l], s.soak[r]) + 1.05f * s.soak[u] + 0.65f * s.soak[d] - 2.85f * c;   // (the fuller side feeds the front)
            const float takes = creep * (0.10f + 0.90f * g_grain[i]) * (1.0f - 0.9f * s.frost[i]);
            float v = c + (in > 0.0f ? takes * in * 0.5f * std::clamp(missing * 14.0f + 0.35f, 0.05f, 1.0f) : takes * in * 0.12f);
            const float edge = std::min(std::min(x, kGrid - 1 - x), std::min(y, kGrid - 1 - y)) / 10.0f;
            const float goes = dt * dry * (0.5f + 0.9f * (1.0f - c) + 0.7f * std::exp(-edge)) * (0.6f + 0.8f * g_grain[i]);
            v -= std::min(v, goes);
            // what the water carried stays where it stopped
            if (goes > 0.0f && c > 0.06f) s.stain[i] = std::min(1.0f, s.stain[i] + goes * slope * 3.2f);
            s.stain[i] = std::max(0.0f, s.stain[i] - g_fade * dt / 420.0f);
            // frost: from the edges and the wet, from cell to cell; back to water when it is warm
            float &f = s.frost[i];
            const float near_ = std::max(std::max(s.frost[l], s.frost[r]), std::max(s.frost[u], s.frost[d]));
            const float seed_ = edge < 0.25f ? 0.35f : 0.0f;
            const float limit = w.cold * (0.35f + 0.85f * c + 0.30f * std::exp(-edge * 1.4f)) * (0.55f + 0.65f * g_grain[i]);
            if (f < limit && (near_ > 0.10f || seed_ > 0.0f || c > 0.75f)) f = std::min(std::min(limit, 1.0f), f + dt * w.cold * (0.035f + 0.16f * std::max(near_, seed_)) * (0.4f + 0.8f * c) * (0.3f + 1.3f * g_grain[i]));
            else if (f > limit) {
                const float melts = std::min(f - std::max(limit, 0.0f), dt * (w.cold > 0.02f ? 0.01f : 0.05f + 0.5f * w.heat + 0.10f * w.falling) * (1.3f - 0.6f * g_grain[i]));
                f -= melts, v += melts * 0.30f;
            }
            v = std::clamp(v, 0.0f, 1.0f);
            change = std::max(change, std::fabs(v - c));
            g_next[i] = v, sum += v;
        }
    s.soak.swap(g_next);
    g_mean = sum / (kGrid * kGrid);
    const std::size_t had = g_on_sheet.beads.size();
    float fastest = 0.0f;
    // (the paper drinks a bead up slowly)
    g_on_sheet.step(dt, g_clock, 0.021f, 1.0f, w, shows > 0.02f ? 0.035f : 0.25f, [&](const Bead &b) { blot(b.x, b.y - b.r * 0.6f, std::max(b.r * 0.95f, 0.012f), dt * 5.0f); });
    for (const Bead &b : g_on_sheet.beads) fastest = std::max(fastest, b.vel);
    if (change > 0.0015f || fastest > 0.001f || had != g_on_sheet.beads.size()) g_dirty = true;
}

void step_hud(const Weather &w, float dt) {
    float box[2][4];
    const int have = ps2::lens_ui_corners(box);   // (the compass and the clothes icon: 0 ... 1 of the picture)
    float data[64 * 4];
    unsigned n = 0;
    for (int side = 0; side < 2; ++side) {
        Pool &p = g_on_hud[side];
        // the beads live in the bottom corner itself, in shares of the picture's height from its corner: a piece that slides away or a different
        // compass does not take them along
        const float *b = box[side];
        const bool there = (have >> side) & 1;
        const float most = there ? 26.0f * std::min(1.0f, w.wet * 1.6f) : 0.0f;
        if (there && p.beads.size() < static_cast<std::size_t>(most) && uniform(0.0f, 1.0f) < dt * (1.2f + 7.0f * w.falling + 5.0f * w.wet)) {
            const float u = uniform(0.0f, 1.0f);
            p.add(uniform(b[0], b[2]), uniform(b[1], b[3] - 0.01f), 0.0030f + 0.0058f * u * u, w.falling > 0.05f ? 1.6f : 0.25f);
        }
        p.step(dt, g_clock + side * 7.0f, 0.0088f, 640.0f / 448.0f * 1.24f, w, w.wet > 0.02f ? 0.012f : 0.30f, [](const Bead &) {});
        for (const Bead &d : p.beads) {
            if (n == 64) break;
            data[n * 4] = d.x, data[n * 4 + 1] = d.y, data[n * 4 + 2] = d.r, data[n * 4 + 3] = std::floor(d.ice * 50.0f) + 0.9f * d.seed;
            ++n;
        }
    }
    ps2::set_lens_ui_beads(data, n);
}
}   // namespace

void set_fade(float pace) { g_fade = pace; }
void put_away(std::uint8_t *to) {
    std::lock_guard<std::mutex> hold(g_lock);
    for (const auto *a : {&g_sheet.soak, &g_sheet.stain, &g_sheet.frost})
        for (const float v : *a) *to++ = static_cast<std::uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}
void take_out(const std::uint8_t *from) {
    std::lock_guard<std::mutex> hold(g_lock);
    float sum = 0.0f;
    for (auto *a : {&g_sheet.soak, &g_sheet.stain, &g_sheet.frost})
        for (float &v : *a) v = from ? static_cast<float>(*from++) / 255.0f : 0.0f;
    for (const float v : g_sheet.soak) sum += v;
    g_on_sheet = Pool{}, g_sheet.beads.clear();
    g_mean = sum / (kGrid * kGrid), g_sheet.any = true, g_dirty = true, ++g_sheet.serial;
}
void rub(float keep) {
    std::lock_guard<std::mutex> hold(g_lock);
    for (float &v : g_sheet.stain) v *= keep;
    g_dirty = true, ++g_sheet.serial;
}
void shuffle(unsigned seed) { std::lock_guard<std::mutex> hold(g_lock); g_random.seed(seed); }
void wipe() {   // v0.10.72: the marks gone, the water as it is
    std::lock_guard<std::mutex> hold(g_lock);
    g_sheet.stain.fill(0.0f), g_dirty = true, ++g_sheet.serial;
}
void clear() {
    std::lock_guard<std::mutex> hold(g_lock);
    g_sheet.soak.fill(0.0f), g_sheet.stain.fill(0.0f), g_sheet.frost.fill(0.0f), g_sheet.beads.clear();
    g_on_sheet = Pool{}, g_on_hud[0] = Pool{}, g_on_hud[1] = Pool{};
    g_mean = 0.0f, ++g_sheet.serial, g_sheet.any = false;
}

void step(const Weather &w, float seconds) {
    g_clock += seconds;
    if (w.wet > 0.005f || !g_on_hud[0].beads.empty() || !g_on_hud[1].beads.empty()) step_hud(w, seconds);
    // the sheet 20 times a second, and not at all when it is dry and has nothing left on it
    g_since += seconds;
    if (g_since < 0.05f) return;
    const float dt = std::min(g_since, 0.25f);
    g_since = 0.0f;
    std::lock_guard<std::mutex> hold(g_lock);
    const bool rests = w.wet < 0.005f && w.cold < 0.02f && w.was < 0.005f;
    if (rests && !g_sheet.any) return;
    static bool first = true;
    if (first && std::getenv("PS2_UI_WET")) {   // (tests: what a minute and a half of it does, at once)
        first = false;
        for (int i = 0; i < 1800; ++i) g_clock += 0.05f, step_sheet(w, 0.05f);
    }
    step_sheet(w, dt);
    bool any = !g_on_sheet.beads.empty();
    for (int i = 0; i < kGrid * kGrid && !any; ++i) any = g_sheet.soak[i] > 0.01f || g_sheet.stain[i] > 0.01f || g_sheet.frost[i] > 0.01f;
    static int waited = 0;
    if (any != g_sheet.any || (g_dirty && ++waited >= 2)) {   // (painted again at most ten times a second)
        g_sheet.beads = g_on_sheet.beads, g_sheet.any = any, ++g_sheet.serial;
        g_dirty = false, waited = 0;
    }
}

std::uint32_t serial() { std::lock_guard<std::mutex> hold(g_lock); return g_sheet.serial; }
bool sheet(Sheet &out) {
    std::lock_guard<std::mutex> hold(g_lock);
    if (!g_sheet.any) { out.any = false, out.serial = g_sheet.serial; return false; }
    out = g_sheet;
    return true;
}
}   // namespace ui_water
