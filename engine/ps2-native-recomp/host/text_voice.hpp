// rawdanger-recomp v0.10.27: the dub of the game's unvoiced lines (host/text_voice.cpp).
#pragma once

#include <cstddef>
#include <cstdint>

namespace text_voice {

void init();                                          // PS2_DUB_TEXT=<dub\final_text>: on when the folder is there
void mix(std::int16_t *stereo, std::size_t frames);   // the sound thread: the line playing, added to the game's 48 kHz stereo
bool available();
bool on();
void set_on(bool v);
bool log();
void set_log(bool v);
std::uint64_t played();
std::uint64_t missing();

}  // namespace text_voice
