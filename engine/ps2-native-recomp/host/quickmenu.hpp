#pragma once

// The quick menu (F1, or Select then Start / Guide on a controller): a panel drawn over the game picture in the window, while the game
// waits. This file only knows the entries, the highlight and how the panel looks; host/window.cpp opens it, holds the game, feeds it the
// keys and does what an entry asks for. The panel is a picture made here on the CPU (a built-in 5 x 8 pixel font, our own), which the
// window lays over the game's picture: the WebGPU present pass (runtime/src/gs/gpu/overlay.hpp) or the SDL renderer. The game itself,
// its saved pictures and its save states never see it.

#include "ui_water.hpp"
#include <utility>
#include <cstdint>
#include <string>
#include <vector>

namespace quickmenu {

// rawdanger-recomp: the menu's look. 0: hazard tape, yellow on black (the launcher's English skin); 1: Japanese, blue on white
// (the launcher's Japanese skin). Takes effect at the next paint.
void set_skin(int skin);
// rawdanger-recomp: the game's own font for the "game" skin (2: the look of Raw Danger's Options screen). The file is the font's
// coverage, 8 bits a pixel, after a 12-byte head ("RDF1", width, height); tools\rd_prompts.py writes it. False when not there.
bool load_game_font(const std::string &path);
bool game_font_loaded();
int skin();
// rawdanger-recomp: the size of the pop-ups (achievement, notes, the keys on screen): 0 small, 1 normal, 2 large, 3 huge
void set_popup_size(int size);
void set_menu_size(int size);   // v0.10.69: 0 normal, 1 large, 2 huge
int popup_size();

enum class Command {
    none, resume, save, load, look, scale, sharp_2d, overscan, fullscreen, keys, quit,
    change_keys,   // the main menu's entry that opens the keys page (the menu switches page by itself)
    key_edit,      // keys page: the highlighted line waits for a key (capturing() is true from now on)
    key_defaults,  // keys page: put back the default keys (asked once, like Quit)
    recomp,        // rawdanger-recomp: the main menu's entry that opens the Recomp options page
    recomp_toggle, // Recomp options page: switch the highlighted option (recomp_row())
    achievements,  // rawdanger-recomp: the main menu's entry that opens the achievements page
    achievement_toggle,  // achievements page: switch the highlighted achievement on / off (recomp_row())
    graphics,      // rawdanger-recomp: the main menu's entry that opens the Graphics page
    widescreen,    // Graphics page: the game's widescreen option (its recomp.ini section with aspect = 16:9)
    menu_game_runs,   // Settings > Display: the game goes on behind this menu (off: it waits)
    menu_size,        // v0.10.69: Settings > Display: how big this menu is
    popup_size,       // Settings > Display: the size of the pop-ups (small / normal / large / huge)
    frame_generation, // rawdanger-recomp (v0.10.5) Settings > Display: off / smooth / predict
    fps_limit,        // rawdanger-recomp (v0.10.7) Settings > Display: pictures a second with frame generation
    graphics_api,     // rawdanger-recomp (v0.10.4) Settings > Display: auto / Vulkan / Direct3D 12, at the next start
    field_of_view,    // Settings > Picture: the camera's field of view (80 % to 150 % of the game's)
    first_person_fov,    // v0.10.32: Settings > Controls: the first-person view's field of view
    drive_view, car_windows,   // v0.10.74: Settings > Camera, Settings > Picture
    first_person_toggle, first_person_walk, camera_tilt,   // v0.10.74: Settings > Camera
    first_person_body,   // v0.10.32: Settings > Controls: the hero's body in the first-person view
    drive_back,          // v0.10.32: Settings > Controls: the stick pulled back reverses the car
    boat_steer,          // v0.10.68: Settings > Controls: rowing
    drive_steer,         // v0.10.33: Settings > Controls: car steering
    fog,                 // v0.10.33: Settings > Picture: the distance fog (game / light / off)
    wet_sheen,           // v0.10.33: Settings > Picture: soaked clothes glisten
    steady_speed,        // v0.10.65: Settings > Display: a lower resolution step while the graphics card cannot hold full speed
    rain_look,           // v0.10.65: Settings > Picture: more rain in the air and rings on the ground, or the game's own streaks alone
    deband, lamp_shadows, map_dirt,   // v0.10.72
    drip_size, drip_length, drip_light, drip_amount,   // v0.10.71: how those drops look
    water_drips,         // v0.10.69: Settings > Picture: the drops that fall off wet people
    hand_light,          // v0.10.63: Settings > Picture: the flashlight's and lanterns' light, soft or the game's flat one
    crowd_cards,         // v0.10.62: Settings > Picture: the crowd's cut-out people stand upright or face the camera
    sound_quality,       // v0.10.33: Settings > Sound: the voices read on a curve or the PS2's line
    sound_space,         // v0.10.35: Settings > Sound: 3D sound (off, wide for speakers, headphones)
    bloom, depth_of_field, motion_blur, colour_grade, contact_shadows, hero_shadow,   // v0.10.36: Settings > Picture: the picture's effects (keymap post[])
    ambient_occlusion, // Settings > Picture: shading in creases and corners from the game's depth (off / light / strong)
    filter_pass,      // Settings > Picture: the post processing in one GPU pass or drawn the game's way (to compare)
    keys_on_screen,   // Settings > Controls: the player's keys at the left of the screen while playing (F10)
    pause_unfocused,  // Graphics page: the game waits (this menu opens) when the window goes to the background
    integer_scale, // Graphics and sound page: whole-number enlargement only (even pixel rows)
    antialias,     // Graphics and sound page: off / smooth edges / SMAA
    ui_weather,    // v0.10.68: rain, snow and warmth on the map's paper and the HUD
    lens_splash,   // v0.10.66: water near the camera splashes onto it
    lens_size,     // v0.10.66: how big the drops on the lens are
    lens_rain,     // Graphics and sound page: rain drops on the lens while playing (on / off; how hard follows the map)
    master_volume, // Graphics and sound page: the volume of the game's sound (left / right: 10 % steps)
    menu_skin,     // Graphics and sound page: the menu's look (hazard / Japanese)
    window_size,   // Settings > Display: the window's size (presets; windowed only)
    game_blur,     // Settings > Picture: Original PS2 Post Processing Filter (the game's own glow, tint and haze)
    reverb,        // Settings > Sound: the sound chip's reverb (echo of rooms and tunnels)
    ai_voices,     // Settings > Sound: Extra voices (v0.10.28; "AI voices" before v0.10.29)
    subtitles,     // Settings > Sound: the voiced lines' subtitles in English or Japanese (v0.10.15)
    sharpen,       // Settings > Picture: contrast-adaptive sharpening (off / low / medium / high)
    black_bars,    // Settings > Picture: the cutscenes' black bars shown or left out
    key_prompts,   // Settings > Controls: the game's texts show the keys (key caps) or the PlayStation symbols
    mouse_look,    // Settings > Controls: the mouse turns the camera while playing
    free_camera,   // Settings > Controls: the follow camera also where the game has a fixed one
    anim_layers,   // Settings > Controls: the hero's animation livelier
    wet_look,      // Settings > Picture: the hero looks wet when the clothes are
    head_follow,   // Settings > Controls: the hero's head turns toward where the camera looks
    camera_orbit,  // Settings > Controls: up / down on the camera circles the hero (or the game's own tilt)
    mouse_speed,   // Settings > Controls: how far the camera turns for a move of the mouse
    mouse_invert,  // Settings > Controls: the mouse's up and down the other way round
    mouse_invert_x, // Settings > Controls: the mouse's left and right the other way round
    wheel_click,    // v0.10.69: Settings > Camera: the middle button puts the zoom back
    mouse_wheel,    // v0.10.57: Settings > Camera: what the mouse wheel does (the walk keys' pace, the camera's distance, the field of view)
    language,      // rawdanger-recomp: restart the game in its other language (the launcher's other build; asked once, like Quit)
    back           // a page's Back line
};

// What the entries show; the window fills it in before each drawing.
struct Values {
    std::string look;       // "Sharp + smooth edges"
    int scale_now = 1;      // the inner resolution the game runs at
    int scale_next = 1;     // the one written in keys.ini for the next start
    bool scale_locked = false;  // PS2_SCALE is set: keys.ini does not count
    int scale_max = 8;          // the highest the graphics device can hold (Direct3D 12: 4x)
    int graphics_api = 0;       // keys.ini's choice: 0 auto, 1 Vulkan, 2 Direct3D 12
    int frame_generation = 0;   // 0 off, 1 smooth, 2 predict
    int fps_limit = 60;         // 0 none
    double shown_fps = 0.0;     // pictures shown a second (paced), 0 when the game's 60
    std::string graphics_api_now;  // the API this run uses ("Vulkan", "Direct3D 12")
    int sharp_now = 1, sharp_next = 1;  // the 2D art filter (0 soft, 1 sharp, 2 sharpest): this run's, and keys.ini's for the next start
    bool sharp_locked = false;  // PS2_SHARP_2D is set
    int overscan = 0;           // overscan crop preset (0 off, 1 3%, 2 5%, 3 7%, 4 10%)
    bool fullscreen = false;
    int widescreen = -1;           // the game's widescreen option: -1 the game has none, 0 off, 1 on
    bool menu_game_runs = true;    // the game goes on behind this menu
    int menu_size = 1, wheel_click = 1, water_drips = -1;   // v0.10.69
    int deband = 0, lamp_shadows = -1, map_dirt = 1;   // v0.10.72
    int drip_tune[4] = {100, 100, 100, 100};   // v0.10.71
    int popup_size = 1;            // 0 small, 1 normal, 2 large, 3 huge
    int field_of_view = 100;       // % of the game's
    int ambient_occlusion = 1;     // 0 off, 1 light, 2 strong
    // v0.10.33: rows the F1 menu lacked (they were on the game's Options screen only); -1: not in this game
    int first_person_fov = -1;     // degrees across, 0 the game's
    int drive_view = -1, car_windows = -1;
    int first_person_toggle = -1, first_person_walk = -1, camera_tilt = -1;
    int first_person_body = -1, drive_steer = -1, boat_steer = -1, drive_back = -1, wet_sheen = -1, fog = -1, crowd_cards = -1, hand_light = -1, rain_look = -1, steady_speed = 1, steady_scale = 0;   // fog: 0 game, 1 light, 2 off
    int sound_quality = 1;         // 1 high, 0 original
    int sound_space = 0;           // v0.10.35: 0 off, 1 wide, 2 headphones
    int post[6] = {};              // v0.10.36: bloom, depth of field, motion blur, colour grade, contact shadows, (v0.10.38) the hero's shadow
    int game_fov = 0;              // the game's own degrees across (for "as on the PS2")
    int filter_pass = 1;           // 1 one GPU pass, 0 the game's own draws
    bool keys_on_screen = false;   // the keys at the left of the screen while playing
    bool game_waits = true;        // the game waits while this menu is open now (the title says PAUSED)
    bool pause_unfocused = true;   // the menu opens when the window goes to the background
    int master_volume = 100;       // %
    bool integer_scale = false;
    int antialias = 0;             // 0 off, 1 smooth edges, 2 SMAA
    std::string filter;            // the upscale filter's name (raw pixels, soft, sharp, FSR 1)
    int lens_size = 1, lens_splash = 1, ui_weather = 1;
    int lens_rain = 2;             // 0 off, 1 on
    bool lens_rain_known = true;   // the game says when it is playing (PS2_LENS_WHEN); false: the drops would also fall on menus
    std::string title;             // the game's name for the panel's title ("Raw Danger! Enhanced Edition")
    std::string language_now, language_other;
    int menu_skin = 0;             // 0 hazard, 1 Japanese
    std::string window_size;       // "1600 x 900", or "full screen"
    int game_blur = -1;            // the game's post processing: -1 this build has no switch for it, 0 off, 1 on (as on the console)
    int reverb = 2;   // 0 off, 1 the game's, 2 the place's (v0.10.65)
    int ai_voices = -1;            // -1: no Extra voices in dub\, 0 off, 1 on
    int subtitles = -1;            // -1: not in this game or no Japanese subtitles file, 0 English, 1 Japanese
    int key_prompts = -1;
    int black_bars = 100;
    int sharpen = 0;
    int mouse_look = -1;           // -1: this game has no mouse look (PS2_MOUSE_LOOK_YAW), 0 off, 1 on
    int free_camera = -1;          // -1: not in this game (PS2_FREE_CAMERA), 0 the game's fixed cameras, 1 the follow camera everywhere
    int wet_look = 1;
    int anim_layers = -1;          // -1: not in this game
    int head_follow = -1;          // -1: not in this game (PS2_HEAD_FOLLOW), 0 off, 1 on
    int camera_orbit = -1;         // -1: this game has no orbit camera (PS2_CAMERA_ORBIT), 0 the game's tilt, 1 orbit
    double mouse_speed = 1.0;
    bool mouse_invert_y = false, mouse_invert_x = false;
    int mouse_wheel = 0;           // v0.10.57: 0 pace, 1 zoom (-1: zoom asked, no orbit camera here), 2 field of view          // -1: this game has no prompt font (PS2_PROMPT_FONT_KEY), 0 symbols, 1 keys
    // the keys page: one row per button (label and its keys, in the order of keys.ini) and a message line (what the last change did)
    struct KeyRow {
        std::string label, keys;
    };
    std::vector<KeyRow> key_rows;
    std::string key_note;
    // the Recomp options page (rawdanger-recomp): one row per patch of the game
    struct Icon {  // a small picture: straight RGBA, red in the low byte
        std::vector<std::uint32_t> rgba;
        int width = 0, height = 0;
    };
    struct RecompRow {
        std::string label, state;  // "Widescreen 16:9", "on" / "off" / "built in"
        bool live = false;
        const Icon *icon = nullptr;  // achievements page: its badge (in colour when unlocked, grey while locked)
        std::string detail;          // achievements page: what it asks for, shown for the highlighted line (v0.10.57: Debug too)
        bool heading = false;        // v0.10.57: Settings > Debug: a group's title, not a switch (the cursor passes over it)
    };
    std::vector<RecompRow> recomp_rows;
    std::string recomp_note;
    bool recomp_note_fresh = false;   // v0.10.59: the note was just set (a switch's answer): the box shows it in place of the descriptions
    float progress = -1;           // achievements page: share of the points won (0 ... 1), a bar under the title; < 0: none
};

// The panel: straight (not premultiplied) RGBA, one std::uint32_t per pixel with red in the low byte, placed at x, y in window pixels.
struct Picture {
    std::vector<std::uint32_t> rgba;
    int width = 0, height = 0, x = 0, y = 0;
};

class Menu {
public:
    bool is_open() const { return open_; }
    void open();
    // rawdanger-recomp: Settings opened from the game's own Options screen (Select there): drawn in the game's look, and Back or
    // Esc on it gives the game back at once
    void open_native() { open(); native_ = true; page_ = Page::graphics; tab_ = 0; selected_ = 0; top_ = 0; }
    // rawdanger-recomp v0.10.28: the keys page straight from the game's Options screen ("Keys and controller"); back returns to the game
    // v0.10.64 (a recording: "every setting present in the GUI F1 should appear on the native pause menu setting"): they were there, but on
    // six pages only Tab, L1 and R1 turned, which nothing on the box said. In the box the pages are one list: past a page's end is the
    // next one, its last line names that ("NEXT PAGE: PICTURE") and the title counts them
    void set_flow(bool on) { flow_ = on; }
    bool flows() const { return flow_ && page_ == Page::graphics && tab_ < kDebugTab; }
    void open_native_tab(int tab) { open_native(); tab_ = tab >= 0 && tab < kTabs ? tab : 0; }   // v0.10.28: the pause box's rows
    void open_native_keys() { open(); native_ = true; page_ = Page::keys; keys_from_settings_ = false; selected_ = 0; top_ = 0; }
    bool native() const { return native_; }
    // the small sign over the game's Options screen that says which button opens these settings
    static void draw_native_hint(int window_width, int window_height, const std::string &text, Picture &out);
    // rawdanger-recomp: one line of the game's own Options list drawn again with other words (x, y, w, h: where its words are, in
    // window pixels; `selected`: the game's cursor is on it, so the lighter fill of a chosen line)
    static void draw_native_label(int x, int y, int w, int h, bool selected, const std::string &text, Picture &out);
    // rawdanger-recomp v0.10.3: the PC rows' spinner values over the game's Options list, in the game's font, dark on the glow the
    // game draws under them (each: its centre and top in window pixels, and the height of the game's line in window pixels)
    // v0.10.28: left (a row's label: cx is its left edge) and the colour (0: the game's dark words on a glow, else 0xRRGGBBAA)
    struct NativeValue { int cx, y, h; std::string text; bool left = false; std::uint32_t colour = 0; int max_w = 0; };   // (max_w: smaller, then cut, to fit)
    static void draw_native_values(const std::vector<NativeValue> &values, Picture &out);
    void close() { open_ = false; }
    void move(int delta);                      // up (-1) and down (+1), round at the ends
    Command choose();                          // Enter, Cross, a click: what the highlighted entry does (Quit asks once: the first time it only arms itself)
    Command side() const;                      // left and right: the entries that go through values (look, resolution), else none
    bool quit_armed() const { return quit_armed_; }   // Quit or Language waits for its second Enter
    bool select_at(int x, int y);
    void select_line(int line) { if (line != selected_) quit_armed_ = false, defaults_armed_ = false; selected_ = line; }   // v0.10.40: a line of the pause box's page
    // rawdanger-recomp: a click at x on the highlighted line: -1 on its "<" side, 1 on its ">" side, 0 elsewhere or no arrows
    int click_step(int x) const;
    // --- the keys page (Change keys): the same panel, one line per button ---
    bool on_keys_page() const { return page_ == Page::keys; }
    bool on_recomp_page() const { return page_ == Page::recomp || (page_ == Page::graphics && tab_ >= kGameTab); }
    bool on_debug_tab() const { return page_ == Page::graphics && tab_ == kDebugTab; }   // rawdanger-recomp (v0.9.5): the test switches
    bool on_achievements_page() const { return page_ == Page::achievements; }
    bool on_graphics_page() const { return page_ == Page::graphics; }
    void show_achievements() { main_selected_ = 5; page_ = Page::achievements; selected_ = 0; top_ = 0; }
    void set_recomp_rows(int count) {
        recomp_rows_ = count;
        if (to_last_ && page_ == Page::graphics && tab_ >= kGameTab) selected_ = count;   // (come upon from below: its last line)
        to_last_ = false;
    }
    // v0.10.57: which rows are a group's title (Settings > Debug); the cursor leaves one it lands on
    void set_recomp_headings(std::vector<char> headings);
    int recomp_row() const { return selected_; }
    void show_recomp() { main_selected_ = 3; page_ = Page::graphics; tab_ = kGameTab; selected_ = 0; top_ = 0; }  // F3: Settings > Game
    // rawdanger-recomp: Settings is one page with tabs (Display, Picture, Sound, Controls, Game, Debug); Tab / Q / E / Page Up / Page Down
    // / L1 / R1 or a click on a tab switch them
    static constexpr int kTabs = 7, kGameTab = 5, kDebugTab = 6;   // v0.10.33: a Camera tab (Display, Picture, Sound, Camera, Controls, Game, Debug)
    void tab(int delta);
    int tab_index() const { return tab_; }
    bool on_settings_page() const { return page_ == Page::graphics; }
    bool click_tab(int x, int y);   // a click on the tab row: switches to that tab (true), else false
    void set_key_rows(int count) { key_rows_ = count; }  // how many lines the page has (the window knows)
    bool capturing() const { return capturing_; }        // a line waits for the next key or mouse button
    int key_row() const { return selected_; }            // the highlighted line (a button of the controller, in the order of keys.ini)
    void stop_capture() { capturing_ = false; }
    bool back();                                         // from the keys page to the main page; false when already there
    void draw(int window_width, int window_height, const Values &values, Picture &out);
    // v0.10.36: the page's lines as words, for the game's own pause box to draw (the native pages): each line's text (its label and
    // value), its help, and the page's title; selected(): the line the cursor is on
    struct Line { std::string text, help; };
    std::vector<Line> lines(const Values &values) const;
    std::string title() const;
    int selected() const { return selected_; }
    // A small panel with one line of text at the top of the window (for a few seconds after the menu is closed: "Saved", "Loaded")
    static void draw_note(int window_width, int window_height, const std::string &text, Picture &out);
    // rawdanger-recomp: the developers' scene select (DEBSEL) drawn in the PC font over the whole window (its own text came out as
    // stray pictures): its lines, the one the cursor is on, what each does
    static void draw_debug_menu(int window_width, int window_height, int cursor, Picture &out);
    // rawdanger-recomp: the player's keys at the left of the screen while playing (F10); note: a line under it, may be empty
    static void draw_keys_on_screen(int window_width, int window_height, const std::vector<std::pair<std::string, std::string>> &rows,
                                    const std::string &note, Picture &out, const std::string &title = "KEYS   (F10 hides)");
    // rawdanger-recomp v0.10.28: the live map in a corner, from the game's own art (decoded from the disc): the map screen's sheet of
    // paper (fixed), the floor's drawing laid on it around the hero (640 x 448 page units, RGBA, alpha high) at the map screen's own
    // scale (zoom 1; 2 is 3/4 of it, 3 half), turned so that angle points up, the hero's ring and arrow, the title bar
    struct Tex {
        int w = 0, h = 0;
        std::vector<std::uint32_t> px;   // RGBA, red low, alpha high
    };
    struct LiveMap {
        const std::vector<std::uint32_t> *art = nullptr, *paper = nullptr;
        int paper_w = 0, paper_h = 0;
        const Tex *ring = nullptr, *arrow = nullptr, *bar = nullptr, *compass = nullptr;
        float hero_x = 0, hero_y = 0;    // in the page's units
        float angle = 0;                 // radians: the page direction shown up (0: north up)
        float face = 0;                  // radians: where the hero faces, on the page (0: north)
        int size = 2, zoom = 1, corner = 0, opacity = 100;
        std::string title;
        const Tex *title_art = nullptr;  // v0.10.29: the title in the game's own font (24-pixel cells), when the game has uploaded it
        // v0.10.60: the notes' names (the map screen's points: "Table 9", "Kitchen"), at their place on the page
        struct Label { float x = 0, y = 0; std::string text; };
        const std::vector<Label> *labels = nullptr;
        // v0.10.64: how the names look and from how far they show (keys.ini live_map_label_*)
        int label_size = 1, label_colour = 0, label_style = 0;   // small..huge; paper, white, yellow, orange, green, cyan; band, outline, shadow
        bool dots = false;               // v0.10.65: the notes' strips are left out: a dot at each named place
        float wet = 0, was = 0, snow = 0;   // v0.10.68: the weather on the sheet (lens_rain::ui_feel)
        std::uint32_t pattern = 0;   // v0.10.74: this sheet's own dust, soot and snow
        const ui_water::Sheet *water = nullptr;   // v0.10.69: where the sheet is soaked, stained, frozen, and the beads on it
        float grime = 0;                 // v0.10.69: dust and soot on it
        bool hide_paper = false;         // v0.10.65: the drawing alone, without the note paper
        float label_range = 0;           // in the page's units; 0: every name on the sheet
    };
    static bool live_map_settling();     // v0.10.64: a name is fading in or out: the map wants another painting
    static void draw_live_map(int window_width, int window_height, const LiveMap &m, Picture &out);
    // rawdanger-recomp: the achievement pop-up - its picture (straight RGBA, red in the low byte; may be empty) beside two lines
    static void draw_toast(int window_width, int window_height, const std::string &header, const std::string &title,
                           const std::vector<std::uint32_t> &icon, int icon_width, int icon_height, Picture &out);

private:
    bool open_ = false, flow_ = false, to_last_ = false;   // (v0.10.64: set_flow)
    void turn_page(int delta);
    int selected_ = 0;
    bool quit_armed_ = false;  // Quit was chosen once; the next Enter ends the game, anything else takes it back
    enum class Page { main, keys, recomp, achievements, graphics } page_ = Page::main;
    int tab_ = 0;
    bool keys_from_settings_ = false;      // the keys page was opened from Settings > Controls: Back returns there
    int tab_x_[kTabs + 1] = {}, tab_y_ = 0, tab_h_ = 0;
    int settings_s_ = 0, settings_w_ = 0, settings_h_ = 0;
    bool native_ = false;   // the Settings panel's last size, so the Game tab has the same panel
    void draw_list(int window_width, int window_height, const Values &values, Picture &out);
    int recomp_rows_ = 0, recomp_shown_ = 14, list_shown_ = 99;   // (v0.10.69: how many lines the panels have room for)
    std::vector<char> heading_;   // v0.10.57: set_recomp_headings
    void draw_recomp(int window_width, int window_height, const Values &values, Picture &out);
    int main_selected_ = 0;    // the main page's highlight while the keys page is shown
    int key_rows_ = 0, top_ = 0;  // keys page: number of lines, first line shown
    int keys_shown_ = 0;       // lines the last drawing showed
    bool capturing_ = false;
    bool defaults_armed_ = false;  // "Put back the default keys" was chosen once
    void fit();                // scrolls the keys page so that the highlighted line is shown
    int count() const;         // lines that can be highlighted on the current page
    void draw_keys(int window_width, int window_height, const Values &values, Picture &out);
    int rows_y_ = 0, footer_y_ = 0;
    // where the last drawing put the entries, for the mouse
    int entry_x_ = 0, entry_y_ = 0, entry_w_ = 0, entry_h_ = 0;
    // rawdanger-recomp: where each shown line's "<" and the middle between "<" and ">" are (window pixels; -1: no arrows), so a
    // click left of the middle steps back and right of it forward
    std::vector<int> arrow_lo_, arrow_mid_;
    int arrow_top_ = 0;   // the item the first shown line is
};

}  // namespace quickmenu
