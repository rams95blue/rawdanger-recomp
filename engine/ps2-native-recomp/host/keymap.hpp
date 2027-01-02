#pragma once

// The keyboard and mouse layout of a window run (docs/keys.md): which key or mouse button works which button of the console's
// controller, the key file the player can edit (keys.ini), and the key card (the quick menu's Keys entry) made from what is in force.

#include <utility>
#include <cstdint>
#include <string>
#include <vector>

namespace keymap {

// What a key can do. The first 16 are the pad's buttons in the order of the controller layout in window.cpp.
enum Action {
    DpadUp, DpadDown, DpadLeft, DpadRight,
    LeftUp, LeftDown, LeftLeft, LeftRight,      // left stick, pushed all the way
    RightUp, RightDown, RightLeft, RightRight,  // right stick, pushed all the way
    Cross, Circle, Square, Triangle,
    L1, R1, L2, R2, L3, R3,
    Start, Select,
    Roll,  // while held, the direction keys of the left stick push the right stick as well (God of War's evade roll)
    Rage,  // L3 and R3 pressed together, which one key can do and two keys can hardly
    Map,   // rawdanger-recomp v0.10.28: R3, which opens Raw Danger's map in the game (docs/UI.md), on a key of its own (M)
    Help,  // a key for the key card (none by default; the quick menu's Keys entry shows it)
    Menu,  // another key for the quick menu (none by default; F1 always opens it), host/quickmenu.cpp
    ActionCount
};

// An input is a number: a keyboard scancode (SDL's, below 512: the key by its place on the keyboard), or one of these.
constexpr int kMouseLeft = 1000, kMouseMiddle = 1001, kMouseRight = 1002, kMouseX1 = 1003, kMouseX2 = 1004;
constexpr int kWheelUp = 1010, kWheelDown = 1011;

// rawdanger-recomp v0.10.28: a game controller's buttons are rebindable too. A source is SDL's game controller button number
// (0 to kPadTriggerLeft - 1), or one of the two triggers; each source works one pad button (an Action from DpadUp to Select, not the
// sticks) or none (-1). keys.ini: "controller = a:cross b:circle ..." (SDL's button names), written only when it is not the default.
constexpr int kPadButtonCount = 21;                       // SDL_CONTROLLER_BUTTON_MAX of SDL 2.0.14 and later
constexpr int kPadTriggerLeft = kPadButtonCount, kPadTriggerRight = kPadButtonCount + 1;
constexpr int kPadSources = kPadButtonCount + 2;

enum class InputMode : int {
    KeyboardMouse = 0,  // the keyboard, the mouse and a controller together drive port 1
    Controller    = 1,  // only the controller does; the keyboard and the mouse stay out of the game
};

enum class PadBindKind : std::uint8_t {
    None    = 0,
    Button  = 1,
    AxisPos = 2,
    AxisNeg = 3,
};

struct PadBind {
    PadBindKind kind = PadBindKind::None;
    int code = -1;  // SDL_GameControllerButton or SDL_GameControllerAxis
    bool operator==(const PadBind &) const = default;
};

struct Config {
    std::vector<int> inputs[ActionCount];
    int pad[kPadSources];      // rawdanger-recomp: each controller source's pad button (an Action), -1 none
    InputMode input_mode = InputMode::KeyboardMouse;
    std::string controller_port1_guid;
    std::string controller_port1_name;
    PadBind pad_inputs[ActionCount];
    int mouse_stick = 0;       // 0 the mouse moves no stick, 1 it pushes the left stick, 2 the right stick
    double mouse_speed = 1.0;  // 0.1 to 10
    int mouse_invert = 0;      // 0 none, 1 left-right, 2 up-down, 3 both
    int mouse_wheel = 1;       // v0.10.57: keys.ini mouse_wheel = pace | zoom | fov: what the wheel does when no button has it
    double mouse_deadzone = 0; // 0 to 0.9: how far the stick jumps out as soon as the mouse moves
    int look = -1;             // the picture look (F2) written in keys.ini, -1 when the file has no 'look' line
    int scale = 0;             // the inner resolution (1 to 4 times the console's, or kScaleAuto) used at the next start, 0 when the file has no 'scale' line
    int renderer = -1;         // who draws at the next start: 0 classic (the painter), 1 pcsx2 (PCSX2's renderer), -1 when the file has no 'renderer' line
    int sharp_2d = -1;         // how upscaled 2D art is filtered (0 soft, 1 sharp, 2 sharpest) at the next start, -1 when the file has no line
    std::string pace;          // the picture pace ('30', '60', 'off', ...; ps2/pace.hpp) used at the next start, "" when the file has no 'pace' line

    int menu_game_runs = 1;    // rawdanger-recomp: the game goes on behind the quick menu (off: it waits, as before)
    int filter_pass = -1;      // rawdanger-recomp: the post processing in one GPU pass (1) or drawn the game's way (0); -1: as the launcher says
    int field_of_view = 90;    // rawdanger-recomp: the camera's horizontal field of view in degrees (0: the game's, 58 at 16:9, 45 at 4:3; v0.10.37: 90 by default;
                               // v0.10.4: degrees, was % of the game's: an old "field_of_view = 120" is read as per cent and turned into degrees)
    int ambient_occlusion = 1; // rawdanger-recomp: 0 off, 1 light, 2 strong, 3 high (v0.10.36) (the game's depth, before its colour filter)
    // v0.10.36: the picture's effects (keys.ini bloom, depth_of_field, motion_blur, colour_grade, contact_shadows; order of
    // ps2::set_post_effect): bloom off/soft/strong, depth of field off/scenes/always, motion blur off/light/strong, colour grade
    // off/film/cold/warm/bleach/noir, contact shadows off/light/strong
    int post[6] = {0, 0, 0, 0, 1, 0};   // (v0.10.65: contact shadows light by default)   // (v0.10.37: depth of field off by default, was "in scenes"; [5] the characters' shadows: v0.10.57 the game's by default, or improved)
    int menu_size = 1;         // v0.10.69: keys.ini menu_size = normal | large | huge: the F1 menu and its pages
    int wheel_click = 1;       // v0.10.69: keys.ini wheel_click = reset | off: the middle button puts the wheel's zoom or width back
    int water_drips = 1;       // v0.10.69: keys.ini water_drips = improved | game | off: the drops that fall off wet people (1, 0, 2)
    int deband = 1, lamp_shadows = 1, map_dirt = 0;   // v0.10.72: deband = off | on | strong; lamp_shadows = on | off; map_dirt = keep | slow | normal | quick (how soon the map cleans itself)
    int drip_tune[4] = {100, 100, 100, 100};   // v0.10.71: water_drips_size, _length, _light, _amount: percent of the game's
    int popup_size = 1;        // rawdanger-recomp: pop-ups (achievements, notes, the keys on screen): 0 small, 1 normal, 2 large, 3 huge
    int keys_on_screen = 0;    // rawdanger-recomp: the list of the player's keys stays on the screen while playing (F10)
    int pause_unfocused = 0;   // rawdanger-recomp: the quick menu opens (the game waits) when the window goes to the background (v0.10.3: off by default)
    int master_volume = 100;
    int menu_skin = -1;        // rawdanger-recomp: the F1 menu's look: 0 hazard (yellow on black), 1 Japanese (blue on white, the
                               // launcher's Japanese skin); -1 = from the game's language (PS2_LANGUAGE / PS2_MENU_SKIN)
    int reverb = 2;            // rawdanger-recomp: the sound chip's reverb (0 off)
    int sound_space = 0;       // v0.10.35: keys.ini sound_space = off / wide (speakers) / headphones (host/space_sound.cpp)
    int sound_quality = 1;     // v0.10.29: keys.ini sound_quality = high (cubic: the voices read between their samples on a curve) / original (linear)
    int ai_voices = 1;         // rawdanger-recomp v0.10.28: Extra voices on (keys.ini extra_voices, ai_voices before v0.10.29; the launcher reads it at a build)
    int overscan = 0;          // rawdanger-recomp v0.10.29: upstream's overscan crop (keys.ini overscan: off, 3, 5, 7 or 10 per cent)
    int slow_watch = 1;        // v0.10.43: Settings > Debug "Slow watchdog" (keys.ini slow_watch): a report when the game runs slow
    std::string debug_env;     // v0.10.57: Settings > Debug "from the next start" switches (keys.ini debug_env = PS2_HUD_LOG, ...): set to 1 at the start
    int low_res = 0;           // v0.10.42: Settings > Debug "Low resolution for quick tests" (keys.ini low_res): 1x from the start, the heavy effects off
    int record_ask = 1;        // rawdanger-recomp v0.10.28: F9 asks what is tested before it records (keys.ini record_note)
    int record_pictures = 1;   // rawdanger-recomp v0.10.28: F9 recordings keep the pictures (keys.ini record_pictures; off: a few MB)
    int texture_packs = 1;     // rawdanger-recomp v0.10.28: the texture packs in textures\ (keys.ini texture_packs)
    // rawdanger-recomp v0.10.28: the live map in a corner while playing (keys.ini live_map = off / small / medium / large,
    // live_map_zoom = 1 to 3 (1 the map screen's own scale, 2 three quarters, 3 half), live_map_corner = top right / top left / bottom right / bottom left, live_map_opacity = 40 to 100)
    int live_map = 2, live_map_zoom = 1, live_map_corner = 1, live_map_opacity = 100;   // (v0.10.57: top left by default)
    int live_map_name = 1;   // v0.10.57: keys.ini live_map_name = on / off: the floor's name in its bar along the live map's top
    int live_map_labels = 1; // v0.10.60: keys.ini live_map_labels = on / off: the points' names beside their notes
    int live_map_paper = 1;  // v0.10.65: keys.ini live_map_paper = on / off: the paper sheet behind the live map (off: the drawing alone)
    int live_map_notes = 0;  // v0.10.65: keys.ini live_map_notes = hidden / shown: the strip of note paper stuck at each note and point of interest
    int live_map_saves = 0;  // v0.10.65: keys.ini live_map_saves = found / all: the survival points once he has been near them, or every one marked
    // v0.10.64: the names' look: live_map_label_size = small / normal / large / huge, live_map_label_colour = paper / white / yellow / orange /
    // green / cyan, live_map_label_style = band / outline / shadow, live_map_label_range = 5 / 10 / 20 / 40 (metres) or all
    int live_map_label_size = 1, live_map_label_colour = 0, live_map_label_style = 0, live_map_label_range = 0;
    int live_map_turn = 1;   // keys.ini live_map_turn = player (the drawing turns, where he faces is up) / north
    int submit_thread = 0;   // v0.10.64: keys.ini submit_thread = auto / on / off (0 / 1 / 2): pictures handed to the graphics card on a thread of their own, from the next start
    int tile_thread = 0;     // v0.10.29: keys.ini tile_thread = auto / on / off (0 / 1 / 2): the GPU's tile lists built on a helper thread, from the next start
    int fog = 0;             // v0.10.29: keys.ini fog = game / light / off (the GS's distance fog)
    int steady_speed = 1;    // v0.10.65: keys.ini steady_speed = on / off: a lower resolution step while the graphics card cannot hold full speed
    int rain_look = 1;       // v0.10.65: keys.ini rain_look = improved / game (more rain in the air and rings on the ground, or the game's own streaks alone)
    int hand_light = 1;      // v0.10.63: keys.ini hand_light = soft / game (the flashlight's and the lanterns' light per pixel, or flat as the game lays it)
    int crowd_cards = 1;     // v0.10.62: keys.ini crowd_cards = upright / game (the crowd's cut-out people stand, or face the camera as the game draws them)
    int wet_sheen = 1;       // v0.10.29: keys.ini wet_sheen = on / off (the player's clothes glisten as they get wet, with the wet look)
    int rim_light = 1;       // v0.10.29: keys.ini rim_light = off / soft / strong (the characters' edges lit from behind and the side)
    int char_light = 0;      // (v0.10.44: the game's by default, a recording: "the game original looks better") v0.10.29: keys.ini character_light = soft (the game's lights, a wrapped falloff) / game
    int hud_shape = 1;       // v0.10.29: keys.ini hud_shape = 4:3 (the HUD keeps its shape in widescreen) / stretched
    int hud_show = 1;        // v0.10.29: keys.ini hud = always / moving (fades while the hero stands still and nothing needs it) / needed (only while
                             // wet, cold or hurt) / off (0 / 1 / 2 / 3)
    int hud_after = 4;       // v0.10.29: keys.ini hud_after = seconds the HUD stays after he stops (moving) or it is no longer needed: 2 / 4 / 8 / 15
    int live_map_after = 4;  // v0.10.29: keys.ini live_map_after = seconds the live map stays after he stops (live_map_show = moving)
    int live_map_events = 1; // v0.10.29: keys.ini live_map_cutscenes = on / off: the live map also while the game plays a scene (its HUD out)
    int live_map_car = 1;    // v0.10.29: keys.ini live_map_car = on / off: the live map also while driving
    int live_map_show = 1;   // keys.ini live_map_show = moving (shown while he moves, turns or reaches a floor, then fades) / always
    int key_prompts = 1;       // rawdanger-recomp: the game's texts show the keys instead of the PlayStation symbols (0: the symbols)
    int black_bars = 0;        // rawdanger-recomp: the cutscenes' black bars, opacity in % (0: left out, the picture fills the screen; v0.10.29: 0 by default)
    int sharpen = 0;           // rawdanger-recomp: contrast-adaptive sharpening of the picture: 0 off (the picture is crisp by itself since the copy fix), 1 low, 2 medium, 3 high
    int mouse_look = 1;        // rawdanger-recomp: the mouse turns the camera while playing (PS2_MOUSE_LOOK_* from the launcher); 0 off
    int free_camera = 0;       // rawdanger-recomp: the follow camera also where the game has a fixed one (PS2_FREE_CAMERA); off by default
    int anim_layers = 1;       // rawdanger-recomp: the hero breathes, hunches when wet, shivers, leans into turns; snaps smoothed
    int wet_look = 1;          // rawdanger-recomp: the hero looks wet when the clothes are (PS2_HERO_WET, the GPU); 0 off
    int subtitles_jp = 0;      // rawdanger-recomp v0.10.15: the voiced lines' subtitles in Japanese (PS2_SUBTITLES_JP; keys.ini subtitles)
    int first_person_fov = 90; // rawdanger-recomp v0.10.32: the first-person view's field of view in degrees across (0: the game's, as the follow camera's at the PS2's; v0.10.37: 90 by default)
    int boat_steer = 1;        // v0.10.68: keys.ini boat_steer = on / off: forward rows on by itself, sideways turns the boat; off: a tap a stroke, as on the PS2
    int drive_steer = 1;       // v0.10.33: W drives where the car points, A / D turn it; 0: the stick picks the way to go from the camera, as on the PS2
    int drive_back = 1;        // v0.10.32: the stick pulled back reverses the car (Square, the game's brake and reverse); 0: it turns the car round, as on the PS2
    int drive_view = 0, car_windows = 1;   // v0.10.74: the taxi driven from behind (0) or from the driver's seat (1); its windows clear, with the people inside (1), or dark (0)
    int first_person_toggle = 0, first_person_walk = 0;   // v0.10.74: one press keeps the view (off: held, as on the PS2); walk in it (off: he stands still)
    int first_person_body = 1; // v0.10.33: on by default (players looked for it); v0.10.32: the hero's body seen in the first-person view (his head hidden); 0: none, as on the PS2
    int head_follow = 1;       // rawdanger-recomp: the hero's head turns toward where the camera looks (PS2_HEAD_FOLLOW); 0: as on the PS2
    int camera_orbit = 1;      // rawdanger-recomp: up / down on the camera (stick or mouse) circles the hero (PS2_CAMERA_ORBIT); 0: the game's own
    double look_speed = 1.0;   // rawdanger-recomp: how far the mouse look turns (0.2 to 4; 1.0 by default since v0.8.3)
    int window_w = 0, window_h = 0;  // rawdanger-recomp: the window's size from the menu's presets (0: the default)
    int integer_scale = 0;     // rawdanger-recomp: the picture is enlarged by whole numbers only (every console pixel row the same height)
    int ui_weather = 1;        // v0.10.68: keys.ini ui_weather = on / off: rain, snow and warmth show on the live map's paper and the HUD
    int lens_splash = 1;       // v0.10.66: keys.ini lens_splashes = on / off: water near the camera splashes onto the lens
    int lens_size = 1;         // v0.10.66: keys.ini rain_drop_size = small / normal / large
    int lens_rain = 2;         // (v0.10.66: off, light, normal, heavy)
                               //        // rawdanger-recomp: rain drops on the lens while playing (keys.ini rain_on_lens): 0 off, 1 on (how hard
                               // follows the map's rain and its gusts); the old lens_rain line (off / light / heavy) is not read any more
    int fps_limit = 60;        // rawdanger-recomp (v0.10.7): pictures a second with frame generation (60 the console's, 120, 144, 165, 240, 0 no limit)
    int frame_generation = 0;  // rawdanger-recomp (v0.10.5): 0 off, 1 smooth (the camera between the last two game steps), 2 predict (carried on),
                               // 3 follow (v0.10.11: predict while the move is steady, smooth where it changes)
    int graphics_api = 0;      // rawdanger-recomp (v0.10.4): 0 auto (Direct3D 12 on Windows, Vulkan when the resolution needs it), 1 Vulkan, 2 Direct3D 12; at the next start
    int smaa = 0;              // rawdanger-recomp: SMAA 1x on the console picture (anti-aliasing), 0 off, 1 on
    int widescreen = -1;       // the quick menu's widescreen switch: 1 on (16:9), 0 off (4:3), -1 when the file has no 'widescreen' line
    int deinterlace = 0;       // 0 auto (an interlaced picture's two fields blended), 1 off (the field alone), 2 blend (three lines of each picture)
    int bilinear = -1;         // the soft and crisp looks' filter: -1 auto (as the look says), 0 off (nearest), 1 smooth, 2 sharp
    // the quick menu's Sound page (host/sound_out.hpp)
    int volume = 100;               // percent; 100 is the game's own loudness
    bool mute = false;
    bool mute_background = false;   // silent while the window is not in front
    std::string sound_device;       // the output device's name, "" for the system's default
    bool sound_as_it_comes = false; // a game that runs slow: false its sound is stretched, true it plays as it comes, with gaps
};

// The picture looks the F2 key goes through. The number is also the video option bits (ps2/video.hpp): bit 0 smooth edges, bit 1 soft, bit 2 sharp (look 4: cubic enlargement + light sharpening; look 5 = sharp + smooth edges).
constexpr int kLookCount = 8;  // rawdanger-recomp: + FSR 1 (6, 7)
constexpr int kDefaultLook = 0;   // rawdanger-recomp: raw pixels (hard square pixels, only their borders blended when enlarged)
constexpr int kScaleAuto = 9;     // keys.ini scale = auto: the inner resolution that fits the screen, chosen at the start
const char *look_name(int look);           // "Soft + smooth edges", for the title and the key card
const char *look_word(int look);           // the word written in keys.ini
// keys.ini text with its 'look' line set to `look` (other lines untouched; the line is added at the end when missing)
std::string with_look(const std::string &file_text, int look);
// the same for the 'scale' line (the quick menu's resolution, used when the game starts the next time)
std::string with_scale(const std::string &file_text, int scale);
// the same for the 'renderer' line (the quick menu's renderer)
// How a keys.ini starts that the Windows app wrote before the game's first start: it holds nothing but the renderer (app/app.ps1 has the same words).
inline constexpr const char *kAppMark = "# written by the app before the first start";
std::string with_renderer(const std::string &file_text, int renderer);
const char *renderer_word(int renderer);  // "classic", "pcsx2"
// the same for the 'sharp_2d' line (the quick menu's 2D art filter, used when the game starts the next time)
std::string with_sharp_2d(const std::string &file_text, int sharp);
const char *sharp_2d_word(int sharp);  // "soft", "sharp", "sharpest"
std::string with_menu_game_runs(const std::string &file_text, int on);  // the 'menu_game_runs' line
std::string with_popup_size(const std::string &file_text, int size);
std::string with_menu_size(const std::string &file_text, int size);      // v0.10.69
std::string with_wheel_click(const std::string &file_text, int resets);  // v0.10.69
std::string with_water_drips(const std::string &file_text, int style);   // v0.10.69
std::string with_deband(const std::string &file_text, int level);   // v0.10.72
std::string with_lamp_shadows(const std::string &file_text, int on);
std::string with_map_dirt(const std::string &file_text, int pace);
std::string with_drip_tune(const std::string &file_text, int which, int percent);   // v0.10.71
constexpr int kDripLow[4] = {25, 25, 0, 0}, kDripHigh[4] = {300, 300, 200, 100};
std::string with_filter_pass(const std::string &file_text, int fast);
std::string with_field_of_view(const std::string &file_text, int degrees);  // the 'field_of_view' line ("90 deg", or "ps2" for 0)
// rawdanger-recomp: the horizontal fields of view offered (degrees; 0 first: the game's own) and the game's own at an aspect
extern const int kFieldsOfView[];
extern const int kFieldsOfViewCount;
int game_field_of_view(bool widescreen);
std::string with_ambient_occlusion(const std::string &file_text, int level);
std::string with_post_effect(const std::string &file_text, int which, int value);   // v0.10.36: bloom ... contact_shadows lines
const char *post_effect_value(int which, int value);   // its word ("off", "soft" ...)
int post_effect_values(int which);   // how many it has  // the 'ambient_occlusion' line: off / light / strong  // the 'post_processing' line: fast / original    // the 'popup_size' line: small / normal / large / huge
std::string with_keys_on_screen(const std::string &file_text, int on);  // the 'keys_on_screen' line
std::string with_pause_unfocused(const std::string &file_text, int on);  // the 'pause_unfocused' line
std::string with_master_volume(const std::string &file_text, int percent);
std::string with_integer_scale(const std::string &file_text, int on);
std::string with_menu_skin(const std::string &file_text, int skin);
std::string with_reverb(const std::string &file_text, int on);
std::string with_sound_quality(const std::string &file_text, int high);
std::string with_sound_space(const std::string &file_text, int mode);   // v0.10.35   // v0.10.29
std::string with_extra_voices(const std::string &file_text, int on);
std::string with_hud(const std::string &file_text, const Config &config);   // the hud and hud_after lines
const char *hud_word(int mode);   // "always", "moving", "needed", "off"
std::string with_hud_shape(const std::string &file_text, int kept);   // v0.10.29: the 'hud_shape' line (4:3 / stretched)
std::string with_rim_light(const std::string &file_text, int mode);
std::string with_wet_sheen(const std::string &file_text, int on);
std::string with_steady_speed(const std::string &file_text, int on);   // v0.10.65
std::string with_rain_look(const std::string &file_text, int improved);   // v0.10.65
std::string with_hand_light(const std::string &file_text, int soft);   // v0.10.63: the 'hand_light' line (soft / game)
std::string with_crowd_cards(const std::string &file_text, int upright);   // v0.10.62: the 'crowd_cards' line (upright / game)
std::string with_fog(const std::string &file_text, int mode);   // v0.10.29: the 'fog' line (game / light / off)   // v0.10.29: the 'wet_sheen' line (on / off)
std::string with_submit_thread(const std::string &file_text, int mode);   // v0.10.64: the 'submit_thread' line (auto / on / off)
std::string with_tile_thread(const std::string &file_text, int mode);   // v0.10.29: the 'tile_thread' line (auto / on / off)   // v0.10.29: the 'rim_light' line (off / soft / strong)
std::string with_char_light(const std::string &file_text, int soft);   // v0.10.29: the 'character_light' line (soft / game)   // v0.10.29: the 'hud' line (moving / always)   // v0.10.29 (ai_voices before)
std::string with_overscan(const std::string &file_text, int preset);  // the 'overscan' line (off, 3, 5, 7, 10)
std::string with_record_ask(const std::string &file_text, int on);
std::string with_low_res(const std::string &file_text, int on);   // v0.10.42
std::string with_debug_env(const std::string &file_text, const std::string &names);   // v0.10.57
std::string with_slow_watch(const std::string &file_text, int on);   // v0.10.43
std::string with_record_pictures(const std::string &file_text, int on);
std::string with_texture_packs(const std::string &file_text, int on);
std::string with_live_map(const std::string &file_text, const Config &config);   // the four live_map lines
const char *live_map_label_word(int what, int value);   // v0.10.64: 0 the size, 1 the colour, 2 the style (nullptr past the last)
const char *live_map_size_word(int size);    // "off", "small", "medium", "large"
const char *live_map_corner_word(int corner);   // "top right", ...
std::string without_old_roll(const std::string &file_text);
std::string with_new_defaults(const std::string &file_text);   // v0.10.28: old default lines take the new ones, once
// rawdanger-recomp v0.10.28: controller rebinding
bool pad_bindable(int action);                                        // a pad button a controller source can work (D-pad, faces, shoulders, L3/R3, Start, Select)
std::string pad_source_name(int source, bool playstation);            // "A" / "Cross", "LT" / "L2", ...
std::string pad_text(const Config &config, int action, bool playstation);  // the sources working this button: "A", "LB, Paddle 1", "" for none
bool assign_pad(Config &config, int action, int source, bool playstation, std::string &message);  // false: nothing changed (message says why)
bool restore_default_pad(Config &config);                             // true when something changed
std::string with_controller(const std::string &file_text, const Config &config);  // the 'controller' line (removed when default)
std::string with_key_prompts(const std::string &file_text, int on);
std::string with_black_bars(const std::string &file_text, int percent);
std::string with_sharpen(const std::string &file_text, int level);
std::string with_mouse_look(const std::string &file_text, int on);
std::string with_camera_orbit(const std::string &file_text, int on);
std::string with_anim_layers(const std::string &file_text, int on);    // the 'anim_layers' line
std::string with_wet_look(const std::string &file_text, int on);    // the 'wet_look' line
std::string with_head_follow(const std::string &file_text, int on);
std::string with_first_person_fov(const std::string &file_text, int degrees);   // v0.10.32: "first_person_fov = 90 deg" or "ps2"
std::string with_first_person_body(const std::string &file_text, int on);
std::string with_first_person_toggle(const std::string &file_text, int on);   // v0.10.74
std::string with_drive_view(const std::string &file_text, int seat);
std::string with_car_windows(const std::string &file_text, int clear);
std::string with_first_person_walk(const std::string &file_text, int on);
std::string with_drive_back(const std::string &file_text, int on);
std::string with_boat_steer(const std::string &file_text, int on);
std::string with_drive_steer(const std::string &file_text, int on);   // v0.10.33   // v0.10.32: "drive_back = on" / "off"       // v0.10.32: "first_person_body = on" / "off"
std::string with_subtitles(const std::string &file_text, int japanese);   // the 'subtitles' line (english / japanese)
std::string with_free_camera(const std::string &file_text, int on);    // the 'free_camera' line  // the 'camera_orbit' line
std::string with_mouse_speed(const std::string &file_text, double speed);
std::string with_mouse_invert(const std::string &file_text, int invert);
std::string with_mouse_wheel(const std::string &file_text, int mode);   // v0.10.57
const char *mouse_wheel_word(int mode);                                 // "pace", "zoom", "fov"
// rawdanger-recomp: a key's name in at most 3 capitals for the caps drawn in the game's font ("E", "SP", "ML", "F10")
std::string short_input_name(int input);
std::string with_window_size(const std::string &file_text, int w, int h);   // the 'menu_skin' line: hazard / japanese
std::string with_lens_rain(const std::string &file_text, int level);
std::string with_ui_weather(const std::string &file_text, int on);
std::string with_lens_splash(const std::string &file_text, int on);
std::string with_lens_size(const std::string &file_text, int size);
const char *lens_rain_word(int level);
const char *lens_size_word(int size);
std::string with_smaa(const std::string &file_text, int on);
std::string with_graphics_api(const std::string &file_text, int api);
std::string with_frame_generation(const std::string &file_text, int mode);
std::string with_fps_limit(const std::string &file_text, int fps);  // the 'fps_limit' line (60, 120, ..., none)
extern const int kFpsLimits[];
extern const int kFpsLimitsCount;  // the 'frame_generation' line (off, smooth, predict)  // the 'graphics_api' line (auto, vulkan, dx12)  // the 'master_volume' line
// the same for the 'widescreen' line (on / off; the quick menu writes it the moment it switches)
std::string with_widescreen(const std::string &file_text, bool on);
// the same for the 'deinterlace' line (auto / off / blend)
const char *deinterlace_word(int mode);
std::string with_deinterlace(const std::string &file_text, int mode);
// the same for the 'bilinear' line (auto / off / smooth / sharp; -1 to 2)
const char *bilinear_word(int mode);
std::string with_bilinear(const std::string &file_text, int mode);

// the same for the lines of the quick menu's Sound page
std::string with_volume(const std::string &file_text, int percent);
std::string with_mute(const std::string &file_text, bool on);
std::string with_mute_background(const std::string &file_text, bool on);
std::string with_sound_device(const std::string &file_text, const std::string &name);  // "" is written as "default"
std::string with_sound_when_slow(const std::string &file_text, bool as_it_comes);

const char *input_mode_word(InputMode mode);  // "keyboard_mouse", "controller"
const char *input_mode_name(InputMode mode);  // "Keyboard + Mouse", "Controller"
bool parse_input_mode(const std::string &text, InputMode &out);
std::string with_input_mode(const std::string &file_text, InputMode mode);
std::string with_controller_port1(const std::string &file_text, const std::string &guid, const std::string &name);

std::string pad_bind_word(PadBind bind);      // "a", "axis:lefttrigger+", "none" (for keys.ini)
std::string pad_bind_name(PadBind bind);      // "A", "LT", "None" (for UI)
bool parse_pad_bind(const std::string &text, PadBind &out);
std::string with_pad_input(const std::string &file_text, int action, PadBind bind);
std::string pad_row_refusal(int action);  // why this row takes no controller button (the stick directions, Roll); "" when it takes one
bool assign_pad_input(Config &config, int action, PadBind bind, std::vector<int> &changed, std::string &message);
void restore_default_pad_inputs(Config &config, std::vector<int> &changed);

const char *action_name(int action);  // the word used in keys.ini

// The quick menu's "Change keys" page (docs/keys.md): one line for every button of the controller and for roll and rage, in the order of
// keys.ini (the actions 0 to kChangeableCount - 1; help and menu are left to the file).
constexpr int kChangeableCount = Map + 1;
const char *action_label(int action);                      // "Square", "Left stick Up", "Rage (L3 + R3)"
std::string keys_text(const Config &config, int action);   // "Left Mouse", "Space, Enter, Keypad Enter", "none"
// keys.ini text with the line of `action` set to the keys in `config` (other lines, comments included, untouched; the line is added at the end when missing)
std::string with_inputs(const std::string &file_text, int action, const std::vector<int> &inputs);
// Gives `input` (a key or mouse button) to `action`, which loses the keys it had. A button that already had `input` swaps: it gets the keys
// `action` had. Returns false and a reason in `message` when the input belongs to the program. Otherwise `message` says what happened and
// `changed` holds every action whose keys are different now (the one asked for first).
bool assign_input(Config &config, int action, int input, std::vector<int> &changed, std::string &message);
// The keys of the controller's buttons, roll and rage back to the defaults (the mouse and picture lines are not touched). `changed` as above.
void restore_default_inputs(Config &config, std::vector<int> &changed);
Config defaults();

// Reads the text of a key file on top of `config` (which starts as defaults()). Every problem becomes a line in `problems`; the
// line it is about is ignored, the rest still counts.
void parse(const std::string &text, Config &config, std::vector<std::string> &problems);

std::string input_name(int input);              // "Left Shift", "Left Mouse"
std::string default_file_text();                // keys.ini as written on the first start
std::string card_text(const Config &config);    // the lines of the key card
// rawdanger-recomp: the keys on screen (F10): {what, keys} lines, short ("Move", "W A S D"); the mouse's look when it turns the camera
std::vector<std::pair<std::string, std::string>> screen_rows(const Config &config, bool mouse_camera);
// the program's own keys cannot be given to the game: F1, F2, F5, F8, F9, F11
bool is_reserved(int input);

}  // namespace keymap
