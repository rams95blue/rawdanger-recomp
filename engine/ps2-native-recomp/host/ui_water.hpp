#pragma once
// rawdanger-recomp v0.10.69: the water, snow melt and ice that live on the player's things: the live map's sheet and the game's HUD
// (see ui_water.cpp). Stepped on the game's thread (lens_rain::feel), read by the window's.
#include <array>
#include <cstdint>
#include <vector>
namespace ui_water {
constexpr int kGrid = 96;   // the sheet's cells across and down
struct Bead { float x, y, r, ice, seed, vel; };   // on the sheet: 0 ... 1 across and down, the radius a share of its height
struct Sheet {
    std::uint32_t serial = 0;          // goes up when something on it has changed enough to be painted again
    bool any = false;                  // there is something to paint
    std::array<float, kGrid * kGrid> soak{}, stain{}, frost{};
    std::vector<Bead> beads;
};
struct Weather {
    float wet = 0, was = 0, heat = 0, cold = 0, falling = 0;   // 0 ... 1: how wet his things are, have been; a fire; frost in the air; how hard water comes down
};
void step(const Weather &w, float seconds);
void clear();
// v0.10.73: what is on the paper, to put away with its owner and take out again: a byte a cell (soaked, stained, frosted)
constexpr std::size_t kPaper = 3u * kGrid * kGrid;
void put_away(std::uint8_t *to);
void take_out(const std::uint8_t *from);   // null: a clean, dry one
void wipe();                 // v0.10.72: wipes the stains away
void rub(float keep);        // v0.10.74: his sleeve over it: that share of each stain stays
void shuffle(unsigned seed); // v0.10.74: where the drops land from now on
void set_fade(float pace);   // how quickly they go by themselves: 0 never, 1 some minutes
std::uint32_t serial();
bool sheet(Sheet &out);   // a copy for the painter; false: dry, nothing to paint
}
