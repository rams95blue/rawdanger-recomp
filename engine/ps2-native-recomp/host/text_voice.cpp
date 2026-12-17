// rawdanger-recomp v0.10.27: the dub of the game's unvoiced lines (dub/dub.py text, tools/rd_text_lines.py, dub/README.md).
// NOT READY YET: work in progress (not heard in the game yet; Extra voices are not published yet). Off unless dub\final_text is there.
//
// When a message box opens a line with no voice, the subtitle hook (runtime/src/system.cpp, host call 204) hands over its key,
// "CCCCCCCC-SS": the CRC-32 of its text and its speaker (the player's character for a line with none). If
// PS2_DUB_TEXT\en\KEY.wav (or ja\, with the "Voices: Japanese" option on) is there, it plays over the game's sound until it
// ends, the next line comes, or a voiced line starts. The files are the kit's 16-bit mono WAVs (24 kHz from Qwen3-TTS); they are
// turned into the device's 48 kHz stereo when loaded, on the emulation thread, and mixed on the sound thread.
#include "text_voice.hpp"

#include "recomp_options.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace text_voice {
namespace {

std::filesystem::path g_root;          // dub\final_text ("" off)
std::atomic<bool> g_on{true};
std::atomic<bool> g_log{std::getenv("PS2_TEXT_VOICE_LOG") != nullptr};
std::atomic<int> g_volume{100};        // percent of the line's own level (the kit matched it to the speaker's recorded lines)
std::mutex g_lock;
std::shared_ptr<const std::vector<std::int16_t>> g_playing;   // 48 kHz stereo
std::size_t g_at = 0;                                          // frames played of it
std::string g_last_key;
std::atomic<std::uint64_t> g_played{0}, g_missing{0};

bool japanese_voices() {
    for (const recomp::Section &s : recomp::sections())
        if (s.name == "Voices: Japanese") return s.applied_on();
    return false;
}

// a 16-bit PCM WAV (mono or stereo, any rate) as 48 kHz stereo
bool load(const std::filesystem::path &path, std::vector<std::int16_t> &out) {
    std::FILE *f = ps2::os::open(ps2::os::utf8(path), "rb");
    if (!f) return false;
    std::vector<std::uint8_t> data;
    std::uint8_t buf[65536];
    for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) data.insert(data.end(), buf, buf + n);
    std::fclose(f);
    if (data.size() < 44 || std::memcmp(data.data(), "RIFF", 4) || std::memcmp(data.data() + 8, "WAVE", 4)) return false;
    int channels = 0, rate = 0, bits = 0;
    const std::uint8_t *pcm = nullptr;
    std::size_t bytes = 0;
    for (std::size_t at = 12; at + 8 <= data.size();) {
        const std::uint32_t size = data[at + 4] | data[at + 5] << 8 | data[at + 6] << 16 | static_cast<std::uint32_t>(data[at + 7]) << 24;
        if (!std::memcmp(data.data() + at, "fmt ", 4) && at + 24 <= data.size()) {
            channels = data[at + 10] | data[at + 11] << 8;
            rate = static_cast<int>(data[at + 12] | data[at + 13] << 8 | data[at + 14] << 16 | static_cast<std::uint32_t>(data[at + 15]) << 24);
            bits = data[at + 22] | data[at + 23] << 8;
        } else if (!std::memcmp(data.data() + at, "data", 4)) {
            pcm = data.data() + at + 8;
            bytes = std::min<std::size_t>(size, data.size() - at - 8);
            break;
        }
        at += 8 + size + (size & 1);
    }
    if (!pcm || bits != 16 || channels < 1 || channels > 2 || rate < 8000) return false;
    const std::size_t frames = bytes / (2u * static_cast<std::size_t>(channels));
    const double step = static_cast<double>(rate) / 48000.0;
    const std::size_t outframes = static_cast<std::size_t>(static_cast<double>(frames) / step);
    out.assign(outframes * 2, 0);
    const auto sample = [&](std::size_t i, int ch) {
        const std::uint8_t *p = pcm + (i * static_cast<std::size_t>(channels) + static_cast<std::size_t>(ch % channels)) * 2;
        return static_cast<float>(static_cast<std::int16_t>(p[0] | p[1] << 8));
    };
    for (std::size_t o = 0; o < outframes; ++o) {
        const double x = static_cast<double>(o) * step;
        const std::size_t i = static_cast<std::size_t>(x);
        const float t = static_cast<float>(x - static_cast<double>(i));
        for (int ch = 0; ch < 2; ++ch) {
            const float a = sample(std::min(i, frames - 1), ch), b = sample(std::min(i + 1, frames - 1), ch);
            out[o * 2 + static_cast<std::size_t>(ch)] = static_cast<std::int16_t>(a + (b - a) * t);
        }
    }
    return true;
}

void on_key(const char *key) {
    const std::string k = key ? key : "";
    if (k.empty() || !g_on.load(std::memory_order_relaxed) || g_root.empty()) {
        std::lock_guard<std::mutex> hold(g_lock);
        g_playing.reset();
        g_last_key.clear();
        return;
    }
    const char *lang = japanese_voices() ? "ja" : "en";
    const std::filesystem::path file = g_root / lang / (k + ".wav");
    auto samples = std::make_shared<std::vector<std::int16_t>>();
    const bool ok = load(file, *samples);
    if (g_log.load(std::memory_order_relaxed))
        std::fprintf(stderr, "[text-voice] %s %s: %s\n", lang, k.c_str(), ok ? "playing" : "no dub for it");
    (ok ? g_played : g_missing).fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> hold(g_lock);
    g_playing = ok ? std::shared_ptr<const std::vector<std::int16_t>>(samples) : nullptr;
    g_at = 0;
    g_last_key = k;
}

}  // namespace

void init() {
    const std::string dir = ps2::os::env("PS2_DUB_TEXT");
    std::error_code error;
    if (dir.empty() || !std::filesystem::is_directory(ps2::os::path(dir), error)) return;
    g_root = ps2::os::path(dir);
    std::size_t en = 0, ja = 0;
    for (const char *lang : {"en", "ja"}) {
        std::size_t &n = lang[0] == 'e' ? en : ja;
        for (const auto &e : std::filesystem::directory_iterator(g_root / lang, error))
            if (e.path().extension() == ".wav") ++n;
    }
    std::fprintf(stderr, "[text-voice] dub of unvoiced lines: %zu English, %zu Japanese in %s\n", en, ja, dir.c_str());
    ps2::set_text_voice(&on_key);
}

void mix(std::int16_t *stereo, std::size_t frames) {
    std::shared_ptr<const std::vector<std::int16_t>> now;
    std::size_t at;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        if (!g_playing) return;
        now = g_playing;
        at = g_at;
        g_at = std::min(at + frames, now->size() / 2);
        if (g_at * 2 >= now->size()) g_playing.reset();
    }
    const int volume = g_volume.load(std::memory_order_relaxed);
    const std::size_t n = std::min(frames, now->size() / 2 - at);
    for (std::size_t i = 0; i < n * 2; ++i) {
        const int v = stereo[i] + (*now)[at * 2 + i] * volume / 100;
        stereo[i] = static_cast<std::int16_t>(std::clamp(v, -32768, 32767));
    }
}

bool available() { return !g_root.empty(); }
bool on() { return g_on.load(); }
void set_on(bool v) {
    g_on = v;
    if (!v) on_key("");
}
bool log() { return g_log.load(); }
void set_log(bool v) { g_log = v; }
std::uint64_t played() { return g_played.load(); }
std::uint64_t missing() { return g_missing.load(); }

}  // namespace text_voice
