#pragma once
// rawdanger-recomp (v0.10.65): the place's own echo (keys.ini room_echo). The game asks the sound chip for next to no reverb; this adds
// one on the PC's side for the chip's voices (steps, doors, shouts, things falling: not the streamed music), shaped by where the hero
// is: early reflections as far apart as the walls are, then a tail of eight delay lines fed into each other (a Hadamard mix: each
// reflection becomes eight), dulled as the walls dull it. Nothing here goes back into the machine: the game's sound memory and a
// recording's replay do not change with it.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace ps2::env_reverb {
struct Place {
    float wet = 0.0f;       // the tail's loudness against the dry sound
    float early = 0.0f;     // the first reflections'
    float seconds = 0.6f;   // how long until the tail is a thousandth
    float bright = 4000.0f; // the tail's highs, Hz
    float metres = 5.0f;    // how far the walls are
};
inline std::atomic<float> g_want[5] = {{0.0f}, {0.0f}, {0.6f}, {4000.0f}, {5.0f}};
inline void set(const Place &p) {
    const float v[5] = {p.wet, p.early, p.seconds, p.bright, p.metres};
    for (int i = 0; i < 5; ++i)
        if (std::isfinite(v[i])) g_want[i].store(v[i], std::memory_order_relaxed);   // (v0.10.67: one that is not a number would stay in the tail for good)
}

class Engine {
public:
    // send: the voices, left and right (16-bit range); adds the echo to out
    void run(const float (*send)[32], float (*out)[32], unsigned n) {
        float w[5];
        for (int i = 0; i < 5; ++i) w[i] = g_want[i].load(std::memory_order_relaxed);
        if (w[0] <= 0.0f && w[1] <= 0.0f && wet_ < 0.0005f && early_ < 0.0005f) { idle_ = true; return; }
        if (idle_) { std::memset(line_, 0, sizeof line_), std::memset(past_, 0, sizeof past_), std::memset(low_, 0, sizeof low_); idle_ = false, metres_ = next_ = w[4], cross_ = 1.0f; }
        const float ease = 1.0f - std::exp(-static_cast<float>(n) / (48000.0f * 0.9f));   // from one place into the next in a second or two
        wet_ += (w[0] - wet_) * ease, early_ += (w[1] - early_) * ease, seconds_ += (w[2] - seconds_) * ease, bright_ += (w[3] - bright_) * ease;
        if (cross_ >= 1.0f && std::fabs(w[4] - next_) > 0.15f * next_) metres_ = next_, next_ = w[4], cross_ = 0.0f;
        const float a = 1.0f - std::exp(-6.2831853f * bright_ / 48000.0f);
        float gain[8];
        for (int i = 0; i < 8; ++i) gain[i] = std::pow(10.0f, -3.0f * static_cast<float>(kLength[i]) / (48000.0f * std::max(seconds_, 0.1f)));
        int before[2][kTaps][2];
        for (int s = 0; s < 2; ++s)
            for (int k = 0; k < kTaps; ++k)
                for (int e = 0; e < 2; ++e) {
                    const float ms = kWay[k][e] * (s ? next_ : metres_) * 2.0f / 343.0f * 1000.0f;
                    before[s][k][e] = static_cast<int>(std::fmin(std::fmax(ms, 1.0f), 160.0f) * 48.0f);
                }
        for (unsigned i = 0; i < n; ++i) {
            at_ = (at_ + 1) & (kPast - 1);
            past_[0][at_] = send[0][i], past_[1][at_] = send[1][i];
            if (cross_ < 1.0f) cross_ = std::fmin(1.0f, cross_ + 1.0f / 14400.0f);
            float first[2] = {};
            for (int k = 0; k < kTaps; ++k)
                for (int e = 0; e < 2; ++e) {
                    const float far = past_[e ^ (k & 1)][(at_ - before[1][k][e]) & (kPast - 1)] * cross_ + (cross_ < 1.0f ? past_[e ^ (k & 1)][(at_ - before[0][k][e]) & (kPast - 1)] * (1.0f - cross_) : 0.0f);
                    first[e] += far * kLoud[k];
                }
            for (int e = 0; e < 2; ++e) dull_[e] += (first[e] - dull_[e]) * std::fmin(1.0f, a * 1.6f), first[e] = dull_[e];
            float x[8], sum[2] = {};
            for (int k = 0; k < 8; ++k) {
                x[k] = line_[k][pos_[k]];
                low_[k] += (x[k] - low_[k]) * a;
                x[k] = low_[k] * gain[k];
                sum[k & 1] += (k & 2 ? -x[k] : x[k]);
            }
            for (int half = 1; half < 8; half *= 2)   // the Hadamard mix
                for (int k = 0; k < 8; ++k)
                    if (!(k & half)) { const float p = x[k], q = x[k | half]; x[k] = (p + q) * 0.70710678f, x[k | half] = (p - q) * 0.70710678f; }
            for (int k = 0; k < 8; ++k) {
                line_[k][pos_[k]] = x[k] + (first[k & 1] * 0.5f + send[k & 1][i] * 0.35f) + 1e-15f;
                if (++pos_[k] >= kLength[k]) pos_[k] = 0;
            }
            for (int e = 0; e < 2; ++e) out[e][i] += sum[e] * wet_ + first[e] * early_;
        }
    }

private:
    static constexpr int kPast = 8192, kTaps = 5;
    static constexpr int kLength[8] = {1423, 1777, 1973, 2099, 2539, 2939, 3271, 3547};   // 30 to 74 ms, no common factor
    static constexpr float kWay[kTaps][2] = {{0.55f, 0.61f}, {0.93f, 0.86f}, {1.27f, 1.38f}, {1.83f, 1.71f}, {2.41f, 2.57f}};
    static constexpr float kLoud[kTaps] = {0.62f, -0.5f, 0.38f, -0.27f, 0.2f};
    float line_[8][3600] = {}, low_[8] = {}, dull_[2] = {}, past_[2][kPast] = {};
    int pos_[8] = {}, at_ = 0;
    float wet_ = 0, early_ = 0, seconds_ = 0.6f, bright_ = 4000.0f, metres_ = 5.0f, next_ = 5.0f, cross_ = 1.0f;
    bool idle_ = true;
};
}  // namespace ps2::env_reverb
