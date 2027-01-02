#include "keymap.hpp"

#include "ps2/pace.hpp"

#include <SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <map>

namespace keymap {
namespace {

struct Info {
    const char *name;     // the word in keys.ini
    const char *comment;  // the line in keys.ini
};

// One row for every Action, in the order of the enum.
constexpr Info kInfo[ActionCount] = {
    {"dpad_up", "D-pad: the menus, and whatever the game does with it"},
    {"dpad_down", ""},
    {"dpad_left", ""},
    {"dpad_right", ""},
    {"left_up", "left stick (walking): all the way in one direction; two keys make a diagonal"},
    {"left_down", ""},
    {"left_left", ""},
    {"left_right", ""},
    {"right_up", "right stick (the camera)"},
    {"right_down", ""},
    {"right_left", ""},
    {"right_right", ""},
    {"cross", "the four buttons on the right"},
    {"circle", ""},
    {"square", ""},
    {"triangle", ""},
    {"l1", "the four shoulder buttons"},
    {"r1", ""},
    {"l2", ""},
    {"r2", ""},
    {"l3", "the sticks pressed in"},
    {"r3", ""},
    {"start", "Start and Select"},
    {"select", ""},
    {"roll", "roll: while it is held, the walk keys push the right stick as well (for games that evade with the right stick; in Raw\n# Danger the right stick is the camera, so none by default)"},
    {"rage", "one key that presses L3 and R3 together (Raw Danger has no use for it, so none by default)"},
    {"map", "the map (presses R3, which opens the map while playing)"},
    {"help", "a key that shows the key card at once (none by default: F1 opens the quick menu, whose Keys entry shows the card)"},
    {"menu", "another key for the quick menu (none by default: F1 opens it; on a controller: hold Select, then press Start, or press the Guide button)"},
};

constexpr int kScancodes = SDL_NUM_SCANCODES;

std::string squash(const std::string &text) {
    std::string out;
    for (unsigned char c : text)
        if (std::isalnum(c)) out += static_cast<char>(std::tolower(c));
    return out;
}

std::string trim(const std::string &s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

// every name a key or mouse button may be written with, squashed (lower case, letters and digits only) -> input
const std::map<std::string, int> &names() {
    static const std::map<std::string, int> table = [] {
        std::map<std::string, int> t;
        for (int sc = 1; sc < kScancodes; ++sc) {
            const char *name = SDL_GetScancodeName(static_cast<SDL_Scancode>(sc));
            if (name && *name && !squash(name).empty()) t.emplace(squash(name), sc);
        }
        const auto add = [&](const char *name, int input) { t[squash(name)] = input; };
        add("Ctrl", SDL_SCANCODE_LCTRL), add("Control", SDL_SCANCODE_LCTRL), add("Strg", SDL_SCANCODE_LCTRL);
        add("LCtrl", SDL_SCANCODE_LCTRL), add("RCtrl", SDL_SCANCODE_RCTRL);
        add("Shift", SDL_SCANCODE_LSHIFT), add("LShift", SDL_SCANCODE_LSHIFT), add("RShift", SDL_SCANCODE_RSHIFT);
        add("Alt", SDL_SCANCODE_LALT), add("LAlt", SDL_SCANCODE_LALT), add("RAlt", SDL_SCANCODE_RALT);
        add("Enter", SDL_SCANCODE_RETURN), add("Esc", SDL_SCANCODE_ESCAPE), add("Leertaste", SDL_SCANCODE_SPACE);
        add("KPEnter", SDL_SCANCODE_KP_ENTER), add("NumEnter", SDL_SCANCODE_KP_ENTER), add("NumpadEnter", SDL_SCANCODE_KP_ENTER);
        add("Del", SDL_SCANCODE_DELETE), add("Ins", SDL_SCANCODE_INSERT), add("PgUp", SDL_SCANCODE_PAGEUP), add("PgDn", SDL_SCANCODE_PAGEDOWN);
        add("Caps", SDL_SCANCODE_CAPSLOCK), add("Comma", SDL_SCANCODE_COMMA), add("Period", SDL_SCANCODE_PERIOD);
        add("Semicolon", SDL_SCANCODE_SEMICOLON), add("Minus", SDL_SCANCODE_MINUS), add("Plus", SDL_SCANCODE_EQUALS);
        add("Left Mouse", kMouseLeft), add("LMB", kMouseLeft), add("Mouse1", kMouseLeft), add("MouseLeft", kMouseLeft);
        add("Right Mouse", kMouseRight), add("RMB", kMouseRight), add("Mouse2", kMouseRight), add("MouseRight", kMouseRight);
        add("Middle Mouse", kMouseMiddle), add("MMB", kMouseMiddle), add("Mouse3", kMouseMiddle), add("MouseMiddle", kMouseMiddle);
        add("Wheel Click", kMouseMiddle);
        add("Mouse X1", kMouseX1), add("Mouse4", kMouseX1), add("MouseBack", kMouseX1), add("Mouse Side 1", kMouseX1);
        add("Mouse X2", kMouseX2), add("Mouse5", kMouseX2), add("MouseForward", kMouseX2), add("Mouse Side 2", kMouseX2);
        add("Wheel Up", kWheelUp), add("Mouse Wheel Up", kWheelUp), add("Wheel Down", kWheelDown), add("Mouse Wheel Down", kWheelDown);
        return t;
    }();
    return table;
}

bool lookup(const std::string &text, int &input) {
    const std::string key = squash(text);
    if (key.empty()) return false;
    const auto it = names().find(key);
    if (it == names().end()) {
        // "key 123": a key by its SDL scancode number, which is how keys.ini holds a key that has no name (written by the quick menu's Change keys)
        if (key.size() > 3 && key.size() <= 6 && key.compare(0, 3, "key") == 0 && std::all_of(key.begin() + 3, key.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) {
            const int number = std::atoi(key.c_str() + 3);
            if (number > 0 && number < kScancodes) {
                input = number;
                return true;
            }
        }
        return false;
    }
    input = it->second;
    return true;
}

}  // namespace

const char *action_name(int action) { return kInfo[action].name; }

const char *look_name(int look) {
    static const char *const names[kLookCount] = {"Raw pixels", "Raw pixels + smooth edges", "Soft (TV)", "Soft + smooth edges", "Sharp", "Sharp + smooth edges", "FSR 1", "FSR 1 + smooth edges"};
    return names[look < 0 || look >= kLookCount ? 0 : look];
}

const char *look_word(int look) {
    static const char *const words[kLookCount] = {"crisp", "crisp_edges", "soft", "soft_edges", "sharp", "sharp_edges", "fsr", "fsr_edges"};
    return words[look < 0 || look >= kLookCount ? 0 : look];
}

namespace {
// keys.ini text with its `name` line set to `line` (other lines untouched; the line is added at the end when missing). When the name
// stands on several lines the last one is replaced, because the reader lets a later line win.
std::string with_line(const std::string &file_text, const std::string &name, const std::string &line) {
    std::vector<std::string> rows;
    std::size_t pos = 0;
    while (pos < file_text.size()) {
        const std::size_t end = file_text.find('\n', pos);
        rows.push_back(file_text.substr(pos, end == std::string::npos ? std::string::npos : end - pos));
        pos = end == std::string::npos ? file_text.size() : end + 1;
    }
    const bool final_newline = file_text.empty() || file_text.back() == '\n';
    int found = -1;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const std::string t = trim(rows[i]);
        const std::size_t eq = t.find('=');
        if (eq != std::string::npos && t[0] != '#' && t[0] != ';' && squash(t.substr(0, eq)) == name) found = i;
    }
    if (found >= 0) rows[found] = line + (!rows[found].empty() && rows[found].back() == '\r' ? "\r" : "");
    else rows.push_back(line);
    std::string out;
    for (std::size_t i = 0; i < rows.size(); ++i) out += rows[i] + (i + 1 < rows.size() || final_newline || found < 0 ? "\n" : "");
    return out;
}

}  // namespace

std::string with_look(const std::string &file_text, int look) { return with_line(file_text, "look", std::string("look = ") + look_word(look)); }

std::string with_scale(const std::string &file_text, int scale) { return with_line(file_text, "scale", "scale = " + (scale == kScaleAuto ? std::string("auto") : std::to_string(scale))); }
std::string with_mouse_look(const std::string &file_text, int on) { return with_line(file_text, "mouselook", std::string("mouse_look = ") + (on ? "on" : "off")); }
std::string with_free_camera(const std::string &file_text, int on) { return with_line(file_text, "freecamera", std::string("free_camera = ") + (on ? "on" : "off")); }
std::string with_anim_layers(const std::string &file_text, int on) { return with_line(file_text, "animlayers", std::string("anim_layers = ") + (on ? "on" : "off")); }
std::string with_wet_look(const std::string &file_text, int on) { return with_line(file_text, "wetlook", std::string("wet_look = ") + (on ? "on" : "off")); }
std::string with_subtitles(const std::string &file_text, int japanese) { return with_line(file_text, "subtitles", std::string("subtitles = ") + (japanese ? "japanese" : "english")); }
std::string with_first_person_fov(const std::string &file_text, int degrees) {
    return with_line(file_text, "firstpersonfov", degrees <= 0 ? std::string("first_person_fov = ps2") : "first_person_fov = " + std::to_string(std::clamp(degrees, 30, 130)) + " deg");
}
std::string with_boat_steer(const std::string &file_text, int on) { return with_line(file_text, "boatsteer", std::string("boat_steer = ") + (on ? "on" : "off")); }
std::string with_drive_steer(const std::string &file_text, int on) { return with_line(file_text, "drivesteer", std::string("drive_steer = ") + (on ? "on" : "off")); }
std::string with_drive_back(const std::string &file_text, int on) { return with_line(file_text, "driveback", std::string("drive_back = ") + (on ? "on" : "off")); }
std::string with_first_person_toggle(const std::string &file_text, int on) { return with_line(file_text, "firstpersontoggle", std::string("first_person_toggle = ") + (on ? "on" : "off")); }
std::string with_drive_view(const std::string &file_text, int seat) { return with_line(file_text, "driveview", std::string("drive_view = ") + (seat ? "seat" : "outside")); }
std::string with_car_windows(const std::string &file_text, int clear) { return with_line(file_text, "carwindows", std::string("car_windows = ") + (clear ? "clear" : "ps2")); }
std::string with_first_person_walk(const std::string &file_text, int on) { return with_line(file_text, "firstpersonwalk", std::string("first_person_walk = ") + (on ? "on" : "off")); }
std::string with_first_person_body(const std::string &file_text, int on) { return with_line(file_text, "firstpersonbody", std::string("first_person_body = ") + (on ? "on" : "off")); }
std::string with_head_follow(const std::string &file_text, int on) { return with_line(file_text, "headfollow", std::string("head_follow = ") + (on ? "on" : "off")); }
std::string with_camera_orbit(const std::string &file_text, int on) { return with_line(file_text, "cameraorbit", std::string("camera_orbit = ") + (on ? "on" : "off")); }
std::string with_mouse_speed(const std::string &file_text, double speed) {
    char text[48];
    std::snprintf(text, sizeof text, "look_speed = %.2g", speed);
    return with_line(file_text, "lookspeed", text);
}
const char *mouse_wheel_word(int mode) {
    static const char *const kWords[3] = {"pace", "zoom", "fov"};
    return kWords[std::clamp(mode, 0, 2)];
}
std::string with_mouse_wheel(const std::string &file_text, int mode) { return with_line(file_text, "mousewheel", std::string("mouse_wheel = ") + mouse_wheel_word(mode)); }
std::string with_mouse_invert(const std::string &file_text, int invert) {
    static const char *const kNames[4] = {"off", "x", "y", "both"};
    return with_line(file_text, "mouseinvert", std::string("mouse_invert = ") + kNames[invert & 3]);
}
std::string with_sharpen(const std::string &file_text, int level) {
    static const char *const kNames[4] = {"off", "low", "medium", "high"};
    return with_line(file_text, "sharpen", std::string("sharpen = ") + kNames[std::clamp(level, 0, 3)]);
}
std::string with_black_bars(const std::string &file_text, int percent) { return with_line(file_text, "blackbars", "black_bars = " + std::to_string(std::clamp(percent, 0, 100))); }
std::string with_key_prompts(const std::string &file_text, int on) { return with_line(file_text, "keyprompts", std::string("key_prompts = ") + (on ? "on" : "off")); }
std::string short_input_name(int input) {
    switch (input) {
    case kMouseLeft: return "LMB";
    case kMouseRight: return "RMB";
    case kMouseMiddle: return "MMB";
    case kMouseX1: return "MB4";
    case kMouseX2: return "MB5";
    case kWheelUp: return "Wh^";
    case kWheelDown: return "Whv";
    default: break;
    }
    if (input <= 0 || input >= kScancodes) return "";
    switch (static_cast<SDL_Scancode>(input)) {
    case SDL_SCANCODE_SPACE: return "Spc";
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return "Ent";
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return "Shf";
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return "Ctl";
    case SDL_SCANCODE_LALT: case SDL_SCANCODE_RALT: return "Alt";
    case SDL_SCANCODE_TAB: return "Tab";
    case SDL_SCANCODE_BACKSPACE: return "Bks";
    case SDL_SCANCODE_ESCAPE: return "Esc";
    case SDL_SCANCODE_UP: return "^";
    case SDL_SCANCODE_DOWN: return "v";
    case SDL_SCANCODE_LEFT: return "<";
    case SDL_SCANCODE_RIGHT: return ">";
    default: break;
    }
    std::string name = SDL_GetScancodeName(static_cast<SDL_Scancode>(input));
    if (name.rfind("Keypad ", 0) == 0) name = name.substr(7);
    std::string out;
    for (char ch : name) {
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 32);
        if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '+' || ch == '-') out += ch;
        if (out.size() == 3) break;
    }
    return out;
}
std::string with_sound_space(const std::string &file_text, int mode) { return with_line(file_text, "soundspace", std::string("sound_space = ") + (mode == 2 ? "headphones" : mode == 1 ? "wide" : "off")); }
std::string with_sound_quality(const std::string &file_text, int high) { return with_line(file_text, "soundquality", std::string("sound_quality = ") + (high ? "high" : "original")); }
std::string with_reverb(const std::string &file_text, int on) { return with_line(file_text, "reverb", std::string("reverb = ") + (on == 2 ? "place" : on ? "game" : "off")); }
// rawdanger-recomp v0.10.28: a keys.ini written before Roll lost its keys still says "roll = Left Ctrl, Mouse X1": that exact line
// (either order) becomes "roll = none" once, so Left Ctrl stops tipping the camera; a roll line the player changed is kept
std::string without_old_roll(const std::string &file_text) {
    std::size_t at = 0;
    while (at < file_text.size()) {
        std::size_t end = file_text.find('\n', at);
        if (end == std::string::npos) end = file_text.size();
        const std::string line = file_text.substr(at, end - at);
        const std::size_t eq = line.find('=');
        if (eq != std::string::npos && squash(line.substr(0, eq)) == "roll") {
            std::string keys = squash(line.substr(eq + 1));
            if (keys == "leftctrlmousex1" || keys == "mousex1leftctrl" || keys == "lctrlmousex1" || keys == "mousex1lctrl")
                return file_text.substr(0, at) + "roll        = none" + file_text.substr(end);
            return file_text;
        }
        at = end + 1;
    }
    return file_text;
}
// rawdanger-recomp v0.10.28: keys.ini lines still at the old defaults take the new ones, once (keys_version = 2 marks it done);
// a line the player changed stays
// v0.10.65: contact shadows (light) and Extra voices are on by default: a file from before takes both once (its lines said off because
// that was the default, or, in v0.10.64, because the game's Options list switched its last rows by itself), keys_version = 3 marks it
std::string with_v3_defaults(const std::string &file_text) {
    std::string out;
    std::size_t at = 0;
    while (at < file_text.size()) {
        const std::size_t end = file_text.find('\n', at);
        std::string line = file_text.substr(at, end == std::string::npos ? std::string::npos : end - at);
        const std::string cr = !line.empty() && line.back() == '\r' ? "\r" : "";
        if (const std::size_t eq = line.find('='); eq != std::string::npos && line.find('#') != 0) {
            const std::string name = squash(line.substr(0, eq)), value = squash(line.substr(eq + 1));
            if (name == "keysversion") {
                if (std::atoi(value.c_str()) >= 3) return file_text;
                line = "keys_version = 3" + cr;
            } else if (name == "contactshadows" && value == "off") line = "contact_shadows = light" + cr;
            else if ((name == "extravoices" || name == "aivoices") && value == "off") line = "extra_voices = on" + cr;
        }
        out += line;
        if (end == std::string::npos) break;
        out += '\n', at = end + 1;
    }
    return out;
}
// v0.10.74: the map no longer cleans itself by default (he wipes it himself: lens_rain.cpp): the old default's line goes once, keys_version = 4
std::string with_v4_defaults(const std::string &file_text) {
    std::string out;
    std::size_t at = 0;
    while (at < file_text.size()) {
        const std::size_t end = file_text.find('\n', at);
        std::string line = file_text.substr(at, end == std::string::npos ? std::string::npos : end - at);
        const std::string cr = !line.empty() && line.back() == '\r' ? "\r" : "";
        if (const std::size_t eq = line.find('='); eq != std::string::npos && line.find('#') != 0) {
            const std::string name = squash(line.substr(0, eq)), value = squash(line.substr(eq + 1));
            if (name == "keysversion") {
                if (std::atoi(value.c_str()) >= 4) return file_text;
                line = "keys_version = 4" + cr;
            } else if (name == "mapdirt" && (value == "normal" || value == "slow")) line = "map_dirt = keep" + cr;
        }
        out += line;
        if (end == std::string::npos) break;
        out += '\n', at = end + 1;
    }
    return out;
}
std::string with_new_defaults(const std::string &file_text) {
    std::string t = file_text;
    {
        std::size_t at = 0;
        while (at < t.size()) {
            std::size_t end = t.find('\n', at);
            if (end == std::string::npos) end = t.size();
            const std::string line = t.substr(at, end - at);
            const std::size_t eq = line.find('=');
            if (eq != std::string::npos && squash(line.substr(0, eq)) == "keysversion") return with_v4_defaults(with_v3_defaults(file_text));
            at = end + 1;
        }
    }
    struct Old { const char *name; std::vector<const char *> was; const char *now; };
    static const std::vector<Old> table = {
        {"cross", {"spaceenterkeypadenter", "spacereturnkeypadenter"}, "cross       = Space, Enter, Keypad Enter, Left Ctrl"},
        {"circle", {"emiddlemouse"}, "circle      = E, Left Mouse"},
        {"square", {"leftmouse"}, "square      = F"},
        {"triangle", {"rightmouse"}, "triangle    = Right Mouse, V"},
        {"l1", {"leftshiftmousex2"}, "l1          = Q, Mouse X2"},
        {"r1", {"f"}, "r1          = Left Shift, C"},
        {"l2", {"q"}, "l2          = Middle Mouse, Z"},
        {"r3", {"c"}, "r3          = none"},
        {"rage", {"v"}, "rage        = none"},
    };
    std::string out;
    std::size_t at = 0;
    int changed = 0;
    while (at < t.size()) {
        std::size_t end = t.find('\n', at);
        const bool last = end == std::string::npos;
        if (last) end = t.size();
        std::string line = t.substr(at, end - at);
        const std::size_t eq = line.find('=');
        if (eq != std::string::npos && line.find('#') != 0) {
            const std::string name = squash(line.substr(0, eq)), keys = squash(line.substr(eq + 1));
            for (const Old &o : table)
                if (name == o.name)
                    for (const char *w : o.was)
                        if (keys == w) {
                            line = o.now + std::string(!line.empty() && line.back() == '\r' ? "\r" : "");
                            ++changed;
                        }
        }
        out += line;
        if (!last) out += '\n';
        at = end + 1;
    }
    if (!out.empty() && out.back() != '\n') out += '\n';
    out += "keys_version = 2\n";
    (void)changed;
    return with_v4_defaults(with_v3_defaults(out));
}
std::string with_slow_watch(const std::string &file_text, int on) { return with_line(file_text, "slowwatch", std::string("slow_watch = ") + (on ? "on" : "off")); }
std::string with_debug_env(const std::string &file_text, const std::string &names) { return with_line(file_text, "debugenv", "debug_env = " + names); }
std::string with_low_res(const std::string &file_text, int on) { return with_line(file_text, "lowres", std::string("low_res = ") + (on ? "on" : "off")); }
std::string with_record_ask(const std::string &file_text, int on) { return with_line(file_text, "recordnote", std::string("record_note = ") + (on ? "on" : "off")); }
std::string with_record_pictures(const std::string &file_text, int on) { return with_line(file_text, "recordpictures", std::string("record_pictures = ") + (on ? "on" : "off")); }
std::string with_texture_packs(const std::string &file_text, int on) { return with_line(file_text, "texturepacks", std::string("texture_packs = ") + (on ? "on" : "off")); }
const char *live_map_label_word(int what, int value) {
    static const char *const kSize[] = {"small", "normal", "large", "huge"}, *const kColour[] = {"paper", "white", "yellow", "orange", "green", "cyan"}, *const kStyle[] = {"band", "outline", "shadow"};
    const int n = what == 0 ? 4 : what == 1 ? 6 : 3;
    return value < 0 || value >= n ? nullptr : what == 0 ? kSize[value] : what == 1 ? kColour[value] : kStyle[value];
}
const char *live_map_size_word(int size) {
    static const char *const w[] = {"off", "small", "medium", "large"};
    return w[size < 0 || size > 3 ? 0 : size];
}
const char *live_map_corner_word(int corner) {
    static const char *const w[] = {"top right", "top left", "bottom right", "bottom left"};
    return w[corner < 0 || corner > 3 ? 0 : corner];
}
std::string with_live_map(const std::string &file_text, const Config &c) {
    std::string t = with_line(file_text, "livemap", std::string("live_map = ") + live_map_size_word(c.live_map));
    t = with_line(t, "livemapzoom", "live_map_zoom = " + std::to_string(c.live_map_zoom));
    t = with_line(t, "livemapcorner", std::string("live_map_corner = ") + live_map_corner_word(c.live_map_corner));
    t = with_line(t, "livemapturn", std::string("live_map_turn = ") + (c.live_map_turn ? "player" : "north"));
    t = with_line(t, "livemapshow", std::string("live_map_show = ") + (c.live_map_show ? "moving" : "always"));
    t = with_line(t, "livemapafter", "live_map_after = " + std::to_string(c.live_map_after));
    t = with_line(t, "livemapcutscenes", std::string("live_map_cutscenes = ") + (c.live_map_events ? "on" : "off"));
    t = with_line(t, "livemapcar", std::string("live_map_car = ") + (c.live_map_car ? "on" : "off"));
    t = with_line(t, "livemapname", std::string("live_map_name = ") + (c.live_map_name ? "on" : "off"));
    t = with_line(t, "livemaplabels", std::string("live_map_labels = ") + (c.live_map_labels ? "on" : "off"));
    t = with_line(t, "livemappaper", std::string("live_map_paper = ") + (c.live_map_paper ? "on" : "off"));
    t = with_line(t, "livemapnotes", std::string("live_map_notes = ") + (c.live_map_notes ? "shown" : "hidden"));
    t = with_line(t, "livemapsaves", std::string("live_map_saves = ") + (c.live_map_saves ? "all" : "found"));
    t = with_line(t, "livemaplabelsize", std::string("live_map_label_size = ") + live_map_label_word(0, c.live_map_label_size));
    t = with_line(t, "livemaplabelcolour", std::string("live_map_label_colour = ") + live_map_label_word(1, c.live_map_label_colour));
    t = with_line(t, "livemaplabelstyle", std::string("live_map_label_style = ") + live_map_label_word(2, c.live_map_label_style));
    t = with_line(t, "livemaplabelrange", "live_map_label_range = " + (c.live_map_label_range ? std::to_string(c.live_map_label_range) : std::string("all")));
    return with_line(t, "livemapopacity", "live_map_opacity = " + std::to_string(c.live_map_opacity));
}
std::string with_submit_thread(const std::string &file_text, int mode) {
    return with_line(file_text, "submitthread", std::string("submit_thread = ") + (mode == 1 ? "on" : mode == 2 ? "off" : "auto"));
}

std::string with_tile_thread(const std::string &file_text, int mode) {
    return with_line(file_text, "tilethread", std::string("tile_thread = ") + (mode == 1 ? "on" : mode == 2 ? "off" : "auto"));
}
std::string with_fog(const std::string &file_text, int mode) {
    return with_line(file_text, "fog", std::string("fog = ") + (mode == 2 ? "off" : mode == 1 ? "light" : "game"));
}
std::string with_steady_speed(const std::string &file_text, int on) { return with_line(file_text, "steadyspeed", std::string("steady_speed = ") + (on ? "on" : "off")); }
std::string with_rain_look(const std::string &file_text, int improved) { return with_line(file_text, "rainlook", std::string("rain_look = ") + (improved ? "improved" : "game")); }
std::string with_hand_light(const std::string &file_text, int soft) { return with_line(file_text, "handlight", std::string("hand_light = ") + (soft ? "soft" : "game")); }
std::string with_crowd_cards(const std::string &file_text, int upright) { return with_line(file_text, "crowdcards", std::string("crowd_cards = ") + (upright ? "upright" : "game")); }
std::string with_wet_sheen(const std::string &file_text, int on) { return with_line(file_text, "wetsheen", std::string("wet_sheen = ") + (on ? "on" : "off")); }
const char *rim_light_word(int mode) { return mode == 2 ? "strong" : mode == 1 ? "soft" : "off"; }
std::string with_rim_light(const std::string &file_text, int mode) { return with_line(file_text, "rimlight", std::string("rim_light = ") + rim_light_word(mode)); }
std::string with_char_light(const std::string &file_text, int soft) { return with_line(file_text, "characterlight", std::string("character_light = ") + (soft ? "soft" : "game")); }
std::string with_hud_shape(const std::string &file_text, int kept) { return with_line(file_text, "hudshape", std::string("hud_shape = ") + (kept ? "4:3" : "stretched")); }
const char *hud_word(int mode) {
    static const char *const w[] = {"always", "moving", "needed", "off"};
    return w[mode < 0 || mode > 3 ? 1 : mode];
}
std::string with_hud(const std::string &file_text, const Config &c) {
    const std::string t = with_line(file_text, "hud", std::string("hud = ") + hud_word(c.hud_show));
    return with_line(t, "hudafter", "hud_after = " + std::to_string(c.hud_after));
}
std::string with_overscan(const std::string &file_text, int preset) {
    static const char *const w[] = {"off", "3", "5", "7", "10"};
    return with_line(file_text, "overscan", std::string("overscan = ") + w[preset >= 0 && preset <= 4 ? preset : 0]);
}
// v0.10.29: "Extra voices" (ai_voices before): an old ai_voices line becomes the extra_voices line, in its place
std::string with_extra_voices(const std::string &file_text, int on) {
    const std::string line = std::string("extra_voices = ") + (on ? "on" : "off");
    std::string out, rest = file_text;
    bool placed = false;
    std::size_t pos = 0;
    while (pos < rest.size()) {
        const std::size_t end = rest.find('\n', pos);
        std::string row = rest.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        const std::string t = trim(row);
        const std::size_t eq = t.find('=');
        const std::string name = eq != std::string::npos && !t.empty() && t[0] != '#' && t[0] != ';' ? squash(t.substr(0, eq)) : std::string();
        const bool cr = !row.empty() && row.back() == '\r';
        if (name == "aivoices" || name == "extravoices") {
            if (placed) row.clear();   // a second one goes
            else row = line + (cr ? "\r" : ""), placed = true;
        }
        if (!(row.empty() && (name == "aivoices" || name == "extravoices"))) out += row + (end == std::string::npos ? "" : "\n");
        pos = end == std::string::npos ? rest.size() : end + 1;
    }
    if (!placed) out = with_line(out, "extravoices", line);
    return out;
}
std::string with_window_size(const std::string &file_text, int w, int h) {
    return with_line(file_text, "windowsize", "window_size = " + std::to_string(w) + "x" + std::to_string(h));
}
std::string with_menu_skin(const std::string &file_text, int skin) { return with_line(file_text, "menuskin", std::string("menu_skin = ") + (skin == 3 ? "pause" : skin == 2 ? "game" : skin == 1 ? "japanese" : "hazard")); }
std::string with_integer_scale(const std::string &file_text, int on) { return with_line(file_text, "integerscale", "integer_scale = " + std::to_string(on ? 1 : 0)); }
const char *lens_rain_word(int level) { static const char *const k[] = {"off", "light", "normal", "heavy"}; return k[level < 0 ? 0 : level > 3 ? 3 : level]; }
const char *lens_size_word(int size) { static const char *const k[] = {"small", "normal", "large"}; return k[size < 0 ? 0 : size > 2 ? 2 : size]; }
std::string with_lens_rain(const std::string &file_text, int level) { return with_line(file_text, "rainonlens", std::string("rain_on_lens = ") + lens_rain_word(level)); }
std::string with_ui_weather(const std::string &file_text, int on) { return with_line(file_text, "uiweather", std::string("ui_weather = ") + (on ? "on" : "off")); }
std::string with_lens_splash(const std::string &file_text, int on) { return with_line(file_text, "lenssplashes", std::string("lens_splashes = ") + (on ? "on" : "off")); }
std::string with_lens_size(const std::string &file_text, int size) { return with_line(file_text, "raindropsize", std::string("rain_drop_size = ") + lens_size_word(size)); }
const int kFpsLimits[] = {60, 120, 144, 165, 240, 0};
const int kFpsLimitsCount = 6;
std::string with_fps_limit(const std::string &file_text, int fps) {
    return with_line(file_text, "fpslimit", fps <= 0 ? std::string("fps_limit = none") : "fps_limit = " + std::to_string(fps));
}
std::string with_frame_generation(const std::string &file_text, int mode) {
    static const char *const kNames[4] = {"off", "smooth", "predict", "follow"};
    return with_line(file_text, "framegeneration", std::string("frame_generation = ") + kNames[std::clamp(mode, 0, 3)]);
}
std::string with_graphics_api(const std::string &file_text, int api) {
    static const char *const kNames[3] = {"auto", "vulkan", "dx12"};
    return with_line(file_text, "graphicsapi", std::string("graphics_api = ") + kNames[std::clamp(api, 0, 2)]);
}
std::string with_smaa(const std::string &file_text, int on) {
    static const char *const kNames[8] = {"off", "low", "medium", "high", "ultra", "fxaa", "ssaa", "taa"};   // rawdanger-recomp: 5 = FXAA, 6 = supersampling
    return with_line(file_text, "smaa", std::string("smaa = ") + kNames[std::clamp(on, 0, 7)]);
}

const char *renderer_word(int renderer) { return renderer == 1 ? "pcsx2" : "classic"; }

std::string with_renderer(const std::string &file_text, int renderer) { return with_line(file_text, "renderer", std::string("renderer = ") + renderer_word(renderer)); }

const char *sharp_2d_word(int sharp) {
    static const char *const kWords[] = {"soft", "sharp", "sharpest"};
    return kWords[sharp >= 0 && sharp <= 2 ? sharp : 1];
}

std::string with_master_volume(const std::string &file_text, int percent) { return with_line(file_text, "mastervolume", "master_volume = " + std::to_string(percent)); }
std::string with_filter_pass(const std::string &file_text, int fast) { return with_line(file_text, "postprocessing", std::string("post_processing = ") + (fast ? "fast" : "original")); }
std::string with_field_of_view(const std::string &file_text, int degrees) {
    return with_line(file_text, "fieldofview", degrees <= 0 ? std::string("field_of_view = ps2") : "field_of_view = " + std::to_string(std::clamp(degrees, 30, 130)) + " deg");
}
// Raw Danger's projection: 768 units from the eye to the screen, the picture 640 wide (its x scaled by 3/4 with the 16:9 patch):
// tan(half) = 320 / 768 = 0.4167 at 4:3 (45 degrees across), 320 / 576 = 0.5556 at 16:9 (58 degrees across)
const int kFieldsOfView[] = {0, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 95, 100, 105, 110};
const int kFieldsOfViewCount = static_cast<int>(sizeof kFieldsOfView / sizeof kFieldsOfView[0]);
int game_field_of_view(bool widescreen) { return widescreen ? 58 : 45; }

std::string with_ambient_occlusion(const std::string &file_text, int level) {
    static const char *const kNames[] = {"off", "light", "strong", "high"};
    return with_line(file_text, "ambientocclusion", std::string("ambient_occlusion = ") + kNames[level < 0 ? 0 : level > 3 ? 3 : level]);
}
namespace {
const char *const kPostKeys[6] = {"bloom", "depthoffield", "motionblur", "colourgrade", "contactshadows", "heroshadow"};
const char *const kPostLines[6] = {"bloom", "depth_of_field", "motion_blur", "colour_grade", "contact_shadows", "hero_shadow"};
const char *const kPostWords[6][6] = {{"off", "soft", "strong"}, {"off", "scenes", "always"}, {"off", "light", "strong"},
                                      {"off", "film", "cold", "warm", "bleach", "noir"}, {"off", "light", "strong"}, {"games", "improved"}};
const int kPostCounts[6] = {3, 3, 3, 6, 3, 2};   // ([5] v0.10.57: the game's shadow, or improved: its edges soft; soft, dark and slanted are gone)
}
int post_effect_values(int which) { return which >= 0 && which < 6 ? kPostCounts[which] : 1; }
const char *post_effect_value(int which, int value) {
    if (which < 0 || which >= 6) return "off";
    return kPostWords[which][value < 0 || value >= kPostCounts[which] ? 0 : value];
}
std::string with_post_effect(const std::string &file_text, int which, int value) {
    if (which < 0 || which >= 6) return file_text;
    return with_line(file_text, kPostKeys[which], std::string(kPostLines[which]) + " = " + post_effect_value(which, value));
}
std::string with_menu_size(const std::string &file_text, int size) {
    static const char *const kNames[] = {"normal", "large", "huge"};
    return with_line(file_text, "menusize", std::string("menu_size = ") + kNames[std::clamp(size, 0, 2)]);
}
std::string with_wheel_click(const std::string &file_text, int resets) { return with_line(file_text, "wheelclick", std::string("wheel_click = ") + (resets ? "reset" : "off")); }
std::string with_water_drips(const std::string &file_text, int style) { return with_line(file_text, "waterdrips", std::string("water_drips = ") + (style == 2 ? "off" : style ? "improved" : "game")); }
std::string with_deband(const std::string &file_text, int level) { return with_line(file_text, "deband", std::string("deband = ") + (level == 2 ? "strong" : level ? "on" : "off")); }   // v0.10.72
std::string with_lamp_shadows(const std::string &file_text, int on) { return with_line(file_text, "lampshadows", std::string("lamp_shadows = ") + (on ? "on" : "off")); }
std::string with_map_dirt(const std::string &file_text, int pace) {
    static const char *const kNames[] = {"keep", "slow", "normal", "quick"};
    return with_line(file_text, "mapdirt", std::string("map_dirt = ") + kNames[std::clamp(pace, 0, 3)]);
}
std::string with_drip_tune(const std::string &file_text, int which, int percent) {   // v0.10.71
    static const char *const kNames[] = {"size", "length", "light", "amount"};
    const std::string n = kNames[std::clamp(which, 0, 3)];
    return with_line(file_text, "waterdrips" + n, "water_drips_" + n + " = " + std::to_string(percent));
}
std::string with_popup_size(const std::string &file_text, int size) {
    static const char *const kNames[] = {"small", "normal", "large", "huge"};
    return with_line(file_text, "popupsize", std::string("popup_size = ") + kNames[size < 0 ? 0 : size > 3 ? 3 : size]);
}
std::string with_keys_on_screen(const std::string &file_text, int on) { return with_line(file_text, "keysonscreen", std::string("keys_on_screen = ") + (on ? "on" : "off")); }
std::string with_menu_game_runs(const std::string &file_text, int on) { return with_line(file_text, "menugameruns", std::string("menu_game_runs = ") + (on ? "on" : "off")); }
std::string with_pause_unfocused(const std::string &file_text, int on) { return with_line(file_text, "pauseunfocused", std::string("pause_unfocused = ") + (on ? "on" : "off")); }
std::string with_sharp_2d(const std::string &file_text, int sharp) { return with_line(file_text, "sharp2d", std::string("sharp_2d = ") + sharp_2d_word(sharp)); }

std::string with_widescreen(const std::string &file_text, bool on) { return with_line(file_text, "widescreen", std::string("widescreen = ") + (on ? "on" : "off")); }

const char *deinterlace_word(int mode) {
    static const char *const kNames[] = {"auto", "off", "blend"};
    return kNames[mode < 0 ? 0 : (mode > 2 ? 2 : mode)];
}
std::string with_deinterlace(const std::string &file_text, int mode) { return with_line(file_text, "deinterlace", std::string("deinterlace = ") + deinterlace_word(mode)); }

const char *bilinear_word(int mode) {
    static const char *const kNames[] = {"auto", "off", "smooth", "sharp"};
    return kNames[mode < -1 ? 0 : (mode > 2 ? 3 : mode + 1)];
}
std::string with_bilinear(const std::string &file_text, int mode) { return with_line(file_text, "bilinear", std::string("bilinear = ") + bilinear_word(mode)); }

std::string with_volume(const std::string &file_text, int percent) { return with_line(file_text, "volume", "volume = " + std::to_string(percent)); }
std::string with_mute(const std::string &file_text, bool on) { return with_line(file_text, "mute", std::string("mute = ") + (on ? "on" : "off")); }
std::string with_mute_background(const std::string &file_text, bool on) {
    return with_line(file_text, "muteinbackground", std::string("mute_in_background = ") + (on ? "on" : "off"));
}
std::string with_sound_device(const std::string &file_text, const std::string &name) {
    return with_line(file_text, "sounddevice", "sound_device = " + (name.empty() ? "default" : name));
}
std::string with_sound_when_slow(const std::string &file_text, bool as_it_comes) {
    return with_line(file_text, "soundwhenslow", std::string("sound_when_slow = ") + (as_it_comes ? "as_it_comes" : "stretched"));
}

const char *input_mode_word(InputMode mode) {
    switch (mode) {
    case InputMode::Controller: return "controller";
    case InputMode::KeyboardMouse:
    default: return "keyboard_mouse";
    }
}

const char *input_mode_name(InputMode mode) {
    switch (mode) {
    case InputMode::Controller: return "Controller";
    case InputMode::KeyboardMouse:
    default: return "Keyboard + Mouse";
    }
}

bool parse_input_mode(const std::string &text, InputMode &out) {
    const std::string v = squash(text);
    if (v == "keyboardmouse" || v == "kbm" || v == "kb" || v == "0") {
        out = InputMode::KeyboardMouse;
        return true;
    }
    if (v == "controller" || v == "pad" || v == "gamepad" || v == "1") {
        out = InputMode::Controller;
        return true;
    }
    return false;
}

std::string with_input_mode(const std::string &file_text, InputMode mode) {
    return with_line(file_text, "inputmode", std::string("input_mode = ") + input_mode_word(mode));
}

std::string with_controller_port1(const std::string &file_text, const std::string &guid, const std::string &name) {
    std::string out = with_line(file_text, "controllerport1guid", "controller_port1_guid = " + guid);
    std::string label = name;  // the device's own text: a line break in it would start a new line of the file
    for (char &c : label)
        if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
    out = with_line(out, "controllerport1name", "controller_port1_name = " + trim(label));
    return out;
}

std::string pad_bind_word(PadBind bind) {
    if (bind.kind == PadBindKind::Button) {
        const char *s = SDL_GameControllerGetStringForButton(static_cast<SDL_GameControllerButton>(bind.code));
        if (s && *s) return s;
    } else if (bind.kind == PadBindKind::AxisPos || bind.kind == PadBindKind::AxisNeg) {
        const char *s = SDL_GameControllerGetStringForAxis(static_cast<SDL_GameControllerAxis>(bind.code));
        if (s && *s) return std::string("axis:") + s + (bind.kind == PadBindKind::AxisPos ? "+" : "-");
    }
    return "none";
}

std::string pad_bind_name(PadBind bind) {
    if (bind.kind == PadBindKind::Button) {
        switch (bind.code) {
        case SDL_CONTROLLER_BUTTON_A: return "A";
        case SDL_CONTROLLER_BUTTON_B: return "B";
        case SDL_CONTROLLER_BUTTON_X: return "X";
        case SDL_CONTROLLER_BUTTON_Y: return "Y";
        case SDL_CONTROLLER_BUTTON_BACK: return "Back";
        case SDL_CONTROLLER_BUTTON_GUIDE: return "Guide";
        case SDL_CONTROLLER_BUTTON_START: return "Start";
        case SDL_CONTROLLER_BUTTON_LEFTSTICK: return "L3";
        case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return "R3";
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return "LB";
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return "RB";
        case SDL_CONTROLLER_BUTTON_DPAD_UP: return "D-Pad Up";
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return "D-Pad Down";
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return "D-Pad Left";
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return "D-Pad Right";
        default: {
            const char *s = SDL_GameControllerGetStringForButton(static_cast<SDL_GameControllerButton>(bind.code));
            if (s && *s) return s;
            break;
        }
        }
    } else if (bind.kind == PadBindKind::AxisPos || bind.kind == PadBindKind::AxisNeg) {
        if (bind.kind == PadBindKind::AxisPos && bind.code == SDL_CONTROLLER_AXIS_TRIGGERLEFT) return "LT";
        if (bind.kind == PadBindKind::AxisPos && bind.code == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) return "RT";
        const char *s = SDL_GameControllerGetStringForAxis(static_cast<SDL_GameControllerAxis>(bind.code));
        if (s && *s) return std::string(s) + (bind.kind == PadBindKind::AxisPos ? "+" : "-");
    }
    return "None";
}

bool parse_pad_bind(const std::string &text, PadBind &out) {
    const std::string t = trim(text);
    std::string lower;
    lower.reserve(t.size());
    for (unsigned char c : t) lower += static_cast<char>(std::tolower(c));
    if (lower.empty() || lower == "none") {
        out = PadBind{};
        return true;
    }
    if (lower.size() > 6 && lower.compare(0, 5, "axis:") == 0) {
        const char sign = lower.back();
        if (sign != '+' && sign != '-') return false;
        const std::string axis_str = lower.substr(5, lower.size() - 6);
        const SDL_GameControllerAxis axis = SDL_GameControllerGetAxisFromString(axis_str.c_str());
        if (axis == SDL_CONTROLLER_AXIS_INVALID) return false;
        out.kind = (sign == '+') ? PadBindKind::AxisPos : PadBindKind::AxisNeg;
        out.code = static_cast<int>(axis);
        return true;
    }
    const SDL_GameControllerButton btn = SDL_GameControllerGetButtonFromString(lower.c_str());
    if (btn != SDL_CONTROLLER_BUTTON_INVALID) {
        out.kind = PadBindKind::Button;
        out.code = static_cast<int>(btn);
        return true;
    }
    return false;
}

std::string with_pad_input(const std::string &file_text, int action, PadBind bind) {
    if (action < 0 || action >= ActionCount) return file_text;
    const std::string key = std::string("pad_") + kInfo[action].name;
    return with_line(file_text, squash(key), key + " = " + pad_bind_word(bind));
}

namespace {
bool is_guide(PadBind bind) { return bind.kind == PadBindKind::Button && bind.code == SDL_CONTROLLER_BUTTON_GUIDE; }
}  // namespace

std::string pad_row_refusal(int action) {
    if (action >= LeftUp && action <= RightRight) return std::string(action_label(action)) + ": the controller's own stick does this.";
    if (action == Roll) return "This one is for the keyboard only.";
    return action < 0 || action >= kChangeableCount ? "Not a button of the controller." : "";
}

bool assign_pad_input(Config &config, int action, PadBind bind, std::vector<int> &changed, std::string &message) {
    changed.clear();
    message = pad_row_refusal(action);
    if (!message.empty()) return false;
    if (is_guide(bind)) {
        message = "Guide opens this menu. Press another button.";
        return false;
    }
    if (config.pad_inputs[action] == bind) {
        message = std::string(action_label(action)) + " already has " + pad_bind_name(bind) + ".";
        return true;
    }
    const PadBind old = config.pad_inputs[action];
    config.pad_inputs[action] = bind;
    changed.push_back(action);
    std::string swapped;
    if (bind.kind != PadBindKind::None) {
        for (int other = 0; other < ActionCount; ++other) {
            if (other == action) continue;
            if (config.pad_inputs[other] != bind) continue;
            config.pad_inputs[other] = (other < kChangeableCount) ? old : PadBind{};
            changed.push_back(other);
            swapped += std::string(" ") + action_label(other) +
                (config.pad_inputs[other].kind == PadBindKind::None ? " lost it." : " got " + pad_bind_name(config.pad_inputs[other]) + ".");
        }
    }
    message = std::string(action_label(action)) + " now has " + pad_bind_name(bind) + "." + swapped;
    return true;
}

void restore_default_pad_inputs(Config &config, std::vector<int> &changed) {
    changed.clear();
    const Config d = defaults();
    for (int a = 0; a < kChangeableCount; ++a) {
        if (config.pad_inputs[a] == d.pad_inputs[a]) continue;
        config.pad_inputs[a] = d.pad_inputs[a];
        changed.push_back(a);
    }
}

bool is_reserved(int input) {
    // F1 menu, F2 look, F3 game options, F4 achievements, F5 / F8 quick save / load, F6 fast forward (held), F7 map select,
    // F9 report, F11 full screen
    return (input >= SDL_SCANCODE_F1 && input <= SDL_SCANCODE_F9) || input == SDL_SCANCODE_F11;
}

Config defaults() {
    Config c;
    const auto set = [&](Action a, std::vector<int> inputs) { c.inputs[a] = std::move(inputs); };
    set(DpadUp, {SDL_SCANCODE_UP}), set(DpadDown, {SDL_SCANCODE_DOWN}), set(DpadLeft, {SDL_SCANCODE_LEFT}), set(DpadRight, {SDL_SCANCODE_RIGHT});
    set(LeftUp, {SDL_SCANCODE_W}), set(LeftDown, {SDL_SCANCODE_S}), set(LeftLeft, {SDL_SCANCODE_A}), set(LeftRight, {SDL_SCANCODE_D});
    set(RightUp, {SDL_SCANCODE_I}), set(RightDown, {SDL_SCANCODE_K}), set(RightLeft, {SDL_SCANCODE_J}), set(RightRight, {SDL_SCANCODE_L});
    // rawdanger-recomp v0.10.28: the keys by what Raw Danger does with each button (its own tutorial's words, docs/CONTROLS.md):
    // Circle acts (talk, pick up, climb, push), Cross is OK in menus and walks while held, Triangle looks first-person while held,
    // L1 shouts, R1 braces (crawl, cling) while held, L2 puts the camera behind, R3 opens the map
    set(Cross, {SDL_SCANCODE_SPACE, SDL_SCANCODE_RETURN, SDL_SCANCODE_KP_ENTER, SDL_SCANCODE_LCTRL});   // OK / walk (hold)
    set(Circle, {SDL_SCANCODE_E, kMouseLeft});                                                      // act: talk, pick up, climb
    set(Square, {SDL_SCANCODE_F});
    set(Triangle, {kMouseRight, SDL_SCANCODE_V});                                                    // look first-person (hold)
    set(L1, {SDL_SCANCODE_Q, kMouseX2});                                                             // shout
    set(R1, {SDL_SCANCODE_LSHIFT, SDL_SCANCODE_C});                                                  // brace: crawl, cling (hold)
    set(L2, {kMouseMiddle, SDL_SCANCODE_Z});                                                         // camera behind
    set(R2, {SDL_SCANCODE_R});
    set(L3, {SDL_SCANCODE_X});
    set(R3, {});   // (the Map key, M)
    set(Start, {SDL_SCANCODE_ESCAPE});
    set(Select, {SDL_SCANCODE_TAB, SDL_SCANCODE_BACKSPACE});
    // rawdanger-recomp v0.10.28: no key (upstream's God of War evade: held, it pushed the right stick, which is Raw Danger's camera, the
    // way the hero last walked, so Left Ctrl or Mouse X1 tipped the camera up)
    set(Roll, {});
    set(Rage, {});   // (Raw Danger does nothing with L3 and R3 together; V looks first-person now)
    set(Map, {SDL_SCANCODE_M});   // v0.10.28
    // rawdanger-recomp v0.10.28: the controller's buttons as they always were (the face buttons by place: A is Cross)
    for (int &p : c.pad) p = -1;
    c.pad[SDL_CONTROLLER_BUTTON_A] = Cross, c.pad[SDL_CONTROLLER_BUTTON_B] = Circle;
    c.pad[SDL_CONTROLLER_BUTTON_X] = Square, c.pad[SDL_CONTROLLER_BUTTON_Y] = Triangle;
    c.pad[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = L1, c.pad[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = R1;
    c.pad[kPadTriggerLeft] = L2, c.pad[kPadTriggerRight] = R2;
    c.pad[SDL_CONTROLLER_BUTTON_LEFTSTICK] = L3, c.pad[SDL_CONTROLLER_BUTTON_RIGHTSTICK] = R3;
    c.pad[SDL_CONTROLLER_BUTTON_BACK] = Select, c.pad[SDL_CONTROLLER_BUTTON_START] = Start;
    c.pad[SDL_CONTROLLER_BUTTON_DPAD_UP] = DpadUp, c.pad[SDL_CONTROLLER_BUTTON_DPAD_DOWN] = DpadDown;
    c.pad[SDL_CONTROLLER_BUTTON_DPAD_LEFT] = DpadLeft, c.pad[SDL_CONTROLLER_BUTTON_DPAD_RIGHT] = DpadRight;
    set(Help, {});  // H used to be the key card; it was easy to hit by mistake, F1 opens the quick menu now
    set(Menu, {});
    const auto set_pad_btn = [&](Action a, SDL_GameControllerButton b) {
        c.pad_inputs[a] = PadBind{PadBindKind::Button, static_cast<int>(b)};
    };
    const auto set_pad_axis = [&](Action a, SDL_GameControllerAxis ax, PadBindKind kind) {
        c.pad_inputs[a] = PadBind{kind, static_cast<int>(ax)};
    };
    set_pad_btn(Cross, SDL_CONTROLLER_BUTTON_A);
    set_pad_btn(Circle, SDL_CONTROLLER_BUTTON_B);
    set_pad_btn(Square, SDL_CONTROLLER_BUTTON_X);
    set_pad_btn(Triangle, SDL_CONTROLLER_BUTTON_Y);
    set_pad_btn(L1, SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
    set_pad_btn(R1, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
    set_pad_axis(L2, SDL_CONTROLLER_AXIS_TRIGGERLEFT, PadBindKind::AxisPos);
    set_pad_axis(R2, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, PadBindKind::AxisPos);
    set_pad_btn(L3, SDL_CONTROLLER_BUTTON_LEFTSTICK);
    set_pad_btn(R3, SDL_CONTROLLER_BUTTON_RIGHTSTICK);
    set_pad_btn(Start, SDL_CONTROLLER_BUTTON_START);
    set_pad_btn(Select, SDL_CONTROLLER_BUTTON_BACK);
    set_pad_btn(DpadUp, SDL_CONTROLLER_BUTTON_DPAD_UP);
    set_pad_btn(DpadDown, SDL_CONTROLLER_BUTTON_DPAD_DOWN);
    set_pad_btn(DpadLeft, SDL_CONTROLLER_BUTTON_DPAD_LEFT);
    set_pad_btn(DpadRight, SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
    return c;
}

std::string input_name(int input) {
    switch (input) {
    case kMouseLeft: return "Left Mouse";
    case kMouseRight: return "Right Mouse";
    case kMouseMiddle: return "Middle Mouse";
    case kMouseX1: return "Mouse X1";
    case kMouseX2: return "Mouse X2";
    case kWheelUp: return "Wheel Up";
    case kWheelDown: return "Wheel Down";
    case SDL_SCANCODE_RETURN: return "Enter";
    case SDL_SCANCODE_ESCAPE: return "Esc";
    case SDL_SCANCODE_KP_ENTER: return "Keypad Enter";
    default: break;
    }
    if (input > 0 && input < kScancodes) {
        const char *name = SDL_GetScancodeName(static_cast<SDL_Scancode>(input));
        if (name && *name) return name;
    }
    return "key " + std::to_string(input);
}

namespace {
int pad_source_from(const std::string &word);   // (below, with the controller rebinding)
}  // namespace

void parse(const std::string &text, Config &config, std::vector<std::string> &problems) {
    std::map<std::string, int> actions;
    for (int a = 0; a < ActionCount; ++a) actions[kInfo[a].name] = a;
    // a few spellings people will try
    actions["jump"] = Cross, actions["x"] = Cross, actions["pause"] = Start, actions["keycard"] = Help;
    int number = 0;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = trim(text.substr(pos, end - pos));
        pos = end + 1;
        ++number;
        const auto bad = [&](const std::string &why) { problems.push_back("line " + std::to_string(number) + " (" + line + "): " + why); };
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        const std::string whole = line;
        // a comment after the value: " # ..."
        if (const std::size_t hash = line.find(" #"); hash != std::string::npos) line = trim(line.substr(0, hash));
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) {
            bad("not 'name = keys', ignored");
            continue;
        }
        const std::string name = squash(line.substr(0, eq));
        std::string name_with_underscore;
        for (char c : trim(line.substr(0, eq))) name_with_underscore += c == ' ' || c == '-' ? '_' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const std::string value = trim(line.substr(eq + 1));
        if (name == "mousestick") {
            const std::string v = squash(value);
            if (v == "off" || v == "no" || v == "none" || v == "0") config.mouse_stick = 0;
            else if (v == "left") config.mouse_stick = 1;
            else if (v == "right") config.mouse_stick = 2;
            else bad("mouse_stick is off, left or right, ignored");
            continue;
        }
        if (name == "mousewheel") {   // v0.10.57: the wheel: the walk keys' pace, the camera's distance or the field of view
            const std::string v = squash(value);
            const int m = (v == "pace" || v == "speed" || v == "walk") ? 0 : (v == "zoom" || v == "distance" || v == "camera") ? 1 : (v == "fov" || v == "fieldofview") ? 2 : -1;
            if (m < 0) { bad("mouse_wheel is pace, zoom or fov, ignored"); continue; }
            config.mouse_wheel = m;
            continue;
        }
        if (name == "mouseinvert") {
            const std::string v = squash(value);
            if (v == "off" || v == "no" || v == "none" || v == "0") config.mouse_invert = 0;
            else if (v == "x") config.mouse_invert = 1;
            else if (v == "y") config.mouse_invert = 2;
            else if (v == "both" || v == "xy") config.mouse_invert = 3;
            else bad("mouse_invert is off, x, y or both, ignored");
            continue;
        }
        if (name == "mousedeadzone") {
            char *tail = nullptr;
            const double v = std::strtod(value.c_str(), &tail);
            if (value.empty() || *tail || !(v >= 0 && v <= 90)) bad("mouse_deadzone is a number from 0 to 90 (percent), ignored");
            else config.mouse_deadzone = v / 100.0;
            continue;
        }
        if (name == "look") {
            const std::string v = squash(value);
            int found = -1;
            for (int i = 0; i < kLookCount; ++i)
                if (v == squash(look_word(i)) || v == std::to_string(i)) found = i;
            if (found < 0) bad("look is sharp edges, sharp, crisp, crisp edges, soft or soft edges, ignored");
            else config.look = found;
            continue;
        }
        if (name == "scale") {
            const std::string v = squash(value);
            if (v.size() == 1 && v[0] >= '1' && v[0] <= '8' && v[0] != '7') config.scale = v[0] - '0';
            else if (v == "auto") config.scale = kScaleAuto;
            else bad("scale is 1, 2, 3, 4, 5, 6, 8 or auto, ignored");
            continue;
        }
        if (name == "renderer") {
            const std::string v = squash(value);
            if (v == "classic" || v == "pcsx2") config.renderer = v == "pcsx2";
            else bad("renderer is classic or pcsx2, ignored");
            continue;
        }
        if (name == "sharp2d") {
            const std::string v = squash(value);
            int found = -1;
            for (int i = 0; i < 3; ++i)
                if (v == squash(sharp_2d_word(i)) || v == std::to_string(i)) found = i;
            if (found < 0) bad("sharp_2d is soft, sharp or sharpest, ignored");
            else config.sharp_2d = found;
            continue;
        }
        if (name == "widescreen") {
            const std::string v = squash(value);
            if (v == "on" || v == "1" || v == "169") config.widescreen = 1;
            else if (v == "off" || v == "0" || v == "43") config.widescreen = 0;
            else bad("widescreen is on or off, ignored");
            continue;
        }
        if (name == "deinterlace") {
            const std::string v = squash(value);
            if (v == "auto" || v == "weave" || v == "0") config.deinterlace = 0;
            else if (v == "off" || v == "none" || v == "1") config.deinterlace = 1;
            else if (v == "blend" || v == "smooth" || v == "2") config.deinterlace = 2;
            else bad("deinterlace is auto, off or blend, ignored");
            continue;
        }
        if (name == "bilinear") {
            const std::string v = squash(value);
            if (v == "auto" || v == "look") config.bilinear = -1;
            else if (v == "off" || v == "nearest" || v == "0") config.bilinear = 0;
            else if (v == "smooth" || v == "on" || v == "1") config.bilinear = 1;
            else if (v == "sharp" || v == "2") config.bilinear = 2;
            else bad("bilinear is auto, off, smooth or sharp, ignored");
            continue;
        }
        if (name == "volume") {
            char *tail = nullptr;
            const long v = std::strtol(value.c_str(), &tail, 10);
            const std::string rest = trim(tail);
            if (tail == value.c_str() || !(rest.empty() || rest == "%") || v < 0 || v > 100) bad("volume is a number from 0 to 100 (percent), ignored");
            else config.volume = static_cast<int>(v);
            continue;
        }
        if (name == "mute" || name == "muteinbackground") {
            const std::string v = squash(value);
            bool &on = name == "mute" ? config.mute : config.mute_background;
            if (v == "on" || v == "yes" || v == "1") on = true;
            else if (v == "off" || v == "no" || v == "0") on = false;
            else bad((name == "mute" ? "mute" : "mute_in_background") + std::string(" is on or off, ignored"));
            continue;
        }
        if (name == "sounddevice") {
            config.sound_device = trim(whole.substr(whole.find('=') + 1));  // the whole line: a device's name may hold " #"
            if (squash(config.sound_device) == "default" || squash(config.sound_device) == "systemdefault") config.sound_device.clear();
            continue;
        }
        if (name == "soundwhenslow") {
            const std::string v = squash(value);
            if (v == "stretched" || v == "stretch") config.sound_as_it_comes = false;
            else if (v == "asitcomes") config.sound_as_it_comes = true;
            else bad("sound_when_slow is stretched or as_it_comes, ignored");
            continue;
        }
        if (name == "inputmode") {
            InputMode mode = InputMode::KeyboardMouse;
            if (parse_input_mode(value, mode)) config.input_mode = mode;
            else bad("input_mode is keyboard_mouse or controller, ignored");
            continue;
        }
        if (name == "controllerport1guid") {
            config.controller_port1_guid = value;
            continue;
        }
        if (name == "controllerport1name") {
            config.controller_port1_name = value;
            continue;
        }
        if (name.size() > 3 && name.compare(0, 3, "pad") == 0) {
            std::string sub_under = name_with_underscore.compare(0, 4, "pad_") == 0 ? name_with_underscore.substr(4) : name.substr(3);
            std::string sub_squash = name.substr(3);
            auto pit = actions.find(sub_under);
            if (pit == actions.end()) pit = actions.find(sub_squash);
            if (pit != actions.end()) {
                PadBind bind;
                if (const std::string why = pad_row_refusal(pit->second); !why.empty()) bad(why + " Ignored.");
                else if (parse_pad_bind(value, bind) && is_guide(bind)) bad("Guide opens the quick menu, ignored");
                else if (parse_pad_bind(value, bind)) config.pad_inputs[pit->second] = bind;
                else bad("'" + value + "' is not a controller button or axis, ignored");
                continue;
            }
        }
        if (name == "pace") {
            if (ps2::pace::parse(value)) config.pace = value;
            else bad("pace is 30, 20, 15, 60 or off (30 copy, 60 copy for a game with one shown buffer), ignored");
            continue;
        }
        if (name == "fpslimit") {
            const std::string v = squash(value);
            if (v == "none" || v == "off" || v == "0" || v == "unlimited") config.fps_limit = 0;
            else {
                const int n = std::atoi(v.c_str());
                if (n >= 30 && n <= 1000) config.fps_limit = n;
                else bad("fps_limit is a number of pictures a second (30 to 1000) or none, ignored");
            }
            continue;
        }
        if (name == "framegeneration") {
            const std::string v = squash(value);
            if (v == "off" || v == "0") config.frame_generation = 0;
            else if (v == "smooth" || v == "on" || v == "1") config.frame_generation = 1;
            else if (v == "predict" || v == "2") config.frame_generation = 2;
            else if (v == "follow" || v == "3") config.frame_generation = 3;   // v0.10.11
            else bad("frame_generation is off, smooth, predict or follow, ignored");
            continue;
        }
        if (name == "graphicsapi") {
            const std::string v = squash(value);
            if (v == "auto") config.graphics_api = 0;
            else if (v == "vulkan") config.graphics_api = 1;
            else if (v == "dx12" || v == "d3d12" || v == "direct3d" || v == "direct3d12") config.graphics_api = 2;
            else bad("graphics_api is auto, vulkan or dx12, ignored");
            continue;
        }
        if (name == "smaa") {
            const std::string v = squash(value);
            if (v == "1" || v == "on" || v == "high") config.smaa = 3;
            else if (v == "0" || v == "off") config.smaa = 0;
            else if (v == "low") config.smaa = 1;
            else if (v == "medium") config.smaa = 2;
            else if (v == "ultra") config.smaa = 4;
            else if (v == "fxaa") config.smaa = 5;
            else if (v == "ssaa") config.smaa = 6;   // v0.10.13: supersampling (the inner resolution twice the screen's, reduced)
            else if (v == "taa" || v == "temporal") config.smaa = 7;   // v0.10.73: over several pictures
            else bad("smaa is off, low, medium, high, ultra, fxaa, ssaa or taa, ignored");
            continue;
        }
        if (name == "lookspeed") {
            char *end = nullptr;
            const double v = std::strtod(value.c_str(), &end);
            if (end != value.c_str() && v >= 0.1 && v <= 10) config.look_speed = v;
            else bad("look_speed is a number from 0.1 to 10, ignored");
            continue;
        }
        if (name == "animlayers") {
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.anim_layers = 1;
            else if (v == "off" || v == "0") config.anim_layers = 0;
            else bad("anim_layers is on or off, ignored");
            continue;
        }
        if (name == "wetlook") {
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.wet_look = 1;
            else if (v == "off" || v == "0") config.wet_look = 0;
            else bad("wet_look is on or off, ignored");
            continue;
        }
        if (name == "subtitles") {
            const std::string v = squash(value);
            if (v == "japanese" || v == "jp" || v == "ja") config.subtitles_jp = 1;
            else if (v == "english" || v == "en") config.subtitles_jp = 0;
            else bad("subtitles is english or japanese, ignored");
            continue;
        }
        if (name == "headfollow") {
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.head_follow = 1;
            else if (v == "off" || v == "0") config.head_follow = 0;
            else bad("head_follow is on or off, ignored");
            continue;
        }
        if (name == "freecamera") {
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.free_camera = 1;
            else if (v == "off" || v == "0") config.free_camera = 0;
            else bad("free_camera is on or off, ignored");
            continue;
        }
        if (name == "cameraorbit") {
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.camera_orbit = 1;
            else if (v == "off" || v == "0") config.camera_orbit = 0;
            else bad("camera_orbit is on or off, ignored");
            continue;
        }
        if (name == "mouselook") {
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.mouse_look = 1;
            else if (v == "off" || v == "0") config.mouse_look = 0;
            else bad("mouse_look is on or off, ignored");
            continue;
        }
        if (name == "sharpen") {
            const std::string v = squash(value);
            if (v == "off" || v == "0") config.sharpen = 0;
            else if (v == "low" || v == "1") config.sharpen = 1;
            else if (v == "medium" || v == "2" || v == "on") config.sharpen = 2;
            else if (v == "high" || v == "3") config.sharpen = 3;
            else bad("sharpen is off, low, medium or high, ignored");
            continue;
        }
        if (name == "blackbars") {
            const std::string v = squash(value);
            char *end = nullptr;
            const long n = std::strtol(v.c_str(), &end, 10);
            if (v == "on") config.black_bars = 100;
            else if (v == "off") config.black_bars = 0;
            else if (!v.empty() && end && *end == '\0' && n >= 0 && n <= 100) config.black_bars = static_cast<int>(n);
            else bad("black_bars is an opacity from 0 (none) to 100, ignored");
            continue;
        }
        if (name == "keyprompts") {
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.key_prompts = 1;
            else if (v == "off" || v == "0") config.key_prompts = 0;
            else bad("key_prompts is on or off, ignored");
            continue;
        }
        if (name == "slowwatch") {   // v0.10.43: the slow watchdog
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.slow_watch = 1;
            else if (v == "off" || v == "0") config.slow_watch = 0;
            else bad("slow_watch is on or off, ignored");
            continue;
        }
        if (name == "debugenv") {   // v0.10.57: switches read at the start (only PS2_ names, upper case, digits and _)
            std::string names, part;
            for (const char raw : value + ",") {
                const char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
                if (ch == ',' || ch == ' ' || ch == ';') {
                    if (part.size() > 4 && part.rfind("PS2_", 0) == 0) names += (names.empty() ? "" : ",") + part;
                    part.clear();
                } else if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_') {
                    part += ch;
                }
            }
            config.debug_env = names;
            continue;
        }
        if (name == "lowres") {   // v0.10.42: the debug's low resolution for quick tests
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.low_res = 1;
            else if (v == "off" || v == "0") config.low_res = 0;
            else bad("low_res is on or off, ignored");
            continue;
        }
        if (name == "recordnote" || name == "recordpictures" || name == "texturepacks") {   // rawdanger-recomp v0.10.28: F9 recordings, packs
            const std::string v = squash(value);
            const int on = v == "on" || v == "1" ? 1 : v == "off" || v == "0" ? 0 : -1;
            if (on < 0) { bad(name + " is on or off, ignored"); continue; }
            (name == "recordnote" ? config.record_ask : name == "texturepacks" ? config.texture_packs : config.record_pictures) = on;
            continue;
        }
        if (name == "controller") {   // rawdanger-recomp v0.10.28: "a:cross b:circle lefttrigger:l2 back:none ..." or "default"
            if (squash(value) == "default") { restore_default_pad(config); continue; }
            std::size_t at = 0;
            while (at < value.size()) {
                while (at < value.size() && (value[at] == ' ' || value[at] == '\t' || value[at] == ',')) ++at;
                std::size_t end = at;
                while (end < value.size() && value[end] != ' ' && value[end] != '\t' && value[end] != ',') ++end;
                if (end == at) break;
                const std::string pair = value.substr(at, end - at);
                at = end;
                const std::size_t colon = pair.find(':');
                const int source = colon == std::string::npos ? -1 : pad_source_from(pair.substr(0, colon));
                if (source < 0) { bad("controller: '" + pair + "' is not source:button (a:cross), ignored"); continue; }
                const std::string target = squash(pair.substr(colon + 1));
                if (target == "none") { config.pad[source] = -1; continue; }
                int action = target == "up" ? DpadUp : target == "down" ? DpadDown : target == "left" ? DpadLeft : target == "right" ? DpadRight : -1;
                for (int a = 0; a < ActionCount && action < 0; ++a)
                    if (squash(kInfo[a].name) == target) action = a;
                if (action < 0 || !pad_bindable(action)) { bad("controller: '" + pair + "': the button after ':' is cross, circle, square, triangle, l1, r1, l2, r2, l3, r3, start, select, up, down, left, right or none"); continue; }
                config.pad[source] = action;
            }
            continue;
        }
        if (name == "overscan") {   // v0.10.29: off, 3, 5, 7 or 10 (per cent of each side; a "%" is fine)
            std::string v = squash(value);
            if (!v.empty() && v.back() == '%') v.pop_back();
            const int i = v == "off" || v == "0" ? 0 : v == "3" ? 1 : v == "5" ? 2 : v == "7" ? 3 : v == "10" ? 4 : -1;
            if (i < 0) bad("overscan is off, 3, 5, 7 or 10, ignored");
            else config.overscan = i;
            continue;
        }
        if (name == "extravoices" || name == "aivoices") {   // (names are compared squashed: no "_"; ai_voices before v0.10.29)
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.ai_voices = 1;
            else if (v == "off" || v == "0") config.ai_voices = 0;
            else bad("extra_voices is on or off, ignored");
            continue;
        }
        if (name == "soundspace") {   // v0.10.35
            const std::string v = squash(value);
            if (v == "off" || v == "0") config.sound_space = 0;
            else if (v == "wide" || v == "speakers" || v == "1") config.sound_space = 1;
            else if (v == "headphones" || v == "3d" || v == "2") config.sound_space = 2;
            else bad("sound_space is off, wide or headphones, ignored");
            continue;
        }
        if (name == "soundquality") {   // v0.10.29
            const std::string v = squash(value);
            if (v == "high" || v == "cubic" || v == "on") config.sound_quality = 1;
            else if (v == "original" || v == "linear" || v == "off") config.sound_quality = 0;
            else bad("sound_quality is high or original, ignored");
            continue;
        }
        if (name == "reverb") {
            const std::string v = squash(value);
            if (v == "place" || v == "on" || v == "1") config.reverb = 2;   // (v0.10.65: "on" before)
            else if (v == "game") config.reverb = 1;
            else if (v == "off" || v == "0") config.reverb = 0;
            else bad("reverb is place, game or off, ignored");
            continue;
        }
        if (name == "windowsize") {
            int w = 0, h = 0;
            if (std::sscanf(value.c_str(), "%dx%d", &w, &h) == 2 && w >= 320 && h >= 224 && w <= 16384 && h <= 16384) config.window_w = w, config.window_h = h;
            else bad("window_size is WIDTHxHEIGHT (1600x900), ignored");
            continue;
        }
        if (name == "menuskin") {
            const std::string v = squash(value);
            if (v == "hazard" || v == "0") config.menu_skin = 0;
            else if (v == "japanese" || v == "jp" || v == "1") config.menu_skin = 1;
            else if (v == "game" || v == "options" || v == "2") config.menu_skin = 2;
            else if (v == "pause" || v == "3") config.menu_skin = 3;
            else bad("menu_skin is hazard, japanese, game or pause, ignored");
            continue;
        }
        if (name == "lensrain") continue;   // rawdanger-recomp: the old off / light / heavy line (rain_on_lens took its place, on by default)
        if (name == "boatsteer") {   // v0.10.68
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.boat_steer = 1;
            else if (v == "off" || v == "0") config.boat_steer = 0;
            else bad("boat_steer is on or off, ignored");
            continue;
        }
        if (name == "uiweather") {   // v0.10.68
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.ui_weather = 1;
            else if (v == "off" || v == "0") config.ui_weather = 0;
            else bad("ui_weather is on or off, ignored");
            continue;
        }
        if (name == "lenssplashes") {   // v0.10.66
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.lens_splash = 1;
            else if (v == "off" || v == "0") config.lens_splash = 0;
            else bad("lens_splashes is on or off, ignored");
            continue;
        }
        if (name == "raindropsize") {   // v0.10.66
            const std::string v = squash(value);
            if (v == "small") config.lens_size = 0;
            else if (v == "normal") config.lens_size = 1;
            else if (v == "large") config.lens_size = 2;
            else bad("rain_drop_size is small, normal or large, ignored");
            continue;
        }
        if (name == "rainonlens") {
            const std::string v = squash(value);
            if (v == "on" || v == "1" || v == "yes" || v == "normal") config.lens_rain = 2;
            else if (v == "light") config.lens_rain = 1;
            else if (v == "heavy") config.lens_rain = 3;
            else if (v == "off" || v == "0" || v == "no") config.lens_rain = 0;
            else bad("rain_on_lens is off, light, normal or heavy, ignored");
            continue;
        }
        if (name == "integerscale" || name == "lensrain") {
            char *tail = nullptr;
            const long v = std::strtol(value.c_str(), &tail, 10);
            if (tail == value.c_str() || v < 0 || v > 2) bad(name == "lensrain" ? "lens_rain is 0, 1 or 2, ignored" : "integer_scale is 0 or 1, ignored");
            else if (name == "lensrain") config.lens_rain = static_cast<int>(v);
            else config.integer_scale = v ? 1 : 0;
            continue;
        }
        if (name == "mastervolume") {
            char *tail = nullptr;
            const long v = std::strtol(value.c_str(), &tail, 10);
            if (tail == value.c_str() || v < 0 || v > 100) bad("master_volume is 0 to 100, ignored");
            else config.master_volume = static_cast<int>(v);
            continue;
        }
        if (name == "ambientocclusion") {
            const std::string v = squash(value);
            if (v == "off" || v == "0") config.ambient_occlusion = 0;
            else if (v == "light" || v == "1" || v == "on") config.ambient_occlusion = 1;
            else if (v == "strong" || v == "2") config.ambient_occlusion = 2;
            else if (v == "high" || v == "3") config.ambient_occlusion = 3;
            else bad("ambient_occlusion is off, light, strong or high, ignored");
            continue;
        }
        {   // v0.10.36: bloom, depth_of_field, motion_blur, colour_grade (color_grade), contact_shadows
            int which = -1;
            for (int k = 0; k < 6; ++k)
                if (name == kPostKeys[k]) which = k;
            if (name == "colorgrade" || name == "colorgrading" || name == "colourgrading") which = 3;
            if (which >= 0) {
                const std::string v = squash(value);
                int found = -1;
                for (int k = 0; k < kPostCounts[which]; ++k)
                    if (v == kPostWords[which][k] || v == std::to_string(k)) found = k;
                if (v == "on") found = 1;
                if (which == 3 && (v == "bleachbypass")) found = 4;
                if (which == 5 && (v == "off" || v == "game" || v == "thegames")) found = 0;   // v0.10.48: the characters' shadows (the game's own, theirs soft or dark)
                if (which == 5 && (v == "soft" || v == "dark" || v == "slanted")) found = 1;   // (v0.10.57: the shapes left out; the game's, improved)
                if (found >= 0) config.post[which] = found;
                else bad(std::string(kPostLines[which]) + ": a value it does not know, ignored");
                continue;
            }
        }
        if (name == "postprocessing") {
            const std::string v = squash(value);
            if (v == "fast" || v == "1") config.filter_pass = 1;
            else if (v == "original" || v == "0") config.filter_pass = 0;
            else bad("post_processing is fast or original, ignored");
            continue;
        }
        if (name == "firstpersonfov") {   // v0.10.32
            if (value == "ps2" || value == "game" || value == "0") { config.first_person_fov = 0; continue; }
            char *end = nullptr;
            const long v = std::strtol(value.c_str(), &end, 10);
            if (end != value.c_str() && v >= 30 && v <= 130) config.first_person_fov = static_cast<int>(v);
            else bad("first_person_fov is ps2 or degrees across, from 30 to 130 (\"90 deg\"), ignored");
            continue;
        }
        if (name == "drivesteer") {   // v0.10.33
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.drive_steer = 1;
            else if (v == "off" || v == "0") config.drive_steer = 0;
            else bad("drive_steer is on or off, ignored");
            continue;
        }
        if (name == "driveback") {   // v0.10.32
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.drive_back = 1;
            else if (v == "off" || v == "0") config.drive_back = 0;
            else bad("drive_back is on or off, ignored");
            continue;
        }
        if (name == "driveview") {   // v0.10.74
            const std::string v = squash(value);
            if (v == "seat" || v == "on" || v == "1") config.drive_view = 1;
            else if (v == "outside" || v == "off" || v == "0") config.drive_view = 0;
            else bad("drive_view is outside or seat, ignored");
            continue;
        }
        if (name == "carwindows") {   // v0.10.74
            const std::string v = squash(value);
            if (v == "clear" || v == "on" || v == "1") config.car_windows = 1;
            else if (v == "ps2" || v == "off" || v == "0") config.car_windows = 0;
            else bad("car_windows is clear or ps2, ignored");
            continue;
        }
        if (name == "firstpersontoggle" || name == "firstpersonwalk") {   // v0.10.74
            const std::string v = squash(value);
            int &to = name == "firstpersonwalk" ? config.first_person_walk : config.first_person_toggle;
            if (v == "on" || v == "1") to = 1;
            else if (v == "off" || v == "0") to = 0;
            else bad("first_person_toggle and first_person_walk are on or off, ignored");
            continue;
        }
        if (name == "firstpersonbody") {   // v0.10.32
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.first_person_body = 1;
            else if (v == "off" || v == "0") config.first_person_body = 0;
            else bad("first_person_body is on or off, ignored");
            continue;
        }
        if (name == "fieldofview" || name == "fov") {
            if (value == "ps2" || value == "game" || value == "0") { config.field_of_view = 0; continue; }
            char *end = nullptr;
            const long v = std::strtol(value.c_str(), &end, 10);
            const bool degrees = end && (std::strstr(end, "deg") != nullptr || std::strstr(end, "\xC2\xB0") != nullptr);
            if (end != value.c_str() && degrees && v >= 30 && v <= 130) config.field_of_view = static_cast<int>(v);
            else if (end != value.c_str() && !degrees && v >= 80 && v <= 150)   // before v0.10.4: per cent of the game's (16:9)
                config.field_of_view = v == 100 ? 0 : static_cast<int>(std::lround(2.0 * std::atan(320.0 / 576.0 * v / 100.0) * 57.29578));
            else bad("field_of_view is ps2 or degrees across, from 30 to 130 (\"90 deg\"), ignored");
            continue;
        }
        if (name == "menusize") {
            const std::string v = squash(value);
            if (v == "normal" || v == "small" || v == "0") config.menu_size = 0;
            else if (v == "large" || v == "1") config.menu_size = 1;
            else if (v == "huge" || v == "2") config.menu_size = 2;
            else bad("menu_size is normal, large or huge, ignored");
            continue;
        }
        if (name == "wheelclick") {
            const std::string v = squash(value);
            if (v == "reset" || v == "on" || v == "1") config.wheel_click = 1;
            else if (v == "off" || v == "none" || v == "0") config.wheel_click = 0;
            else bad("wheel_click is reset or off, ignored");
            continue;
        }
        if (name == "waterdrips") {
            const std::string v = squash(value);
            if (v == "improved" || v == "on" || v == "1") config.water_drips = 1;
            else if (v == "game" || v == "0") config.water_drips = 0;
            else if (v == "off" || v == "none") config.water_drips = 2;
            else bad("water_drips is improved, game or off, ignored");
            continue;
        }
        if (name == "deband" || name == "lampshadows" || name == "mapdirt") {   // v0.10.72
            const std::string v = squash(value);
            const int n = v == "off" || v == "0" || v == "keep" ? 0 : v == "on" || v == "1" || v == "slow" ? 1 : v == "strong" || v == "2" || v == "normal" ? 2 : v == "quick" || v == "3" ? 3 : -1;
            if (n < 0 || (name == "lampshadows" && n > 1) || (name == "deband" && n > 2)) bad("deband is off, on or strong; lamp_shadows on or off; map_dirt keep, slow, normal or quick, ignored");
            else (name == "deband" ? config.deband : name == "mapdirt" ? config.map_dirt : config.lamp_shadows) = n;
            continue;
        }
        if (name.rfind("waterdrips", 0) == 0) {   // v0.10.71
            static const char *const kNames[] = {"waterdripssize", "waterdripslength", "waterdripslight", "waterdripsamount"};
            int which = -1;
            for (int i = 0; i < 4; ++i) if (name == kNames[i]) which = i;
            char *end = nullptr;
            const std::string v = squash(value);
            const long n = std::strtol(v.c_str(), &end, 10);
            if (which < 0) bad("water_drips has _size, _length, _light and _amount, ignored");
            else if (end == v.c_str() || n < kDripLow[which] || n > kDripHigh[which]) bad("this water_drips line is a percentage out of its range, ignored");
            else config.drip_tune[which] = static_cast<int>(n);
            continue;
        }
        if (name == "popupsize") {
            const std::string v = squash(value);
            if (v == "small" || v == "0") config.popup_size = 0;
            else if (v == "normal" || v == "1") config.popup_size = 1;
            else if (v == "large" || v == "2") config.popup_size = 2;
            else if (v == "huge" || v == "3") config.popup_size = 3;
            else bad("popup_size is small, normal, large or huge, ignored");
            continue;
        }
        if (name == "keysversion") continue;   // v0.10.28 (with_new_defaults)
        if (name == "livemaplabelsize" || name == "livemaplabelcolour" || name == "livemaplabelcolor" || name == "livemaplabelstyle") {   // v0.10.64
            const std::string v = squash(value);
            const int what = name == "livemaplabelsize" ? 0 : name == "livemaplabelstyle" ? 2 : 1;
            int n = -1;
            for (int k = 0; live_map_label_word(what, k); ++k) if (v == live_map_label_word(what, k)) n = k;
            if (n < 0) { bad(std::string(what == 0 ? "live_map_label_size is small, normal, large or huge" : what == 1 ? "live_map_label_colour is paper, white, yellow, orange, green or cyan" : "live_map_label_style is band, outline or shadow") + ", ignored"); continue; }
            (what == 0 ? config.live_map_label_size : what == 1 ? config.live_map_label_colour : config.live_map_label_style) = n;
            continue;
        }
        if (name == "livemaplabelrange") {
            const int n = squash(value) == "all" ? 0 : std::atoi(value.c_str());
            if (n < 0 || n > 200) { bad("live_map_label_range is a distance in metres (5 to 200) or all, ignored"); continue; }
            config.live_map_label_range = n;
            continue;
        }
        if (name == "submitthread") {   // v0.10.64
            const std::string v = squash(value);
            if (v == "auto") config.submit_thread = 0;
            else if (v == "on" || v == "1") config.submit_thread = 1;
            else if (v == "off" || v == "0") config.submit_thread = 2;
            else bad("submit_thread is auto, on or off, ignored");
            continue;
        }
        if (name == "tilethread") {   // v0.10.29: the tile helper thread
            const std::string v = squash(value);
            if (v == "auto") config.tile_thread = 0;
            else if (v == "on" || v == "1") config.tile_thread = 1;
            else if (v == "off" || v == "0") config.tile_thread = 2;
            else bad("tile_thread is auto, on or off, ignored");
            continue;
        }
        if (name == "fog") {   // v0.10.29: the distance fog
            const std::string v = squash(value);
            if (v == "game" || v == "on" || v == "0") config.fog = 0;
            else if (v == "light" || v == "half" || v == "1") config.fog = 1;
            else if (v == "off" || v == "none" || v == "2") config.fog = 2;
            else bad("fog is game, light or off, ignored");
            continue;
        }
        if (name == "steadyspeed") {   // v0.10.65
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.steady_speed = 1;
            else if (v == "off" || v == "0") config.steady_speed = 0;
            else bad("steady_speed is on or off, ignored");
            continue;
        }
        if (name == "rainlook") {   // v0.10.65
            const std::string v = squash(value);
            if (v == "improved" || v == "on" || v == "1") config.rain_look = 1;
            else if (v == "game" || v == "off" || v == "0") config.rain_look = 0;
            else bad("rain_look is improved or game, ignored");
            continue;
        }
        if (name == "handlight") {   // v0.10.63: the hand lamps' light
            const std::string v = squash(value);
            if (v == "soft" || v == "on" || v == "1") config.hand_light = 1;
            else if (v == "game" || v == "off" || v == "0") config.hand_light = 0;
            else bad("hand_light is soft or game, ignored");
            continue;
        }
        if (name == "crowdcards") {   // v0.10.62: the crowd's cut-out people
            const std::string v = squash(value);
            if (v == "upright" || v == "on" || v == "1" || v == "stand" || v == "standing") config.crowd_cards = 1;
            else if (v == "game" || v == "off" || v == "0" || v == "camera") config.crowd_cards = 0;
            else bad("crowd_cards is upright or game, ignored");
            continue;
        }
        if (name == "wetsheen") {   // v0.10.29: the wet sheen
            const std::string v = squash(value);
            if (v == "on" || v == "1") config.wet_sheen = 1;
            else if (v == "off" || v == "0") config.wet_sheen = 0;
            else bad("wet_sheen is on or off, ignored");
            continue;
        }
        if (name == "rimlight") {   // v0.10.29: the characters' rim light
            const std::string v = squash(value);
            if (v == "off" || v == "0") config.rim_light = 0;
            else if (v == "soft" || v == "on" || v == "1") config.rim_light = 1;
            else if (v == "strong" || v == "2") config.rim_light = 2;
            else bad("rim_light is off, soft or strong, ignored");
            continue;
        }
        if (name == "characterlight") {   // v0.10.29: softer character lighting
            const std::string v = squash(value);
            if (v == "soft" || v == "on") config.char_light = 1;
            else if (v == "game" || v == "off") config.char_light = 0;
            else bad("character_light is soft or game, ignored");
            continue;
        }
        if (name == "hudshape") {   // v0.10.29: the HUD's shape in widescreen
            const std::string v = squash(value);
            if (v == "4:3" || v == "43" || v == "kept" || v == "on") config.hud_shape = 1;
            else if (v == "stretched" || v == "off") config.hud_shape = 0;
            else bad("hud_shape is 4:3 or stretched, ignored");
            continue;
        }
        if (name == "hud") {   // v0.10.29: the dynamic HUD
            const std::string v = squash(value);
            if (v == "moving" || v == "dynamic") config.hud_show = 1;
            else if (v == "always") config.hud_show = 0;
            else if (v == "needed" || v == "events") config.hud_show = 2;
            else if (v == "off" || v == "never" || v == "hidden") config.hud_show = 3;
            else bad("hud is always, moving, needed or off, ignored");
            continue;
        }
        if (name == "hudafter" || name == "livemapafter") {   // v0.10.29: how long the HUD / live map stays, in seconds
            const int n = std::atoi(squash(value).c_str());
            if (n < 1 || n > 60) { bad(std::string(name == "hudafter" ? "hud_after" : "live_map_after") + " is 1 to 60 seconds, ignored"); continue; }
            (name == "hudafter" ? config.hud_after : config.live_map_after) = n;
            continue;
        }
        if (name == "livemappaper" || name == "livemapsaves" || name == "livemapnotes") {   // v0.10.65
            const std::string v = squash(value);
            const bool paper = name == "livemappaper";
            const int n = (v == "on" || v == "all" || v == "shown" || v == "1" || v == "yes") ? 1 : (v == "off" || v == "found" || v == "hidden" || v == "0" || v == "no") ? 0 : -1;
            if (n < 0) { bad(paper ? "live_map_paper is on or off, ignored" : name == "livemapnotes" ? "live_map_notes is hidden or shown, ignored" : "live_map_saves is found or all, ignored"); continue; }
            (paper ? config.live_map_paper : name == "livemapnotes" ? config.live_map_notes : config.live_map_saves) = n;
            continue;
        }
        if (name == "livemapcutscenes" || name == "livemapcar" || name == "livemapname" || name == "livemaplabels") {   // v0.10.29 (name v0.10.57, labels v0.10.60)
            const std::string v = squash(value);
            const int n = (v == "on" || v == "1" || v == "yes") ? 1 : (v == "off" || v == "0" || v == "no") ? 0 : -1;
            if (n < 0) { bad(std::string(name == "livemapcar" ? "live_map_car" : name == "livemapname" ? "live_map_name" : name == "livemaplabels" ? "live_map_labels" : "live_map_cutscenes") + " is on or off, ignored"); continue; }
            (name == "livemapcar" ? config.live_map_car : name == "livemapname" ? config.live_map_name : name == "livemaplabels" ? config.live_map_labels : config.live_map_events) = n;
            continue;
        }
        if (name == "livemapshow") {   // v0.10.28
            const std::string v = squash(value);
            if (v == "moving" || v == "dynamic") config.live_map_show = 1;
            else if (v == "always") config.live_map_show = 0;
            else bad("live_map_show is moving or always, ignored");
            continue;
        }
        if (name == "livemapturn") {   // v0.10.28
            const std::string v = squash(value);
            if (v == "player" || v == "on") config.live_map_turn = 1;
            else if (v == "north" || v == "off") config.live_map_turn = 0;
            else bad("live_map_turn is player or north, ignored");
            continue;
        }
        if (name == "livemap" || name == "livemapzoom" || name == "livemapcorner" || name == "livemapopacity") {   // v0.10.28
            const std::string v = squash(value);
            int n = -1;
            if (name == "livemap") {
                for (int k = 0; k < 4; ++k) if (v == squash(live_map_size_word(k))) n = k;
                if (v == "on") n = 2;
                if (n < 0) { bad("live_map is off, small, medium or large, ignored"); continue; }
                config.live_map = n;
            } else if (name == "livemapcorner") {
                for (int k = 0; k < 4; ++k) if (v == squash(live_map_corner_word(k))) n = k;
                if (n < 0) { bad("live_map_corner is top right, top left, bottom right or bottom left, ignored"); continue; }
                config.live_map_corner = n;
            } else {
                n = std::atoi(v.c_str());
                if (name == "livemapzoom") {
                    if (n < 1 || n > 3) { bad("live_map_zoom is 1, 2 or 3, ignored"); continue; }
                    config.live_map_zoom = n;
                } else {
                    if (n < 40 || n > 100) { bad("live_map_opacity is 40 to 100, ignored"); continue; }
                    config.live_map_opacity = n;
                }
            }
            continue;
        }
        if (name == "keysonscreen") {
            const std::string v = squash(value);
            if (v == "on" || v == "1" || v == "yes") config.keys_on_screen = 1;
            else if (v == "off" || v == "0" || v == "no") config.keys_on_screen = 0;
            else bad("keys_on_screen is on or off, ignored");
            continue;
        }
        if (name == "menugameruns") {
            const std::string v = squash(value);
            if (v == "on" || v == "1" || v == "yes") config.menu_game_runs = 1;
            else if (v == "off" || v == "0" || v == "no") config.menu_game_runs = 0;
            else bad("menu_game_runs is on or off, ignored");
            continue;
        }
        if (name == "pauseunfocused") {
            const std::string v = squash(value);
            if (v == "on" || v == "1" || v == "yes") config.pause_unfocused = 1;
            else if (v == "off" || v == "0" || v == "no") config.pause_unfocused = 0;
            else bad("pause_unfocused is on or off, ignored");
            continue;
        }
        if (name == "mousespeed") {
            char *tail = nullptr;
            const double v = std::strtod(value.c_str(), &tail);
            if (value.empty() || *tail || !(v >= 0.1 && v <= 10.0)) bad("mouse_speed is a number from 0.1 to 10, ignored");
            else config.mouse_speed = v;
            continue;
        }
        auto it = actions.find(name_with_underscore);
        if (it == actions.end()) it = actions.find(name);
        if (it == actions.end()) {
            bad("unknown name '" + trim(line.substr(0, eq)) + "', ignored");
            continue;
        }
        std::vector<int> inputs;
        // 'help = H' and 'menu = M' were the keys of earlier versions (H showed the key card and was easy to hit by mistake): files
        // that still have them from the old default are not honoured; any other key written there is
        if (squash(value) == "h" && it->second == Help) continue;
        if (squash(value) == "m" && it->second == Menu) continue;
        const bool none = squash(value) == "none" || value.empty();
        std::size_t from = 0;
        while (!none && from <= value.size()) {
            std::size_t comma = value.find(',', from);
            if (comma == std::string::npos) comma = value.size();
            std::string token = trim(value.substr(from, comma - from));
            from = comma + 1;
            if (token.empty()) continue;  // the comma key itself is written "Comma"
            int input = 0;
            if (!lookup(token, input)) {
                bad("'" + token + "' is not a key or mouse button, that one is ignored");
            } else if (is_reserved(input)) {
                bad("'" + token + "' is one of the program's own keys (F1, F2, F5, F8, F9, F11), that one is ignored");
            } else if (std::find(inputs.begin(), inputs.end(), input) == inputs.end()) {
                inputs.push_back(input);
            }
        }
        if (inputs.empty() && !none) {
            problems.push_back("line " + std::to_string(number) + ": nothing usable for " + kInfo[it->second].name + ", the default stays");
            continue;
        }
        config.inputs[it->second] = inputs;
    }
}

namespace {

std::string list(const Config &c, int action) {
    std::string out;
    for (int input : c.inputs[action]) out += (out.empty() ? "" : ", ") + input_name(input);
    return out.empty() ? "none" : out;
}

}  // namespace

std::string default_file_text() {
    const Config c = defaults();
    std::string t =
        "# keys.ini: which key or mouse button works which button of the game's controller.\n"
        "#\n"
        "# Change a line, save the file, click back into the game window: the new keys are used at once.\n"
        "# Delete the file to get the original keys back (it is written again the next time the game starts).\n"
        "#\n"
        "# A line is   name = key, key, key   (several keys for one button are fine; 'none' means no key).\n"
        "# Keys are written the English way: Space, Enter, Esc, Tab, Left Shift, Left Ctrl, Backspace, Up, Down, A, B, 1, 2, ...\n"
        "# and mean the place on the keyboard, whatever is printed there: on a German keyboard 'Z' is the key labelled Y.\n"
        "# Mouse: Left Mouse, Right Mouse, Middle Mouse, Mouse X1 and Mouse X2 (the two side buttons), Wheel Up, Wheel Down.\n"
        "# F1, F2, F5, F8, F9 and F11 belong to the program (quick menu, picture look, quick save, quick load, recording\n"
        "# (F9 starts and stops it; Shift+F9 a problem report at once), full screen). On some laptops they need the Fn key: Fn + F1 opens the quick menu.\n"
        "# A line that cannot be read is ignored and written to the log (logs folder); the rest still works.\n"
        "\n";
    for (int a = 0; a < ActionCount; ++a) {
        if (kInfo[a].comment[0]) t += std::string(a ? "\n" : "") + "# " + kInfo[a].comment + "\n";
        t += std::string(kInfo[a].name) + std::string(12 - std::min<std::size_t>(11, std::strlen(kInfo[a].name)), ' ') + "= " + list(c, a) + "\n";
    }
    t +=
        "\n# A game controller's buttons (rawdanger-recomp): the quick menu's keys page rebinds them (press a controller button on a\n"
        "# line), or write   controller = a:cross b:circle x:square y:triangle leftshoulder:l1 rightshoulder:r1 lefttrigger:l2\n"
        "# righttrigger:r2 leftstick:l3 rightstick:r3 back:select start:start dpup:dpad_up ...   (A is the bottom face button, Cross on\n"
        "# a PlayStation controller; 'none' leaves one unused; 'default' is the layout above). The sticks stay sticks.\n"
        "controller = default\n"
        "\n# The mouse can also push a stick (off, left or right). Off: the mouse only clicks. On: the pointer is locked in the window\n"
        "# and moving the mouse pushes that stick; mouse_speed is how far (1 is a good start). mouse_invert turns a direction\n"
        "# round: off, x (left and right), y (up and down) or both. mouse_deadzone (0 to 90 percent) pushes the stick that far\n"
        "# as soon as the mouse moves, for games that ignore a stick pushed only a little.\n"
        "mouse_stick = off\n"
        "mouse_speed = 1\n"
        "mouse_invert = off\n"
        "mouse_deadzone = 0\n"
        "\n# How the picture is enlarged to the window (F2 in the game goes through these and writes the choice here):\n"
        "#   sharp_edges   sharp, and the jagged stairs along edges are smoothed (the default)\n"
        "#   sharp         a cubic enlargement plus light sharpening: text and the health bar keep their edges\n"
        "#   crisp         hard pixels, only their borders blend\n"
        "#   crisp_edges   crisp, and the jagged stairs along edges are smoothed\n"
        "#   soft          a smooth blend, like an old TV\n"
        "#   soft_edges    soft, and the jagged stairs along edges are smoothed\n"
        "look = " + std::string(look_word(kDefaultLook)) + "\n"
        "\n# Two more switches for the classic renderer's picture; the quick menu (F1) writes them here. deinterlace: auto (the two\n"
        "# halves of an interlaced picture are blended), off, or blend (also blends neighbouring lines, against combs in films).\n"
        "# bilinear, for the crisp and soft looks only: auto (as the look says), off (hard pixels), smooth or sharp.\n"
        "# deinterlace = auto\n"
        "# bilinear = auto\n"
        "\n# The inner resolution: 1, 2, 3 or 4 times the console's (sharper, and more work for the graphics chip), up to 8 with the pcsx2\n"
        "# renderer. Used when the game starts; the quick menu (F1) writes it here. PS2_SCALE, when it is set, wins over this line.\n"
        "# scale = 1   (or auto: the one that fits the screen, chosen when the game starts)\n"
        "\n# Who draws the picture: classic (our own, the default) or pcsx2 (PCSX2's, in programs built with it). Used when the game starts;\n"
        "# the quick menu (F1) changes it while the game runs and writes it here. PS2_GS, when it is set, wins over this line.\n"
        "# renderer = classic\n"
        "\n# Text, icons and menus drawn at the console's own size, when the inner resolution is above 1: soft (plain bilinear, as\n"
        "# before), sharp (the default: each texel keeps its colour, its edges stay smooth) or sharpest. Used when the game starts;\n"
        "# the quick menu (F1) writes it here. PS2_SHARP_2D (0, 1, 2), when it is set, wins over this line.\n"
        "# sharp_2d = sharp\n"
        "\n# The picture pace, for a game that runs too fast because it moves on once per picture: 30 holds it to one new picture every\n"
        "# second TV refresh, as a real PS2 shows it (20: every third). 60 or off turns it off, also for a game the program paces by\n"
        "# itself. Used when the game starts. PS2_PACE, when it is set, wins over this line. When the log's last [pace] line says the game\n"
        "# copies its pictures into one buffer, write 'copy' after the number (pace = 30 copy).\n"
        "# 60 copy (or 60 flip, for a game that swaps two buffers) is for a menu that is slow because the game draws several pictures per\n"
        "# refresh and the TV shows only one: the game then waits for the next refresh. Speed and pictures a second stay the same.\n"
        "# pace = 30\n"
        "\n# Widescreen: on shows a 16:9 picture (with the game's widescreen patch, when it has one), off the console's 4:3. The quick\n"
        "# menu (F1) switches it while the game runs and writes it here. Without this line the game's own setting is used.\n"
        "# widescreen = on\n"
        "\n# The sound; the quick menu (F1, Sound) changes these while the game runs and writes them here. volume: 0 to 100 percent, 100 is\n"
        "# the game's own loudness. mute_in_background: silent while another window is in front. sound_device: default, or a device's\n"
        "# name as the menu wrote it. sound_when_slow: stretched (no gaps when the game runs slow) or as_it_comes (with gaps);\n"
        "# PS2_AUDIO_STRETCH, when it is set, wins over that line.\n"
        "# volume = 100\n"
        "# mute = off\n"
        "# mute_in_background = off\n"
        "# sound_device = default\n"
        "# sound_when_slow = stretched\n"
        "\n# The controller; the quick menu (F1, Change keys) writes these lines. input_mode: keyboard_mouse (the keyboard, the mouse and a\n"
        "# controller work together) or controller (only the controller plays, the keyboard still opens the menu). controller_port1_guid\n"
        "# and controller_port1_name: the controller chosen for player 1. pad_ and a button's name from above: which button of your\n"
        "# controller works it, for example a, b, x, y, back, start, leftshoulder, rightshoulder, leftstick, rightstick, dpup, dpdown,\n"
        "# dpleft, dpright, axis:lefttrigger+, axis:righttrigger+, or none.\n"
        "# input_mode = keyboard_mouse\n"
        "# pad_cross = a\n"
        "\n# (which set of default keys this file was written with: the program updates the lines still at older defaults once)\n"
        "keys_version = 4\n";
    return t;
}

std::string card_text(const Config &c) {
    std::string t = "The game window must be in front.\n\n";
    const auto line = [&](const std::string &label, const std::string &keys) { t += label + ":  " + keys + "\n"; };
    line("Walk (up, left, down, right)", list(c, LeftUp) + ", " + list(c, LeftLeft) + ", " + list(c, LeftDown) + ", " + list(c, LeftRight));
    std::string roll;
    for (int input : c.inputs[Roll]) roll += (roll.empty() ? "" : " or ") + input_name(input);
    if (!roll.empty()) line("Right stick with the walk keys", "hold " + roll);
    line("Cross", list(c, Cross));
    line("Square", list(c, Square));
    line("Triangle", list(c, Triangle));
    line("Circle", list(c, Circle));
    line("L1", list(c, L1));
    line("R1", list(c, R1));
    line("L2", list(c, L2));
    line("R2", list(c, R2));
    line("L3 and R3 together", list(c, Rage));
    line("Map (R3)", list(c, Map));
    line("Start (pause, press start)", list(c, Start));
    line("Select", list(c, Select));
    line("D-pad (menus)", list(c, DpadUp) + ", " + list(c, DpadDown) + ", " + list(c, DpadLeft) + ", " + list(c, DpadRight));
    line("L3, R3 (sticks pressed in)", list(c, L3) + ", " + list(c, R3));
    t += "\nF1: the quick menu (save, load, picture look, resolution, full screen, sound, show or change keys, quit)";
    if (!c.inputs[Menu].empty()) t += "; also " + list(c, Menu);
    t += "\nOn a controller: hold Select, then press Start (or press the Guide button)\n";
    t += "F5 quick save   F8 quick load   F9 record (F9 again stops)   Shift+F9 something is wrong   F11 full screen\n";
    t += "F2 picture look, now: " + std::string(look_name(c.look < 0 ? kDefaultLook : c.look)) + " (raw pixels, soft, sharp, FSR 1; each with or without smooth edges)\n";
    t += "On some laptops the F keys need the Fn key held down: Fn + F1 opens the quick menu. The buttons below work without Fn.\n";
    if (!c.inputs[Help].empty()) t += "This card at once: " + list(c, Help) + "\n";
    return t;
}

std::vector<std::pair<std::string, std::string>> screen_rows(const Config &c, bool mouse_camera) {
    std::vector<std::pair<std::string, std::string>> rows;
    const auto first = [&](int a) { return c.inputs[a].empty() ? std::string("-") : short_input_name(c.inputs[a].front()); };
    const auto all = [&](int a) {
        std::string t;
        for (int input : c.inputs[a]) t += (t.empty() ? "" : " / ") + short_input_name(input);
        return t.empty() ? std::string("-") : t;
    };
    const auto add = [&](const char *what, const std::string &keys) { if (keys != "-") rows.emplace_back(what, keys); };
    add("Move", first(LeftUp) + " " + first(LeftLeft) + " " + first(LeftDown) + " " + first(LeftRight));
    add("Camera", mouse_camera ? std::string("Mouse") : first(RightUp) + " " + first(RightLeft) + " " + first(RightDown) + " " + first(RightRight));
    add("Act (O)", all(Circle));
    add("OK / walk (X)", all(Cross));
    add("Look (Tri)", all(Triangle));
    add("Shout (L1)", all(L1));
    add("Brace (R1)", all(R1));
    add("Cam behind (L2)", all(L2));
    add("Map", all(Map));
    add("Square", all(Square));
    add("R2", all(R2));
    add("L3", all(L3));
    add("R3", all(R3));
    add("Start", all(Start));
    add("Select", all(Select));
    add("D-pad", first(DpadUp) + " " + first(DpadLeft) + " " + first(DpadDown) + " " + first(DpadRight));
    rows.emplace_back("Menu", "F1");
    rows.emplace_back("Save / load", "F5 / F8");
    rows.emplace_back("Fast forward", "F6 (hold)");
    rows.emplace_back("Record / stop", "F9");
    rows.emplace_back("This list", "F10");
    return rows;
}

const char *action_label(int action) {
    static const char *const labels[kChangeableCount] = {
        "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right", "Left stick Up", "Left stick Down", "Left stick Left", "Left stick Right",
        "Right stick Up", "Right stick Down", "Right stick Left", "Right stick Right", "OK / walk (Cross)", "Act: talk, take (Circle)", "Square",
        "Look first-person (Triangle)", "Shout (L1)", "Brace, crawl (R1)", "Camera behind (L2)", "R2", "L3", "R3", "Pause (Start)", "Select", "Walk keys turn too",
        "L3 + R3 together", "Map (R3)"};   // (v0.10.69: these two were "Roll" and "Rage", named after another game)
    return action >= 0 && action < kChangeableCount ? labels[action] : action_name(action);
}

std::string keys_text(const Config &config, int action) { return list(config, action); }

namespace {

// the way a key is written in keys.ini: its name when reading that name gives the key back, else "key <scancode number>"
std::string file_name(int input) {
    const std::string name = input_name(input);
    int back = 0;
    if (lookup(name, back) && back == input) return name;
    return "key " + std::to_string(input);
}

}  // namespace

std::string with_inputs(const std::string &file_text, int action, const std::vector<int> &inputs) {
    std::string keys;
    for (int input : inputs) keys += (keys.empty() ? "" : ", ") + file_name(input);
    if (keys.empty()) keys = "none";
    const std::string name = kInfo[action].name;
    return with_line(file_text, squash(name), name + std::string(12 - std::min<std::size_t>(11, name.size()), ' ') + "= " + keys);
}

bool assign_input(Config &config, int action, int input, std::vector<int> &changed, std::string &message) {
    changed.clear();
    if (action < 0 || action >= kChangeableCount) return false;
    if (is_reserved(input)) {
        message = input_name(input) + " belongs to the program. Press another key.";
        return false;
    }
    const std::vector<int> old = config.inputs[action];
    if (old.size() == 1 && old[0] == input) {
        message = std::string(action_label(action)) + " already has " + input_name(input) + ".";
        return true;
    }
    // what moves to the other button: the keys this line had (without the one it takes)
    std::vector<int> moved;
    for (int k : old)
        if (k != input) moved.push_back(k);
    config.inputs[action] = {input};
    changed.push_back(action);
    std::string swapped;
    for (int other = 0; other < ActionCount; ++other) {
        if (other == action) continue;
        std::vector<int> &keys = config.inputs[other];
        if (std::find(keys.begin(), keys.end(), input) == keys.end()) continue;
        keys.erase(std::remove(keys.begin(), keys.end(), input), keys.end());
        if (other < kChangeableCount)  // (help and menu only lose the key)
            for (int k : moved)
                if (std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
        changed.push_back(other);
        std::string what;
        for (int k : moved)
            if (std::find(keys.begin(), keys.end(), k) != keys.end()) what += (what.empty() ? "" : ", ") + input_name(k);
        swapped += std::string(" ") + action_label(other) + (what.empty() ? " lost it." : " got " + what + ".");
    }
    message = std::string(action_label(action)) + " now has " + input_name(input) + "." + swapped;
    return true;
}

// ---- rawdanger-recomp v0.10.28: controller rebinding ----

bool pad_bindable(int action) { return (action >= DpadUp && action <= DpadRight) || (action >= Cross && action <= Select); }

std::string pad_source_name(int source, bool ps) {
    if (source == kPadTriggerLeft) return ps ? "L2" : "LT";
    if (source == kPadTriggerRight) return ps ? "R2" : "RT";
    switch (source) {
    case SDL_CONTROLLER_BUTTON_A: return ps ? "Cross" : "A";
    case SDL_CONTROLLER_BUTTON_B: return ps ? "Circle" : "B";
    case SDL_CONTROLLER_BUTTON_X: return ps ? "Square" : "X";
    case SDL_CONTROLLER_BUTTON_Y: return ps ? "Triangle" : "Y";
    case SDL_CONTROLLER_BUTTON_BACK: return ps ? "Share" : "View";
    case SDL_CONTROLLER_BUTTON_GUIDE: return ps ? "PS" : "Guide";
    case SDL_CONTROLLER_BUTTON_START: return ps ? "Options" : "Menu";
    case SDL_CONTROLLER_BUTTON_LEFTSTICK: return ps ? "L3" : "LS";
    case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return ps ? "R3" : "RS";
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return ps ? "L1" : "LB";
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return ps ? "R1" : "RB";
    case SDL_CONTROLLER_BUTTON_DPAD_UP: return "Pad Up";
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return "Pad Down";
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return "Pad Left";
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return "Pad Right";
    case SDL_CONTROLLER_BUTTON_MISC1: return ps ? "Mute" : "Share";
    case SDL_CONTROLLER_BUTTON_PADDLE1: return "Paddle 1";
    case SDL_CONTROLLER_BUTTON_PADDLE2: return "Paddle 2";
    case SDL_CONTROLLER_BUTTON_PADDLE3: return "Paddle 3";
    case SDL_CONTROLLER_BUTTON_PADDLE4: return "Paddle 4";
    case SDL_CONTROLLER_BUTTON_TOUCHPAD: return "Touchpad";
    default: return "Button " + std::to_string(source);
    }
}

std::string pad_text(const Config &config, int action, bool ps) {
    std::string t;
    for (int s = 0; s < kPadSources; ++s)
        if (config.pad[s] == action) t += (t.empty() ? "" : ", ") + pad_source_name(s, ps);
    return t;
}

bool assign_pad(Config &config, int action, int source, bool ps, std::string &message) {
    if (source < 0 || source >= kPadSources) return false;
    if (source == SDL_CONTROLLER_BUTTON_GUIDE) {
        message = pad_source_name(source, ps) + " belongs to the program (it opens this menu). Press another button.";
        return false;
    }
    if (!pad_bindable(action)) {
        message = std::string(action_label(action)) + " takes keys only (the controller's sticks stay sticks). Press a key, or Esc.";
        return false;
    }
    if (config.pad[source] == action) {
        message = std::string(action_label(action)) + " already is on " + pad_source_name(source, ps) + ".";
        return true;
    }
    // a swap: the controller buttons that worked this pad button take over what the pressed one worked, so nothing is lost
    const int was = config.pad[source];
    std::string gave;
    for (int s = 0; s < kPadSources; ++s)
        if (s != source && config.pad[s] == action) {
            config.pad[s] = was;
            gave += (gave.empty() ? "" : ", ") + pad_source_name(s, ps);
        }
    config.pad[source] = action;
    message = std::string(action_label(action)) + " is now on " + pad_source_name(source, ps) + ".";
    if (was >= 0) message += std::string(" ") + action_label(was) + (gave.empty() ? " lost it (no controller button now)." : " moved to " + gave + ".");
    return true;
}

bool restore_default_pad(Config &config) {
    const Config d = defaults();
    bool changed = false;
    for (int s = 0; s < kPadSources; ++s)
        if (config.pad[s] != d.pad[s]) config.pad[s] = d.pad[s], changed = true;
    return changed;
}

namespace {
// keys.ini's names of the sources (SDL's own: a, b, leftshoulder, dpup, ...; the triggers lefttrigger, righttrigger)
std::string pad_file_name(int source) {
    if (source == kPadTriggerLeft) return "lefttrigger";
    if (source == kPadTriggerRight) return "righttrigger";
    const char *n = SDL_GameControllerGetStringForButton(static_cast<SDL_GameControllerButton>(source));
    return n ? std::string(n) : "button" + std::to_string(source);
}
int pad_source_from(const std::string &word) {
    const std::string w = squash(word);
    for (int s = 0; s < kPadSources; ++s)
        if (squash(pad_file_name(s)) == w) return s;
    static const std::pair<const char *, int> kMore[] = {{"lt", kPadTriggerLeft}, {"rt", kPadTriggerRight}, {"lb", SDL_CONTROLLER_BUTTON_LEFTSHOULDER},
        {"rb", SDL_CONTROLLER_BUTTON_RIGHTSHOULDER}, {"ls", SDL_CONTROLLER_BUTTON_LEFTSTICK}, {"rs", SDL_CONTROLLER_BUTTON_RIGHTSTICK},
        {"up", SDL_CONTROLLER_BUTTON_DPAD_UP}, {"down", SDL_CONTROLLER_BUTTON_DPAD_DOWN}, {"left", SDL_CONTROLLER_BUTTON_DPAD_LEFT},
        {"right", SDL_CONTROLLER_BUTTON_DPAD_RIGHT}, {"view", SDL_CONTROLLER_BUTTON_BACK}, {"menu", SDL_CONTROLLER_BUTTON_START}};
    for (const auto &m : kMore)
        if (w == m.first) return m.second;
    return -1;
}
}  // namespace

std::string with_controller(const std::string &file_text, const Config &config) {
    const Config d = defaults();
    bool same = true;
    for (int s = 0; s < kPadSources; ++s) same = same && config.pad[s] == d.pad[s];
    std::string line = "controller = ";
    if (same) {
        // no line yet and nothing changed: the file stays as it is
        bool has = false;
        for (std::size_t at = 0; at < file_text.size();) {
            std::size_t end = file_text.find('\n', at);
            if (end == std::string::npos) end = file_text.size();
            const std::string t = trim(file_text.substr(at, end - at));
            const std::size_t eq = t.find('=');
            if (!t.empty() && t[0] != '#' && t[0] != ';' && eq != std::string::npos && squash(t.substr(0, eq)) == "controller") has = true;
            at = end + 1;
        }
        if (!has) return file_text;
        line += "default";
    } else {
        bool first = true;
        for (int s = 0; s < kPadSources; ++s) {
            if (config.pad[s] < 0 && d.pad[s] < 0) continue;
            line += std::string(first ? "" : " ") + pad_file_name(s) + ":" + (config.pad[s] < 0 ? std::string("none") : std::string(kInfo[config.pad[s]].name));
            first = false;
        }
    }
    return with_line(file_text, "controller", line);
}

void restore_default_inputs(Config &config, std::vector<int> &changed) {
    changed.clear();
    const Config d = defaults();
    for (int a = 0; a < kChangeableCount; ++a) {
        if (config.inputs[a] == d.inputs[a]) continue;
        config.inputs[a] = d.inputs[a];
        changed.push_back(a);
    }
}

}  // namespace keymap
