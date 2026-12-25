#pragma once
// rawdanger-recomp (v0.10.35): the game's sound made roomier, on the PC's side (after the sound chip, before the volume).
// keys.ini sound_space = off / wide / headphones (Settings > Sound > 3D sound):
//  - wide (speakers): the difference between the two sides made a third louder (the middle a little quieter), so what the game pans
//    sits wider than the two speakers;
//  - headphones: what each ear hears of the other side, late and dulled as round a head (a crossfeed, after Bauer), so the sound
//    stops sitting inside the head; and a few early reflections, as of the walls of a room, stronger under a roof than out in the rain
//    (the lens rain's guess, lens_rain::exposure()).
// 48000 Hz stereo 16-bit, the sound device's thread.
#include <cstddef>
#include <cstdint>

namespace space_sound {
void set_mode(int mode);      // 0 off, 1 wide, 2 headphones
int mode();
void set_exposure(int sky);   // 1 out in the rain, 0 under a roof, -1 / -2 not known (the room's reflections follow it)
void process(std::int16_t *samples, std::size_t frames);
}  // namespace space_sound
