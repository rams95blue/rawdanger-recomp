#include "subtitles_jp.hpp"

#include "ps2/os.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace subtitles_jp {
namespace {

constexpr int kCell = 24;

struct Glyph {
    int advance = kCell;
    std::array<std::uint8_t, kCell * kCell> alpha{};
};

std::unordered_map<std::uint32_t, Glyph> g_glyphs;
std::unordered_map<std::string, std::string> g_lines;
std::vector<std::string> g_names;   // the lines' names in order (Settings > Debug's test line)
bool g_loaded = false;

std::uint32_t u32(const std::vector<std::uint8_t> &d, std::size_t at) {
    return d[at] | (d[at + 1] << 8) | (d[at + 2] << 16) | (static_cast<std::uint32_t>(d[at + 3]) << 24);
}
std::uint32_t u16(const std::vector<std::uint8_t> &d, std::size_t at) { return d[at] | (d[at + 1] << 8); }

// the next code point of a UTF-8 string (a broken byte is taken as itself)
std::uint32_t next_cp(const std::string &s, std::size_t &i) {
    const auto b = [&](std::size_t k) { return static_cast<std::uint8_t>(s[k]); };
    const std::uint8_t c = b(i);
    if (c < 0x80) return ++i, c;
    int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (n == 0 || i + n >= s.size() + 0) {
        ++i;
        return c;
    }
    std::uint32_t cp = c & (0x3F >> n);
    for (int k = 1; k <= n; ++k) cp = (cp << 6) | (b(i + k) & 0x3F);
    i += n + 1;
    return cp;
}

}  // namespace

bool load(const std::string &path) {
    g_loaded = false;
    g_glyphs.clear();
    g_lines.clear();
    g_names.clear();
    std::vector<std::uint8_t> d;
    if (std::FILE *f = ps2::os::open(path, "rb")) {
        std::uint8_t buf[65536];
        std::size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) d.insert(d.end(), buf, buf + n);
        std::fclose(f);
    }
    if (d.size() < 16 || std::memcmp(d.data(), "RDSUBJP1", 8) != 0) {
        if (!path.empty()) std::fprintf(stderr, "[subtitles] %s: not a Japanese subtitles file, the English ones stay\n", path.c_str());
        return false;
    }
    std::size_t at = 8;
    const std::uint32_t glyphs = u32(d, at);
    at += 4;
    for (std::uint32_t i = 0; i < glyphs && at + 5 + kCell * kCell <= d.size(); ++i) {
        Glyph g;
        const std::uint32_t cp = u32(d, at);
        g.advance = d[at + 4];
        std::memcpy(g.alpha.data(), &d[at + 5], g.alpha.size());
        g_glyphs[cp] = g;
        at += 5 + kCell * kCell;
    }
    if (at + 4 > d.size()) return false;
    const std::uint32_t lines = u32(d, at);
    at += 4;
    for (std::uint32_t i = 0; i < lines && at + 2 <= d.size(); ++i) {
        const std::uint32_t ln = u16(d, at);
        if (at + 2 + ln + 2 > d.size()) break;
        std::string name(reinterpret_cast<const char *>(&d[at + 2]), ln);
        at += 2 + ln;
        const std::uint32_t lt = u16(d, at);
        if (at + 2 + lt > d.size()) break;
        g_lines[name] = std::string(reinterpret_cast<const char *>(&d[at + 2]), lt);
        at += 2 + lt;
    }
    for (const auto &kv : g_lines) g_names.push_back(kv.first);
    std::sort(g_names.begin(), g_names.end());
    g_loaded = !g_lines.empty();
    std::fprintf(stderr, "[subtitles] Japanese subtitles: %zu lines, %zu letters (%s)\n", g_lines.size(), g_glyphs.size(), path.c_str());
    return g_loaded;
}

bool loaded() { return g_loaded; }

const std::string *line(const std::string &name) {
    const auto it = g_lines.find(name);
    return it == g_lines.end() ? nullptr : &it->second;
}

void render(const std::string &text, float s, std::vector<std::uint32_t> &rgba, int &width, int &height) {
    s = std::max(0.5f, s);
    // the rows and their widths in font pixels
    std::vector<std::vector<std::uint32_t>> rows(1);
    for (std::size_t i = 0; i < text.size();) {
        const std::uint32_t cp = next_cp(text, i);
        if (cp == '\n') rows.emplace_back();
        else if (cp != '\r') rows.back().push_back(cp);
    }
    const auto adv = [](std::uint32_t cp) {
        const auto it = g_glyphs.find(cp);
        return it == g_glyphs.end() ? (cp < 0x80 ? 10 : kCell) : it->second.advance;
    };
    int wmax = 0;
    for (const auto &r : rows) {
        int w = 0;
        for (std::uint32_t cp : r) w += adv(cp);
        wmax = std::max(wmax, w);
    }
    const int line_h = kCell + 2, rim = 2;   // the rows 26 pixels apart, as the game's English ones; room for the rim around the letters
    const int fw = wmax + 2 * rim, fh = static_cast<int>(rows.size()) * line_h + 2 * rim;
    // the letters' coverage at the font's size, then a rim of the coverage spread by two pixels
    std::vector<std::uint8_t> cover(static_cast<std::size_t>(fw) * fh, 0), edge(cover.size(), 0);
    for (std::size_t r = 0; r < rows.size(); ++r) {
        int x = rim;   // the rows start at the left, as the game's
        const int y0 = rim + static_cast<int>(r) * line_h;
        for (std::uint32_t cp : rows[r]) {
            const auto it = g_glyphs.find(cp);
            if (it != g_glyphs.end())
                for (int gy = 0; gy < kCell; ++gy)
                    for (int gx = 0; gx < kCell; ++gx) {
                        const std::uint8_t a = it->second.alpha[gy * kCell + gx];
                        if (!a || x + gx >= fw) continue;
                        std::uint8_t &c = cover[static_cast<std::size_t>(y0 + gy) * fw + x + gx];
                        c = std::max(c, a);
                    }
            x += adv(cp);
        }
    }
    for (int y = 0; y < fh; ++y)
        for (int x = 0; x < fw; ++x) {
            std::uint8_t m = 0;
            for (int dy = -rim; dy <= rim; ++dy)
                for (int dx = -rim; dx <= rim; ++dx) {
                    const int xx = x + dx, yy = y + dy;
                    if (xx >= 0 && yy >= 0 && xx < fw && yy < fh) m = std::max(m, cover[static_cast<std::size_t>(yy) * fw + xx]);
                }
            edge[static_cast<std::size_t>(y) * fw + x] = m;
        }
    // enlarged to the picture's size (bilinear: the font's 2-bit edges stay soft)
    width = std::max(1, static_cast<int>(std::lround(fw * s)));
    height = std::max(1, static_cast<int>(std::lround(fh * s)));
    rgba.assign(static_cast<std::size_t>(width) * height, 0u);
    const auto at = [&](const std::vector<std::uint8_t> &m, float fx, float fy) {
        const int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
        const float tx = fx - x0, ty = fy - y0;
        const auto px = [&](int x, int y) { return x < 0 || y < 0 || x >= fw || y >= fh ? 0.0f : static_cast<float>(m[static_cast<std::size_t>(y) * fw + x]); };
        return (px(x0, y0) * (1 - tx) + px(x0 + 1, y0) * tx) * (1 - ty) + (px(x0, y0 + 1) * (1 - tx) + px(x0 + 1, y0 + 1) * tx) * ty;
    };
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const float fx = (x + 0.5f) / s - 0.5f, fy = (y + 0.5f) / s - 0.5f;
            const float c = at(cover, fx, fy), e = at(edge, fx, fy);
            if (c < 1.0f && e < 1.0f) continue;
            // white over a dark rim (the rim's alpha a little lower, as the game's soft shade)
            const float a = std::max(c, e * 0.75f);
            const unsigned A = static_cast<unsigned>(std::clamp(a, 0.0f, 255.0f));
            const unsigned v = a > 0.0f ? static_cast<unsigned>(std::clamp(c * 255.0f / a, 0.0f, 255.0f)) : 0;
            rgba[static_cast<std::size_t>(y) * width + x] = (A << 24) | (v << 16) | (v << 8) | v;
        }
}

const std::string &name_at(std::size_t i) {
    static const std::string none;
    return i < g_names.size() ? g_names[i] : none;
}
std::size_t count() { return g_names.size(); }

}  // namespace subtitles_jp
