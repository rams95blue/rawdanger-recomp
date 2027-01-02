#include "quickmenu.hpp"
#include "keymap.hpp"

#include <chrono>
#include <map>
#include <algorithm>
#include <iterator>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace quickmenu {
namespace {

// The font: 5 x 8 pixels per letter, printable ASCII (32 to 126), drawn for this project (no font file, no licence to carry). One letter a
// line, its 8 rows from the top separated by spaces, '#' a lit pixel. Capitals and digits use rows 0 to 6; row 7 is for the tails of
// g, j, p, q, y and the comma.
constexpr const char *kFont[95] = {
    "..... ..... ..... ..... ..... ..... ..... .....",  // space
    "..#.. ..#.. ..#.. ..#.. ..#.. ..... ..#.. .....",  // !
    ".#.#. .#.#. ..... ..... ..... ..... ..... .....",  // "
    ".#.#. .#.#. ##### .#.#. ##### .#.#. .#.#. .....",  // #
    "..#.. .#### #.#.. .###. ..#.# ####. ..#.. .....",  // $
    "##... ##..# ...#. ..#.. .#... #..## ...## .....",  // %
    ".##.. #..#. #.#.. .#... #.#.# #..#. .##.# .....",  // &
    "..#.. ..#.. ..... ..... ..... ..... ..... .....",  // '
    "...#. ..#.. .#... .#... .#... ..#.. ...#. .....",  // (
    ".#... ..#.. ...#. ...#. ...#. ..#.. .#... .....",  // )
    "..... ..#.. #.#.# .###. #.#.# ..#.. ..... .....",  // *
    "..... ..#.. ..#.. ##### ..#.. ..#.. ..... .....",  // +
    "..... ..... ..... ..... ..... .##.. ..#.. .#...",  // ,
    "..... ..... ..... ##### ..... ..... ..... .....",  // -
    "..... ..... ..... ..... ..... .##.. .##.. .....",  // .
    "..... ....# ...#. ..#.. .#... #.... ..... .....",  // /
    ".###. #...# #..## #.#.# ##..# #...# .###. .....",  // 0
    "..#.. .##.. ..#.. ..#.. ..#.. ..#.. .###. .....",  // 1
    ".###. #...# ....# ...#. ..#.. .#... ##### .....",  // 2
    "##### ...#. ..#.. ...#. ....# #...# .###. .....",  // 3
    "...#. ..##. .#.#. #..#. ##### ...#. ...#. .....",  // 4
    "##### #.... ####. ....# ....# #...# .###. .....",  // 5
    "..##. .#... #.... ####. #...# #...# .###. .....",  // 6
    "##### ....# ...#. ..#.. .#... .#... .#... .....",  // 7
    ".###. #...# #...# .###. #...# #...# .###. .....",  // 8
    ".###. #...# #...# .#### ....# ...#. .##.. .....",  // 9
    "..... .##.. .##.. ..... .##.. .##.. ..... .....",  // :
    "..... .##.. .##.. ..... .##.. ..#.. .#... .....",  // ;
    "...#. ..#.. .#... #.... .#... ..#.. ...#. .....",  // <
    "..... ..... ##### ..... ##### ..... ..... .....",  // =
    ".#... ..#.. ...#. ....# ...#. ..#.. .#... .....",  // >
    ".###. #...# ....# ...#. ..#.. ..... ..#.. .....",  // ?
    ".###. #...# ....# .##.# #.#.# #.#.# .###. .....",  // @
    ".###. #...# #...# ##### #...# #...# #...# .....",  // A
    "####. #...# #...# ####. #...# #...# ####. .....",  // B
    ".###. #...# #.... #.... #.... #...# .###. .....",  // C
    "####. #...# #...# #...# #...# #...# ####. .....",  // D
    "##### #.... #.... ####. #.... #.... ##### .....",  // E
    "##### #.... #.... ####. #.... #.... #.... .....",  // F
    ".###. #...# #.... #.### #...# #...# .#### .....",  // G
    "#...# #...# #...# ##### #...# #...# #...# .....",  // H
    ".###. ..#.. ..#.. ..#.. ..#.. ..#.. .###. .....",  // I
    "..### ...#. ...#. ...#. ...#. #..#. .##.. .....",  // J
    "#...# #..#. #.#.. ##... #.#.. #..#. #...# .....",  // K
    "#.... #.... #.... #.... #.... #.... ##### .....",  // L
    "#...# ##.## #.#.# #.#.# #...# #...# #...# .....",  // M
    "#...# #...# ##..# #.#.# #..## #...# #...# .....",  // N
    ".###. #...# #...# #...# #...# #...# .###. .....",  // O
    "####. #...# #...# ####. #.... #.... #.... .....",  // P
    ".###. #...# #...# #...# #.#.# #..#. .##.# .....",  // Q
    "####. #...# #...# ####. #.#.. #..#. #...# .....",  // R
    ".#### #.... #.... .###. ....# ....# ####. .....",  // S
    "##### ..#.. ..#.. ..#.. ..#.. ..#.. ..#.. .....",  // T
    "#...# #...# #...# #...# #...# #...# .###. .....",  // U
    "#...# #...# #...# #...# #...# .#.#. ..#.. .....",  // V
    "#...# #...# #...# #.#.# #.#.# #.#.# .#.#. .....",  // W
    "#...# #...# .#.#. ..#.. .#.#. #...# #...# .....",  // X
    "#...# #...# .#.#. ..#.. ..#.. ..#.. ..#.. .....",  // Y
    "##### ....# ...#. ..#.. .#... #.... ##### .....",  // Z
    ".###. .#... .#... .#... .#... .#... .###. .....",  // [
    "..... #.... .#... ..#.. ...#. ....# ..... .....",  // backslash
    ".###. ...#. ...#. ...#. ...#. ...#. .###. .....",  // ]
    "..#.. .#.#. #...# ..... ..... ..... ..... .....",  // ^
    "..... ..... ..... ..... ..... ..... ##### .....",  // _
    ".#... ..#.. ..... ..... ..... ..... ..... .....",  // `
    "..... ..... .###. ....# .#### #...# .#### .....",  // a
    "#.... #.... #.##. ##..# #...# #...# ####. .....",  // b
    "..... ..... .###. #.... #.... #...# .###. .....",  // c
    "....# ....# .##.# #..## #...# #...# .#### .....",  // d
    "..... ..... .###. #...# ##### #.... .###. .....",  // e
    "..##. .#..# .#... ###.. .#... .#... .#... .....",  // f
    "..... ..... .#### #...# #...# .#### ....# .###.",  // g
    "#.... #.... #.##. ##..# #...# #...# #...# .....",  // h
    "..#.. ..... .##.. ..#.. ..#.. ..#.. .###. .....",  // i
    "...#. ..... ..##. ...#. ...#. ...#. #..#. .##..",  // j
    "#.... #.... #..#. #.#.. ##... #.#.. #..#. .....",  // k
    ".##.. ..#.. ..#.. ..#.. ..#.. ..#.. .###. .....",  // l
    "..... ..... ##.#. #.#.# #.#.# #.#.# #.#.# .....",  // m
    "..... ..... #.##. ##..# #...# #...# #...# .....",  // n
    "..... ..... .###. #...# #...# #...# .###. .....",  // o
    "..... ..... ####. #...# #...# ####. #.... #....",  // p
    "..... ..... .#### #...# #...# .#### ....# ....#",  // q
    "..... ..... #.##. ##..# #.... #.... #.... .....",  // r
    "..... ..... .###. #.... .###. ....# ####. .....",  // s
    ".#... .#... ###.. .#... .#... .#..# ..##. .....",  // t
    "..... ..... #...# #...# #...# #..## .##.# .....",  // u
    "..... ..... #...# #...# #...# .#.#. ..#.. .....",  // v
    "..... ..... #...# #...# #.#.# #.#.# .#.#. .....",  // w
    "..... ..... #...# .#.#. ..#.. .#.#. #...# .....",  // x
    "..... ..... #...# #...# #...# .#### ....# .###.",  // y
    "..... ..... ##### ...#. ..#.. .#... ##### .....",  // z
    "...#. ..#.. ..#.. .#... ..#.. ..#.. ...#. .....",  // {
    "..#.. ..#.. ..#.. ..#.. ..#.. ..#.. ..#.. .....",  // |
    ".#... ..#.. ..#.. ...#. ..#.. ..#.. .#... .....",  // }
    "..... ..... .#... #.#.# ...#. ..... ..... .....",  // ~
};

// rawdanger-recomp: the menu laid out for Raw Danger - the game's own options first, then the picture, then controls.
constexpr int kEntries = 7;
constexpr Command kCommands[kEntries] = {Command::resume, Command::save, Command::load, Command::graphics, Command::achievements, Command::language, Command::quit};
// the program's key for the same thing, shown dim at the right end of the entry
constexpr const char *kKeys[kEntries] = {"F1", "F5", "F8", "F3", "F4", "", ""};
// Settings: one page, six tabs (the Game and Debug tabs list rows the window fills: the game's own options, the test switches)
constexpr const char *kTabNames[Menu::kTabs] = {"DISPLAY", "PICTURE", "SOUND", "CAMERA", "CONTROLS", "GAME", "DEBUG"};
constexpr int kAchievementRows = 7;   // rawdanger-recomp: achievements lines shown at a time (bigger panel)
constexpr Command kDisplay[] = {Command::scale, Command::steady_speed, Command::frame_generation, Command::fps_limit, Command::graphics_api, Command::window_size, Command::fullscreen, Command::widescreen, Command::integer_scale, Command::overscan, Command::menu_game_runs, Command::pause_unfocused, Command::menu_skin, Command::menu_size, Command::popup_size, Command::back};
constexpr const char *kDisplayKeys[] = {"", "", "", "", "", "", "F11", "", "", "", "", "", "", "", "", "Esc"};   // (rawdanger-recomp v0.10.29: F11 back beside Full screen, the merge had moved it to Widescreen)
// v0.10.33: grouped by use: the picture's look, the sound, the camera (both views and the mouse), then the controls (keys, driving)
constexpr Command kPicture[] = {Command::look, Command::antialias, Command::sharpen, Command::sharp_2d, Command::deband, Command::game_blur, Command::filter_pass, Command::ambient_occlusion, Command::hero_shadow, Command::contact_shadows, Command::bloom, Command::depth_of_field, Command::motion_blur, Command::colour_grade, Command::fog, Command::wet_look, Command::car_windows, Command::wet_sheen, Command::water_drips, Command::drip_size, Command::drip_length, Command::drip_light, Command::drip_amount, Command::hand_light, Command::lamp_shadows, Command::crowd_cards, Command::anim_layers, Command::black_bars, Command::rain_look, Command::lens_rain, Command::lens_splash, Command::lens_size, Command::ui_weather, Command::map_dirt, Command::back};
constexpr const char *kPictureKeys[] = {"", "F2", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "Esc"};
constexpr Command kSound[] = {Command::master_volume, Command::reverb, Command::sound_quality, Command::sound_space, Command::subtitles, Command::ai_voices, Command::back};
constexpr const char *kSoundKeys[] = {"", "", "", "", "", "", "Esc"};
constexpr Command kCamera[] = {Command::field_of_view, Command::first_person_toggle, Command::first_person_walk, Command::first_person_fov, Command::first_person_body, Command::drive_view, Command::free_camera, Command::camera_orbit, Command::camera_tilt, Command::head_follow, Command::mouse_look, Command::mouse_speed, Command::mouse_invert_x, Command::mouse_invert, Command::mouse_wheel, Command::wheel_click, Command::back};
constexpr const char *kCameraKeys[] = {"", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "Esc"};
constexpr Command kControls[] = {Command::change_keys, Command::keys_on_screen, Command::drive_steer, Command::drive_back, Command::boat_steer, Command::key_prompts, Command::back};
constexpr const char *kControlsKeys[] = {"", "F10", "", "", "", "", "Esc"};
// rawdanger-recomp (v0.10.29): each page's labels line up with its rows (the upstream merge shifted the Display page's by one)
static_assert(std::size(kDisplay) == std::size(kDisplayKeys), "kDisplay: a key label for each row");
static_assert(std::size(kPicture) == std::size(kPictureKeys), "kPicture: a key label for each row");
static_assert(std::size(kSound) == std::size(kSoundKeys), "kSound: a key label for each row");
static_assert(std::size(kControls) == std::size(kControlsKeys), "kControls: a key label for each row");
static_assert(std::size(kCamera) == std::size(kCameraKeys), "kCamera: a key label for each row");
struct TabList { const Command *commands; const char *const *keys; int n; };
static_assert(std::size(kDisplay) == std::size(kDisplayKeys) && std::size(kPicture) == std::size(kPictureKeys) && std::size(kSound) == std::size(kSoundKeys) &&
              std::size(kControls) == std::size(kControlsKeys), "one key text per line");
constexpr TabList kTabLists[Menu::kGameTab] = {{kDisplay, kDisplayKeys, static_cast<int>(std::size(kDisplay))}, {kPicture, kPictureKeys, static_cast<int>(std::size(kPicture))},
                                                {kSound, kSoundKeys, static_cast<int>(std::size(kSound))}, {kCamera, kCameraKeys, static_cast<int>(std::size(kCamera))},
                                                {kControls, kControlsKeys, static_cast<int>(std::size(kControls))}};
constexpr int kVisibleRows = 11;  // lines of the keys page shown at once; the page scrolls
constexpr int kKeysPageChars = 58;

constexpr std::uint32_t rgba(int r, int g, int b, int a) {
    return static_cast<std::uint32_t>(r) | static_cast<std::uint32_t>(g) << 8 | static_cast<std::uint32_t>(b) << 16 | static_cast<std::uint32_t>(a) << 24;
}
// Raw Danger's hazard look (the launcher's): black panel, warning yellow, a strip of hazard tape over the top
// (set_skin switches these between the two looks)
std::uint32_t kPanel = rgba(14, 13, 10, 226), kFrame = rgba(120, 104, 40, 255), kTitle = rgba(255, 206, 0, 255),
              kText = rgba(236, 232, 220, 255), kBar = rgba(255, 206, 0, 250), kBarText = rgba(16, 14, 8, 255),
              kDim = rgba(150, 144, 128, 255), kBarDim = rgba(92, 70, 0, 255), kTape1 = rgba(255, 206, 0, 255),
              kTape2 = rgba(18, 16, 10, 255), kAlarm = rgba(214, 40, 30, 255);
int g_skin = 0;

// the game's font (skin 2): coverage of the 384 x 384 font picture; ASCII 0x20-0x7E in cells of 24 x 24 from row 2, 16 a row
struct GameFont {
    int w = 0, h = 0;
    std::vector<std::uint8_t> a;
    int x0[95] = {}, x1[95] = {};
    bool ok = false;
} g_font;

// one font pixel `s` of the menu is about two pixels of the game's font: its capitals (15 pixels) are 7 font pixels tall, as the
// menu's own letters are
inline float game_font_k(int s) { return s * 0.47f; }

int game_text_width(int s, const std::string &line) {
    const float k = game_font_k(s);
    float x = 0;
    for (unsigned char ch : line) {
        if (ch == 0xC2) continue;                               // v0.10.4: the degree sign (UTF-8 C2 B0), drawn as a small ring
        if (ch == 0xB0) { x += 8 * k + s * 0.96f; continue; }
        const int c = (ch >= 32 && ch <= 126 ? ch : '?') - 32;
        x += (g_font.x1[c] - g_font.x0[c] + 1) * k + s * 0.96f;
    }
    return static_cast<int>(x + 0.5f);
}

void game_text(Picture &p, int x, int y, int s, const std::string &line, std::uint32_t color) {
    const float k = game_font_k(s), inv = 1.0f / k;
    float pen = static_cast<float>(x);
    const int top = 4;   // the font's capitals start 4 pixels into their cell
    for (unsigned char ch : line) {
        if (ch == 0xC2) continue;
        if (ch == 0xB0) {   // v0.10.4: the degree sign, a ring at the top of the capitals (the game's font has none)
            const float r = 3.2f * k, cxr = pen + 4.0f * k, cyr = y + r + 0.5f * k, w = std::max(1.0f, 1.6f * k);
            for (int py = static_cast<int>(cyr - r - 1); py <= static_cast<int>(cyr + r + 1); ++py)
                for (int px = static_cast<int>(cxr - r - 1); px <= static_cast<int>(cxr + r + 1); ++px) {
                    if (px < 0 || py < 0 || px >= p.width || py >= p.height) continue;
                    const float d = std::fabs(std::hypot(px + 0.5f - cxr, py + 0.5f - cyr) - (r - w * 0.5f));
                    const float cov = std::clamp(w * 0.5f + 0.5f - d, 0.0f, 1.0f);
                    if (cov <= 0.0f) continue;
                    std::uint32_t &dst = p.rgba[static_cast<std::size_t>(py) * p.width + px];
                    std::uint32_t out = 0;
                    for (int sh = 0; sh < 24; sh += 8) {
                        const float a = static_cast<float>((color >> sh) & 255u), b = static_cast<float>((dst >> sh) & 255u);
                        out |= static_cast<std::uint32_t>(a * cov + b * (1 - cov) + 0.5f) << sh;
                    }
                    dst = out | (std::max(dst >> 24, static_cast<std::uint32_t>(cov * 255.0f)) << 24);
                }
            pen += 8 * k + s * 0.96f;
            continue;
        }
        const int c = (ch >= 32 && ch <= 126 ? ch : '?') - 32;
        const int cx = (c % 16) * 24 + g_font.x0[c], cy = (2 + c / 16) * 24 + top, gw = g_font.x1[c] - g_font.x0[c] + 1, gh = 19;
        const int tw = static_cast<int>(gw * k + 1.0f), th = static_cast<int>(gh * k + 1.0f), tx0 = static_cast<int>(pen);
        for (int ty = 0; ty < th; ++ty)
            for (int tx = 0; tx < tw; ++tx) {
                // the source pixels under this one, averaged (the font is made smaller)
                const float sx0 = tx * inv, sy0 = ty * inv, sx1 = std::min<float>(static_cast<float>(gw), (tx + 1) * inv),
                            sy1 = std::min<float>(static_cast<float>(gh), (ty + 1) * inv);
                float sum = 0, area = 0;
                for (int sy = static_cast<int>(sy0); sy < static_cast<int>(std::ceil(sy1)); ++sy)
                    for (int sx = static_cast<int>(sx0); sx < static_cast<int>(std::ceil(sx1)); ++sx) {
                        const float ox = std::min<float>(sx + 1.0f, sx1) - std::max<float>(static_cast<float>(sx), sx0),
                                    oy = std::min<float>(sy + 1.0f, sy1) - std::max<float>(static_cast<float>(sy), sy0);
                        if (ox <= 0 || oy <= 0) continue;
                        sum += g_font.a[static_cast<std::size_t>(cy + sy) * g_font.w + cx + sx] * ox * oy;
                        area += ox * oy;
                    }
                if (area <= 0) continue;
                const float cov = std::min(1.0f, sum / area / 255.0f * 1.15f);
                if (cov < 0.02f) continue;
                const int px = tx0 + tx, py = y + ty;
                if (px < 0 || py < 0 || px >= p.width || py >= p.height) continue;
                std::uint32_t &d = p.rgba[static_cast<std::size_t>(py) * p.width + px];
                const auto mix = [&](int sh) {
                    const float a = static_cast<float>((color >> sh) & 255u), b = static_cast<float>((d >> sh) & 255u);
                    return static_cast<std::uint32_t>(a * cov + b * (1 - cov) + 0.5f) << sh;
                };
                d = mix(0) | mix(8) | mix(16) | (std::max(d >> 24, static_cast<std::uint32_t>(cov * static_cast<float>(color >> 24))) << 24);
            }
        pen += gw * k + s * 0.96f;
    }
}

int shown_text_width(int s, const std::string &line) { return (g_skin >= 2 && g_font.ok) ? game_text_width(s, line) : static_cast<int>(line.size()) * 6 * s; }

struct Canvas {
    Picture &p;
    // hazard tape: diagonal yellow and black bands, `band` pixels wide
    void tape(int x, int y, int w, int h, int band) {
        if (g_skin == 3) {   // v0.10.35: the pause box has no strip over its top
            fill(x, y, w, h, kPanel);
            return;
        }
        if (g_skin == 2) {
            // the game's header strip: dark to steel blue from left to right, with a faint grid
            for (int j = std::max(0, y); j < std::min(p.height, y + h); ++j)
                for (int i = std::max(0, x); i < std::min(p.width, x + w); ++i) {
                    const float f = w > 1 ? static_cast<float>(i - x) / (w - 1) : 0.f;
                    const bool grid = ((i - x) % std::max(3, band * 2) == 0) || ((j - y) % std::max(3, band) == 0);
                    const auto lerp = [f](int a, int b) { return static_cast<int>(a + (b - a) * f); };
                    const int g = grid ? 18 : 0;
                    p.rgba[static_cast<std::size_t>(j) * p.width + i] = rgba(lerp(14, 60) + g, lerp(30, 96) + g, lerp(48, 140) + g, 255);
                }
            return;
        }
        for (int j = std::max(0, y); j < std::min(p.height, y + h); ++j)
            for (int i = std::max(0, x); i < std::min(p.width, x + w); ++i)
                p.rgba[static_cast<std::size_t>(j) * p.width + i] = ((i + j) / std::max(1, band)) % 2 ? kTape2 : kTape1;
    }
    // the chosen line: a bar in its colour, or in the pause box's look (skin 3) the box's red arrow before the line, no bar
    void bar(int x, int y, int w, int h, std::uint32_t color) {
        if (g_skin != 3) {
            fill(x, y, w, h, color);
            return;
        }
        const int ah = std::max(5, h * 5 / 12), aw = std::max(3, ah * 3 / 4), ax = x + std::max(1, h / 24), ay = y + (h - ah) / 2;
        for (int j = 0; j < ah; ++j) {
            const float t = 1.0f - std::fabs((j + 0.5f) - ah * 0.5f) / (ah * 0.5f);   // 0 at the top and bottom, 1 in the middle
            const int len = std::max(1, static_cast<int>(aw * t + 0.5f));
            fill(ax, ay + j, len, 1, kAlarm);
        }
    }
    void fill(int x, int y, int w, int h, std::uint32_t color) {
        const int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(p.width, x + w), y1 = std::min(p.height, y + h);
        if (x1 <= x0) return;   // wholly off the picture at the side (std::fill with its end before its start wrote past it)
        for (int j = y0; j < y1; ++j) std::fill(p.rgba.begin() + j * p.width + x0, p.rgba.begin() + j * p.width + x1, color);
    }
    // one letter is 5 x 8 pixels of the font, each `s` x `s` screen pixels; a letter is 6 font pixels wide with its gap
    void box(int x, int y, int w, int h, int t, std::uint32_t color) {
        fill(x, y, w, t, color);
        fill(x, y + h - t, w, t, color);
        fill(x, y, t, h, color);
        fill(x + w - t, y, t, h, color);
    }
    // rawdanger-recomp: a key cap (a box with a lighter top edge and the key's name), `s` font pixels; returns its width
    int keycap(int x, int y, int s, const std::string &name, std::uint32_t face, std::uint32_t edge, std::uint32_t ink) {
        // as wide as its name in the letters in use (the game's own font is narrower or wider than the menu's)
        const int text_w = (g_skin >= 2 && g_font.ok) ? game_text_width(s, name) : static_cast<int>(name.size()) * 6 * s;
        const int w = text_w + 5 * s, h = 11 * s, t = std::max(1, s / 2);
        fill(x, y, w, h, face);
        box(x, y, w, h, t, edge);
        fill(x + t, y + h - 2 * t, w - 2 * t, t, edge);   // its lower lip, like a real key
        text(x + 3 * s, y + 2 * s, s, name, ink);
        return w;
    }
    // rawdanger-recomp: the PlayStation's face buttons (cross, circle, square, triangle) as drawn symbols, d x d window pixels
    void symbol(int x, int y, int d, int which, std::uint32_t color) {
        const float r = d * 0.5f, cx = x + r, cy = y + r, line = std::max(1.0f, d / 9.0f);
        for (int j = 0; j < d; ++j)
            for (int i = 0; i < d; ++i) {
                const float px = x + i + 0.5f - cx, py = y + j + 0.5f - cy;
                bool on = false;
                if (which == 0) on = (std::fabs(px - py) < line || std::fabs(px + py) < line) && std::fabs(px) < r * 0.72f && std::fabs(py) < r * 0.72f;  // cross
                else if (which == 1) on = std::fabs(std::sqrt(px * px + py * py) - r * 0.7f) < line;                                                   // circle
                else if (which == 2) on = std::max(std::fabs(px), std::fabs(py)) < r * 0.68f && std::max(std::fabs(px), std::fabs(py)) > r * 0.68f - line * 1.4f;  // square
                else {
                    // triangle: three edges of an upright triangle
                    const float top = -r * 0.62f, bottom = r * 0.5f, half = r * 0.7f;
                    if (py >= top - line && py <= bottom + line) {
                        const float k = (py - top) / (bottom - top), edge_x = k * half;
                        on = (std::fabs(std::fabs(px) - edge_x) < line * 1.3f && py <= bottom) || (std::fabs(py - bottom) < line && std::fabs(px) <= half);
                    }
                }
                if (on && x + i >= 0 && y + j >= 0 && x + i < p.width && y + j < p.height) p.rgba[static_cast<std::size_t>(y + j) * p.width + x + i] = color;
            }
    }
    void text(int x, int y, int s, const std::string &line, std::uint32_t color) {
        if (g_skin >= 2 && g_font.ok) {
            game_text(p, x, y, s, line, color);
            return;
        }
        for (unsigned char c : line) {
            const char *glyph = kFont[(c >= 32 && c <= 126 ? c : '?') - 32];
            for (int row = 0; row < 8; ++row)
                for (int col = 0; col < 5; ++col)
                    if (glyph[row * 6 + col] == '#') fill(x + col * s, y + row * s, s, s, color);
            x += 6 * s;
        }
    }
};

}  // namespace

bool load_game_font(const std::string &path) {
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char magic[4] = {};
    std::uint32_t w = 0, h = 0;
    bool good = std::fread(magic, 1, 4, f) == 4 && std::memcmp(magic, "RDF1", 4) == 0 && std::fread(&w, 4, 1, f) == 1 && std::fread(&h, 4, 1, f) == 1 && w >= 384 &&
                h >= 288 && w <= 4096 && h <= 4096;
    if (good) {
        g_font.a.resize(static_cast<std::size_t>(w) * h);
        good = std::fread(g_font.a.data(), 1, g_font.a.size(), f) == g_font.a.size();
    }
    std::fclose(f);
    if (!good) return false;
    g_font.w = static_cast<int>(w);
    g_font.h = static_cast<int>(h);
    for (int c = 0; c < 95; ++c) {
        const int cx = (c % 16) * 24, cy = (2 + c / 16) * 24;
        int lo = 24, hi = -1;
        for (int y = 0; y < 24; ++y)
            for (int x = 0; x < 24; ++x)
                if (g_font.a[static_cast<std::size_t>(cy + y) * w + cx + x] > 40) lo = std::min(lo, x), hi = std::max(hi, x);
        if (hi < lo) lo = 0, hi = 5;   // the space
        g_font.x0[c] = lo;
        g_font.x1[c] = hi;
    }
    g_font.ok = true;
    return true;
}

bool game_font_loaded() { return g_font.ok; }

void set_skin(int skin) {
    g_skin = skin >= 1 && skin <= 3 ? skin : 0;
    if (g_skin == 3) {
        // v0.10.35: the game's pause box: a dark see-through box with a light frame, the title in cyan, the lines grey and the chosen
        // one white with a red arrow before it (Canvas::bar), in the game's font
        kPanel = rgba(30, 30, 30, 220);    kFrame = rgba(214, 214, 214, 255); kTitle = rgba(36, 214, 224, 255);
        kText = rgba(158, 158, 158, 255);  kBar = rgba(30, 30, 30, 220);      kBarText = rgba(252, 252, 252, 255);
        kDim = rgba(104, 104, 104, 255);   kBarDim = rgba(210, 210, 210, 255); kTape1 = rgba(30, 30, 30, 220);
        kTape2 = rgba(30, 30, 30, 220);    kAlarm = rgba(206, 32, 28, 255);
    } else if (g_skin == 2) {
        // Raw Danger's Options screen: navy, thin pale-blue lines, white words, a steel-blue bar on the chosen line
        kPanel = rgba(10, 22, 44, 240);    kFrame = rgba(150, 178, 214, 255); kTitle = rgba(236, 242, 252, 255);
        kText = rgba(214, 226, 244, 255);  kBar = rgba(52, 104, 162, 245);   kBarText = rgba(255, 255, 255, 255);
        kDim = rgba(112, 134, 168, 255);   kBarDim = rgba(190, 212, 240, 255); kTape1 = rgba(56, 100, 150, 255);
        kTape2 = rgba(16, 34, 60, 255);    kAlarm = rgba(110, 190, 240, 255);
    } else if (g_skin == 1) {
        // the launcher's Japanese skin (Theme in launcher\Launcher.cs): white-blue paper, navy text, blue bars and tape
        kPanel = rgba(246, 250, 254, 248); kFrame = rgba(150, 184, 226, 255); kTitle = rgba(18, 86, 196, 255);
        kText = rgba(14, 30, 64, 255);     kBar = rgba(18, 86, 196, 250);    kBarText = rgba(255, 255, 255, 255);
        kDim = rgba(84, 108, 146, 255);    kBarDim = rgba(196, 216, 244, 255); kTape1 = rgba(40, 110, 214, 255);
        kTape2 = rgba(236, 244, 253, 255); kAlarm = rgba(0, 160, 230, 255);
    } else {
        kPanel = rgba(14, 13, 10, 226);   kFrame = rgba(120, 104, 40, 255); kTitle = rgba(255, 206, 0, 255);
        kText = rgba(236, 232, 220, 255); kBar = rgba(255, 206, 0, 250);    kBarText = rgba(16, 14, 8, 255);
        kDim = rgba(150, 144, 128, 255);  kBarDim = rgba(92, 70, 0, 255);   kTape1 = rgba(255, 206, 0, 255);
        kTape2 = rgba(18, 16, 10, 255);   kAlarm = rgba(214, 40, 30, 255);
    }
}

int skin() { return g_skin; }

namespace {
int g_popup = 1, g_menu_size = 1;
// a pop-up's size: its own size for the window (s, font pixels), times 3/4, 1, 3/2 or 2
int popup_scale(int s) {
    static const int kTimes4[] = {3, 4, 6, 8};
    return std::max(1, (s * kTimes4[std::clamp(g_popup, 0, 3)] + 2) / 4);
}
// v0.10.69 (a recording: "make the F1 gui larger on screen, add a option for it, right now it's tiny"): how many window pixels a font pixel
// of the menu's panels is. Normal: what fits in 80 % of the window's height; large: in nearly all of it; huge: one more, and the lists show
// fewer lines at a time. `shown`: lines shown of `rows` (at least 6), each row_h font pixels, over rest_h of everything else
int panel_scale(int window_width, int window_height, int units_w, int rest_h, int row_h, int rows, int &shown) {
    const int tall = g_menu_size == 0 ? window_height * 4 / 5 : window_height * 97 / 100, wide = g_menu_size == 0 ? window_width * 23 / 25 : window_width * 97 / 100;
    // (a list longer than 20 lines scrolls: v0.10.68's Picture tab, 26 lines, had pushed every tab down to the smallest letters)
    int s = std::clamp(std::min(tall / (rest_h + std::min(rows, 20) * row_h), wide / units_w), 1, 8);
    shown = std::clamp((tall / s - rest_h) / row_h, 1, rows);
    if (g_menu_size == 0) return s;
    // large takes a step up when at least two thirds of the lines still show at once; huge up to two steps, down to six lines
    const int least = std::min(rows, g_menu_size == 2 ? 6 : rows - rows / 3);
    for (int up = g_menu_size == 2 ? 2 : 1; up > 0; --up) {
        const int more = std::min(s + up, 8), fits = (tall / more - rest_h) / row_h;
        if (more > s && more * units_w <= wide && fits >= least) { shown = std::min(rows, fits); return more; }
    }
    return s;
}
}  // namespace
void set_menu_size(int size) { g_menu_size = std::clamp(size, 0, 2); }
void set_popup_size(int size) { g_popup = std::clamp(size, 0, 3); }
int popup_size() { return g_popup; }

namespace {

// v0.10.33: what the highlighted Settings row does, on the line under the list (the labels stay short so their values show)
const char *entry_hint(Command c) {
    switch (c) {
    case Command::scale: return "How sharp the 3D picture is drawn (from the next start)";
    case Command::frame_generation: return "Adds pictures between the game's own, for smoother motion";
    case Command::fps_limit: return "The most pictures a second with frame generation on";
    case Command::menu_game_runs: return "The game goes on while this menu is open";
    case Command::pause_unfocused: return "The game waits while another window is in front";
    case Command::menu_size: return "How big this menu is on the screen";
    case Command::water_drips: return "The drops that fall off wet people: clear drops, the game's, or none";
    case Command::deband: return "Smooths the bands of slow fades of light, on dark walls and skies";
    case Command::lamp_shadows: return "People and things throw shadows in the light of flashlights, lanterns and headlights";
    case Command::map_dirt: return "Never: he cleans it himself. Take the map out with dry clothes and he wipes it with his sleeve";
    case Command::drip_size: return "How wide the drops off wet people are";
    case Command::drip_length: return "How long the drops off wet people are";
    case Command::drip_light: return "How bright the drops off wet people are";
    case Command::drip_amount: return "How many drops fall off wet people";
    case Command::wheel_click: return "A click of the wheel puts the camera's zoom back";
    case Command::popup_size: return "The size of achievements, notes and key hints";
    case Command::look: return "How the picture is enlarged to the window (F2)";
    case Command::sharp_2d: return "How the game's texts and 2D art are smoothed";
    case Command::game_blur: return "The game's original glow, tint and haze";
    case Command::filter_pass: return "One GPU pass is fast; the game's own draws are slow, to compare";
    case Command::ambient_occlusion: return "Soft shading in corners and under things (high: finer, costs more)";
    case Command::bloom: return "Bright lights glow into what is around them";
    case Command::depth_of_field: return "What is near and far goes soft; what the camera looks at stays sharp";
    case Command::motion_blur: return "The picture smears as the camera turns";
    case Command::colour_grade: return "A film look over the whole picture";
    case Command::contact_shadows: return "Small shadows where feet touch the ground";
    case Command::hero_shadow: return "Improved: the game's shadows with soft edges. The game's: stair-stepped, as on the PS2";
    case Command::fog: return "The game's haze in the distance: full, light or off";
    case Command::wet_look: return "Clothes darken as they get soaked";
    case Command::car_windows: return "Clear: see the people in the taxi. PS2: dark glass";
    case Command::drive_view: return "Drive from behind the car or from the driver's seat (X / L3 switches)";
    case Command::wet_sheen: return "Soaked clothes shine in the light";
    case Command::steady_speed: return "Lowers the resolution one step while the graphics card cannot keep up";
    case Command::rain_look: return "Improved: finer, denser rain with rings on the ground. The game's: the original streaks";
    case Command::hand_light: return "Soft: a natural beam. The game's: the original flat patch of light";
    case Command::crowd_cards: return "The flat people far away: standing upright, or always facing the camera";
    case Command::anim_layers: return "Breathing, shivering, leaning, glances, and the sway of clothes and hair";
    case Command::black_bars: return "How dark the black bars in cutscenes are";
    case Command::lens_rain: return "Drops and snow on the screen while he is out in them: how much";
    case Command::lens_splash: return "Water, steam, dust, snow and fire close by reach the camera too";
    case Command::ui_weather: return "The map's paper gets wet, snow settles on it and the compass, a fire dries them";
    case Command::lens_size: return "The size of the drops on the camera";
    case Command::reverb: return "Room: the echo of the place he is in. The game's: the original. Or none";
    case Command::sound_quality: return "High: clearer voices. Original: as on the PS2";
    case Command::sound_space: return "Wide: for speakers. Headphones: the sound comes from around you";
    case Command::subtitles: return "The language of the spoken lines' text (Japanese comes with the Enhanced Edition)";
    case Command::ai_voices: return "Voices for the lines the game leaves silent (from the launcher, Enhanced Edition)";
    case Command::field_of_view: return "How wide the camera sees, in degrees";
    case Command::first_person_fov: return "How wide the view is while looking around (Triangle / right mouse)";
    case Command::first_person_toggle: return "Hold: the view lasts while the key is down. Press: one press in, one press out";
    case Command::first_person_walk: return "He walks as always and you see through his eyes. Off: he stands still, as on the PS2";
    case Command::camera_tilt: return "How far the camera tilts up and down";
    case Command::first_person_body: return "See his body and legs when looking down";
    case Command::free_camera: return "On: the game's fixed shots. Off: your own camera everywhere";
    case Command::camera_orbit: return "Orbit: the camera circles him. PS2: it tilts up and down";
    case Command::head_follow: return "His head turns to where you look";
    case Command::mouse_look: return "The mouse turns the camera";
    case Command::mouse_wheel: return "What the wheel changes: his pace, the camera's distance or the field of view";
    case Command::boat_steer: return "Hold: W keeps rowing, A / D turn, S backs up. PS2: one press of Cross is one stroke";
    case Command::drive_steer: return "Car: W drives ahead, A / D turn. Camera: the stick points where to go, as on the PS2";
    case Command::drive_back: return "On: S brakes, then backs up. Off: it turns the car round, as on the PS2";
    case Command::keys_on_screen: return "A list of your keys at the left (F10)";
    case Command::key_prompts: return "The game's texts name your keys instead of PlayStation buttons";
    default: return "";
    }
}

std::string entry_text(Command c, const Values &v, bool quit_armed) {
    switch (c) {
    case Command::resume: return "Resume";
    case Command::save: return "Quick save";
    case Command::load: return "Quick load";
    case Command::recomp: return "Game options";
    case Command::graphics: return "Settings";
    case Command::window_size: return "Window size:  < " + (v.window_size.empty() ? std::string("?") : v.window_size) + " >";
    case Command::game_blur:
        if (v.game_blur < 0) return "PS2 picture filter: as built";
        return std::string("PS2 picture filter:  < ") + (v.game_blur ? "on" : "off") + " >";
    case Command::mouse_look:
        if (v.mouse_look < 0) return "Mouse look: not in this game";
        return std::string("Mouse look:  < ") + (v.mouse_look ? "on" : "off") + " >";
    case Command::free_camera:
        if (v.free_camera < 0) return "Fixed cameras: not in this game";
        return std::string("Fixed cameras:  < ") + (v.free_camera ? "off" : "on") + " >";
    case Command::anim_layers:
        if (v.anim_layers < 0) return "Body language: not in this game";
        return std::string("Body language:  < ") + (v.anim_layers ? "on" : "off") + " >";
    case Command::wet_look: return std::string("Wet clothes:  < ") + (v.wet_look ? "on" : "off") + " >";
    case Command::head_follow:
        if (v.head_follow < 0) return "Head follows camera: not in this game";
        return std::string("Head follows camera:  < ") + (v.head_follow ? "on" : "off") + " >";
    case Command::camera_orbit:
        if (v.camera_orbit < 0) return "Camera up / down: not in this game";
        return std::string("Camera up / down:  < ") + (v.camera_orbit ? "orbit" : "PS2") + " >";
    case Command::mouse_speed: {
        char text[64];
        std::snprintf(text, sizeof text, "Mouse speed:  < %.1f >", v.mouse_speed);
        return text;
    }
    case Command::mouse_invert_x: return std::string("Mouse left / right:  < ") + (v.mouse_invert_x ? "inverted" : "normal") + " >";
    case Command::mouse_invert: return std::string("Mouse up / down:  < ") + (v.mouse_invert_y ? "inverted" : "normal") + " >";
    case Command::mouse_wheel: return std::string("Mouse wheel:  < ") + (v.mouse_wheel == 1 ? "camera zoom" : v.mouse_wheel == 2 ? "field of view" : "walk / run") + " >";
    case Command::key_prompts:
        if (v.key_prompts < 0) return "Your keys in texts: PlayStation";
        return std::string("Your keys in texts:  < ") + (v.key_prompts ? "on" : "off") + " >";
    case Command::sharpen: {
        static const char *const kLevels[] = {"off", "low", "medium", "high"};
        return std::string("Sharpen:  < ") + kLevels[std::clamp(v.sharpen, 0, 3)] + " >";
    }
    case Command::black_bars: return "Cutscene black bars:  < " + (v.black_bars <= 0 ? std::string("removed") : std::to_string(v.black_bars) + " % opaque") + " >";
    case Command::reverb: return std::string("Reverb:  < ") + (v.reverb == 2 ? "room" : v.reverb ? "the game's" : "off") + " >";
    case Command::ai_voices:
        if (v.ai_voices < 0) return "Extra voices: not installed";
        return std::string("Extra voices:  < ") + (v.ai_voices ? "on" : "off") + " >";
    case Command::subtitles:
        if (v.subtitles < 0) return "Subtitles: English";
        return std::string("Subtitles:  < ") + (v.subtitles ? "Japanese" : "English") + " >";
    case Command::widescreen: return v.widescreen < 0 ? "Widescreen: not in this game" : std::string("Widescreen 16:9:  < ") + (v.widescreen ? "on" : "off") + " >";
    case Command::field_of_view:
        return std::string("Field of view:  < ") + (v.field_of_view <= 0 ? std::string("game's (") + std::to_string(v.game_fov) + ")" : std::to_string(v.field_of_view) + " degrees") + " >";
    case Command::ambient_occlusion: {
        static const char *const kLevels[] = {"off", "light", "strong", "high"};
        return std::string("Ambient occlusion:  < ") + kLevels[std::clamp(v.ambient_occlusion, 0, 3)] + " >";
    }
    case Command::bloom: return std::string("Bloom:  < ") + keymap::post_effect_value(0, v.post[0]) + " >";
    case Command::depth_of_field: return std::string("Depth of field:  < ") + (v.post[1] == 1 ? "in scenes" : keymap::post_effect_value(1, v.post[1])) + " >";
    case Command::motion_blur: return std::string("Motion blur:  < ") + keymap::post_effect_value(2, v.post[2]) + " >";
    case Command::colour_grade: return std::string("Colour grade:  < ") + (v.post[3] == 4 ? "bleach bypass" : keymap::post_effect_value(3, v.post[3])) + " >";
    case Command::contact_shadows: return std::string("Contact shadows:  < ") + keymap::post_effect_value(4, v.post[4]) + " >";
    case Command::hero_shadow: return std::string("Characters' shadows:  < ") + (v.post[5] == 0 ? "the game's" : keymap::post_effect_value(5, v.post[5])) + " >";
    case Command::filter_pass: return std::string("  drawn:  < ") + (v.filter_pass ? "one GPU pass" : "the game's draws (slow)") + " >";
    case Command::menu_size: return std::string("Size of this menu:  < ") + (v.menu_size == 0 ? "normal" : v.menu_size == 2 ? "huge" : "large") + " >";
    case Command::wheel_click: return std::string("Click of the wheel:  < ") + (v.wheel_click ? "resets the zoom" : "nothing") + " >";
    case Command::water_drips:
        if (v.water_drips < 0) return "Water dripping off people: not in this game";
        return std::string("Water dripping off people:  < ") + (v.water_drips == 2 ? "off" : v.water_drips ? "improved" : "the game's") + " >";
    case Command::deband: return std::string("Smooth light bands:  < ") + (v.deband == 2 ? "strong" : v.deband ? "on" : "off") + " >";   // v0.10.72
    case Command::lamp_shadows:
        if (v.lamp_shadows < 0) return "Shadows from lamps: not in this game";
        return std::string("Shadows from lamps:  < ") + (v.lamp_shadows ? "on" : "off") + " >";
    case Command::map_dirt: {
        static const char *const kPace[] = {"never", "slowly", "sooner", "quickly"};
        return std::string("The map cleans itself:  < ") + kPace[std::clamp(v.map_dirt, 0, 3)] + " >";
    }
    case Command::drip_size: case Command::drip_length: case Command::drip_light: case Command::drip_amount: {   // v0.10.71
        static const char *const kNames[] = {"Drop size", "Drop length", "Drop brightness", "Number of drops"};
        const int i = static_cast<int>(c) - static_cast<int>(Command::drip_size);
        if (v.water_drips < 0 || v.water_drips == 2) return std::string("   ") + kNames[i] + ": no drops";
        return std::string("   ") + kNames[i] + ":  < " + std::to_string(v.drip_tune[i]) + " % >";
    }
    case Command::popup_size: {
        static const char *const kSizes[] = {"small", "normal", "large", "huge"};
        return std::string("Pop-up size:  < ") + kSizes[std::clamp(v.popup_size, 0, 3)] + " >";
    }
    case Command::keys_on_screen: return std::string("Keys on screen:  < ") + (v.keys_on_screen ? "on" : "off") + " >";
    case Command::menu_game_runs: return std::string("Game runs behind this menu:  < ") + (v.menu_game_runs ? "on" : "off") + " >";
    case Command::pause_unfocused: return std::string("Pause in background:  < ") + (v.pause_unfocused ? "on" : "off") + " >";
    case Command::master_volume: {
        const int pct = std::clamp(v.master_volume, 0, 100);
        return "Master volume:  < " + (pct == 0 ? std::string("muted") : std::to_string(pct) + "%") + " >  " + std::string(static_cast<std::size_t>(pct / 10), '|') +
               std::string(static_cast<std::size_t>(10 - pct / 10), '.');
    }
    case Command::first_person_fov:   // v0.10.33
        if (v.first_person_fov < 0) return "First-person field of view: not in this game";
        return "First-person field of view:  < " + (v.first_person_fov == 0 ? "game's (" + std::to_string(v.game_fov) + ")" : std::to_string(v.first_person_fov) + " degrees") + " >";
    case Command::first_person_toggle:   // v0.10.74
        if (v.first_person_toggle < 0) return "First person: not in this game";
        return std::string("First person:  < ") + (v.first_person_toggle ? "press" : "hold") + " >";
    case Command::first_person_walk:
        if (v.first_person_walk < 0) return "Walk in first person: not in this game";
        return std::string("Walk in first person:  < ") + (v.first_person_walk ? "on" : "off") + " >";
    case Command::camera_tilt:
        if (v.camera_tilt < 0) return "Camera tilt: as built";
        return std::string("Camera tilt:  < ") + (v.camera_tilt ? "wide" : "PS2") + " >";
    case Command::first_person_body:
        if (v.first_person_body < 0) return "Body in first person: not in this game";
        return std::string("Body in first person:  < ") + (v.first_person_body ? "on" : "off") + " >";
    case Command::boat_steer:
        if (v.boat_steer < 0) return "Rowing: not in this game";
        return std::string("Rowing:  < ") + (v.boat_steer ? "hold" : "PS2") + " >";
    case Command::drive_steer:
        if (v.drive_steer < 0) return "Car steering: not in this game";
        return std::string("Car steering:  < ") + (v.drive_steer ? "car" : "camera (PS2)") + " >";
    case Command::drive_back:
        if (v.drive_back < 0) return "Stick back reverses the car: not in this game";
        return std::string("Stick back reverses the car:  < ") + (v.drive_back ? "on" : "off") + " >";
    case Command::fog:
        if (v.fog < 0) return "Distance fog: not in this game";
        return std::string("Distance fog:  < ") + (v.fog == 2 ? "off" : v.fog == 1 ? "light" : "as made") + " >";
    case Command::steady_speed:
        return std::string("Keep full speed:  < ") + (v.steady_speed ? "on" : "off") + " >" + (v.steady_speed && v.steady_scale ? "  (" + std::to_string(v.steady_scale) + "x now)" : "");
    case Command::rain_look:
        if (v.rain_look < 0) return "Rain: not in this game";
        return std::string("Rain:  < ") + (v.rain_look ? "improved" : "the game's") + " >";
    case Command::hand_light:
        if (v.hand_light < 0) return "Flashlight and lanterns: not in this game";
        return std::string("Flashlight and lanterns:  < ") + (v.hand_light ? "soft" : "the game's") + " >";
    case Command::crowd_cards:
        if (v.crowd_cards < 0) return "Distant crowd: not in this game";
        return std::string("Distant crowd:  < ") + (v.crowd_cards ? "upright" : "face the camera") + " >";
    case Command::car_windows:
        if (v.car_windows < 0) return "Car windows: not in this game";
        return std::string("Car windows:  < ") + (v.car_windows ? "clear" : "PS2") + " >";
    case Command::drive_view:
        if (v.drive_view < 0) return "Driving view: not in this game";
        return std::string("Driving view:  < ") + (v.drive_view ? "driver's seat" : "outside") + " >";
    case Command::wet_sheen:
        if (v.wet_sheen < 0) return "Wet shine: not in this game";
        return std::string("Wet shine:  < ") + (v.wet_sheen ? "on" : "off") + " >";
    case Command::sound_quality: return std::string("Sound quality:  < ") + (v.sound_quality ? "high" : "original") + " >";
    case Command::sound_space: return std::string("3D sound:  < ") + (v.sound_space == 2 ? "headphones" : v.sound_space == 1 ? "wide (speakers)" : "off") + " >";
    case Command::back: return "Back";
    case Command::achievements: return "Achievements";
    case Command::look: return "Upscale filter:  < " + (v.filter.empty() ? v.look : v.filter) + " >";
    case Command::antialias: {
        static const char *const kAa[] = {"off", "smooth edges", "SMAA low", "SMAA medium", "SMAA high", "SMAA ultra", "FXAA", "supersampling", "temporal"};
        return std::string("Anti-aliasing:  < ") + kAa[std::clamp(v.antialias, 0, 8)] + " >";
    }
    case Command::integer_scale: return std::string("Integer scaling:  < ") + (v.integer_scale ? "on" : "off") + " >";
    case Command::menu_skin: return std::string("Menu style:  < ") + (v.menu_skin == 3 ? "the game's pause box" : v.menu_skin == 2 ? "the game's Options screen" : v.menu_skin == 1 ? "Japanese (blue on white)" : "hazard (yellow on black)") + " >";
    case Command::ui_weather:
        return std::string("Weather on map and HUD:  < ") + (v.ui_weather ? "on" : "off") + " >";
    case Command::lens_splash:
        return std::string("Splashes on the camera:  < ") + (v.lens_splash ? "on" : "off") + " >";
    case Command::lens_size:
        return std::string("Drops on the camera, size:  < ") + keymap::lens_size_word(v.lens_size) + " >";
    case Command::lens_rain:
        return std::string("Rain on the camera:  < ") + keymap::lens_rain_word(v.lens_rain) + " >" + (v.lens_rain && !v.lens_rain_known ? "  (also on menus)" : "");
    case Command::scale: {
        // the inner resolution: the console's 640 x 448 times 1 to 8, or auto (the one at least as tall as the screen)
        const auto name = [](int n) {
            if (n == 9) return std::string("auto");
            return std::to_string(640 * n) + " x " + std::to_string(448 * n) + " (" + std::to_string(n) + "x)";
        };
        if (v.scale_locked) return "Resolution: " + name(v.scale_now) + " (set by PS2_SCALE)";
        return "Resolution:  < " + name(v.scale_next) + " >" + (v.scale_max < 8 ? "  (up to " + std::to_string(v.scale_max) + "x here)" : std::string());
    }
    case Command::frame_generation: {
        static const char *const kNames[] = {"off", "smooth", "predict", "follow"};
        return std::string("Frame generation:  < ") + kNames[std::clamp(v.frame_generation, 0, 3)] + " >  (pictures between the game's steps)";
    }
    case Command::fps_limit: {
        const std::string n = v.fps_limit <= 0 ? std::string("no limit") : v.fps_limit == 60 ? std::string("60 (the console's)") : std::to_string(v.fps_limit);
        return "Frame rate limit:  < " + n + " >" + (v.frame_generation ? std::string() : std::string("  (with frame generation)"));
    }
    case Command::graphics_api: {
        static const char *const kNames[] = {"auto", "Vulkan", "Direct3D 12"};
        const std::string now = v.graphics_api_now.empty() || v.graphics_api_now == "none" ? std::string() : "  (now " + v.graphics_api_now + ")";
        return std::string("Graphics API:  < ") + kNames[std::clamp(v.graphics_api, 0, 2)] + " >" + now;
    }
    case Command::sharp_2d: {
        static const char *const kNames[] = {"soft", "sharp", "sharpest"};
        const auto name = [](int n) { return kNames[n >= 0 && n <= 2 ? n : 1]; };
        if (v.sharp_locked) return std::string("Text and menu filter: ") + name(v.sharp_now) + " (set by PS2_SHARP_2D)";
        return std::string("Text and menu filter:  < ") + name(v.sharp_next) + " >";
    }
    case Command::fullscreen: return std::string("Full screen:  < ") + (v.fullscreen ? "on" : "off") + " >";
    case Command::keys: return "Key card (all keys at a glance)";
    case Command::change_keys: return "Change keys and controller buttons";
    case Command::quit: return quit_armed ? "Quit to desktop?  Enter / Cross again" : "Quit to desktop";
    case Command::language:
        if (v.language_other.empty())
            return "Language: " + (v.language_now.empty() ? std::string("this version only") : v.language_now) +
                   (v.language_now == "English" ? "  (Japanese: add the JP disc in the launcher)" : v.language_now == "Japanese" ? "  (English: add the US disc in the launcher)" : "");
        return quit_armed ? "Restart in " + v.language_other + "?  Save in the game first.  Enter / Cross again"
                          : "Language: " + v.language_now + "  > play in " + v.language_other + " (restarts, saves carried over)";
    case Command::overscan: {   // (upstream: the CRT margins trimmed so the picture fills the window)
        static const char *const kCrop[] = {"off", "3%", "5%", "7%", "10%"};
        return std::string("Overscan crop:  < ") + kCrop[v.overscan >= 0 && v.overscan <= 4 ? v.overscan : 0] + " >";
    }
    default: return "";
    }
}

// Settings' tab row: each name in a box, the current one filled; xs gets each tab's left edge and, last, the right end of the row
void tabs_row(Canvas &c, int x, int y, int s, int current, int *xs) {
    for (int i = 0; i < Menu::kTabs; ++i) {
        const std::string name = kTabNames[i];
        const int w = (static_cast<int>(name.size()) + 2) * 6 * s;
        xs[i] = x;
        if (i == current) c.bar(x, y, w, 12 * s, kBar);
        else {
            c.fill(x, y + 11 * s, w, std::max(1, s / 2), kFrame);
        }
        c.text(x + 6 * s, y + 2 * s, s, name, i == current ? kBarText : kDim);
        x += w + 2 * s;
    }
    xs[Menu::kTabs] = x;
}

}  // namespace

std::vector<Menu::Line> Menu::lines(const Values &v) const {
    std::vector<Line> out;
    const auto recomp = [&](const char *back_text) {
        for (const Values::RecompRow &r : v.recomp_rows) {
            std::string state = r.state;
            // "<  on  >" -> "< on >": the box's lines are narrow
            std::string squeezed;
            for (char ch : state)
                if (!(ch == ' ' && !squeezed.empty() && squeezed.back() == ' ')) squeezed += ch;
            if (r.heading) { out.push_back({"- " + r.label + " -", v.recomp_note}); continue; }
            // (v0.10.59, a note: "the now button on the GUI does nothing": its answer went to the note, and the box showed the
            // description over it; a fresh answer is shown for a few seconds first)
            out.push_back({r.label + (squeezed.empty() ? "" : "   " + squeezed), r.detail.empty() || v.recomp_note_fresh ? v.recomp_note : r.detail});
        }
        out.push_back({back_text, "Back to the page before"});
    };
    switch (page_) {
    case Page::graphics:
        if (tab_ >= kGameTab) recomp("Back");
        else
            for (int i = 0; i < kTabLists[tab_].n; ++i) {
                const Command c = kTabLists[tab_].commands[i];
                const char *hint = entry_hint(c);
                out.push_back({entry_text(c, v, quit_armed_), hint ? hint : ""});
            }
        if (flows() && !out.empty()) out.back() = {std::string("NEXT PAGE: ") + kTabNames[(tab_ + 1) % kDebugTab], "Cross or Down: next page (also L1 / R1, Tab)"};
        break;
    case Page::recomp:
    case Page::achievements: recomp("Back"); break;
    case Page::keys:
        for (const Values::KeyRow &k : v.key_rows) out.push_back({k.label + ":   " + k.keys, capturing_ ? "Press the new key (Esc: none)" : "Cross or Enter: change this button"});
        out.push_back({defaults_armed_ ? "Put back the default keys (again to confirm)" : "Put back the default keys", "Every button as it was"});
        out.push_back({"Back", "Back to the page before"});
        break;
    case Page::main:
        for (int i = 0; i < kEntries; ++i) {
            const char *hint = entry_hint(kCommands[i]);
            out.push_back({entry_text(kCommands[i], v, quit_armed_), hint ? hint : ""});
        }
        break;
    }
    return out;
}

std::string Menu::title() const {
    switch (page_) {
    case Page::graphics:
        if (flows()) return std::string("SETTINGS  < ") + kTabNames[tab_] + " " + std::to_string(tab_ + 1) + " of " + std::to_string(kDebugTab) + " >";
        return std::string("SETTINGS  ") + kTabNames[tab_];
    case Page::keys: return "CONTROLS";
    case Page::achievements: return "ACHIEVEMENTS";
    case Page::recomp: return "GAME";
    case Page::main: return "SETTINGS";
    }
    return "SETTINGS";
}

bool Menu::click_tab(int x, int y) {
    if (page_ != Page::graphics || tab_h_ <= 0 || y < tab_y_ || y >= tab_y_ + tab_h_) return false;
    for (int i = 0; i < kTabs; ++i)
        if (x >= tab_x_[i] && x < tab_x_[i + 1]) {
            if (i != tab_) { tab_ = i; selected_ = 0; top_ = 0; }
            return true;
        }
    return false;
}

int Menu::count() const {
    if (page_ == Page::graphics) return tab_ >= kGameTab ? recomp_rows_ + 1 : kTabLists[tab_].n;
    return page_ == Page::keys ? key_rows_ + 2 : page_ == Page::recomp || page_ == Page::achievements ? recomp_rows_ + 1 : kEntries;
}

void Menu::tab(int delta) {
    if (page_ != Page::graphics) return;
    tab_ = (tab_ + delta % kTabs + kTabs) % kTabs;
    selected_ = 0;
    top_ = 0;
    quit_armed_ = false;
}

// v0.10.64: the box's pages as one list: the page after (its first line) or before (its last)
void Menu::turn_page(int delta) {
    tab_ = (tab_ + delta + kDebugTab) % kDebugTab;
    quit_armed_ = false, top_ = 0;
    selected_ = delta > 0 ? 0 : tab_ >= kGameTab ? 0 : kTabLists[tab_].n - 1;
    to_last_ = delta < 0 && tab_ >= kGameTab;   // (the Game page's lines are counted by the window at its next painting)
}

void Menu::fit() {
    const int shown = std::min(key_rows_, kVisibleRows);
    if (selected_ < key_rows_) {
        if (selected_ < top_) top_ = selected_;
        if (selected_ >= top_ + shown) top_ = selected_ - shown + 1;
    }
    top_ = std::clamp(top_, 0, std::max(0, key_rows_ - shown));
}

bool Menu::back() {
    if (page_ == Page::main) return false;
    if (native_ && page_ == Page::graphics) return false;   // opened from the game's Options screen: back to the game
    if (native_ && page_ == Page::keys && !keys_from_settings_) return false;   // (v0.10.28: its "Keys and controller" line)
    if (page_ == Page::keys && keys_from_settings_) {
        // back to Settings > Controls, on Change keys
        keys_from_settings_ = false;
        page_ = Page::graphics;
        tab_ = 4;   // (v0.10.64: 3 is the Camera page since v0.10.33)
        selected_ = 0;
        capturing_ = false;
        defaults_armed_ = false;
        return true;
    }
    page_ = Page::main;
    selected_ = main_selected_;
    capturing_ = false;
    defaults_armed_ = false;
    return true;
}

void Menu::open() {
    open_ = true;
    native_ = false;
    flow_ = to_last_ = false;
    quit_armed_ = false;
    page_ = Page::main;
    capturing_ = false;
    defaults_armed_ = false;
    top_ = 0;
    selected_ = 0;  // always starts on Resume, so a second press of the key that opened it gives the game back
}

void Menu::move(int delta) {
    quit_armed_ = false;
    defaults_armed_ = false;
    const int n = count();
    if (flows() && (selected_ + delta < 0 || selected_ + delta >= n)) {   // v0.10.64: past the page's end: the next one
        turn_page(delta > 0 ? 1 : -1);
        return;
    }
    selected_ = (selected_ + delta % n + n) % n;
    // v0.10.57: a group's title on Settings > Debug is passed over, the way the cursor went
    if (on_recomp_page() && delta != 0)
        for (int guard = 0; guard < n && selected_ < static_cast<int>(heading_.size()) && heading_[static_cast<std::size_t>(selected_)]; ++guard)
            selected_ = (selected_ + (delta > 0 ? 1 : -1) + n) % n;
    if (page_ == Page::keys) fit();
}

void Menu::set_recomp_headings(std::vector<char> headings) {
    heading_ = std::move(headings);
    if (!on_recomp_page()) return;
    for (int guard = 0; guard < static_cast<int>(heading_.size()) && selected_ < static_cast<int>(heading_.size()) && heading_[static_cast<std::size_t>(selected_)]; ++guard)
        ++selected_;
}

Command Menu::choose() {
    if (page_ == Page::recomp) {
        if (selected_ < recomp_rows_) return Command::recomp_toggle;
        back();
        return Command::none;
    }
    if (page_ == Page::achievements) {
        if (selected_ < recomp_rows_) return Command::achievement_toggle;
        back();
        return Command::none;
    }
    if (page_ == Page::keys) {
        if (selected_ < key_rows_) {
            capturing_ = true;
            return Command::key_edit;
        }
        if (selected_ == key_rows_) {
            if (!defaults_armed_) {
                defaults_armed_ = true;  // asks once
                return Command::none;
            }
            defaults_armed_ = false;
            return Command::key_defaults;
        }
        back();
        return Command::none;
    }
    if (page_ == Page::graphics) {
        if (flows() && selected_ == count() - 1) {
            turn_page(1);
            return Command::none;
        }
        if (tab_ >= kGameTab) {
            if (selected_ < recomp_rows_) return Command::recomp_toggle;
            back();
            return Command::none;
        }
        const Command g = kTabLists[tab_].commands[selected_];
        if (g == Command::back) { if (native_ && page_ == Page::graphics) return Command::resume; back(); return Command::none; }
        if (g == Command::change_keys) {
            keys_from_settings_ = true;
            page_ = Page::keys;
            selected_ = 0;
            top_ = 0;
            capturing_ = false;
            defaults_armed_ = false;
        }
        return g;
    }
    const Command c = kCommands[selected_];
    if (c == Command::graphics) {
        main_selected_ = selected_;
        page_ = Page::graphics;
        selected_ = 0;
        top_ = 0;
        return c;
    }
    if (c == Command::recomp) {
        main_selected_ = selected_;
        page_ = Page::recomp;
        selected_ = 0;
        return c;
    }
    if (c == Command::achievements) {
        main_selected_ = selected_;
        page_ = Page::achievements;
        selected_ = 0;
        top_ = 0;
        return c;
    }
    if (c == Command::change_keys) {
        main_selected_ = selected_;
        page_ = Page::keys;
        selected_ = 0;
        top_ = 0;
        capturing_ = false;
        defaults_armed_ = false;
        return c;
    }
    if (c != Command::quit && c != Command::language) return c;
    if (quit_armed_) return c;
    quit_armed_ = true;  // asks once
    return Command::none;
}

Command Menu::side() const {
    // rawdanger-recomp: the game's options (Settings > Game, the F3 page) change with left / right too
    if ((page_ == Page::recomp || (page_ == Page::graphics && tab_ >= kGameTab)) && selected_ < recomp_rows_) return Command::recomp_toggle;
    if (page_ != Page::graphics || tab_ >= kGameTab) return Command::none;
    const Command c = kTabLists[tab_].commands[selected_];
    return c == Command::look || c == Command::scale || c == Command::graphics_api || c == Command::frame_generation || c == Command::fps_limit || c == Command::sharp_2d || c == Command::fullscreen || c == Command::widescreen || c == Command::pause_unfocused || c == Command::menu_game_runs ||
                   c == Command::master_volume || c == Command::integer_scale || c == Command::overscan || c == Command::lens_rain || c == Command::lens_size || c == Command::lens_splash || c == Command::ui_weather || c == Command::antialias || c == Command::menu_skin ||
                   c == Command::window_size || c == Command::game_blur || c == Command::reverb || c == Command::ai_voices || c == Command::subtitles || c == Command::key_prompts || c == Command::mouse_look || c == Command::camera_orbit || c == Command::free_camera || c == Command::head_follow || c == Command::wet_look || c == Command::anim_layers || c == Command::black_bars || c == Command::sharpen ||
                   c == Command::mouse_speed || c == Command::mouse_invert || c == Command::mouse_invert_x || c == Command::mouse_wheel || c == Command::menu_size || c == Command::wheel_click || c == Command::water_drips || (c >= Command::deband && c <= Command::drip_amount) || c == Command::popup_size || c == Command::keys_on_screen || c == Command::filter_pass || c == Command::ambient_occlusion || c == Command::field_of_view ||
                   c == Command::drive_view || c == Command::car_windows || c == Command::first_person_toggle || c == Command::first_person_walk || c == Command::camera_tilt || c == Command::first_person_fov || c == Command::first_person_body || c == Command::drive_steer || c == Command::boat_steer || c == Command::drive_back || c == Command::fog || c == Command::wet_sheen || c == Command::rain_look || c == Command::steady_speed || c == Command::crowd_cards || c == Command::hand_light || c == Command::sound_quality || c == Command::sound_space ||
                   c == Command::bloom || c == Command::depth_of_field || c == Command::motion_blur || c == Command::colour_grade || c == Command::contact_shadows ||
                   c == Command::hero_shadow
               ? c : Command::none;
}

int Menu::click_step(int x) const {
    const int slot = selected_ - arrow_top_;
    if (slot < 0 || slot >= static_cast<int>(arrow_mid_.size()) || arrow_mid_[static_cast<std::size_t>(slot)] < 0) return 0;
    if (x < arrow_lo_[static_cast<std::size_t>(slot)] - entry_h_) return 0;   // on the name: the line is only chosen
    return x < arrow_mid_[static_cast<std::size_t>(slot)] ? -1 : 1;
}

bool Menu::select_at(int x, int y) {
    if (page_ == Page::graphics && tab_h_ > 0 && y >= tab_y_ && y < tab_y_ + tab_h_) {
        // a tab: hovering does nothing, the click (choose) is handled by click_tab
        return false;
    }
    if (page_ == Page::recomp || page_ == Page::achievements || (page_ == Page::graphics && tab_ >= kGameTab)) {
        const int shown = std::min(recomp_rows_, recomp_shown_);
        if (entry_h_ <= 0 || x < entry_x_ || x >= entry_x_ + entry_w_ || y < rows_y_ || y >= rows_y_ + (shown + 1) * entry_h_) return false;
        const int slot = (y - rows_y_) / entry_h_;
        selected_ = slot < shown ? top_ + slot : recomp_rows_;
        return true;
    }
    if (page_ == Page::keys) {
        if (capturing_ || entry_h_ <= 0 || x < entry_x_ || x >= entry_x_ + entry_w_) return false;
        int now = -1;
        if (y >= rows_y_ && y < rows_y_ + keys_shown_ * entry_h_) now = top_ + (y - rows_y_) / entry_h_;
        else if (y >= footer_y_ && y < footer_y_ + 2 * entry_h_) now = key_rows_ + (y - footer_y_) / entry_h_;
        if (now < 0) return false;
        if (now != selected_) defaults_armed_ = false;
        selected_ = now;
        return true;
    }
    if (entry_h_ <= 0 || x < entry_x_ || x >= entry_x_ + entry_w_ || y < entry_y_ || y >= entry_y_ + std::min(count(), list_shown_) * entry_h_) return false;
    const int now = (y - entry_y_) / entry_h_ + (page_ == Page::graphics ? top_ : 0);
    if (now != selected_) quit_armed_ = false;
    selected_ = now;
    return true;
}

void Menu::draw_keys(int window_width, int window_height, const Values &values, Picture &out) {
    static const std::string kTitleText = "Keys and controller buttons - the game waits", kHint = "Enter / Cross: change     Esc / Circle: back",
                             kFixed = "Not usable: F1 to F9, F11 (the program's), the Guide button",
                             kCapture = "Press a key, mouse or controller button... (Esc / Guide: cancel)";
    key_rows_ = static_cast<int>(values.key_rows.size());
    fit();
    const int n = key_rows_, shown = std::min(n, kVisibleRows);
    keys_shown_ = shown;
    const int pad = 8, bar_h = 12, bar_pad = 5, label_chars = 18, keys_chars = 30;
    const int units_w = 2 * pad + 2 * bar_pad + kKeysPageChars * 6;
    const int units_h = pad + 8 + 12 + shown * bar_h + 3 + 2 * bar_h + 11 + 12 + 12 + 8 + pad;
    int fits = shown;
    const int s = panel_scale(window_width, window_height, units_w, units_h - shown * bar_h, bar_h, shown, fits) - (fits < shown ? 1 : 0);   // (this list scrolls already)
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    const int frame = std::max(1, s / 2);
    c.fill(0, 0, out.width, frame, kFrame);
    c.fill(0, out.height - frame, out.width, frame, kFrame);
    c.fill(0, 0, frame, out.height, kFrame);
    c.fill(out.width - frame, 0, frame, out.height, kFrame);
    const auto fit_text = [](const std::string &t, std::size_t max) { return t.size() <= max ? t : t.substr(0, max - 3) + "..."; };
    const int text_x = (pad + bar_pad) * s, inner_w = out.width - 2 * pad * s;
    int y = pad * s;
    c.text(text_x, y, s, kTitleText, kTitle);
    if (n > shown) {
        const std::string where = std::to_string(top_ + 1) + "-" + std::to_string(top_ + shown) + " of " + std::to_string(n);
        c.text(out.width - text_x - static_cast<int>(where.size()) * 6 * s + s, y, s, where, kDim);
    }
    y += 8 * s + 6 * s;
    c.fill(pad * s, y, inner_w, std::max(1, s / 2), kFrame);
    y += 6 * s;
    entry_x_ = out.x + pad * s;
    entry_w_ = inner_w;
    entry_h_ = bar_h * s;
    rows_y_ = out.y + y;
    const auto line = [&](int index, const std::string &left, const std::string &right) {
        const bool lit = index == selected_;
        if (lit) c.bar(pad * s, y, inner_w, bar_h * s, kBar);
        const std::uint32_t color = lit ? kBarText : kText;
        // rawdanger-recomp: the PlayStation symbol before the face buttons, in their colours
        int lx = text_x;
        static const char *const kFaces[] = {"Cross", "Circle", "Square", "Triangle"};
        static const std::uint32_t kFaceColors[] = {rgba(124, 178, 232, 255), rgba(255, 102, 102, 255), rgba(255, 105, 248, 255), rgba(64, 226, 160, 255)};
        for (int f = 0; f < 4; ++f)
            if (left == kFaces[f]) {
                c.symbol(text_x - 2 * s, y + s, 10 * s, f, lit ? kBarText : kFaceColors[f]);
                lx = text_x + 11 * s;
            }
        c.text(lx, y + 2 * s, s, left, color);
        if (!right.empty()) {
            // the keys as key caps ("E, Mouse 1" -> [E] [Mouse 1]); what does not fit ends in "..."
            int kx = text_x + (label_chars + 1) * 6 * s;
            const int end = pad * s + inner_w - 2 * s;
            std::size_t from = 0;
            while (from <= right.size()) {
                std::size_t comma = right.find(", ", from);
                const std::string name = right.substr(from, comma == std::string::npos ? std::string::npos : comma - from);
                const int w = (static_cast<int>(name.size()) * 6 + 5) * s;
                if (kx + w > end) { c.text(kx, y + 2 * s, s, "...", color); break; }
                if (name == "none") c.text(kx, y + 2 * s, s, "(none)", lit ? kBarDim : kDim);
                else kx += c.keycap(kx, y + s / 2, s, name, lit ? kBarText : kPanel | 0xFF000000u, lit ? kBarDim : kFrame, lit ? kBar : kText) + 3 * s;
                if (comma == std::string::npos) break;
                from = comma + 2;
            }
        }
        y += bar_h * s;
    };
    for (int r = 0; r < shown; ++r) {
        const int index = top_ + r;
        const Values::KeyRow &row = values.key_rows[index];
        if (index == selected_ && capturing_) line(index, kCapture, "");
        else line(index, row.label, row.keys);
    }
    y += 3 * s;
    footer_y_ = out.y + y;
    line(n, defaults_armed_ ? "Really put back the default keys?  Enter / Cross again" : "Put back the default keys", "");
    line(n + 1, "Back", "");
    y += 5 * s;
    c.fill(pad * s, y, inner_w, std::max(1, s / 2), kFrame);
    y += 6 * s;
    c.text(text_x, y, s, fit_text(values.key_note, kKeysPageChars), kTitle);
    y += 12 * s;
    c.text(text_x, y, s, kHint, kDim);
    y += 12 * s;
    c.text(text_x, y, s, kFixed, kDim);
}

// The Recomp options page: the game's patches, the live ones switchable here (and in RawDangerPC.exe, same file).
void Menu::draw_recomp(int window_width, int window_height, const Values &values, Picture &out) {
    const bool ach = page_ == Page::achievements, tabs = page_ == Page::graphics;
    const bool details = ach || on_recomp_page();   // v0.10.57: the highlighted line's whole text under the list (Settings > Debug too)
    const std::string kTitleText = ach ? "ACHIEVEMENTS - offline" : tabs ? "SETTINGS" : "GAME OPTIONS - switched while you play",
                      kHint = ach ? "Enter / Cross: switch on / off     Esc / Circle: back" : tabs ? "Enter: switch   Tab / Q / E / L1 / R1: tabs   Esc: back" : "Enter / Cross: switch     Esc / Circle: back",
                      kBuilt = ach ? "* unlocked. Kept next to the saves; nothing goes online" : "Also in RawDangerPC.exe (Recomp options)";
    recomp_rows_ = static_cast<int>(values.recomp_rows.size());
    const int all = recomp_rows_;
    // long lists scroll: the highlighted line stays in view
    // the achievements show fewer lines at a time, so the panel (and its pictures) can be drawn bigger
    const int pad = 8, bar_h = ach ? 18 : 12, bar_pad = 5, chars = 62;
    const int units_w = 2 * pad + 2 * bar_pad + chars * 6;
    const int rest_h = pad + 8 + 12 + (ach ? 8 : 0) + (tabs ? 16 : 0) + bar_h + 3 + 11 + (details ? 24 : 0) + 12 + 12 + 12 + 8 + pad;
    int shown_max = ach ? kAchievementRows : 14;
    int s = 1;
    if (tabs && settings_s_ > 0) {   // (in the very panel of the other tabs: as many lines as it has room for)
        s = settings_s_;
        shown_max = std::max(4, (settings_h_ / s - rest_h - 6) / bar_h);
    } else {
        s = panel_scale(window_width, window_height, units_w, rest_h + (tabs ? 6 : 0), bar_h, std::max(1, std::min(shown_max, all)), shown_max);
    }
    recomp_shown_ = shown_max;
    if (selected_ < all) {
        if (selected_ < top_) top_ = selected_;
        if (selected_ >= top_ + shown_max) top_ = selected_ - shown_max + 1;
    }
    top_ = std::clamp(top_, 0, std::max(0, all - shown_max));
    const int n = std::min(all, shown_max);
    const int units_h = rest_h + std::max(n, 1) * bar_h;
    out.width = units_w * s;
    out.height = units_h * s;
    // Settings > Game: the very panel of the other tabs (size, hazard tape, title), so switching tabs does not make it jump
    const int tape_h = tabs ? 6 : 0;
    if (tabs && settings_s_ > 0) s = settings_s_, out.width = settings_w_, out.height = settings_h_;
    else if (tabs) out.height += tape_h * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    const int frame = std::max(1, s / 2);
    c.fill(0, 0, out.width, frame, kFrame);
    c.fill(0, out.height - frame, out.width, frame, kFrame);
    c.fill(0, 0, frame, out.height, kFrame);
    c.fill(out.width - frame, 0, frame, out.height, kFrame);
    const int text_x = (pad + bar_pad) * s, inner_w = out.width - 2 * pad * s;
    int y = (pad + tape_h) * s;
    if (tabs) {
        c.tape(0, 0, out.width, tape_h * s, 4 * s);
        c.fill(text_x, y, 2 * s, 8 * s, kAlarm);   // the red mark before the title, as on the other tabs
        c.text(text_x + 4 * s, y, s, kTitleText, kTitle);
    } else {
        c.text(text_x, y, s, kTitleText, kTitle);
    }
    y += 8 * s + 6 * s;
    if (tabs) {
        int xs[kTabs + 1];
        tabs_row(c, text_x - 2 * s, y, s, tab_, xs);
        for (int i = 0; i <= kTabs; ++i) tab_x_[i] = out.x + xs[i];
        tab_y_ = out.y + y;
        tab_h_ = 12 * s;
        y += 16 * s;
    } else {
        tab_h_ = 0;
    }
    if (ach) {
        // how far the player is: a bar of the points won, hazard tape for the part still to win
        const int bw = inner_w - 2 * bar_pad * s, bh = 4 * s;
        const float f = std::clamp(values.progress < 0 ? 0.f : values.progress, 0.f, 1.f);
        c.tape(text_x, y, bw, bh, std::max(2, 2 * s));
        c.fill(text_x, y, bw, bh, (kPanel & 0x00FFFFFFu) | 0xAA000000u);
        c.fill(text_x, y, static_cast<int>(bw * f), bh, kTitle);
        y += 8 * s;
    }
    c.fill(pad * s, y, inner_w, std::max(1, s / 2), kFrame);
    y += 6 * s;
    entry_x_ = out.x + pad * s;
    entry_w_ = inner_w;
    entry_h_ = bar_h * s;
    rows_y_ = out.y + y;
    arrow_lo_.assign(static_cast<std::size_t>(n + 1), -1), arrow_mid_.assign(static_cast<std::size_t>(n + 1), -1), arrow_top_ = top_;
    const auto line = [&](int index, const std::string &left, const std::string &right, bool dim, const Values::Icon *icon = nullptr, bool heading = false) {
        const bool lit = index == selected_ && !heading;
        if (const std::size_t lo = right.find("< "), hi = right.rfind(" >"); lo != std::string::npos && hi != std::string::npos && hi > lo) {
            const std::size_t slot = static_cast<std::size_t>(index >= all ? n : index - top_);
            const int rx = out.x + out.width - text_x - shown_text_width(s, right);
            if (slot < arrow_lo_.size()) {
                arrow_lo_[slot] = rx + shown_text_width(s, right.substr(0, lo));
                arrow_mid_[slot] = rx + (shown_text_width(s, right.substr(0, lo)) + shown_text_width(s, right.substr(0, hi + 2))) / 2;
            }
        }
        if (lit) c.bar(pad * s, y, inner_w, bar_h * s, kBar);
        const std::uint32_t color = heading ? kTitle : lit ? kBarText : dim ? kDim : kText;
        int tx = text_x;
        if (ach && index < all) {
            // the badge, a square as tall as the line (nearest pixel), then the name beside it
            const int size = (bar_h - 2) * s, ix = text_x - 2 * s, iy = y + s;
            if (icon && icon->width > 0 && icon->height > 0) {
                for (int j = 0; j < size; ++j)
                    for (int i = 0; i < size; ++i) {
                        const std::uint32_t px = icon->rgba[static_cast<std::size_t>(j * icon->height / size) * icon->width + i * icon->width / size];
                        c.fill(ix + i, iy + j, 1, 1, px | 0xFF000000u);
                    }
            } else {
                c.fill(ix, iy, size, size, kFrame);
            }
            tx = ix + size + 4 * s;
        }
        const std::size_t room = static_cast<std::size_t>(ach ? 36 : right.size() <= 14 ? 48 : 40);
        c.text(tx, y + (bar_h - 8) / 2 * s, s, left.size() > room ? left.substr(0, room - 3) + "..." : left, color);
        // v0.10.69: a value too long for what the name leaves is cut, not drawn over it (it is whole in the text below the list)
        std::string value = right;
        const int free_w = out.width - text_x - tx - shown_text_width(s, left.size() > room ? left.substr(0, room) : left) - 8 * s;
        if (shown_text_width(s, value) > free_w && value.size() > 4) {
            while (value.size() > 4 && shown_text_width(s, value + "...") > free_w) value.pop_back();
            value += "...";
        }
        if (!right.empty()) c.text(out.width - text_x - shown_text_width(s, value), y + (bar_h - 8) / 2 * s, s, value, lit ? kBarDim : color);
        y += bar_h * s;
    };
    if (n == 0)
        c.text(text_x, y + 2 * s, s, ach ? "No achievements loaded" : tabs ? "Nothing else here: widescreen is in Display, the post processing in Picture" : "No options file (the game was not built by RawDangerPC.exe)", kDim);
    for (int r = 0; r < n; ++r) {
        const Values::RecompRow &row = values.recomp_rows[top_ + r];
        line(top_ + r, row.heading ? "- " + row.label + " -" : row.label, row.state, !row.live, row.icon, row.heading);
    }
    if (n == 0) y += bar_h * s;
    line(all, "Back", "", false);
    y += 3 * s;
    c.fill(pad * s, y, inner_w, std::max(1, s / 2), kFrame);
    y += 6 * s;
    if (details) {
        // the highlighted achievement: what it asks for (two lines of 62 letters, cut at a space); on Settings > Debug the switch's
        // whole description (v0.10.57: the lines themselves are cut at 40 letters)
        std::string d = selected_ < all ? values.recomp_rows[selected_].detail : std::string();
        if (!ach && d.empty() && selected_ < all) d = values.recomp_rows[selected_].label;
        for (int k = 0; k < 2; ++k) {
            std::string part = d;
            if (part.size() > static_cast<std::size_t>(chars)) {
                std::size_t cut = part.rfind(' ', chars);
                if (cut == std::string::npos || cut < 20) cut = chars;
                part = d.substr(0, cut);
                d = d.substr(std::min(d.size(), cut + 1));
            } else {
                d.clear();
            }
            if (k == 1 && !d.empty()) part = part.substr(0, std::max<std::size_t>(0, part.size() > 3 ? part.size() - 3 : 0)) + "...";
            c.text(text_x, y, s, part, kText);
            y += 12 * s;
        }
    }
    c.text(text_x, y, s, values.recomp_note.size() > 62 ? values.recomp_note.substr(0, 59) + "..." : values.recomp_note, kTitle);
    y += 12 * s;
    c.text(text_x, y, s, kHint, kDim);
    y += 12 * s;
    c.text(text_x, y, s, kBuilt, kDim);
}

void Menu::draw(int window_width, int window_height, const Values &values, Picture &out) {
    if (page_ == Page::recomp || page_ == Page::achievements || (page_ == Page::graphics && tab_ >= kGameTab)) {
        draw_recomp(window_width, window_height, values, out);
        return;
    }
    if (page_ == Page::keys) {
        draw_keys(window_width, window_height, values, out);
        return;
    }
    draw_list(window_width, window_height, values, out);
}

// The main page and the Graphics page: a title under a strip of hazard tape, one bar per entry with its key at the right end.
void Menu::draw_list(int window_width, int window_height, const Values &values, Picture &out) {
    const bool gfx = page_ == Page::graphics;
    const int n = gfx ? kTabLists[tab_].n : kEntries;
    const Command *commands = gfx ? kTabLists[tab_].commands : kCommands;
    const char *const *keys = gfx ? kTabLists[tab_].keys : kKeys;
    std::string game = values.title.empty() ? (values.game_waits ? "PAUSED" : "MENU") : values.title;
    for (char &ch : game) ch = static_cast<char>(ch >= 'a' && ch <= 'z' ? ch - 32 : ch);
    const std::string kTitleText = gfx ? (native_ ? "PC SETTINGS" : "SETTINGS") : (values.game_waits || values.title.empty() ? game + (values.title.empty() ? "" : " - PAUSED") : game);
    const std::string kHint = gfx ? "Left / Right: change   Tab / Q / E / L1 / R1: tabs   Esc: back" : "Enter / Cross: OK     F1 / Esc / Circle: resume";
    const char *hint = gfx && selected_ >= 0 && selected_ < n ? entry_hint(commands[selected_]) : "";
    const std::string kNote = gfx ? (values.scale_next != values.scale_now || values.sharp_next != values.sharp_now ? "Resolution and text filter: used at the next start"
                                     : *hint ? std::string(hint) : "Changes apply at once and are kept")
                                  : "";
    std::vector<std::string> lines(n);
    std::size_t chars = std::max({kTitleText.size(), kHint.size(), kNote.size()});
    for (int i = 0; i < n; ++i) {
        lines[i] = entry_text(commands[i], values, quit_armed_ && i == selected_);
        chars = std::max(chars, lines[i].size() + 5);  // room for the dim key at the right end
    }
    // everything in font pixels first; one font pixel is `s` window pixels, as big as fits in about 80 % of the window
    const int pad = 8, bar_h = 14, bar_pad = 5, tape_h = 6;
    // Settings: every tab's panel as big as the biggest, so switching tabs does not make it jump
    int rows = n;
    if (gfx) {
        rows = 0;
        for (const TabList &t : kTabLists) rows = std::max(rows, t.n);
        for (const TabList &t : kTabLists)
            for (int i = 0; i < t.n; ++i) chars = std::max(chars, entry_text(t.commands[i], values, false).size() + 5);
        for (const TabList &t : kTabLists)
            for (int i = 0; i < t.n; ++i) chars = std::max(chars, std::string(entry_hint(t.commands[i])).size());
        chars = std::max<std::size_t>(chars, 62);   // as wide as the Game tab (its list is 62 letters)
    }
    // v0.10.33: the width after every tab's widest row (it was taken before, so long rows and their values ran off the panel)
    const int units_w = 2 * pad + 2 * bar_pad + static_cast<int>(chars) * 6;
    const int rest_h = tape_h + pad + 8 + 12 + (gfx ? 16 : 0) + 11 + 8 + 4 + 8 + pad;
    int shown = rows;
    const int s = gfx ? panel_scale(window_width, window_height, units_w, rest_h, bar_h, rows, shown)
                      : std::clamp(std::min(window_height * (g_menu_size == 0 ? 80 : g_menu_size == 1 ? 90 : 97) / 100 / (rest_h + rows * bar_h), window_width * 23 / 25 / units_w), 1, g_menu_size == 0 ? 6 : 8);
    rows = shown;   // (the panel's room; a longer tab scrolls)
    list_shown_ = shown;
    const int units_h = rest_h + rows * bar_h;
    int first = 0;
    if (gfx) {
        if (selected_ < top_) top_ = selected_;
        if (selected_ >= top_ + shown) top_ = selected_ - shown + 1;
        first = top_ = std::clamp(top_, 0, std::max(0, n - shown));
    }
    const int last = std::min(n, first + shown);
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    if (gfx) settings_s_ = s, settings_w_ = out.width, settings_h_ = out.height;
    c.tape(0, 0, out.width, tape_h * s, 4 * s);
    const int frame = std::max(1, s / 2);
    c.fill(0, out.height - frame, out.width, frame, kFrame);
    c.fill(0, 0, frame, out.height, kFrame);
    c.fill(out.width - frame, 0, frame, out.height, kFrame);
    int y = (tape_h + pad) * s;
    c.fill((pad + bar_pad) * s, y, 2 * s, 8 * s, kAlarm);  // a red mark before the title, like the warning signs
    c.text((pad + bar_pad + 4) * s, y, s, kTitleText, kTitle);
    y += 8 * s + 6 * s;
    if (gfx) {
        int xs[kTabs + 1];
        tabs_row(c, (pad + bar_pad - 2) * s, y, s, tab_, xs);
        for (int i = 0; i <= kTabs; ++i) tab_x_[i] = out.x + xs[i];
        tab_y_ = out.y + y;
        tab_h_ = 12 * s;
        y += 16 * s;
    } else {
        tab_h_ = 0;
    }
    c.fill(pad * s, y, out.width - 2 * pad * s, std::max(1, s / 2), kFrame);
    y += 6 * s;
    entry_x_ = out.x + pad * s;
    entry_y_ = out.y + y;
    entry_w_ = out.width - 2 * pad * s;
    entry_h_ = bar_h * s;
    arrow_lo_.assign(static_cast<std::size_t>(n), -1), arrow_mid_.assign(static_cast<std::size_t>(n), -1), arrow_top_ = 0;
    if (last - first < n) {   // where in the list this is
        const std::string where = std::to_string(first + 1) + "-" + std::to_string(last) + " of " + std::to_string(n);
        c.text(out.width - (pad + bar_pad) * s - shown_text_width(s, where), (tape_h + pad) * s, s, where, kDim);
    }
    for (int i = first; i < last; ++i) {
        if (const std::size_t lo = lines[i].find("< "), hi = lines[i].rfind(" >"); lo != std::string::npos && hi != std::string::npos && hi > lo) {
            const int x0 = out.x + (pad + bar_pad) * s;
            arrow_lo_[static_cast<std::size_t>(i)] = x0 + shown_text_width(s, lines[i].substr(0, lo));
            arrow_mid_[static_cast<std::size_t>(i)] = x0 + (shown_text_width(s, lines[i].substr(0, lo)) + shown_text_width(s, lines[i].substr(0, hi + 2))) / 2;
        }
        const bool lit = i == selected_;
        const bool quit = commands[i] == Command::quit;
        if (lit) c.bar(pad * s, y, out.width - 2 * pad * s, bar_h * s, quit ? kAlarm : kBar);
        const bool unusable = (commands[i] == Command::widescreen && values.widescreen < 0) || (commands[i] == Command::language && values.language_other.empty()) ||
                              (commands[i] == Command::game_blur && values.game_blur < 0) || (commands[i] == Command::key_prompts && values.key_prompts < 0) ||
                              (commands[i] == Command::mouse_look && values.mouse_look < 0) || (commands[i] == Command::camera_orbit && values.camera_orbit < 0) ||
                              (commands[i] == Command::free_camera && values.free_camera < 0) || (commands[i] == Command::subtitles && values.subtitles < 0) || (commands[i] == Command::ai_voices && values.ai_voices < 0) || (commands[i] == Command::head_follow && values.head_follow < 0) || (commands[i] == Command::anim_layers && values.anim_layers < 0) ||
                              (commands[i] == Command::first_person_fov && values.first_person_fov < 0) || (commands[i] == Command::first_person_body && values.first_person_body < 0) ||
                              (commands[i] == Command::drive_view && values.drive_view < 0) || (commands[i] == Command::car_windows && values.car_windows < 0) || (commands[i] == Command::first_person_toggle && values.first_person_toggle < 0) || (commands[i] == Command::first_person_walk && values.first_person_walk < 0) || (commands[i] == Command::camera_tilt && values.camera_tilt < 0) ||
                              (commands[i] == Command::drive_steer && values.drive_steer < 0) || (commands[i] == Command::boat_steer && values.boat_steer < 0) || (commands[i] == Command::drive_back && values.drive_back < 0) ||
                              (commands[i] == Command::fog && values.fog < 0) || (commands[i] == Command::rain_look && values.rain_look < 0) || (commands[i] == Command::wet_sheen && values.wet_sheen < 0) || (commands[i] == Command::crowd_cards && values.crowd_cards < 0) || (commands[i] == Command::hand_light && values.hand_light < 0);
        c.text((pad + bar_pad) * s, y + 3 * s, s, lines[i], lit ? (quit ? kText : kBarText) : unusable ? kDim : kText);
        const std::string key = keys[i];
        c.text(out.width - (pad + bar_pad) * s - static_cast<int>(key.size()) * 6 * s + s, y + 3 * s, s, key, lit ? (quit ? kText : kBarDim) : kDim);
        y += bar_h * s;
    }
    y += (rows - (last - first)) * bar_h * s;   // Settings: the room of a longer tab
    y += 5 * s;
    c.fill(pad * s, y, out.width - 2 * pad * s, std::max(1, s / 2), kFrame);
    y += 6 * s;
    c.text((pad + bar_pad) * s, y, s, kHint, kDim);
    y += 12 * s;
    c.text((pad + bar_pad) * s, y, s, kNote, gfx ? kTitle : kDim);
}

void Menu::draw_toast(int window_width, int window_height, const std::string &header, const std::string &title,
                      const std::vector<std::uint32_t> &icon, int icon_width, int icon_height, Picture &out) {
    // font pixels: tape strip, then the picture (24 x 24) at the left and the two lines at its right
    const int pad = 5, tape_h = 3, pic = 24, gap = 6;
    const bool has_icon = !icon.empty() && icon_width > 0 && icon_height > 0;
    const int text_chars = static_cast<int>(std::max(header.size(), title.size()));
    const int units_w = 2 * pad + (has_icon ? pic + gap : 0) + text_chars * 6, units_h = tape_h + 2 * pad + std::max(pic, 20);
    const int s = std::clamp(std::min(popup_scale(std::max(1, window_height / 200)), window_width * 9 / 10 / units_w), 1, 12);
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = std::max(0, window_width - out.width - window_width / 40);   // bottom right, like a console's trophy pop-up
    out.y = std::max(0, window_height - out.height - window_height / 20);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    c.tape(0, 0, out.width, tape_h * s, 3 * s);
    const int frame = std::max(1, s / 2);
    c.fill(0, out.height - frame, out.width, frame, kFrame);
    c.fill(0, 0, frame, out.height, kFrame);
    c.fill(out.width - frame, 0, frame, out.height, kFrame);
    int x = pad * s;
    const int top = (tape_h + pad) * s;
    if (has_icon) {
        // the picture, scaled to pic x pic font pixels (nearest), with a yellow border
        const int size = pic * s;
        c.fill(x - frame, top - frame, size + 2 * frame, size + 2 * frame, kTitle);
        for (int j = 0; j < size; ++j)
            for (int i = 0; i < size; ++i) {
                const std::uint32_t px = icon[static_cast<std::size_t>(j * icon_height / size) * icon_width + i * icon_width / size];
                const int a = static_cast<int>(px >> 24);
                if (a == 0) continue;
                out.rgba[static_cast<std::size_t>(top + j) * out.width + x + i] = px | 0xFF000000u;
            }
        x += (pic + gap) * s;
    }
    const int ty = top + std::max(0, (std::max(pic, 20) - 20) / 2) * s;
    c.text(x, ty, s, header, kTitle);
    c.text(x, ty + 11 * s, s, title, kText);
}

void Menu::draw_keys_on_screen(int window_width, int window_height, const std::vector<std::pair<std::string, std::string>> &rows,
                               const std::string &note, Picture &out, const std::string &title) {
    // font pixels: a title, then one line per key (the name, then the keys), half see-through so the game shows through
    const int pad = 4, line_h = 10, name_chars = 13;
    std::size_t key_chars = 4;
    for (const auto &r : rows) key_chars = std::max(key_chars, r.second.size());
    key_chars = std::min<std::size_t>(key_chars, 28);
    const int title_h = 12, note_h = note.empty() ? 0 : 12;
    const int units_w = 2 * pad + (name_chars + 1 + static_cast<int>(key_chars)) * 6;
    const int units_h = 2 * pad + title_h + static_cast<int>(rows.size()) * line_h + note_h;
    const int s = std::clamp(std::min({popup_scale(std::max(1, window_height / 300)), window_height * 9 / 10 / units_h, window_width * 2 / 5 / units_w}), 1, 12);
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = window_width / 60;
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, (kPanel & 0x00FFFFFFu) | 0xD2000000u);
    Canvas c{out};
    const int frame = std::max(1, s / 2);
    c.fill(0, 0, out.width, frame, kFrame);
    c.fill(0, out.height - frame, out.width, frame, kFrame);
    int y = pad * s;
    const int x = pad * s;
    c.text(x, y, s, title, kTitle);
    y += title_h * s;
    for (const auto &r : rows) {
        c.text(x, y, s, r.first.substr(0, name_chars), kDim);
        const std::string keys = r.second.size() > key_chars ? r.second.substr(0, key_chars - 3) + "..." : r.second;
        c.text(x + (name_chars + 1) * 6 * s, y, s, keys, kText);
        y += line_h * s;
    }
    if (!note.empty()) c.text(x, y + 2 * s, s, note.substr(0, static_cast<std::size_t>(name_chars + 1 + key_chars)), kDim);
}

namespace {
struct NameState { float shift = 0; bool placed = false; std::uint32_t seen = 0; };
std::map<std::string, NameState> g_names;   // the live map's names by their words and place (the window's thread only)
std::uint32_t g_names_round = 0;
std::chrono::steady_clock::time_point g_names_at;
bool g_names_moving = false;

// a name's picture: its words in the look chosen, with room for the band, the outline or the shadow round them
Picture name_picture(const std::string &text, float height, int colour, int style) {
    static const std::uint32_t kInk[6] = {rgba(235, 228, 196, 255), rgba(255, 255, 255, 255), rgba(255, 221, 84, 255), rgba(255, 158, 66, 255), rgba(140, 232, 130, 255), rgba(120, 214, 255, 255)};
    const std::uint32_t ink = kInk[std::clamp(colour, 0, 5)];
    const int ts = std::max(1, static_cast<int>(std::ceil(height / 9.0f)));   // drawn at a whole letter size at least as big, then made smaller
    Picture big;
    const int pad = 2 * ts;
    big.width = shown_text_width(ts, text) + 2 * pad, big.height = 9 * ts + 2 * pad;
    const std::uint32_t dark = rgba(18, 22, 30, 255);
    big.rgba.assign(static_cast<std::size_t>(big.width) * big.height, style == 0 ? rgba(18, 22, 30, 230) : 0u);
    Canvas c{big};
    if (style == 1)
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if (dx || dy) c.text(pad + dx * ts, pad + dy * ts, ts, text, dark);
    if (style == 2) c.text(pad + ts, pad + ts, ts, text, dark);
    c.text(pad, pad, ts, text, ink);
    const float f = height / (9.0f * ts);
    if (f > 0.99f) return big;
    Picture p;
    p.width = std::max(1, static_cast<int>(big.width * f)), p.height = std::max(1, static_cast<int>(big.height * f));
    p.rgba.assign(static_cast<std::size_t>(p.width) * p.height, 0u);
    for (int y = 0; y < p.height; ++y)
        for (int x = 0; x < p.width; ++x) {   // the mean of the big one's pixels under it, by their alpha
            const int x0 = static_cast<int>(x / f), y0 = static_cast<int>(y / f), x1 = std::min(big.width, std::max(x0 + 1, static_cast<int>((x + 1) / f + 0.5f))), y1 = std::min(big.height, std::max(y0 + 1, static_cast<int>((y + 1) / f + 0.5f)));
            std::uint32_t sum[3] = {}, a = 0, n = 0;
            for (int j = y0; j < y1; ++j)
                for (int i = x0; i < x1; ++i, ++n) {
                    const std::uint32_t q = big.rgba[static_cast<std::size_t>(j) * big.width + i], qa = q >> 24;
                    for (int ch = 0; ch < 3; ++ch) sum[ch] += ((q >> (8 * ch)) & 0xFF) * qa;
                    a += qa;
                }
            if (a) p.rgba[static_cast<std::size_t>(y) * p.width + x] = rgba(static_cast<int>(sum[0] / a), static_cast<int>(sum[1] / a), static_cast<int>(sum[2] / a), static_cast<int>(a / std::max(1u, n)));
        }
    return p;
}

// v0.10.65 (a recording: "map names still with issue, still flashing"): v0.10.64 let only the nearer of two overlapping names show, and
// while the drawing turns with the hero the names pass over each other all the time: they took turns. No name is hidden for another
// now, and nothing about one is a yes or no that a small turn could flip:
//   - how much it shows is a smooth function of its place alone: whole on the sheet's flat part, less and less over the last pixels
//     before the edge, and (keys.ini live_map_label_range) over the last metres of its distance
//   - it is always at the right of its note, held inside the sheet
//   - names that would lie over each other are moved apart, up and down, and slide there (a fifth of a second)
//   - of points crowded on the page itself (closer than a letter's height, whichever way it is turned) one name stands for all
void place_live_map_names(const Menu::LiveMap &m, Picture &out, int pw, int ph, int bar_h, float ax, float ay, float cs, float sn, float k, int s) {
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::clamp(std::chrono::duration<float>(now - g_names_at).count(), 0.0f, 0.1f);
    g_names_at = now, ++g_names_round, g_names_moving = false;
    if (!m.labels) { g_names.clear(); return; }
    static const float kSize[4] = {0.8f, 1.0f, 1.35f, 1.75f};
    const float height = 9.0f * s * kSize[std::clamp(m.label_size, 0, 3)];
    struct Item { const Menu::LiveMap::Label *l; NameState *st; float i, j, alpha; Picture p; float x, y, want; };
    std::vector<Item> items;
    const float left = 3.0f, right = pw * 0.94f, top = bar_h + 2.0f, bottom = ph * 0.93f;
    const auto smooth = [](float v) { v = std::clamp(v, 0.0f, 1.0f); return v * v * (3.0f - 2.0f * v); };
    std::vector<const Menu::LiveMap::Label *> kept;
    for (const Menu::LiveMap::Label &l : *m.labels) {
        bool crowded = false;   // (on the page, in the list's order: the same answer wherever he stands and looks)
        for (const Menu::LiveMap::Label *o : kept) crowded = crowded || std::hypot(l.x - o->x, l.y - o->y) * k < height;
        if (crowded) continue;
        kept.push_back(&l);
        const float du = l.x - m.hero_x, dv = l.y - m.hero_y, far_ = std::hypot(du, dv);
        const float i = ax + (du * cs + dv * sn) * k, j = ay + (-du * sn + dv * cs) * k;
        const float edge = std::min({i - left, right - i, j - top, bottom - j});
        float alpha = smooth(edge / std::max(10.0f, ph * 0.06f));
        if (m.label_range > 0) alpha *= smooth((m.label_range * 1.15f - far_) / (m.label_range * 0.3f));
        if (alpha <= 0.004f) continue;
        char key[32];
        std::snprintf(key, sizeof key, "|%d,%d", static_cast<int>(l.x), static_cast<int>(l.y));
        NameState &st = g_names[l.text + key];
        st.seen = g_names_round;
        items.push_back({&l, &st, i, j, alpha, name_picture(l.text, height, m.label_colour, m.label_style), 0, 0, 0});
    }
    for (auto it = g_names.begin(); it != g_names.end();) it = it->second.seen == g_names_round ? std::next(it) : g_names.erase(it);
    const float gap = std::max(3.0f, height * 0.45f);
    for (Item &it : items) {
        it.x = std::clamp(it.i + gap, left, std::max(left, right - it.p.width));
        const float held = smooth((it.i + gap - it.x) / height) * height * 0.95f;   // (held back by the sheet's edge: up, off its own dot)
        it.y = it.want = std::clamp(it.j - it.p.height * 0.5f - held, top, std::max(top, bottom - it.p.height));
    }
    // apart: each pair that overlaps gives way by half, a few rounds; one that hardly shows yet pushes as little
    for (int round = 0; round < 12; ++round)
        for (std::size_t a = 0; a < items.size(); ++a)
            for (std::size_t b = a + 1; b < items.size(); ++b) {
                Item &p = items[a], &q = items[b];
                if (p.x >= q.x + q.p.width || q.x >= p.x + p.p.width) continue;
                const float over_x = std::min(p.x + p.p.width - q.x, q.x + q.p.width - p.x);
                const float d = (q.want + q.p.height * 0.5f) - (p.want + p.p.height * 0.5f), need = (p.p.height + q.p.height) * 0.5f;
                const float push = (need - std::fabs(d)) * 0.5f * smooth(over_x / height) * std::min(p.alpha, q.alpha);
                if (push <= 0.0f) continue;
                const float way = d > 0.0f || (d == 0.0f && p.l->text < q.l->text) ? 1.0f : -1.0f;
                p.want = std::clamp(p.want - way * push, top, std::max(top, bottom - p.p.height));
                q.want = std::clamp(q.want + way * push, top, std::max(top, bottom - q.p.height));
            }
    const float ease = 1.0f - std::exp(-dt * 12.0f);
    for (Item &it : items) {
        const float target = it.want - it.y;
        if (!it.st->placed) it.st->placed = true, it.st->shift = target;
        else it.st->shift += (target - it.st->shift) * ease;
        if (std::fabs(target - it.st->shift) > 0.5f) g_names_moving = true;
        if (m.dots) {   // v0.10.65: its place, where the note's strip would lie
            static const std::uint32_t kInk[6] = {rgba(235, 228, 196, 255), rgba(255, 255, 255, 255), rgba(255, 221, 84, 255), rgba(255, 158, 66, 255), rgba(140, 232, 130, 255), rgba(120, 214, 255, 255)};
            const float r = std::max(2.0f, height * 0.24f);
            for (int y = static_cast<int>(it.j - r - 2); y <= static_cast<int>(it.j + r + 2); ++y)
                for (int x = static_cast<int>(it.i - r - 2); x <= static_cast<int>(it.i + r + 2); ++x) {
                    if (x < 0 || y < 0 || x >= pw || y >= ph) continue;
                    const float d = std::hypot(x + 0.5f - it.i, y + 0.5f - it.j), a = std::clamp(r + 1.5f - d, 0.0f, 1.0f) * it.alpha;
                    if (a <= 0.0f) continue;
                    const std::uint32_t q = d < r ? kInk[std::clamp(m.label_colour, 0, 5)] : rgba(18, 22, 30, 255);
                    std::uint32_t &o = out.rgba[static_cast<std::size_t>(y) * pw + x];
                    const float da = (o >> 24) / 255.0f, oa = a + da * (1 - a);
                    int c[3];
                    for (int ch = 0; ch < 3; ++ch) c[ch] = static_cast<int>((((q >> (8 * ch)) & 0xFF) * a + ((o >> (8 * ch)) & 0xFF) * da * (1 - a)) / std::max(oa, 1e-4f));
                    o = rgba(c[0], c[1], c[2], static_cast<int>(oa * 255));
                }
        }
        const int bx = static_cast<int>(std::lround(it.x)), by = static_cast<int>(std::lround(it.y + it.st->shift));
        for (int y = 0; y < it.p.height; ++y)
            for (int x = 0; x < it.p.width; ++x) {
                const int dx = bx + x, dy = by + y;
                if (dx < 0 || dy < 0 || dx >= pw || dy >= ph) continue;
                const std::uint32_t q = it.p.rgba[static_cast<std::size_t>(y) * it.p.width + x];
                const float a = (q >> 24) / 255.0f * it.alpha;
                if (a <= 0.0f) continue;
                std::uint32_t &d = out.rgba[static_cast<std::size_t>(dy) * pw + dx];
                const float da = (d >> 24) / 255.0f, oa = a + da * (1 - a);
                int o[3];
                for (int ch = 0; ch < 3; ++ch) o[ch] = static_cast<int>((((q >> (8 * ch)) & 0xFF) * a + ((d >> (8 * ch)) & 0xFF) * da * (1 - a)) / std::max(oa, 1e-4f));
                d = rgba(o[0], o[1], o[2], static_cast<int>(oa * 255));
            }
    }
}
}  // namespace
bool Menu::live_map_settling() { return g_names_moving; }

void Menu::draw_live_map(int window_width, int window_height, const LiveMap &m, Picture &out) {
    static const float kZoom[] = {1.0f, 1.0f, 0.75f, 0.5f}, kHeight[] = {0.f, 0.26f, 0.34f, 0.44f};
    const float k = window_height / 448.0f * kZoom[std::clamp(m.zoom, 1, 3)];   // window pixels per page unit (1:1: the map screen's)
    const int margin = std::max(8, window_height / 40);
    const int bar_h = std::max(12, window_height / 36), s = std::max(1, bar_h / 11);
    const int alpha = 255;   // (the opacity and the fade are applied to the whole piece at the end)
    if (!m.art) return;
    // the sheet, fixed: the game's own (with its holes, torn edge and shadow), or a plain ruled one
    const bool have_paper = m.paper && m.paper_w > 0 && m.paper_h > 0;
    const int sheet_w = have_paper ? m.paper_w : 468, sheet_h = have_paper ? m.paper_h : 472;
    const int ph = std::max(64, static_cast<int>(window_height * kHeight[std::clamp(m.size, 1, 3)]));
    const float sc = static_cast<float>(ph) / sheet_h;
    const int pw = std::max(64, static_cast<int>(sheet_w * sc));
    out.width = pw, out.height = ph;
    out.x = (m.corner == 1 || m.corner == 3) ? margin : window_width - margin - pw;
    out.y = (m.corner >= 2) ? window_height - margin - ph : margin;
    out.rgba.assign(static_cast<std::size_t>(pw) * ph, 0u);
    const float ax = pw * 0.48f, ay = ph * 0.52f;   // the hero's place on the sheet
    const float cs = std::cos(m.angle), sn = std::sin(m.angle);
    const std::vector<std::uint32_t> &art = *m.art;
    const auto sample = [](const std::vector<std::uint32_t> &img, int w, int h, float u, float v, float out4[4]) {
        // bilinear, premultiplied (0..255 each)
        u -= 0.5f, v -= 0.5f;
        const int x0 = static_cast<int>(std::floor(u)), y0 = static_cast<int>(std::floor(v));
        const float fu = u - x0, fv = v - y0;
        out4[0] = out4[1] = out4[2] = out4[3] = 0;
        for (int q = 0; q < 4; ++q) {
            const int xx = x0 + (q & 1), yy = y0 + (q >> 1);
            if (xx < 0 || xx >= w || yy < 0 || yy >= h) continue;
            const float wt = ((q & 1) ? fu : 1 - fu) * ((q >> 1) ? fv : 1 - fv);
            const std::uint32_t p = img[static_cast<std::size_t>(yy) * w + xx];
            const float a = (p >> 24) / 255.0f * wt;
            out4[0] += a * (p & 0xFF), out4[1] += a * ((p >> 8) & 0xFF), out4[2] += a * ((p >> 16) & 0xFF), out4[3] += a * 255.0f;
        }
    };
    // v0.10.68 (asked: "the minimap paper becomes wet with increments when the player is on the rain or in a wet context"): the sheet is out in
    // the weather. Water comes in from its edges and in spots, darkens it, makes it wavy and lets the pencil run a little; the edge of each stain
    // stays as a pale brown line when it dries; beads stand on it, and snow lies along its top. The hero, the names and the title are drawn after.
    const float snow = std::clamp(m.snow, 0.0f, 1.0f);
    const auto hash = [&m](int x, int y, int k) {
        std::uint32_t h = static_cast<std::uint32_t>(x) * 374761393u + static_cast<std::uint32_t>(y) * 668265263u + static_cast<std::uint32_t>(k) * 2147483647u + m.pattern * 2654435769u;   // (v0.10.74: each map its own)
        h = (h ^ (h >> 13)) * 1274126177u;
        return static_cast<float>((h ^ (h >> 16)) & 0xFFFFu) / 65535.0f;
    };
    const auto noise = [&](float x, float y, int k) {
        const float fx = std::floor(x), fy = std::floor(y);
        const int xi = static_cast<int>(fx), yi = static_cast<int>(fy);
        float u = x - fx, v = y - fy;
        u = u * u * (3 - 2 * u), v = v * v * (3 - 2 * v);
        return (hash(xi, yi, k) * (1 - u) + hash(xi + 1, yi, k) * u) * (1 - v) + (hash(xi, yi + 1, k) * (1 - u) + hash(xi + 1, yi + 1, k) * u) * v;
    };
    const auto step01 = [](float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3 - 2 * t); };
    // v0.10.69 (a recording: "make the wet spot dynamic on the minimap"): where it is soaked, stained and frozen comes from the water that lives
    // on the sheet (ui_water.cpp), a grid laid smoothly over it
    const ui_water::Sheet *water = !m.hide_paper && m.water && m.water->any ? m.water : nullptr;
    struct Soak { float wet, rim, old, wave, ice, raw; };
    const auto soak_at = [&](float u, float v) {   // (u, v: 0 ... 1 over the sheet)
        constexpr int kG = ui_water::kGrid;
        const float gx = std::clamp(u * kG - 0.5f, 0.0f, kG - 1.001f), gy = std::clamp(v * kG - 0.5f, 0.0f, kG - 1.001f);
        const int x = static_cast<int>(gx), y = static_cast<int>(gy), o = y * kG + x;
        const float fu = gx - x, fv = gy - y;
        const auto lay = [&](const std::array<float, kG * kG> &f, float &dx, float &dy) {
            const float a = f[o], b = f[o + 1], c = f[o + kG], d = f[o + kG + 1];
            dx = (b - a) * (1 - fv) + (d - c) * fv, dy = (c - a) * (1 - fu) + (d - b) * fu;
            return a + (b - a) * fu + (c - a) * fv + (a - b - c + d) * fu * fv;
        };
        float dx, dy, sx, sy, no;
        const float s = lay(water->soak, dx, dy), old = lay(water->stain, sx, sy), ice = lay(water->frost, no, no);
        const float in = step01(0.10f, 0.38f, s), front = std::exp(-(s - 0.20f) * (s - 0.20f) / 0.006f) * std::min(1.0f, std::sqrt(dx * dx + dy * dy) * 7.0f);
        return Soak{in, front, old, std::clamp((dx + dy) * 2.2f, -0.5f, 0.5f), ice, s};
    };
    for (int j = 0; j < ph; ++j)
        for (int i = 0; i < pw; ++i) {
            float base[4];
            Soak soak{};
            if (water) soak = soak_at((i + 0.5f) / pw, (j + 0.5f) / ph);
            if (have_paper) {
                sample(*m.paper, m.paper_w, m.paper_h, (i + 0.5f) / sc, (j + 0.5f) / sc, base);
            } else {
                const bool line = std::fmod((j + 0.5f) / sc, 16.0f) < 1.0f / sc + 0.6f;
                const float r = line ? 93.f : 103.f, g = line ? 95.f : 105.f, b = line ? 109.f : 122.f;
                base[0] = r, base[1] = g, base[2] = b, base[3] = 255.0f;
            }
            if (m.hide_paper) {
                // v0.10.65 (asked: "hide the note texture on the minimap"): the drawing alone, fading out towards the area's edge, on a
                // shade so that its lines read on bright ground
                const float ex = std::min(i + 0.5f, pw - i - 0.5f) / (ph * 0.10f), ey = std::min(j + 0.5f, ph - j - 0.5f) / (ph * 0.10f);
                const float in = std::clamp(ex, 0.0f, 1.0f) * std::clamp(ey, 0.0f, 1.0f), show = in * in * (3.0f - 2.0f * in);
                const float dx = (i + 0.5f - ax) / k, dy = (j + 0.5f - ay) / k;
                float ink[4];
                sample(art, 640, 448, m.hero_x + dx * cs - dy * sn, m.hero_y + dx * sn + dy * cs, ink);
                const float ia = ink[3] / 255.0f, shade = 0.46f, a = ia + shade * (1.0f - ia);
                // the drawing is black pencil for a pale sheet: without it the pencil turns pale (the coloured marks keep their colours)
                const float hi = std::max({ink[0], ink[1], ink[2]}), lo = std::min({ink[0], ink[1], ink[2]});
                const float full = std::max(ink[3], 1.0f), pencil = std::clamp((0.55f - hi / full) * 6.0f, 0.0f, 1.0f) * std::clamp((0.22f - (hi - lo) / full) * 10.0f, 0.0f, 1.0f);
                static const float kPale[3] = {232.0f, 230.0f, 214.0f};
                for (int c = 0; c < 3; ++c) ink[c] += (kPale[c] * ia - ink[c]) * pencil;
                if (a * show * 255.0f < 1.0f) continue;
                out.rgba[static_cast<std::size_t>(j) * pw + i] = rgba(static_cast<int>(ink[0] / a), static_cast<int>(ink[1] / a), static_cast<int>(ink[2] / a), static_cast<int>(a * show * 255.0f));
                continue;
            }
            if (base[3] < 1.0f) continue;
            float col[3] = {base[0], base[1], base[2]};   // premultiplied by the sheet's alpha
            if (m.grime > 0.02f) {   // v0.10.69: dust and soot settle on it, thicker towards the folds and the rim
                const float su = (i + 0.5f) / pw, sv = (j + 0.5f) / ph, fold = std::min(std::min(std::fabs(su - 0.5f), std::min(su, 1 - su)), std::min(sv, 1 - sv));
                const float g = std::clamp(m.grime * (0.25f + 0.75f * noise(su * 6.0f, sv * 6.0f, 31)) * (0.45f + 0.55f * std::exp(-fold * 9.0f)) + (noise(su * 70.0f, sv * 70.0f, 32) > 1.0f - 0.22f * m.grime ? 0.35f * m.grime : 0.0f), 0.0f, 0.75f);
                const float tone[3] = {70.0f, 63.0f, 56.0f};
                for (int c = 0; c < 3; ++c) col[c] += (tone[c] * base[3] / 255.0f - col[c]) * g * 0.8f;
            }
            if (water) {
                const float dark = 1.0f - (0.24f * soak.wet + 0.16f * std::min(soak.raw, 1.0f)) * (1.0f - 0.7f * soak.ice) - 0.13f * soak.rim, wavy = 1.0f + soak.wave * (0.85f * soak.wet + 0.25f);
                const float tint[3] = {1.0f - 0.05f * soak.wet - 0.02f * soak.old, 1.0f - 0.01f * soak.wet - 0.09f * soak.old, 1.0f + 0.03f * soak.wet - 0.22f * soak.old};
                for (int c = 0; c < 3; ++c) col[c] = std::clamp(col[c] * dark * wavy * tint[c] * (1.0f - 0.10f * soak.old), 0.0f, base[3]);
            }
            if (base[3] > 250.0f) {
                // the drawing, turned around the hero: screen (dx, dy) from his place is page hero + R(angle) (dx, dy) / k
                const float dx = (i + 0.5f - ax) / k, dy = (j + 0.5f - ay) / k;
                const float u = m.hero_x + dx * cs - dy * sn, v = m.hero_y + dx * sn + dy * cs;
                float ink[4];
                sample(art, 640, 448, u, v, ink);
                if (soak.wet > 0.05f) {   // the pencil runs a little where it is soaked
                    float ran[4];
                    const float r = 1.6f * soak.wet, a1 = 6.28f * noise(i * 0.09f, j * 0.09f, 6);
                    sample(art, 640, 448, u + r * std::cos(a1), v + r * std::sin(a1), ran);
                    for (int c = 0; c < 4; ++c) ink[c] += (std::max(ink[c] * 0.80f, ran[c] * 0.55f) - ink[c]) * soak.wet * (ink[3] >= ran[3] ? 0.6f : 1.0f);
                }
                const float ia = ink[3] / 255.0f;
                for (int c = 0; c < 3; ++c) col[c] = ink[c] + col[c] * (1.0f - ia);
            }
            if (soak.ice > 0.03f) {   // v0.10.69: frost: plates of short crystals, each plate lying its own way; thick at the rim, thin over the drawing
                const float su = (i + 0.5f) / ph, sv = (j + 0.5f) / ph, gx = su * 7.0f + 1.1f * (noise(su * 9.0f, sv * 9.0f, 44) - 0.5f), gy = sv * 7.0f + 1.1f * (noise(su * 9.0f, sv * 9.0f, 45) - 0.5f);
                const int cx = static_cast<int>(std::floor(gx)), cy = static_cast<int>(std::floor(gy));
                float f1 = 9.0f, f2 = 9.0f, lie[2] = {0.0f, 0.0f};
                for (int q = -1; q <= 1; ++q)
                    for (int p = -1; p <= 1; ++p) {
                        const float d = std::hypot(cx + p + hash(cx + p, cy + q, 46) - gx, cy + q + hash(cx + p, cy + q, 47) - gy), a = 3.14159f * hash(cx + p, cy + q, 48);
                        if (d < f1) f2 = f1, lie[1] = lie[0], f1 = d, lie[0] = a; else if (d < f2) f2 = d, lie[1] = a;
                    }
                const auto fibre_at = [&](float a) {
                    const float c = std::cos(a), s2 = std::sin(a), a1 = su * c + sv * s2, a2 = sv * c - su * s2;
                    return 0.6f * noise(a1 * 14.0f, a2 * 58.0f, 42) + 0.4f * noise(a1 * 34.0f, a2 * 120.0f, 43);
                };
                const float over = 0.5f * (1.0f - step01(0.0f, 0.35f, f2 - f1)), one = fibre_at(lie[0]), fibre = over > 0.02f ? one + (fibre_at(lie[1]) - one) * over : one;
                const float edge = std::min(std::min(su * ph / pw, 1.0f - su * ph / pw), std::min(sv, 1.0f - sv)), thick = 0.38f + 0.62f * std::exp(-edge * 13.0f);
                const float body = step01(0.30f, 0.95f, soak.ice * 1.05f + (fibre - 0.5f) * 0.9f) * thick, tone[3] = {186.0f, 204.0f, 226.0f};
                for (int c = 0; c < 3; ++c) col[c] += (std::min(255.0f, tone[c] * (0.70f + 0.45f * fibre)) * base[3] / 255.0f - col[c]) * body * 0.85f;
            }
            if (base[3] > 250.0f && snow > 0.02f) {   // snow along its top edge and in the corners, a few flakes elsewhere
                const float su = (i + 0.5f) / pw, sv = (j + 0.5f) / ph, lump = noise(su * 6.0f, 0.5f, 16) * 0.55f + noise(su * 15.0f, 0.5f, 17) * 0.30f + noise(su * 41.0f, sv * 41.0f, 21) * 0.15f;
                const float deep = snow * (0.004f + 0.115f * lump * lump * 1.6f + 0.07f * std::exp(-std::min(su, 1 - su) * 14.0f));
                float white = 1.0f - step01(deep - 0.010f, deep + 0.012f, sv);
                const float foot = 1.0f - sv - 0.09f;   // (the torn lower edge holds none; the sides a little)
                white = std::max(white, (1.0f - step01(0.0f, 0.016f, std::min(su, 1 - su) - snow * 0.018f * lump)) * snow * (foot > 0.0f ? 1.0f : 0.0f));
                const float cell = ph / 11.0f, gx = (i + 0.5f) / cell, gy = (j + 0.5f) / cell;
                const int cx = static_cast<int>(gx), cy = static_cast<int>(gy);
                if (hash(cx, cy, 18) < snow * 0.42f) {   // (flakes and small clumps, each its own size, anywhere in its square)
                    const float big = hash(cx, cy, 22), r = 0.05f + 0.17f * big * big;
                    const float d = std::hypot(gx - cx - 0.22f - 0.56f * hash(cx, cy, 23), gy - cy - 0.22f - 0.56f * hash(cx, cy, 24)) / r + 1.1f * (noise(gx * 9, gy * 9, 19) - 0.5f);
                    white = std::max(white, 0.80f * (1.0f - step01(0.35f, 1.05f, d)));
                }
                const float shade = 0.80f + 0.20f * noise(i * 0.35f, j * 0.35f, 20) - 0.18f * step01(deep - 0.02f, deep + 0.01f, sv);
                const float tone[3] = {222.0f, 231.0f, 243.0f};
                for (int c = 0; c < 3; ++c) col[c] += (std::min(tone[c] * shade, 255.0f) - col[c]) * white * 0.94f;
            }
            const float a = base[3] / 255.0f * (1.0f - 0.10f * soak.wet);
            for (float &c : col) c *= base[3] > 0.0f ? a / (base[3] / 255.0f) : 0.0f;
            const int oa = static_cast<int>(alpha * a);
            out.rgba[static_cast<std::size_t>(j) * pw + i] =
                rgba(static_cast<int>(col[0] / std::max(a, 1e-3f)), static_cast<int>(col[1] / std::max(a, 1e-3f)),
                     static_cast<int>(col[2] / std::max(a, 1e-3f)), oa);
        }
    // the beads standing on it: each a little lens over what is drawn below it, dark at its upper rim, lit at its lower one, with its shadow
    if (water && !water->beads.empty()) {
        const std::vector<std::uint32_t> under = out.rgba;
        for (const ui_water::Bead &b : water->beads) {
            const float r = b.r * ph, bx = b.x * pw, by = b.y * ph, tall = 1.0f + std::min(0.9f, b.vel * 7.0f);
            if (r < 0.7f) continue;
            for (int j = std::max(0, static_cast<int>(by - r * tall - 2)); j < std::min(ph, static_cast<int>(by + r * 1.7f + 2)); ++j)
                for (int i = std::max(0, static_cast<int>(bx - r - 2)); i < std::min(pw, static_cast<int>(bx + r * 1.5f + 2)); ++i) {
                    std::uint32_t &px = out.rgba[static_cast<std::size_t>(j) * pw + i];
                    if ((px >> 24) < 200) continue;
                    float qx = (i + 0.5f - bx) / r, qy = (j + 0.5f - by) / r;
                    const float sd = std::hypot(qx - 0.18f, qy - 0.30f);
                    if (qy < 0) qy /= tall, qx *= 1.0f + (tall - 1.0f) * 0.8f * std::min(-qy, 1.0f);
                    const float lean = std::atan2(qy, qx), shape = 1.0f + 0.07f * std::cos(2 * lean + b.seed * 43.0f) + 0.04f * std::cos(3 * lean + b.seed * 71.0f), d = std::hypot(qx, qy) / shape;
                    const float body = 1.0f - step01(1.0f - 1.2f / std::max(r, 1.3f), 1.0f + 0.5f / std::max(r, 1.0f), d), shadow = (1.0f - body) * (1.0f - step01(0.75f, 1.25f, sd)) * 0.30f;
                    if (body <= 0.0f && shadow <= 0.0f) continue;
                    const float bend = 0.55f * d * d;
                    const int ui = std::clamp(static_cast<int>(bx + qx * r * (1.0f - bend)), 0, pw - 1), uj = std::clamp(static_cast<int>(by + qy * r * (1.0f - bend)), 0, ph - 1);
                    const std::uint32_t seen = under[static_cast<std::size_t>(uj) * pw + ui];
                    const float glint = 1.0f - step01(0.06f, 0.34f, std::hypot(qx + 0.34f, qy + 0.40f)), rim = step01(0.45f, 1.0f, d);
                    const float frosty = b.ice * (0.55f + 0.45f * noise(i * 0.55f, j * 0.55f, 51));
                    int o[3];
                    for (int c = 0; c < 3; ++c) {
                        const float was_ = static_cast<float>((px >> (8 * c)) & 0xFF);
                        float in = static_cast<float>((seen >> (8 * c)) & 0xFF) * (0.95f + rim * 0.38f * qy) + glint * (c == 2 ? 118.0f : 106.0f) * (1.0f - 0.6f * b.ice) + rim * std::max(0.0f, qy) * 14.0f;
                        in += ((c == 2 ? 228.0f : c == 1 ? 212.0f : 200.0f) * (0.80f + 0.16f * rim) - in) * frosty * 0.72f;
                        o[c] = std::clamp(static_cast<int>(was_ * (1.0f - shadow) * (1.0f - body) + in * body), 0, 255);
                    }
                    px = rgba(o[0], o[1], o[2], static_cast<int>(px >> 24));
                }
        }
    }
    // the hero as the map screen draws him: its ring (13100) where he stands, its arrow (13101) beside it where he faces, at the
    // map's scale (the procedural ones when the disc's are missing)
    const float unit = std::max(0.9f, k * 1.0f);
    const float t = m.face - m.angle;   // the hero's facing on the screen
    const float fx = std::sin(t), fy = -std::cos(t);
    const auto blit = [&](const Tex &tx, int u0, int v0, int u1, int v1, float cxp, float cyp, float scale, float turn) {
        const float w = (u1 - u0) * scale, h = (v1 - v0) * scale, c = std::cos(turn), s2 = std::sin(turn), r = std::hypot(w, h) * 0.5f + 1;
        for (int j = std::max(0, static_cast<int>(cyp - r)); j < std::min(ph, static_cast<int>(cyp + r) + 1); ++j)
            for (int i = std::max(0, static_cast<int>(cxp - r)); i < std::min(pw, static_cast<int>(cxp + r) + 1); ++i) {
                const float dx = i + 0.5f - cxp, dy = j + 0.5f - cyp, lx = dx * c + dy * s2, ly = -dx * s2 + dy * c;
                const float u = u0 + (lx / w + 0.5f) * (u1 - u0), v = v0 + (ly / h + 0.5f) * (v1 - v0);
                if (u < u0 || v < v0 || u >= u1 || v >= v1) continue;
                const std::uint32_t src = tx.px[static_cast<std::size_t>(std::min(static_cast<int>(v), tx.h - 1)) * tx.w + std::min(static_cast<int>(u), tx.w - 1)];
                const float a = (src >> 24) / 255.0f;
                if (a <= 0) continue;
                std::uint32_t &d = out.rgba[static_cast<std::size_t>(j) * pw + i];
                const float da = (d >> 24) / 255.0f, oa = a + da * (1 - a);
                int o[3];
                for (int q = 0; q < 3; ++q) o[q] = static_cast<int>((((src >> (8 * q)) & 0xFF) * a + ((d >> (8 * q)) & 0xFF) * da * (1 - a)) / std::max(oa, 1e-4f));
                d = rgba(o[0], o[1], o[2], static_cast<int>(oa * 255));
            }
    };
    if (m.ring && m.arrow) {
        blit(*m.ring, 0, 0, std::min(32, m.ring->w), std::min(32, m.ring->h), ax, ay, unit * 0.55f, 0.0f);
        blit(*m.arrow, 1, 1, std::min(15, m.arrow->w), std::min(23, m.arrow->h), ax + fx * 14.0f * unit * 0.8f, ay + fy * 14.0f * unit * 0.8f, unit * 0.8f, t);
    }
    Canvas cv{out};
    // v0.10.60: the points' names beside their notes, at the screen's size (the notes' own words are a few pixels at the map's scale).
    place_live_map_names(m, out, pw, ph, bar_h, ax, ay, cs, sn, k, s);
    // north: the map screen's compass (13306) in the sheet's top left corner, turning with the drawing
    if (m.compass && m.compass->w > 0) {
        const float cs2 = std::max(24.0f, ph * 0.16f) / std::max(m.compass->w, m.compass->h);
        blit(*m.compass, 0, 0, m.compass->w, m.compass->h, pw * 0.13f, bar_h + ph * 0.11f, cs2, -m.angle);
    } else {
        const float nx = -std::sin(m.angle), ny = -std::cos(m.angle), rr = std::min(pw, ph) * 0.40f;
        const int x = std::clamp(static_cast<int>(ax + nx * rr) - 3 * s, 2, pw - 9 * s), y = std::clamp(static_cast<int>(ay + ny * rr) - 4 * s, 2, ph - 12 * s);
        cv.fill(x - s, y - s, 8 * s, 11 * s, rgba(200, 40, 40, 220));
        cv.text(x, y, s, "N", rgba(255, 255, 255, 255));
    }
    // the floor's name on the map screen's title bar (13301), at the top
    if (!m.title.empty()) {
        const int tw = m.title_art && m.title_art->h > 0 ? static_cast<int>(m.title_art->w * (bar_h * 0.92f / m.title_art->h)) : shown_text_width(s, m.title);
        const int bw = std::min(pw, tw + 24 * s);
        if (m.bar && m.bar->w > 0) {
            for (int j = 0; j < bar_h; ++j)
                for (int i = 0; i < bw; ++i) {
                    const int u = m.bar->w - 1 - static_cast<int>((bw - 1 - i) * static_cast<float>(m.bar->w) / std::max(bw, 1) * 0.999f);
                    const int v = std::min(m.bar->h - 1, j * m.bar->h / bar_h);
                    const std::uint32_t src = m.bar->px[static_cast<std::size_t>(v) * m.bar->w + std::clamp(u, 0, m.bar->w - 1)];
                    const int a = static_cast<int>((src >> 24) * alpha / 255);
                    if (a > 0) out.rgba[static_cast<std::size_t>(j) * pw + (pw - bw + i)] = (src & 0x00FFFFFFu) | (static_cast<std::uint32_t>(a) << 24);
                }
        } else {
            cv.fill(pw - bw, 0, bw, bar_h, rgba(16, 64, 89, std::max(180, alpha)));
        }
        if (m.title_art && m.title_art->w > 0) {
            // v0.10.29: in the game's own font, as the map screen writes it (its letters 20 of 24 pixels on a 448-line screen)
            const float sc = bar_h * 0.92f / m.title_art->h;
            const int tw2 = static_cast<int>(m.title_art->w * sc);
            for (int j = 0; j < bar_h; ++j)
                for (int i = 0; i < tw2 && pw - tw2 - 6 * s + i >= 0; ++i) {
                    const int u = std::min(m.title_art->w - 1, static_cast<int>((i + 0.5f) / sc)), v = std::min(m.title_art->h - 1, static_cast<int>((j + 0.5f - bar_h * 0.04f) / sc));
                    if (v < 0) continue;
                    const std::uint32_t src = m.title_art->px[static_cast<std::size_t>(v) * m.title_art->w + u];
                    const int a = static_cast<int>((src >> 24) * alpha / 255);
                    if (a <= 0) continue;
                    std::uint32_t &d = out.rgba[static_cast<std::size_t>(j) * pw + (pw - tw2 - 6 * s + i)];
                    const float fa = a / 255.0f, da = (d >> 24) / 255.0f, oa = fa + da * (1 - fa);
                    int o[3];
                    for (int q = 0; q < 3; ++q) o[q] = static_cast<int>((((src >> (8 * q)) & 0xFF) * fa + ((d >> (8 * q)) & 0xFF) * da * (1 - fa)) / std::max(oa, 1e-4f));
                    d = rgba(o[0], o[1], o[2], static_cast<int>(oa * 255));
                }
        } else {
            cv.text(pw - tw - 8 * s, (bar_h - 9 * s) / 2, s, m.title, rgba(230, 236, 240, alpha));
        }
    }
    const int fade = std::clamp(m.opacity, 0, 100);
    if (fade < 100)
        for (std::uint32_t &px : out.rgba) px = (px & 0x00FFFFFFu) | (static_cast<std::uint32_t>((px >> 24) * fade / 100) << 24);
}

void Menu::draw_debug_menu(int window_width, int window_height, int cursor, Picture &out) {
    static const char *const kLines[] = {"MAP SELECT", "SOUND TEST", "EXIT"};
    static const char *const kWhat[] = {"Pick an area, a map and a gate, and go there", "Not in the released game: it does nothing",
                                        "Back to the start (the logos)"};
    static const char kHint[] = "Up / Down: choose    Cross or Circle: go    F1: the PC menu";
    out.x = 0, out.y = 0, out.width = std::max(1, window_width), out.height = std::max(1, window_height);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, (kPanel & 0x00FFFFFFu) | 0xF4000000u);
    Canvas c{out};
    // the scale: the longest line (the hint, 6 pixels a letter) within three quarters of the width, 21 rows of 8 within the height
    const int s = std::clamp(std::min(window_width * 3 / 4 / (static_cast<int>(sizeof kHint) * 6), window_height / 200), 1, 10);
    const int x = std::max(0, (window_width - static_cast<int>(sizeof kHint) * 6 * s) / 2), w = static_cast<int>(sizeof kHint) * 6 * s;
    int y = std::max(0, window_height / 2 - 70 * s);
    c.text(x, y, s * 2, "DEBUG MENU", kTitle);
    y += 20 * s;
    c.text(x, y, s, "The developers' scene select, left on the disc (DEBSEL)", kDim);
    y += 16 * s;
    for (int i = 0; i < 3; ++i) {
        const bool on = i == std::clamp(cursor, 0, 2);
        if (on) c.bar(std::max(0, x - 4 * s), y - 3 * s, std::min(w + 8 * s, window_width - std::max(0, x - 4 * s)), 26 * s, kBar);
        c.text(x, y, s * 3 / 2 > 0 ? s * 3 / 2 : 1, kLines[i], on ? kBarText : kText);
        c.text(x, y + 13 * s, s, kWhat[i], on ? kBarDim : kDim);
        y += 30 * s;
    }
    y += 4 * s;
    c.text(x, y, s, kHint, kDim);
}

void Menu::draw_note(int window_width, int window_height, const std::string &text, Picture &out) {
    const int pad = 5;
    // v0.10.72: a text with lines of its own, or one too long for the window, is broken at its words and the box grows downwards. It fits the
    // window by smaller letters, down to a size that can still be read; past that the last lines are the ones shown (what is being written)
    std::vector<std::string> lines;
    int s = std::clamp(popup_scale(std::max(1, window_height / 240)), 1, 12);
    const bool block = text.find('\n') != std::string::npos;
    const auto split = [&](int cols) {
        lines.clear();
        for (std::size_t at = 0; at <= text.size();) {
            std::size_t end = text.find('\n', at);
            if (end == std::string::npos) end = text.size();
            std::string rest = text.substr(at, end - at);
            while (static_cast<int>(rest.size()) > cols) {
                std::size_t cut = rest.rfind(' ', static_cast<std::size_t>(cols));
                if (cut == std::string::npos || cut < static_cast<std::size_t>(cols) / 3) cut = static_cast<std::size_t>(cols);
                lines.push_back(rest.substr(0, cut));
                rest.erase(0, cut + (cut < rest.size() && rest[cut] == ' ' ? 1 : 0));
            }
            lines.push_back(rest);
            at = end + 1;
        }
    };
    const int least = std::max(1, window_height / 480), room = window_height * 85 / 100;
    int cols = 0, longest = 0;
    for (;; --s) {
        cols = std::max(24, (window_width * 9 / 10 / s - 2 * pad) / 6);
        if (block) cols = std::min(cols, 96);
        split(cols);
        if (s <= least || (lines.size() == 1 || block ? (2 * pad + static_cast<int>(lines.size()) * 10 - 2) * s <= room : false)) break;
    }
    const std::size_t fits = static_cast<std::size_t>(std::max(3, (room / s - 2 * pad + 2) / 10));
    if (lines.size() > fits) lines.erase(lines.begin() + 1, lines.begin() + 1 + static_cast<std::ptrdiff_t>(lines.size() - fits));
    for (const std::string &l : lines) longest = std::max(longest, static_cast<int>(l.size()));
    if (block) longest = std::max(longest, std::min(cols, 84));   // (the box keeps its width while one writes)
    out.width = (2 * pad + longest * 6) * s;
    out.height = (2 * pad + static_cast<int>(lines.size()) * 10 - 2) * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, window_height / 20);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    const int frame = std::max(1, s / 2);
    c.fill(0, 0, out.width, frame, kFrame);
    c.fill(0, out.height - frame, out.width, frame, kFrame);
    c.fill(0, 0, frame, out.height, kFrame);
    c.fill(out.width - frame, 0, frame, out.height, kFrame);
    for (std::size_t i = 0; i < lines.size(); ++i) c.text(pad * s, (pad + static_cast<int>(i) * 10) * s, s, lines[i], block && (i == 0 || i + 1 == lines.size()) ? rgba(186, 186, 182, 255) : kTitle);
}

void Menu::draw_native_label(int x, int y, int w, int h, bool selected, const std::string &text, Picture &out) {
    out.x = x;
    out.y = y;
    out.width = std::max(1, w);
    out.height = std::max(1, h);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0);
    // the line's own fill: a navy that darkens downwards, or the flat steel blue of the chosen line (measured on the screen)
    for (int j = 0; j < out.height; ++j) {
        const float f = out.height > 1 ? static_cast<float>(j) / (out.height - 1) : 0.f;
        const std::uint32_t c = selected ? rgba(54, 102, 134, 255) : rgba(static_cast<int>(33 - 18 * f), static_cast<int>(63 - 28 * f), static_cast<int>(83 - 35 * f), 255);
        for (int i = 0; i < out.width; ++i) out.rgba[static_cast<std::size_t>(j) * out.width + i] = c;
    }
    // the words in the game's font, the height of the game's own (its capitals about 55% of the line)
    const int s = std::max(1, static_cast<int>(std::lround(out.height * 0.55 / 7.0 / 0.47 * 0.47)));
    if (g_font.ok) game_text(out, 0, std::max(0, (out.height - static_cast<int>(19 * game_font_k(s))) / 2 + static_cast<int>(game_font_k(s))), s, text, rgba(236, 242, 250, 255));
}

void Menu::draw_native_values(const std::vector<NativeValue> &values, Picture &out) {
    if (values.empty() || !g_font.ok) { out.width = out.height = 1; out.rgba.assign(1, 0); return; }
    int x0 = 1 << 30, y0 = 1 << 30, x1 = 0, y1 = 0;
    struct Placed { int x, y, s; std::string text; std::uint32_t colour; };
    std::vector<Placed> placed;
    for (const NativeValue &v : values) {
        int s = std::max(1, static_cast<int>(std::lround(v.h * 0.55 / 7.0)));
        std::string text = v.text;
        if (v.max_w > 0) {
            while (s > 1 && game_text_width(s, text) > v.max_w) --s;
            if (game_text_width(s, text) > v.max_w) {
                while (text.size() > 1 && game_text_width(s, text + "..") > v.max_w) text.pop_back();
                text += "..";
            }
        }
        const int tw = game_text_width(s, text);
        const int x = v.left ? v.cx : v.cx - tw / 2, y = v.y + std::max(0, (v.h - static_cast<int>(19 * game_font_k(s))) / 2 + static_cast<int>(game_font_k(s)));
        placed.push_back({x, y, s, text, v.colour ? rgba(static_cast<int>(v.colour >> 24), static_cast<int>((v.colour >> 16) & 0xFF), static_cast<int>((v.colour >> 8) & 0xFF), static_cast<int>(v.colour & 0xFF))
                                               : rgba(22, 40, 58, 255)});
        x0 = std::min(x0, x), y0 = std::min(y0, v.y), x1 = std::max(x1, x + tw + 2), y1 = std::max(y1, v.y + v.h);
    }
    out.x = std::max(0, x0), out.y = std::max(0, y0);
    out.width = std::max(1, x1 - out.x), out.height = std::max(1, y1 - out.y);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0);
    for (const Placed &p : placed) game_text(out, p.x - out.x, p.y - out.y, p.s, p.text, p.colour);   // the game's dark words on a glow (or the colour given)
}

// rawdanger-recomp: over the game's Options screen, at the bottom left: which button opens the PC settings, in the game's look
void Menu::draw_native_hint(int window_width, int window_height, const std::string &text, Picture &out) {
    const int was = g_skin;
    set_skin(2);
    const int pad = 4;
    const int s = std::clamp(window_height / 300, 1, 6);
    const int text_w = g_font.ok ? game_text_width(s, text) : static_cast<int>(text.size()) * 6 * s;
    out.width = text_w + 2 * pad * s + 12 * s;
    out.height = (2 * pad + 8) * s;
    out.x = std::max(0, window_width - out.width - window_width / 40);   // bottom right: the game's own hint line is in the middle
    out.y = std::max(0, window_height - out.height - window_height / 30);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    const int line = std::max(1, s / 2);
    c.box(0, 0, out.width, out.height, line, kFrame);
    // the game's mark before a hint: a small light square
    c.fill(pad * s, (pad + 2) * s, 4 * s, 4 * s, kAlarm);
    c.text(pad * s + 8 * s, pad * s, s, text, kTitle);
    set_skin(was);
}

}  // namespace quickmenu
