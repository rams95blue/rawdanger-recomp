#pragma once
// rawdanger-recomp: rain drops on the lens while playing (see lens_rain.cpp)
#include <string>
namespace lens_rain {
void set_level(int level);   // 0 off, 1 light, 2 normal, 3 heavy
void set_size(int size);     // v0.10.66: the drops: 0 small, 1 normal, 2 large
int level();
void set_air(bool on, float focal_x, float focal_y);   // v0.10.65: the rain in the air (keys.ini rain_look), and the picture's focal lengths in game pixels
void set_splashes(bool on);  // v0.10.66: also from water near the camera
std::string water_text();    // what water is near, for Settings > Debug
std::string near_text();     // v0.10.66: the game's effects near the camera, and what they do to the lens
// v0.10.68: what the weather does to the player's things (0 ... 1): wet, snow lying on them, a fire's warmth, how wet they have been
struct UiFeel { float wet, snow, warm, was, ice, grime; unsigned pattern = 0; };   // (v0.10.74: which pattern of dust and snow)   // (v0.10.69: ice on them, dust and soot)
UiFeel ui_feel();
void set_ui_weather(bool on);
void set_dirt(int pace);     // v0.10.72: the map's dirt and stains go: 0 never, 1 slowly, 2 sooner, 3 quickly
void wipe();                 // now
std::string ui_text();
bool knows_when();           // PS2_LENS_WHEN is set: drops only while the game is playing
void frame(float seconds);   // once per video frame, on the game's thread (reads its memory)
}
