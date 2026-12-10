#pragma once
// rawdanger-recomp v0.10.15: Japanese subtitles over the English game (F1 -> Settings -> Sound, "Subtitles").
//
// tools/rd_subtitles.py pairs every voiced line's English and Japanese text by the line's name (MES_aa_bb_cc_nnn_EVE ...) and
// writes subtitles_jp.bin with the Japanese text and the glyphs it needs, taken from the Japanese disc's own font. The game's
// message windows are left to the game; while Japanese is chosen, the window's English text is drawn as spaces (the game reads
// it through a host call, see system.cpp subtitle_call) and the Japanese line is drawn over the same place by the window.
#include <cstdint>
#include <string>
#include <vector>

namespace subtitles_jp {

// subtitles_jp.bin (PS2_SUBTITLES_JP); false when it is missing or not one
bool load(const std::string &path);
bool loaded();

// the Japanese text of a line, or nullptr
const std::string *line(const std::string &name);

// draws one line (UTF-8, '\n' breaks it, its rows from the left) at s times the font's 24 pixels (rows 26 apart, as the game's
// English ones in its 448-line picture): white letters with a dark rim.
// rgba is width x height, row by row (0xAABBGGRR)
// the lines' names in order (Settings > Debug: a test line)
const std::string &name_at(std::size_t i);
std::size_t count();

void render(const std::string &text, float s, std::vector<std::uint32_t> &rgba, int &width, int &height);

}  // namespace subtitles_jp
