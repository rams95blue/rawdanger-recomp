// rawdanger-recomp: rain on the lens while playing (keys.ini rain_on_lens = on / off, on by default; F1 -> Settings -> Picture, and
// the game's own Options list). How hard is not a setting: it follows the map's rain (light, steady, heavy), eased in and out over
// a few seconds, and gusts: a slow random swell that makes the drops come in bursts and the mist come and go.
// Drops land at random places, cling a moment, then run down, leaving a thin wet trail that dries, like rain on a camera that is
// out in it; heavy rain also mists the lens at its edges. They are drawn over the picture by blit.wgsl (drops_over). Written for
// this project; the idea is the one of rain-drop mods for PC games, no code is taken from them.
//
// What the game says decides when (both set by RawDangerPC.exe, both optional):
//   PS2_LENS_WHEN="ADDRESS=VALUE"  a 32-bit word that holds VALUE while the player is playing (Raw Danger's scene 0x48F488=21).
//   PS2_LENS_WEATHER="ADDRESS"     the map's weather, a 32-bit word: 0 dry (indoors, the underground, a clear night), 1 to 3 rain
//                                  (light, steady, heavy), 4 to 6 snow. Raw Danger keeps it at 0x48F310 (gp - 0x4B60), set with
//                                  every map by the function at 0x100BF0, which prints "MAP Wether = %d"; the code that reads
//                                  it (0x14A784) treats 1-3 and 4-6 as two families of three strengths. Rain lands drops in
//                                  proportion; dry maps land none; snow lands flakes (land_flake).
// Off, or when the game stops playing (a menu, a film) or the map is dry, the drops on the lens run off within a second or two.
// v0.10.18: and under a roof. A map's weather stays "rain" in its rooms (the relief center's offices and lobby, scenes 21 and 22),
// so drops landed indoors. What tells is the game itself: it wets the hero's clothes only while the rain reaches him and dries
// them under a roof. Every half second the worn things' wetness is compared: all of them wetter (or already soaked) is "under
// the rain"; any of them drier, or some wetter and others not (wading through a flooded room wets the legs only), or nothing
// changing for 3 s with some not soaked, is "under a roof". Until the game has said, no drops (they start a moment after the
// hero walks out). The log says each change ([lens] under the rain / under a roof).
#include "lens_rain.hpp"
#include "space_sound.hpp"
#include "ui_water.hpp"

#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"

#include <atomic>
#include <mutex>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include "ps2/os.hpp"
#include <vector>

namespace lens_rain {
namespace {

constexpr std::size_t kMost = 256;

struct Drop {
    float x, y, r;      // centre (0 ... 1 of the picture), radius (a share of its height)
    float age, life;    // seconds
    float hold;         // seconds it clings before it starts to run
    float speed;        // picture heights per second once it runs
    float alpha;
    float trail;        // length of the wet trail above it (picture heights)
    float stretch;      // 1 round, more: pulled long while it runs
    float slant = 0.0f; // its path across while it runs (picture widths per height): the trail lies that way
    float seed;         // per-drop variety for the shader (0 ... 1)
    float wobble;       // the sideways drift it has picked
    float full = 0.0f;  // v0.10.66: the radius it settles at (r splashes wide as it lands)
    float vel = 0.0f, left = 0.0f;   // its speed now; how far it has run since it last left a bead behind
    bool runs = false;
    float ice = 0.0f, melt = 0.3f;   // a flake: its ice (1 ... 0) and how much of it goes a second
    float stuck = 0.0f, soft = 0.0f; // it lies frozen for this long, then softens down to this much ice (0: to water)
    float frozen = 0.0f;             // v0.10.69: a drop that turns to ice in the cold (0 water ... 1 ice)
    int fate = 0;                    // then: 0 it is a drop, 1 it loses its hold and slides off as slush, 2 it wastes away where it is
};

int g_level = 0;    // 0 off, 1 light, 2 normal, 3 heavy
float g_size = 1.0f;   // the drops' size
std::vector<Drop> g_drops;
std::mt19937 g_random{20061108u};   // (v0.10.74: started anew in frame(), any_number)
bool g_when_set = false, g_weather_set = false;
std::uint32_t g_when_address = 0, g_when_value = 0, g_weather_address = 0;
bool g_parsed = false;
float g_mist = 0.0f;                  // how misted the lens is (0 ... 1), follows the rain slowly
float g_clock = 0.0f;
std::uint32_t g_last_weather = 0xFFFFFFFFu;

std::uint32_t word(std::uint32_t address) {
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(ps2::ld8(address + static_cast<std::uint32_t>(i))) << (8 * i);
    return v;
}

void parse_env() {
    g_parsed = true;
    if (const char *w = std::getenv("PS2_LENS_WHEN"); w && *w) {
        const std::string s(w);
        const std::size_t eq = s.find('=');
        if (eq != std::string::npos) {
            g_when_address = static_cast<std::uint32_t>(std::strtoul(s.substr(0, eq).c_str(), nullptr, 0)) & 0x01FFFFFCu;
            g_when_value = static_cast<std::uint32_t>(std::strtoul(s.substr(eq + 1).c_str(), nullptr, 0));
            g_when_set = true;
        }
    }
    if (const char *w = std::getenv("PS2_LENS_WEATHER"); w && *w) {
        g_weather_address = static_cast<std::uint32_t>(std::strtoul(w, nullptr, 0)) & 0x01FFFFFCu;
        g_weather_set = g_weather_address != 0;
    }
}

bool playing() {
    if (!g_parsed) parse_env();
    return !g_when_set || word(g_when_address) == g_when_value;
}

// how hard it rains on the lens, 0 ... 1 (1 without a weather address: the old "always" behaviour)
float rain() {
    if (!g_weather_set) return 1.0f;
    const std::uint32_t w = word(g_weather_address);
    if (w != g_last_weather) {
        g_last_weather = w;
        std::fprintf(stderr, "[lens] map weather %u: %s\n", w, w == 0 ? "dry" : w <= 3 ? "rain" : w <= 6 ? "snow" : "unknown");
    }
    switch (w) {
    case 1: return 0.4f;
    case 2: return 0.7f;
    case 3: return 1.0f;
    default: return 0.0f;   // dry, snow, or a value this does not know
    }
}

// v0.10.18: under the rain (1), under a roof (0), not known yet (-1); -2: the game says nothing of wetness (the weather alone)
int g_exposed = -1;
float g_wet_prev[8];
int g_wet_n = 0;
float g_wet_clock = 0.0f, g_wet_quiet = 0.0f;
void track_exposure(float seconds) {
    g_wet_clock += seconds;
    if (g_wet_clock < 0.5f) return;
    const float span = g_wet_clock;
    g_wet_clock = 0.0f;
    float now[8];
    const int n = ps2::hero_wet_each(now, 8);
    const int before = g_exposed;
    if (n <= 0) {
        g_exposed = playing() ? -2 : -1, g_wet_n = 0;
        if (g_exposed == -2 && before != -2) std::fprintf(stderr, "[lens] the hero wears nothing the game wets: the drops follow the map's weather alone\n");
    } else if (n != g_wet_n) {
        std::copy(now, now + n, g_wet_prev), g_wet_n = n, g_exposed = -1, g_wet_quiet = 0.0f;   // a new outfit, or the hero just came in
    } else {
        bool all_up = true, any_up = false, any_down = false, all_soaked = true;
        for (int i = 0; i < n; ++i) {
            const float d = now[i] - g_wet_prev[i];
            if (d > 1e-5f) any_up = true;
            if (d < -1e-5f) any_down = true;
            if (!(d > 1e-5f || now[i] >= 0.995f)) all_up = false;
            if (now[i] < 0.995f) all_soaked = false;
        }
        if (any_down) g_exposed = 0, g_wet_quiet = 0.0f;
        else if (any_up && all_up) g_exposed = 1, g_wet_quiet = 0.0f;
        else if (any_up) g_exposed = 0, g_wet_quiet = 0.0f;
        else if (!all_soaked && (g_wet_quiet += span) >= 3.0f) g_exposed = 0;
        std::copy(now, now + n, g_wet_prev);
    }
    if (g_exposed != before) space_sound::set_exposure(g_exposed);   // v0.10.35: the headphones' room follows it
    if (g_exposed != before && (g_exposed == 0 || g_exposed == 1))
        std::fprintf(stderr, "[lens] %s\n", g_exposed ? "under the rain (the clothes get wetter)" : "under a roof (the clothes do not get wetter)");
}

float uniform(float a, float b) { return std::uniform_real_distribution<float>(a, b)(g_random); }

Drop make(float x, float y, float r, float life) {
    Drop d{};
    d.x = x, d.y = y, d.full = r, d.r = r * 0.4f, d.life = life;
    d.stretch = 1.0f, d.seed = uniform(0.0f, 1.0f), d.wobble = uniform(-1.0f, 1.0f);
    d.hold = uniform(0.15f, 1.4f);
    return d;
}
void spawn(float strength) {
    const float u = uniform(0.0f, 1.0f), r = (0.0058f + u * u * u * 0.0245f * (0.75f + 0.25f * strength)) * g_size;
    const float x = uniform(0.0f, 1.0f), y = uniform(-0.03f, 0.97f);
    g_drops.push_back(make(x, y, r, uniform(6.0f, 15.0f)));
    if (r > 0.017f * g_size)   // a big one splashes: small ones thrown round it
        for (int n = static_cast<int>(uniform(2.0f, 6.0f)); n > 0 && g_drops.size() < kMost; --n) {
            const float a = uniform(0.0f, 6.28f), far_ = r * uniform(1.6f, 3.4f);
            g_drops.push_back(make(x + std::cos(a) * far_ * 0.6f, y + std::sin(a) * far_, r * uniform(0.12f, 0.27f), uniform(3.0f, 8.0f)));
        }
}
// v0.10.66 (asked: "the snow needs to also stick to the screen and slight melt or fully melt before disappearing"): a flake lands and
// sticks, frozen, for some seconds, a good part of them against one already there, so they gather in clumps; then it softens. About
// half melt all the way into a drop, which runs as the rain's do; the others only partly: some lose their hold and slide down as
// slush, leaving water behind them, some waste away where they are. Out of the snow all of it goes three times as fast.
void land_flake(float strength) {
    const float u = uniform(0.0f, 1.0f);
    float x = uniform(0.0f, 1.0f), y = uniform(-0.02f, 1.0f);
    const float r = (0.0078f + u * u * u * 0.0260f * (0.6f + 0.4f * strength)) * g_size;
    if (!g_drops.empty() && uniform(0.0f, 1.0f) < 0.38f) {
        const Drop &on = g_drops[static_cast<std::size_t>(uniform(0.0f, static_cast<float>(g_drops.size()) - 0.01f))];
        if (on.ice > 0.6f && on.vel == 0.0f) {
            const float a = uniform(0.0f, 6.28f), far_ = (on.full + r) * uniform(0.45f, 0.85f);
            x = on.x + std::cos(a) * far_ / 1.78f, y = on.y + std::sin(a) * far_;
        }
    }
    Drop d = make(x, y, r, 1e9f);
    d.ice = 1.0f, d.hold = 1e9f, d.stuck = uniform(3.5f, 13.0f), d.melt = uniform(0.09f, 0.20f);
    const float f = uniform(0.0f, 1.0f);
    d.fate = f < 0.5f ? 0 : f < 0.78f ? 1 : 2;
    d.soft = d.fate == 0 ? 0.0f : uniform(0.45f, 0.68f);
    g_drops.push_back(d);
}
// how hard it snows (the map's weather 4 to 6), 0 ... 1
float snow() {
    if (!g_weather_set) return 0.0f;
    const std::uint32_t w = word(g_weather_address);
    return w == 4 ? 0.4f : w == 5 ? 0.7f : w == 6 ? 1.0f : 0.0f;
}
float g_snow = 0.0f, g_frost = 0.0f, g_chill = 0.0f, g_water_deep = 0.0f;
// v0.10.68 (a video: it snowed inside the circus tent): soaked clothes say nothing of a roof, so the picture does: the tent has something near over
// 40 % of its top, the river and the park 19 %; between the two it stays as it was
bool under_sky() {
    static bool sky = true;
    const float over = surroundings::cover();
    if (surroundings::inside() >= 0.35f || over > 0.34f) sky = false;
    else if (over < 0.27f) sky = true;
    return sky;
}
// under the open sky while it snows: snow hardly wets the clothes, so what the picture shows overhead decides where they say nothing
float snow_now() {
    static const char *test = std::getenv("PS2_SNOW_TEST");   // 0 ... 1: that hard whatever the map says
    if (test) return static_cast<float>(std::atof(test));
    const float s = snow();
    return s > 0.0f && (g_exposed == 1 || (g_exposed != 0 && under_sky())) ? s : 0.0f;
}
// a slow wander, -1 ... 1, its own for each seed
float wander(float t, float seed) { return 0.6f * std::sin(t * 1.9f + seed * 97.0f) + 0.4f * std::sin(t * 4.3f + seed * 41.0f); }

}  // namespace

// v0.10.65: the rain in the air and on the ground (gs.wgsl rain_air, rain_ring), as hard as the map's rain where the hero is in it
bool g_air = true;
float g_air_fx = 320.0f, g_air_fy = 398.0f, g_air_strength = 0.0f, g_air_time = 0.0f, g_air_wind = 0.08f;
void set_air(bool on, float focal_x, float focal_y) { g_air = on, g_air_fx = focal_x, g_air_fy = focal_y; }
bool g_ui_on = true;
void set_level(int level) {
    g_level = std::clamp(level, 0, 3);
    ps2::set_ui_boxes(g_level > 0 || g_ui_on);   // the drops stay under the game's HUD and texts
}
int level() { return g_level; }
void set_size(int size) { g_size = size <= 0 ? 0.7f : size == 1 ? 1.0f : 1.45f; }
bool knows_when() {
    if (!g_parsed) parse_env();
    return g_when_set;
}

// rawdanger-recomp: where the drops run. Water on a lens runs down, and sideways when the camera turns (the drops lag behind the
// turn) or the wind of the run pushes them: the camera's angle (PS2_LENS_YAW, radians, Raw Danger 0x5FDBAC) is read each frame
// and its turning, smoothed, slants the running drops and their trails; a fast turn also shakes the still ones loose.
std::uint32_t g_yaw_address = 0;
bool g_yaw_set = false, g_yaw_have = false;
float g_yaw_prev = 0.0f, g_drift = 0.0f;

// rawdanger-recomp: the player's own movement, seen from the camera: walking or running to the left pushes the water on the lens to
// the right (the air goes past the other way), and running at the camera's view drives the drops down faster.
// PS2_LENS_MOTION="POINTER,PLAYER,VIEW": a word holding the camera block's address, then the offsets in it of the player's position
// (x y z floats) and of the view's direction (Raw Danger: 0x48F7D8, 0x310, 0x1B0). Screen-right is (view z, 0, -view x).
std::uint32_t g_motion_pointer = 0, g_motion_player = 0, g_motion_view = 0;
bool g_motion_set = false, g_motion_have = false, g_motion_absolute = false;
float g_motion_prev[3] = {}, g_forward = 0.0f, g_view_yaw = 0.0f, g_view_turn = 0.0f, g_look_up = 0.0f;
// v0.10.72: how far the camera looks down (0 level ... 1 straight down), the change of his pace, and whether the view is his own eyes
float g_look_down = 0.0f, g_pace = 0.0f, g_jolt = 0.0f;
float g_view_tilt = 0.0f, g_swing[2] = {};   // v0.10.74: the camera's tilt (radians a second, down positive), and how the water on the glass is thrown by it
bool g_view_known = false;                   // the view comes from the game's camera step: every camera's
bool g_first = false;
bool g_view_have = false;

float read_float(std::uint32_t address) {
    const std::uint32_t w = ps2::ld32(address);
    float f;
    std::memcpy(&f, &w, 4);
    return f;
}

float g_view_pitch = 0.0f;
float motion_drift(float seconds) {
    static bool parsed = false;
    if (!parsed) {
        parsed = true;
        if (const char *m = std::getenv("PS2_LENS_MOTION"); m && *m) {
            char *end = nullptr;
            g_motion_absolute = *m == '@';   // "@ADDRESS": the camera block itself, not a word pointing at it
            g_motion_pointer = static_cast<std::uint32_t>(std::strtoul(m + (g_motion_absolute ? 1 : 0), &end, 16));
            if (end && *end == ',') g_motion_player = static_cast<std::uint32_t>(std::strtoul(end + 1, &end, 16));
            if (end && *end == ',') g_motion_view = static_cast<std::uint32_t>(std::strtoul(end + 1, &end, 16));
            g_motion_set = g_motion_pointer && g_motion_player && g_motion_view;
        }
    }
    float side = 0.0f, forward = 0.0f;
    const std::uint32_t block = g_motion_set && playing() && seconds > 0.0f ? (g_motion_absolute ? g_motion_pointer : ps2::ld32(g_motion_pointer)) : 0u;
    // v0.10.74 (recordings: "water is not reacting with the camera?", "water should react with the camera even in first person"): this was the
    // follow camera's block, which stands still while another camera shows the picture (his own eyes, a fixed one)
    float p[3], v[3];
    g_view_known = g_motion_set && playing() && seconds > 0.0f && ps2::camera_view(v, p);
    if (g_view_known || (block >= 0x100000u && block < 0x2000000u)) {
        if (!g_view_known) for (int i = 0; i < 3; ++i) p[i] = read_float(block + g_motion_player + 4u * i), v[i] = read_float(block + g_motion_view + 4u * i);
        const bool fine = std::isfinite(p[0]) && std::isfinite(p[2]) && std::isfinite(v[0]) && std::isfinite(v[2]);
        if (fine && g_motion_have) {
            const float dx = p[0] - g_motion_prev[0], dz = p[2] - g_motion_prev[2];
            const float len = std::max(1e-4f, std::sqrt(v[0] * v[0] + v[2] * v[2]));
            if (dx * dx + dz * dz < 4.0f) {   // not a jump (a door, a loaded save)
                side = (dx * v[2] - dz * v[0]) / len / seconds;
                forward = (dx * v[0] + dz * v[2]) / len / seconds;
            }
        }
        for (int i = 0; i < 3; ++i) g_motion_prev[i] = p[i];
        g_motion_have = fine;
        // the camera's turn from its view (every camera has one; the angle word of PS2_LENS_YAW is only the follow camera's)
        if (fine) {
            // looking up into the rain: the game's y points down (a level camera reads about +0.07), so up is -y
            // (the follow camera tilts up about 25 degrees at most, -y 0.4: that is the full effect)
            const float up = std::clamp(2.5f * -v[1] / std::max(1e-3f, std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])), 0.0f, 1.0f);
            g_look_up += (up - g_look_up) * std::min(1.0f, seconds * 3.0f);
            const float down = std::clamp((v[1] / std::max(1e-3f, std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])) - 0.12f) / 0.75f, 0.0f, 1.0f);
            g_look_down += (down - g_look_down) * std::min(1.0f, seconds * 5.0f);
            const float yaw = std::atan2(v[0], v[2]);
            if (g_view_have) {
                float turn = yaw - g_view_yaw;
                if (turn > 3.14159265f) turn -= 6.2831853f;
                if (turn < -3.14159265f) turn += 6.2831853f;
                const float pitch = std::atan2(v[1], std::max(1e-4f, std::hypot(v[0], v[2])));
                const bool cut = std::fabs(turn) > 0.6f || std::fabs(pitch - g_view_pitch) > 0.6f;   // (another shot, not a turn)
                g_view_turn = cut ? 0.0f : turn / seconds, g_view_tilt = cut ? 0.0f : (pitch - g_view_pitch) / seconds;
            }
            g_view_pitch = std::atan2(v[1], std::max(1e-4f, std::hypot(v[0], v[2])));
            g_view_yaw = yaw, g_view_have = true;
        }
    } else {
        g_motion_have = false, g_view_have = false, g_view_turn = g_view_tilt = 0.0f;
    }
    g_forward += (std::max(0.0f, forward) - g_forward) * std::min(1.0f, seconds * 3.0f);
    {   // v0.10.72 (a recording: "if the player is running, the shader on screen should react to the movement change"): how hard he sets off or stops
        const float now = std::min(std::hypot(side, forward), 9.0f), was = g_pace;
        g_pace += (now - g_pace) * std::min(1.0f, seconds * 6.0f);
        g_jolt = std::max(g_jolt * std::exp(-seconds * 4.0f), std::min(1.0f, std::fabs(g_pace - was) / std::max(seconds, 1e-3f) / 14.0f));
        g_first = ps2::first_view_now();
    }
    return std::clamp(-side * 0.14f, -0.8f, 0.8f);   // running sideways (about 4.5 a second) slants them about 3 in 5
}

void read_drift(float seconds) {
    static bool parsed = false;
    if (!parsed) {
        parsed = true;
        if (const char *y = std::getenv("PS2_LENS_YAW"); y && *y) {
            g_yaw_address = static_cast<std::uint32_t>(std::strtoul(y, nullptr, 16));
            g_yaw_set = true;
        }
    }
    float goal = 0.0f;
    if (g_yaw_set && seconds > 0.0f && playing()) {
        const std::uint32_t w = ps2::ld32(g_yaw_address);
        float yaw;
        std::memcpy(&yaw, &w, 4);
        if (std::isfinite(yaw)) {
            if (g_yaw_have) {
                float turn = yaw - g_yaw_prev;
                if (turn > 3.14159265f) turn -= 6.2831853f;
                if (turn < -3.14159265f) turn += 6.2831853f;
                goal = std::clamp(turn / seconds * 0.22f, -0.9f, 0.9f);   // a turn of 1 rad/s slants them about 1 in 5
            }
            g_yaw_prev = yaw;
            g_yaw_have = true;
        }
    } else {
        g_yaw_have = false;
    }
    // the camera turning (from its view: the angle word above misses some cameras): a turn to the right pushes the water left
    const float side = motion_drift(seconds);
    const float view_goal = std::clamp(-g_view_turn * 0.3f, -0.9f, 0.9f);
    if (g_view_known || std::fabs(view_goal) > std::fabs(goal)) goal = view_goal;
    goal += side;
    const float thrown[2] = {std::clamp(-g_view_turn * 0.40f, -1.5f, 1.5f), std::clamp(-g_view_tilt * 0.40f, -1.5f, 1.5f)};
    for (int k = 0; k < 2; ++k) g_swing[k] += (thrown[k] - g_swing[k]) * std::min(1.0f, seconds * 9.0f);
    g_drift += (std::clamp(goal, -1.1f, 1.1f) - g_drift) * std::min(1.0f, seconds * 4.0f);
}

// the gust: a slow random swell around 1 (0.35 ... 1.6), a new goal every few seconds, followed smoothly
float g_gust = 1.0f, g_gust_goal = 1.0f, g_gust_next = 0.0f;
float g_strength = 0.0f;   // the map's rain, eased (0 ... 1)

// v0.10.66 (asked: the lens "interacting dynamically based on the fluid position, force, quantity"). The game's own water: "WaterPlane",
// 32 records of 0x280 bytes at 0x6804E0: +0 in use (0x10000), +0x2C the waves (+0x14 the grid's spacing, +0x18 +0x1C its points across
// and along, +0x3C the heights' record), +0x90 where it lies (rows; the middle at +0xC0; y points down). From it, each frame:
//   - how deep the hero stands and how fast he goes: wading and running throw water up from below
//   - what falls in near the camera (ps2::take_water_hits), by its force and distance
//   - how restless the surface is under the camera: a flood's chop splashes up, a still pool does not
//   - the camera itself under the surface, and coming out of it: the water runs off in sheets
bool g_splashes = true;
std::string g_water_said = "no water here";
std::mutex g_said_lock;   // v0.10.67: written on the emulation's thread, read by the settings on the window's
std::string water_text() { std::lock_guard<std::mutex> hold(g_said_lock); return g_water_said; }
void set_splashes(bool on) { g_splashes = on; }
float g_spray = 0.0f;   // how much spray there has been, eased (the fine beads)
bool g_under = false;
void splash(float amount, float force, bool below) {   // amount: how many drops (a fraction by chance)
    for (; amount > 0.0f && g_drops.size() < kMost - 30; amount -= 1.0f) {
        if (amount < 1.0f && uniform(0.0f, 1.0f) >= amount) break;
        const float u = uniform(0.0f, 1.0f), y = below ? 1.02f - 0.85f * uniform(0.0f, 1.0f) * std::sqrt(uniform(0.0f, 1.0f)) : uniform(0.0f, 1.0f);
        const float r = (0.0048f + u * u * 0.017f * (0.4f + 0.6f * std::min(force, 1.0f))) * g_size;
        g_drops.push_back(make(uniform(0.02f, 0.98f), y, r, uniform(4.0f, 10.0f)));
        g_spray = std::min(1.0f, g_spray + 0.012f);
    }
}
void water_near(float seconds) {
    static float hero_was[3] = {}, depth_was = 0.0f, under_for = 0.0f;
    static bool have = false;
    const std::vector<ps2::WaterHit> hits = ps2::take_water_hits();
    g_spray = std::max(0.0f, g_spray - seconds * 0.12f);
    const std::uint32_t who = ps2::ld32(0x48F3E4u), hero = who < 235u ? ps2::ld32(0x5EAC80u + 4u * who) : 0u, block = ps2::ld32(0x48F4E0u);
    if (!g_splashes || g_level == 0 || !playing() || hero < 0x100000u || hero >= 0x2000000u || block < 0x100000u || block >= 0x2000000u) {
        have = false, g_under = false;
        { std::lock_guard<std::mutex> hold(g_said_lock); g_water_said = "no water here"; }
        return;
    }
    float h[3], cam[3];
    for (int i = 0; i < 3; ++i) {
        h[i] = read_float(hero + 0x40u + 4u * i), cam[i] = read_float(block + 0x160u + 4u * i);
        if (!std::isfinite(h[i]) || !std::isfinite(cam[i])) return;
    }
    float speed = 0.0f, fall = 0.0f;
    if (have && seconds > 0.0f) {
        speed = std::hypot(h[0] - hero_was[0], h[2] - hero_was[2]) / seconds, fall = (h[1] - hero_was[1]) / seconds;
        if (speed > 15.0f || std::fabs(fall) > 20.0f) speed = fall = 0.0f;   // (a door, a jump of the map)
    }
    for (int i = 0; i < 3; ++i) hero_was[i] = h[i];
    static float pace = 0.0f;   // (the hero moves once a step, the picture may come more often)
    pace += (speed - pace) * std::min(1.0f, seconds * 6.0f);
    const float amount = g_level == 1 ? 0.5f : g_level == 3 ? 1.7f : 1.0f;
    const float away = std::sqrt((h[0] - cam[0]) * (h[0] - cam[0]) + (h[1] - 1.0f - cam[1]) * (h[1] - 1.0f - cam[1]) + (h[2] - cam[2]) * (h[2] - cam[2]));
    float depth = 0.0f, nearest = 1e9f, restless = 0.0f, above = 0.0f;
    bool under = false;
    int count = 0;
    for (std::uint32_t k = 0; k < 32; ++k) {
        const std::uint32_t at = 0x6804E0u + k * 0x280u;
        if ((ps2::ld32(at) & 0x1FFFFu) != 0x10000u) continue;
        const float grid = read_float(at + 0x40u);
        const std::uint32_t across = ps2::ld32(at + 0x44u), along = ps2::ld32(at + 0x48u);
        if (!(grid > 0.01f && grid < 50.0f) || across < 3 || across > 256 || along < 3 || along > 256) continue;
        float row[3][3], mid[3];
        bool fine = true;
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) row[i][j] = read_float(at + 0x90u + 16u * i + 4u * j), fine = fine && std::isfinite(row[i][j]);
            mid[i] = read_float(at + 0xC0u + 4u * i), fine = fine && std::isfinite(mid[i]);
        }
        if (static const char *pool = std::getenv("PS2_LENS_POOL"); pool) {   // (tests: the water laid where he stood at the start, that deep)
            static float spot[3] = {h[0], h[1], h[2]};
            mid[0] = spot[0], mid[1] = spot[1] - static_cast<float>(std::atof(pool)), mid[2] = spot[2];
        }
        if (!fine) continue;
        ++count;
        const float half_x = (across - 1) * grid * 0.5f, half_z = (along - 1) * grid * 0.5f;
        const auto local = [&](const float p[3], float &x, float &z) {
            const float d[3] = {p[0] - mid[0], 0.0f, p[2] - mid[2]};
            x = d[0] * row[0][0] + d[2] * row[0][2], z = d[0] * row[2][0] + d[2] * row[2][2];
        };
        float hx, hz, cx, cz;
        local(h, hx, hz), local(cam, cx, cz);
        if (std::fabs(hx) <= half_x && std::fabs(hz) <= half_z && h[1] - mid[1] > 0.02f && h[1] - mid[1] < 3.0f) depth = std::max(depth, h[1] - mid[1]);
        const float off_x = std::max(0.0f, std::fabs(cx) - half_x), off_z = std::max(0.0f, std::fabs(cz) - half_z), up = mid[1] - cam[1];
        const bool over = off_x <= 0.0f && off_z <= 0.0f;
        if (over && up < -0.03f && up > -6.0f) under = true;
        const float far_ = std::sqrt(off_x * off_x + off_z * off_z + up * up);
        if (far_ < nearest) nearest = far_, above = up;
        // the chop under the camera: how fast the heights there go up and down (two grids: now and a step ago)
        const std::uint32_t now = ps2::ld32(at + 0x2Cu + 0x3Cu), last = ps2::ld32(at + 0x2Cu + 0x40u);
        if (far_ < 5.0f && up > -0.5f && now >= 0x100000u && now < 0x1FFFF00u && last >= 0x100000u && last < 0x1FFFF00u && !(ps2::ld32(now) & 1u)) {
            const std::uint32_t a = ps2::ld32(now + 0x84u), b = ps2::ld32(last + 0x84u), stride = ps2::ld32(now + 0x7Cu) & ~3u;
            if (a >= 0x100000u && b >= 0x100000u && a < 0x1F00000u && b < 0x1F00000u && stride >= across * 4u && stride <= 4096u) {
                const int gx = std::clamp(static_cast<int>((cx + half_x) / grid), 2, static_cast<int>(across) - 3), gz = std::clamp(static_cast<int>((cz + half_z) / grid), 2, static_cast<int>(along) - 3);
                float sum = 0.0f;
                for (int j = -2; j <= 2; ++j)
                    for (int i = -2; i <= 2; ++i) {
                        const std::uint32_t o = static_cast<std::uint32_t>(gz + j) * stride + 4u * static_cast<std::uint32_t>(gx + i);
                        const float v = read_float(a + o) - read_float(b + o);
                        if (std::isfinite(v)) sum += v * v;
                    }
                restless = std::max(restless, std::sqrt(sum / 25.0f) * 60.0f / (1.0f + far_ * far_ * 0.35f));   // metres a second, less from further
            }
        }
        for (const ps2::WaterHit &w : hits) {
            if (w.own || w.piece != static_cast<int>(k)) continue;
            const float dx = w.x * grid - half_x - cx, dz = w.y * grid - half_z - cz, d2 = dx * dx + dz * dz + up * up, force = std::min(std::fabs(w.force), 2.0f);
            splash(amount * force * 9.0f / (1.0f + d2 * 0.30f), force, true);
        }
    }
    if (depth > 0.0f && depth_was <= 0.0f && fall > 1.0f) splash(amount * fall * 7.0f / (1.0f + away * away * 0.06f), fall * 0.2f, true);   // he drops into it
    if (depth > 0.0f && pace > 0.6f)   // wading: ankles splash, knees and thighs push a wave
        splash(amount * seconds * pace * (2.0f + 7.0f * std::min(depth, 0.7f)) / (1.0f + away * away * 0.05f), 0.25f + 0.12f * pace, true);
    if (restless > 0.12f) splash(amount * seconds * std::min(restless - 0.12f, 1.5f) * 14.0f, restless * 0.6f, true);
    if (under) under_for += seconds;
    else if (g_under && under_for > 0.15f) {   // out of the water: it runs off
        for (int i = 0; i < 70 && g_drops.size() < kMost - 20; ++i) {
            Drop d = make(uniform(0.0f, 1.0f), uniform(-0.25f, 0.9f), uniform(0.010f, 0.030f) * g_size, uniform(3.0f, 7.0f));
            d.hold = uniform(0.0f, 0.5f), d.trail = uniform(0.05f, 0.4f);
            g_drops.push_back(d);
        }
        g_spray = 1.0f;
    }
    if (!under) under_for = 0.0f;
    else for (Drop &d : g_drops) d.life = std::min(d.life, d.age + 0.2f);   // (no drops under water)
    g_under = under, depth_was = depth, have = true, g_water_deep = depth;
    char line[160];
    if (!count) { std::lock_guard<std::mutex> hold(g_said_lock); g_water_said = "no water here"; }
    else {
        std::snprintf(line, sizeof line, "%d water(s), the nearest %.1f m from the camera (%.1f m below it), he stands %.2f m deep, %.1f m/s, chop %.2f m/s%s", count, nearest, above, depth, pace, restless, under ? ", the camera is under water" : "");
        { std::lock_guard<std::mutex> hold(g_said_lock); g_water_said = line; }
    }
    if (static const bool log = std::getenv("PS2_LENS_LOG") != nullptr; log) {
        static float soon = 0.0f;
        if ((soon -= seconds) <= 0.0f) {
            float ice = 0.0f, sum = 0.0f;
            for (const Drop &d : g_drops) ice += d.frozen, sum += d.full;
            soon = 0.25f, std::fprintf(stderr, "[lens] %zu drops (%.2f in all, %.2f of them frozen): forward %.1f m/s, jolt %.2f, looks down %.2f up %.2f, own eyes %d, cold %.2f, rain %.2f snow %.2f\n", g_drops.size(), sum,
                                       g_drops.empty() ? 0.0f : ice / static_cast<float>(g_drops.size()), g_forward, g_jolt, g_look_down, g_look_up, g_first, g_chill, g_strength, g_snow);
        }
        static float next = 0.0f;
        if ((next -= seconds) <= 0.0f) next = 1.0f, std::fprintf(stderr, "[lens] %s; %zu drops, %zu hits, frost %.2f; the camera turns %.2f, tilts %.2f, throws the water %.2f %.2f%s\n", g_water_said.c_str(), g_drops.size(), hits.size(), g_frost, g_view_turn, g_view_tilt, g_swing[0], g_swing[1], g_first ? ", his own eyes" : "");
    }
}

// v0.10.66 (asked: "check if there is any more environment that works to implement into the shader on screen"). The game's effects:
// one pool of particles and sprites (a word at 0x48F5A8: +0 the pool, +0xC what an object holds, +0x10 their distance, +0x14 how
// many; an object: +0x60 its place, +0x18C its model's number, or for a generator's particle (+0x11C 0x18F610) +0x150 a pointer into
// its model's file, whose numbers and files are in the table at 0x5EB160; the object is in use while the halfword at +0xC + 4 is 1).
// The models' names say what each is (the program's list): water thrown up, steam, smoke, dust, blown snow, fire. What is near the
// camera reaches the lens: spray lands as drops, steam fogs it, smoke and dust settle on it (rain washes them off), blown snow sticks,
// a fire's air shimmers and melts and dries what is on the glass; and coming in from the snow the cold glass fogs over.
enum Near : std::uint8_t { kNothing, kSpray, kSteam, kSmoke, kDust, kSnow, kFire };
Near effect_kind(std::uint32_t id) {
    static const std::vector<std::uint8_t> table = [] {
        std::vector<std::uint8_t> t(200, kNothing);
        const auto put = [&](Near k, std::initializer_list<int> ids) { for (int i : ids) t[i - 2000] = k; };
        const auto range = [&](Near k, int a, int b) { for (int i = a; i <= b; ++i) t[i - 2000] = k; };
        put(kFire, {2020, 2037, 2042, 2053, 2171});
        put(kSteam, {2069, 2078});
        put(kSmoke, {2019, 2027, 2030, 2034, 2048, 2051, 2058, 2064, 2160, 2161, 2165, 2170, 2172, 2173, 2174, 2175, 2184});
        put(kDust, {2024, 2049, 2050, 2158});
        put(kSnow, {2036, 2166, 2168, 2169, 2176, 2177});
        put(kSpray, {2001, 2002, 2003, 2006, 2007, 2008, 2009, 2018, 2032, 2033, 2035, 2038, 2039, 2040, 2044, 2045, 2046, 2047, 2059, 2060, 2061, 2062, 2063,
                     2066, 2067, 2074, 2075, 2077, 2079, 2080, 2085, 2086, 2087, 2088, 2089, 2091, 2093, 2094, 2098, 2131, 2132, 2133, 2134, 2135, 2136, 2141, 2142,
                     2146, 2147, 2149, 2155, 2156, 2163});
        range(kSpray, 2099, 2107), range(kSpray, 2109, 2130);
        return t;
    }();
    return id >= 2000 && id < 2200 ? static_cast<Near>(table[id - 2000]) : kNothing;
}
float g_ui_wet = 0.0f, g_ui_snow = 0.0f, g_ui_was = 0.0f, g_hearth = 0.0f;
void feel(float seconds);
float g_dust = 0.0f, g_steam = 0.0f, g_warm = 0.0f, g_blown = 0.0f, g_cold_glass = 0.0f;
float g_heat[12] = {};
std::string g_near_said = "nothing near";
int g_seen[200] = {};   // (PS2_LENS_LOG: the effects' models in use, by number from 2000)
void effects_near(float seconds) {
    float spray = 0.0f, steam = 0.0f, dust = 0.0f, snow = 0.0f, warm = 0.0f;
    struct Fire { float p[3], n; };
    Fire fires[8];
    int nfires = 0, counts[7] = {};
    const std::uint32_t pool = ps2::ld32(0x48F5A8u), block = ps2::ld32(0x48F4E0u);
    const auto ram = [](std::uint32_t v) { return v >= 0x100000u && v < 0x1FFF000u; };
    static const char *test = std::getenv("PS2_LENS_NEAR");   // "SPRAY,STEAM,DUST,FIRE" (tests): that much of each, whatever is there
    if (g_splashes && g_level > 0 && playing() && ram(pool) && ram(block)) {
        const std::uint32_t first = ps2::ld32(pool), use = ps2::ld32(pool + 0xCu), apart = ps2::ld32(pool + 0x10u), many = ps2::ld32(pool + 0x14u);
        float cam[3];
        for (int i = 0; i < 3; ++i) cam[i] = read_float(block + 0x160u + 4u * i);
        if (ram(first) && apart >= 0x200u && apart <= 0x1000u && use < apart && many <= 1024u && ram(first + apart * many) && std::isfinite(cam[0] + cam[1] + cam[2])) {
            static std::vector<std::pair<std::uint32_t, std::uint32_t>> files;   // (the effects' model files, by address: read again each second)
            static float reread = 0.0f;
            if ((reread -= seconds) <= 0.0f) {
                reread = 1.0f, files.clear();
                for (std::uint32_t id = 2000; id < 2200; ++id)
                    if (const std::uint32_t at = ps2::ld32(0x5EB160u + 8u * id); ram(at)) files.push_back({at, id});
                std::sort(files.begin(), files.end());
            }
            for (std::uint32_t k = 0; k < many; ++k) {
                const std::uint32_t o = first + k * apart;
                if ((ps2::ld32(o + use + 4u) & 0xFFFFu) != 1u || ps2::ld32(o) != 1u) continue;
                std::uint32_t id = ps2::ld32(o + 0x18Cu);
                if (ps2::ld32(o + 0x11Cu) == 0x18F610u) {
                    const std::uint32_t at = ps2::ld32(o + 0x150u);
                    const auto it = std::upper_bound(files.begin(), files.end(), std::make_pair(at, 0xFFFFFFFFu));
                    id = it != files.begin() && at - std::prev(it)->first < 0x10000u ? std::prev(it)->second : 0u;
                }
                const Near kind = effect_kind(id);
                if (static const bool log = std::getenv("PS2_LENS_LOG") != nullptr; log && id >= 2000 && id < 2200) ++g_seen[id - 2000];
                if (kind == kNothing) continue;
                float p[3], d2 = 0.0f;
                for (int i = 0; i < 3; ++i) p[i] = read_float(o + 0x60u + 4u * i), d2 += (p[i] - cam[i]) * (p[i] - cam[i]);
                if (!std::isfinite(d2) || d2 > 625.0f || (p[0] == 0.0f && p[2] == 0.0f)) continue;
                ++counts[kind];
                const float close = 1.0f / (1.0f + d2 * d2 * 0.02f);   // (half at 2.7 m, a twentieth at 5.5 m)
                switch (kind) {
                case kSpray: spray += close; break;
                case kSteam: steam += close; break;
                case kSmoke: dust += close * 0.5f; break;
                case kDust: dust += close; break;
                case kSnow: snow += close; break;
                case kFire: {
                    warm += 1.0f / (1.0f + d2 * 0.25f);
                    int f = 0;   // (a fire is many particles: one place for those within 1.5 m)
                    for (; f < nfires; ++f)
                        if (std::hypot(fires[f].p[0] - p[0], fires[f].p[2] - p[2]) < 1.5f) break;
                    if (f == nfires && nfires < 8) fires[nfires++] = {{p[0], p[1], p[2]}, 0.0f};
                    if (f < nfires) {
                        fires[f].n += 1.0f, fires[f].p[1] = std::max(fires[f].p[1], p[1]);   // (y down: its foot)
                        fires[f].p[0] += (p[0] - fires[f].p[0]) / fires[f].n, fires[f].p[2] += (p[2] - fires[f].p[2]) / fires[f].n;
                    }
                    break;
                }
                default: break;
                }
            }
        }
    }
    float t[4] = {};
    if (test && std::sscanf(test, "%f,%f,%f,%f", &t[0], &t[1], &t[2], &t[3]) == 4) spray += t[0], steam += t[1], dust += t[2], warm += t[3];
    const float amount = g_level == 1 ? 0.5f : g_level == 3 ? 1.7f : 1.0f;
    if (spray > 0.05f) splash(amount * seconds * std::min(spray, 6.0f) * 3.0f, 0.3f, false);
    const auto ease = [&](float &v, float to, float up, float down) { v += (to - v) * std::min(1.0f, seconds * (to > v ? up : down)); if (to == 0.0f && v < 0.005f) v = 0.0f; };
    // (v0.10.68: he has just warmed himself: the wet glass steams up for some seconds, then it is dry)
    const float steaming = g_hearth > 0.45f ? (g_hearth - 0.45f) * 1.2f * std::min(1.0f, 0.35f + 0.02f * static_cast<float>(g_drops.size()) + g_ui_wet) : 0.0f;
    ease(g_steam, std::min(0.85f, steam * 0.30f + steaming), 0.5f, 0.12f);
    ease(g_warm, std::min(1.0f, warm * 0.6f + g_hearth), 1.0f, 0.5f);
    ease(g_blown, std::min(1.0f, snow * 0.35f), 2.0f, 0.7f);
    if (!playing()) g_dust = 0.0f;
    g_dust = std::clamp(g_dust + seconds * (std::min(dust, 5.0f) * 0.045f * amount - 0.004f - 0.10f * g_strength - 0.05f * std::min(spray, 2.0f)), 0.0f, 0.9f);
    // in from the snow: the glass has been cold (half a minute of it does), the warm room fogs it, and it clears in some 15 seconds
    const bool in = surroundings::inside() > 0.55f && g_snow < 0.05f;
    static float fogged = 0.0f;
    if (g_snow > 0.1f) g_cold_glass = std::min(1.0f, g_cold_glass + seconds / 30.0f), fogged = 0.0f;
    else if (in && g_cold_glass > 0.0f) { if (fogged < g_cold_glass) fogged = std::min(g_cold_glass, fogged + seconds * 0.6f); g_cold_glass = std::max(0.0f, g_cold_glass - seconds / (15.0f - 8.0f * g_warm)); }
    else g_cold_glass = std::max(0.0f, g_cold_glass - seconds / 60.0f);
    if (in) g_steam = std::max(g_steam, 0.75f * std::min(fogged, g_cold_glass));
    // the fires' hot air, on the picture
    float heat[12] = {};
    int n = 0;
    std::sort(fires, fires + nfires, [](const Fire &a, const Fire &b) { return a.n > b.n; });
    for (int f = 0; f < nfires && n < 3; ++f) {
        float c[4];
        for (int j = 0; j < 4; ++j) c[j] = fires[f].p[0] * read_float(0x5FD690u + 4u * j) + fires[f].p[1] * read_float(0x5FD6A0u + 4u * j) + fires[f].p[2] * read_float(0x5FD6B0u + 4u * j) + read_float(0x5FD6C0u + 4u * j);
        if (!(c[3] > 0.4f && c[3] < 25.0f)) continue;
        const float x = (c[0] / c[3] - 2048.0f) / 640.0f + 0.5f, y = (c[1] / c[3] - 2048.0f) / 448.0f + 0.5f, reach = 0.95f / c[3];
        if (x < -0.4f || x > 1.4f || y < -0.3f || y > 1.8f) continue;
        heat[4 * n] = x, heat[4 * n + 1] = y, heat[4 * n + 2] = std::clamp(reach, 0.02f, 0.6f), heat[4 * n + 3] = std::min(1.0f, 0.35f + fires[f].n * 0.08f) * std::clamp((25.0f - c[3]) / 8.0f, 0.0f, 1.0f);
        ++n;
    }
    if (t[3] > 0.0f && !n) heat[0] = 0.5f, heat[1] = 0.8f, heat[2] = 0.2f, heat[3] = t[3];
    std::copy(heat, heat + 12, g_heat);
    ps2::set_lens_air(g_dust, g_heat);
    char line[200];
    std::snprintf(line, sizeof line, "near the camera (25 m): %d spray, %d steam, %d smoke, %d dust, %d blown snow, %d fire; on the lens: fog %.2f, dust %.2f, heat %.2f", counts[kSpray], counts[kSteam],
                  counts[kSmoke], counts[kDust], counts[kSnow], counts[kFire], g_steam, g_dust, g_warm);
    { std::lock_guard<std::mutex> hold(g_said_lock); g_near_said = line; }
    if (static const bool log = std::getenv("PS2_LENS_LOG") != nullptr; log) {
        static float next = 0.0f;
        if ((next -= seconds) <= 0.0f) next = 1.0f, std::fprintf(stderr, "[lens] %s; %d fire(s) in the picture at %.2f %.2f\n", line, n, heat[0], heat[1]);
        if (next >= 1.0f) {
            std::string all;
            for (int i = 0; i < 200; ++i) if (g_seen[i]) all += " " + std::to_string(2000 + i) + "x" + std::to_string(g_seen[i]), g_seen[i] = 0;
            std::fprintf(stderr, "[lens] effect models:%s\n", all.c_str());
        }
    }
}

// v0.10.68 (asked: "the ui ... also interact with the shader effects on screen, for example the minimap paper becomes wet with increments when
// the player is on the rain or in a wet context"; and "when the player heat his body in the save point the shader effects react to it").
// What the weather does to the player's things: how wet they are, the snow lying on them, how wet they have been (a paper keeps its
// stains), and the warmth of a fire he has just warmed himself at. The live map's sheet (quickmenu.cpp) and the game's HUD (blit.wgsl) show it.
std::atomic<float> g_feel[4] = {};
std::atomic<float> g_ui_ice{0.0f}, g_ui_grime{0.0f};
std::atomic<float> g_dirt_pace{1.0f};
std::atomic<bool> g_wipe{false};
void set_dirt(int pace) { static const float k[] = {0.0f, 1.0f, 3.0f, 10.0f}; g_dirt_pace = k[std::clamp(pace, 0, 3)]; }
void wipe() { g_wipe = true; }
void set_ui_weather(bool on) { g_ui_on = on; ps2::set_ui_boxes(g_level > 0 || on); }
std::atomic<std::uint32_t> g_pattern{0};   // v0.10.74: the map's own dust, soot and snow
UiFeel ui_feel() { UiFeel f = {g_feel[0].load(std::memory_order_relaxed), g_feel[1].load(std::memory_order_relaxed), g_feel[2].load(std::memory_order_relaxed), g_feel[3].load(std::memory_order_relaxed), g_ui_ice.load(std::memory_order_relaxed), g_ui_grime.load(std::memory_order_relaxed)}; f.pattern = g_pattern.load(std::memory_order_relaxed); return f; }
// v0.10.73 (asked: "the minimap state follows the hero story, if you switch to another hero, it's another minimap state"): each hero's things are their own.
// The player's number (0x48F3E4: 0 Joshua, 1 Amber, 2 Isaac ...) says whose they are; on a change the one's map is put away as it is and the other's
// taken out, and all are kept in the game's folder (map_state.bin) for the next time
struct Things {
    std::uint32_t used = 0;
    float wet = 0, snow = 0, was = 0, ice = 0, cold = 0, grime = 0;
    std::uint8_t paper[ui_water::kPaper] = {};
    std::uint32_t pattern = 0;   // v0.10.74
};
// v0.10.74 (a recording: "the dirt on the minimap should be random/dynamic, the same for the rest of the shaders"): the drops began from the same number in every
// run, and the dust, the soot and the frost were one fixed picture. Everything starts from the clock now (PS2_LENS_SEED=n: always the same, for tests)
std::uint32_t any_number() {
    static std::mt19937 from = [] {
        const char *v = std::getenv("PS2_LENS_SEED");
        return std::mt19937(v ? static_cast<std::uint32_t>(std::strtoul(v, nullptr, 10)) : std::random_device{}() ^ static_cast<std::uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
    }();
    return static_cast<std::uint32_t>(from()) | 1u;
}
constexpr std::uint32_t kHeroes = 16u, kThingsMark = 0x3150414Du;   // "MAP1"
std::vector<Things> g_things;   // (one a hero, made when first needed)
std::uint32_t g_whose = ~0u;
void things_read() {
    if (!g_things.empty()) return;
    g_things.resize(kHeroes);
    if (std::FILE *f = ps2::os::open(ps2::quick_folder("map_state.bin"), "rb")) {
        std::uint32_t head[2] = {};
        std::vector<Things> in(kHeroes);
        bool got = std::fread(head, 4, 2, f) == 2 && head[0] == kThingsMark && (head[1] == sizeof(Things) || head[1] == sizeof(Things) - 4);   // (v0.10.73's had no pattern)
        for (std::uint32_t i = 0; got && i < kHeroes; ++i) got = std::fread(&in[i], head[1], 1, f) == 1;
        if (got) {
            bool fine = true;   // (a damaged file is no map)
            for (Things &t : in)
                for (float *v : {&t.wet, &t.snow, &t.was, &t.ice, &t.cold, &t.grime}) fine = fine && std::isfinite(*v), *v = std::clamp(*v, 0.0f, 1.0f);
            if (fine) g_things = std::move(in);
        }
        std::fclose(f);
    }
}
void things_write() {
    std::vector<char> out(8 + sizeof(Things) * kHeroes);
    const std::uint32_t head[2] = {kThingsMark, sizeof(Things)};
    std::memcpy(out.data(), head, 8), std::memcpy(out.data() + 8, g_things.data(), sizeof(Things) * kHeroes);
    std::string why;
    if (!ps2::os::replace_file(ps2::quick_folder("map_state.bin"), out.data(), out.size(), &why)) {
        static int told = 0;
        if (told++ < 2) std::fprintf(stderr, "[lens] the heroes' maps could not be kept (%s)\n", why.c_str());
    }
}
void things_follow(float seconds, float &ice, float &cold, float &grime) {   // (the game's thread, while he can be moved)
    static float since = 0.0f, other = 0.0f;
    static std::vector<Things> last;
    const std::uint32_t who = ps2::ld32(0x48F3E4u);
    if (who >= kHeroes) return;
    things_read();
    const auto put_away = [&] {
        Things &t = g_things[g_whose];
        t = Things{}, t.used = 1, t.wet = g_ui_wet, t.snow = g_ui_snow, t.was = g_ui_was, t.ice = ice, t.cold = cold, t.grime = grime, t.pattern = g_pattern;
        ui_water::put_away(t.paper);
    };
    if (who != g_whose) {
        if (g_whose != ~0u && (other += seconds) < 0.5f) return;   // (not for a moment in between)
        if (g_whose != ~0u) put_away();
        g_whose = who, other = since = 0.0f;
        const Things &t = g_things[who];
        g_ui_wet = t.wet, g_ui_snow = t.snow, g_ui_was = t.was, ice = t.ice, cold = t.cold, grime = t.grime;
        ui_water::take_out(t.used ? t.paper : nullptr);
        g_pattern = t.used && t.pattern ? t.pattern : any_number();
        std::fprintf(stderr, "[lens] hero %u's map: %s (stains %.0f%%, dust %.0f%%)\n", who, t.used ? "as it was left" : "a clean one", 100.0f * t.was, 100.0f * t.grime);
        return;
    }
    other = 0.0f;
    static const float every = [] { const char *v = std::getenv("PS2_MAP_KEEP"); return v ? static_cast<float>(std::atof(v)) : 15.0f; }();   // (tests)
    if ((since += seconds) < every) return;
    since = 0.0f;
    put_away();
    if (last.size() == g_things.size() && std::memcmp(last.data(), g_things.data(), sizeof(Things) * kHeroes) == 0) return;
    last = g_things;
    things_write();
}
void feel(float seconds) {
    static float warm_was = -1.0f, clock = 0.0f, rising = 0.0f, near_heat = 0.0f;
    if (playing()) {
        // he warms himself (a stove, a camp fire, the save point's "warm up"): the body's temperature, +0x370 of its most at +0x374, goes up
        // far quicker than it ever does by itself
        const std::uint32_t who = ps2::ld32(0x48F3E4u), hero = who < 235u ? ps2::ld32(0x5EAC80u + 4u * who) : 0u;
        if (hero >= 0x100000u && hero < 0x2000000u && (clock += seconds) >= 0.25f) {
            const float now = read_float(hero + 0x370u), most = read_float(hero + 0x374u);
            if (std::isfinite(now) && std::isfinite(most) && most > 1.0f) {
                const float share = std::clamp(now / most, 0.0f, 1.0f), up = warm_was >= 0.0f ? share - warm_was : 0.0f;
                near_heat = up > 0.00005f ? std::min(1.0f, near_heat + 0.12f) : std::max(0.0f, near_heat - 0.08f);   // (standing by a stove: slowly up)
                rising = up > 0.004f ? rising + up : std::max(0.0f, rising - 0.01f);
                if (rising > 0.03f) {
                    if (g_hearth < 0.05f) std::fprintf(stderr, "[lens] he warms himself (%.0f%% to %.0f%%): the glass dries\n", 100.0f * warm_was, 100.0f * share);
                    g_hearth = std::min(1.0f, std::max(g_hearth, 0.35f + rising * 4.0f));
                }
                warm_was = share;
            }
            clock = 0.0f;
        }
        const bool open = g_exposed == 1 || (g_exposed == -2 && surroundings::inside() < 0.35f);
        const float wetting = (open ? rain() : 0.0f) * 0.035f + g_spray * 0.030f;
        const float falling = snow_now(), heat = std::min(1.5f, g_warm + g_hearth);
        // snow settles where it is cold, and goes to water under a roof, by a fire or in the rain
        const float melt = (falling > 0.0f ? 0.004f : 0.05f) + 0.35f * heat + wetting * 2.0f, gone = std::min(g_ui_snow, melt * seconds);
        g_ui_snow = std::clamp(g_ui_snow - gone + falling * 0.018f * seconds, 0.0f, 1.0f);
        const float cloth = ps2::hero_wetness();   // (what he carries on him is no drier than half of what he wears)
        float up = wetting + falling * 0.004f + (cloth > 0.0f && g_ui_wet < 0.5f * std::min(cloth, 1.0f) ? 0.04f : 0.0f);
        if (g_under) up = 1.5f;
        g_ui_wet = std::clamp(g_ui_wet + up * seconds + gone * 0.6f - (up < 0.002f ? 0.007f : 0.0f) * seconds - 0.14f * heat * seconds, 0.0f, 1.0f);
        g_ui_was = g_ui_wet > g_ui_was ? g_ui_wet : std::max(g_ui_wet, g_ui_was - g_dirt_pace * seconds / 400.0f);   // (the stains stay for minutes)
        g_hearth = std::max(0.0f, g_hearth - seconds / 22.0f);
        if (g_hearth < 0.40f * near_heat) g_hearth = std::min(0.40f * near_heat, g_hearth + seconds * 0.15f);
    }
    if (static const bool log = std::getenv("PS2_LENS_LOG") != nullptr; log) {
        static float next = 0.0f;
        if ((next -= seconds) <= 0.0f) next = 1.0f, std::fprintf(stderr, "[lens] the map and HUD: clothes %.2f, wet %.2f snow %.2f stains %.2f hearth %.2f (near heat %.2f, body %.4f), under the sky %d, inside %.2f, snowing %.2f\n", ps2::hero_wetness(), g_ui_wet, g_ui_snow, g_ui_was, g_hearth, near_heat, warm_was, g_exposed, surroundings::inside(), snow_now());
    }
    static const char *test = std::getenv("PS2_UI_WET");   // "WET,SNOW,WARM" (tests): that much, whatever the weather
    float v[4] = {g_ui_wet, g_ui_snow, g_hearth, g_ui_was};
    if (test && std::sscanf(test, "%f,%f,%f", &v[0], &v[1], &v[2]) >= 1) v[3] = std::max(v[0], v[3]);
    // v0.10.69 (a recording: "minimap/ui should react to other envirioments like ice"): the cold on his things, and what is in the air of a
    // fire or a collapse; host/ui_water.cpp works out where the water, the ice and the beads are
    static float cold = 0.0f, ice = 0.0f, grime = 0.0f;
    static bool fresh = false;
    // v0.10.74 (asked for "a native in game lore way to clean the minimap"): while he has the map out (the game's map screen, its scene 27) and what he
    // wears is dry, he wipes it with his sleeve: half of the stains, the dust and the soot in four seconds. Wet sleeves do nothing for it
    static float g_wiped = 0.0f;
    if (g_ui_on && ps2::ld32(0x48F488u) == 27u && g_whose != ~0u) {
        const float cloth = ps2::hero_wetness();
        if (cloth < 0.08f && g_ui_wet < 0.35f) {   // (-1: not known)
            const float keep = std::exp(-0.17f * seconds);
            g_wiped = 1.0f - (1.0f - g_wiped) * keep;
            static float due = 0.0f, kept = 1.0f;
            kept *= keep;
            if ((due += seconds) >= 0.5f) ui_water::rub(kept), due = 0.0f, kept = 1.0f;
            static std::uint64_t told = 0;
            if (const std::uint64_t f = ps2::frames_run(); f > told + 600) std::fprintf(stderr, "[lens] he wipes the map with a dry sleeve\n"), told = f;
            else told = f;
        }
    }
    if (playing()) {
        if (g_ui_on) things_follow(seconds, ice, cold, grime);
        const float falling = snow_now(), warm_ = std::min(1.0f, v[2] + g_warm * 0.8f);
        const float want = falling > 0.0f && !g_under ? (0.45f + 0.55f * falling) * (1.0f - warm_) : 0.0f;
        cold += (want - cold) * std::min(1.0f, seconds * (want > cold ? 0.12f : 0.5f));
        if (want == 0.0f && cold < 0.02f) cold = 0.0f;
        static const char *icy = std::getenv("PS2_UI_ICE");   // "COLD" (tests)
        if (icy) cold = static_cast<float>(std::atof(icy)), ice = std::max(ice, cold * 0.9f);
        const float iced = cold * (0.35f + 0.65f * std::max(v[0], v[1]));
        ice += (iced - ice) * std::min(1.0f, seconds * (iced > ice ? 0.025f : 0.10f + 0.5f * warm_));
        if (iced == 0.0f && ice < 0.02f) ice = 0.0f;
        // v0.10.72 (a recording: "add a way to clean it with time or other method"): rain and wading wash it, a run shakes it off, time
        // takes the rest (v0.10.73, asked: a fire does not: it dries the paper, and the stains stay); how soon: keys.ini map_dirt (0 never ... 3 quickly), and "Clean the map now" wipes it (wipe())
        const float pace = g_dirt_pace;
        // (v0.10.74, asked: "by default the dirt ... should not be removable": with "never" not the rain either: he wipes it himself, below)
        if (g_wiped > 0.0f) grime *= 1.0f - g_wiped, g_ui_was = std::max(g_ui_wet, g_ui_was * (1.0f - g_wiped)), g_wiped = 0.0f;
        if (grime < 0.02f && g_dust > 0.02f && !fresh) g_pattern = any_number(), fresh = true;   // (dust on a clean sheet: another pattern than last time)
        if (grime > 0.05f) fresh = false;
        grime = std::clamp(grime + seconds * (g_dust * 0.03f - (pace > 0.0f ? v[0] * 0.05f : 0.0f) - pace * (0.0015f + 0.0012f * std::min(g_forward, 5.0f))), 0.0f, 0.8f);
        if (g_wipe.exchange(false)) grime = 0.0f, g_ui_was = g_ui_wet, ui_water::wipe();
        ui_water::set_fade(pace);
        if (g_ui_on) {
            const bool open_ = g_exposed == 1 || (g_exposed == -2 && surroundings::inside() < 0.35f);
            ui_water::step({v[0], v[3], warm_, cold, std::min(1.0f, (open_ || test ? rain() : 0.0f) + g_spray * 0.8f)}, seconds);
        }
    }
    static bool was_on = true;
    if (was_on != g_ui_on) {
        was_on = g_ui_on;
        if (!g_ui_on) ui_water::clear(), ps2::set_lens_ui_beads(nullptr, 0);
    }
    ps2::set_lens_ui_ice(g_ui_on && playing() ? ice : 0.0f, g_ui_on && playing() ? grime : 0.0f);
    g_ui_ice = ice, g_ui_grime = grime;
    if (!g_ui_on) v[0] = v[1] = v[3] = 0.0f;
    for (int i = 0; i < 4; ++i) g_feel[i].store(v[i], std::memory_order_relaxed);
    if (!playing()) v[0] = v[1] = v[2] = 0.0f;
    ps2::set_lens_ui(v[0], v[1], g_level > 0 ? v[2] : 0.0f);
}
std::string ui_text() {
    const UiFeel f = ui_feel();
    char line[120];
    std::snprintf(line, sizeof line, "wet %.0f%%, snow %.0f%%, ice %.0f%%, stains %.0f%%, dust %.0f%%; by a fire %.0f%%", 100.0f * f.wet, 100.0f * f.snow, 100.0f * f.ice, 100.0f * f.was, 100.0f * f.grime, 100.0f * f.warm);
    return line;
}
std::string near_text() { std::lock_guard<std::mutex> hold(g_said_lock); return g_near_said; }
void air(float seconds);
// v0.10.72 (a recording: "the shader should react also based on camera angle or if it's on first person ... less things appears on screen if the
// camera is pointed towards the fllor and vice versa"): what falls lands on a glass that faces it. Level 1; at 45 degrees down a fifth, straight
// down none. The camera behind him is out in the open; his own eyes are under his brow: a third less, but his run brings more of it
float facing_sky() {
    const float d = 1.0f - g_look_down;
    return d * d * (g_first ? 0.65f + 0.10f * std::min(g_forward, 5.0f) : 1.0f);
}
void frame(float seconds) {
    static bool warmed = false;   // PS2_LENS_WARM=seconds: that much rain on the lens already at the start (tests)
    if (!warmed && playing()) {
        warmed = true;
        if (const char *w = std::getenv("PS2_LENS_WARM")) for (int i = static_cast<int>(std::atof(w) * 60.0f); i > 0; --i) frame(1.0f / 60.0f);
    }
    {   // v0.10.74: other drops each time the game starts, another pattern of frost, dust and mist each time the glass was clean before
        static bool first = true;
        static float clean = 0.0f;
        if (first) first = false, g_random.seed(any_number()), ui_water::shuffle(any_number()), ps2::set_lens_pattern(static_cast<float>(any_number() % 251u));
        const UiFeel f = ui_feel();
        clean = f.ice + f.grime + f.snow + g_frost + g_dust < 0.01f ? clean + seconds : 0.0f;
        if (clean > 20.0f) clean = -1e6f, ps2::set_lens_pattern(static_cast<float>(any_number() % 251u));
        else if (clean < 0.0f && f.ice + f.grime + f.snow + g_frost + g_dust >= 0.01f) clean = 0.0f;
    }
    g_clock += seconds;
    read_drift(seconds);
    track_exposure(seconds);
    static const char *test = std::getenv("PS2_LENS_TEST");   // 0 ... 1: that hard whatever the map says
    const float target = g_level > 0 && playing() ? (test ? static_cast<float>(std::atof(test)) : g_exposed == 1 || g_exposed == -2 ? rain() : 0.0f) : 0.0f;
    // in over about 4 s when it starts raining (or the player walks out), out over about 1.5 s
    g_strength += (target - g_strength) * std::min(1.0f, seconds * (target > g_strength ? 0.35f : 1.2f));
    if (target == 0.0f && g_strength < 0.02f) g_strength = 0.0f;
    if (g_clock >= g_gust_next) {
        const float r = uniform(0.0f, 1.0f);
        g_gust_goal = r < 0.15f ? uniform(1.3f, 1.6f) : r < 0.35f ? uniform(0.35f, 0.6f) : uniform(0.75f, 1.15f);   // now and then a burst or a lull
        g_gust_next = g_clock + uniform(2.0f, 6.0f);
    }
    g_gust += (g_gust_goal - g_gust) * std::min(1.0f, seconds * 0.8f);
    const float strength = g_strength;
    const bool on = target > 0.0f && strength > 0.01f;
    // new drops: about 16 a second at full rain in an ordinary gust, more in a burst; the lens holds more the harder it rains
    const float amount = g_level == 1 ? 0.5f : g_level == 3 ? 1.7f : 1.0f;
    if (on) {
        const float rate = 22.0f * amount * strength * g_gust * (1.0f + std::min(g_forward, 5.0f) * 0.12f)   // running into the rain: more of it
                           * (1.0f + 1.5f * g_look_up * g_look_up)                                           // looking up into it: much more
                           * facing_sky();                                                                   // (v0.10.72) down at the ground: hardly any
        const std::size_t most = std::min<std::size_t>(kMost - 40, static_cast<std::size_t>((50.0f + 130.0f * strength) * amount * (1.0f + 0.4f * g_look_up)));
        float expect = rate * seconds;
        while (expect > 0.0f && g_drops.size() < most) {
            if (uniform(0.0f, 1.0f) < expect) spawn(std::min(1.0f, strength * g_gust));
            expect -= 1.0f;
        }
    }
    // the mist follows the rain: up in a few seconds of heavy rain, gone within a few seconds out of it
    const float mist_goal = std::max(on ? std::min(0.8f, strength * 0.5f * (0.6f + 0.4f * g_gust)) : 0.0f, g_steam);
    g_mist += (mist_goal - g_mist) * std::min(1.0f, seconds * (mist_goal > g_mist ? (g_steam > 0.05f ? 1.2f : 0.25f) : 0.6f));
    // v0.10.66: a drop's life: it lands (wide for a moment, then drawn together), clings, and when it is heavy enough runs: in starts
    // and stops, wandering, taking in what it meets and leaving beads behind it until it is too light and clings again
    const float heavy = 0.0112f * g_size;
    if (g_under) g_mist = 0.0f;
    water_near(seconds);
    feel(seconds);
    effects_near(seconds);
    const bool stays = playing() && g_level > 0;
    bool snowing = false;
    {   // snow: flakes, and frost that creeps in over a minute of it and goes in a third of that
        const float want = stays && !g_under ? snow_now() : 0.0f;
        snowing = want > 0.0f;
        g_snow += (want - g_snow) * std::min(1.0f, seconds * (want > g_snow ? 0.4f : 1.0f));
        if (want == 0.0f && g_snow < 0.02f) g_snow = 0.0f;
        float expect = (g_snow * g_gust + g_blown * 2.0f) * amount * 6.0f * (1.0f + std::min(g_forward, 5.0f) * 0.15f) * (1.0f + 1.5f * g_look_up) * facing_sky() * seconds;
        const std::size_t hold = std::min<std::size_t>(kMost - 60, static_cast<std::size_t>((70.0f + 90.0f * std::max(g_snow, g_blown)) * amount));   // (the glass takes so many)
        while (expect > 0.0f && g_drops.size() < hold) {
            if (uniform(0.0f, 1.0f) < expect) land_flake(g_snow);
            expect -= 1.0f;
        }
        {   // (how much the cold has the upper hand: snow against rain, spray and wet)
            const float cold = snowing ? 0.5f + 0.5f * want : snow() > 0.0f && !g_under ? 0.22f : 0.0f, wet = 0.7f * g_strength + 0.5f * g_spray + (g_water_deep > 0.0f ? 0.25f : 0.0f);
            g_chill = cold <= 0.0f || g_warm > 0.2f ? 0.0f : cold * cold / (cold + wet);
        }
        const float frost = want > 0.0f ? (0.35f + 0.55f * want) * (0.6f + 0.4f * amount) : 0.0f;
        g_frost += (frost - g_frost) * std::min(1.0f, seconds * (frost > g_frost ? 0.05f : 0.15f));
        if (frost == 0.0f && g_frost < 0.02f) g_frost = 0.0f;
    }
    std::vector<Drop> left;
    for (Drop &d : g_drops) {
        d.age += seconds * (d.ice > 0.0f || d.runs ? 1.0f : 1.0f + 1.5f * g_warm);   // (a fire dries it)
        if (d.ice > 0.0f) {   // snow (land_flake): stuck, then softening, then what becomes of it
            const float quick = (snowing ? 1.0f : g_blown > 0.05f ? 1.5f : 3.0f) * (1.0f + 2.5f * g_warm) * (1.0f + 0.5f * std::fabs(g_drift));
            d.stuck -= seconds * quick;
            if (d.stuck <= 0.0f && d.ice > d.soft) d.ice = std::max(d.soft, d.ice - d.melt * seconds * quick);
            if (d.ice <= 0.0f) {   // all water: a drop from here on
                d.hold = d.age + uniform(0.3f, 2.0f), d.life = d.age + uniform(5.0f, 11.0f), d.full *= 0.70f;
            } else if (d.stuck <= 0.0f && d.ice <= d.soft) {
                if (d.fate == 1) {   // slush: it slides in starts, wetting the glass, melting on; what is left of it at last a drop
                    const float go = std::clamp(0.45f + 0.9f * wander(g_clock * 1.1f, d.seed), 0.0f, 1.1f);
                    d.vel += (0.085f * go * std::min(1.6f, d.full / (0.012f * g_size)) - d.vel) * std::min(1.0f, seconds * 3.0f);
                    d.y += d.vel * seconds, d.x += g_drift * d.vel * seconds * 0.6f, d.left += d.vel * seconds;
                    d.soft = std::max(0.0f, d.soft - seconds * 0.035f * quick);
                    if (d.soft < 0.2f) d.soft = 0.0f, d.melt = 0.3f;
                    if (d.left > d.full * 1.1f && g_drops.size() + left.size() < kMost) {
                        const float b = d.full * uniform(0.14f, 0.34f);
                        Drop bead = make(d.x + uniform(-0.4f, 0.4f) * d.full * 0.56f, d.y - d.full * 0.9f, b, uniform(2.0f, 5.0f));
                        bead.age = 0.16f, bead.r = b;
                        left.push_back(bead);
                        d.left = 0.0f, d.full *= 0.985f;
                    }
                } else {   // it wastes away
                    d.full -= d.full * seconds * 0.16f * quick + 0.0003f * seconds * quick;
                    if (d.full < 0.0032f * g_size) d.ice = 0.0f, d.hold = 1e9f, d.life = d.age + uniform(1.0f, 2.5f);
                }
            }
            d.r = std::max(d.full, 0.0005f) * std::min(1.0f, 0.6f + d.age * 4.0f), d.alpha = std::min(1.0f, d.age / 0.08f), d.stretch = 1.0f, d.trail = 0.0f, d.slant = 0.0f;
            if (d.ice < 0.75f) d.x += g_drift * seconds * 0.03f;   // (only what has softened gives to the wind)
            if (!stays) d.life = std::min(d.life, d.age + 0.6f), d.alpha *= std::clamp((d.life - d.age) / 0.6f, 0.0f, 1.0f);
            continue;
        }
        if (!stays) d.life = std::min(d.life, d.age + 1.6f);   // a menu, a film: the lens clears
        // v0.10.69 (a recording: "improve the water and ice mix ... the water turning into ice then sludge should be refined"): water that lands
        // in the cold freezes where it clings: the small ones first, a running one last; it holds on while it is ice, and out of the cold (or
        // under new water, or by a fire) goes back through slush to a drop
        // v0.10.72 (a recording: "if there is more snow that water on the enviromet, the shader should make the dews frooze faster"): by how much of
        // what comes down is snow; on a snowy map also under a roof, slower
        if (g_chill > 0.02f && g_warm < 0.2f) d.frozen = std::min(1.0f, d.frozen + (d.age > (g_chill > 0.6f ? 0.5f : 1.2f) ? seconds * (0.05f + 0.22f * g_frost) * (0.4f + 3.2f * g_chill) * (0.5f + 0.9f * d.seed) * std::min(1.6f, 0.010f * g_size / std::max(d.full, 0.002f)) * (d.runs ? 0.25f : 1.0f) : 0.0f));
        else if (d.frozen > 0.0f) d.frozen = std::max(0.0f, d.frozen - seconds * (0.13f + 0.9f * g_warm + 0.25f * g_strength + 0.10f * std::fabs(g_drift)));
        if (d.frozen > 0.0f && stays) d.age -= seconds * 0.75f * d.frozen, d.hold -= seconds * 0.75f * d.frozen;   // (ice does not dry away)
        const float land = std::min(d.age / 0.16f, 1.0f);
        const float splat = land < 1.0f ? 0.4f + 1.15f * land - 0.25f * land * land * land : 1.0f + 0.30f * std::exp(-(d.age - 0.16f) * 14.0f);
        if (!d.runs && d.full > heavy * (0.85f + 0.4f * d.seed) && d.age > d.hold && d.frozen < 0.35f) d.runs = true;
        if (d.runs && d.full < heavy * 0.62f) d.runs = false, d.life = d.age + uniform(3.0f, 7.0f);
        float goal = 0.0f;
        if (d.runs) {
            const float go = std::clamp(0.55f + 0.9f * wander(g_clock * 1.4f, d.seed), 0.03f, 1.3f);
            goal = 0.30f * std::pow(d.full / (0.0165f * g_size), 1.5f) * go * (1.0f + std::min(g_forward, 5.0f) * 0.1f + std::fabs(g_drift) * 0.5f) * std::max(0.0f, 1.0f - 1.6f * d.frozen);
            goal *= (1.0f - 0.85f * g_look_down) * (1.0f + 1.6f * g_jolt);   // (v0.10.72: on a glass that lies flat nothing runs; a jolt sends it off)
        }
        if (g_look_down > 0.5f && d.frozen < 0.5f) d.age += seconds * 2.0f * (g_look_down - 0.5f) * d.full / heavy;   // (the heavy ones drip off it)
        if (!d.runs && g_jolt > 0.35f && d.full > heavy * 0.55f && d.frozen < 0.35f && uniform(0.0f, 1.0f) < seconds * 5.0f * g_jolt) d.runs = true, d.vel += 0.10f;   // shaken loose
        d.vel += (std::min(goal, 1.3f) - d.vel) * std::min(1.0f, seconds * (goal > d.vel ? 5.0f : 9.0f));
        const float step = d.vel * seconds;
        const float aside = d.runs ? 0.22f * wander(g_clock * 0.9f + d.y * 6.0f, d.seed * 0.7f) + g_drift : 0.0f;
        d.y += step, d.x += aside * step * 0.6f;
        d.slant += (aside * 0.6f - d.slant) * std::min(1.0f, seconds * 5.0f);
        if (!d.runs && d.frozen < 0.3f) d.x += g_drift * seconds * 0.04f * std::min(1.0f, d.full / heavy);   // a clinging one creeps the way the air pushes it
        if (g_forward > 2.0f) {   // the wind of the run: outward from the middle
            // (v0.10.72: it was a sixth of this, nobody saw it. Heavy drops go first, streaking outward; in first person more)
            const float push = (g_forward - 2.0f) * (g_first ? 0.045f : 0.026f) * seconds * std::min(1.3f, d.full / heavy) * (1.0f - d.frozen);
            const float ox = (d.x - 0.5f) * push * 2.0f, oy = (d.y - 0.45f) * push * 1.4f;
            d.x += ox, d.y += oy;
            const float went = std::hypot(ox * 1.78f, oy);
            if (seconds > 0.0f && d.full > heavy * 0.6f) d.trail = std::min(0.30f, d.trail + went * 1.2f), d.slant += (std::clamp(ox / std::max(oy, 0.0004f) * 0.5f, -1.2f, 1.2f) - d.slant) * std::min(1.0f, seconds * 3.0f);
        }
        if (const float hard = std::hypot(g_swing[0], g_swing[1]); hard > 0.05f && d.frozen < 0.9f && d.age > 0.1f) {
            // v0.10.74: the glass is turned away under the water: it lags behind, the heavy drops most, in streaks; a quick turn throws them loose
            const float gives = (0.03f + 0.26f * std::min(1.5f, d.full / heavy)) * seconds * (1.0f - d.frozen) * (d.runs ? 1.4f : 1.0f);
            const float ox = g_swing[0] * gives * 0.6f, oy = g_swing[1] * gives;
            d.x += ox, d.y += oy;
            if (d.full > heavy * 0.5f) {
                d.trail = std::min(0.24f, d.trail + std::hypot(ox * 1.78f, oy) * 0.9f);
                d.slant += (std::clamp(ox / std::max(std::fabs(oy) + step, 0.0005f) * 0.6f, -1.4f, 1.4f) - d.slant) * std::min(1.0f, seconds * 6.0f);
            }
            if (!d.runs && hard > 0.7f && d.full > heavy * 0.6f && d.frozen < 0.35f && uniform(0.0f, 1.0f) < seconds * 4.0f * (hard - 0.5f)) d.runs = true;
        }
        d.trail = std::clamp(d.trail + step - seconds * 0.07f, 0.0f, 0.42f);
        d.stretch = 1.0f + std::min(1.1f, d.vel * 2.4f);
        d.left += step;
        if (d.runs && d.left > d.full * (1.4f + 2.6f * d.seed) + 0.006f && g_drops.size() + left.size() < kMost) {
            const float b = d.full * uniform(0.16f, 0.36f);
            Drop bead = make(d.x - aside * 0.6f * d.full + uniform(-0.3f, 0.3f) * d.full * 0.56f, d.y - d.full * 1.5f * d.stretch, b, uniform(2.5f, 6.5f));
            bead.age = 0.16f, bead.r = b;
            left.push_back(bead);
            d.full = std::cbrt(std::max(d.full * d.full * d.full - b * b * b * 1.2f, 0.0f)) - 0.00005f * g_size;
            d.left = 0.0f;
        }
        const float out = std::clamp((d.life - d.age) / 1.4f, 0.0f, 1.0f);
        d.r = std::max(d.full, 0.0005f) * splat * (d.runs ? 1.0f : 0.35f + 0.65f * out);
        if (d.runs) d.life = std::max(d.life, d.age + 1.5f);
        if (!stays && d.runs) d.life = std::min(d.life, d.age + 1.6f);
        d.alpha = std::min(1.0f, d.age / 0.05f) * std::min(1.0f, out * 2.5f);
    }
    // merging: a drop takes in the smaller ones it touches and moves to their common middle
    for (std::size_t a = 0; a < g_drops.size(); ++a) {
        Drop &d = g_drops[a];
        if (d.life <= d.age || d.age < 0.16f) continue;
        for (std::size_t b = 0; b < g_drops.size(); ++b) {
            Drop &o = g_drops[b];
            if (d.ice <= 0.0f && o.ice > 0.3f && a != b) {   // v0.10.68: a drop that meets snow soaks into it: it softens at once, and holds the drop back
                const float ex = (o.x - d.x) * 1.78f, ey = o.y - d.y, near_ = d.full + o.full * 0.8f;
                if (ex * ex + ey * ey < near_ * near_) {
                    const float soak = seconds * std::min(2.0f, d.full / std::max(o.full, 0.001f));
                    o.stuck = std::min(o.stuck, 0.0f), o.ice = std::max(0.02f, o.ice - 0.55f * soak), o.melt = std::max(o.melt, 0.22f);
                    if (d.runs) d.vel *= std::max(0.0f, 1.0f - 5.0f * seconds);
                }
            }
            if (d.frozen > 0.6f && o.frozen > 0.6f) continue;   // (ice beside ice stays so)
            if (d.ice > 0.0f || o.ice > 0.3f || (o.ice > 0.0f && o.fate != 0)) continue;   // (flakes lie on each other; a drop takes in only the melted)
            if (a == b || o.life <= o.age || o.full > d.full || (o.full == d.full && b < a) || (!d.runs && !o.runs && o.age < 0.16f)) continue;
            const float dx = (o.x - d.x) * 1.78f, dy = o.y - d.y, touch = (d.full + o.full) * 0.82f;
            if (dx * dx + dy * dy >= touch * touch || (d.runs && dy < -d.full && o.age < 0.5f)) continue;   // (not the bead it has just left)
            const float m = d.full * d.full * d.full, n = o.full * o.full * o.full;
            d.x += (o.x - d.x) * n / (m + n), d.y += (o.y - d.y) * n / (m + n);
            d.full = std::min(std::cbrt(m + n), 0.042f * g_size);
            d.frozen = (d.frozen * m + o.frozen * n) / (m + n);
            d.life = std::max(d.life, d.age + 3.0f);
            o.life = o.age;
        }
    }
    g_drops.insert(g_drops.end(), left.begin(), left.end());
    g_drops.erase(std::remove_if(g_drops.begin(), g_drops.end(), [](const Drop &d) { return d.age >= d.life || d.y - d.r > 1.05f || d.x < -0.08f || d.x > 1.08f; }), g_drops.end());
    static float beads = 0.0f;   // the fine ones between (blit.wgsl)
    const float beads_goal = g_under ? 0.0f : std::max(on ? std::min(1.0f, (0.25f + 0.45f * strength) * (0.55f + 0.45f * amount)) : 0.0f, std::max(g_spray * 0.5f, g_snow * 0.16f));
    beads += (beads_goal - beads) * std::min(1.0f, seconds * (g_under ? 8.0f : beads_goal > beads ? 0.8f : 0.4f));
    float data[kMost * 8];
    unsigned n = 0;
    for (const Drop &d : g_drops) {
        if (n == kMost) break;
        float *p = data + n * 8;
        p[0] = d.x;
        p[1] = d.y;
        p[2] = d.r;
        p[3] = d.alpha;
        p[4] = d.ice > 0.0f ? -d.ice : d.trail;
        p[5] = d.stretch;
        p[6] = std::min(d.seed, 0.99f) + 2.0f * std::floor(d.frozen * 50.0f);   // (v0.10.69: how far it has frozen, with its seed)
        p[7] = d.slant;
        ++n;
    }
    ps2::set_lens_drops(data, n, g_mist, g_clock, beads < 0.012f ? 0.0f : beads, g_size, std::min(g_frost, 1.0f));
    air(seconds);
}

void air(float seconds) {
    static const char *forced = std::getenv("PS2_RAIN_TEST");   // 0 ... 1: that hard whatever the map says
    static std::uint32_t camera = 0, place = 0;
    static bool parsed = false;
    if (!parsed) {
        parsed = true;
        if (const char *v = std::getenv("PS2_NOCLIP")) {   // "PLACE,CAMERA+OFFSET,MATRIX": where the camera stands
            unsigned long p = 0, c = 0, o = 0;
            if (std::sscanf(v, "%lx,%lx+%lx", &p, &c, &o) == 3) camera = static_cast<std::uint32_t>(c), place = static_cast<std::uint32_t>(o);
        }
    }
    const std::uint32_t block = g_motion_set && playing() ? (g_motion_absolute ? g_motion_pointer : ps2::ld32(g_motion_pointer)) : 0u;
    float v[3] = {}, at[3] = {};
    bool fine = block >= 0x100000u && block < 0x2000000u;
    for (int i = 0; fine && i < 3; ++i) v[i] = read_float(block + g_motion_view + 4u * i), fine = std::isfinite(v[i]);
    const float flat = std::hypot(v[0], v[2]);
    fine = fine && flat > 1e-3f;
    const float target = g_air && fine ? (forced ? static_cast<float>(std::atof(forced)) : g_exposed == 1 || g_exposed == -2 ? rain() : 0.0f) : 0.0f;
    g_air_strength += (target - g_air_strength) * std::min(1.0f, seconds * (target > g_air_strength ? 0.8f : 2.0f));
    if (target == 0.0f && g_air_strength < 0.01f) g_air_strength = 0.0f;
    g_air_time = std::fmod(g_air_time + seconds, 600.0f);
    g_air_wind += ((0.03f + 0.09f * g_gust) - g_air_wind) * std::min(1.0f, seconds * 0.6f);
    if (const std::uint32_t c = camera ? ps2::ld32(camera) : 0u; c >= 0x100000u && c < 0x2000000u)
        for (int i = 0; i < 3; ++i) {
            const float q = read_float(c + place + 4u * i);
            at[i] = std::isfinite(q) ? std::remainder(q, 480.0f) : 0.0f;   // (whole cells of the rings, small enough for the shader's floats)
        }
    static float falling = 0.0f;   // v0.10.66: snow in the air
    const float flakes = g_air && fine && playing() ? snow_now() : 0.0f;
    falling += (flakes - falling) * std::min(1.0f, seconds * (flakes > falling ? 0.8f : 2.0f));
    if (flakes == 0.0f && falling < 0.01f) falling = 0.0f;
    const float out[11] = {fine ? g_air_strength * std::clamp(0.75f + 0.25f * g_gust, 0.7f, 1.15f) : 0.0f, g_air_time, std::atan2(v[0], v[2]), std::atan2(v[1], flat), g_air_fx, g_air_fy, g_air_wind, at[0], at[1], at[2], fine ? falling : 0.0f};
    ps2::set_rain(out);
}

}  // namespace lens_rain
