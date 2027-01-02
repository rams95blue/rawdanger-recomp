#include "window.hpp"
#include "big_stack_thread.hpp"
#include "stick_map.hpp"

#include "recomp_options.hpp"
#include "achievements.hpp"
#include "perf_log.hpp"
#include "lens_rain.hpp"
#include "space_sound.hpp"

#include "ps2/system.hpp"
#include "ps2/disc.hpp"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <shellapi.h>
#endif
#include <SDL.h>
#include <SDL_syswm.h>
// On Linux that brings in X11's headers, which define these everyday words as macros. Nothing below uses X11's meaning of them, and
// our own names must stay free (PadBindKind::None). tests/linux_names.py checks it on every system.
#undef None
#undef Always
#undef Success
#undef Status
#undef Bool
#undef True
#undef False
#undef Above
#undef Below
#undef Complex
#undef Convex
#undef Expose
#undef Opposite
#undef Unsorted
#undef KeyPress
#undef KeyRelease
#undef ButtonPress
#undef ButtonRelease
#undef Button1
#undef Button2
#undef Button3
#undef Button4
#undef Button5
#undef AnyKey
#undef AnyButton
#undef FocusIn
#undef FocusOut
#undef CurrentTime
#undef CursorShape
#undef InputFocus
#ifdef __APPLE__
#include <SDL_metal.h>
#include <mach/mach.h>
#endif
#ifndef _WIN32
#include <sys/resource.h>
#include <unistd.h>
#endif
#ifdef __linux__
#include <csignal>
#include <cerrno>
#include <cstring>
#include <sys/prctl.h>
#include <sys/syscall.h>
#ifdef __GLIBC__
#include <execinfo.h>
#endif
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <deque>
#include <filesystem>
#include <functional>
#include <array>
#include <map>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <condition_variable>
#include <thread>
#include <vector>

#include "keymap.hpp"
#include "text_voice.hpp"
#include "mic.hpp"
#include "quickmenu.hpp"
#include "subtitles_jp.hpp"
#include "slow_hint.hpp"
#ifdef PS2_PROFILE
#include "profile.hpp"
#endif
#include "ps2/card_wait.hpp"
#include "ps2/crash.hpp"
#include "ps2/cpu.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/video.hpp"
#include "sound_out.hpp"
#include "stretch.hpp"
#include "../runtime/src/gs/backend.hpp"
namespace ps2::gs {
bool backend_automatic();  // gs.cpp: PCSX2's renderer was chosen at the start because the classic one has no real graphics chip here
}
#ifdef PS2_GPU
#include "../runtime/src/gs/gpu/overlay.hpp"  // the quick menu's panel in the WebGPU present pass
#endif

void fit_window_to_shape();  // rawdanger-recomp (defined with open_window)

namespace {

enum Button : std::uint16_t {
    kSelect = 1u << 0, kL3 = 1u << 1, kR3 = 1u << 2, kStart = 1u << 3,
    kUp = 1u << 4, kRight = 1u << 5, kDown = 1u << 6, kLeft = 1u << 7,
    kL2 = 1u << 8, kR2 = 1u << 9, kL1 = 1u << 10, kR1 = 1u << 11,
    kTriangle = 1u << 12, kCircle = 1u << 13, kCross = 1u << 14, kSquare = 1u << 15,
};

SDL_Window *g_window = nullptr;
#ifdef __APPLE__
SDL_MetalView g_metal_view = nullptr;
#endif
SDL_Renderer *g_renderer = nullptr;
SDL_Texture *g_texture = nullptr;
std::atomic<SDL_AudioDeviceID> g_audio{0};  // opened and closed on the window's thread, looked at by the emulation's (pace)
ps2sound::SoundPipe *g_pipe = nullptr;  // the game's sound: pushed by the emulation thread, played (and stretched) by the device thread, host/stretch.hpp
ps2sound::Gain g_gain;  // the player's volume and mute, the last step before the device (host/sound_out.hpp)
// the keyboard drives the first controller port along with the first game controller, a second one is player 2; with
// PS2_MULTITAP=1 the first four controllers fill the first port's four multitap slots
SDL_GameController *g_pads[4] = {};
// PS2_PAD_LOG=1 prints every change of what the controller ports send to the game, and every rumble request
bool g_pad_log = false;
std::uint32_t g_tex_w = 0, g_tex_h = 0;
std::uint64_t g_last = 0;
std::vector<std::uint32_t> g_pixels;
bool g_gpu_present = false;

// Where the window thread is in its own loop ("asking the system for events", "drawing") and since when. Always on: two stores per
// step. The Linux watchdog prints it when no frame comes, so a window thread that is stuck in one call names the call (docs/linux.md,
// "The window freeze").
std::atomic<const char *> g_window_stage{nullptr};
std::atomic<std::int64_t> g_window_stage_since_ns{0};
void window_stage(const char *name) {
    g_window_stage_since_ns.store(ps2::hitch::now_ns(), std::memory_order_relaxed);
    g_window_stage.store(name, std::memory_order_release);
}

// --- keyboard and mouse (host/keymap.cpp, docs/keys.md) ---
//
// Which key works which button comes from keys.ini (written with the defaults on the first start, read again when the window
// gets the focus back after the file changed). The arrow keys are the D-pad only: they used to push the left stick as well, and
// a menu that reads both moved two entries for one press.
keymap::Config g_keys = keymap::defaults();
std::atomic<bool> g_fast_forward{false};   // rawdanger-recomp: F6 held
// rawdanger-recomp: the Japanese pictures inside maps and models (texture overrides under jp/) follow the Enhanced Edition's
// "Textures: Japanese faces" and "... signs" switches, at once
void sync_jp_textures() {
    bool on = false;
    for (const recomp::Section &sec : recomp::sections())
        if (sec.applied_on() && sec.name.rfind("Textures: Japanese", 0) == 0) on = true;
    if (const char *f = std::getenv("PS2_JP_TEXTURES"); f && *f) on = *f == '1';   // forced (the US build has no such switch)
    ps2::set_jp_textures(on);
}
// rawdanger-recomp: the game's own Options screen (PS2_NATIVE_MENU="ADDRESS=VALUE", Raw Danger's scene word 0x48F488 = 16):
// while it is on, a sign at the bottom left says Select opens the PC settings, drawn in the game's look
std::uint32_t g_native_address = 0, g_native_value = 0;
bool g_native_set = false, g_native_hint = false;
int g_skin_chosen = 0;
void open_menu(const char *why);
void menu_paint(bool show_again = true);   // the menu's look chosen in keys.ini (the native page borrows the game's look while it is open)
// rawdanger-recomp: the PC settings as a line of the game's own Options list. PS2_NATIVE_ROW="POINTER+OFFSET=ROW;X0,Y0,X1,Y1;
// HELP_ADDRESS": while the Options screen is on (PS2_NATIVE_MENU), the game's cursor is the word at [POINTER] + OFFSET; line ROW
// (Raw Danger: "Adjust screen position", which means nothing on a PC) gets the words "PC settings" over its own (X0..Y1: where its
// words are, in the console's 640 x 448 picture), the game's help line under the list says what it does (the game's own text,
// at HELP_ADDRESS, written in its place), and Cross on it opens the PC settings in the screen's look instead of the game's
// screen-position page. Up, Down and the rest stay the game's.
bool native_scene();
struct NativeRow {
    bool set = false;
    std::uint32_t pointer = 0, offset = 0, row = 0, help = 0, shown = 0;   // shown: [POINTER] + this is 1 while the list is up
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
} g_native_row;
bool g_native_label = false, g_native_label_selected = false;
// v0.10.42: EXIT on the title screen's list (reverse engineered: the title is the overlay RD_TITLE at 0x744000, scene 11; its list's
// count is the halfword at 0x490794 (gp - 0x36DC; 4 for START GAME, LOAD GAME, TUTORIAL, OPTION, 2 for EASY / NORMAL) and its cursor
// the halfword at 0x490798 (gp - 0x36D8)). The row is drawn by the GS from the game's own unused word EXIT (gs.cpp titlelist).
bool g_title_quit = false;
bool title_screen() { return ps2::ld32(0x48F488u) == 11u && ps2::ld32(0x7477A4u) == 0xAF82C92Cu; }
bool title_menu() { return title_screen() && ps2::ld16(0x490794u) == 4u && ps2::ld16(0x490798u) <= 4u; }
const char kNativeHelpWas[] = "Adjust Screen Position";
const char kNativeHelp[] = "Picture, sound, keys";   // no longer than the game's own words

void parse_native_row() {
    static bool parsed = false;
    if (parsed) return;
    parsed = true;
    const char *v = std::getenv("PS2_NATIVE_ROW");
    if (!v || !*v) return;
    unsigned long p = 0, o = 0, r = 0, h = 0, sh = 0;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    if (std::sscanf(v, "%lx+%lx=%lu;%d,%d,%d,%d;%lx;%lx", &p, &o, &r, &x0, &y0, &x1, &y1, &h, &sh) >= 7) {
        g_native_row = {true, static_cast<std::uint32_t>(p), static_cast<std::uint32_t>(o), static_cast<std::uint32_t>(r), static_cast<std::uint32_t>(h), static_cast<std::uint32_t>(sh), x0, y0, x1, y1};
        std::fprintf(stderr, "[menu] the game's Options list: line %lu is the PC settings\n", r);
    }
}

int native_cursor() {
    parse_native_row();
    if (!g_native_row.set || !native_scene()) return -1;   // the Options screen only
    const std::uint32_t base = ps2::ld32(g_native_row.pointer);
    if (base < 0x100000 || base >= 0x2000000) return -1;
    // the list's state sits at another place in the work memory from the title and from the in-game menu: it is found by the
    // pointer to the list's table (OFFSET is that table's address, 0x73C8A0 in OPTION.BIN), then the number of lines, then the
    // cursor; 24 bytes before the table pointer is 1 while the list (not one of its pages) is up
    for (std::uint32_t at = base; at < base + 0x1000; at += 4) {
        if (ps2::ld32(at) != g_native_row.offset || ps2::ld32(at + 4) != 7) continue;
        if (ps2::ld32(at - 24) != 1) return -1;
        return static_cast<int>(ps2::ld32(at + 8));
    }
    return -1;
}

// the game's help line for that line, in its own text (only where the game's words are still there, so nothing else is touched)
void native_help_text() {
    if (!g_native_row.help) return;
    bool same = true;
    for (std::size_t i = 0; i < sizeof kNativeHelpWas - 1 && same; ++i) same = ps2::ld8(g_native_row.help + static_cast<std::uint32_t>(i)) == static_cast<std::uint8_t>(kNativeHelpWas[i]);
    if (!same) return;
    for (std::size_t i = 0; i < sizeof kNativeHelpWas; ++i)
        ps2::st8(g_native_row.help + static_cast<std::uint32_t>(i), i < sizeof kNativeHelp - 1 && i < sizeof kNativeHelpWas - 1 ? static_cast<std::uint8_t>(kNativeHelp[i]) : 0);
}

bool native_scene() {
    static bool parsed = false;
    if (!parsed) {
        parsed = true;
        if (const char *w = std::getenv("PS2_NATIVE_MENU"); w && *w) {
            unsigned long a = 0, v = 0;
            if (std::sscanf(w, "%li=%li", reinterpret_cast<long *>(&a), reinterpret_cast<long *>(&v)) == 2) {
                g_native_address = static_cast<std::uint32_t>(a);
                g_native_value = static_cast<std::uint32_t>(v);
                g_native_set = true;
            }
        }
    }
    return g_native_set && ps2::ld32(g_native_address) == g_native_value;
}

// rawdanger-recomp: the game's pause box while playing (PS2_NATIVE_PAUSE="ADDRESS=VALUE": Raw Danger 0x48F4EC = 1): the same sign
// and Select open the PC settings from there too
bool native_pause() {
    static bool parsed = false, set = false;
    static std::uint32_t address = 0, value = 0;
    if (!parsed) {
        parsed = true;
        if (const char *w = std::getenv("PS2_NATIVE_PAUSE"); w && *w) {
            unsigned long a = 0, v = 0;
            if (std::sscanf(w, "%lx=%lu", &a, &v) == 2) address = static_cast<std::uint32_t>(a), value = static_cast<std::uint32_t>(v), set = true;
        }
    }
    // v0.10.33: unset (the launcher never gave it), Raw Danger US's own when its pause box has the PC rows (pnach [Pause menu: PC rows])
    if (!set) return ps2::ld32(0x182AC0u) == 0x24C64040u && ps2::ld32(0x48F4ECu) == 1u;
    return ps2::ld32(address) == value;
}
// rawdanger-recomp v0.10.28: the PC rows in the game's own pause box (pnach [Pause menu: PC rows], docs/UI.md). The box draws a
// list of (row, help line) records and takes its count from two words; the pnach points it at the list written here (CONTINUE,
// the PC rows, EXIT: the game's own two around them) and moves EXIT's check to the last row. Cross on a PC row opens that page.
namespace pause_rows {   // (the list is written by the runtime, ps2::write_pause_rows, each game frame)
constexpr std::uint32_t kObject = 0x48F504u, kPatched = 0x182AC0u, kPatchedWord = 0x24C64040u, kListStep = 0x183380u;
inline int kRows_now() { return ps2::pause_pc_rows(); }   // SETTINGS, CONTROLS, DEBUG, QUIT TO DESKTOP (v0.10.42; 3 in an older build)
bool on() { return ps2::ld32(kPatched) == kPatchedWord; }   // (v0.10.37) the box has the PC rows
// the PC row the box's cursor is on (1 to 3), -1 when the box is not on its list (the box's step, +0x10, is its list's: 0x183380; the
// tutorial's box has another and keeps its two rows)
// v0.10.33: the box's cursor on its list (0 CONTINUE ... 4 EXIT), -1 when the box is not on it
int cursor() {
    if (ps2::ld32(kPatched) != kPatchedWord) return -1;
    const std::uint32_t box = ps2::ld32(kObject);
    if (box < 0x100000u || box >= 0x2000000u || ps2::ld32(box + 0x8C) != 1u || ps2::ld32(box + 0x10) != kListStep) return -1;
    const int c = static_cast<int>(ps2::ld32(box + 0x84));
    return c >= 0 && c <= kRows_now() + 1 ? c : -1;
}
void set_cursor(int c) {
    const std::uint32_t box = ps2::ld32(kObject);
    if (box >= 0x100000u && box < 0x2000000u) ps2::st32(box + 0x84, static_cast<std::uint32_t>(c));
}
// v0.10.33: the row under the pointer (window pixels), -1 none. The box draws its rows in the game's 640 x 448 picture from
// x 241 to 401, the first (CONTINUE) at y 243.5 and one every 17.9 (measured at 2x)
int row_at(int x, int y, int w, int h, bool wide);
}  // namespace pause_rows
// v0.10.57: a point of the window's pixels in the game's 640 x 448 picture (the picture letterboxed to 4:3 or 16:9 in the middle)
void game_point(int x, int y, int w, int h, float &gx, float &gy) {
    const float aspect = ps2::g_options.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
    const float vw = std::min(static_cast<float>(w), h * aspect), vh = vw / aspect;
    const float ox = (w - vw) * 0.5f, oy = (h - vh) * 0.5f;
    gx = (x - ox) * 640.0f / vw, gy = (y - oy) * 448.0f / vh;
}
namespace pause_rows {
int row_at(int x, int y, int w, int h, bool wide) {
    const float aspect = wide ? 16.0f / 9.0f : 4.0f / 3.0f;
    const float vw = std::min(static_cast<float>(w), h * aspect), vh = vw / aspect;
    const float ox = (w - vw) * 0.5f, oy = (h - vh) * 0.5f;
    const float gx = (x - ox) * 640.0f / vw, gy = (y - oy) * 448.0f / vh;
    if (gx < 176.0f || gx > 464.0f) return -1;   // (v0.10.42: the wider box)
    const float k = (gy - 243.5f) / 17.9f;
    const int r = static_cast<int>(std::lround(k));
    return r >= 0 && r <= kRows_now() + 1 && std::fabs(k - r) < 0.5f ? r : -1;
}
int row() {
    if (ps2::ld32(kPatched) != kPatchedWord) return -1;
    const std::uint32_t box = ps2::ld32(kObject);
    if (box < 0x100000u || box >= 0x2000000u || ps2::ld32(box + 0x8C) != 1u || ps2::ld32(box + 0x10) != kListStep) return -1;
    const int cursor = static_cast<int>(ps2::ld32(box + 0x84));
    return cursor >= 1 && cursor <= kRows_now() ? cursor : -1;
}
}  // namespace pause_rows
// v0.10.36: the PC settings drawn by the game's pause box itself (its pages: SETTINGS, CONTROLS, DEBUG), not by the window
std::uint64_t g_f1_to_box = 0;   // v0.10.37: F1 asked for the game's pause box (the game's frame when, + 1; 0 none)
bool g_boxed = false;
int g_boxed_row = 1, g_boxed_back_row = -1;   // the box's row that opened the page; set back on it when the page closes
int g_boxed_top = 0;                          // the page's first line shown (the box shows 7)
void close_menu(const char *why);

extern bool g_rec_prompt;   // v0.10.28: the F9 note is being typed (below)
void send_key_prompts();  // rawdanger-recomp: the keys for the game's font (below)
// the picture options for the GPU: the look (bits 0-2) and whole-number scaling (bit 3, rawdanger-recomp)
std::uint32_t video_bits();
std::atomic<int> g_master_volume{100};  // rawdanger-recomp: keys.ini master_volume (%), read by the sound device's thread
std::vector<std::size_t> g_recomp_row_section;  // the Game options page's lines -> recomp::sections() (widescreen is on the Graphics page)
// rawdanger-recomp: the developers' menus left on the disc. PS2_DEBUG_SCENES="ADDRESS;DEBUG;MAPSEL": the game's next-scene word
// (Raw Danger: 0x48F48C, read by its scene switch at 0x16ED80; 0x48F488 is the scene it runs) and the numbers of its scenes
// DEBSEL (40, the debug menu) and MAP SEL (41); 0 leaves one out. On the retail program DEBSEL has three lines: MAP SELECT, SOUND
// TEST (its scene is -1: it does nothing) and EXIT (back to the logos); its text reads through PS2_SJIS_TEXT, and it takes Circle or
// Start (Cross too with the pnach section [Debug menu answers Cross]). The longer developers' menu (player move, flags, fog, info,
// item...) is only a table of values in the retail program (0x3BC810, 37 lines of 56 bytes): the code that drew it was taken out
// before release, and of its values only line 5 (R2 LAND PATH) is still read. The launcher offers both ("0x48F48C;40;41").
// Opened from Settings > Game (lines at the end), F7 (map select) or Shift+F7 (the debug menu).
// In the map select (the game's own code, 0x1881F0): Up / Down the area (+0x80), Left / Right the map (+0x90), L1 / R1 the gate
// (+0x8C, -1 to 99; v0.10.37: the keyboard's - and + too), Cross loads the map at that gate.
constexpr std::size_t kDebugRow = static_cast<std::size_t>(-2), kMapSelRow = static_cast<std::size_t>(-3), kInfoRow = static_cast<std::size_t>(-4),
                      kHealRow = static_cast<std::size_t>(-5), kKeepRow = static_cast<std::size_t>(-6),
                      // v0.9.5: the Debug tab's test switches
                      kDryRow = static_cast<std::size_t>(-7), kSoakRow = static_cast<std::size_t>(-8), kWetForceRow = static_cast<std::size_t>(-9),
                      kWetShowRow = static_cast<std::size_t>(-10), kHeadTestRow = static_cast<std::size_t>(-11),
                      kViewRow = static_cast<std::size_t>(-12), kStatsRow = static_cast<std::size_t>(-13), kAnimGainRow = static_cast<std::size_t>(-14),
                      kStepsRow = static_cast<std::size_t>(-15),
                      // v0.10.5: frame generation's test views, its log, and the next pictures saved as shown
                      kFrameViewRow = static_cast<std::size_t>(-16), kFrameLogRow = static_cast<std::size_t>(-17), kSavePicturesRow = static_cast<std::size_t>(-18),
                      kFrameObjectsRow = static_cast<std::size_t>(-19), kFrameObjectsListRow = static_cast<std::size_t>(-20),
                      kFrameHudRow = static_cast<std::size_t>(-21),
                      kFrameFillRow = static_cast<std::size_t>(-22),
                      // v0.10.15: the Japanese subtitles: a test line on screen, each line in the log
                      kSubTestRow = static_cast<std::size_t>(-23), kSubLogRow = static_cast<std::size_t>(-24),
                      // v0.10.18: the GPU work of one frame measured into the log
                      kBenchRow = static_cast<std::size_t>(-25),
                      // v0.10.20: noclip
                      kNoclipRow = static_cast<std::size_t>(-26),
                      // v0.10.26: soft regions (a bust's sides, long hair)
                      kLensNearRow = static_cast<std::size_t>(-213), kUiWeatherRow = static_cast<std::size_t>(-214), kPixelOpsRow = static_cast<std::size_t>(-215), kExactCopyRow = static_cast<std::size_t>(-216), kLampSmoothRow = static_cast<std::size_t>(-217), kLatePresentRow = static_cast<std::size_t>(-218), kPictureQueueRow = static_cast<std::size_t>(-219), kWipeMapRow = static_cast<std::size_t>(-220), kTaaViewRow = static_cast<std::size_t>(-221), kTaaHoldRow = static_cast<std::size_t>(-222), kTaaAsideRow = static_cast<std::size_t>(-223), kFaceRow = static_cast<std::size_t>(-211), kLensWaterRow = static_cast<std::size_t>(-212), kSoftRow = static_cast<std::size_t>(-27), kSoftMarkRow = static_cast<std::size_t>(-28), kSoftLogRow = static_cast<std::size_t>(-29),
                      // v0.10.27: the dub of unvoiced lines
                      kTextVoiceRow = static_cast<std::size_t>(-30), kTextVoiceLogRow = static_cast<std::size_t>(-31),
                      // v0.10.28: upstream's skip of unchanged pictures
                      kPresentSkipRow = static_cast<std::size_t>(-32),
                      // v0.10.28: a message of the engine's in the game's own message window (docs/UI.md)
                      kGameMessageRow = static_cast<std::size_t>(-33),
                      // v0.10.28: F9 recordings: ask what is tested, keep the pictures
                      kRecordAskRow = static_cast<std::size_t>(-34), kRecordPicturesRow = static_cast<std::size_t>(-35),
                      // v0.10.28: texture packs (textures\), read again, the dump (texture_dump\)
                      kTexPackRow = static_cast<std::size_t>(-36), kTexReloadRow = static_cast<std::size_t>(-37), kTexDumpRow = static_cast<std::size_t>(-38),
                      // v0.10.28: the live map (size, zoom, corner, opacity; the floors kept)
                      kLiveMapRow = static_cast<std::size_t>(-39), kLiveMapZoomRow = static_cast<std::size_t>(-40),
                      kLiveMapCornerRow = static_cast<std::size_t>(-41), kLiveMapOpacityRow = static_cast<std::size_t>(-42),
                      kLiveMapTurnRow = static_cast<std::size_t>(-43), kLiveMapShowRow = static_cast<std::size_t>(-44),
                      // v0.10.29: the merge's GPU changes, each turned off while playing (docs/DEBUG.md): rows -45 to -48
                      kGpuSwitchRow0 = static_cast<std::size_t>(-45),
                      // v0.10.29: the dynamic HUD (rows -45 to -48 are the GPU switches)
                      kHudRow = static_cast<std::size_t>(-49),
                      kCharLightRow = static_cast<std::size_t>(-50),   // v0.10.29: softer character lighting
                      kRimLightRow = static_cast<std::size_t>(-51),    // v0.10.29: the characters' rim light
                      kTileThreadRow = static_cast<std::size_t>(-52),  // v0.10.29: the tile helper thread (from the next start)
                      kWetSheenRow = static_cast<std::size_t>(-53),    // v0.10.29: the wet sheen
                      kDebugModelsRow = static_cast<std::size_t>(-54), // v0.10.29: the developers' debug models (collision, water, triggers)
                      kDebugTextRow = static_cast<std::size_t>(-55),   // v0.10.29: the developers' debug text consoles
                      kHudShapeRow = static_cast<std::size_t>(-56),    // v0.10.29: the HUD's shape in widescreen
                      kPreOrderRow = static_cast<std::size_t>(-57),    // v0.10.37: the GPU's palette loads after the uploads
                      kCullRow = static_cast<std::size_t>(-58),        // v0.10.41: the game's culling (system.cpp cull_call)
                      kLiveMapAllRow = static_cast<std::size_t>(-59),  // v0.10.41: the live map with every part of the floor
                      kLowResRow = static_cast<std::size_t>(-60),      // v0.10.42: low resolution for quick tests
                      kWarpRow = static_cast<std::size_t>(-61),        // v0.10.42: warp to a map (the game's own map loader): the map
                      kWarpGateRow = static_cast<std::size_t>(-62),    //   its gate
                      kWarpGoRow = static_cast<std::size_t>(-63),      //   go
                      kSlowWatchRow = static_cast<std::size_t>(-64),   // v0.10.43: the slow watchdog
                      kHeadingRow = static_cast<std::size_t>(-200),    // v0.10.57: a group's title (nothing to switch)
                      kHiddenRow0 = static_cast<std::size_t>(-210),    // v0.10.57: kHiddenRow0 - n is kHiddenSwitches[n]
                      kLiveMapStaysRow = static_cast<std::size_t>(-201), kLiveMapScenesRow = static_cast<std::size_t>(-202),   // v0.10.57: Settings > Game
                      kLiveMapCarRow = static_cast<std::size_t>(-203), kLiveMapNameRow = static_cast<std::size_t>(-204),
                      kLiveMapLabelsRow = static_cast<std::size_t>(-205),   // v0.10.60
                      kLiveMapPaperRow = static_cast<std::size_t>(-207), kLiveMapSavesRow = static_cast<std::size_t>(-208), kLiveMapNotesRow = static_cast<std::size_t>(-209),   // v0.10.65
                      kLiveMapLabelLookRow0 = static_cast<std::size_t>(-70),   // v0.10.64: kLiveMapLabelLookRow0 - n: the names' size, colour, style and distance
                      kSubmitThreadRow = static_cast<std::size_t>(-206);    // v0.10.64: pictures handed over on a thread of their own
// v0.10.57: Settings > Debug "From the next start": the project's switches read once at the start (environment variables, docs/DEBUG.md),
// kept in keys.ini debug_env and set to 1 when the game starts again (a variable already set by hand is left as it is)
struct HiddenSwitch { const char *env, *label, *detail; };
constexpr HiddenSwitch kHiddenSwitches[] = {
    {"PS2_HUD_LOG", "Log: HUD pieces", "Each piece of the HUD found in a bottom corner, its texture and place, twice a second"},
    {"PS2_LIVEMAP_LOG", "Log: live map pages", "The live map: the game's page for the floor, and each page looked at when the hero is off it"},
    {"PS2_SHADOW_LOG", "Log: characters' shadows", "The game's round shadow under the hero and the hips' point"},
    {"PS2_SHADOW_FIT_LOG", "Log: the shadow's fit", "The shadow picture's fit round its casters (host call 209)"},
    {"PS2_SHADOW_PASS_DIAG", "Shadow pass from above", "The shadow pass's batches drawn from far above (to see what casts a shadow)"},
    {"PS2_CULL_CHECK", "Culling: checked", "The culling rules here checked against the game's own answer for each box, counts in the log"},
    {"PS2_POST_LOG", "Log: picture effects", "Bloom, depth of field, motion blur, grade and contact shadows: what each pass did"},
    {"PS2_RT_LOG", "Log: pictures drawn into", "Every picture the game draws into, each 120th frame (its place, size and format)"},
    {"PS2_FILTER_LOG", "Log: the PS2 filter", "The game's colour filter pass (its tint and haze) each time it is set up"},
    {"PS2_WET_LOG", "Log: wetness", "The hero's wetness, each thing worn and the wet look's amounts"},
    {"PS2_TALK_LOG", "Log: who speaks", "Who speaks a line (the lips and the listeners' heads)"},
    {"PS2_HERO_BONES_LOG", "Log: the hero's bones", "The hero's bones each frame (heavy)"},
    {"PS2_MESH_SHADOW_LOG", "Log: shadow batches", "The vector batches the shadows are read from"},
    {"PS2_PROMPT_DIAG", "Log: key prompt font", "How the font page the key names are written with is found"},
    {"PS2_SPU2_COUNT", "Log: sound chip", "The sound chip's voices playing, a second at a time"},
    {"PS2_TRAP_UNMAPPED", "Trap bad memory reads", "The first reads of an address that is not memory, with the registers and the calls that led there (crash hunting)"},
};
bool debug_env_has(const std::string &env) {
    const std::string list = "," + g_keys.debug_env + ",";
    return list.find("," + env + ",") != std::string::npos;
}
std::size_t g_warp_pick = 0;   // v0.10.42: the Debug page's warp: the map (an index in ps2::warp_maps()) and the gate
int g_warp_gate = 0;
// (v0.10.29) the Debug rows of the merge's GPU changes: kGpuSwitchRow0 - n is switch n
constexpr const char *kGpuSwitchText[4] = {"GPU (merge): uploads in 8 x 8 squares (off: one thread a pixel, as before)",
                                           "GPU (merge): snapshot cut to the pages read (off: the one range, as before)",
                                           "GPU (merge): DXC sums written as fma() (Direct3D 12 with DXC only; remakes the programs)",
                                           "GPU (merge): 2D edge clamp of upscaled pieces (remakes the programs)"};
// rawdanger-recomp (v0.9.2): the hero's two bars. PS2_DEBUG_HERO="TABLE,PLAYER,COUNT,NOW1,MOST1,NOW2,MOST2" (hex: the table of the
// characters' addresses, the word with the player's number, how many the table has, and two pairs of offsets: a value and its
// most). Raw Danger: 0x5EAC80, 0x48F3E4, 235; health (+0x368 of +0x36C, 100) and body temperature (+0x370 of +0x374, 30000: it
// falls while wet and cold, the HUD's arrow turns blue). "Heal and warm" fills both once; "Keep healthy and warm" every frame.
struct DebugHero {
    bool set = false;
    std::uint32_t table = 0, player = 0, count = 0, now1 = 0, most1 = 0, now2 = 0, most2 = 0;
};
const DebugHero &debug_hero() {
    static const DebugHero d = [] {
        DebugHero r;
        const char *v = std::getenv("PS2_DEBUG_HERO");
        unsigned long t = 0, p = 0, n = 0, a = 0, b = 0, c = 0, e = 0;
        if (v && *v && std::sscanf(v, "%lx,%lx,%lx,%lx,%lx,%lx,%lx", &t, &p, &n, &a, &b, &c, &e) == 7)
            r = {true, static_cast<std::uint32_t>(t), static_cast<std::uint32_t>(p), static_cast<std::uint32_t>(n), static_cast<std::uint32_t>(a),
                 static_cast<std::uint32_t>(b), static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(e)};
        return r;
    }();
    return d;
}
bool g_keep_hero = false;
// rawdanger-recomp v0.10.29: the developers' debug models, left in the released game: the map's collision, water and event
// triggers, drawn as flat coloured shapes over the world. A map object is drawn when the mask of its type (a table of words, one a
// type) shares a bit with the game's mask of what to show; the debug models' type has a bit the game never shows (2), so writing 3 in
// its place (the game's bit 1 too) shows them. PS2_DEBUG_MODELS="WORD,OFF,ON" (hex): Raw Danger US 3A6524,2,3 (the table at 0x3A6520,
// read by 0x110628 and 0x112068 with the mask at gp-0x4AD4), Japanese 3A5DA4,2,3. Kept on until switched off: written every pass (a
// map load leaves the table alone, but the word is the game's to read at any time).
struct DebugWord {
    bool set = false;
    std::uint32_t word = 0, off = 0, on = 0;
};
const DebugWord &debug_models_config() {
    static const DebugWord d = [] {
        DebugWord r;
        const char *v = std::getenv("PS2_DEBUG_MODELS");
        unsigned long a = 0, b = 0, c = 0;
        if (v && *v && std::sscanf(v, "%lx,%lx,%lx", &a, &b, &c) == 3) r = {true, static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(b), static_cast<std::uint32_t>(c)};
        return r;
    }();
    return d;
}
bool g_debug_models = false;
// rawdanger-recomp v0.10.29: the developers' debug text, still printed by the game every frame and never shown: eight text consoles
// of 64 bytes (Raw Danger US at 0x709E80; the current one's pointer at gp-0x3AA0, its cell size at +24/+28, the cursor at +36/+40),
// a print (0x32E070: vsprintf, then drawn with the game's debug font) does nothing unless the console's word at +56 is 1. The camera
// prints its direction and angle ("ZD = ...", "ANG = ..."), the people walking the map's rails their rail, nodes and speed, the
// animation its speed. PS2_DEBUG_TEXT="FIRST WORD,COUNT,STRIDE" (hex): US 709EB8,8,40. On: 1 in each, written every pass; off: the
// words as they were.
struct DebugConsoles {
    bool set = false;
    std::uint32_t first = 0, count = 0, stride = 0;
};
const DebugConsoles &debug_text_config() {
    static const DebugConsoles d = [] {
        DebugConsoles r;
        const char *v = std::getenv("PS2_DEBUG_TEXT");
        unsigned long a = 0, n = 0, s = 0;
        if (v && *v && std::sscanf(v, "%lx,%lx,%lx", &a, &n, &s) == 3 && n > 0 && n <= 32)
            r = {true, static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(n), static_cast<std::uint32_t>(s)};
        return r;
    }();
    return d;
}
bool g_debug_text = false;
void debug_text_step() {
    static bool was = false;
    static std::uint32_t kept[32] = {};
    const DebugConsoles &d = debug_text_config();
    if (!d.set) return;
    if (g_debug_text) {
        for (std::uint32_t i = 0; i < d.count; ++i) {
            const std::uint32_t a = d.first + i * d.stride;
            if (!was) kept[i] = ps2::ld32(a);
            if (ps2::ld32(a) != 1u) ps2::st32(a, 1u);
        }
    } else if (was) {
        for (std::uint32_t i = 0; i < d.count; ++i) ps2::st32(d.first + i * d.stride, kept[i] == 1u ? 0u : kept[i]);
    } else {   // v0.10.65: a state saved with it on brought it back with the switch off (the released game never sets these words)
        for (std::uint32_t i = 0; i < d.count; ++i)
            if (const std::uint32_t a = d.first + i * d.stride; ps2::ld32(a) == 1u) ps2::st32(a, 0u);
    }
    was = g_debug_text;
}
void debug_models_step() {
    static bool was = false;
    const DebugWord &d = debug_models_config();
    if (!d.set) return;
    if (g_debug_models) {
        if (ps2::ld32(d.word) != d.on) ps2::st32(d.word, d.on);
    } else if (was) {
        ps2::st32(d.word, d.off);
    }
    was = g_debug_models;
}
// rawdanger-recomp v0.10.20: noclip (the developers' menu had PLAYER MOVE; its code was taken out of the released game). While on,
// the hero goes where the left stick says along the camera (forward and right from the camera's world-to-screen matrix), R1 up, L1 down, L2 held three times as fast, through walls and floors: the place is
// written every pass, and the game gets a still left stick and no L1 / R1 so it does not walk him. He is kept healthy and warm
// (a fall would hurt). PS2_NOCLIP="PLACE,CAMERA,MATRIX" (hex offsets and addresses: the place's offset in a character, the
// active camera block's word and its place's offset, the world-to-screen matrix); Raw Danger: 40,48F4E0+160,5FD690.
struct Noclip {
    bool set = false;
    std::uint32_t place = 0, camera_word = 0, camera_place = 0, matrix = 0;
};
const Noclip &noclip_config() {
    static const Noclip n = [] {
        Noclip r;
        const char *v = std::getenv("PS2_NOCLIP");
        unsigned long a = 0, b = 0, c = 0, d = 0;
        if (v && *v && std::sscanf(v, "%lx,%lx+%lx,%lx", &a, &b, &c, &d) == 4)
            r = {true, static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(b), static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(d)};
        return r;
    }();
    return n;
}
std::atomic<bool> g_noclip{false};
std::atomic<int> g_noclip_x{0}, g_noclip_y{0}, g_noclip_rise{0};   // the stick (-127..127) and up / down (-1, 0, 1)
std::atomic<int> g_noclip_rx{0}, g_noclip_ry{0};   // v0.10.33: the right stick (-127..127): the flying camera's turn in scenes
std::atomic<bool> g_noclip_fast{false};
std::atomic<bool> g_noclip_slow{false};   // v0.10.29: R2 held: a third of the speed (to place him precisely)
std::atomic<int> g_noclip_speed{2};       // v0.10.29: the base speed's step (PageUp / PageDown while noclip is on): 0..5
const float kNoclipSpeeds[] = {1.0f, 2.5f, 5.0f, 8.0f, 12.0f, 20.0f};   // metres a second
std::uint32_t hero_address();
namespace dynhud { bool scene_playing(); bool scene_playing_bars(); }   // below
void noclip_step() {
    static bool held = false;
    static float at[3] = {};
    const Noclip &n = noclip_config();
    static const char *test = std::getenv("PS2_NOCLIP_TEST");   // "X,Y,RISE": on from the start with that input (headless tests)
    if (test && *test) {
        int tx = 0, ty = 0, tr = 0;
        if (std::sscanf(test, "%d,%d,%d", &tx, &ty, &tr) == 3) g_noclip = true, g_noclip_x = tx, g_noclip_y = ty, g_noclip_rise = tr;
    }
    if (!g_noclip.load() || !n.set) {
        held = false;
        ps2::set_fly_camera(false, 0, 0, 0, 0, 0, 0);
        return;
    }
    const std::uint32_t hero = hero_address();
    // v0.10.33: while a scene plays the hero is the scene's: the camera flies instead (system.cpp fly_camera), the same keys
    if (dynhud::scene_playing_bars() || !hero) {   // (v0.10.37: by the bars; the HUD's absence was also a faded HUD)
        held = false;
        static std::uint64_t fly_said = 0;
        if (test && *test && ps2::frames_run() >= fly_said + 30)
            fly_said = ps2::frames_run(), std::fprintf(stderr, "[noclip] frame %llu: the camera flies (%s)\n", static_cast<unsigned long long>(fly_said),
                                                        hero ? "a scene plays" : "no hero");
        const float base = kNoclipSpeeds[std::clamp(g_noclip_speed.load(), 0, 5)] * (g_noclip_fast.load() ? 3.0f : 1.0f) * (g_noclip_slow.load() ? 1.0f / 3.0f : 1.0f);
        ps2::set_fly_camera(true, g_noclip_x.load() / 127.0f, g_noclip_y.load() / 127.0f, static_cast<float>(g_noclip_rise.load()), base,
                            g_noclip_rx.load() / 127.0f, g_noclip_ry.load() / 127.0f);
        return;
    }
    ps2::set_fly_camera(false, 0, 0, 0, 0, 0, 0);
    const auto getf = [](std::uint32_t a) { const std::uint32_t w = ps2::ld32(a); float f; std::memcpy(&f, &w, 4); return f; };
    const auto putf = [](std::uint32_t a, float f) { std::uint32_t w; std::memcpy(&w, &f, 4); ps2::st32(a, w); };
    // the game's own time: its frames (60 a second), so the speed is the same at any pace the game runs
    const Uint32 now = SDL_GetTicks();
    const std::uint64_t frame = ps2::frames_run();
    static std::uint64_t last_frame = 0;
    static std::uint32_t last_hero = 0;
    if (frame == 0) return;
    // v0.10.21: the game keeps his place in more than one block (his character's, the model's root, the ones they point to);
    // the copies left alone pulled him back to where noclip began every few steps, and the camera jumped between the two. At the
    // start every float triple equal to his place, in the character, its root and the blocks their words point to, is taken as
    // a copy, and each pass writes them all.
    static std::vector<std::uint32_t> copies;
    if (!held || hero != last_hero) {   // (another character, a loaded map: his place now)
        for (int k = 0; k < 3; ++k) at[k] = getf(hero + n.place + 4u * static_cast<std::uint32_t>(k));
        if (!std::isfinite(at[0]) || !std::isfinite(at[1]) || !std::isfinite(at[2])) return;
        held = true;
        last_hero = hero;
        last_frame = frame;
        copies.clear();
        std::vector<std::pair<std::uint32_t, std::uint32_t>> blocks{{hero, 0x1000u}};
        const auto ram = [](std::uint32_t a) { return a >= 0x100000u && a < 0x1FF0000u && (a & 3u) == 0; };
        for (std::uint32_t o = 0; o < 0x400u; o += 4) {
            const std::uint32_t q = ps2::ld32(hero + o);
            if (ram(q) && q != hero) blocks.push_back({q, 0x200u});
        }
        const std::uint32_t r0 = ps2::ld32(hero + 0xF0u);
        if (ram(r0)) {
            const std::uint32_t r1 = ps2::ld32(r0 + 4u);
            if (ram(r1)) blocks.push_back({r1, 0x200u});
        }
        for (const auto &b : blocks) {
            for (std::uint32_t o = 0; o + 12 <= b.second && copies.size() < 48; o += 4) {
                const std::uint32_t a = b.first + o;
                if (std::find(copies.begin(), copies.end(), a) != copies.end()) continue;
                if (std::fabs(getf(a) - at[0]) < 1e-4f && std::fabs(getf(a + 4) - at[1]) < 1e-4f && std::fabs(getf(a + 8) - at[2]) < 1e-4f &&
                    std::fabs(at[0]) + std::fabs(at[2]) > 1e-3f)
                    copies.push_back(a);
            }
        }
        if (std::find(copies.begin(), copies.end(), hero + n.place) == copies.end()) copies.push_back(hero + n.place);
        std::fprintf(stderr, "[noclip] %zu copies of the hero's place (at %.3f %.3f %.3f)\n", copies.size(), at[0], at[1], at[2]);
        if (test && *test) {
            std::string m;
            for (int k = 0; k < 16; ++k) m += std::to_string(getf(n.matrix + 4u * static_cast<std::uint32_t>(k))) + (k % 4 == 3 ? " | " : " ");
            const std::uint32_t cam = ps2::ld32(n.camera_word);
            std::fprintf(stderr, "[noclip] matrix %s camera at %.3f %.3f %.3f\n", m.c_str(), getf(cam + n.camera_place), getf(cam + n.camera_place + 4), getf(cam + n.camera_place + 8));
        }
    }
    const float dt = std::min(6.0f, static_cast<float>(frame - last_frame)) / 60.0f;
    last_frame = frame;
    // v0.10.21: both from the camera's world-to-screen matrix (it was forward from the camera to the hero: as he moved the camera
    // followed, and the direction with it). The matrix is kept as four columns (a quadword each: what world x, y, z and 1 add to the
    // screen's x, y, z, w): right is where the screen's x grows (the x of the x and z columns), forward where the depth w grows (their
    // w), on the ground. (Checked in scene 21: w's direction is the camera's to the hero.) Without a usable one, the camera's place.
    float fx = 0.0f, fz = 1.0f, rx = 1.0f, rz = 0.0f;
    {
        float wx = getf(n.matrix + 12), wz = getf(n.matrix + 44);
        float l = std::sqrt(wx * wx + wz * wz);
        if (!(l > 1e-6f) || !std::isfinite(l)) {
            const std::uint32_t cam = ps2::ld32(n.camera_word);
            if (cam >= 0x100000u && cam < 0x2000000u) wx = at[0] - getf(cam + n.camera_place), wz = at[2] - getf(cam + n.camera_place + 8);
            l = std::sqrt(wx * wx + wz * wz);
        }
        if (l > 1e-6f && std::isfinite(l)) fx = wx / l, fz = wz / l;
        const float ax = getf(n.matrix), az = getf(n.matrix + 32);
        float r0 = fz, r1 = -fx;   // square to forward, the way the screen's x grows
        if (r0 * ax + r1 * az < 0.0f) r0 = -r0, r1 = -r1;
        rx = r0, rz = r1;
    }
    const float base = kNoclipSpeeds[std::clamp(g_noclip_speed.load(), 0, 5)];
    const float speed = base * (g_noclip_fast.load() ? 3.0f : 1.0f) * (g_noclip_slow.load() ? 1.0f / 3.0f : 1.0f) * dt;
    const float sx = g_noclip_x.load() / 127.0f, sy = -g_noclip_y.load() / 127.0f;   // stick up: forward
    at[0] += (fx * sy + rx * sx) * speed;
    at[2] += (fz * sy + rz * sx) * speed;
    const float game_y = getf(hero + n.place + 4u);   // (where the game put him since the last pass: the tests' log)
    at[1] -= static_cast<float>(g_noclip_rise.load()) * speed;   // the game's y grows downwards
    for (std::uint32_t a : copies)
        for (int k = 0; k < 3; ++k) putf(a + 4u * static_cast<std::uint32_t>(k), at[k]);
    static Uint32 said = 0;
    static std::uint64_t said_frame = 0;
    if (test && *test && (now - said >= 1000 || frame >= said_frame + 10)) {
        said = now, said_frame = frame;
        std::fprintf(stderr, "[noclip] frame %llu: at %.3f %.3f %.3f (the game had y %.3f; forward %.2f %.2f, right %.2f %.2f), the game's health %.1f\n",
                     static_cast<unsigned long long>(ps2::frames_run()), at[0], at[1], at[2], game_y, fx, fz, rx, rz, getf(hero + 0x368));
    }
}
// the player's character (0 when there is none: not playing)
std::uint32_t hero_address() {
    const DebugHero &d = debug_hero();
    if (!d.set) return 0;
    const std::uint32_t who = ps2::ld32(d.player);
    if (who >= d.count) return 0;
    const std::uint32_t hero = ps2::ld32(d.table + 4u * who);
    return hero >= 0x100000u && hero < 0x2000000u ? hero : 0;
}
void toggle_noclip();   // v0.10.29, below
// fills the player's two bars; false when there is no player
bool heal_hero() {
    const DebugHero &d = debug_hero();
    if (!d.set) return false;
    const std::uint32_t who = ps2::ld32(d.player);
    if (who >= d.count) return false;
    const std::uint32_t hero = ps2::ld32(d.table + 4u * who);
    if (hero < 0x100000u || hero >= 0x2000000u) return false;
    ps2::st32(hero + d.now1, ps2::ld32(hero + d.most1));
    ps2::st32(hero + d.now2, ps2::ld32(hero + d.most2));
    ps2::set_hero_wetness(0.0f);   // v0.9.5: and dry
    return true;
}
// v0.10.65 (a recording: "while on noclip mode, the player is invincible to wetness, it's status becomes froze"): noclip filled both
// bars and dried him every step. It only keeps the fall and the cold from ending the game now: his health stays full (what it moves him
// through would hurt), his warmth goes as the game has it but not under a tenth, his clothes get wet and dry as ever.
void keep_flying_hero() {
    const DebugHero &d = debug_hero();
    const std::uint32_t hero = d.set ? hero_address() : 0u;
    if (!hero) return;
    ps2::st32(hero + d.now1, ps2::ld32(hero + d.most1));   // health (a float)
    const std::int32_t least = static_cast<std::int32_t>(ps2::ld32(hero + d.most2)) / 10;   // warmth (a whole number)
    if (least > 0 && static_cast<std::int32_t>(ps2::ld32(hero + d.now2)) < least) ps2::st32(hero + d.now2, static_cast<std::uint32_t>(least));
}
// rawdanger-recomp (v0.9.1): "Where am I" for reports: PS2_DEBUG_INFO="SCENE,CAMERA,MODE,PIVOT,PLAYER" (hex: the scene word, the
// word with the active camera block, the mode's and the follow point's offsets in it, the word with the player's character)
struct DebugInfo {
    bool set = false;
    std::uint32_t scene = 0, camera = 0, mode = 0, pivot = 0, player = 0;
};
const DebugInfo &debug_info() {
    static const DebugInfo d = [] {
        DebugInfo r;
        const char *v = std::getenv("PS2_DEBUG_INFO");
        unsigned long s = 0, c = 0, m = 0, p = 0, pl = 0;
        if (v && *v && std::sscanf(v, "%lx,%lx,%lx,%lx,%lx", &s, &c, &m, &p, &pl) == 5)
            r = {true, static_cast<std::uint32_t>(s), static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(m), static_cast<std::uint32_t>(p), static_cast<std::uint32_t>(pl)};
        return r;
    }();
    return d;
}
std::string debug_info_text() {
    const DebugInfo &d = debug_info();
    const std::uint32_t cam = ps2::ld32(d.camera);
    char text[200];
    if (cam < 0x100000u || cam >= 0x2000000u) {
        std::snprintf(text, sizeof text, "Scene %u, no camera yet, frame %llu", ps2::ld32(d.scene), static_cast<unsigned long long>(ps2::frame_count()));
        return text;
    }
    float at[3];
    for (int k = 0; k < 3; ++k) { const std::uint32_t w = ps2::ld32(cam + d.pivot + 4u * k); std::memcpy(&at[k], &w, 4); }
    const float wet = ps2::hero_wetness();
    char wet_text[32] = "";
    if (wet >= 0.0f) std::snprintf(wet_text, sizeof wet_text, ", clothes %d %% wet", static_cast<int>(wet * 100.0f + 0.5f));
    std::snprintf(text, sizeof text, "Scene %u, camera mode %u, character %u, at %.1f %.1f %.1f%s, frame %llu", ps2::ld32(d.scene), ps2::ld32(cam + d.mode),
                  ps2::ld32(d.player), at[0], at[1], at[2], wet_text, static_cast<unsigned long long>(ps2::frame_count()));
    return text;
}
struct DebugScenes { std::uint32_t address = 0, debug = 0, mapsel = 0, from = 0; bool set = false; };
// the debug menu (DEBSEL) on screen, and the line its cursor is on: followed here from the pad (the game moves it one line per
// new press of up or down, from 0 to 2 without wrapping: 0x188088-0x1880C0), as its own cursor is in a block made at run time
std::atomic<bool> g_debug_menu_on{false};
std::atomic<int> g_debug_cursor{0};
const DebugScenes &debug_scenes() {
    static const DebugScenes d = [] {
        DebugScenes r;
        const char *v = std::getenv("PS2_DEBUG_SCENES");
        if (!v || !*v) return r;
        char *end = nullptr;
        r.address = static_cast<std::uint32_t>(std::strtoul(v, &end, 0));
        if (end && *end == ';') r.debug = static_cast<std::uint32_t>(std::strtoul(end + 1, &end, 0));
        if (end && *end == ';') r.mapsel = static_cast<std::uint32_t>(std::strtoul(end + 1, &end, 0));
        // a fourth number: the only scene they open from (Raw Danger: 21, the game itself; over the title the map select shows
        // but the title keeps the pad)
        if (end && *end == ';') r.from = static_cast<std::uint32_t>(std::strtoul(end + 1, &end, 0));
        r.set = r.address != 0 && (r.debug != 0 || r.mapsel != 0);
        return r;
    }();
    return d;
}
void open_debug_scene(bool map_select);  // below
bool in_skipped_scene();
void keep_scene_request();
void set_notice(const std::string &text);
void set_live_map(int what, int d);
std::string live_map_label_text(int what);
void set_hud_show(int mode);
void set_hud_after(int d);
void set_hud_shape(bool kept);
void set_char_light(bool soft);
void set_rim_light(int mode);
void set_wet_sheen(bool on);
void set_steady_speed(bool on);
void set_rain_look(bool improved);   // v0.10.65
void set_hand_light_mode(bool soft);
void set_crowd_cards_mode(bool upright);
// v0.10.62: the game has crowd cards the engine can stand up (the launcher names the camera's rotation rows)
bool crowd_cards_available() { static const bool on = [] { const char *v = std::getenv("PS2_CROWD_CAMERA"); return v && *v; }(); return on; }
void set_post_effect_value(int which, int value);
void set_fog_mode(int mode);
const char *g_tile_thread_started = nullptr;   // v0.10.29: what the tile helper was started with (keys.ini tile_thread or PS2_TILE_THREAD)
#ifdef PS2_GPU
void set_texture_packs_saved(bool on);
#endif
std::string g_keys_path;
std::filesystem::file_time_type g_keys_time{};
int g_mouse_sum_x = 0, g_mouse_sum_y = 0;
// rawdanger-recomp: mouse look. The camera turns as far as the mouse moved: the right stick is pushed just enough, and the game's own
// camera angle is read back every frame so what it has turned already comes off what is still to turn (closed loop). The launcher
// names the words: PS2_MOUSE_LOOK_YAW="ADDRESS,RATE,DEADZONE" (an angle in radians that wraps; RATE: radians per game step for
// each unit of stick past DEADZONE, of 127), PS2_MOUSE_LOOK_PITCH="ADDRESS,RATE,DEADZONE,LOW,HIGH" (a value kept between LOW and
// HIGH), PS2_MOUSE_LOOK_WHEN="ADDRESS=VALUE" (only while that word holds VALUE: playing).
struct LookAxis {
    std::uint32_t address = 0;
    float rate = 0, dead = 0, lo = 0, hi = 0;
    bool angle = false, set = false, have_prev = false;
    float prev = 0;
    double pending = 0;   // still to turn, in the direction a push of the stick to 255 turns
    std::uint8_t held = 0x80;   // the push of the game's current step
    int sign = 1;         // +1: a push to 255 makes the word bigger; -1: smaller
};
LookAxis g_look_yaw, g_look_pitch;
// rawdanger-recomp: direct mouse look. PS2_MOUSE_LOOK_DIRECT="WORD,CHECK=VALUE": a code patch built into the game (the pnach section
// [Direct mouse look]) adds the float at WORD to the camera's turn of each step (radians, the stick's way round) and clears it;
// CHECK holding VALUE says the build has it. The mouse's turn is put there whenever the game has taken the last one, so the camera
// turns exactly as far as the mouse moved, at any speed. A camera that does not read the word (aiming, a scripted camera) leaves it
// set: after two game steps the mouse goes back to pushing the stick there, and a -0.0 (no turn) put in the word now and then says
// when the camera reads it again.
struct LookDirect {
    std::uint32_t word = 0, check = 0, value = 0;
    bool set = false, active = true;
    double pending = 0;
    int unread = 0, probe = 0;
    std::uint64_t since = 0;   // the console frame (vblank) when the word was last seen read; unread time counts frames, not
                               // passes of the window (which come 2 to 3 times a frame at 144 Hz, or many while the game hitches)
} g_look_direct;
// rawdanger-recomp (v0.9.1): the first-person view (Triangle) looks round with the LEFT stick, and its turn is not the follow
// camera's: PS2_MOUSE_LOOK_FIRST="WORD=VALUE" (Raw Danger: the active camera block 0x48F4E0 is the first-person one, 0x5FDC60)
// makes the mouse push the left stick while it holds, as far as the mouse moved, spread over a few frames
struct LookFirst {
    bool set = false;
    std::uint32_t word = 0, value = 0;
} g_look_first;
std::uint32_t g_look_when_address = 0, g_look_when_value = 0;
bool g_look_parsed = false, g_look_when_set = false;
double g_look_dx = 0, g_look_dy = 0;
int g_look_step = 3;   // frames of one game step (PS2_MOUSE_LOOK_STEP; Raw Danger: 3, its 20 steps a second)
Uint32 g_mouse_sample = 0;
double g_mouse_vx = 0.0, g_mouse_vy = 0.0;  // counts per millisecond, smoothed
Uint32 g_wheel_up_until = 0, g_wheel_down_until = 0;
int g_last_dx = 0, g_last_dy = 0;  // the last direction the walk keys gave, for a roll without one (rawdanger-recomp: none until a walk key)

// The picture look (F2): how the picture is enlarged and smoothed for the window (display only, the game and the saved pictures do not
// change). The choice sits in keys.ini ('look = ...'); PS2_LOOK=0..7 or a look word overrides it for a run and is not written.
int g_look = keymap::kDefaultLook;
bool g_blank_picture = false;   // rawdanger-recomp: a skipped scene (PS2_SKIP_SCENE): the picture is black
std::uint32_t video_bits() {
    return (g_blank_picture ? 128u : 0u) | static_cast<std::uint32_t>(g_look) | (g_keys.integer_scale ? 8u : 0u) | (g_keys.smaa >= 1 && g_keys.smaa <= 5 ? 16u : 0u) | (static_cast<std::uint32_t>(std::clamp(g_keys.sharpen, 0, 3)) << 5) |
           (static_cast<std::uint32_t>(std::clamp(g_keys.deband, 0, 2)) << 14);   // (v0.10.72)
}
bool g_look_forced = false;
constexpr int kOverscanCount = 5;  // 0=off, 1=3%, 2=5%, 3=7%, 4=10%
int g_overscan = 0;

// the Bilinear filter works on the soft and crisp looks only: the sharp ones (bit 2) enlarge with their own cubic
bool look_filters() { return !(g_look & 4); }

void apply_video_options() {   // rawdanger-recomp: our bits (video_bits), upstream's overscan crop in bits 8-10 and its Bilinear choice in 12-13
    ps2::set_video_options(video_bits() | (static_cast<std::uint32_t>(g_overscan) << 8) |
                           (static_cast<std::uint32_t>(look_filters() ? g_keys.bilinear + 1 : 0) << 12));
}

// v0.10.13: the inner resolution of a scale choice (auto: at least as tall as the screen), and supersampling's: twice the screen's
// height, at most what the graphics hold (8x; Direct3D 12 less, gpu.cpp says so and holds it)
int resolved_scale(int scale) {
    if (scale >= 1 && scale <= 8) return scale;
    SDL_DisplayMode mode;
    return SDL_GetDesktopDisplayMode(0, &mode) == 0 && mode.h > 0 ? std::clamp((mode.h + 447) / 448, 1, 6) : 2;
}
int ssaa_scale() {
    SDL_DisplayMode mode;
    const int h = SDL_GetDesktopDisplayMode(0, &mode) == 0 && mode.h > 0 ? mode.h : 1080;
    int use = std::clamp((2 * h + 447) / 448, 2, 8);
    if (const unsigned most = ps2::max_internal_scale(); most >= 1 && use > static_cast<int>(most)) use = static_cast<int>(most);
    return use;
}

// The title shows the speed; for a few seconds after F5, F8 or F9 a message is put in front of it.
std::string g_speed_title = "ps2-native-recomp";
// rawdanger-recomp (v0.9.6, Settings > Debug): the stats at the left of the picture, once a second
bool g_stats_on = false;
// rawdanger-recomp (v0.9.7, Settings > Debug): the game's steps a second forced (a test of the uncapped frame rate, docs/FRAMERATE.md
// in rawdanger-recomp): PS2_DEBUG_STEPS="POINTER,OFFSET" names the word of vblanks a step waits for (*POINTER + OFFSET)
int g_force_vblanks = 0;   // 0 the game's, else 3, 2 or 1 vblanks a step
struct DebugSteps { std::uint32_t pointer = 0, offset = 0; bool set = false; };
const DebugSteps &debug_steps() {
    static const DebugSteps d = [] {
        DebugSteps r;
        unsigned long p = 0, o = 0;
        if (const char *v = std::getenv("PS2_DEBUG_STEPS"); v && std::sscanf(v, "%lx,%lx", &p, &o) == 2) r = {static_cast<std::uint32_t>(p), static_cast<std::uint32_t>(o), true};
        return r;
    }();
    return d;
}
std::vector<std::pair<std::string, std::string>> g_stats_rows;
std::string g_game_title;  // optional PS2_WINDOW_TITLE, supplied by the launcher
std::string g_notice_text;
const char *const kStartNotice = "F1 = menu";  // the title for the first 30 s
Uint32 g_notice_until = 0;
// A short tone mixed into the game's sound says that a key worked, which the title cannot do in full screen. 0 none, else the kind of
// the message (1 saved, 2 loaded, 3 report written, 4 trouble). PS2_NO_BEEP=1 turns it off.
std::atomic<int> g_beep_request{0};
bool g_beep_on = true;
constexpr int kBeepVolumeKind = 5;  // the Sound page: how loud it is now

// The quick menu (F1, the extra menu key of keys.ini (none by default), hold Select then press Start or the Guide button on a controller;
// host/quickmenu.cpp). While it is open the
// emulation thread waits at the end of its frame (on_vblank), so the game stands still and makes no sound, and the window thread keeps
// drawing the last picture with the panel over it. The game's controller ports get nothing while it is open, and after it a port gets
// nothing until its buttons are all let go (the Enter or Cross that chose "Resume" must not reach the game).
quickmenu::Menu g_menu;
std::atomic<bool> g_menu_hold{false};
std::string g_key_note;  // the keys page's message line: what the last change did
std::string g_recomp_note;  // the Recomp options page's message line
// v0.10.29: noclip on or off (Settings > Debug, or Ctrl+N while playing)
void toggle_noclip() {
    g_noclip = !g_noclip.load();
    if (g_noclip.load() && !hero_address() && ps2::ld32(0x48F488u) != 21u) g_noclip = false, g_recomp_note = "Noclip: only in the game (playing or in its scenes)";
    else g_recomp_note = g_noclip.load() ? "Noclip on: the left stick moves the hero along the camera through anything, Space or R1 up, Left Ctrl, X or L1 down, L2 faster, R2 slower, "
                                           "PageUp / PageDown the speed (Ctrl+N switches it off where he should stand)"
                                         : "Noclip off: the game moves the hero again";
    std::fprintf(stderr, "[debug] noclip %s\n", g_noclip.load() ? "on" : "off");
}

// rawdanger-recomp: the game's switchable post processing (recomp.ini "Original PS2 Post Processing Filter", on = the filter; builds
// before v0.8.0: "No post-processing filter", on = no filter), shown as Settings > Picture > PS2 post-processing filter;
// -1 when the build has none
bool post_filter_on();  // below
int blur_section() {
    const std::vector<recomp::Section> &all = recomp::sections();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].live && (all[i].name == "Original PS2 Post Processing Filter" || all[i].name == "No post-processing filter" ||
                            all[i].label.find("blur") != std::string::npos)) return static_cast<int>(i);
    return -1;
}
// the game's post processing is on (the old section's "on" was the filter removed)
bool post_filter_on() {
    const int blur = blur_section();
    if (blur < 0) return false;
    const recomp::Section &sec = recomp::sections()[static_cast<std::size_t>(blur)];
    return sec.name == "No post-processing filter" ? !sec.on : sec.on;
}
// v0.10.74 (a recording: "free camera tilt should be in the camera section"): the game's option of that name, on Settings > Camera; -1: none
int tilt_section() {
    const std::vector<recomp::Section> &all = recomp::sections();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].live && all[i].name == "Free camera tilt") return static_cast<int>(i);
    return -1;
}
bool tilt_on() { const int t = tilt_section(); return t >= 0 && recomp::sections()[static_cast<std::size_t>(t)].on; }
// The quick menu's Sound page. The settings themselves are g_keys' (keys.ini).
std::vector<std::string> g_sound_devices;  // the PC's output devices, as SDL names them
std::string g_sound_open;     // the device that plays, as keys.ini writes it; "" is the system's default
std::string g_sound_wanted;   // the one that was asked for when it was opened
std::string g_sound_note;     // the page's message about the device
bool g_device_locked = false, g_slow_locked = false;  // SDL_AUDIO_DEVICE_NAME / PS2_AUDIO_STRETCH is set: keys.ini does not count
bool g_sound_played = false;  // a device was open at some time in this run
bool g_volume_drag = false;   // the left button went down on the volume's bar and is still held
bool g_menu_redraw = false;  // show the picture again: the panel changed while the game sends none
quickmenu::Picture g_menu_picture;
SDL_Texture *g_menu_texture = nullptr;  // the panel for the SDL renderer (PS2_SDL_RENDERER=1)
int g_menu_texture_w = 0, g_menu_texture_h = 0;
Uint32 g_menu_opened_ticks = 0;
bool g_block_input[4] = {};
int g_stick_step[4] = {};  // the left stick moving the highlight: -1 up, 1 down, 0 near the middle
// The inner resolution (PS2_SCALE): the one of this run, and the one keys.ini holds for the next start (the menu changes that one).
int g_scale_now = 1, g_scale_next = 1;
int g_steady_scale = 0;   // v0.10.65: the step "Hold full speed" has gone down to (0: the one chosen)
bool g_renderer_locked = false, g_other_renderer = false;  // PS2_GS was set before the start; PCSX2's renderer drew when the scale was last looked at
bool g_scale_locked = false;  // PS2_SCALE was set before the start: keys.ini does not count
// The filter of upscaled 2D art (PS2_SHARP_2D: 0 soft, 1 sharp, 2 sharpest), the same way: this run's and keys.ini's for the next start.
int g_sharp_now = 1, g_sharp_next = 1;
bool g_sharp_locked = false;
// A short note drawn over the picture for a moment after the menu is closed ("Saved", "Loaded"): the menu asked for a quick save or load
bool g_note_wanted = false;  // a save or load was asked by the menu: the next message about it is shown over the picture
std::string g_note_text;  // not empty while the note is up
// rawdanger-recomp: the achievement pop-up shown with the note (its picture, straight RGBA); empty: a plain note
std::vector<std::uint32_t> g_toast_icon;

bool file_exists(const std::string &path) {
    if (path.empty()) return false;
    if (std::FILE *f = std::fopen(path.c_str(), "rb")) { std::fclose(f); return true; }
    return false;
}

// rawdanger-recomp: the achievements page's badges, read once (.bmp from RawDangerPC.exe) and kept; grey = the locked look made here
// when there is no _lock picture (the luminance, darkened a little)
const quickmenu::Values::Icon *menu_icon(const std::string &path, bool grey) {
    static std::map<std::string, quickmenu::Values::Icon> cache;
    if (path.empty()) return nullptr;
    const std::string key = path + (grey ? "#grey" : "");
    if (auto it = cache.find(key); it != cache.end()) return it->second.width > 0 ? &it->second : nullptr;
    quickmenu::Values::Icon &icon = cache[key];
    if (SDL_Surface *bmp = SDL_LoadBMP(path.c_str())) {
        if (SDL_Surface *rgba = SDL_ConvertSurfaceFormat(bmp, SDL_PIXELFORMAT_ABGR8888, 0)) {
            icon.width = rgba->w;
            icon.height = rgba->h;
            icon.rgba.resize(static_cast<std::size_t>(icon.width) * icon.height);
            for (int y = 0; y < icon.height; ++y)
                std::memcpy(icon.rgba.data() + static_cast<std::size_t>(y) * icon.width, static_cast<const std::uint8_t *>(rgba->pixels) + y * rgba->pitch,
                            static_cast<std::size_t>(icon.width) * 4);
            SDL_FreeSurface(rgba);
            if (grey)
                for (std::uint32_t &px : icon.rgba) {
                    const int r = px & 255, g = px >> 8 & 255, b = px >> 16 & 255;
                    const int l = (r * 77 + g * 150 + b * 29) >> 8;
                    const int d = l * 3 / 4;
                    px = static_cast<std::uint32_t>(d) | static_cast<std::uint32_t>(d) << 8 | static_cast<std::uint32_t>(d) << 16 | (px & 0xFF000000u);
                }
        }
        SDL_FreeSurface(bmp);
    }
    return icon.width > 0 ? &icon : nullptr;
}
int g_toast_w = 0, g_toast_h = 0;
bool g_toast = false;
std::string g_toast_title;
Uint32 g_note_until = 0;
slowhint::Watch g_slow_watch;  // the classic renderer is too slow for the resolution (show_speed looks once a second, the window's thread)
std::string g_slow_text;       // its line, waiting for show_notice
bool g_overlay_on = false;  // g_menu_picture is laid over the game's picture (the menu, or the note)
// v0.10.15: the voiced line whose Japanese subtitle is laid over the game's picture now ("" none; ps2::subtitle_now)
std::string g_sub_shown;
std::size_t g_sub_test = 0;                                   // Settings > Debug: the test line shown (its number + 1; 0 none)
std::chrono::steady_clock::time_point g_sub_test_until;
bool sub_has_line(const std::string &name) { return subtitles_jp::line(name) != nullptr; }
void apply_subtitles() { ps2::set_subtitles_japanese(g_keys.subtitles_jp != 0 && subtitles_jp::loaded(), &sub_has_line); }

// the Japanese subtitle drawn where the game puts its subtitles (the game's picture in the window: its shape fitted), on top of
// whatever else the overlay shows (the two pictures joined into one)
// two overlay pieces as one picture (the overlay is one rectangle): `under` drawn first, `out` over it where they meet
void merge_picture(quickmenu::Picture &out, const quickmenu::Picture &under) {
    if (under.width <= 0 || under.height <= 0 || under.rgba.empty()) return;
    if (out.width <= 0 || out.height <= 0 || out.rgba.empty()) {
        out = under;
        return;
    }
    const int x0 = std::min(out.x, under.x), y0 = std::min(out.y, under.y);
    const int x1 = std::max(out.x + out.width, under.x + under.width), y1 = std::max(out.y + out.height, under.y + under.height);
    quickmenu::Picture both;
    both.x = x0, both.y = y0, both.width = x1 - x0, both.height = y1 - y0;
    both.rgba.assign(static_cast<std::size_t>(both.width) * both.height, 0u);
    const auto put = [&](const quickmenu::Picture &p) {
        for (int y = 0; y < p.height; ++y)
            for (int x = 0; x < p.width; ++x) {
                const std::uint32_t v = p.rgba[static_cast<std::size_t>(y) * p.width + x];
                if (v >> 24) both.rgba[static_cast<std::size_t>(p.y - y0 + y) * both.width + (p.x - x0 + x)] = v;
            }
    };
    put(under);
    put(out);
    out = std::move(both);
}

void add_subtitle_picture(int w, int h, quickmenu::Picture &out) {
    const std::string *text = g_sub_shown.empty() ? nullptr : subtitles_jp::line(g_sub_shown);
    if (!text) return;
    const float aspect = ps2::g_options.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
    const float vw = std::min(static_cast<float>(w), h * aspect), vh = vw / aspect;
    const float ox = (w - vw) * 0.5f, oy = (h - vh) * 0.5f, ky = vh / 448.0f, kx = vw / 640.0f;
    quickmenu::Picture sub;
    subtitles_jp::render(*text, ky, sub.rgba, sub.width, sub.height);
    if (sub.width <= 0 || sub.height <= 0) return;
    // where the game writes its English ones in its 640 x 448 picture: rows from x 98 (the box 444 wide, in the middle), the
    // first row's letters from y 378 (measured on the opening's two-row lines); a Japanese line wider than the box is centred
    const float box_left = ox + 98.0f * kx, box_w = 444.0f * kx;
    sub.x = static_cast<int>(sub.width <= box_w ? box_left - 2.0f * ky : ox + (vw - sub.width) * 0.5f);
    sub.y = static_cast<int>(oy + 378.0f * ky - 2.0f * ky);
    sub.y = std::min(sub.y, static_cast<int>(oy + vh) - sub.height);
    if (out.width <= 0 || out.height <= 0 || out.rgba.empty()) {
        out = std::move(sub);
        return;
    }
    merge_picture(out, sub);   // the menu or the note over the subtitle where they meet
}

// rawdanger-recomp v0.10.28: the live map (docs/UI.md "Map screen"), built the way the game's map screen builds its page, from the
// game's own data and art:
// - while playing, the atlas keeps the hero's floor: *(0x67C294) the page's entry (+4 its file, "AREA01\ATL_01_01_01_4F.DAT", +8 a
//   text record whose text is the floor's name), *(0x67C298) its record: +0 / +4 two lengths (scale +4 / +0), +8 / +0x10 the world
//   point at the page's origin, +0x14 / +0x18 that point on the page (0x21E7D0: x = (wx - ox) * scale + px,
//   y = py - (wz - oz) * scale, in the 640 x 448 picture), +0x40 the floor's textures (8 x u16: number, w, h, u0, v0, ?, u1, v1),
//   +0x48 its sprites (0x2C bytes: id, x, y (centre), ?, angle (degrees), scale x, y, r, g, b, a), +0x50 its marks (0x24 bytes:
//   kind, sprite, three event flags, four texts); a sprite shows once its mark's first flag is set (0x189E00: the flags are bits at
//   0x6092F0). An id from 0x40 is the floor's texture id - 0x40, below it the map's shared icons (ATLAS.BIN's table: 13102 ...).
// - the textures are TIM2 pictures in the floor's archive (ROOT.DAT, a "FAT " archive) and in ATLAS\ATLn.DAT: the sheet of paper
//   13004, the hero's ring 13100 and arrow 13101, the title bar 13301, the icons 13102 to 13112.
namespace dynhud {
bool scene_playing();   // v0.10.29: a scene plays (the game's HUD put away), below
bool scene_playing_bars();   // v0.10.37: by the cinema bars
bool driving();
}
namespace livemap {
bool g_all = std::getenv("PS2_LIVEMAP_ALL") != nullptr;   // v0.10.41: every part of the floor, not only the ones found (Settings > Debug)

float f32(std::uint32_t a) {
    const std::uint32_t w = ps2::ld32(a);
    float f;
    std::memcpy(&f, &w, 4);
    return f;
}
bool ram(std::uint32_t a) { return a >= 0x100000u && a < 0x1FF0000u; }
bool flag(std::int32_t id) { return id >= 0 && id < 0xA474 && ((ps2::ld8(0x6092F0u + (id >> 3)) >> (id & 7)) & 1); }

// ---- the disc: ROOT.FAT / ROOT.DAT, the archives, TIM2

using Tex = quickmenu::Menu::Tex;
struct Root {
    bool tried = false, ok = false;
    std::uint32_t dat_sector = 0;
    std::map<std::string, std::pair<std::uint32_t, std::uint32_t>> files;   // upper-case name: offset in ROOT.DAT, size
};
Root g_root;

std::string upper(std::string t) {
    for (char &c : t) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return t;
}

bool read_disc(const ps2::disc::Entry &e, std::uint32_t offset, std::uint32_t size, std::vector<std::uint8_t> &out) {
    const std::uint32_t first = e.sector + offset / ps2::disc::kSector, skip = offset % ps2::disc::kSector;
    const std::uint32_t count = (skip + size + ps2::disc::kSector - 1) / ps2::disc::kSector;
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(count) * ps2::disc::kSector);
    if (!ps2::disc::read(first, count, buf.data())) return false;
    out.assign(buf.begin() + skip, buf.begin() + skip + size);
    return true;
}

bool root() {
    if (g_root.tried) return g_root.ok;
    g_root.tried = true;
    const auto fat = ps2::disc::find("ROOT.FAT"), dat = ps2::disc::find("ROOT.DAT");
    std::vector<std::uint8_t> b;
    if (!fat || !dat || !read_disc(*fat, 0, fat->size, b) || b.size() < 0x110 || std::memcmp(b.data(), "FAT ", 4) != 0) {
        std::fprintf(stderr, "[live map] no ROOT.FAT / ROOT.DAT on the disc\n");
        return false;
    }
    g_root.dat_sector = dat->sector;
    std::uint32_t n;
    std::memcpy(&n, &b[4], 4);
    for (std::uint32_t i = 0; i < n && 0x100 + i * 12 + 12 <= b.size(); ++i) {
        std::uint32_t w[3];
        std::memcpy(w, &b[0x100 + i * 12], 12);
        if (w[2] >= b.size()) continue;
        const char *name = reinterpret_cast<const char *>(&b[w[2]]);
        g_root.files[upper(std::string(name, strnlen(name, b.size() - w[2])))] = {w[0], w[1]};
    }
    g_root.ok = !g_root.files.empty();
    return g_root.ok;
}

bool read_root_file(const std::string &name, std::vector<std::uint8_t> &out) {
    if (!root()) return false;
    const auto it = g_root.files.find(upper(name));
    if (it == g_root.files.end()) return false;
    return read_disc(ps2::disc::Entry{g_root.dat_sector, 0, false}, it->second.first, it->second.second, out);
}

// a TIM2 picture: 8 bits (256 colours, the PS2's CSM1 order) or 4 bits; alpha 0..128 doubled
bool tim2(const std::uint8_t *b, std::size_t n, Tex &t) {
    if (n < 0x40 || std::memcmp(b, "TIM2", 4) != 0) return false;
    const std::uint8_t *p = b + 0x10;
    std::uint32_t clut, img;
    std::uint16_t hdr, w, h;
    std::memcpy(&clut, p + 4, 4), std::memcpy(&img, p + 8, 4), std::memcpy(&hdr, p + 12, 2);
    const int itype = p[0x13];
    std::memcpy(&w, p + 0x14, 2), std::memcpy(&h, p + 0x16, 2);
    // (v0.10.29: the picture's bytes must hold w x h pixels too, and the sums are made in 64 bits: a bad header read past the file)
    const std::uint64_t need = itype == 5 ? static_cast<std::uint64_t>(w) * h : (static_cast<std::uint64_t>(w) * h + 1) / 2;
    if ((itype != 4 && itype != 5) || !w || !h || 0x10ull + hdr + img + clut > n || img < need) return false;
    const std::uint8_t *pix = p + hdr, *pal = pix + img;
    std::uint32_t colours[256] = {};
    const int nc = std::min<int>(256, static_cast<int>(clut / 4));
    for (int i = 0; i < nc; ++i) {
        int src = i;
        if (itype == 5 && nc == 256) {   // CSM1: entries 8..15 and 16..23 of each 32 swapped
            const int j = i & 31;
            if (j >= 8 && j < 16) src = i + 8;
            else if (j >= 16 && j < 24) src = i - 8;
        }
        const std::uint8_t *c = pal + 4 * src;
        colours[i] = c[0] | (c[1] << 8) | (c[2] << 16) | (static_cast<std::uint32_t>(std::min(255, c[3] * 2)) << 24);
    }
    t.w = w, t.h = h;
    t.px.resize(static_cast<std::size_t>(w) * h);
    for (std::size_t k = 0; k < t.px.size(); ++k) {
        const int idx = itype == 5 ? pix[k] : ((pix[k >> 1] >> ((k & 1) * 4)) & 15);
        t.px[k] = colours[idx];
    }
    return true;
}

// a "FAT " archive's textures by number (TEX\13011.TM2 -> 13011)
bool archive(const std::vector<std::uint8_t> &b, std::map<int, Tex> &out) {
    if (b.size() < 0x110 || std::memcmp(b.data(), "FAT ", 4) != 0) return false;
    std::uint32_t n, data0;
    std::memcpy(&n, &b[4], 4), std::memcpy(&data0, &b[0xFC], 4);
    for (std::uint32_t i = 0; i < n && 0x100 + i * 12 + 12 <= b.size(); ++i) {
        std::uint32_t w[3];
        std::memcpy(w, &b[0x100 + i * 12], 12);
        if (w[2] >= b.size() || static_cast<std::uint64_t>(data0) + w[0] + w[1] > b.size()) continue;   // (v0.10.29: in 64 bits)
        const char *name = reinterpret_cast<const char *>(&b[w[2]]);
        const std::string nm(name, strnlen(name, b.size() - w[2]));
        const std::size_t slash = nm.find_last_of("\\/");
        const int number = std::atoi(nm.c_str() + (slash == std::string::npos ? 0 : slash + 1));
        Tex t;
        if (number > 0 && tim2(&b[data0 + w[0]], w[1], t)) out[number] = std::move(t);
    }
    return true;
}

// the map's shared textures (the sheet, the hero's marks, the icons, the title bar): the first of ATLAS\ATL0..5.DAT that has them
std::map<int, Tex> g_shared;
bool g_shared_tried = false;
const Tex *shared(int number) {
    if (!g_shared_tried) {
        g_shared_tried = true;
        for (int k = 1; k <= 6; ++k) {
            std::vector<std::uint8_t> b;
            if (read_root_file("ATLAS\\ATL" + std::to_string(k % 6) + ".DAT", b)) {
                std::map<int, Tex> got;
                archive(b, got);
                for (auto &kv : got) g_shared.emplace(kv.first, std::move(kv.second));
                if (g_shared.count(13004) && g_shared.count(13100)) break;
            }
        }
        std::fprintf(stderr, "[live map] %zu shared map textures from the disc\n", g_shared.size());
    }
    const auto it = g_shared.find(number);
    return it == g_shared.end() ? nullptr : &it->second;
}

// ATLAS.BIN's icon table (the ids below 0x40): number, w, h, u0, v0, ?, u1, v1 per id
struct Icon { int number, u0, v0, u1, v1; };
const Icon kIcons[] = {{13102, 0, 0, 60, 34}, {13103, 0, 0, 60, 34}, {13104, 0, 0, 46, 43}, {13105, 0, 0, 120, 40},
                       {13106, 0, 0, 64, 32},  {13107, 0, 0, 42, 20}, {13108, 0, 0, 40, 13}, {13109, 0, 0, 40, 13},
                       {13110, 0, 0, 40, 13},  {13111, 0, 0, 40, 13}, {13112, 0, 0, 22, 22}};

// ---- the page

struct Page {
    int drawn = 0;                   // v0.10.29: sprites drawn (0: a floor not uncovered yet, blank)
    std::map<int, Tex> tex;          // the floor's own textures
    bool loaded = false;
    int japanese = 0;                // v0.10.74: read from the Japanese sheet, or looked for there
    std::vector<std::uint32_t> px;   // 640 x 448: the drawing (alpha high), as the map screen lays it out
    std::uint64_t flags_hash = ~0ull;
    std::vector<quickmenu::Menu::LiveMap::Label> labels;   // v0.10.60: the shown notes' names
};
std::map<std::string, Page> g_pages;
bool g_showing = false;
quickmenu::Menu::LiveMap g_view;
std::string g_key;                   // the page now
std::uint64_t g_frame = 0;
float g_last_x = -1e9f, g_last_y = 0;
int g_paint_wait = 0;
std::string g_view_key, g_title;
float g_angle = 0;
// the dynamic part: shown while the hero moves or turns, on a new floor, for a while after; faded out when he stands still, while
// a message is up
float g_fade = 0, g_fade_shown = -1;
std::uint64_t g_active_until = 0;
float g_still_x = 0, g_still_y = 0, g_still_face = 0;

std::string entry_file(std::uint32_t entry) {
    if (!ram(entry)) return {};
    const std::uint32_t name = ps2::ld32(entry + 4);
    if (!ram(name)) return {};
    std::string t;
    for (std::uint32_t k = 0; k < 64; ++k) {
        const char ch = static_cast<char>(ps2::ld8(name + k));
        if (!ch) break;
        if (!std::isprint(static_cast<unsigned char>(ch))) return {};
        t += ch;
    }
    return t.size() >= 5 ? t : std::string();
}
std::string page_file() { return entry_file(ps2::ld32(0x67C294u)); }

// v0.10.29: a floor's page the player has not uncovered yet is blank (its marks unset); the game's map screen then shows the area's
// own page instead. The atlas's entries are 32 bytes in a row (+0 the page's record, +4 its file, +8 its name, +0x18 the group):
// the area's entry is the one of the same group whose file is the floor's without the floor ("AREA01\\ATL_01_02_00_B2.DAT" ->
// "...ATL_01_02_00.DAT"). 0 when there is none.
std::uint32_t area_entry(std::uint32_t entry) {
    const std::string file = entry_file(entry);
    const std::size_t dot = file.rfind('.'), cut = file.rfind('_');
    if (file.empty() || dot == std::string::npos || cut == std::string::npos || cut < 12 || dot < cut) return 0;
    const std::string want = file.substr(0, cut) + file.substr(dot);
    if (want == file || want.size() < 12 || !std::isdigit(static_cast<unsigned char>(want[want.size() - 5]))) return 0;
    const std::uint32_t group = ps2::ld32(entry + 0x18);
    for (int k = -24; k <= 24; ++k) {
        const std::uint32_t e = entry + static_cast<std::uint32_t>(k * 0x20);
        if (k == 0 || !ram(e) || !ram(ps2::ld32(e)) || ps2::ld32(e + 0x18) != group) continue;
        if (entry_file(e) == want) return e;
    }
    return 0;
}

std::string page_title(std::uint32_t entry) {
    if (!ram(entry)) return {};
    const std::uint32_t rec = ps2::ld32(entry + 8);
    if (!ram(rec)) return {};
    const std::uint32_t text = ps2::ld32(rec + 4);
    if (!ram(text)) return {};
    std::string t;
    for (std::uint32_t k = 0; k < 48; ++k) {
        const char ch = static_cast<char>(ps2::ld8(text + k));
        if (!ch) break;
        if (!std::isprint(static_cast<unsigned char>(ch))) return {};
        t += ch;
    }
    return t;
}

// the floor's name as the game shows it on the map screen: the entry's +8 is a text record (+4 the text)

// the hero on the page (false when the atlas has no page now)
bool hero_on_page(std::uint32_t rec, float &x, float &y, float &fx, float &fy) {
    if (!ram(rec)) return false;
    const float l0 = f32(rec), l1 = f32(rec + 4);
    if (!(l0 > 0.001f) || !(l1 > 0.001f) || l1 / l0 > 100.0f) return false;
    const float scale = l1 / l0, ox = f32(rec + 8), oz = f32(rec + 0x10), px = f32(rec + 0x14), py = f32(rec + 0x18);
    const std::uint32_t idx = ps2::ld32(0x48F3E4u);
    if (idx >= 235) return false;
    const std::uint32_t hero = ps2::ld32(0x5EAC80u + 4 * idx);
    if (!ram(hero)) return false;
    const float wx = f32(hero + 0x40), wz = f32(hero + 0x48);
    if (!std::isfinite(wx) || !std::isfinite(wz)) return false;
    x = (wx - ox) * scale + px;
    y = py - (wz - oz) * scale;
    fx = f32(hero + 0x30), fy = -f32(hero + 0x38);   // the facing row of his matrix, on the page (y down)
    return std::isfinite(x) && std::isfinite(y);
}

// one sprite onto the page: the texture's (u0, v0)..(u1, v1) centred at (x, y), scaled, turned (degrees), tinted (0x80 = 1)
void put_sprite(std::vector<std::uint32_t> &page, const Tex &t, int u0, int v0, int u1, int v1, float x, float y, float sx, float sy,
                float degrees, const std::uint8_t tint[4]) {
    const float w = (u1 - u0) * sx, h = (v1 - v0) * sy;
    // (v0.10.29: the numbers come from the game's memory: a NaN or a huge one is left out, not drawn over the whole page)
    if (!(w > 0) || !(h > 0) || w > 4096 || h > 4096 || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(degrees) || !t.w || !t.h) return;
    const float c = std::cos(degrees * 0.0174533f), s = std::sin(degrees * 0.0174533f);
    const float r = std::hypot(w, h) * 0.5f + 1.0f;
    for (int py = std::max(0, static_cast<int>(y - r)); py < std::min(448, static_cast<int>(y + r) + 1); ++py)
        for (int px = std::max(0, static_cast<int>(x - r)); px < std::min(640, static_cast<int>(x + r) + 1); ++px) {
            // back into the sprite: turned by -angle, unscaled
            const float dx = px + 0.5f - x, dy = py + 0.5f - y;
            const float lx = dx * c + dy * s, ly = -dx * s + dy * c;
            const float u = u0 + (lx / w + 0.5f) * (u1 - u0), v = v0 + (ly / h + 0.5f) * (v1 - v0);
            if (u < u0 || v < v0 || u >= u1 || v >= v1) continue;
            const int iu = std::clamp(static_cast<int>(u), 0, t.w - 1), iv = std::clamp(static_cast<int>(v), 0, t.h - 1);
            const std::uint32_t src = t.px[static_cast<std::size_t>(iv) * t.w + iu];
            float a = (src >> 24) / 255.0f * std::min(1.0f, tint[3] / 128.0f);
            if (a <= 0.0f) continue;
            std::uint32_t &dst = page[static_cast<std::size_t>(py) * 640 + px];
            const float da = (dst >> 24) / 255.0f, oa = a + da * (1 - a);
            int out[3];
            for (int k = 0; k < 3; ++k) {
                const float sc = std::min(255.0f, ((src >> (8 * k)) & 0xFF) * tint[k] / 128.0f), dc = static_cast<float>((dst >> (8 * k)) & 0xFF);
                out[k] = static_cast<int>((sc * a + dc * da * (1 - a)) / std::max(oa, 1e-4f));
            }
            dst = out[0] | (out[1] << 8) | (out[2] << 16) | (static_cast<std::uint32_t>(std::clamp(oa, 0.0f, 1.0f) * 255.0f) << 24);
        }
}

// v0.10.65 (a recording: "it's showing on minimap a save point, but in this point of the map there still no way to access it"): the
// game marks a survival point (kind 4) from the story, long before the way there is open. The corner map shows one once the hero has
// been within twelve metres of it, and from then on (the marks' addresses, by page; keys.ini live_map_saves = all shows each as marked).
std::set<std::pair<std::uint32_t, std::uint32_t>> g_saves_met;
bool save_met(std::uint32_t rec, std::uint32_t m) { return g_keys.live_map_saves || g_all || g_saves_met.count({rec, m}) != 0; }
bool meet_saves(std::uint32_t rec, float x, float y) {   // true when there is a new one
    const std::uint32_t sprites = ps2::ld32(rec + 0x48), nspr = ps2::ld32(rec + 0x4C), marks = ps2::ld32(rec + 0x50), nmark = ps2::ld32(rec + 0x54);
    if (!ram(sprites) || !ram(marks) || nspr > 256 || nmark > 256) return false;
    const float metre = f32(rec + 4) / std::max(0.001f, f32(rec));
    bool any = false;
    for (std::uint32_t m = 0; m < nmark; ++m) {
        const std::uint32_t a = marks + 0x24 * m, sp = ps2::ld32(a + 4);
        if (ps2::ld8(a) != 4 || sp >= nspr || !flag(static_cast<std::int32_t>(ps2::ld32(a + 8)))) continue;
        const float dx = static_cast<float>(static_cast<std::int32_t>(ps2::ld32(sprites + 0x2C * sp + 4))) - x, dy = static_cast<float>(static_cast<std::int32_t>(ps2::ld32(sprites + 0x2C * sp + 8))) - y;
        if (std::hypot(dx, dy) <= 12.0f * metre) any = g_saves_met.insert({rec, m}).second || any;
    }
    return any;
}

// the page's drawing from its record: every sprite whose mark's first flag is set, in the record's order
void build(Page &p, std::uint32_t rec, std::uint64_t hash) {
    p.flags_hash = hash;
    p.drawn = 0;
    p.px.assign(640u * 448u, 0u);
    p.labels.clear();
    const std::uint32_t texs = ps2::ld32(rec + 0x40), ntex = ps2::ld32(rec + 0x44), sprites = ps2::ld32(rec + 0x48),
                        nspr = ps2::ld32(rec + 0x4C), marks = ps2::ld32(rec + 0x50), nmark = ps2::ld32(rec + 0x54);
    if (!ram(texs) || !ram(sprites) || !ram(marks) || ntex > 64 || nspr > 256 || nmark > 256) return;
    std::vector<char> shown(nspr, 0);
    static const bool log = std::getenv("PS2_LIVEMAP_LOG") != nullptr;
    if (log) std::fprintf(stderr, "[live map] build rec %08X: %u textures, %u sprites, %u marks\n", rec, ntex, nspr, nmark);
    for (std::uint32_t m = 0; m < nmark; ++m) {
        const std::uint32_t a = marks + 0x24 * m, s = ps2::ld32(a + 4);
        if (log) {
            std::fprintf(stderr, "[live map]   mark %u:", m);
            for (int k = 0; k < 9; ++k) std::fprintf(stderr, " %08X", ps2::ld32(a + 4 * k));
            std::fprintf(stderr, " flag %d\n", flag(static_cast<std::int32_t>(ps2::ld32(a + 8))) ? 1 : 0);
        }
        // v0.10.42 (reverse engineered, the map screen's draw at 0x220E58): only the marks of kinds 4, 5 and 6 (the points, the notes
        // and the labels) wait for their first flag; the others, kind 0 the floor's own drawing, are always drawn. The live map waited
        // for every mark's flag, so a floor whose drawing's flag was never set (the map screen shows it anyway) stayed an empty sheet:
        // a recording, "priority, fix minimap not showing textures, RE this"
        const std::uint32_t kind = ps2::ld8(a);
        // v0.10.44 (a recording: "map stamps on the minimap for some reason"): kind 0 is also the stamps: a spot with two or three
        // sprites at one place, one per state (ATL_01_99_00: sprites 4 to 12, three each at three places, their flags unset); they
        // wait for their flag like the points. A floor's piece has its place to itself and stays always drawn.
        bool stamp = false;
        if (kind == 0 && s < nspr)
            for (std::uint32_t o = 0; o < nspr && !stamp; ++o)
                stamp = o != s && ps2::ld32(sprites + 0x2C * o + 4) == ps2::ld32(sprites + 0x2C * s + 4) && ps2::ld32(sprites + 0x2C * o + 8) == ps2::ld32(sprites + 0x2C * s + 8);
        // v0.10.56 (a recording: "misplaced red barricades on the minimap for later state of the map"): kind 3, the barricades and
        // blocked ways (the icons 3, 4 and 5), waits for its flag too: ATL_01_01_01 has fifteen of them, one per story moment, and in
        // the recording only one's flag was set; all fifteen were drawn
        const bool gated = kind == 3 || kind == 4 || kind == 5 || kind == 6 || stamp;
        if (s < nspr && (g_all || !gated || flag(static_cast<std::int32_t>(ps2::ld32(a + 8)))) && (kind != 4 || save_met(rec, m))) {
            // v0.10.65 (asked: "a toggle enabled by default that hide the note texture on the minimap"): the strips of note paper at
            // the notes and points of interest (kinds 5 and 6) are left out; their names stay. Survival points and barricades keep theirs
            shown[s] = (kind == 5 || kind == 6) && !g_keys.live_map_notes ? 0 : 1;
            // v0.10.60 (a recording: "these little reminders on the map would be useful to appear on the minimap also with the text
            // they represent"): a point's mark (kinds 4 to 6) has its name at +0x14 (then its three descriptions, by state): the
            // map screen shows it when the point is picked ("Table 9", "Center Table"); "NULL" and empty ones have none. One label a
            // place: two marks of one point (its states) share the sprite and the name
            if (kind >= 4 && kind <= 6) {
                const std::uint32_t name = ps2::ld32(a + 0x14);
                std::string text;
                for (std::uint32_t k = 0; ram(name) && k < 40; ++k) {
                    const std::uint8_t ch = ps2::ld8(name + k);
                    if (!ch) break;
                    if (ch >= 32 && ch < 127) text += static_cast<char>(ch);
                }
                while (!text.empty() && text.back() == ' ') text.pop_back();
                const std::uint32_t sp = sprites + 0x2C * s;
                const float lx = static_cast<float>(static_cast<std::int32_t>(ps2::ld32(sp + 4))), ly = static_cast<float>(static_cast<std::int32_t>(ps2::ld32(sp + 8)));
                bool dup = text.empty() || text == "NULL";
                for (const auto &l : p.labels) dup = dup || (l.text == text && std::fabs(l.x - lx) < 2.0f && std::fabs(l.y - ly) < 2.0f);
                if (!dup) {
                    p.labels.push_back({lx, ly, text});
                    if (log) std::fprintf(stderr, "[live map]   label \"%s\" at %.0f, %.0f (mark %u)\n", text.c_str(), lx, ly, m);
                }
            }
        }
    }
    if (log)
        for (std::uint32_t k = 0; k < nspr; ++k) {
            std::fprintf(stderr, "[live map]   sprite %u:", k);
            for (int j = 0; j < 11; ++j) std::fprintf(stderr, " %08X", ps2::ld32(sprites + 0x2C * k + 4 * j));
            std::fprintf(stderr, "\n");
        }
    for (std::uint32_t k = 0; k < nspr; ++k) {
        if (!shown[k]) continue;
        const std::uint32_t a = sprites + 0x2C * k, id = ps2::ld32(a);
        const float x = static_cast<float>(static_cast<std::int32_t>(ps2::ld32(a + 4))), y = static_cast<float>(static_cast<std::int32_t>(ps2::ld32(a + 8)));
        const float deg = f32(a + 0x10), sx = f32(a + 0x14), sy = f32(a + 0x18);
        const std::uint8_t tint[4] = {static_cast<std::uint8_t>(ps2::ld32(a + 0x1C)), static_cast<std::uint8_t>(ps2::ld32(a + 0x20)),
                                      static_cast<std::uint8_t>(ps2::ld32(a + 0x24)), static_cast<std::uint8_t>(ps2::ld32(a + 0x28))};
        if (id >= 0x40) {
            const std::uint32_t e = texs + 16 * (id - 0x40);
            if (id - 0x40 >= ntex) continue;
            const int number = ps2::ld8(e) | (ps2::ld8(e + 1) << 8);
            const auto it = p.tex.find(number);
            if (log) {
                std::fprintf(stderr, "[live map]   sprite %u wants texture %d (entry %08X %08X %08X %08X); the archive has:", k, number, ps2::ld32(e), ps2::ld32(e + 4), ps2::ld32(e + 8), ps2::ld32(e + 12));
                for (const auto &t : p.tex) std::fprintf(stderr, " %d (%dx%d)", t.first, t.second.w, t.second.h);
                std::fprintf(stderr, "\n");
            }
            if (it == p.tex.end()) continue;
            const auto h16 = [](std::uint32_t q) { return static_cast<int>(ps2::ld8(q) | (ps2::ld8(q + 1) << 8)); };
            put_sprite(p.px, it->second, h16(e + 6), h16(e + 8), h16(e + 12), h16(e + 14), x, y, sx, sy, deg, tint);
            ++p.drawn;
        } else if (id < sizeof kIcons / sizeof kIcons[0]) {
            const Icon &ic = kIcons[id];
            if (const Tex *t = shared(ic.number)) put_sprite(p.px, *t, ic.u0, ic.v0, ic.u1, ic.v1, x, y, sx, sy, deg, tint);
        }
    }
}

// which marks are set now, as one number (the page is laid out again when it changes)
std::uint64_t marks_hash(std::uint32_t rec) {
    const std::uint32_t marks = ps2::ld32(rec + 0x50), nmark = ps2::ld32(rec + 0x54);
    if (!ram(marks) || nmark > 256) return 0;
    std::uint64_t h = (1469598103934665603ull ^ rec) + (g_all ? 0x9E3779B97F4A7C15ull : 0ull);
    for (std::uint32_t m = 0; m < nmark; ++m) h = (h ^ (flag(static_cast<std::int32_t>(ps2::ld32(marks + 0x24 * m + 8))) ? m + 1 : 0)) * 1099511628211ull;
    for (std::uint32_t m = 0; m < nmark; ++m) if (g_saves_met.count({rec, m})) h = (h ^ (0x5A00u + m)) * 1099511628211ull;   // v0.10.65
    h = (h ^ (g_keys.live_map_notes ? 0x5BFFu : 0x5BFEu)) * 1099511628211ull;
    h = (h ^ (g_keys.live_map_saves ? 0x5AFFu : 0x5AFEu)) * 1099511628211ull;
    h = (h ^ 0x0A42u) * 1099511628211ull;   // (v0.10.42: the pages built before the kind rule are built again)
    return h;
}

// v0.10.74 (asked: "minimap should alter if the textures are JP"): while the Japanese textures are on, the Japanese disc's own sheet, where its
// writing differs (prompts/jp_maps, made with the disc by tools/rd_jp_overrides.py; the same pictures by number and size)
bool japanese_sheet(const std::string &file, std::vector<std::uint8_t> &out) {
    const std::size_t cut = file.find_last_of("\\/");
    const std::string name = upper(cut == std::string::npos ? file : file.substr(cut + 1));
    std::FILE *f = ps2::os::open(ps2::quick_folder("prompts") + "/jp_maps/" + name, "rb");
    if (!f) return false;
    out.clear();
    char part[16384];
    for (std::size_t n; (n = std::fread(part, 1, sizeof part, f)) > 0 && out.size() < (4u << 20);) out.insert(out.end(), part, part + n);
    std::fclose(f);
    return true;
}
Page &page(const std::string &file) {
    Page &p = g_pages[file];
    const int japanese = ps2::jp_textures() ? 1 : 0;
    if (!p.loaded || p.japanese != japanese) {
        p.loaded = true, p.japanese = japanese, p.flags_hash = ~0ull;   // (drawn again)
        std::vector<std::uint8_t> b;
        if (japanese && japanese_sheet(file, b)) {
            std::map<int, Tex> got;
            if (archive(b, got) && !got.empty()) p.tex = std::move(got), std::fprintf(stderr, "[live map] %s: the Japanese sheet\n", file.c_str());
            else b.clear();
        } else {
            b.clear();
        }
        if (b.empty() && read_root_file(file, b)) archive(b, p.tex);
        std::fprintf(stderr, "[live map] %s: %zu textures from the disc\n", file.c_str(), p.tex.size());
    }
    return p;
}

// v0.10.29 (docs/UI.md "The game's font"): the title in the game's own font. Raw Danger writes its texts from a 4-bit sheet at block
// 0x370F (buffer width 8: 512 texels), 16 x 16 cells of 24 pixels in ASCII order, with the 16 colours at block 0x390F; the engine keeps
// those uploads as they pass (PS2_KEEP_UPLOADS, gs.cpp keep). Each letter is as wide as its ink, plus two pixels (the map screen's spacing).
Tex g_title_tex;
std::string g_title_tex_for;
bool game_font(const std::string &text, Tex &out) {
    std::uint32_t psm = 0, w = 0, h = 0, ppsm = 0, pw = 0, ph = 0;
    std::vector<std::uint32_t> sheet, pal;
    // v0.10.57 (a note: "fix possible corruption with the map name"): the last uploads at those blocks are not always the font (the
    // game moves its texts' sheet, a TV report's pictures land there): a sheet is taken only when it reads as the font (the space's
    // cell empty, the capitals' cells inked and wider than the full stop's), and the last one that did is kept for later
    static std::vector<std::uint32_t> good_sheet, good_pal;
    static std::uint32_t good_w = 0, good_pw = 0;
    const bool got = ps2::kept_upload(0x370Fu, 8, psm, w, h, sheet) && psm == 0x14 && w >= 384 && h >= 384 &&
                     ps2::kept_upload(0x390Fu, 1, ppsm, pw, ph, pal) && ppsm == 0 && pw >= 8 && ph >= 2;
    const auto reads_as_font = [&] {
        const auto ink = [&](int ch) {
            int left = 24, right = -1;
            for (int y = 0; y < 24; ++y)
                for (int x = 0; x < 24; ++x) {
                    const std::uint32_t i = sheet[static_cast<std::size_t>((ch / 16) * 24 + y) * w + (ch % 16) * 24 + x] & 15u;
                    if ((pal[static_cast<std::size_t>(i / 8) * pw + i % 8] >> 24) > 40) left = std::min(left, x), right = std::max(right, x);
                }
            return right < 0 ? 0 : right - left + 1;
        };
        if (ink(' ') != 0 || ink('.') == 0) return false;
        for (const char ch : {'A', 'E', 'M', 'W', 'a', 'o', '0', '7'})
            if (ink(ch) < 4 || ink(ch) <= ink('.')) return false;
        return true;
    };
    // v0.10.65 (a recording: "minimap text corruption", after a jump to another map): eight good letters do not make a whole font. The
    // letters' cells (the ASCII rows) as one number: once two sheets seen at different times had the same, only that one is taken
    static std::map<std::uint64_t, int> seen_fonts;
    static std::uint64_t good_print = 0, last_print = 0;
    std::uint64_t print = 1469598103934665603ull;
    if (got)
        for (int ch = 33; ch < 127; ++ch)
            for (int y = 0; y < 24; ++y)
                for (int x = 0; x < 24; ++x) print = (print ^ (sheet[static_cast<std::size_t>((ch / 16) * 24 + y) * w + (ch % 16) * 24 + x] & 15u)) * 1099511628211ull;
    if (static const bool log = std::getenv("PS2_LIVEMAP_LOG") != nullptr; log && got && print != last_print) std::fprintf(stderr, "[live map] font sheet %016llx (%ux%u)\n", static_cast<unsigned long long>(print), w, h);
    last_print = print;
    if (got && reads_as_font() && (good_sheet.empty() || ++seen_fonts[print] > seen_fonts[good_print] || print == good_print)) {
        good_sheet = sheet, good_pal = pal, good_w = w, good_pw = pw, good_print = print;
        ++seen_fonts[print];
    } else {
        if (good_sheet.empty()) return false;
        if (got) {
            static bool told = false;
            if (!told) told = true, std::fprintf(stderr, "[live map] the game's font blocks hold something else now: the floor's name from the last font seen\n");
        }
        sheet = good_sheet, pal = good_pal, w = good_w, pw = good_pw;
    }
    std::uint32_t colours[16];
    for (int i = 0; i < 16; ++i) {
        const std::uint32_t c = pal[static_cast<std::size_t>(i / 8) * pw + i % 8];
        colours[i] = (c & 0x00FFFFFFu) | (static_cast<std::uint32_t>(std::min(255u, (c >> 24) * 2)) << 24);
    }
    const auto at = [&](int x, int y) { return colours[sheet[static_cast<std::size_t>(y) * w + x] & 15u]; };
    struct Glyph { int cx, cy, left, width; };
    std::vector<Glyph> glyphs;
    int total = 0;
    for (const unsigned char ch : text) {
        if (ch < 32 || ch > 126) continue;
        const int cx = (ch % 16) * 24, cy = (ch / 16) * 24;
        int left = 24, right = -1;
        for (int x = 0; x < 24; ++x)
            for (int y = 0; y < 24; ++y)
                if ((at(cx + x, cy + y) >> 24) > 40) left = std::min(left, x), right = std::max(right, x);
        const Glyph g = right < 0 ? Glyph{cx, cy, 0, 8} : Glyph{cx, cy, left, right - left + 1};
        glyphs.push_back(g);
        total += g.width + 2;
    }
    if (glyphs.empty() || total <= 0) return false;
    out.w = total, out.h = 24;
    out.px.assign(static_cast<std::size_t>(total) * 24, 0u);
    int pen = 0;
    for (const Glyph &g : glyphs) {
        for (int y = 0; y < 24; ++y)
            for (int x = 0; x < g.width; ++x) {
                const std::uint32_t c = at(g.cx + g.left + x, g.cy + y);
                if (c >> 24) out.px[static_cast<std::size_t>(y) * total + pen + x] = c;
            }
        pen += g.width + 2;
    }
    return true;
}

// how much is drawn on the page round that point (a third of the small map's width)
int ink_round(const Page &p, float x, float y, int kFar = 56) {
    if (p.px.size() < 640u * 448u) return 0;
    int n = 0;
    for (int dy = -kFar; dy <= kFar; dy += 1)
        for (int dx = -kFar; dx <= kFar; dx += 1) {
            const int px = static_cast<int>(x) + dx, py = static_cast<int>(y) + dy;
            if (px < 0 || py < 0 || px >= 640 || py >= 448 || dx * dx + dy * dy > kFar * kFar) continue;
            if ((p.px[static_cast<std::size_t>(py) * 640u + static_cast<std::size_t>(px)] >> 24) > 60u) ++n;
        }
    return n > 24 ? n : 0;
}
int g_label_metres = 0;   // v0.10.64: the names' distance the map was last painted with
bool showing() { return g_showing; }

// a message window is up (the conversation's or a notice): the window at 0x629740, +0x18 its state
bool message_up() { return ps2::ld32(0x629740u + 0x18) != 0; }

// once per game frame while playing: true when the corner map must be painted again
bool frame() {
    const std::uint64_t now = ps2::frames_run();
    if (now == g_frame) return false;
    g_frame = now;
    const std::uint32_t scene = ps2::ld32(0x48F488u);
    const bool on = g_keys.live_map > 0 && scene == 21;
    float x = 0, y = 0, fx = 0, fy = 0;
    std::uint32_t entry = ps2::ld32(0x67C294u), rec = ps2::ld32(0x67C298u);
    if (static const bool log = std::getenv("PS2_LIVEMAP_LOG") != nullptr; log) {
        static std::uint32_t last_entry = 0, last_scene = 0;
        if (entry != last_entry || scene != last_scene)
            std::fprintf(stderr, "[live map] frame %llu scene %u: the game's page %s, entry %08X %08X %08X %08X %08X %08X %08X %08X\n", static_cast<unsigned long long>(ps2::frame_count()), scene, entry_file(entry).c_str(),
                         ps2::ld32(entry), ps2::ld32(entry + 4), ps2::ld32(entry + 8), ps2::ld32(entry + 12), ps2::ld32(entry + 16), ps2::ld32(entry + 20), ps2::ld32(entry + 24), ps2::ld32(entry + 28));
        last_entry = entry, last_scene = scene;
    }
    std::string file = on ? entry_file(entry) : std::string();
    if (!on || file.empty() || !ram(rec) || !hero_on_page(rec, x, y, fx, fy)) {
        const bool was = g_showing;
        g_showing = false, g_fade = 0, g_fade_shown = -1;
        return was;
    }
    // v0.10.35: the game's current page (0x67C294) can be another floor's or the area's after a jump (map select, a scripted move):
    // a recording on Del Ray Platform kept the station area's page, the hero far below its drawing, the live map an empty sheet.
    // When he is off the page, a page of the same group that has him on it is taken.
    if (x < -8.0f || x > 648.0f || y < -8.0f || y > 456.0f) {
        const std::uint32_t group = ps2::ld32(entry + 0x18);
        std::uint32_t best = 0;
        int best_score = -1;
        float bx = 0, by = 0, bfx = 0, bfy = 0;
        for (int k = -32; k <= 32; ++k) {
            const std::uint32_t e = entry + static_cast<std::uint32_t>(k * 0x20);
            if (k == 0 || !ram(e) || !ram(ps2::ld32(e)) || ps2::ld32(e + 0x18) != group || entry_file(e).empty()) continue;
            float ex = 0, ey = 0, efx = 0, efy = 0;
            const bool on_it = hero_on_page(ps2::ld32(e), ex, ey, efx, efy);
            if (static const bool log = std::getenv("PS2_LIVEMAP_LOG") != nullptr; log) {
                static std::set<std::uint32_t> seen;
                if (seen.insert(e).second) {
                    const std::uint32_t r = ps2::ld32(e);
                    const std::uint32_t idx = ps2::ld32(0x48F3E4u), hero = idx < 235 ? ps2::ld32(0x5EAC80u + 4 * idx) : 0;
                    std::fprintf(stderr, "[live map]   page %s (%s): hero at %.0f, %.0f; rec", entry_file(e).c_str(), page_title(e).c_str(), ex, ey);
                    for (int q = 0; q < 16; ++q) std::fprintf(stderr, " %g", f32(r + 4 * q));
                    std::fprintf(stderr, "; entry");
                    for (int q = 0; q < 8; ++q) std::fprintf(stderr, " %08X", ps2::ld32(e + 4 * q));
                    std::fprintf(stderr, "; hero y %g; flag(+0x14) %d\n", ram(hero) ? f32(hero + 0x44) : 0.0f, flag(static_cast<std::int32_t>(ps2::ld32(e + 0x14))) ? 1 : 0);
                }
            }
            if (!on_it || ex < 0 || ex > 640 || ey < 0 || ey > 448) continue;
            // the best: a floor of the game's page (its name with _1F, _2F...) whose flag (+0x14, set for the floors he has been on;
            // the recording's Del Ray Platform had it, the station's other floor not), then any floor of it, then any flagged page
            const std::string stem = file.substr(0, file.rfind('.')), name = entry_file(e);
            const int score = (name.rfind(stem + "_", 0) == 0 ? 2 : 0) + (flag(static_cast<std::int32_t>(ps2::ld32(e + 0x14))) ? 1 : 0);
            if (!best || score > best_score) best = e, best_score = score, bx = ex, by = ey, bfx = efx, bfy = efy;
        }
        if (best) {
            static std::string told;
            if (entry_file(best) != told) told = entry_file(best), std::fprintf(stderr, "[live map] he is off the game's page %s: %s has him\n", file.c_str(), told.c_str());
            entry = best, rec = ps2::ld32(best), file = entry_file(best), x = bx, y = by, fx = bfx, fy = bfy;
        }
    }
    meet_saves(rec, x, y);
    Page *pp = &page(file);
    std::uint64_t hash = marks_hash(rec);
    bool rebuilt = hash != pp->flags_hash;
    if (rebuilt) build(*pp, rec, hash);
    // v0.10.29: a floor not uncovered yet (blank): the area's page, as the game's map screen shows it
    if (pp->drawn == 0) {
        const std::uint32_t area = area_entry(entry);
        float ax = 0, ay = 0, afx = 0, afy = 0;
        if (area && hero_on_page(ps2::ld32(area), ax, ay, afx, afy)) {
            entry = area, rec = ps2::ld32(area), file = entry_file(area), x = ax, y = ay, fx = afx, fy = afy;
            meet_saves(rec, x, y);
            pp = &page(file);
            hash = marks_hash(rec);
            const bool again = hash != pp->flags_hash;
            if (again) build(*pp, rec, hash);
            rebuilt = rebuilt || again;
        }
    }
    // v0.10.74 (recordings: "more minimap without art"): the game's page can have him on its sheet and far from anything drawn there (in the street with
    // the platform's page, Downtown Station B2, still the game's): a page of the same place that is drawn round him is shown instead, and
    // stays until the game turns to another page or there is nothing round him on it either
    {
        static std::uint32_t for_entry = 0, instead = 0;
        static float tried_x = -1e9f, tried_y = -1e9f;
        static std::uint64_t tried_at = 0;
        const auto take = [&](std::uint32_t e) {
            float ex = 0, ey = 0, efx = 0, efy = 0;
            if (!hero_on_page(ps2::ld32(e), ex, ey, efx, efy)) return;
            entry = e, rec = ps2::ld32(e), file = entry_file(e), x = ex, y = ey, fx = efx, fy = efy;
            pp = &page(file);
            if (const std::uint64_t h = marks_hash(rec); h != pp->flags_hash) build(*pp, rec, h), rebuilt = true;
            meet_saves(rec, x, y);
        };
        const std::uint32_t games = entry;
        if (games != for_entry) for_entry = games, instead = 0, tried_x = -1e9f;
        if (instead) take(instead);
        if ((std::hypot(x - tried_x, y - tried_y) > 6.0f || rebuilt) && now >= tried_at + 20) {
            tried_x = x, tried_y = y, tried_at = now;
            // (a basement's page, _B1 or _B2, while he is at the street's height or over it, y 0 and less: closer by is enough)
            const std::uint32_t who = ps2::ld32(0x48F3E4u), hero = who < 235 ? ps2::ld32(0x5EAC80u + 4 * who) : 0u;
            const int around = file.find("_B", file.size() - std::min<std::size_t>(file.size(), 7)) != std::string::npos && ram(hero) && f32(hero + 0x44) < 1.5f ? 26 : 56;
            if (ink_round(*pp, x, y, around) == 0) {
                const std::uint32_t group = ps2::ld32(games + 0x18);
                const std::string place = entry_file(games).substr(0, 19);   // ("AREA02\\ATL_02_04_00": a group has other maps' pages too)
                std::uint32_t best = 0;
                int most = 0;
                for (int k = -32; k <= 32; ++k) {
                    const std::uint32_t e = games + static_cast<std::uint32_t>(k * 0x20);
                    float ex = 0, ey = 0, efx = 0, efy = 0;
                    if (!ram(e) || !ram(ps2::ld32(e)) || ps2::ld32(e + 0x18) != group || entry_file(e).substr(0, 19) != place || !hero_on_page(ps2::ld32(e), ex, ey, efx, efy)) continue;
                    if (ex < 0 || ex > 640 || ey < 0 || ey > 448) continue;
                    Page &q = page(entry_file(e));
                    if (const std::uint64_t h = marks_hash(ps2::ld32(e)); h != q.flags_hash) build(q, ps2::ld32(e), h);
                    if (const int ink = ink_round(q, ex, ey, around); ink > most) best = e, most = ink;
                }
                if (best && best != entry) {
                    std::fprintf(stderr, "[live map] nothing is drawn round him on %s: %s is\n", file.c_str(), entry_file(best).c_str());
                    instead = best == games ? 0 : best;
                    take(best);
                }
            }
        }
    }
    Page &p = *pp;
    static int log_count = 0;
    if (static const bool log = std::getenv("PS2_LIVEMAP_LOG") != nullptr; log && ++log_count % 120 == 1)
        std::fprintf(stderr, "[live map] %s: hero on the page at %.1f, %.1f (%u drawn)\n", file.c_str(), x, y, p.drawn);
    // the drawing turns so that where the hero faces is up (keys.ini live_map_turn), following him smoothly
    const float face = std::atan2(fx, -fy);
    const float target = g_keys.live_map_turn ? face : 0.0f;
    float diff = std::remainder(target - g_angle, 6.2831853f);
    g_angle = std::remainder(g_angle + std::clamp(diff * 0.25f, -0.12f, 0.12f), 6.2831853f);
    if (std::fabs(diff) < 0.002f) g_angle = target;
    // dynamic: active while he moves or turns, on a new floor or a new mark, and 4 s after; out while a message is up
    if (std::hypot(x - g_still_x, y - g_still_y) > 0.6f || std::fabs(std::remainder(face - g_still_face, 6.2831853f)) > 0.15f || file != g_key ||
        rebuilt) {
        g_active_until = now + static_cast<std::uint64_t>(std::clamp(g_keys.live_map_after, 1, 60)) * 60u, g_still_x = x, g_still_y = y, g_still_face = face;
    }
    // v0.10.29: left out while a scene plays (live_map_cutscenes = off) or while he drives (live_map_car = off)
    const bool kept_out = (!g_keys.live_map_events && dynhud::scene_playing()) || (!g_keys.live_map_car && dynhud::driving());
    const bool want = !kept_out && (g_keys.live_map_show == 0 || now < g_active_until);
    const float fade_target = message_up() ? 0.0f : want ? 1.0f : 0.0f;
    // (v0.10.59, high frame rates: the steps are per 60th of a second, not per pass of the window's loop, which runs as often as it
    // presents: at 144 or uncapped the map came and went more than twice as fast)
    static Uint32 fade_at = SDL_GetTicks();
    const Uint32 fade_now = SDL_GetTicks();
    const float k60 = std::clamp(static_cast<float>(fade_now - fade_at) * 0.06f, 0.0f, 6.0f);
    fade_at = fade_now;
    g_fade = fade_target > g_fade ? std::min(fade_target, g_fade + 0.12f * k60) : std::max(fade_target, g_fade - 0.03f * k60);
    const bool visible = g_fade > 0.01f;
    const bool changed = g_showing != visible || file != g_key || std::fabs(x - g_last_x) > 0.25f || std::fabs(y - g_last_y) > 0.25f || rebuilt ||
                         std::fabs(std::remainder(g_angle - g_view.angle, 6.2831853f)) > 0.01f ||
                         std::fabs(std::remainder(face - g_view.face, 6.2831853f)) > 0.03f || std::fabs(g_fade - g_fade_shown) > 0.02f ||
                         quickmenu::Menu::live_map_settling() || g_view.label_size != g_keys.live_map_label_size || g_view.label_colour != g_keys.live_map_label_colour ||
                         g_view.label_style != g_keys.live_map_label_style || g_label_metres != g_keys.live_map_label_range || (g_view.labels != nullptr) != (g_keys.live_map_labels != 0) || g_view.hide_paper != !g_keys.live_map_paper ||
                         g_view.size != g_keys.live_map || g_view.zoom != g_keys.live_map_zoom || g_view.corner != g_keys.live_map_corner ||
                         g_view.opacity != static_cast<int>(g_keys.live_map_opacity * g_fade) || g_view.title.empty() == (g_keys.live_map_name && !g_title.empty());   // (v0.10.57: the opacity and the name's bar changed while it stood still)
    g_showing = visible;
    const lens_rain::UiFeel feel = lens_rain::ui_feel();   // v0.10.68: the weather on the sheet, in steps of a fortieth
    const auto step40 = [](float v) { return std::round(v * 40.0f) / 40.0f; };
    static ui_water::Sheet water;   // v0.10.69: the water that lives on the sheet
    const bool weather = step40(feel.wet) != g_view.wet || step40(feel.snow) != g_view.snow || step40(feel.was) != g_view.was || step40(feel.grime) != g_view.grime || feel.pattern != g_view.pattern ||
                         (g_keys.live_map_paper && ui_water::serial() != water.serial);
    if (!changed && !(visible && weather)) return false;
    // (every second 60th of a second: v0.10.59, by the clock, not every second pass of the loop)
    static Uint32 painted_at = 0;
    if (visible && (fade_now - painted_at < 33 || ++g_paint_wait < 2) && file == g_key && !rebuilt && std::fabs(g_fade - g_fade_shown) < 0.2f) return false;
    painted_at = fade_now;
    g_paint_wait = 0;
    g_label_metres = g_keys.live_map_label_range;
    g_key = file, g_last_x = x, g_last_y = y, g_fade_shown = g_fade;
    g_view.wet = step40(feel.wet), g_view.snow = step40(feel.snow), g_view.was = step40(feel.was), g_view.grime = step40(feel.grime);
    if (ui_water::serial() != water.serial) ui_water::sheet(water);
    g_view.water = &water, g_view.pattern = feel.pattern;
    g_view.art = &p.px;
    g_view.labels = g_keys.live_map_labels ? &p.labels : nullptr;
    g_view.hide_paper = !g_keys.live_map_paper, g_view.dots = !g_keys.live_map_notes;
    g_view.label_size = g_keys.live_map_label_size, g_view.label_colour = g_keys.live_map_label_colour, g_view.label_style = g_keys.live_map_label_style;
    g_view.label_range = static_cast<float>(g_keys.live_map_label_range) * f32(rec + 4) / std::max(0.001f, f32(rec));   // (page units a metre: hero_on_page)
    const Tex *sheet = shared(13004);
    g_view.paper = sheet ? &sheet->px : nullptr, g_view.paper_w = sheet ? sheet->w : 0, g_view.paper_h = sheet ? sheet->h : 0;
    g_view.ring = shared(13100), g_view.arrow = shared(13101), g_view.bar = shared(13301), g_view.compass = shared(13306);
    g_view.hero_x = x, g_view.hero_y = y, g_view.angle = g_angle, g_view.face = face;
    g_view.size = g_keys.live_map, g_view.zoom = g_keys.live_map_zoom, g_view.corner = g_keys.live_map_corner;
    g_view.opacity = static_cast<int>(g_keys.live_map_opacity * g_fade);
    if (file != g_view_key) g_view_key = file, g_title = page_title(entry);
    g_view.title = g_keys.live_map_name ? g_title : std::string();   // (v0.10.57: Settings: the bar with the floor's name left out)
    static std::uint64_t font_tried = 0;
    // (until the game has uploaded its font, the window's own; asked again once a second)
    if (g_title != g_title_tex_for || (g_title_tex.px.empty() && now >= font_tried + 60)) {
        font_tried = now, g_title_tex_for = g_title, g_title_tex = Tex{};
        if (!g_title.empty()) game_font(g_title, g_title_tex);
    }
    g_view.title_art = g_title_tex.px.empty() ? nullptr : &g_title_tex;
    return true;
}

}  // namespace livemap

// rawdanger-recomp (v0.10.29, docs/UI.md "The HUD"): the dynamic HUD. While playing, the game's HUD (the clothes' state and the compass,
// gs.cpp hudfade) is shown while the hero moves or turns, while his clothes are wet or his body temperature is below its most, and for
// four seconds after; then it fades out, and it stays out while a message window is up. keys.ini hud = moving (default) / always.
namespace dynhud {
std::uint64_t g_frame = 0, g_active_until = 0;
float g_x = 0, g_z = 0, g_face = 0, g_fade = 1, g_sent = -1;
bool g_needed = false;   // something the HUD tells is not as it should be (wet, cold, hurt): it stays
// v0.10.29: what the game is doing, for the HUD's and the live map's options: the last frame the game drew its own HUD (none for a
// while while playing: a scene plays, the game has put its HUD away), and whether he drives (the camera's mode 17, *(0x48F4E0)+0x3EC)
std::uint64_t g_hud_seen = 0;
bool scene_playing() { return ps2::ld32(0x48F488u) == 21 && g_frame > g_hud_seen + 20; }
// v0.10.37: a scene by its cinema bars (drawn in the last second, even when hidden): for noclip and F1, which must not take a
// faded or switched-off HUD (or a run without the HUD's textures known) for a scene
bool scene_playing_bars() { return ps2::ld32(0x48F488u) == 21 && ps2::ms_since_cinema_bars() < 1000; }
bool driving() {
    const std::uint32_t cam = ps2::ld32(0x48F4E0u);
    return livemap::ram(cam) && ps2::ld32(cam + 0x3ECu) == 17u;
}
void frame() {
    const std::uint64_t now = ps2::frames_run();
    if (now == g_frame) return;
    g_frame = now;
    if (ps2::hud_draws_take() > 0) g_hud_seen = now;
    float target = 1.0f;
    const std::uint32_t idx = ps2::ld32(0x48F3E4u);
    const std::uint32_t hero = idx < 235 ? ps2::ld32(0x5EAC80u + 4 * idx) : 0u;
    const int mode = std::clamp(g_keys.hud_show, 0, 3);   // 0 always, 1 moving, 2 needed, 3 off
    const std::uint64_t stay = static_cast<std::uint64_t>(std::clamp(g_keys.hud_after, 1, 60)) * 60u;
    const bool playing = mode != 0 && ps2::ld32(0x48F488u) == 21;
    if (playing && livemap::ram(hero)) {
        const float x = livemap::f32(hero + 0x40), z = livemap::f32(hero + 0x48);
        const float face = std::atan2(livemap::f32(hero + 0x30), livemap::f32(hero + 0x38));
        const float warm = livemap::f32(hero + 0x370), most = livemap::f32(hero + 0x374);
        const float health = livemap::f32(hero + 0x368);
        g_needed = ps2::hero_wetness() > 0.5f || (most > 0 && warm < most) || (std::isfinite(health) && health > 0.0f && health < 99.5f);
        const float moved = std::hypot(x - g_x, z - g_z), turned = std::fabs(std::remainder(face - g_face, 6.2831853f));
        const bool wake = mode == 1 ? (!std::isfinite(x) || !std::isfinite(z) || moved > 2.0f || turned > 0.15f || g_needed) : mode == 2 ? g_needed : false;
        if (wake) {
            if (now >= g_active_until)
                std::fprintf(stderr, "[hud] shown: %s (moved %.1f, turned %.2f)\n", g_needed ? "wet, cold or hurt" : moved > 2.0f ? "he moves" : "he turns", moved, turned);
            g_active_until = now + stay, g_x = x, g_z = z, g_face = face;
        }
        target = mode == 3 || livemap::message_up() ? 0.0f : now < g_active_until ? 1.0f : 0.0f;
        static bool told_out = false;
        if (now >= g_active_until && !told_out && mode != 3) std::fprintf(stderr, "[hud] fades: %s\n", mode == 2 ? "nothing needs it" : "he stands still, dry and warm");
        told_out = now >= g_active_until;
    }
    if (!playing) g_fade = 1.0f;   // the map screen, the menus, another scene: as the game draws it, at once
    else {   // (v0.10.59: per 60th of a second, whatever the frame rate; the window's loop runs once a present)
        static Uint32 at = SDL_GetTicks();
        const Uint32 now = SDL_GetTicks();
        const float k60 = std::clamp(static_cast<float>(now - at) * 0.06f, 0.0f, 6.0f);
        at = now;
        g_fade = target > g_fade ? std::min(target, g_fade + 0.12f * k60) : std::max(target, g_fade - 0.03f * k60);
    }
    if (std::fabs(g_fade - g_sent) > 0.005f) ps2::set_hud_fade(g_fade), g_sent = g_fade;
}
}  // namespace dynhud
std::uint64_t g_script_extra = 0;  // the pad script's clock goes on while the menu is open (the game's frames stand still)

void refresh_title() {
    std::string title = g_speed_title;
    if (!g_notice_text.empty()) title = g_notice_text + "   |   " + title;
    if (!g_game_title.empty()) title = g_game_title + "   |   " + title;
    SDL_SetWindowTitle(g_window, title.c_str());
}

bool create_renderer() {
    g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_ACCELERATED);
    if (!g_renderer) g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
    if (!g_renderer) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    return true;
}

#ifdef __APPLE__
void destroy_metal_view() {
    if (!g_metal_view) return;
    SDL_Metal_DestroyView(g_metal_view);
    g_metal_view = nullptr;
}
#endif

bool attach_gpu() {
    if (std::getenv("PS2_SDL_RENDERER")) return false;
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(g_window, &info)) return false;
    ps2::WindowTarget target;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(g_window, &w, &h);
    target.width = static_cast<std::uint32_t>(w);
    target.height = static_cast<std::uint32_t>(h);
    switch (info.subsystem) {
#if defined(__APPLE__) && defined(SDL_VIDEO_DRIVER_COCOA)
    case SDL_SYSWM_COCOA:
        g_metal_view = SDL_Metal_CreateView(g_window);
        if (!g_metal_view) return false;
        target.kind = ps2::WindowTarget::Metal;
        target.surface = SDL_Metal_GetLayer(g_metal_view);
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_X11)
    case SDL_SYSWM_X11:
        target.kind = ps2::WindowTarget::X11;
        target.display = info.info.x11.display;
        target.window = static_cast<std::uint64_t>(info.info.x11.window);
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WAYLAND)
    case SDL_SYSWM_WAYLAND:
        target.kind = ps2::WindowTarget::Wayland;
        target.display = info.info.wl.display;
        target.surface = info.info.wl.surface;
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WINDOWS)
    case SDL_SYSWM_WINDOWS:
        target.kind = ps2::WindowTarget::Win32;
        target.display = info.info.win.hinstance;
        target.surface = info.info.win.window;
        break;
#endif
    default: return false;
    }
    const bool attached = ps2::attach_window(target);
#ifdef __APPLE__
    if (!attached) destroy_metal_view();
#endif
    return attached;
}

// A controller's stick, stretched from the pad's round gate to the console's square one (host/stick_map.hpp). An axis the keyboard
// or the mouse already pushed (not 0x80) is left alone; the keyboard's own diagonal is shorter on purpose (push_stick).
void stick(SDL_GameController *pad, SDL_GameControllerAxis ax, SDL_GameControllerAxis ay, std::uint8_t &x, std::uint8_t &y) {
    std::uint8_t px, py;
    stick_map::to_bytes(SDL_GameControllerGetAxis(pad, ax), SDL_GameControllerGetAxis(pad, ay), px, py);
    if (x == 0x80) x = px;
    if (y == 0x80) y = py;
}

void rumble(int port) {
    static double last_strong[4] = {};
    static bool last_weak[4] = {};
    static Uint32 sent[4] = {};
    SDL_GameController *pad = g_pads[port];
    if (!pad) return;
    const std::uint16_t motors = ps2::pad_rumble(port);
    const double strong = (motors >> 8) < 16 ? 0.0 : std::sqrt((motors >> 8) / 255.0);
    const bool weak = motors & 1u;
    const Uint32 now = SDL_GetTicks();
    if (std::fabs(strong - last_strong[port]) <= 0.08 && weak == last_weak[port] && (!(strong > 0.0 || weak) || now - sent[port] < 100)) return;
    if (g_pad_log && (strong != last_strong[port] || weak != last_weak[port]))
        std::fprintf(stderr, "[pad] frame %llu port %d rumble: large motor %u, small motor %s\n", static_cast<unsigned long long>(ps2::frames_run()), port + 1,
                     motors >> 8, weak ? "on" : "off");
    last_strong[port] = strong;
    last_weak[port] = weak;
    sent[port] = now;
    SDL_GameControllerRumble(pad, static_cast<Uint16>(strong * 65535.0), weak ? 0xFFFF : 0, strong > 0.0 || weak ? 200 : 0);
}

const char *pad_kind(SDL_GameController *pad) {
    switch (SDL_GameControllerGetType(pad)) {
    case SDL_CONTROLLER_TYPE_XBOX360: return "Xbox 360";
    case SDL_CONTROLLER_TYPE_XBOXONE: return "Xbox One/Series";
    case SDL_CONTROLLER_TYPE_PS3: return "DualShock 3";
    case SDL_CONTROLLER_TYPE_PS4: return "DualShock 4";
    case SDL_CONTROLLER_TYPE_PS5: return "DualSense";
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: return "Switch Pro";
    case SDL_CONTROLLER_TYPE_VIRTUAL: return "virtual";
    default: return "generic";
    }
}

const char *or_unknown(const char *name) { return name ? name : "a controller"; }

// rawdanger-recomp v0.10.28: controller rebinding (keys.ini controller, the keys page). A pad button's bit from keymap's Action, and
// whether the first controller is a PlayStation one (its buttons are named Cross, L1, ... on the keys page)
std::uint16_t pad_mask(int action) {
    switch (action) {
    case keymap::DpadUp: return kUp;
    case keymap::DpadDown: return kDown;
    case keymap::DpadLeft: return kLeft;
    case keymap::DpadRight: return kRight;
    case keymap::Cross: return kCross;
    case keymap::Circle: return kCircle;
    case keymap::Square: return kSquare;
    case keymap::Triangle: return kTriangle;
    case keymap::L1: return kL1;
    case keymap::R1: return kR1;
    case keymap::L2: return kL2;
    case keymap::R2: return kR2;
    case keymap::L3: return kL3;
    case keymap::R3: return kR3;
    case keymap::Start: return kStart;
    case keymap::Select: return kSelect;
    default: return 0;
    }
}
bool pad_is_playstation() {
    for (SDL_GameController *pad : g_pads)
        if (pad) {
            const SDL_GameControllerType t = SDL_GameControllerGetType(pad);
            return t == SDL_CONTROLLER_TYPE_PS3 || t == SDL_CONTROLLER_TYPE_PS4 || t == SDL_CONTROLLER_TYPE_PS5;
        }
    return false;
}

struct ControllerDevice {
    int device_index = -1;
    SDL_JoystickID instance_id = -1;
    std::string guid;
    std::string name;
};

std::vector<ControllerDevice> g_controllers;

bool pad_no_hardware() {
    static const bool no_hardware = [] {
        const std::string value = ps2::os::env("PS2_PAD_NO_HARDWARE");
        return !value.empty() && value != "0";
    }();
    return no_hardware;
}

std::string joystick_guid_string(int device_index) {
    char buf[64] = {};
    SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(device_index), buf, sizeof buf);
    return std::string(buf);
}

void refresh_controllers() {
    g_controllers.clear();
    const bool no_hw = pad_no_hardware();
    const int n = SDL_NumJoysticks();
    for (int i = 0; i < n; ++i) {
        if (!SDL_IsGameController(i)) continue;
        if (no_hw && !SDL_JoystickIsVirtual(i)) continue;
        g_controllers.push_back(ControllerDevice{
            i,
            SDL_JoystickGetDeviceInstanceID(i),
            joystick_guid_string(i),
            or_unknown(SDL_GameControllerNameForIndex(i)),
        });
    }
}

int active_port1_controller_index() {
    if (!g_pads[0]) return -1;
    const SDL_JoystickID id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[0]));
    for (int i = 0; i < static_cast<int>(g_controllers.size()); ++i)
        if (g_controllers[i].instance_id == id) return i;
    return -1;
}

std::string controller_selector_label() {
    refresh_controllers();
    if (g_controllers.empty()) return "None detected";
    const int idx = active_port1_controller_index();
    const int shown = idx >= 0 ? idx : 0;
    return g_controllers[shown].name + " (" + std::to_string(shown + 1) + "/" + std::to_string(g_controllers.size()) + ")";
}

void rewrite_keys_file(const std::function<std::string(const std::string &)> &change, const char *what);

// Bind g_controllers[controller_idx] to Port 1 (g_pads[0]) without disturbing g_pads[1..3].
void bind_port1_controller(int controller_idx, bool persist) {
    if (controller_idx < 0 || controller_idx >= static_cast<int>(g_controllers.size())) return;
    const ControllerDevice &dev = g_controllers[controller_idx];
    const SDL_JoystickID cur_id = g_pads[0] ? SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[0])) : -1;
    if (cur_id != dev.instance_id) {
        int other_port = -1;
        for (int p = 1; p < ps2::pad_count(); ++p) {
            if (g_pads[p] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[p])) == dev.instance_id) {
                other_port = p;
                break;
            }
        }
        if (other_port > 0) {
            std::swap(g_pads[0], g_pads[other_port]);
            std::fprintf(stderr, "[pad] %s switched to port 1 (swapped with port %d)\n", dev.name.c_str(), other_port + 1);
        } else {
            if (g_pads[0]) {
                SDL_GameControllerClose(g_pads[0]);
                g_pads[0] = nullptr;
            }
            g_pads[0] = SDL_GameControllerOpen(dev.device_index);
            if (g_pads[0])
                std::fprintf(stderr, "[pad] %s (%s) selected for port 1\n", or_unknown(SDL_GameControllerName(g_pads[0])), pad_kind(g_pads[0]));
            else
                std::fprintf(stderr, "[pad] cannot open controller %d: %s\n", dev.device_index, SDL_GetError());
        }
    }
    g_keys.controller_port1_guid = dev.guid;
    g_keys.controller_port1_name = dev.name;
    if (persist) {
        rewrite_keys_file(
            [](const std::string &t) { return keymap::with_controller_port1(t, g_keys.controller_port1_guid, g_keys.controller_port1_name); },
            "controller");
    }
}

void match_port1_controller() {
    refresh_controllers();
    if (g_controllers.empty()) return;
    if (!g_keys.controller_port1_guid.empty()) {
        if (g_pads[0]) {
            const SDL_JoystickID cur_id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[0]));
            for (const auto &dev : g_controllers) {
                if (dev.instance_id == cur_id && dev.guid == g_keys.controller_port1_guid) return;
            }
        }
        for (int i = 0; i < static_cast<int>(g_controllers.size()); ++i) {
            if (g_controllers[i].guid == g_keys.controller_port1_guid) {
                bind_port1_controller(i, false);
                return;
            }
        }
    }
    if (!g_pads[0]) {
        for (int i = 0; i < static_cast<int>(g_controllers.size()); ++i) {
            bool in_other = false;
            for (int p = 1; p < ps2::pad_count(); ++p)
                if (g_pads[p] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[p])) == g_controllers[i].instance_id)
                    in_other = true;
            if (!in_other) {
                bind_port1_controller(i, false);
                return;
            }
        }
    }
}

void cycle_controller_port1(int step) {
    refresh_controllers();
    if (g_controllers.empty()) return;
    const int n = static_cast<int>(g_controllers.size());
    const int cur = active_port1_controller_index();
    const int next = cur < 0 ? 0 : (cur + step % n + n) % n;
    bind_port1_controller(next, true);
}

// a new controller takes the first free port, the second one plugs in player 2; with a multitap there are four
void open_pad(int device) {
    // The pad test (host/pad_test.cpp) plugs virtual controllers in and expects them in the first ports: with PS2_PAD_NO_HARDWARE=1
    // a real controller that is plugged in stays out, so it cannot take a port from the test's own pads.
    if (pad_no_hardware() && !SDL_JoystickIsVirtual(device)) return;
    const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device);
    for (SDL_GameController *pad : g_pads)
        if (pad && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) == id) return;
    for (int port = 0; port < ps2::pad_count(); ++port)
        if (!g_pads[port]) {
            g_pads[port] = SDL_GameControllerOpen(device);
            if (g_pads[port]) std::fprintf(stderr, "[pad] %s (%s) in port %d\n", or_unknown(SDL_GameControllerName(g_pads[port])), pad_kind(g_pads[port]), port + 1);
            else std::fprintf(stderr, "[pad] cannot open controller %d: %s\n", device, SDL_GetError());
            return;
        }
    std::fprintf(stderr, "[pad] %s is not used: %s have a controller\n", or_unknown(SDL_GameControllerNameForIndex(device)),
                 ps2::pad_count() == 4 ? "the four ports" : "both ports");
}

void close_pad(SDL_JoystickID id) {
    for (int port = 0; port < ps2::pad_count(); ++port) {
        SDL_GameController *&pad = g_pads[port];
        if (!pad || SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) != id) continue;
        std::fprintf(stderr, "[pad] %s unplugged from port %d\n", or_unknown(SDL_GameControllerName(pad)), port + 1);
        SDL_GameControllerClose(pad);
        pad = nullptr;
    }
}

// --- PS2_PAD_SCRIPT: virtual controllers, to test without hardware ---
//
// PS2_PAD_SCRIPT=<file> plugs in virtual game controllers (SDL's virtual joysticks, which go through the same game controller
// code as a real pad) and plays a sequence on them, one step per line, at a video frame of the game:
//   <frame> plug <n>                          plugs in virtual controller n (0 to 3)
//   <frame> unplug <n>                        pulls it out again
//   <frame> button <n> <name> <frames>        holds a button: a b x y back guide start leftstick rightstick leftshoulder
//                                             rightshoulder dpup dpdown dpleft dpright
//   <frame> axis <n> <name> <value> <frames>  holds a stick or a trigger: leftx lefty rightx righty from -32768 to 32767 (0 is
//                                             the middle, negative is left or up), lefttrigger righttrigger from 0 to 32767
// Lines starting with # are comments. Controller input then counts while the window is in the background too, so a test
// does not depend on which window has the focus.
struct Step {
    enum Kind { kPlug, kUnplug, kButton, kAxis };
    std::uint64_t frame = 0, frames = 0;
    Kind kind = kPlug;
    int pad = 0, control = 0, value = 0;
};

struct Hold {
    std::uint64_t until = 0;
    int pad = 0, control = 0;
    bool axis = false;
};

struct VirtualPad {
    SDL_Joystick *joystick = nullptr;
    Uint16 low = 0, high = 0;
};

std::vector<Step> g_script;
std::size_t g_next_step = 0;
std::vector<Hold> g_holds;
VirtualPad g_virtual[4];

int SDLCALL virtual_rumble(void *user, Uint16 low, Uint16 high) {
    const int n = static_cast<int>(reinterpret_cast<std::intptr_t>(user));
    VirtualPad &v = g_virtual[n];
    if (low != v.low || high != v.high)
        std::fprintf(stderr, "[pad] frame %llu virtual controller %d rumbles: low %u high %u\n", static_cast<unsigned long long>(ps2::frames_run()), n, low, high);
    v.low = low;
    v.high = high;
    return 0;
}

Sint16 raw_axis(int control, int value) {
    // the game controller layer maps a trigger's whole joystick range onto 0..32767, so a trigger at rest is the joystick minimum
    if (control == SDL_CONTROLLER_AXIS_TRIGGERLEFT || control == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)
        return static_cast<Sint16>(std::clamp(value * 2 - 32768, -32768, 32767));
    return static_cast<Sint16>(std::clamp(value, -32768, 32767));
}

void load_pad_script(const std::string &path) {
    std::FILE *f = ps2::os::open(path, "r");
    if (!f) {
        std::fprintf(stderr, "[pad] cannot read %s\n", path.c_str());
        return;
    }
    char line[256];
    int number = 0;
    while (std::fgets(line, sizeof line, f)) {
        ++number;
        char what[32] = {}, name[32] = {};
        unsigned long long frame = 0, frames = 0;
        int pad = 0, value = 0;
        if (line[0] == '#') continue;
        const int fields = std::sscanf(line, "%llu %31s %d %31s", &frame, what, &pad, name);
        if (fields <= 0) continue;
        Step step;
        step.frame = frame;
        step.pad = pad;
        const std::string w = what;
        bool ok = fields >= 3 && pad >= 0 && pad < 4;
        if (ok && (w == "plug" || w == "unplug")) step.kind = w == "plug" ? Step::kPlug : Step::kUnplug;
        else if (ok && w == "button" && std::sscanf(line, "%*u %*s %*d %*s %llu", &frames) == 1) {
            step.kind = Step::kButton;
            step.control = SDL_GameControllerGetButtonFromString(name);
            ok = step.control != SDL_CONTROLLER_BUTTON_INVALID;
        } else if (ok && w == "axis" && std::sscanf(line, "%*u %*s %*d %*s %d %llu", &value, &frames) == 2) {
            step.kind = Step::kAxis;
            step.control = SDL_GameControllerGetAxisFromString(name);
            step.value = value;
            ok = step.control != SDL_CONTROLLER_AXIS_INVALID;
        } else ok = false;
        if (!ok) {
            std::fprintf(stderr, "[pad] %s line %d is not a step: %s", path.c_str(), number, line);
            continue;
        }
        step.frames = frames;
        g_script.push_back(step);
    }
    std::fclose(f);
    std::stable_sort(g_script.begin(), g_script.end(), [](const Step &a, const Step &b) { return a.frame < b.frame; });
    std::fprintf(stderr, "[pad] playing %zu steps from %s on virtual controllers\n", g_script.size(), path.c_str());
}

void plug_virtual(int n, bool on) {
    VirtualPad &v = g_virtual[n];
    if (on == (v.joystick != nullptr)) return;
    if (!on) {
        const SDL_JoystickID id = SDL_JoystickInstanceID(v.joystick);
        SDL_JoystickClose(v.joystick);
        v.joystick = nullptr;
        for (int i = 0; i < SDL_NumJoysticks(); ++i)
            if (SDL_JoystickGetDeviceInstanceID(i) == id) {
                SDL_JoystickDetachVirtual(i);
                break;
            }
        return;
    }
    static const char *const kNames[4] = {"ps2run virtual controller 0", "ps2run virtual controller 1", "ps2run virtual controller 2",
                                          "ps2run virtual controller 3"};
    SDL_VirtualJoystickDesc desc;
    SDL_zero(desc);
    desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
    desc.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
    desc.naxes = SDL_CONTROLLER_AXIS_MAX;
    desc.nbuttons = SDL_CONTROLLER_BUTTON_DPAD_RIGHT + 1;
    desc.name = kNames[n];
    desc.userdata = reinterpret_cast<void *>(static_cast<std::intptr_t>(n));
    desc.Rumble = virtual_rumble;
    const int device = SDL_JoystickAttachVirtualEx(&desc);
    v.joystick = device >= 0 ? SDL_JoystickOpen(device) : nullptr;
    if (!v.joystick) {
        std::fprintf(stderr, "[pad] cannot attach virtual controller %d: %s\n", n, SDL_GetError());
        return;
    }
    SDL_JoystickSetVirtualAxis(v.joystick, SDL_CONTROLLER_AXIS_TRIGGERLEFT, SDL_JOYSTICK_AXIS_MIN);
    SDL_JoystickSetVirtualAxis(v.joystick, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, SDL_JOYSTICK_AXIS_MIN);
}

// runs before SDL reads its events, which apply the values set here (and bring the plug and unplug events)
void play_pad_script() {
    static Uint32 last_ticks = SDL_GetTicks(), menu_ms = 0;
    const Uint32 ticks = SDL_GetTicks();
    if (g_menu.is_open()) {
        menu_ms += ticks - last_ticks;
        g_script_extra += menu_ms / 17;  // about one frame of the script per 1/60 s while the game waits
        menu_ms %= 17;
    }
    last_ticks = ticks;
    const std::uint64_t now = ps2::frames_run() + g_script_extra;
    for (auto h = g_holds.begin(); h != g_holds.end();) {
        if (now < h->until) {
            ++h;
            continue;
        }
        if (SDL_Joystick *j = g_virtual[h->pad].joystick) {
            if (h->axis) SDL_JoystickSetVirtualAxis(j, h->control, raw_axis(h->control, 0));
            else SDL_JoystickSetVirtualButton(j, h->control, SDL_RELEASED);
        }
        h = g_holds.erase(h);
    }
    for (; g_next_step < g_script.size() && g_script[g_next_step].frame <= now; ++g_next_step) {
        const Step &s = g_script[g_next_step];
        if (s.kind == Step::kPlug || s.kind == Step::kUnplug) {
            plug_virtual(s.pad, s.kind == Step::kPlug);
            continue;
        }
        SDL_Joystick *j = g_virtual[s.pad].joystick;
        if (!j) {
            std::fprintf(stderr, "[pad] frame %llu: virtual controller %d is not plugged in\n", static_cast<unsigned long long>(now), s.pad);
            continue;
        }
        if (s.kind == Step::kAxis) SDL_JoystickSetVirtualAxis(j, s.control, raw_axis(s.control, s.value));
        else SDL_JoystickSetVirtualButton(j, s.control, SDL_PRESSED);
        g_holds.push_back(Hold{now + s.frames, s.pad, s.control, s.kind == Step::kAxis});
    }
}

// --- the key file and the key card ---

bool mouse_look_on();
void window_pixels(int &w, int &h);   // below
bool options_list_up();   // v0.10.57: the game's Options list is up with the PC rows (nopt)
std::uint16_t g_click_press = 0;   // v0.10.57: buttons a click on a game menu presses (the Options list's rows), for 100 ms
Uint32 g_click_press_at = 0;
bool g_pause_click = false;   // v0.10.33: a left click came while the game's pause box was open (poll_port takes it)
void apply_mouse_mode() {
    // a mouse that pushes a stick needs the pointer locked in the window, else it runs into the window's edge
    const bool want = g_window && (g_keys.mouse_stick != 0 || mouse_look_on()) && !g_menu.is_open() && !native_pause() && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS);
    if ((SDL_GetRelativeMouseMode() == SDL_TRUE) != want) SDL_SetRelativeMouseMode(want ? SDL_TRUE : SDL_FALSE);
    g_mouse_sum_x = g_mouse_sum_y = 0;
    g_mouse_vx = g_mouse_vy = 0.0;
}

void remember_keys_time() {
    std::error_code error;
    const auto t = std::filesystem::last_write_time(ps2::os::path(g_keys_path), error);
    if (!error) g_keys_time = t;
}

// v0.10.64: keys.ini written on a thread of its own. The recordings of December 30 have 18 saves of the live map's settings that failed
// ("the file is used by another process"), each after 20 tries 50 ms apart on the window's thread, which draws the game: the game stood
// still for a second each time (1 picture a second in a slow report) and the setting was gone at the next start. Changes made one after
// another become one write; a file that stays held is written in place (its own contents, no rename), and tried again later if that
// fails too. The changes themselves are in g_keys at once, as before.
namespace keys_writer {
struct State {
    std::mutex mutex;
    std::condition_variable cv;
    std::string text, what;      // the newest whole file, and what changed last
    bool dirty = false, busy = false, started = false;
    std::atomic<bool> saved{false};   // a write ended: the window's thread takes the file's new time (its own write is no change to read back)
};
State &state() {
    static State *s = new State;   // (never freed: the thread is detached)
    return *s;
}
bool write_in_place(const std::string &text) {
    std::FILE *f = ps2::os::open(g_keys_path, "r+b");
    if (!f) return false;
    const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size() && std::fflush(f) == 0;
    bool cut = false;
#ifdef _WIN32
    cut = _chsize(_fileno(f), static_cast<long>(text.size())) == 0;
#else
    cut = ftruncate(fileno(f), static_cast<off_t>(text.size())) == 0;
#endif
    return std::fclose(f) == 0 && ok && cut;
}
void loop() {
    State &s = state();
    std::unique_lock<std::mutex> lock(s.mutex);
    for (;;) {
        s.cv.wait(lock, [&] { return s.dirty; });
        s.cv.wait_for(lock, std::chrono::milliseconds(150), [] { return false; });   // (a value held down: its steps are one write)
        const std::string text = s.text, what = s.what;
        s.dirty = false, s.busy = true;
        lock.unlock();
        std::string why;
        bool ok = ps2::os::replace_file(g_keys_path, text.data(), text.size(), &why);
        if (!ok && write_in_place(text)) {
            ok = true;
            std::fprintf(stderr, "[keys] keys.ini is held by another program (%s): written in place\n", why.c_str());
        }
        lock.lock();
        s.busy = false;
        if (ok) s.saved = true;
        else if (!s.dirty) {
            static int told = 0;
            if (told++ < 5) std::fprintf(stderr, "[keys] cannot write %s (%s): the %s is kept in the game and written again in 2 s\n", g_keys_path.c_str(), why.c_str(), what.c_str());
            s.cv.wait_for(lock, std::chrono::seconds(2), [&] { return s.dirty; });
            s.dirty = true;   // (the newest text)
        }
        s.cv.notify_all();
    }
}
void put(std::string text, const char *what) {
    State &s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.text = std::move(text), s.what = what, s.dirty = true;
    if (!s.started) {
        s.started = true;
        std::thread(loop).detach();
        ps2::os::at_exit([] {   // the last change is on the disk before the program ends (3 s at most)
            State &e = state();
            std::unique_lock<std::mutex> hold(e.mutex);
            e.cv.notify_all();
            e.cv.wait_for(hold, std::chrono::seconds(3), [&] { return !e.dirty && !e.busy; });
        });
    }
    s.cv.notify_all();
}
// a text not on the disk yet (then it, not the file, is what the next change starts from)
bool waiting(std::string &text) {
    State &s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.dirty && !s.busy) return false;
    text = s.text;
    return true;
}
// the window's thread, before it looks for a change made by hand: true while a write of its own is on its way
bool settle() {
    State &s = state();
    std::lock_guard<std::mutex> lock(s.mutex);   // (v0.10.65: taken first: a write that ended in between was read back as a change made by hand)
    if (s.saved.exchange(false)) remember_keys_time();
    return s.dirty || s.busy;
}
}  // namespace keys_writer

void sound_settings_changed();

// Reads keys.ini; writes it with the defaults when it is missing. A line that cannot be read is logged and ignored.
// v0.10.42 (asked: "a low res mode in the debug section to test things quick without frame drop"): Settings > Debug "Low
// resolution for quick tests" (keys.ini low_res). On: the inner resolution 1x from the next start (the 'scale' line is kept as it
// is, so turning it off gives the chosen one back) and, at once, the heavy work off: the ambient occlusion, the picture's effects
// (bloom, depth of field, motion blur, colour grade, contact shadows, the hero's shadow) and frame generation. Off: those as keys.ini has them.
void low_res_effects(bool on) {
    ps2::set_ambient_occlusion(on ? 0 : g_keys.ambient_occlusion);
    if (!std::getenv("PS2_POST"))
        for (int k = 0; k < 6; ++k) ps2::set_post_effect(k, on ? 0 : g_keys.post[k]);
    if (ps2::os::env("PS2_FRAME_GEN").empty()) ps2::set_frame_generation(on ? 0 : g_keys.frame_generation);
}
void apply_drips() { ps2::set_water_drips(g_keys.water_drips, g_keys.drip_tune[0], g_keys.drip_tune[1], g_keys.drip_tune[2], g_keys.drip_tune[3]); }   // v0.10.71
void load_keys() {
    std::string text;
    bool have = false;
    if (std::FILE *f = ps2::os::open(g_keys_path, "rb")) {
        char buffer[4096];
        std::size_t n;
        while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) text.append(buffer, n);
        std::fclose(f);
        have = true;
        // rawdanger-recomp v0.10.28: the old default Roll keys (Left Ctrl, Mouse X1) tipped the camera up: written out of the file once
        if (const std::string fixed = keymap::with_new_defaults(keymap::without_old_roll(text)); fixed != text) {
            if (std::FILE *out = ps2::os::open(g_keys_path, "wb")) {
                std::fwrite(fixed.data(), 1, fixed.size(), out);
                std::fclose(out);
                std::fprintf(stderr, "[keys] %s: the old default keys took the new ones (keys_version = 4)\n", g_keys_path.c_str());
            }
            text = fixed;
        }
    } else if (std::FILE *out = ps2::os::open(g_keys_path, "w")) {
        const std::string defaults = keymap::default_file_text();
        std::fwrite(defaults.data(), 1, defaults.size(), out);
        std::fclose(out);
        std::fprintf(stderr, "[keys] wrote %s with the default keys\n", g_keys_path.c_str());
    } else {
        std::fprintf(stderr, "[keys] cannot write %s: the default keys are used and cannot be changed\n", g_keys_path.c_str());
    }
    keymap::Config config = keymap::defaults();
    std::vector<std::string> problems;
    if (have) keymap::parse(text, config, problems);
    // The app may write its choice of the renderer before the game's first start: then the file becomes the full one with that choice.
    if (have && text.starts_with(keymap::kAppMark)) {
        if (std::FILE *out = ps2::os::open(g_keys_path, "w")) {
            const std::string full = keymap::with_renderer(keymap::default_file_text(), config.renderer == 1);
            std::fwrite(full.data(), 1, full.size(), out);
            std::fclose(out);
        }
    }
    for (const std::string &p : problems) std::fprintf(stderr, "[keys] %s, %s\n", g_keys_path.c_str(), p.c_str());
    g_keys = config;
    ps2::set_record_pictures(g_keys.record_pictures != 0);   // v0.10.28 (keys.ini record_pictures)
#ifdef PS2_GPU
    ps2::set_texture_packs(g_keys.texture_packs != 0);       // v0.10.28 (keys.ini texture_packs)
#endif
    {
        static bool font_tried = false;
        if (!font_tried) {
            font_tried = true;
            if (const char *font = std::getenv("PS2_MENU_FONT"); font && *font)
                std::fprintf(stderr, "[menu] the game's font for the Options look: %s\n", quickmenu::load_game_font(font) ? font : "not readable, the menu's own letters");
        }
        // rawdanger-recomp: the menu's look: keys.ini, else the game's own Options screen (v0.8.0; needs the game's font), else the
        // launcher's skin (PS2_MENU_SKIN=japanese) or the game's language
        int skin = g_keys.menu_skin;
        if (skin >= 2 && !quickmenu::game_font_loaded()) skin = -1;
        if (skin < 0 && quickmenu::game_font_loaded()) skin = 3;   // v0.10.35: the pause box's look (was the Options screen's)
        if (skin < 0) {
            const char *want = std::getenv("PS2_MENU_SKIN");
            const char *lang = std::getenv("PS2_LANGUAGE");
            skin = (want && (std::string(want) == "japanese" || std::string(want) == "1")) || (!want && lang && std::string(lang) == "Japanese") ? 1 : 0;
        }
        quickmenu::set_skin(skin);
        g_skin_chosen = skin;
        ps2::set_reverb(g_keys.reverb != 0);
        ps2::set_sound_quality(g_keys.sound_quality);   // v0.10.29
        space_sound::set_mode(g_keys.sound_space);        // v0.10.35
        if (g_keys.smaa >= 1 && g_keys.smaa <= 5) ps2::set_smaa_quality(g_keys.smaa == 5 ? 8u : static_cast<unsigned>(g_keys.smaa));
        if (static const bool forced = std::getenv("PS2_TAA") != nullptr; !forced) ps2::set_temporal_aa(g_keys.smaa == 7);   // v0.10.73
        send_key_prompts();
    }
    ps2::set_bar_opacity(static_cast<unsigned>(std::clamp(g_keys.black_bars, 0, 100)));
    quickmenu::set_popup_size(g_keys.popup_size);
    quickmenu::set_menu_size(g_keys.menu_size);   // v0.10.69
    apply_drips();
    ps2::set_lamp_shadows(g_keys.lamp_shadows != 0), lens_rain::set_dirt(g_keys.map_dirt);   // v0.10.72
    if (g_keys.filter_pass >= 0) ps2::set_game_filter_pass(g_keys.filter_pass);
    ps2::set_ambient_occlusion(g_keys.ambient_occlusion);
    if (!std::getenv("PS2_POST"))
        for (int k = 0; k < 6; ++k) ps2::set_post_effect(k, g_keys.post[k]);   // v0.10.36
    if (g_keys.low_res) low_res_effects(true);   // v0.10.42
    g_master_volume = std::clamp(g_keys.master_volume, 0, 100);
    lens_rain::set_level(g_keys.lens_rain), lens_rain::set_size(g_keys.lens_size), lens_rain::set_splashes(g_keys.lens_splash != 0), lens_rain::set_ui_weather(g_keys.ui_weather != 0);
    g_overscan = std::clamp(g_keys.overscan, 0, kOverscanCount - 1);
    ps2::set_rim_light(g_keys.rim_light);     // v0.10.29
    ps2::set_wet_sheen(g_keys.wet_sheen);     // v0.10.29
    ps2::set_car_windows(g_keys.car_windows != 0);   // v0.10.74
    ps2::set_crowd_cards(g_keys.crowd_cards); // v0.10.62
    ps2::set_hand_light(g_keys.hand_light);   // v0.10.63
    ps2::set_fog(g_keys.fog);                 // v0.10.29
    ps2::set_hud_aspect(g_keys.hud_shape);    // v0.10.29
    // v0.10.29: the tile helper thread, read once at the first drawing (after this); the environment (switches.txt) counts first
    if (!g_tile_thread_started) {
        if (const std::string set = ps2::os::env("PS2_TILE_THREAD"); !set.empty()) g_tile_thread_started = set == "0" ? "off (PS2_TILE_THREAD)" : "on (PS2_TILE_THREAD)";
        else if (g_keys.tile_thread) {
            ps2::os::set_env("PS2_TILE_THREAD", g_keys.tile_thread == 1 ? "1" : "0");
            g_tile_thread_started = g_keys.tile_thread == 1 ? "on" : "off";
        } else g_tile_thread_started = "auto";
    }
    if (static bool submit_set = false; !submit_set) {   // v0.10.64: as the tile helper above
        submit_set = true;
        if (g_keys.submit_thread && ps2::os::env("PS2_GPU_SUBMIT_THREAD").empty()) ps2::os::set_env("PS2_GPU_SUBMIT_THREAD", g_keys.submit_thread == 1 ? "1" : "0");
    }
    ps2::set_char_light(g_keys.char_light);   // v0.10.29   // v0.10.29: kept in keys.ini (the merge left it for one run)
    ps2::set_deinterlace_mode(config.deinterlace);
    if (!g_look_forced && config.look >= 0) g_look = config.look;
    g_keys.look = g_look;
    apply_video_options();
    remember_keys_time();
    std::fprintf(stderr, "[keys] %s: %s%zu problem%s; mouse stick %s\n", g_keys_path.c_str(), have ? "read, " : "defaults, ", problems.size(),
                 problems.size() == 1 ? "" : "s", g_keys.mouse_stick == 0 ? "off" : g_keys.mouse_stick == 1 ? "left" : "right");
    apply_mouse_mode();
    sound_settings_changed();
}

// when the window gets the focus back, and when the key card opens: pick up changes the player made to keys.ini
void reload_keys_if_changed() {
    if (keys_writer::settle()) return;   // v0.10.64: our own write is on its way, not a change made by hand
    if (g_keys_path.empty()) return;
    std::error_code error;
    const auto t = std::filesystem::last_write_time(ps2::os::path(g_keys_path), error);
    if (error || t != g_keys_time) load_keys();  // missing: written again with the defaults
}

#ifdef _WIN32
void edit_keys_file() {
    const std::wstring path = ps2::os::path(g_keys_path).wstring();
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}
#endif

// F1 (or the help key, H by default): the key card. A message box of the system. The buttons are the quick save and the quick load,
// for laptops where F5 and F8 need the Fn key.
//
// Windows and macOS: the box blocks the window thread while it is open (Windows keeps answering the window's messages inside the box;
// the game holds: the picture stands, the sound goes quiet, and it goes on where it was when the box closes).
//
// Everywhere else (Linux, the BSDs): the box runs on a thread of its own and the game keeps running behind it. SDL's box there is a
// separate program (zenity) or a window of the compositor, and the window thread must never wait for it: a box that is hidden by the
// compositor, opened on another workspace, or simply not noticed stopped the whole game for as long as it stood (the window thread
// answers the compositor, draws the pictures and takes the emulation's frames; GTA III froze 14 s that way on 2026-10-29,
// docs/linux.md "The window freeze"). The answer is taken in poll(), on the window thread.
#if !defined(_WIN32) && !defined(__APPLE__)
#define PS2_KEY_CARD_ON_A_THREAD 1
#endif

enum KeyCardChoice { kCardClose, kCardSave, kCardLoad, kCardEdit };

struct KeyCard {
    std::string text;
    std::atomic<int> state{0};  // 0 no box, 1 the box is open (its thread is in SDL_ShowMessageBox), 2 closed, the answer waits in poll()
    std::atomic<int> chosen{kCardClose};
    std::atomic<bool> failed{false};
    ps2::hitch::Clock::time_point opened{};
};
// never destroyed: a box that is still open when the program ends must not meet a destroyed object
KeyCard &g_card = *new KeyCard;
Uint32 g_focus_gained_ticks = 0;  // when the window last got the keyboard focus, for the log line when the card opens

void close_menu_if_open(const char *why);

// what happens after the box: the cursor back, the mouse mode again, the button that was chosen
void key_card_answer(int chosen) {
    SDL_ShowCursor(g_menu.is_open() ? SDL_ENABLE : SDL_DISABLE);
    apply_mouse_mode();
    if (chosen == kCardSave || chosen == kCardLoad) {
        close_menu_if_open("a button of the key card");  // the card was opened from the menu, which still holds the game
        g_note_wanted = true;
        ps2::quick_request(chosen == kCardSave ? ps2::QuickKey::save : ps2::QuickKey::load);
    }
#ifdef _WIN32
    else if (chosen == kCardEdit) edit_keys_file();
#endif
}

// the window thread, once per pass of poll(): the box on its thread has closed
void take_key_card_answer() {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.state.load(std::memory_order_acquire) != 2) return;
    const double seconds = ps2::hitch::ms_since(g_card.opened) / 1000.0;
    if (!g_card.failed.load()) std::fprintf(stderr, "[keys] the key card was closed after %.1f s (the game ran on behind it)\n", seconds);
    const int chosen = g_card.chosen.load();
    g_card.state.store(0, std::memory_order_release);
    key_card_answer(chosen);
#endif
}

// why: the name of the key that opened it, for the log (how a card opens that nobody meant to open is the question this answers)
void show_key_card(const char *why) {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.state.load(std::memory_order_acquire) != 0) return;  // one box at a time
#endif
    reload_keys_if_changed();
    g_card.text = keymap::card_text(g_keys);
    if (!g_keys_path.empty())
        g_card.text += "\nTo change keys: \"Change keys\" in the quick menu, or edit this file (the game reads it again when you come back):\n" + g_keys_path + "\n";
    if (g_notice_text == kStartNotice) {
        g_notice_text.clear();
        refresh_title();
    }
    const Uint32 since_focus = SDL_GetTicks() - g_focus_gained_ticks;
    std::fprintf(stderr, "[keys] the key card opens (%s; the window got the keyboard focus %s)\n", why,
                 g_focus_gained_ticks && since_focus < 3000 ? (std::to_string(since_focus) + " ms before").c_str() : "more than 3 s before or never");
    SDL_SetRelativeMouseMode(SDL_FALSE);  // the box needs the pointer
    SDL_ShowCursor(SDL_ENABLE);
    g_card.opened = ps2::hitch::Clock::now();
#ifdef PS2_KEY_CARD_ON_A_THREAD
    g_card.failed.store(false);
    g_card.chosen.store(kCardClose);
    g_card.state.store(1, std::memory_order_release);
    std::thread([] {
        SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, "Close"},
            {0, kCardSave, "Quick save (F5)"},
            {0, kCardLoad, "Quick load (F8)"},
        };
        SDL_MessageBoxData box{};
        box.flags = SDL_MESSAGEBOX_INFORMATION;
        box.window = nullptr;  // the box is not tied to the game window, whose thread is not the one that waits for it
        box.title = "Keys (F1)";
        box.message = g_card.text.c_str();
        box.numbuttons = static_cast<int>(std::size(buttons));
        box.buttons = buttons;
        int chosen = kCardClose;
        if (SDL_ShowMessageBox(&box, &chosen) != 0) {
            std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
            g_card.failed.store(true);
            chosen = kCardClose;
        }
        g_card.chosen.store(chosen);
        g_card.state.store(2, std::memory_order_release);
    }).detach();
#else
    SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, "Close"},
        {0, kCardSave, "Quick save (F5)"},
        {0, kCardLoad, "Quick load (F8)"},
#ifdef _WIN32
        {0, kCardEdit, "Edit keys.ini"},
#endif
    };
    SDL_MessageBoxData box{};
    box.flags = SDL_MESSAGEBOX_INFORMATION;
    box.window = g_window;
    box.title = "Keys (F1)";
    box.message = g_card.text.c_str();
    box.numbuttons = static_cast<int>(std::size(buttons));
    box.buttons = buttons;
    int chosen = kCardClose;
    if (SDL_ShowMessageBox(&box, &chosen) != 0) {
        std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
        chosen = kCardClose;
    }
    key_card_answer(chosen);
#endif
}

// A stick pushed by keys: all the way in a direction; two keys make a diagonal that is as far from the middle as a straight push
// (not 1.4 times as far, which the game would take as a push past the stick's circle).
// rawdanger-recomp: walk speed for the walk keys, set with the mouse wheel when the wheel is not given to a button (keys.ini)
// rawdanger-recomp: the walk keys' pace (the mouse wheel): the game has two, walking (the stick past its dead zone, however far)
// and running (Cross held with the stick); v0.8.0's five pushes of the stick all walked the same, so since v0.8.4 the wheel
// switches between the two: down walks, up runs (the walk keys then hold Cross, only while playing)
constexpr int kPushSteps = 1, kWalkSteps = 2;
int g_walk_step = kPushSteps;   // walking
Uint32 g_fov_wheel_save = 0;    // v0.10.57: the wheel changed a field of view: keys.ini written at this tick (once the wheel rests)
double walk_push() { return 127.0; }
bool wheel_is_a_button() {
    for (const auto &list : g_keys.inputs)
        for (int input : list)
            if (input == keymap::kWheelUp || input == keymap::kWheelDown) return true;
    return false;
}

void push_stick(int dx, int dy, std::uint8_t &x, std::uint8_t &y) {
    const bool diagonal = dx != 0 && dy != 0;
    if (dx) x = diagonal ? static_cast<std::uint8_t>(0x80 + dx * 90) : (dx < 0 ? 0x00 : 0xFF);
    if (dy) y = diagonal ? static_cast<std::uint8_t>(0x80 + dy * 90) : (dy < 0 ? 0x00 : 0xFF);
}

// the mouse as a stick: how fast it moves, sampled every 16 ms (the window thread runs more often than the game's frames)
void parse_mouse_look() {
    if (g_look_parsed) return;
    g_look_parsed = true;
    if (const char *y = std::getenv("PS2_MOUSE_LOOK_YAW"); y && *y) {
        unsigned long a = 0;
        if (std::sscanf(y, "%lx,%f,%f", &a, &g_look_yaw.rate, &g_look_yaw.dead) == 3 && g_look_yaw.rate > 0) {
            g_look_yaw.address = static_cast<std::uint32_t>(a);
            g_look_yaw.angle = true;
            g_look_yaw.sign = -1;   // Raw Danger: right (255) makes the angle smaller
            g_look_yaw.set = true;
        }
    }
    if (const char *p = std::getenv("PS2_MOUSE_LOOK_PITCH"); p && *p) {
        unsigned long a = 0;
        if (std::sscanf(p, "%lx,%f,%f,%f,%f", &a, &g_look_pitch.rate, &g_look_pitch.dead, &g_look_pitch.lo, &g_look_pitch.hi) == 5 && g_look_pitch.rate > 0) {
            g_look_pitch.address = static_cast<std::uint32_t>(a);
            g_look_pitch.set = true;
        }
    }
    if (const char *dd = std::getenv("PS2_MOUSE_LOOK_DIRECT"); dd && *dd) {
        unsigned long w = 0, c = 0, v = 0;
        if (std::sscanf(dd, "%lx,%lx=%lx", &w, &c, &v) == 3) {
            g_look_direct.word = static_cast<std::uint32_t>(w), g_look_direct.check = static_cast<std::uint32_t>(c);
            g_look_direct.value = static_cast<std::uint32_t>(v), g_look_direct.set = true;
        }
    }
    if (const char *fp = std::getenv("PS2_MOUSE_LOOK_FIRST"); fp && *fp) {
        unsigned long w = 0, v = 0;
        if (std::sscanf(fp, "%lx=%lx", &w, &v) == 2) g_look_first = {true, static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(v)};
    }
    if (const char *st = std::getenv("PS2_MOUSE_LOOK_STEP"); st && *st) g_look_step = std::clamp(std::atoi(st), 1, 6);
    if (const char *w = std::getenv("PS2_MOUSE_LOOK_WHEN"); w && *w) {
        unsigned long a = 0, v = 0;
        if (std::sscanf(w, "%lx=%lu", &a, &v) == 2) {
            g_look_when_address = static_cast<std::uint32_t>(a);
            g_look_when_value = static_cast<std::uint32_t>(v);
            g_look_when_set = true;
        }
    }
    if (g_look_yaw.set)
        std::fprintf(stderr, "[mouse] mouse look: the camera angle at 0x%08X%s%s; keys.ini mouse_look = on/off, mouse_speed, mouse_invert\n", g_look_yaw.address, g_look_direct.set ? ", turned directly when the build has the code" : "",
                     g_look_pitch.set ? " and its height" : "");
}

bool mouse_look_on() {
    parse_mouse_look();
    if (!g_look_yaw.set || !g_keys.mouse_look || g_menu.is_open() || !g_window || !(SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS)) return false;
    if (native_pause()) return false;   // v0.10.33: the pause box takes the pointer (its rows are clicked)
    return !g_look_when_set || ps2::ld32(g_look_when_address) == g_look_when_value;
}

float ram_float(std::uint32_t address) {
    const std::uint32_t w = ps2::ld32(address);
    float f;
    std::memcpy(&f, &w, 4);
    return f;
}

// one axis of the mouse look: `counts` of mouse movement in, the stick's value out (0x80: no turn). Open loop, measured once: the
// game turns `rate` for each unit the stick is pushed past its dead zone, at each of its steps (3 frames: Raw Danger runs at 20
// steps a second). The mouse's movement of one step becomes one push held for exactly one step, so the game sees it once whatever
// the frame it reads the pad at, and turns exactly that far; only what is past the game's top speed waits for the next step.
// No smoothing and no acceleration of our own: the same movement always turns the same angle.
std::uint8_t look_axis(LookAxis &a, double counts, double per_count, int frame_in_step, int step_frames) {
    if (!a.set) return 0x80;
    a.pending += counts * per_count;
    if (frame_in_step != 0) return a.held;   // the push of this step stays for all its frames
    const double most = a.rate * (127.0 - a.dead);
    double want = a.pending;
    if (!a.angle) {
        // the height has ends: nothing is kept toward an end it is at
        const float now = ram_float(a.address);
        if (std::isfinite(now) && ((now >= a.hi - 1e-3f && a.sign * want > 0) || (now <= a.lo + 1e-3f && a.sign * want < 0))) want = a.pending = 0;
    }
    if (std::fabs(want) < a.rate * 0.5) {   // less than the smallest turn the game makes: kept for the next step
        a.held = 0x80;
        return a.held;
    }
    const double turn = std::clamp(want, -most, most);
    a.pending = std::clamp(want - turn, -most * 2.0, most * 2.0);   // past the top speed: at most two more steps, then dropped
    const double push = a.dead + std::fabs(turn) / a.rate;
    a.held = static_cast<std::uint8_t>(std::clamp(128.0 + std::copysign(std::round(push), turn), 0.0, 255.0));
    (void)step_frames;
    return a.held;
}

// the direct turn of one frame: true when the camera takes it (the stick is then left alone for the mouse's turn)
bool look_direct(double turn) {
    LookDirect &d = g_look_direct;
    if (!d.set || ps2::ld32(d.check) != d.value) return false;
    const std::uint32_t now = ps2::ld32(d.word);
    const std::uint64_t frame = ps2::frame_count();
    if (!d.active) {   // the camera did not read the word: now and then a -0.0 asks again
        if (now == 0 && d.probe == 0) {
            ps2::st32(d.word, 0x80000000u);
            d.probe = 1, d.since = frame;
        } else if (now == 0 && d.probe > 0) {
            d.active = true, d.probe = 0, d.unread = 0, d.pending = 0, d.since = frame;
            std::fprintf(stderr, "[mouse] the camera takes the mouse's turn again\n");
        } else if (frame - d.since > 30) {
            ps2::st32(d.word, 0);
            d.probe = 0;
        }
        if (!d.active) return false;
    }
    d.pending = std::clamp(d.pending + turn, -3.14159, 3.14159);   // at most half a turn a step
    if (now == 0) {
        d.unread = 0, d.since = frame;
        if (d.pending != 0) {
            const float f = static_cast<float>(d.pending);
            std::uint32_t bits;
            std::memcpy(&bits, &f, 4);
            ps2::st32(d.word, bits);
            d.pending = 0;
        }
    } else if (frame - d.since > static_cast<std::uint64_t>(3 * std::max(1, g_look_step))) {
        ps2::st32(d.word, 0);   // not read for three of the game's steps (console frames): this camera does not take it
        d.active = false, d.unread = 0, d.pending = 0, d.probe = 0;
        std::fprintf(stderr, "[mouse] this camera does not take the mouse's turn: the stick turns it\n");
    }
    return true;
}

void mouse_look_reset() {
    if (g_look_direct.set && g_look_direct.word) ps2::st32(g_look_direct.word, 0);
    g_look_direct.pending = 0, g_look_direct.unread = 0;
    g_look_yaw.pending = g_look_pitch.pending = 0;
    g_look_yaw.have_prev = g_look_pitch.have_prev = false;
    g_look_yaw.held = g_look_pitch.held = 0x80;
    g_look_dx = g_look_dy = 0;
}

void mouse_stick_value(std::uint8_t &x, std::uint8_t &y) {
    const Uint32 now = SDL_GetTicks();
    const Uint32 dt = now - g_mouse_sample;
    if (dt >= 16) {
        g_mouse_vx = g_mouse_vx * 0.5 + 0.5 * g_mouse_sum_x / dt;
        g_mouse_vy = g_mouse_vy * 0.5 + 0.5 * g_mouse_sum_y / dt;
        g_mouse_sum_x = g_mouse_sum_y = 0;
        g_mouse_sample = now;
    }
    const auto level = [&](double v) {
        double d = v * 60.0 * g_keys.mouse_speed;
        // past the game's own dead zone at once, so slow mouse moves still turn the camera
        if (std::abs(d) > 2.0) d += std::copysign(g_keys.mouse_deadzone * 127.0, d);
        return static_cast<std::uint8_t>(std::clamp(128.0 + d, 0.0, 255.0));
    };
    x = level(g_keys.mouse_invert & 1 ? -g_mouse_vx : g_mouse_vx);
    y = level(g_keys.mouse_invert & 2 ? -g_mouse_vy : g_mouse_vy);
}

// the keyboard and the mouse as the first controller
void read_keyboard(std::uint16_t &pressed, std::uint8_t &lx, std::uint8_t &ly, std::uint8_t &rx, std::uint8_t &ry) {
    static const std::uint16_t kDpad[] = {kUp, kDown, kLeft, kRight};
    const Uint8 *keys = SDL_GetKeyboardState(nullptr);
    // mouse buttons only count while the window is the one in front (a click on another window is not for the game)
    const bool focus = !g_window || (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS);
    Uint32 mouse = focus ? SDL_GetMouseState(nullptr, nullptr) : 0;
    // v0.10.57: while a game menu takes the pointer (the pause box, the title's list, the Options list) the left button is its click,
    // not the game button it is bound to (Circle by default: it backed out of the menu clicked)
    if (!g_menu.is_open() && (native_pause() || title_menu() || options_list_up())) mouse &= ~static_cast<Uint32>(SDL_BUTTON_LMASK);
    const Uint32 now = SDL_GetTicks();
    const auto down = [&](int input) {
        switch (input) {
        case keymap::kMouseLeft: return (mouse & SDL_BUTTON_LMASK) != 0;
        case keymap::kMouseMiddle: return (mouse & SDL_BUTTON_MMASK) != 0;
        case keymap::kMouseRight: return (mouse & SDL_BUTTON_RMASK) != 0;
        case keymap::kMouseX1: return (mouse & SDL_BUTTON_X1MASK) != 0;
        case keymap::kMouseX2: return (mouse & SDL_BUTTON_X2MASK) != 0;
        case keymap::kWheelUp: return static_cast<Sint32>(g_wheel_up_until - now) > 0;
        case keymap::kWheelDown: return static_cast<Sint32>(g_wheel_down_until - now) > 0;
        default: return input > 0 && input < SDL_NUM_SCANCODES && keys[input] != 0;
        }
    };
    const auto any = [&](int action) {
        for (int input : g_keys.inputs[action])
            if (down(input)) return true;
        return false;
    };
    for (int i = 0; i < 4; ++i)
        if (any(keymap::DpadUp + i)) pressed |= kDpad[i];
    static const struct {
        int action;
        std::uint16_t mask;
    } kButtons[] = {
        {keymap::Cross, kCross}, {keymap::Circle, kCircle}, {keymap::Square, kSquare}, {keymap::Triangle, kTriangle},
        {keymap::L1, kL1},       {keymap::R1, kR1},         {keymap::L2, kL2},         {keymap::R2, kR2},
        {keymap::L3, kL3},       {keymap::R3, kR3},         {keymap::Start, kStart},   {keymap::Select, kSelect},
    };
    for (const auto &b : kButtons)
        if (any(b.action)) pressed |= b.mask;
    if (any(keymap::Rage)) pressed |= kL3 | kR3;
    if (any(keymap::Map)) pressed |= kR3;   // v0.10.28: R3 opens the map while playing
    // v0.10.72 (a recording: "WASD wihtout delay and sobreposing another key"): of two opposite walk keys the one pressed last counts (they
    // cancelled each other: going from A to D stood still until A was let go)
    const auto newest = [](bool plus, bool minus, int &had, int &won) {
        const int now = (plus ? 1 : 0) | (minus ? 2 : 0);
        if (now == 3 && had != 3) won = had == 1 ? -1 : 1;   // (both at once from none: the first of them)
        had = now;
        return now == 3 ? won : now == 1 ? 1 : now == 2 ? -1 : 0;
    };
    static int had[2] = {}, won[2] = {1, 1};
    const int ldx = newest(any(keymap::LeftRight), any(keymap::LeftLeft), had[0], won[0]);
    const int ldy = newest(any(keymap::LeftDown), any(keymap::LeftUp), had[1], won[1]);
    const int rdx = (any(keymap::RightRight) ? 1 : 0) - (any(keymap::RightLeft) ? 1 : 0);
    const int rdy = (any(keymap::RightDown) ? 1 : 0) - (any(keymap::RightUp) ? 1 : 0);
    push_stick(ldx, ldy, lx, ly);
    // rawdanger-recomp: the walk keys push the left stick only so far (the mouse wheel sets how far: a slow walk to a run, as a
    // stick pushed part of the way)
    if ((ldx || ldy) && g_walk_step < kPushSteps) {
        const double k = walk_push() / 127.0;
        lx = static_cast<std::uint8_t>(std::clamp(128.0 + (static_cast<int>(lx) - 128) * k, 0.0, 255.0));
        ly = static_cast<std::uint8_t>(std::clamp(128.0 + (static_cast<int>(ly) - 128) * k, 0.0, 255.0));
    }
    // the top step runs: Cross held with the walk keys, only while playing (in menus Cross would choose)
    if ((ldx || ldy) && g_walk_step == kWalkSteps && (!g_look_when_set || ps2::ld32(g_look_when_address) == g_look_when_value)) pressed |= kCross;
    push_stick(rdx, rdy, rx, ry);
    if (ldx || ldy) {
        g_last_dx = ldx;
        g_last_dy = ldy;
    }
    // The roll: God of War's evade is a push of the right stick. While the roll key is held the walk keys push it too (the left
    // stick keeps its push, so Kratos faces the way he rolls); held with no walk key, it rolls the way he was last walking.
    if (any(keymap::Roll)) {
        const bool walking = ldx || ldy;
        push_stick(walking ? ldx : g_last_dx, walking ? ldy : g_last_dy, rx, ry);
    }
    // rawdanger-recomp: mouse look while playing (the pointer is caught in the window then, and free again in menus)
    ps2::set_camera_orbit(g_keys.camera_orbit != 0);
    ps2::set_free_camera(g_keys.free_camera != 0);
    ps2::set_head_follow(g_keys.head_follow != 0);
    ps2::set_first_person_body(g_keys.first_person_body != 0);
    ps2::set_drive_back(g_keys.drive_back != 0);
    ps2::set_drive_steer(g_keys.drive_steer != 0), ps2::set_boat_steer(g_keys.boat_steer != 0);
    apply_subtitles();
    ps2::set_wet_look_on(g_keys.wet_look != 0);
    ps2::set_anim_layers(g_keys.anim_layers != 0);
    if (g_force_vblanks > 0 && debug_steps().set) {
        const std::uint32_t g = ps2::ld32(debug_steps().pointer);
        if (g >= 0x100000u && g < 0x2000000u) ps2::st32(g + debug_steps().offset, static_cast<std::uint32_t>(g_force_vblanks));
    }
    if (g_keep_hero) heal_hero();
    else if (g_noclip.load()) keep_flying_hero();
    noclip_step();
    // (v0.10.33-v0.10.36 showed a tip once a session, "F1 opens the settings...": taken out in v0.10.37, asked for; the settings are
    // in the game's pause box)
    debug_models_step();   // v0.10.29
    debug_text_step();     // v0.10.29
    {
        static bool was = false, paused_was = false;
        const bool on = mouse_look_on(), paused = native_pause() && !g_menu.is_open();
        if (on != was || paused != paused_was) {
            was = on;
            mouse_look_reset();
            apply_mouse_mode();
            if (paused != paused_was) SDL_ShowCursor(paused ? SDL_ENABLE : SDL_DISABLE);   // v0.10.33: the pointer over the pause box
            paused_was = paused;
        }
        if (on) {
            // the modern way round by default: the mouse to the right turns the view right, the mouse up looks up (the game's own
            // stick is the other way on both); mouse_invert x / y turns either back
            const double speed = g_keys.look_speed;
            const double dx = (g_keys.mouse_invert & 1) ? g_look_dx : -g_look_dx, dy = (g_keys.mouse_invert & 2) ? g_look_dy : -g_look_dy;
            g_look_dx = g_look_dy = 0;
            static int frame_in_step = 0;
            const int step = g_look_step;
            // the turn straight into the camera when the build has the code for it (the stick's way round: right on the stick, 255,
            // makes the game's turn smaller), else as a push of the stick
            static double first_x = 0, first_y = 0;
            if (ps2::first_look_active()) {
                // v0.10.24: the build has the first-person look's call: the mouse's turn goes straight into the view, as far as the
                // mouse moved (the follow camera's scale), no stick push in between (dx and dy are the stick's way round: right is -dx,
                // up is +dy)
                ps2::add_first_look(-dx * 0.0022 * speed, dy * 0.0022 * speed);
                first_x = first_y = 0;
                return;
            }
            // v0.10.60 (a recording: "add option by default to use mouse look while crouching inside a hole, right now it's wasd to
            // look around"): the crawl-space camera (mode 9 of the camera block at *0x48F4E0, +0x3EC; the hero crouched in a hole
            // looks with the left stick, as in first person) takes the mouse the same way (PS2_MOUSE_LOOK_STICK_MODE, 0 none)
            static const std::uint32_t stick_mode = [] {
                const char *v = std::getenv("PS2_MOUSE_LOOK_STICK_MODE");
                return v ? static_cast<std::uint32_t>(std::strtoul(v, nullptr, 16)) : 9u;
            }();
            const std::uint32_t cam_block = ps2::ld32(0x48F4E0u);
            const bool stick_camera = stick_mode && cam_block >= 0x100000u && cam_block < 0x2000000u && ps2::ld32(cam_block + 0x3ECu) == stick_mode;
            if (stick_camera || (g_look_first.set && ps2::ld32(g_look_first.word) == g_look_first.value)) {
                // right on the left stick turns the view right, up looks up: the mouse the same way (dx and dy are the stick's way
                // round already, so their sign flips)
                first_x = std::clamp(first_x - dx * 8.0 * speed, -1200.0, 1200.0);
                first_y = std::clamp(first_y - dy * 8.0 * speed, -1200.0, 1200.0);
                const double ox = std::clamp(first_x, -127.0, 127.0), oy = std::clamp(first_y, -127.0, 127.0);
                first_x -= ox * 0.35, first_y -= oy * 0.35;
                if (std::fabs(first_x) < 0.5) first_x = 0;
                if (std::fabs(first_y) < 0.5) first_y = 0;
                if (lx == 0x80) lx = static_cast<std::uint8_t>(std::lround(128.0 + ox));
                if (ly == 0x80) ly = static_cast<std::uint8_t>(std::lround(128.0 + oy));
                return;
            }
            first_x = first_y = 0;
            const bool direct = look_direct(-dx * 0.0022 * speed);
            const std::uint8_t sx = direct ? 0x80 : look_axis(g_look_yaw, dx, 0.0022 * speed, frame_in_step, step);
            // the orbit camera (v0.9.0) takes the mouse's up / down as a turn round the hero: up looks up (the camera goes down)
            const bool orbit = ps2::camera_orbit_available() && g_keys.camera_orbit;
            if (orbit && dy != 0) ps2::add_camera_orbit_turn(static_cast<float>(-dy * 0.0022 * speed));
            const std::uint8_t sy = orbit ? 0x80 : look_axis(g_look_pitch, dy, 0.008 * speed, frame_in_step, step);
            frame_in_step = (frame_in_step + 1) % std::max(1, step);
            if (rx == 0x80) rx = sx;
            if (ry == 0x80) ry = sy;
        }
    }
    if (g_keys.mouse_stick) {
        std::uint8_t mx = 0x80, my = 0x80;
        mouse_stick_value(mx, my);
        std::uint8_t &sx = g_keys.mouse_stick == 1 ? lx : rx, &sy = g_keys.mouse_stick == 1 ? ly : ry;
        if (sx == 0x80) sx = mx;
        if (sy == 0x80) sy = my;
    }
}

bool pad_bind_pressed(SDL_GameController *pad, const keymap::PadBind &bind, std::uint8_t *pressure = nullptr) {
    if (!pad || bind.kind == keymap::PadBindKind::None || bind.code < 0) return false;
    switch (bind.kind) {
    case keymap::PadBindKind::Button:
        return SDL_GameControllerGetButton(pad, static_cast<SDL_GameControllerButton>(bind.code)) != 0;
    case keymap::PadBindKind::AxisPos: {
        const auto axis = static_cast<SDL_GameControllerAxis>(bind.code);
        const int v = SDL_GameControllerGetAxis(pad, axis);
        if (axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
            if (v <= 2000) return false;
            if (pressure) *pressure = static_cast<std::uint8_t>(std::max(1, v * 255 / 32767));
            return true;
        }
        return v > 16384;
    }
    case keymap::PadBindKind::AxisNeg: {
        const auto axis = static_cast<SDL_GameControllerAxis>(bind.code);
        const int v = SDL_GameControllerGetAxis(pad, axis);
        return v < -16384;
    }
    default:
        return false;
    }
}

// v0.10.74 (a recording: "the ability to walk while in first person and a toggle mode"): the first-person key (Triangle). Pressed once to start and
// once to end (Settings > Camera > First person: PRESS), it is held for the game in between. With "Walk in first person" the game does not get
// it at all in the follow camera: he goes on walking as always and the view is moved to his eyes (system.cpp, walk_view).
std::atomic<bool> g_drive_view_asked{false};
void first_person_keys(std::uint16_t &pressed) {
    static bool was = false, latched = false;
    const bool down = (pressed & (1u << 12)) != 0;
    const bool playing = ps2::ld32(0x48F488u) == 21u && hero_address() && !dynhud::scene_playing_bars() && !dynhud::driving() && !g_menu.is_open() && !g_noclip.load();
    if (!playing || !g_keys.first_person_toggle) latched = false;
    else if (down && !was) latched = !latched;
    was = down;
    const bool want = playing && (g_keys.first_person_toggle ? latched : down);
    const bool walk = want && g_keys.first_person_walk && ps2::follow_camera_now();
    // the taxi: X / L3 (the game has no use for it) changes between the view from behind and the driver's seat
    static bool was_l3 = false;
    const bool at_wheel = ps2::ld32(0x48F488u) == 21u && dynhud::driving() && !dynhud::scene_playing_bars() && !g_menu.is_open() && !g_noclip.load();
    const bool l3 = at_wheel && (pressed & kL3) != 0;
    if (l3 && !was_l3) g_drive_view_asked = true;   // (done on the window's thread: it writes keys.ini)
    was_l3 = l3;
    if (at_wheel) pressed &= static_cast<std::uint16_t>(~kL3);
    ps2::set_walk_view(walk || (at_wheel && g_keys.drive_view != 0));
    if (playing && g_keys.first_person_walk && ps2::follow_camera_now()) pressed &= static_cast<std::uint16_t>(~(1u << 12));
    else if (playing && g_keys.first_person_toggle) pressed = static_cast<std::uint16_t>(want ? pressed | (1u << 12) : pressed & ~(1u << 12));
}


// v0.10.36: a page of the pause box (1 SETTINGS, 2 CONTROLS, 3 DEBUG): drawn by the box itself when the program has the pages' words
// (pnach [Pause menu: PC rows]); else the window's panel in the game's look
void open_box_page(int r) {
    g_boxed = ps2::pause_pages_available();   // (before open_menu: its first painting must not draw the panel)
    g_boxed_row = r, g_boxed_top = 0;
    g_notice_text.clear(), g_recomp_note.clear();   // v0.10.40: a note from the last page is not this page's help
    open_menu(r == 1 ? "the pause box: SETTINGS" : r == 2 ? "the pause box: CONTROLS" : "the pause box: DEBUG");
    if (r == 1) g_menu.open_native(), g_menu.set_flow(g_boxed);
    else if (r == 2) { g_menu.open_native_keys(); g_key_note.clear(); }
    else g_menu.open_native_tab(quickmenu::Menu::kDebugTab);
    // (without the pages' words: the panel in the pause box's look, skin 3; v0.10.36 gave it the Options screen's, skin 2)
    if (!g_boxed && quickmenu::game_font_loaded()) quickmenu::set_skin(3);
    menu_paint();
}
void poll_port(int port) {
    static bool plugged[4] = {};
    SDL_GameController *pad = g_pads[port];
    if (port > 0 && plugged[port] != (pad != nullptr)) {
        plugged[port] = pad != nullptr;
        ps2::set_pad_connected(port, plugged[port]);
    }
    std::uint16_t pressed = 0;
    std::uint8_t l2 = 0xFF, r2 = 0xFF;
    std::uint8_t lx = 0x80, ly = 0x80, rx = 0x80, ry = 0x80;
    if (port == 0) read_keyboard(pressed, lx, ly, rx, ry);
    if (pad) {
        // rawdanger-recomp v0.10.28: each controller button works the pad button keys.ini's controller line gives it (by default
        // the table kPadButtons always had); the physical Back and Start keep the quick menu's Select + Start
        for (int s = 0; s < keymap::kPadButtonCount; ++s)
            if (s != SDL_CONTROLLER_BUTTON_BACK && s != SDL_CONTROLLER_BUTTON_GUIDE && g_keys.pad[s] >= 0 &&
                SDL_GameControllerGetButton(pad, static_cast<SDL_GameControllerButton>(s)))
                pressed |= pad_mask(g_keys.pad[s]);
        const std::uint16_t back_mask = pad_mask(g_keys.pad[SDL_CONTROLLER_BUTTON_BACK]), start_mask = pad_mask(g_keys.pad[SDL_CONTROLLER_BUTTON_START]);
        // Select, then Start opens the quick menu, and the game must get neither. So the game gets this Select late: once it has been
        // held for 300 ms without Start, or as a short press when it is let go without Start. (Start first and then Select would
        // already have reached the game: the way is Select first.) A Select of the keyboard (Tab) is not held back.
        static Uint32 select_since[4] = {}, select_tap_until[4] = {};
        static bool select_combo[4] = {};
        const bool sel = pad_bind_pressed(pad, g_keys.pad_inputs[keymap::Select]);
        const bool st = pad_bind_pressed(pad, g_keys.pad_inputs[keymap::Start]);
        const Uint32 now = SDL_GetTicks();
        bool select_to_game = false;
        if (sel) {
            if (!select_since[port]) select_since[port] = now ? now : 1;
            if (st) select_combo[port] = true;
            select_to_game = !select_combo[port] && now - select_since[port] >= 300;
        } else {
            if (select_since[port] && !select_combo[port]) select_tap_until[port] = now + 80;
            select_since[port] = 0;
            select_combo[port] = false;
        }
        if (select_to_game || static_cast<Sint32>(select_tap_until[port] - now) > 0) pressed |= back_mask;
        if (sel && st) pressed &= static_cast<std::uint16_t>(~start_mask);
        // a trigger works its pad button (L2 / R2 by default, with the pressure); on another button it is a plain press
        const auto trigger = [&](SDL_GameControllerAxis a, int source) {
            const int v = SDL_GameControllerGetAxis(pad, a);
            const std::uint16_t bit = pad_mask(g_keys.pad[source]);
            if (v <= 2000 || !bit || (pressed & bit)) return;
            pressed |= bit;
            if (bit == kL2) l2 = static_cast<std::uint8_t>(std::max(1, v * 255 / 32767));
            if (bit == kR2) r2 = static_cast<std::uint8_t>(std::max(1, v * 255 / 32767));
        };
        trigger(SDL_CONTROLLER_AXIS_TRIGGERLEFT, keymap::kPadTriggerLeft);
        trigger(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, keymap::kPadTriggerRight);
        stick(pad, SDL_CONTROLLER_AXIS_LEFTX, SDL_CONTROLLER_AXIS_LEFTY, lx, ly);
        stick(pad, SDL_CONTROLLER_AXIS_RIGHTX, SDL_CONTROLLER_AXIS_RIGHTY, rx, ry);
    }
    if (port == 0 && g_click_press) {   // v0.10.57: a click on a game menu (nopt::mouse)
        if (SDL_GetTicks() - g_click_press_at < 100) pressed |= g_click_press;
        else g_click_press = 0;
    }
    // v0.10.33: the pointer on the game's pause box: over a row moves its cursor there, a left click chooses it (Cross)
    if (port == 0 && !g_menu.is_open() && native_pause() && pause_rows::cursor() >= 0) {
        static int last_x = -1, last_y = -1;
        static bool left_was = false;
        int mx = 0, my = 0, ww = 1, wh = 1, pw = 0, ph = 0;
        const Uint32 buttons = SDL_GetMouseState(&mx, &my);
        SDL_GetWindowSize(g_window, &ww, &wh);
        window_pixels(pw, ph);
        const int px = mx * pw / std::max(ww, 1), py = my * ph / std::max(wh, 1);
        const int r = pause_rows::row_at(px, py, pw, ph, ps2::g_options.widescreen);
        const bool left = (buttons & SDL_BUTTON(SDL_BUTTON_LEFT)) != 0, click = (left && !left_was) || g_pause_click;
        left_was = left;
        g_pause_click = false;
        if (r >= 0 && (px != last_x || py != last_y || click) && r != pause_rows::cursor()) pause_rows::set_cursor(r);
        last_x = px, last_y = py;
        static Uint32 chosen_at = 0;   // Cross held a tenth of a second, so the game's next frame sees it
        if (click && r >= 0) chosen_at = SDL_GetTicks() | 1u;
        if (chosen_at && SDL_GetTicks() - chosen_at < 100) pressed |= kCross;
        else chosen_at = 0;
    }
    // v0.10.57 (asked: "make possible to use the mouse to click on things, MENU etc"): the pointer on the title screen's list:
    // over a row moves the game's cursor there (EXIT too), a left click chooses it (Cross for a tenth of a second). The rows are in
    // the game's 640 x 448 picture at x 500 to 640, START GAME centred at y 279 and one every 22 (measured, with the list lifted)
    if (port == 0 && !g_menu.is_open() && title_menu()) {
        static int last_x = -1, last_y = -1;
        static bool left_was = false;
        static Uint32 chosen_at = 0;
        int mx = 0, my = 0, ww = 1, wh = 1, pw = 0, ph = 0;
        const Uint32 buttons = SDL_GetMouseState(&mx, &my);
        SDL_GetWindowSize(g_window, &ww, &wh);
        window_pixels(pw, ph);
        const int px = mx * pw / std::max(ww, 1), py = my * ph / std::max(wh, 1);
        float gx = 0, gy = 0;
        game_point(px, py, pw, ph, gx, gy);
        const float k = (gy - 279.0f) / 22.0f;
        const int r = static_cast<int>(std::lround(k));
        const int row = gx >= 496.0f && gx <= 640.0f && r >= 0 && r <= 4 && std::fabs(k - r) < 0.5f ? r : -1;
        const bool left = (buttons & SDL_BUTTON(SDL_BUTTON_LEFT)) != 0 && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS);
        const bool click = left && !left_was;
        left_was = left;
        if (row >= 0 && (px != last_x || py != last_y || click)) {
            if (row == 4) g_title_quit = true;
            else g_title_quit = false, ps2::st16(0x490798u, static_cast<std::uint16_t>(row));
        }
        last_x = px, last_y = py;
        if (click && row >= 0) chosen_at = SDL_GetTicks() | 1u;
        if (chosen_at && SDL_GetTicks() - chosen_at < 100) pressed |= kCross;
        else chosen_at = 0;
    }
    // v0.10.42: the title screen's EXIT row (gs.cpp titlelist draws it from the game's own words): Down on OPTION moves onto it, Up
    // back, Down again round to START GAME (the game's own wrap), Cross quits; the game gets none of the other presses meanwhile
    if (port == 0) {
        static std::uint16_t was = 0;
        const std::uint16_t fresh = static_cast<std::uint16_t>(pressed & ~was);
        was = pressed;
        const bool on = !g_menu.is_open() && title_menu();
        if (!on) {
            g_title_quit = false;
        } else if (!g_title_quit) {
            if ((fresh & kDown) && ps2::ld16(0x490798u) == 3u) {
                g_title_quit = true;
                pressed &= static_cast<std::uint16_t>(~kDown);
            }
        } else if (fresh & kDown) {
            g_title_quit = false;   // (the Down goes to the game: OPTION -> START GAME)
        } else {
            if (fresh & kUp) g_title_quit = false;
            else if (fresh & kCross) {
                std::fprintf(stderr, "[menu] Quit to desktop (EXIT on the title screen): the memory card is written, the game ends\n");
                ps2::flush_memory_card();
                ps2::halt("quit from the title screen");
            }
            pressed = 0;
        }
        static int told = -1;
        const int state = on ? (g_title_quit ? 2 : 1) : (title_screen() ? 3 : 0);   // (3: its other lists, or the menu open: only higher)
        if (state != told) told = state, ps2::set_title_row(state);
    }
    // v0.10.36: the box's page closed: its cursor back on the row that opened it; the box closed under a page: the page closes
    if (port == 0) {
        if (g_boxed_back_row >= 0 && native_pause() && pause_rows::cursor() >= 0) pause_rows::set_cursor(g_boxed_back_row), g_boxed_back_row = -1;
        if (g_boxed && g_menu.is_open() && !native_pause()) close_menu("the pause box closed");
    }
    // rawdanger-recomp v0.10.28: the game's pause box: its PC rows (pause_rows), Cross opens the page (the game does not get it)
    if (port == 0) {
        static bool cross_was = false;
        const bool cross = (pressed & kCross) != 0, fresh = cross && !cross_was;
        cross_was = cross;
        if (!g_menu.is_open() && native_pause()) {
            const int r = pause_rows::row();
            // v0.10.42: QUIT TO DESKTOP (row 4): the first Cross makes the row ask again, a second within 8 s quits (the memory card
            // written first, as the quick menu's Quit to desktop); the cursor moved off it or the box closed: asked no more
            static Uint32 armed_at = 0;
            if (armed_at && (r != 4 || SDL_GetTicks() - armed_at > 8000)) armed_at = 0, ps2::set_quit_armed(false);
            if (r == 4 && cross) {
                pressed &= static_cast<std::uint16_t>(~kCross);
                if (fresh && armed_at) {
                    std::fprintf(stderr, "[menu] Quit to desktop (the pause box): the memory card is written, the game ends\n");
                    ps2::set_quit_armed(false);
                    ps2::flush_memory_card();
                    ps2::halt("quit from the pause box");
                } else if (fresh) {
                    armed_at = SDL_GetTicks() | 1u;
                    ps2::set_quit_armed(true);
                }
            } else if (r > 0 && r < 4 && cross) {
                pressed &= static_cast<std::uint16_t>(~kCross);
                if (fresh) open_box_page(r);
            }
        } else if (!native_pause()) ps2::set_quit_armed(false);
        // v0.10.37: F1 while playing: the game's own pause box is opened (Start for a tenth of a second) and its SETTINGS page shown
        // in it, so the settings are the game's box, not the window's panel; the overlay if the box does not come within 1.5 s
        if (g_f1_to_box && !g_menu.is_open()) {
            const std::uint64_t since = ps2::frames_run() + 1 - g_f1_to_box;   // (the game's frames: the same at any speed)
            if (native_pause() && pause_rows::cursor() >= 0) {
                g_f1_to_box = 0;
                pause_rows::set_cursor(1);
                open_box_page(1);
            } else if (since < 8) {
                pressed |= kStart;
            } else if (since > 90) {
                g_f1_to_box = 0;
                open_menu("key F1 (the pause box did not open)");
            }
        }
    }
    // rawdanger-recomp: Cross on the game's own "PC settings" line, or Select anywhere on its Options screen, opens the PC settings
    // in the screen's look (the game does not get the button)
    if (port == 0 && !g_menu.is_open() && (native_scene() || native_pause()) &&
        ((pressed & kSelect) || ((pressed & kCross) && g_native_row.set && native_cursor() == static_cast<int>(g_native_row.row)))) {
        open_menu("Select on the game's Options screen");
        g_menu.open_native();
        if (quickmenu::game_font_loaded()) quickmenu::set_skin(2);
        menu_paint();
    }
    // (the memory-card check at start, PS2_AUTO_CROSS: answered in the runtime, ps2::latch_pads, in the game's own frames)
    // v0.10.37: in the developers' map select (scene 41) the gate goes down with L1 and up with R1 (the game's own code, 0x1882C4:
    // its +0x8C, from -1 to 99); the keyboard's - and + do the same
    if (port == 0 && !g_menu.is_open() && ps2::ld32(0x48F488u) == 41u) {
        const Uint8 *ks = SDL_GetKeyboardState(nullptr);
        if (ks[SDL_SCANCODE_MINUS] || ks[SDL_SCANCODE_KP_MINUS]) pressed |= kL1;
        if (ks[SDL_SCANCODE_EQUALS] || ks[SDL_SCANCODE_KP_PLUS]) pressed |= kR1;
    }
    if (port == 0 && g_noclip.load() && !g_menu.is_open()) {   // v0.10.20: noclip takes the left stick, L1, R1 and L2 from the game
        g_noclip_x = static_cast<int>(lx) - 128, g_noclip_y = static_cast<int>(ly) - 128;
        g_noclip_rise = ((pressed & kR1) ? 1 : 0) - ((pressed & kL1) ? 1 : 0);
        {   // v0.10.37: the usual flying keys as well: Space up, Left Ctrl or X down (the game's Cross is not given while they are held)
            const Uint8 *ks = SDL_GetKeyboardState(nullptr);
            const bool kup = ks[SDL_SCANCODE_SPACE] != 0, kdown = ks[SDL_SCANCODE_LCTRL] != 0 || ks[SDL_SCANCODE_X] != 0;
            if (kup || kdown) {
                g_noclip_rise = (kup ? 1 : 0) - (kdown ? 1 : 0);
                pressed &= static_cast<std::uint16_t>(~kCross);
            }
        }
        g_noclip_fast = (pressed & kL2) != 0;
        g_noclip_slow = (pressed & kR2) != 0;
        if (std::abs(g_noclip_x.load()) < 24) g_noclip_x = 0;
        if (std::abs(g_noclip_y.load()) < 24) g_noclip_y = 0;
        lx = ly = 0x80;
        if (dynhud::scene_playing_bars() || !hero_address()) {   // v0.10.33: in a scene the right stick turns the flying camera
            g_noclip_rx = std::abs(static_cast<int>(rx) - 128) < 24 ? 0 : static_cast<int>(rx) - 128;
            g_noclip_ry = std::abs(static_cast<int>(ry) - 128) < 24 ? 0 : static_cast<int>(ry) - 128;
            rx = ry = 0x80;
        } else {
            g_noclip_rx = g_noclip_ry = 0;
        }
        pressed &= ~(kL1 | kR1 | kL2);
        l2 = 0xFF;
    }
    if (port == 0) first_person_keys(pressed);   // v0.10.74
    if (g_menu.is_open()) g_block_input[port] = true;
    if (g_block_input[port]) {
        if (!pressed) g_block_input[port] = false;  // all let go: from the next pass on the game gets this port again
        pressed = 0;
        lx = ly = rx = ry = 0x80;
        l2 = r2 = 0xFF;
    } else {
        rumble(port);  // while the game waits its rumble is not sent again, so it stops after 200 ms
    }
    static std::uint64_t last[4] = {~0ull, ~0ull, ~0ull, ~0ull};
    if (g_rec_prompt) {   // v0.10.28: typing the F9 note: the game gets nothing
        pressed = 0;
        lx = ly = rx = ry = 0x80;
    }
    const std::uint64_t state = pressed | (static_cast<std::uint64_t>(rx) << 16) | (static_cast<std::uint64_t>(ry) << 24) | (static_cast<std::uint64_t>(lx) << 32) |
                                (static_cast<std::uint64_t>(ly) << 40) | (static_cast<std::uint64_t>(l2) << 48) | (static_cast<std::uint64_t>(r2) << 56);
    if (state == last[port]) return;
    last[port] = state;
    if (g_pad_log) {
        static const char *const kNames[16] = {"select", "l3", "r3", "start", "up", "right", "down", "left",
                                               "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square"};
        std::string names;
        for (int i = 0; i < 16; ++i)
            if (pressed & (1u << i)) names += std::string(" ") + kNames[i];
        std::fprintf(stderr, "[pad] frame %llu port %d buttons %04X%s, left stick %u %u, right stick %u %u, l2 %u r2 %u\n",
                     static_cast<unsigned long long>(ps2::frames_run()), port + 1, pressed, names.empty() ? " none" : names.c_str(), lx, ly, rx, ry,
                     pressed & kL2 ? l2 : 0, pressed & kR2 ? r2 : 0);
    }
    if (port == 0 && g_debug_menu_on.load(std::memory_order_relaxed)) {   // the debug menu's cursor, as the game moves it
        static bool was_up = false, was_down = false;
        const bool up = (pressed & (1u << 4)) || ly < 0x40, down = (pressed & (1u << 6)) || ly > 0xC0;
        if (up && !was_up) g_debug_cursor.store(std::max(0, g_debug_cursor.load() - 1));
        if (down && !was_down) g_debug_cursor.store(std::min(2, g_debug_cursor.load() + 1));
        was_up = up, was_down = down;
    }
    ps2::set_pad_pressure(8, l2, port);
    ps2::set_pad_pressure(9, r2, port);
    ps2::set_pad_buttons(pressed, port);
    ps2::set_pad_axis(0, rx, port);
    ps2::set_pad_axis(1, ry, port);
    ps2::set_pad_axis(2, lx, port);
    ps2::set_pad_axis(3, ly, port);
}

// keys.ini with some lines changed (`change` maps the file's text to the new text, e.g. with keymap::with_look), the other lines as they are
void rewrite_keys_file(const std::function<std::string(const std::string &)> &change, const char *what) {
    if (g_keys_path.empty()) return;
    std::string text;
    if (keys_writer::waiting(text)) {
        // the newest text is still on its way to the disk: this change goes on top of it
    } else if (std::FILE *f = ps2::os::open(g_keys_path, "rb")) {
        char buffer[4096];
        std::size_t n;
        while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) text.append(buffer, n);
        std::fclose(f);
    } else {
        text = keymap::default_file_text();
    }
    text = change(text);
    // v0.10.14: written whole beside it and then put in its place (os::replace_file): a crash or a power cut while writing
    // leaves the old keys.ini, never half of one. v0.10.64: on a thread of its own (keys_writer)
    keys_writer::put(std::move(text), what);
}

// F2: the next look (step -1: the one before, from the quick menu). The title says which one, and the choice goes into keys.ini (the
// other lines of the file stay as they are).
void cycle_look(int step = 1) {
    // the upscale filter (raw pixels, soft, sharp, FSR 1); the anti-aliasing (bit 0: smooth edges) stays as it is
    g_look = ((g_look / 2 + step + 4) % 4) * 2 + (g_look & 1);
    g_keys.look = g_look;
    apply_video_options();
    g_notice_text = std::string("Picture look (F2): ") + keymap::look_name(g_look);
    g_notice_until = SDL_GetTicks() + 4000;
    refresh_title();
    std::fprintf(stderr, "[video] picture look %d: %s\n", g_look, keymap::look_name(g_look));
    if (g_look_forced) return;
    rewrite_keys_file([](const std::string &t) { return keymap::with_look(t, g_look); }, "look");
}

// --- the quick menu ---

void toggle_fullscreen() {
    const bool full = SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN;
    SDL_SetWindowFullscreen(g_window, full ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
}

void window_pixels(int &w, int &h) {
    w = h = 0;
    if (g_renderer) SDL_GetRendererOutputSize(g_renderer, &w, &h);
    else SDL_GetWindowSizeInPixels(g_window, &w, &h);
}

// How far the menu's resolution goes: the painter's memory for more than 4x would be too large, PCSX2's renderer takes 8.
int max_scale() {
    const ps2::gs::Backend *b = ps2::gs::backend_on() ? ps2::gs::g_backend.load() : nullptr;
    return b ? static_cast<int>(b->max_scale) : 4;
}

// The resolution of now into keys.ini for the next start.
void keep_scale(int scale) {
    g_keys.scale = scale;
    rewrite_keys_file([scale](const std::string &t) { return keymap::with_scale(t, scale); }, "resolution");
}

// The panel to the one who draws the window, nullptr: none.
void show_panel(const quickmenu::Picture *p) {
    const std::uint32_t *rgba = p ? p->rgba.data() : nullptr;
    const std::uint32_t w = p ? static_cast<std::uint32_t>(p->width) : 0, h = p ? static_cast<std::uint32_t>(p->height) : 0;
    const std::uint32_t x = p ? static_cast<std::uint32_t>(p->x) : 0, y = p ? static_cast<std::uint32_t>(p->y) : 0;
    if (const ps2::gs::Backend *b = ps2::gs::backend()) {
        b->overlay(rgba, w, h, x, y);
        return;
    }
#ifdef PS2_GPU
    ps2::gs::gpu::set_overlay(rgba, w, h, x, y);
#endif
}

// Makes the panel (the menu, or the note after it) for the window's size and hands it to the one who draws (or takes it away).
// rawdanger-recomp: the keys list stays up while playing (keys.ini keys_on_screen, F10)
bool keys_on_screen_now() { return g_keys.keys_on_screen != 0; }

// v0.10.3: the PC rows' spinner values over the game's Options list (filled in namespace nopt below, read for the overlay)
namespace nopt {
struct ValueText { int x, y; std::string text; bool left = false; std::uint32_t colour = 0; int max_w = 0; };   // (v0.10.28: labels too, left-aligned)
extern std::vector<ValueText> g_value_text;
}  // namespace nopt

// v0.10.22: the debug tips. While a test switch of Settings > Debug changes what the game does or shows, a small box says what is on
// and how to use it (noclip's controls first), in the keys' place; the stats, the menu and a note take the place before it.
std::vector<std::pair<std::string, std::string>> debug_tip_rows(std::string &title) {
    std::vector<std::pair<std::string, std::string>> rows;
    title.clear();
    if (g_noclip.load()) {
        // v0.10.29: the keyboard's keys beside the pad's buttons (keys.ini), the speed, the quick switch
        const auto keys_of = [](std::initializer_list<int> actions) {
            std::string out;
            for (int a : actions) {
                if (g_keys.inputs[a].empty()) continue;
                if (!out.empty()) out += " ";
                out += keymap::short_input_name(g_keys.inputs[a].front());
            }
            return out;
        };
        const auto both = [&](const char *pad, std::initializer_list<int> actions) {
            const std::string k = keys_of(actions);
            return k.empty() ? std::string(pad) : std::string(pad) + " / " + k;
        };
        title = "NOCLIP   (Ctrl+N or Settings > Debug switches it off)";
        rows = {{both("Left stick", {keymap::LeftUp, keymap::LeftLeft, keymap::LeftDown, keymap::LeftRight}), "move along the camera"},
                {"Space / Left Ctrl, X", "up / down"},
                {both("R1", {keymap::R1}) + ", " + both("L1", {keymap::L1}), "up / down (the pad)"},
                {both("L2 held", {keymap::L2}), "three times as fast"},
                {both("R2 held", {keymap::R2}), "a third of the speed"},
                {"PageUp / PageDown", "speed: " + std::to_string(static_cast<int>(kNoclipSpeeds[std::clamp(g_noclip_speed.load(), 0, 5)] + 0.5f)) + " m/s"},
                {"Off", "where he should stand (in the air he falls)"},
                {"In a scene", "the camera flies instead; the right stick turns it"},
                {"F1", "Settings > Debug: more switches"}};
    }
    // v0.10.33: the developers' map select (F7): its keys, and what it does not do
    if (title.empty() && debug_scenes().set && debug_scenes().mapsel && ps2::ld32(debug_scenes().address - 4) == debug_scenes().mapsel) {
        title = "MAP SELECT   (the developers', on the disc)";
        rows = {{"Up / Down", "the area"},
                {"Left / Right", "the map"},
                {"L1 / R1, - / +", "the gate"},
                {"Cross", "go there"},
                {"Note", "it loads the place only: the story's scenes start from a save or a new game"},
                {"F1", "Settings > Debug: noclip, heal, the debug menu"}};
    }
    const bool capsules = ps2::wet_show(), big = ps2::anim_gain() > 1.5f;
    if (title.empty() && ps2::soft_mode() == 4) {   // v0.10.37: the jiggle test: the nearest character's regions, live
        title = "SOFT REGIONS TEST   (Settings > Debug > Soft regions)";
        const std::string st = ps2::soft_status();
        if (st.empty()) rows.push_back({"Nearest", "no soft region (more than 20 m away, a minor, or Body language off)"});
        for (std::size_t at = 0; at < st.size();) {
            const std::size_t end = std::min(st.find(';', at), st.size());
            const std::string part = st.substr(at, end - at);
            const std::size_t sp = part.find(' ', part.find(' ') + 1);
            rows.push_back({part.substr(0, sp), part.substr(sp + 1)});
            at = end + 1;
        }
        rows.push_back({"Kicks", "down, to the side, in and out, one every 1.5 s: each should swing, overshoot and settle"});
    }
    if (capsules || big || g_force_vblanks > 0 || ps2::head_test() != 0.0f) {
        if (title.empty()) title = "DEBUG   (F1, Settings > Debug)";
        if (capsules) rows.push_back({"Capsules", "the wet look's limbs, drawn plainly"});
        if (big) rows.push_back({"Body language", "the layers four times bigger"});
        if (g_force_vblanks > 0) rows.push_back({"Game steps", "forced to " + std::to_string(60 / g_force_vblanks) + " a second"});
        if (ps2::head_test() != 0.0f) rows.push_back({"Head", "a fixed turn (test)"});
    }
    return rows;
}
bool debug_tips_now() {
    std::string t;
    return !debug_tip_rows(t).empty();
}

// v0.10.21: whether the overlay painted last holds the spinners' values (nopt::frame paints again until it does: the values were
// left blank when the paint that should have drawn them came while something else had the overlay, until the next change)
bool g_values_painted = false;
void menu_paint(bool show_again) {
    if (show_again) g_menu_redraw = true;
    g_values_painted = false;
    bool note_over = false;   // v0.10.33: a note to lay over the game screen's PC words (below)
    const bool base_on = g_menu.is_open() || !g_note_text.empty() || g_native_hint || keys_on_screen_now() || g_stats_on ||
                         g_debug_menu_on.load(std::memory_order_relaxed) || !nopt::g_value_text.empty() || debug_tips_now() || livemap::showing();
    g_overlay_on = base_on || !g_sub_shown.empty();
    if (!g_overlay_on) {
        if (g_gpu_present) show_panel(nullptr);
        return;
    }
    int w = 0, h = 0;
    window_pixels(w, h);
    if (!base_on) {
        g_menu_picture = {};
    } else if (g_menu.is_open()) {
        quickmenu::Values v;
        v.look = keymap::look_name(g_look);
        v.scale_now = g_scale_now;
        v.scale_next = g_scale_next;
        v.scale_locked = g_scale_locked;
        v.scale_max = static_cast<int>(ps2::max_internal_scale());
        v.graphics_api = g_keys.graphics_api;
        v.frame_generation = g_keys.frame_generation;
        v.fps_limit = g_keys.fps_limit;
        v.graphics_api_now = ps2::graphics_api();
        v.sharp_now = g_sharp_now;
        v.sharp_next = g_sharp_next;
        v.sharp_locked = g_sharp_locked;
        v.overscan = g_overscan;
        v.fullscreen = SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN;
        v.pause_unfocused = g_keys.pause_unfocused != 0;
        v.menu_game_runs = g_keys.menu_game_runs != 0;
        v.popup_size = g_keys.popup_size;
        v.menu_size = g_keys.menu_size, v.wheel_click = g_keys.wheel_click;
        v.water_drips = ps2::water_drips_available() ? g_keys.water_drips : -1;
        v.deband = g_keys.deband, v.lamp_shadows = ps2::hand_light_available() ? g_keys.lamp_shadows : -1, v.map_dirt = g_keys.map_dirt;   // v0.10.72
        for (int i = 0; i < 4; ++i) v.drip_tune[i] = g_keys.drip_tune[i];   // v0.10.71
        v.filter_pass = ps2::game_filter_pass();
        v.ambient_occlusion = ps2::ambient_occlusion();
        for (int k = 0; k < 6; ++k) v.post[k] = ps2::post_effect(k);
        v.wet_look = g_keys.wet_look;
        v.anim_layers = ps2::head_follow_available() ? g_keys.anim_layers : -1;
        v.field_of_view = g_keys.field_of_view;
        v.keys_on_screen = g_keys.keys_on_screen != 0;
        v.game_waits = g_menu_hold.load();
        v.master_volume = g_master_volume;
        v.integer_scale = g_keys.integer_scale != 0;
        v.menu_skin = quickmenu::skin();
        v.antialias = g_keys.smaa ? 1 + g_keys.smaa : (g_look & 1) ? 1 : 0;
        {
            static const char *const kFilters[] = {"Raw pixels", "Soft (TV)", "Sharp", "FSR 1"};
            v.filter = kFilters[std::clamp(g_look / 2, 0, 3)];
        }
        v.lens_rain = lens_rain::level(), v.lens_size = g_keys.lens_size, v.lens_splash = g_keys.lens_splash, v.ui_weather = g_keys.ui_weather;
        v.lens_rain_known = lens_rain::knows_when();
        v.title = g_game_title.substr(0, g_game_title.find("  -  "));  // "Raw Danger! Enhanced Edition", without the program's name
        // rawdanger-recomp: the launcher names this build's language and the other build's (PS2_LANGUAGE, PS2_LANGUAGE_OTHER)
        if (const char *now = std::getenv("PS2_LANGUAGE")) v.language_now = now;
        if (const char *other = std::getenv("PS2_LANGUAGE_OTHER")) if (std::getenv("PS2_LANGUAGE_SWITCH_FILE")) v.language_other = other;
        v.widescreen = -1;
        for (const recomp::Section &sec : recomp::sections())
            if (sec.aspect169 && sec.live) v.widescreen = sec.on ? 1 : 0;
        // rawdanger-recomp: Settings' new lines
        if (g_window) {
            if (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) v.window_size = "full screen (F11 for a window)";
            else {
                int ww = 0, wh = 0;
                SDL_GetWindowSize(g_window, &ww, &wh);
                v.window_size = std::to_string(ww) + " x " + std::to_string(wh);
            }
        }
        if (const int blur = blur_section(); blur >= 0) v.game_blur = post_filter_on() ? 1 : 0;
        v.reverb = g_keys.reverb;
        v.ai_voices = text_voice::available() ? g_keys.ai_voices : -1;
        v.subtitles = ps2::subtitles_available() && subtitles_jp::loaded() ? g_keys.subtitles_jp : -1;
        v.key_prompts = std::getenv("PS2_PROMPT_FONT_KEY") ? g_keys.key_prompts : -1;
        v.black_bars = g_keys.black_bars;
        v.sharpen = g_keys.sharpen;
        parse_mouse_look();
        v.mouse_look = g_look_yaw.set ? g_keys.mouse_look : -1;
        v.camera_orbit = ps2::camera_orbit_available() ? g_keys.camera_orbit : -1;
        v.free_camera = ps2::free_camera_available() ? g_keys.free_camera : -1;
        v.head_follow = ps2::head_follow_available() ? g_keys.head_follow : -1;
        v.mouse_speed = g_keys.look_speed;
        v.mouse_invert_y = (g_keys.mouse_invert & 2) != 0;
        v.mouse_invert_x = (g_keys.mouse_invert & 1) != 0;
        v.mouse_wheel = g_keys.mouse_wheel;
        // v0.10.33: the rows that were on the game's Options screen only
        v.game_fov = keymap::game_field_of_view(ps2::g_options.widescreen);
        v.first_person_fov = ps2::first_view_available() ? std::max(0, g_keys.first_person_fov) : -1;
        v.first_person_body = ps2::first_view_available() ? g_keys.first_person_body : -1;
        v.first_person_toggle = ps2::first_view_available() ? g_keys.first_person_toggle : -1;   // v0.10.74
        v.first_person_walk = ps2::first_view_available() ? g_keys.first_person_walk : -1;
        v.drive_view = ps2::drive_steer_available() ? g_keys.drive_view : -1, v.car_windows = ps2::drive_steer_available() ? g_keys.car_windows : -1;
        v.camera_tilt = tilt_section() < 0 ? -1 : tilt_on() ? 1 : 0;
        v.drive_steer = ps2::drive_steer_available() ? g_keys.drive_steer : -1, v.boat_steer = ps2::drive_steer_available() ? g_keys.boat_steer : -1;
        v.drive_back = ps2::drive_back_available() ? g_keys.drive_back : -1;
        v.fog = g_keys.fog;
        v.wet_sheen = g_keys.wet_sheen ? 1 : 0;
        v.steady_speed = g_keys.steady_speed, v.steady_scale = g_steady_scale;
        v.rain_look = lens_rain::knows_when() ? (g_keys.rain_look ? 1 : 0) : -1;
        v.hand_light = ps2::hand_light_available() ? (g_keys.hand_light ? 1 : 0) : -1;
        v.crowd_cards = crowd_cards_available() ? (g_keys.crowd_cards ? 1 : 0) : -1;
        v.sound_quality = g_keys.sound_quality ? 1 : 0;
        v.sound_space = g_keys.sound_space;
        if (g_menu.on_keys_page()) {
            for (int a = 0; a < keymap::kChangeableCount; ++a) {
                std::string keys = keymap::keys_text(g_keys, a);
                // rawdanger-recomp v0.10.28: and the controller buttons that work it ("Pad: A")
                if (keymap::pad_bindable(a)) {
                    const std::string pad = keymap::pad_text(g_keys, a, pad_is_playstation());
                    std::string tagged;
                    for (std::size_t from = 0; !pad.empty() && from <= pad.size();) {
                        const std::size_t comma = pad.find(", ", from);
                        tagged += (tagged.empty() ? "" : ", ") + std::string("Pad ") + pad.substr(from, comma == std::string::npos ? std::string::npos : comma - from);
                        if (comma == std::string::npos) break;
                        from = comma + 2;
                    }
                    if (!tagged.empty()) keys = keys == "none" ? tagged : keys + ", " + tagged;
                }
                v.key_rows.push_back({keymap::action_label(a), keys});
            }
            v.key_note = g_key_note;
        }
        if (g_menu.on_achievements_page()) {
            int won = 0, all_points = 0;
            for (const achievements::Row &r : achievements::rows()) {
                quickmenu::Values::RecompRow row;
                row.label = r.title + (r.unofficial ? " (unofficial)" : "");
                row.state = r.unsupported ? "n/a" : !r.enabled ? "off" : (r.unlocked ? "* " : "") + std::to_string(r.points);
                row.live = r.unlocked || (r.enabled && !r.unsupported);
                // the badge: in colour once unlocked, grey until then (the RetroAchievements look)
                row.icon = r.unlocked ? menu_icon(r.icon, false) : menu_icon(r.icon_locked.empty() ? r.icon : r.icon_locked, r.icon_locked.empty() || !file_exists(r.icon_locked));
                if (!r.unlocked && row.icon == nullptr && !r.icon.empty()) row.icon = menu_icon(r.icon, true);
                row.detail = r.description + (r.unlocked ? "  (unlocked " + r.when + ")" : r.unsupported ? "  (cannot be checked here)" : "");
                all_points += r.points;
                if (r.unlocked) won += r.points;
                v.recomp_rows.push_back(row);
            }
            v.progress = all_points > 0 ? static_cast<float>(won) / static_cast<float>(all_points) : 0.f;
            g_menu.set_recomp_rows(static_cast<int>(v.recomp_rows.size()));
            v.recomp_note = achievements::loaded() ? std::to_string(achievements::unlocked_count()) + " of " + std::to_string(v.recomp_rows.size()) + " unlocked, " +
                                                         std::to_string(achievements::total_points(true)) + " of " + std::to_string(achievements::total_points(false)) + " points"
                                                   : "No achievement set: start the game from RawDangerPC.exe";
            if (!g_recomp_note.empty()) v.recomp_note = g_recomp_note;
            {   // v0.10.59: a note set in the last 4 s is fresh (the box shows it over the descriptions)
                static std::string seen;
                static Uint32 at = 0;
                if (g_recomp_note != seen) seen = g_recomp_note, at = SDL_GetTicks();
                v.recomp_note_fresh = !seen.empty() && SDL_GetTicks() - at < 4000;
            }
        } else if (g_menu.on_recomp_page()) {
            g_recomp_row_section.clear();
            for (std::size_t i = 0; i < recomp::sections().size(); ++i) {
                const recomp::Section &sec = recomp::sections()[i];
                if (sec.aspect169 && sec.live) continue;  // the widescreen switch lives on Settings > Display (one place only)
                if (static_cast<int>(i) == blur_section() || static_cast<int>(i) == tilt_section()) continue;  // the blur is on Settings > Picture, the tilt on Camera
                if (!sec.live) continue;  // rawdanger-recomp: fixes built in for good (no switch) are not shown (docs/ROADMAP.md lists them)
                g_recomp_row_section.push_back(i);
                quickmenu::Values::RecompRow row;
                row.label = sec.label;
                row.live = sec.live;
                row.state = sec.on ? "<  on  >" : "<  off >";
                v.recomp_rows.push_back(row);
            }
            // v0.9.5: the test switches live on their own tab (Settings > Debug), kept in every build for reports and tests
            const auto debug_row = [&](std::size_t kind, const std::string &label, const std::string &state, const std::string &detail = std::string()) {
                g_recomp_row_section.push_back(kind);
                quickmenu::Values::RecompRow row;
                row.label = label;
                row.live = true;
                row.state = state;
                row.detail = detail;   // (v0.10.57: shown under the list for the highlighted line)
                v.recomp_rows.push_back(row);
            };
            if (g_menu.on_debug_tab()) {
                // v0.10.57 (a note: "re-arrange debug toggles, it's not tidy"): in groups under a title each, a short name per line and
                // its whole description under the list for the highlighted line; the live map's settings went to Settings (the
                // game's Options), and the project's switches read at the start (PS2_..._LOG and the like) are here, for the next start
                v.recomp_rows.clear();
                g_recomp_row_section.clear();
                const auto on_off = [](bool on) { return std::string(on ? "<  on  >" : "<  off >"); };
                const auto group = [&](const std::string &title) {
                    g_recomp_row_section.push_back(kHeadingRow);
                    quickmenu::Values::RecompRow row;
                    row.label = title;
                    row.heading = true;
                    v.recomp_rows.push_back(row);
                };
                // -- what is on the screen, and reports
                group("SCREEN AND REPORTS");
                static const char *const kViews[] = {"<  the game's  >", "<  AO alone  >", "<  depth  >", "<  the hero's capsules  >"};
                debug_row(kViewRow, "View", kViews[std::clamp(ps2::debug_view(), 0, 3)], "Picture shown: the game's, the ambient occlusion alone, the depth, or the wet look's capsules");
                debug_row(kStatsRow, "Stats on screen", on_off(g_stats_on), "Stats on screen: pictures a second, CPU, GPU and the scene");
                if (debug_info().set) debug_row(kInfoRow, "Where am I", "show", "Where am I: the scene, camera, place and wetness, on the screen and in the log (for reports)");
                debug_row(kRecordAskRow, "F9: ask what is tested", on_off(g_keys.record_ask != 0), "F9 recordings: ask what is tested first (notes.txt)");
                debug_row(kRecordPicturesRow, "F9: keep the pictures", on_off(g_keys.record_pictures != 0), "F9 recordings: keep the pictures (off: a few MB, data and states only)");
                debug_row(kSlowWatchRow, "Slow watchdog", on_off(g_keys.slow_watch != 0),
                          "Slow watchdog: four slow seconds write a report (the state, slow.txt with the numbers and the map, gpu.txt with the graphics card's time per pass, a 5 s profile)");
                debug_row(kLowResRow, "Low resolution (tests)", on_off(g_keys.low_res != 0),
                          std::string("Low resolution for quick tests: 1x from the next start (now ") + std::to_string(g_scale_now == keymap::kScaleAuto ? 0 : g_scale_now) +
                              "x), the occlusion, effects and frame generation off at once");
                debug_row(kSavePicturesRow, "Save the next 6 pictures", "now", "Save the next 6 pictures as shown (with SMAA's and frame generation's maps; for reports)");
                // -- the hero
                if (debug_hero().set || ps2::hero_wetness() >= 0.0f || ps2::head_follow_available() || debug_steps().set) group("THE HERO");
                if (debug_hero().set && noclip_config().set)
                    debug_row(kNoclipRow, "Noclip", on_off(g_noclip.load()),
                              "Noclip: fly through walls (Ctrl+N; left stick along the camera, Space / R1 up, Left Ctrl / X / L1 down, L2 faster, R2 slower, PageUp / PageDown the speed)");
                if (debug_hero().set) {
                    debug_row(kHealRow, "Heal, warm and dry him", "now", "Heal, warm and dry the hero");
                    debug_row(kKeepRow, "Keep him healthy and warm", on_off(g_keep_hero), "Keep the hero healthy and warm");
                }
                if (ps2::hero_wetness() >= 0.0f || ps2::head_follow_available()) {
                    debug_row(kDryRow, "Dry his clothes", "now", "Dry the hero's clothes");
                    debug_row(kSoakRow, "Soak his clothes", "now", "Soak the hero's clothes");
                }
                if (ps2::head_follow_available()) {
                    const float f = ps2::wet_force();
                    debug_row(kWetForceRow, "Wet clothes: wetness", f < 0.0f ? "<  the game's  >" : "<  " + std::to_string(static_cast<int>(f * 100.0f + 0.5f)) + " %  >",
                              "Wet clothes: the wetness shown (the game's, or fixed to test)");
                    debug_row(kWetShowRow, "Wet clothes: capsules", on_off(ps2::wet_show()), "Wet clothes: show the hero's capsules (in blue)");
                }
                if (debug_steps().set)
                    debug_row(kStepsRow, "Game steps a second", g_force_vblanks == 0 ? "<  the build's  >" : "<  " + std::to_string(60 / g_force_vblanks) + "  >",
                              "Game steps a second (a test: forces the pace, the game's timings stay)");
                // -- the characters' bodies
                if (ps2::head_follow_available()) {
                    group("BODIES");
                    const float t = ps2::head_test();
                    debug_row(kAnimGainRow, "Body language: size", ps2::anim_gain() > 1.5f ? "<  x4  >" : "<  as made  >", "Body language: the layers' size (x4 to see them)");
                    debug_row(kHeadTestRow, "Head follows: fixed turn", t == 0.0f ? "<  off  >" : "<  " + std::to_string(static_cast<int>(std::lround(t * 57.29578f))) + " deg  >",
                              "Head follows camera: the head held at a fixed turn (a test)");
                    static const char *const kSoftModes[] = {"<  off  >", "<  on  >", "<  nearest held up  >", "<  everyone held up  >", "<  nearest shaken  >"};
                    debug_row(kSoftRow, "Soft-body areas", kSoftModes[std::clamp(ps2::soft_mode(), 0, 4)],
                              "Soft regions (a bust's sides, long hair; with Body language on): held up flicks the regions 20 cm up every half second, shaken kicks the springs");
                    static const char *const kFaceModes[] = {"<  off  >", "<  on  >", "<  each in turn  >"};
                    debug_row(kFaceRow, "Faces", kFaceModes[std::clamp(ps2::face_mode(), 0, 2)],
                              "Faces (the heads' own expressions; with Body language on): each in turn shows frown, eyes shut, worry, mouth wide, mouth half open, a second each");
                    debug_row(kSoftMarkRow, "Soft body: test on the nearest", "now", "Soft regions: give the nearest character's model a bust (again: take it away)");
                    debug_row(kSoftLogRow, "Soft body: log", on_off(ps2::soft_log()), "Soft regions: each model, region and swing in the log");
                }
                // -- places
                group("PLACES");
                if (ps2::warp_available()) {   // v0.10.42: the warp (system.cpp warp)
                    const std::vector<ps2::WarpMap> maps = ps2::warp_maps();
                    if (!maps.empty()) {
                        g_warp_pick = std::min(g_warp_pick, maps.size() - 1);
                        const ps2::WarpMap &m = maps[g_warp_pick];
                        debug_row(kWarpRow, "Warp: map " + std::to_string(g_warp_pick + 1) + " of " + std::to_string(maps.size()), "< " + m.name + " >",
                                  "Warp: the map (" + std::to_string(g_warp_pick + 1) + " of " + std::to_string(maps.size()) + ", the game's own table)");
                        debug_row(kWarpGateRow, "Warp: gate", "< " + std::to_string(g_warp_gate) + " >", "Warp: the gate (where in the map; 0 the first, -1 the map's own start)");
                        const int st = ps2::warp_state();
                        debug_row(kWarpGoRow, std::string("Warp: go") + (st >= 1 && st <= 4 ? " (under way)" : st == 9 ? " (last: not from the game)" : st == 8 ? " (last: no map select)" : ""), "go",
                                  "Warp: go (from the game itself; the map loads as from the developers' map select)");
                    }
                }
                if (debug_scenes().set) {
                    if (debug_scenes().mapsel) debug_row(kMapSelRow, "Developers' map select", "open", "Developers' map select (on the disc; F7)");
                    if (debug_scenes().debug) debug_row(kDebugRow, "Developers' debug menu", "open", "Developers' debug menu (on the disc; Shift+F7)");
                }
                if (debug_hero().set && debug_text_config().set)   // v0.10.29
                    debug_row(kDebugTextRow, "Developers' debug text", on_off(g_debug_text), "Developers' debug text: the camera's direction, the rail walkers' nodes and speed, as the game prints them");
                if (debug_hero().set && debug_models_config().set)   // v0.10.29
                    debug_row(kDebugModelsRow, "Developers' debug models", on_off(g_debug_models), "Developers' debug models: the map's collision, water and event triggers drawn over the world");
                {   // v0.10.41: the game's culling (docs/GRAPHICS.md "How the game culls")
                    std::uint64_t tests = 0, hidden = 0;
                    ps2::cull_counts(tests, hidden);
                    static const char *const kCullWords[4] = {"<  the game's  >", "<  generous  >", "<  edges kept  >", "<  nothing in front  >"};
                    debug_row(kCullRow, "Culling", kCullWords[std::clamp(ps2::cull_mode(), 0, 3)],
                              "Culling: boxes left out " + std::to_string(hidden) + " of " + std::to_string(tests) +
                                  " tests (edges kept: the characters never at the screen's sides; nothing in front: a test, no box in front of the camera left out)");
                }
                // -- light and HUD
                group("LIGHT AND HUD");
                {
                    unsigned long long lit = 0, other = 0;
                    ps2::char_light_counts(lit, other);
                    debug_row(kCharLightRow, "Character lighting", g_keys.char_light ? "<  soft  >" : "<  game  >",
                              "Character light: the skinned characters lit again, gentler into the shade (" + std::to_string(lit) + " batches lit, " + std::to_string(other) + " checked and left)");
                    debug_row(kRimLightRow, "Rim light", std::string("<  ") + (g_keys.rim_light == 2 ? "strong" : g_keys.rim_light == 1 ? "soft" : "off") + "  >",
                              "Rim light: the characters' edges lit by the room from behind and the side (" + std::to_string(ps2::rim_light_count()) + " batches)");
                    debug_row(kWetSheenRow, "Wet shine", on_off(g_keys.wet_sheen != 0),
                              "Wet shine: the player's clothes glisten as they get wet (with Wet clothes; " + std::to_string(ps2::wet_sheen_count()) + " of his batches given it)");
                }
                // v0.10.69: (these three read out whole sentences: they stand in the text under the list, not on the line, where they ran over its name)
                debug_row(kLensWaterRow, "Water at the camera", "read below", "Water: " + lens_rain::water_text());
                debug_row(kUiWeatherRow, "Weather on map and HUD", "read below", "On the map and the HUD: " + lens_rain::ui_text());
                debug_row(kLensNearRow, "Effects at the camera", "read below", "Effects " + lens_rain::near_text());
                if (ps2::hud_fade_known()) {
                    debug_row(kHudRow, "Show the HUD", std::string("< ") + keymap::hud_word(g_keys.hud_show) + " >",
                              "Dynamic HUD: the game's HUD fades while the hero stands still, dry and warm (now " + std::to_string(static_cast<int>(dynhud::g_fade * 100.0f + 0.5f)) +
                                  " %; a scene plays: " + (dynhud::scene_playing() ? "yes" : "no") + ", driving: " + (dynhud::driving() ? "yes" : "no") + ")");
                    debug_row(kHudShapeRow, "HUD shape", g_keys.hud_shape ? "<  4:3  >" : "< stretched >",
                              std::string("HUD shape: in widescreen the HUD's pieces narrowed to 3/4 towards their edge (") +
                                  (ps2::g_options.widescreen ? "the picture is 16:9 now" : "the picture is 4:3 now: nothing to do") + ")");
                }
                {   // v0.10.70
                    std::uint64_t steps = 0, passes = 0;
                    ps2::pixel_op_counts(steps, passes);
                    debug_row(kPixelOpsRow, "Full-screen steps together", on_off(ps2::pixel_ops()),
                              "The PlayStation 2's full-screen tricks done together: " + std::to_string(steps) + " steps in " + std::to_string(passes) + " passes so far (the same picture, less work for the graphics card)");
                    {   // v0.10.72
                        static std::uint64_t ns0 = 0, n0 = 0;
                        static double ms = 0.0;
                        std::uint64_t ns = 0, n = 0;
                        ps2::late_present_time(ns, n);
                        if (n >= n0 + 60) ms = static_cast<double>(ns - ns0) / 1e6 / static_cast<double>(n - n0), ns0 = ns, n0 = n;
                        char wait[32];
                        std::snprintf(wait, sizeof wait, "%.1f ms", ms);
                        debug_row(kLatePresentRow, "Wait for the screen beside the drawing", on_off(ps2::late_present()),
                                  std::string("On: the next picture is drawn while this one waits for the screen (") + wait + " a picture now). Off: one after the other, as before");
                        debug_row(kPictureQueueRow, "Pictures waiting for the screen", "<  " + std::to_string(ps2::picture_queue()) + "  >", "2: the least delay. 3 or 4: steadier when the graphics card is at its limit, a little later");
                        int view = 0, most = 16;   // v0.10.73
                        bool aside = true;
                        ps2::temporal_aa_debug(view, most, aside);
                        static const char *const kTaaViews[] = {"<  the picture  >", "<  how many mixed  >", "<  the moves  >", "<  not mixed  >"};
                        const std::string needs = ps2::temporal_aa() ? "" : " (Anti-aliasing: temporal is off now)";
                        debug_row(kTaaViewRow, "Temporal AA: show", kTaaViews[std::clamp(view, 0, 3)], "How many pictures are in each pixel (green: all), which way each moved, or the newest picture alone" + needs);
                        debug_row(kTaaHoldRow, "Temporal AA: pictures mixed", "<  " + std::to_string(most) + "  >", "More: smoother when still. Fewer: sharper and quicker to follow" + needs);
                        debug_row(kTaaAsideRow, "Temporal AA: 3D drawn aside", on_off(aside), "Each picture a fraction of a pixel aside: what smooths the edges. Off: only what shimmers is calmed" + needs);
                        debug_row(kWipeMapRow, "Clean the map now", "now", "Wipes the stains, dust and soot off the live map");
                    }
                    debug_row(kExactCopyRow, "Finished picture line for line", on_off(ps2::exact_copy()),
                              "On: every finished line goes to the screen as it is. Off: the game's own copy, 448 lines stretched over 449 and blended (blurry)");
                    if (ps2::hand_light_available()) {
                        const int mm = static_cast<int>(ps2::hand_light_smooth() * 1000.0f + 0.5f);
                        debug_row(kLampSmoothRow, "Lamp light: rounding of surfaces", mm < 5 ? std::string("off") : std::to_string(mm / 10) + " cm",
                                  "How far the lamps' light rounds the flat triangles of people and things (off: every triangle shows)");
                    }
                }
                // -- frame generation
                group("FRAME GENERATION");
                {
                    static const char *const kFrameViews[] = {"<  the picture  >", "<  gaps  >", "<  depth moved  >", "<  bones  >", "<  moving things  >", "<  the HUD kept  >"};
                    debug_row(kFrameViewRow, "Generated frames show", kFrameViews[std::clamp(ps2::frame_generation_view(), 0, 5)],
                              "Frame generation: what the made pictures show (the picture; gaps in magenta and cyan; depth moved; bones, a colour each; moving things; the HUD kept, green)");
                    debug_row(kFrameLogRow, "Log every step", on_off(ps2::frame_generation_log()), "Frame generation: each step in the log");
                    debug_row(kFrameHudRow, "HUD in generated frames", ps2::frame_generation_hud_mask() ? "<  own pixels  >" : "<  kept whole  >",
                              "Frame generation: the HUD's boxes (only its own pixels stay, or kept whole)");
                    debug_row(kFrameFillRow, "Gaps behind moving objects", ps2::frame_generation_fill_before() ? "<  step before  >" : "<  from beside  >",
                              "Frame generation: the gaps behind what moved aside (from the step before, or stretched from beside)");
                    debug_row(kFrameObjectsRow, "Move moving objects", on_off(ps2::frame_generation_objects()), "Frame generation: move the things that moved (not characters)");
                    debug_row(kFrameObjectsListRow, "Log moving objects", on_off(ps2::frame_generation_objects_list()), "Frame generation: each moved thing in the log");
                }
                // -- the graphics card
                group("GPU");
                {
                    unsigned long long shown = 0, skipped = 0;
                    ps2::present_skip_counts(shown, skipped);
                    debug_row(kPresentSkipRow, "Skip unchanged pictures", on_off(ps2::present_skip()),
                              "Skip pictures the game did not change (" + std::to_string(skipped) + " skipped, " + std::to_string(shown) + " shown)");
                }
                for (int n = 0; n < 4; ++n) {
                    static const char *const kShort[4] = {"Uploads in 8 x 8 squares", "Snapshot cut to pages read", "DXC sums as fma()", "2D edge clamp, upscaled"};
                    debug_row(kGpuSwitchRow0 - static_cast<std::size_t>(n), kShort[n], !ps2::gpu_switch_applies(n) ? "  n/a  " : on_off(ps2::gpu_switch(n)), kGpuSwitchText[n]);
                }
                debug_row(kPreOrderRow, "Palettes after uploads", on_off(ps2::gpu_switch(4)), "GPU: palette loads after the uploads (fewer dispatches; off: in the game's order)");
                debug_row(kTileThreadRow, "Tile lists on a helper thread", std::string("<  ") + (g_keys.tile_thread == 1 ? "on" : g_keys.tile_thread == 2 ? "off" : "auto") + "  >",
                          std::string("GPU: build the tile lists on a helper thread, from the next start (auto: on with Linux, off with Windows; now ") +
                              (g_tile_thread_started ? g_tile_thread_started : "auto") + ")");
                debug_row(kSubmitThreadRow, "Submit on a helper thread", std::string("<  ") + (g_keys.submit_thread == 1 ? "on" : g_keys.submit_thread == 2 ? "off" : "auto") + "  >",
                          "GPU: hand each picture to the graphics card on a helper thread, from the next start (auto: on from 12 logical processors)");
#ifdef PS2_GPU
                if (g_gpu_present) debug_row(kBenchRow, "Measure one frame", "measure", "GPU: measure one frame's work (by kind and per draw, into the log)");
                if (g_gpu_present && ps2::texture_replacing()) {
                    unsigned packs = 0, pictures = 0, dumped = 0, streamed = 0;
                    ps2::texture_counts(packs, pictures, dumped, streamed);
                    group("TEXTURES");
                    debug_row(kTexPackRow, "Texture packs", on_off(ps2::texture_packs()),
                              "Texture packs (" + std::to_string(packs) + " packs, " + std::to_string(pictures) + " pictures, " + std::to_string(streamed) + " loaded)");
                    debug_row(kTexReloadRow, "Read the packs again", "now", "Texture packs: read the folder again (a pack added or changed)");
                    debug_row(kTexDumpRow, "Dump textures", on_off(ps2::texture_dump()), "Dump the textures the game draws, to make a pack (" + std::to_string(dumped) + " so far)");
                }
#endif
                // -- texts and voices
                group("TEXTS AND VOICES");
                debug_row(kGameMessageRow, "Show a message", "< show >",
                          "Messages: show one in the game's own window (" + std::to_string(ps2::game_messages_shown()) + " shown" +
                              (ps2::game_messages_waiting() ? ", " + std::to_string(ps2::game_messages_waiting()) + " waiting for the window" : std::string()) + ")");
                if (text_voice::available()) {
                    debug_row(kTextVoiceRow, "Extra voices", on_off(text_voice::on()),
                              "Dub of unvoiced lines (dub\\final_text: " + std::to_string(text_voice::played()) + " played, " + std::to_string(text_voice::missing()) + " with no dub yet)");
                    debug_row(kTextVoiceLogRow, "Extra voices: log each key", on_off(text_voice::log()), "Dub of unvoiced lines: each line's key in the log");
                }
                if (subtitles_jp::loaded())
                    debug_row(kSubTestRow, "Japanese subtitle test", g_sub_test ? subtitles_jp::name_at(g_sub_test - 1) : std::string("show"),
                              "Subtitles: show a Japanese line for 6 s (each press the next)");
                debug_row(kSubLogRow, "Log subtitles", on_off(ps2::subtitle_log()), "Subtitles: each line handed to a text box in the log (its voice's name, or none)");
                // -- switches read at the start
                group("FROM THE NEXT START");
                for (std::size_t n = 0; n < std::size(kHiddenSwitches); ++n) {
                    const bool on = debug_env_has(kHiddenSwitches[n].env);
                    const bool now = ps2::os::env(kHiddenSwitches[n].env) != "";
                    debug_row(kHiddenRow0 - n, kHiddenSwitches[n].label, on_off(on) + (on != now ? " *" : ""),
                              std::string(kHiddenSwitches[n].detail) + " (" + kHiddenSwitches[n].env + (now ? ", on in this run" : ", off in this run") + ")");
                }
            }
            else {
                // v0.10.57 (a note: "I can't find the minimap options"): the live map's settings on Settings > Game, under their own title
                // (they are in the game's Options too); Enter or the arrows step each one round
                const auto on_off = [](bool on) { return std::string(on ? "<  on  >" : "<  off >"); };
                g_recomp_row_section.push_back(kHeadingRow);
                {
                    quickmenu::Values::RecompRow row;
                    row.label = "LIVE MAP";
                    row.heading = true;
                    v.recomp_rows.push_back(row);
                }
                const keymap::Config &k = g_keys;
                debug_row(kLiveMapRow, "Live map", "<  " + std::string(keymap::live_map_size_word(k.live_map)) + "  >", "Live map: the map screen's page in a corner (M opens the map), its size or off");
                debug_row(kLiveMapZoomRow, "Live map scale", std::string(k.live_map_zoom == 1 ? "<  1:1  >" : k.live_map_zoom == 2 ? "<  3/4  >" : "<  1/2  >"),
                          "Live map scale: 1:1 is the map screen's own");
                debug_row(kLiveMapCornerRow, "Live map corner", "<  " + std::string(keymap::live_map_corner_word(k.live_map_corner)) + "  >", "Live map corner: where it is on the screen");
                debug_row(kLiveMapOpacityRow, "Live map opacity", "<  " + std::to_string(k.live_map_opacity) + " %  >", "Live map opacity: how see-through it is (40 to 100 %)");
                debug_row(kLiveMapNameRow, "Live map title", on_off(k.live_map_name != 0), "Live map name: the floor's name in a bar along its top");
                debug_row(kLiveMapPaperRow, "Live map paper", std::string(k.live_map_paper ? "<  shown  >" : "<  hidden  >"), "Live map paper: the paper sheet behind the map, or the drawing alone");
                debug_row(kLiveMapNotesRow, "Live map note slips", std::string(k.live_map_notes ? "<  shown  >" : "<  hidden  >"), "Live map note strips: the strip of note paper at each note and point of interest (their names stay)");
                debug_row(kLiveMapSavesRow, "Live map save points", std::string(k.live_map_saves ? "<  all  >" : "<  found  >"), "Live map survival points: once he has been near them, or every one the game marks");
                debug_row(kLiveMapLabelsRow, "Live map place names", on_off(k.live_map_labels != 0), "Live map notes' names: each point's name beside its note (\"Table 9\", \"Kitchen\"), as the map screen names it");
                if (k.live_map_labels) {
                    debug_row(kLiveMapLabelLookRow0, "Names' size", "<  " + live_map_label_text(0) + "  >", "Live map names' size: small, normal, large or huge");
                    debug_row(kLiveMapLabelLookRow0 - 1, "Names' colour", "<  " + live_map_label_text(1) + "  >", "Live map names' colour: paper, white, yellow, orange, green or cyan");
                    debug_row(kLiveMapLabelLookRow0 - 2, "Names' style", "<  " + live_map_label_text(2) + "  >", "Live map names' style: on a dark band, outlined, or with a shadow");
                    debug_row(kLiveMapLabelLookRow0 - 3, "Names shown", "<  " + live_map_label_text(3) + "  >", "Live map names shown: every one on the sheet, or only those within so many metres of the hero");
                }
                debug_row(kLiveMapShowRow, "Show the live map", std::string(k.live_map_show ? "<  moving  >" : "<  always  >"), "Live map shows: while the hero moves, or always");
                if (k.live_map_show)
                    debug_row(kLiveMapStaysRow, "Live map stays for", "<  " + std::to_string(k.live_map_after) + " s  >", "Live map stays: the seconds it stays once he stops");
                debug_row(kLiveMapScenesRow, "Live map in cutscenes", on_off(k.live_map_events != 0), "Live map in scenes: also while the game plays a scene");
                debug_row(kLiveMapCarRow, "Live map while driving", on_off(k.live_map_car != 0), "Live map driving: also while driving");
                debug_row(kLiveMapTurnRow, "Live map turns", std::string(k.live_map_turn ? "<  with the hero  >" : "<  north up  >"), "Live map turns: with the hero, or north up");
                debug_row(kLiveMapAllRow, "Live map rooms", std::string(livemap::g_all ? "<  every part  >" : "<  found  >"),
                          "Live map floor parts: the parts found (as the game's map screen), or every part of the floor");
            }
            g_menu.set_recomp_rows(static_cast<int>(v.recomp_rows.size()));
            {
                std::vector<char> headings;
                for (const quickmenu::Values::RecompRow &r : v.recomp_rows) headings.push_back(r.heading ? 1 : 0);
                g_menu.set_recomp_headings(std::move(headings));
            }
            v.recomp_note = g_recomp_note;
            {   // v0.10.59: a note set in the last 4 s is fresh (the box shows it over the descriptions)
                static std::string seen;
                static Uint32 at = 0;
                if (g_recomp_note != seen) seen = g_recomp_note, at = SDL_GetTicks();
                v.recomp_note_fresh = !seen.empty() && SDL_GetTicks() - at < 4000;
            }
            if (g_menu.on_debug_tab() && g_recomp_note.empty())
                v.recomp_note = v.recomp_rows.empty() ? "No test switches in this game" : "Test switches, kept in every build for reports";
        }
        if (g_boxed) {
            // v0.10.36: the page goes to the game's pause box: its lines (10 at a time, scrolled with the cursor), the title, the help
            const std::vector<quickmenu::Menu::Line> lines = g_menu.lines(v);
            const int n = static_cast<int>(lines.size()), sel = std::clamp(g_menu.selected(), 0, std::max(0, n - 1));
            constexpr int kShown = 7;
            if (sel < g_boxed_top) g_boxed_top = sel;
            if (sel >= g_boxed_top + kShown) g_boxed_top = sel - kShown + 1;
            g_boxed_top = std::clamp(g_boxed_top, 0, std::max(0, n - kShown));
            std::vector<std::string> text, help;
            for (int i = g_boxed_top; i < std::min(n, g_boxed_top + kShown); ++i) {
                // v0.10.40: the box's line is the name and its value; a note in brackets after the value ("(pictures between...)")
                // goes to the help line instead (the long lines made the box as wide as the screen and its letters small)
                std::string t = lines[static_cast<std::size_t>(i)].text, note;
                if (const std::size_t close = t.rfind('>'); close != std::string::npos) {
                    const std::size_t open = t.find('(', close);
                    if (open != std::string::npos) {
                        note = t.substr(open);
                        if (note.size() > 2 && note.front() == '(' && note.back() == ')') note = note.substr(1, note.size() - 2);
                        t.erase(open);
                    }
                }
                while (!t.empty() && t.back() == ' ') t.pop_back();
                text.push_back(t);
                std::string h = i == sel && !v.recomp_note.empty() && lines[static_cast<std::size_t>(i)].help.empty() ? v.recomp_note : lines[static_cast<std::size_t>(i)].help;
                if (h.empty() && !note.empty()) h = note;
                help.push_back(h);
            }
            std::string title = g_menu.title();
            if (g_boxed_row == 3 && g_menu.on_debug_tab()) title = "DEBUG";
            if (n > kShown) title += "   " + std::to_string(sel + 1) + "/" + std::to_string(n);   // (v0.10.40: in place of the ^ and v marks)
            if (!g_recomp_note.empty() && sel - g_boxed_top < static_cast<int>(help.size())) help[static_cast<std::size_t>(sel - g_boxed_top)] = g_recomp_note;
            if (!g_notice_text.empty() && static_cast<Sint32>(g_notice_until - SDL_GetTicks()) > 0 && sel - g_boxed_top < static_cast<int>(help.size()))
                help[static_cast<std::size_t>(sel - g_boxed_top)] = g_notice_text;   // what a change did, on the box's help line
            ps2::set_pause_page(true, title, text, help, sel - g_boxed_top);
            g_menu_picture = {};   // nothing of the window's own over the game: the box is the page
        } else g_menu.draw(w, h, v, g_menu_picture);
    } else if (!nopt::g_value_text.empty()) {
        note_over = !g_note_text.empty();   // v0.10.33: a note (REC, a setting changed) goes over them, not in their place
        // v0.10.3: the PC rows' spinner values, where the game's list puts them (the game's picture in the window: its shape fitted)
        const float aspect = ps2::g_options.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
        const float vw = std::min(static_cast<float>(w), h * aspect), vh = vw / aspect;
        const float ox = (w - vw) * 0.5f, oy = (h - vh) * 0.5f, kx = vw / 640.0f, ky = vh / 448.0f;
        std::vector<quickmenu::Menu::NativeValue> values;
        for (const nopt::ValueText &v : nopt::g_value_text)
            values.push_back({static_cast<int>(ox + v.x * kx), static_cast<int>(oy + v.y * ky), static_cast<int>((v.left ? 28 : 24) * ky), v.text, v.left, v.colour,
                              static_cast<int>(v.max_w * kx)});
        quickmenu::Menu::draw_native_values(values, g_menu_picture);
        g_values_painted = w > 0 && h > 0;
    } else if (g_native_hint && g_native_label) {
        note_over = !g_note_text.empty();
        // the label of the game's line, where the game draws its words (the game's picture in the window: its shape fitted)
        const float aspect = ps2::g_options.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
        const float vw = std::min(static_cast<float>(w), h * aspect), vh = vw / aspect;
        const float ox = (w - vw) * 0.5f, oy = (h - vh) * 0.5f, kx = vw / 640.0f, ky = vh / 448.0f;
        quickmenu::Menu::draw_native_label(static_cast<int>(ox + g_native_row.x0 * kx), static_cast<int>(oy + g_native_row.y0 * ky),
                                           static_cast<int>((g_native_row.x1 - g_native_row.x0) * kx), static_cast<int>((g_native_row.y1 - g_native_row.y0) * ky),
                                           g_native_label_selected, "PC settings", g_menu_picture);
    } else if (g_native_hint) {
        note_over = !g_note_text.empty();
        std::string key = "SELECT";
        if (!g_keys.inputs[keymap::Select].empty()) key += " / " + keymap::input_name(g_keys.inputs[keymap::Select].front());
        quickmenu::Menu::draw_native_hint(w, h, key + "   PC settings", g_menu_picture);
    } else if (g_debug_menu_on.load(std::memory_order_relaxed)) {
        quickmenu::Menu::draw_debug_menu(w, h, g_debug_cursor.load(), g_menu_picture);
    } else if (g_toast) {
        quickmenu::Menu::draw_toast(w, h, "ACHIEVEMENT UNLOCKED", g_toast_title, g_toast_icon, g_toast_w, g_toast_h, g_menu_picture);
    } else if (std::string tip_title; g_note_text.empty() && !g_stats_on && !debug_tip_rows(tip_title).empty()) {
        quickmenu::Menu::draw_keys_on_screen(w, h, debug_tip_rows(tip_title), "", g_menu_picture, tip_title);   // v0.10.22: the debug tips
    } else if (g_note_text.empty() && g_stats_on) {
        quickmenu::Menu::draw_keys_on_screen(w, h, g_stats_rows, "", g_menu_picture, "STATS   (Settings > Debug)");   // v0.9.6: the stats in the keys' place
    } else if (g_note_text.empty() && livemap::showing() && !keys_on_screen_now()) {
        quickmenu::Menu::draw_live_map(w, h, livemap::g_view, g_menu_picture);   // v0.10.28: the live map in its corner
    } else if (g_note_text.empty() && keys_on_screen_now()) {
        // rawdanger-recomp: the keys at the left (F10); a note or an achievement takes the place for its few seconds
        quickmenu::Menu::draw_keys_on_screen(w, h, keymap::screen_rows(g_keys, g_keys.mouse_look != 0 && g_look_yaw.set), "", g_menu_picture);
    } else {
        quickmenu::Menu::draw_note(w, h, g_note_text, g_menu_picture);
        // v0.10.29: a note (the recording's "REC", a setting just changed) no longer hides the live map: both are drawn
        if (livemap::showing() && !keys_on_screen_now()) {
            quickmenu::Picture map;
            quickmenu::Menu::draw_live_map(w, h, livemap::g_view, map);
            merge_picture(g_menu_picture, map);
        }
    }
    if (note_over) {   // v0.10.33: the game's own screens' PC words stay while a note shows (they vanished while F9 recorded)
        quickmenu::Picture note;
        quickmenu::Menu::draw_note(w, h, g_note_text, note);
        merge_picture(note, g_menu_picture);
        g_menu_picture = std::move(note);
    }
    if (g_rec_prompt && (g_menu.is_open() || g_debug_menu_on.load(std::memory_order_relaxed))) {   // v0.10.65: over the menus too
        quickmenu::Picture note;
        quickmenu::Menu::draw_note(w, h, g_note_text, note);
        if (g_menu_picture.rgba.empty()) g_menu_picture = std::move(note);
        else merge_picture(note, g_menu_picture), g_menu_picture = std::move(note);
    }
    add_subtitle_picture(w, h, g_menu_picture);
    const quickmenu::Picture &p = g_menu_picture;
    if (g_gpu_present) {
        show_panel(&p);
        return;
    }
    if (!g_renderer) return;
    if (!g_menu_texture || g_menu_texture_w != p.width || g_menu_texture_h != p.height) {
        if (g_menu_texture) SDL_DestroyTexture(g_menu_texture);
        // ABGR8888 is a packed format: red in the low byte of the 32-bit value, as the panel is made
        g_menu_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, p.width, p.height);
        if (g_menu_texture) SDL_SetTextureBlendMode(g_menu_texture, SDL_BLENDMODE_BLEND);
        g_menu_texture_w = p.width;
        g_menu_texture_h = p.height;
    }
    if (g_menu_texture) SDL_UpdateTexture(g_menu_texture, nullptr, p.rgba.data(), p.width * 4);
}

// the SDL renderer: the panel on top of the game's picture, in window pixels (the game's picture is drawn with a logical size)
void draw_menu_sdl() {
    if (!g_overlay_on || !g_menu_texture) return;
    int lw = 0, lh = 0;
    SDL_RenderGetLogicalSize(g_renderer, &lw, &lh);
    SDL_RenderSetLogicalSize(g_renderer, 0, 0);
    const SDL_Rect place{g_menu_picture.x, g_menu_picture.y, g_menu_picture.width, g_menu_picture.height};
    SDL_RenderCopy(g_renderer, g_menu_texture, nullptr, &place);
    if (lw && lh) SDL_RenderSetLogicalSize(g_renderer, lw, lh);
}

// the last picture once more, with the panel as it is now: the game sends no new ones while it waits
void menu_show_again() {
    g_menu_redraw = false;
#ifdef PS2_GPU
    if (g_gpu_present) {
        if (const ps2::gs::Backend *b = ps2::gs::backend()) b->present_again();
        else ps2::gs::gpu::present_again();
        return;
    }
#endif
    if (!g_renderer || !g_texture) return;
    SDL_RenderClear(g_renderer);
    SDL_RenderCopy(g_renderer, g_texture, nullptr, nullptr);
    draw_menu_sdl();
    SDL_RenderPresent(g_renderer);
}

void open_menu(const char *why) {
    if (g_menu.is_open()) return;
    reload_keys_if_changed();
    g_note_text.clear();
    g_key_note.clear();
    g_volume_drag = false;
    g_menu.open();
    g_menu.set_key_rows(keymap::kChangeableCount);
    // rawdanger-recomp: the game goes on behind the menu (keys.ini menu_game_runs, on by default) unless the window went to the
    // background (Pause in background): then it waits
    // (v0.10.36: never for the pause box's pages: the box draws them, so the game has to run; it is paused in its own box anyway)
    const bool hold = (!g_keys.menu_game_runs || std::strcmp(why, "the window went to the background") == 0) && std::strncmp(why, "the pause box", 13) != 0;
    g_menu_hold.store(hold, std::memory_order_release);
    g_menu_opened_ticks = SDL_GetTicks();
    SDL_SetRelativeMouseMode(SDL_FALSE);  // the pointer can click the entries
    SDL_ShowCursor(SDL_ENABLE);
    if (g_notice_text == kStartNotice) {
        g_notice_text.clear();
        refresh_title();
    }
    std::fprintf(stderr, "[menu] the quick menu opens (%s) at frame %llu; the game %s\n", why, static_cast<unsigned long long>(ps2::frames_run()), hold ? "waits" : "goes on");
    if (hold) perf::pause(true);
    menu_paint();
}

void close_menu(const char *why) {
    if (g_menu.native()) quickmenu::set_skin(g_skin_chosen);   // the game's look was borrowed for this page only
    if (g_boxed) {   // v0.10.36: the pause box's page closes: the box's own list, its cursor on the row that opened the page
        g_boxed = false;
        ps2::set_pause_page(false, {}, {}, {}, 0);
        g_boxed_back_row = g_boxed_row;
    }
    if (!g_menu.is_open()) return;
    g_menu.close();
    g_slow_watch.reset();
    for (bool &blocked : g_block_input) blocked = true;
    menu_paint();  // takes the panel away (shown at once, before the game's next picture)
    SDL_ShowCursor(SDL_DISABLE);
    apply_mouse_mode();
    std::fprintf(stderr, "[menu] the quick menu closes (%s) after %.1f s; the game goes on\n", why, (SDL_GetTicks() - g_menu_opened_ticks) / 1000.0);
    if (g_menu_hold.load()) perf::pause(false);
    g_menu_hold.store(false, std::memory_order_release);
}

void close_menu_if_open(const char *why) { close_menu(why); }

// the scene asked for, written again each pass until the game is in it (the game's own pause holds its scene switch) or 3 s pass
std::uint32_t g_scene_request = 0;
Uint32 g_scene_request_until = 0;
std::uint32_t g_scene_before_debug = 0;

void open_debug_scene(bool map_select) {
    const DebugScenes &d = debug_scenes();
    if (!d.set || (map_select && !d.mapsel) || (!map_select && !d.debug)) return;
    const std::uint32_t target = map_select ? d.mapsel : d.debug;
    const std::uint32_t now = ps2::ld32(d.address - 4);   // the scene the game runs (Raw Danger: just before the next-scene word)
    if (g_menu.is_open()) close_menu(map_select ? "Map select" : "Debug menu");
    if (now == target) return;
    if (d.from && now != d.from) {
        set_notice(map_select ? "Map select: from the game itself (not the menus or the title)" : "Debug menu: from the game itself");
        return;
    }   // already there (it has no way out but loading a map: going back to the game scene leaves it running)
    g_scene_before_debug = now;
    g_scene_request = target;
    set_notice(map_select ? "Map select: Up / Down the area, Left / Right the map, L1 / R1 (or - / +) the gate, Cross loads the map"
                          : "Debug menu: up/down a line, Cross or Circle chooses (Sound test does nothing on the released game)");
    g_scene_request_until = SDL_GetTicks() + 3000;
    ps2::st32(d.address, g_scene_request);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// rawdanger-recomp: PC rows inside the game's own Options list. The game's list (OPTION.BIN, the Options screen of the title and of
// the in-game menu) draws its rows from a table of records (0x73C8A0, 0x11C bytes each): a value row has a get and a set function,
// how many values it has, its help line, and the pictures it draws (label, the cursor's bar, each value white, and the picked
// one dark on a glow). The game handles the cursor, Left / Right, the sounds and the help line itself. Here a new table is built in
// memory the game does not use (0x80000-0xFFFFF), with its rows plus ours, and the list's table pointer and row count point to it:
//   Vibration, Sound, [Resolution, Anti-aliasing, Cutscene bars, Lens rain, Mouse look], Screen color/brightness, Configuration,
//   Default Setting, EXIT   ("Adjust screen position" is left out: a PC screen needs none)
// Our rows' get and set functions are host functions the game calls (ps2::register_host_call); their words are pictures painted
// into the game's own label sheet (tools/rd_options.py: a texture override of the sheet, rows 276-511 of its 512 x 512 upload),
// placed by PS2_NATIVE_OPTIONS_ART. The rows are 30 pixels apart (50 in the game) to fit; each row carries its bar (the page's
// seven fixed bars are moved off the screen). PS2_NATIVE_OPTIONS=1 turns it on (the launcher: US program and Enhanced Edition).
namespace nopt {
// The game's Options list (OPTION.BIN, at 0x738600 in the US program) draws seven rows from a table of 0x11C-byte records at
// 0x73C8A0: a value row has its getter at +4, its setter at +8 (called with the value's index), its count at +0x10 and its help
// line at +0x1C; then sprites (index, (y << 16) | x, colour) for the label (+0x38, highlighted +0x50), the cursor (+0x44), the
// row's bar (+0x2C) and per value the white word (+0x8C + 12 v), the glow under the value in force (+0xBC + 12 v) and its dark
// word (+0xEC + 12 v). Here the list gets every PC setting as rows of its own, with records the game reads like its own: the
// getters and setters are host calls (engine patch 0021), the words are sprites of the Options pictures (tools\rd_options.py
// paints them). A value with more than two steps is a spinner: three values "<", the value now, ">" (the game moves to the
// first or the third, the host steps and the game is back on the middle). Eleven rows show at once; the list scrolls as the
// cursor nears the top or the bottom (the game's table is the eleven rows on screen, made again as it moves).
constexpr std::uint32_t kWorkPtr = 0x48F504u, kTable = 0x73C8A0u, kRows = 7, kStride = 0x11Cu, kBars = 0x73D3D0u, kSprites = 0x73C260u;
constexpr std::uint32_t kFree = 0x80000u, kSpriteArea = kFree + 0x1000u, kSpriteMax = 0x300u, kHelpArea = kFree + 0x4000u, kTextArea = kFree + 0x5000u;
constexpr std::uint32_t kGlow = 0x19, kBar = 0x29, kCursor = 0x34, kOnWhite = 0x11, kOffWhite = 0x12, kOnDark = 0x15, kOffDark = 0x16;
constexpr std::uint32_t kNone = 0xFFFFFFFFu;
constexpr int kTop = 72, kSpacing = 30, kVisible = 11, kMaxRows = 96;   // (v0.10.65: 64 before, and the rows had grown to 70 and more: see native_option_rows' end; a row takes two host calls, 0 to 199 are free)
constexpr int kPairX[2] = {321, 463}, kSpinX = 392, kArrowDx = 128;
struct Art { char tex = 'S'; int x = 0, y = 0, w = 0, h = 0, scale = 1; };   // x, y, w, h: in the picture's pixels (scale: its HD factor, v0.10.20)
struct Row {
    std::string label, help;
    std::vector<std::string> values;      // a two-value row: its words ("ON" and "OFF" are the game's own)
    std::function<int()> get;             // two-value rows: 0 or 1
    std::function<void(int)> set;
    std::function<std::string()> text;    // a spinner: the word of the value in force
    std::function<void(int)> step;        // a spinner: -1 or +1
    bool spinner() const { return static_cast<bool>(text); }
};
std::map<std::string, Art> g_art;
bool g_text_arrows = false;   // v0.10.30: no painted sheet: the spinners' arrows are text too
std::vector<Row> g_rows;
std::atomic<int> g_pending[kMaxRows];
bool g_on = false;
// the whole list: the game's rows (>= 0, its index) and ours (-1 - our index)
std::vector<int> g_list;
std::vector<int> g_from_game;             // the game's row -> its place in g_list
std::uint32_t g_list_at = 0;              // where the game keeps the list's table, count and cursor (0: not ours now)
int g_offset = 0, g_last_cursor = 0;

int row_value(int i) {
    const Row &r = g_rows[static_cast<std::size_t>(i)];
    if (r.spinner()) return 1;            // the middle one, always
    const int p = g_pending[i].load();
    if (p >= 0) return p;
    return r.get ? r.get() : 0;
}
template <int I> void host_get(ps2::Cpu &c) { c.r[2].sd[0] = I < static_cast<int>(g_rows.size()) ? row_value(I) : 0; }
template <int I> void host_set(ps2::Cpu &c) {
    if (I < static_cast<int>(g_rows.size())) g_pending[I] = static_cast<int>(c.r[4].w[0]);
    c.r[2].sd[0] = 0;
}
template <int... I> void register_all(std::integer_sequence<int, I...>) {
    (ps2::register_host_call(static_cast<std::uint32_t>(2 * I), &host_get<I>), ...);
    (ps2::register_host_call(static_cast<std::uint32_t>(2 * I + 1), &host_set<I>), ...);
}

// the painted sheet's lines (options_index.tsv, beside options_art.txt) are in the overrides' list the engine reads (PS2_TEX_OVERRIDES:
// a folder with textures_index.tsv, or the list itself) and their pictures are there
bool painted_sheet_listed(const char *art_path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::string over;
    if (const char *v = std::getenv("PS2_TEX_OVERRIDE_DIR"); v && *v && std::strcmp(v, "0") != 0) over = v;
    else if (const char *w = std::getenv("PS2_TEX_OVERRIDES"); w && *w) over = w;
    if (over.empty() || over == "0") return false;
    if (over == "1") return true;   // (the engine looks for its lists itself: nothing to check here)
    fs::path list = fs::u8path(over);
    if (fs::is_directory(list, ec)) list /= "textures_index.tsv";
    const fs::path dir = fs::u8path(art_path).parent_path();
    const auto read = [](const fs::path &p) {
        std::string t;
        if (std::FILE *f = std::fopen(p.string().c_str(), "rb")) {
            char buf[4096];
            for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) t.append(buf, n);
            std::fclose(f);
        }
        return t;
    };
    const std::string mine = read(dir / "options_index.tsv"), all = read(list);
    if (mine.empty() || all.empty()) return false;
    for (std::size_t at = 0; at < mine.size();) {
        std::size_t end = mine.find('\n', at);
        if (end == std::string::npos) end = mine.size();
        std::string line = mine.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (all.find(line) == std::string::npos) return false;   // (the list is written with this file's lines as they are)
        const std::size_t tab = line.rfind('\t');
        if (tab == std::string::npos || !fs::is_regular_file(dir / fs::u8path(line.substr(tab + 1)), ec)) return false;
    }
    return true;
}

void load_art() {
    const char *path = std::getenv("PS2_NATIVE_OPTIONS_ART");
    if (!path || !*path) return;
    std::FILE *f = std::fopen(path, "rb");
    if (!f) return;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        char name[400];
        char tex = 'S';
        Art a;
        int scale = 1;
        if (std::sscanf(line, "%399[^\t]\t%c\t%d\t%d\t%d\t%d\t%d", name, &tex, &a.x, &a.y, &a.w, &a.h, &scale) >= 6) {
            a.tex = tex;
            a.scale = scale == 2 || scale == 4 ? scale : 1;
            g_art[name] = a;
        }
    }
    std::fclose(f);
}
bool has_art(const std::string &name) { return g_art.count(name) != 0; }
bool words_as_text() { return g_text_arrows; }   // v0.10.30: every word drawn by the window (any word can be shown)

// v0.10.3: looked up each time, not once a run (the title's and the pause menu's Options can load their pictures under other
// numbers). The spinners' values are no longer drawn from the background picture (the game draws a row's sprites from its word
// sheet only): the window draws them (g_value_text).
std::uint32_t texture_of(char tex) {
    const std::uint32_t sheet = ps2::ld32(kSprites) & 0xFFFFu;   // sprite 0, "Vibration", is on the label sheet
    if (tex != 'B') return sheet;
    for (std::uint32_t i = 0; i < 0x3C; ++i) {   // the 640 x 448 background
        const std::uint32_t w0 = ps2::ld32(kSprites + 16u * i);
        if ((w0 >> 16) == 640u && ps2::ld32(kSprites + 16u * i + 4) == 448u && (w0 & 0xFFFFu) != 0xFFFFu) return w0 & 0xFFFFu;
    }
    return sheet;
}

// a sprite of our own: its entry in memory the game does not use, reached through the RAM's mirror at 32 MB (the game adds
// index * 16 to its sprite table with 32-bit sums and skips negative indexes)
std::uint32_t sprite_index(std::uint32_t at) { return (0x02000000u + at - kSprites) / 16u; }
std::uint32_t g_next_sprite = 0;
std::uint32_t new_sprite() { return g_next_sprite < kSpriteMax ? kSpriteArea + 16u * g_next_sprite++ : 0; }
// (v0.10.20: the size on the screen is the word's own; its corners in the sheet are texels of the game's sheet: a word painted in the
// doubled sheet (an HD override, options_art.txt's scale 2) takes half as many)
void write_sprite(std::uint32_t at, const Art &a, int w = -1) {
    const int k = a.scale > 1 ? a.scale : 1;
    const int u0 = a.x / k, v0 = a.y / k, u1 = (a.x + a.w + k - 1) / k, v1 = (a.y + a.h + k - 1) / k;
    const std::uint32_t words[4] = {(static_cast<std::uint32_t>(w < 0 ? a.w : w) << 16) | texture_of(a.tex), static_cast<std::uint32_t>(a.h),
                                    (static_cast<std::uint32_t>(v0) << 16) | static_cast<std::uint32_t>(u0),
                                    (static_cast<std::uint32_t>(v1) << 16) | static_cast<std::uint32_t>(u1)};
    for (int k = 0; k < 4; ++k)
        if (ps2::ld32(at + 4u * static_cast<std::uint32_t>(k)) != words[k]) ps2::st32(at + 4u * static_cast<std::uint32_t>(k), words[k]);
}
std::map<std::string, std::uint32_t> g_sprite_of;
std::uint32_t sprite_for(const std::string &name, int &w) {
    const auto art = g_art.find(name);
    if (art == g_art.end()) { w = 0; return kNone; }
    w = art->second.w;
    if (const auto it = g_sprite_of.find(name); it != g_sprite_of.end()) {
        write_sprite(kSprites + 16u * it->second - 0x02000000u, art->second);   // (v0.10.3: its picture's number again: it can change)
        return it->second;
    }
    const std::uint32_t at = new_sprite();
    if (!at) return kNone;
    write_sprite(at, art->second);
    return g_sprite_of[name] = sprite_index(at);
}
// the game's glow under a value (sprite 0x19, 81 pixels), stretched to a width
Art glow_art() {
    Art glow;
    const std::uint32_t g2 = ps2::ld32(kSprites + 16u * kGlow + 8), g3 = ps2::ld32(kSprites + 16u * kGlow + 12);
    glow.tex = 'S', glow.x = static_cast<int>(g2 & 0xFFFFu), glow.y = static_cast<int>(g2 >> 16);
    glow.w = static_cast<int>(g3 & 0xFFFFu) - glow.x, glow.h = static_cast<int>(g3 >> 16) - glow.y;
    return glow;
}
std::uint32_t glow_for(int w) {
    if (w <= 81) return kGlow;
    const std::string name = "G:" + std::to_string(w);
    if (const auto it = g_sprite_of.find(name); it != g_sprite_of.end()) {
        write_sprite(kSprites + 16u * it->second - 0x02000000u, glow_art(), w);
        return it->second;
    }
    const std::uint32_t at = new_sprite();
    if (!at) return kGlow;
    write_sprite(at, glow_art(), w);
    return g_sprite_of[name] = sprite_index(at);
}
// a spinner's two sprites that change with its value: the dark word, and the glow under it (the game's glow, stretched)
std::uint32_t g_dyn[kMaxRows][2];

int game_width(std::uint32_t sprite) { return static_cast<int>(ps2::ld32(kSprites + 16u * sprite) >> 16); }

using Record = std::array<std::uint32_t, kStride / 4>;
void put(Record &r, std::uint32_t off, std::uint32_t sprite, int x, int y) {
    r[off / 4] = sprite;
    r[off / 4 + 1] = (static_cast<std::uint32_t>(y & 0xFFFF) << 16) | static_cast<std::uint32_t>(x & 0xFFFF);
    r[off / 4 + 2] = sprite == kNone ? 0u : 0x80808080u;
}
Record read_record(std::uint32_t at) {
    Record r;
    for (std::uint32_t k = 0; k < kStride / 4; ++k) r[k] = ps2::ld32(at + 4u * k);
    return r;
}
// written over what is there word by word, only where it differs (the game draws from it meanwhile)
void write_record(std::uint32_t at, const Record &r) {
    for (std::uint32_t k = 0; k < kStride / 4; ++k)
        if (ps2::ld32(at + 4u * k) != r[k]) ps2::st32(at + 4u * k, r[k]);
}

std::uint32_t help_for(int i, const std::string &text) {
    const std::uint32_t s = kTextArea + 32u * static_cast<std::uint32_t>(i);
    std::string t = text;   // (v0.10.28: 31 letters at most, cut at a word, not in one)
    if (t.size() > 31) {
        const std::size_t sp = t.rfind(' ', 31);
        t.resize(sp != std::string::npos && sp > 10 ? sp : 31);
        while (!t.empty() && (t.back() == ',' || t.back() == ':' || t.back() == '(')) t.pop_back();
    }
    for (std::size_t k = 0; k < 31; ++k) ps2::st8(s + static_cast<std::uint32_t>(k), k < t.size() ? static_cast<std::uint8_t>(t[k]) : 0);
    ps2::st8(s + 31, 0);
    const std::uint32_t h = kHelpArea + 32u * static_cast<std::uint32_t>(i);
    const std::uint32_t words[8] = {0x0100FFFFu, s, 0, 0, 0xFFFFFFFFu, 0, 0, 0};
    for (int k = 0; k < 8; ++k) ps2::st32(h + 4u * static_cast<std::uint32_t>(k), words[k]);
    return h;
}

// the record of one of the game's rows, moved to the slot's height
Record game_record(int g, int y) {
    Record r = read_record(kTable + static_cast<std::uint32_t>(g) * kStride);
    const int dy = y - static_cast<int>(r[0x3C / 4] >> 16);
    for (std::uint32_t k = 0x20; k + 12 <= kStride; k += 12) {
        const std::uint32_t sprite = r[k / 4], pos = r[k / 4 + 1], colour = r[k / 4 + 2];
        if (colour != 0x80808080u || sprite == kNone) continue;
        const int ny = static_cast<int>(pos >> 16) + dy;
        r[k / 4 + 1] = (static_cast<std::uint32_t>(ny & 0xFFFF) << 16) | (pos & 0xFFFFu);
    }
    r[0x2C / 4] = kBar, r[0x30 / 4] = (static_cast<std::uint32_t>((y - 1) & 0xFFFF) << 16) | 78u, r[0x34 / 4] = 0x80808080u;
    return r;
}

Record our_record(int i, int y) {
    const Row &row = g_rows[static_cast<std::size_t>(i)];
    Record r{};
    for (std::uint32_t k = 0x20; k + 12 <= kStride; k += 12) r[k / 4] = kNone;
    r[0x04 / 4] = ps2::kHostCallBase + 4u * static_cast<std::uint32_t>(2 * i);
    r[0x08 / 4] = ps2::kHostCallBase + 4u * static_cast<std::uint32_t>(2 * i + 1);
    r[0x0C / 4] = ps2::ld32(kTable + 0x0C);   // the game's drawing of a value row
    r[0x10 / 4] = row.spinner() ? 3u : static_cast<std::uint32_t>(row.values.size());
    r[0x14 / 4] = ps2::ld32(kTable + 0x14);
    r[0x18 / 4] = ps2::ld32(kTable + 0x18);
    r[0x1C / 4] = ps2::ld32(kHelpArea + 32u * static_cast<std::uint32_t>(i) + 4) ? kHelpArea + 32u * static_cast<std::uint32_t>(i) : help_for(i, row.help);
    int lw = 0;
    const std::uint32_t label = sprite_for("L:" + row.label, lw);
    put(r, 0x2C, kBar, 78, y - 1);
    put(r, 0x38, label, 83, y);   // (the game's own label pictures start 5 pixels in)
    put(r, 0x44, kCursor, 68, y - 11);
    put(r, 0x50, label, 83, y);
    if (row.spinner()) {
        int aw = 0;
        const std::uint32_t left = sprite_for("A:left", aw);
        put(r, 0x8C, left, kSpinX - kArrowDx - aw / 2, y);
        const std::uint32_t right = sprite_for("A:right", aw);
        put(r, 0x8C + 24, right, kSpinX + kArrowDx - aw / 2, y);
        // the middle value: its sprites follow the value in force (frame() keeps them so)
        const auto art = g_art.find("D:" + row.text());
        const int tw = art != g_art.end() ? art->second.w : 0;
        const int gw = std::max(81, tw + 34);
        if (!g_dyn[i][0]) {
            const std::uint32_t a = new_sprite(), b = new_sprite();
            g_dyn[i][0] = a ? sprite_index(a) : kNone;
            g_dyn[i][1] = b ? sprite_index(b) : kNone;
        }
        g_value_text.push_back({kSpinX, y - 1, row.text()});
        if (g_dyn[i][0] != kNone && g_dyn[i][1] != kNone) {
            const std::uint32_t text_at = kSprites + 16u * g_dyn[i][0] - 0x02000000u, glow_at = kSprites + 16u * g_dyn[i][1] - 0x02000000u;
            if (art != g_art.end()) write_sprite(text_at, art->second);
            else for (int k = 0; k < 4; ++k) ps2::st32(text_at + 4u * static_cast<std::uint32_t>(k), 0);
            write_sprite(glow_at, glow_art(), gw);   // the game's glow, drawn wider
            put(r, 0xBC + 12, g_dyn[i][1], kSpinX - gw / 2, y - 1);
            put(r, 0xEC + 12, g_dyn[i][0], kSpinX - tw / 2, y - 1);
            put(r, 0x8C + 12, g_dyn[i][0], kSpinX - tw / 2, y - 1);
        }
    } else {
        for (std::size_t v = 0; v < row.values.size() && v < 2; ++v) {
            const std::string &word = row.values[v];
            std::uint32_t white, dark;
            int ww = 0, dw = 0;
            if (word == "ON" || word == "OFF") {
                white = word == "ON" ? kOnWhite : kOffWhite, dark = word == "ON" ? kOnDark : kOffDark;
                ww = game_width(white), dw = game_width(dark);
            } else {
                white = sprite_for("W:" + word, ww), dark = sprite_for("D:" + word, dw);
            }
            const std::uint32_t k = 12u * static_cast<std::uint32_t>(v);
            const int cx = kPairX[v];
            put(r, 0x8C + k, white, cx - ww / 2, y - 1);
            const int gw = std::max(81, std::max(ww, dw) + 34);
            put(r, 0xBC + k, glow_for(gw), cx - gw / 2, y - 1);
            put(r, 0xEC + k, dark, cx - dw / 2, y - 1);
        }
    }
    return r;
}

int visible() { return std::min(kVisible, static_cast<int>(g_list.size())); }

// v0.10.3: the spinners' values, drawn by the engine over the list (game coordinates: centre x, top y). The game draws a row's
// sprites from its word sheet only (texture 0x7469, full), so the value words put on the background picture's spare part were
// never drawn: the values were blank. The window draws them in the game's font, on the glow the game draws.
std::vector<ValueText> g_value_text;

// v0.10.28: what has no picture in the painted sheet (a row added since) is drawn by the window in the game's own font, as the
// spinners' values are: any PC setting can be a row, no art needed
std::string upper(std::string s) {
    for (char &ch : s) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}
void layer_texts(int cursor) {
    // (the Options screen's sprites cover text drawn in the game's pass, so these go to the window's overlay, in the game's font)
    constexpr std::uint32_t kWhite = 0xFFFFFFFFu, kDim = 0xC8D2DCFFu;
    for (int s = 0; s < visible(); ++s) {
        const int item = g_list[static_cast<std::size_t>(g_offset + s)];
        if (item >= 0) continue;
        const Row &row = g_rows[static_cast<std::size_t>(-1 - item)];
        const int y = kTop + kSpacing * s - 1;
        if (g_art.find("L:" + row.label) == g_art.end()) {
            ValueText t;
            t.x = 85, t.y = y, t.text = row.label, t.left = true, t.colour = s == cursor ? kWhite : kDim;
            t.max_w = (row.spinner() ? kSpinX - kArrowDx - 12 : kPairX[0] - 40) - t.x;   // before the arrow or the first word
            g_value_text.push_back(std::move(t));
        }
        if (row.spinner()) {   // (its value is in g_value_text already)
            if (g_text_arrows) {
                const std::uint32_t c = s == cursor ? kWhite : kDim;
                ValueText l, r;
                l.x = kSpinX - kArrowDx, l.y = y, l.text = "<", l.colour = c;
                r.x = kSpinX + kArrowDx, r.y = y, r.text = ">", r.colour = c;
                g_value_text.push_back(std::move(l));
                g_value_text.push_back(std::move(r));
            }
            continue;
        }
        const int now = row.get ? row.get() : 0;
        for (std::size_t v = 0; v < row.values.size() && v < 2; ++v) {
            const std::string &word = row.values[v];
            if (word == "ON" || word == "OFF" || g_art.find("W:" + word) != g_art.end()) continue;
            ValueText t;
            t.x = kPairX[v], t.y = y, t.text = word, t.colour = static_cast<int>(v) == now ? 0 : kWhite;
            g_value_text.push_back(std::move(t));
        }
    }
}

void build_window() {
    g_value_text.clear();
    for (int s = 0; s < visible(); ++s) {
        const int item = g_list[static_cast<std::size_t>(g_offset + s)];
        const int y = kTop + kSpacing * s;
        write_record(kFree + static_cast<std::uint32_t>(s) * kStride, item >= 0 ? game_record(item, y) : our_record(-1 - item, y));
    }
    // the page's seven fixed bars: off the screen (each row draws its own); two of their places show the scroll arrows
    for (std::uint32_t n = 0; n < kRows; ++n) {
        std::uint32_t sprite = kBar;
        int x = 78, y = 1000;
        int aw = 0;
        if (n == 0 && g_offset > 0) sprite = sprite_for("A:up", aw), x = 553 - aw / 2, y = kTop;
        if (n == 1 && g_offset + visible() < static_cast<int>(g_list.size())) sprite = sprite_for("A:down", aw), x = 553 - aw / 2, y = kTop + kSpacing * (visible() - 1);
        const std::uint32_t at = kBars + 12u * n;
        const std::uint32_t pos = (static_cast<std::uint32_t>(y & 0xFFFF) << 16) | static_cast<std::uint32_t>(x);
        if (ps2::ld32(at) != sprite) ps2::st32(at, sprite);
        if (ps2::ld32(at + 4) != pos) ps2::st32(at + 4, pos);
        if (ps2::ld32(at + 8) != 0x80808080u) ps2::st32(at + 8, 0x80808080u);
    }
}

void setup() {
    static bool done = false;
    if (done) return;
    done = true;
    const char *v = std::getenv("PS2_NATIVE_OPTIONS");
    if (!v || *v != '1') return;
    load_art();
    if (!has_art("A:up")) {
        std::fprintf(stderr, "[options] PS2_NATIVE_OPTIONS_ART has no letters (an older rd_options.py?): the PC rows are left out\n");
        return;
    }
    // v0.10.30 (issue #7): the words are in the painted sheet only, a texture override (options_index.tsv beside the art list). When
    // the engine does not replace that sheet (the overrides' list without its lines: a launcher whose key pictures were not made,
    // or no texture overrides at all), the game draws the words' corners from its own sheet, whose rows there are empty: the labels
    // were noise. Then every word is drawn by the window in the game's font, as a row added since the sheet was painted is.
    if (!painted_sheet_listed(std::getenv("PS2_NATIVE_OPTIONS_ART"))) {
        std::fprintf(stderr, "[options] the painted Options words are not among the texture overrides: the rows' words are drawn as text\n");
        g_art.clear();
        g_text_arrows = true;
    } else if (const char *art = std::getenv("PS2_NATIVE_OPTIONS_ART")) {
        // the sheet's key (options_index.tsv's first column): the renderer counts the drawings that get the painted picture
        const std::filesystem::path list = std::filesystem::u8path(art).parent_path() / "options_index.tsv";
        if (std::FILE *f = std::fopen(list.string().c_str(), "rb")) {
            char line[256] = {};
            if (std::fgets(line, sizeof line, f)) ps2::watch_texture_override(std::strtoull(line, nullptr, 16));
            std::fclose(f);
        }
    }
    for (auto &p : g_pending) p = -1;
    register_all(std::make_integer_sequence<int, kMaxRows>{});
    g_on = true;
}

// the order of the list: the game's Vibration, Sound, Brightness, Button configuration and Default settings, the PC rows, the
// game's Return to Menu last ("Adjust Screen Position" is left out: the window is a PC window)
void make_list() {
    g_list = {0, 1, 3, 4, 5};
    for (int i = 0; i < static_cast<int>(g_rows.size()); ++i) g_list.push_back(-1 - i);
    g_list.push_back(6);
    g_from_game.assign(kRows, 0);
    for (std::size_t n = 0; n < g_list.size(); ++n)
        if (g_list[n] >= 0) g_from_game[static_cast<std::size_t>(g_list[n])] = static_cast<int>(n);
    g_from_game[2] = g_from_game[1];
}

// each frame of the window: on the Options screen, point its list at the rows on screen, scroll them with the cursor
void frame_body();
void mouse(int &cursor, int shown, int total);   // v0.10.57
// v0.10.3: the window's overlay is painted again when the spinner values it shows change (or go)
void frame() {
    std::string before;
    for (const ValueText &v : g_value_text) before += std::to_string(v.x) + "," + std::to_string(v.y) + "," + v.text + "," + std::to_string(v.colour) + ";";
    frame_body();
    std::string after;
    for (const ValueText &v : g_value_text) after += std::to_string(v.x) + "," + std::to_string(v.y) + "," + v.text + "," + std::to_string(v.colour) + ";";
    if (after != before) menu_paint();
    // v0.10.21: values on screen that the overlay does not show (it was busy with a note, or the window not ready when they came):
    // painted again once nothing else holds the place (they stayed blank until F9's note came and went)
    else if (!g_value_text.empty() && !::g_values_painted && g_note_text.empty() && !g_menu.is_open()) menu_paint();
}

void frame_body() {
    setup();
    if (!g_on || g_rows.empty()) return;
    // (v0.10.30, issue #7: and the renderer, once up, replaces textures at all: a device that binds too little of one buffer turns the
    // overrides off, and the painted sheet with them)
    if (!g_text_arrows && std::strcmp(ps2::graphics_api(), "none") != 0 && !ps2::texture_replacing()) {
        std::fprintf(stderr, "[options] the renderer replaces no textures: the rows' words are drawn as text\n");
        g_art.clear();
        g_text_arrows = true;
        g_sprite_of.clear();
    }
    for (std::size_t i = 0; i < g_rows.size(); ++i) {   // the values the game set: applied here, on the window's thread
        const int p = g_pending[i].exchange(-1);
        if (p < 0) continue;
        if (g_rows[i].spinner()) { if (p != 1) g_rows[i].step(p > 1 ? 1 : -1); }
        else if (g_rows[i].set) g_rows[i].set(p);
    }
    if (ps2::ld32(0x48F488u) != 16u) { g_list_at = 0; g_value_text.clear(); return; }   // the game's Options screen (scene SETTING)
    {   // the Options overlay (US) is in
        static const char kHelp[] = "Adjust Screen Position";
        for (std::uint32_t k = 0; k < sizeof kHelp - 1; ++k)
            if (ps2::ld8(0x73D6D0u + k) != static_cast<std::uint8_t>(kHelp[k])) { g_list_at = 0; g_value_text.clear(); return; }
    }
    const std::uint32_t work = ps2::ld32(kWorkPtr);
    if (work < 0x100000u || work >= 0x2000000u - 0x1000u) return;
    // (v0.10.30, issue #7: the list has been up for a second and no drawing got the painted sheet: the game draws its own, where the
    // words' corners are empty rows, noise on some machines; the words become text)
    static Uint32 s_up_at = 0;   // (v0.10.59: a second by the clock; it was 60 passes of the window's loop, a quarter second at 240)
    if (!g_list_at) s_up_at = 0;
    else if (!s_up_at) s_up_at = SDL_GetTicks() | 1u;
    if (g_list_at && !g_text_arrows && s_up_at && SDL_GetTicks() - s_up_at >= 1000 && ps2::texture_override_uses() == 0) {
        s_up_at = 0;
        std::fprintf(stderr, "[options] the painted Options sheet was not drawn: the rows' words are drawn as text\n");
        g_art.clear();
        g_text_arrows = true;
        g_sprite_of.clear();
    }
    if (g_list.empty()) make_list();
    const int shown = visible(), total = static_cast<int>(g_list.size());
    if (g_list_at && (ps2::ld32(g_list_at) != kFree || ps2::ld32(g_list_at + 4) != static_cast<std::uint32_t>(shown))) g_list_at = 0;
    if (!g_list_at) {
        // the game has set its own table (entering the list: from the title, the in-game menu, or back from a sub-page)
        for (std::uint32_t off = 0; off < 0x1000u; off += 4) {
            if (ps2::ld32(work + off) != kTable || ps2::ld32(work + off + 4) != kRows) continue;
            const std::uint32_t game_cursor = ps2::ld32(work + off + 8);
            const int at = game_cursor < kRows ? g_from_game[game_cursor] : 0;
            g_offset = std::clamp(at - (shown - 2), 0, total - shown);
            g_last_cursor = at - g_offset;
            build_window();
            ps2::st32(work + off + 8, static_cast<std::uint32_t>(g_last_cursor));
            ps2::st32(work + off + 4, static_cast<std::uint32_t>(shown));
            ps2::st32(work + off, kFree);
            g_list_at = work + off;
            std::fprintf(stderr, "[options] the Options list has the PC rows (%d rows, %d at a time)\n", total, shown);
            return;
        }
        g_value_text.clear();
        return;
    }
    int cursor = static_cast<int>(ps2::ld32(g_list_at + 8));
    if (cursor < 0 || cursor >= shown) return;
    const int was = g_last_cursor;
    if (std::getenv("PS2_TRACE_OPTIONS") && cursor != was) std::fprintf(stderr, "[options] cursor %d -> %d (offset %d)\n", was, cursor, g_offset);
    if (was == shown - 1 && cursor == 0 && g_offset > 0) g_offset = 0;                                   // down past the last: the top
    else if (was == 0 && cursor == shown - 1 && g_offset == 0 && total > shown) g_offset = total - shown;   // up past the first: the end
    else if (cursor >= shown - 1 && g_offset + shown < total) {
        const int by = std::min(cursor - (shown - 2), total - shown - g_offset);
        g_offset += by, cursor -= by;
    } else if (cursor <= 0 && g_offset > 0) {
        const int by = std::min(1 - cursor, g_offset);
        g_offset -= by, cursor += by;
    }
    build_window();
    mouse(cursor, shown, total);
    if (cursor != static_cast<int>(ps2::ld32(g_list_at + 8))) ps2::st32(g_list_at + 8, static_cast<std::uint32_t>(cursor));
    g_last_cursor = cursor;
    layer_texts(cursor);
}

// v0.10.57 (asked: "make possible to use the mouse to click on things, MENU etc"): the pointer on the game's Options list. Over a
// row the cursor goes there (not onto the first or last row shown while the list can scroll that way: it would scroll under the
// pointer); a left click there takes it, and on a PC row sets the value clicked (a two-value row: the word nearer the pointer; a
// spinner: left of its value steps back, right of it forward); on one of the game's rows the click is Cross, or Left / Right on
// its two words. Rows in the game's 640 x 448 picture: one every 30 from y 72, from x 60 to 600.
void mouse(int &cursor, int shown, int total) {
    static int last_x = -1, last_y = -1;
    static bool left_was = false;
    if (g_menu.is_open() || !(SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS) || SDL_GetRelativeMouseMode()) { left_was = true; return; }
    int mx = 0, my = 0, ww = 1, wh = 1, pw = 0, ph = 0;
    const Uint32 buttons = SDL_GetMouseState(&mx, &my);
    SDL_GetWindowSize(g_window, &ww, &wh);
    window_pixels(pw, ph);
    const int px = mx * pw / std::max(ww, 1), py = my * ph / std::max(wh, 1);
    const bool left = (buttons & SDL_BUTTON(SDL_BUTTON_LEFT)) != 0, click = left && !left_was;
    left_was = left;
    const bool moved = px != last_x || py != last_y;
    last_x = px, last_y = py;
    if (!moved && !click) return;
    float gx = 0, gy = 0;
    game_point(px, py, pw, ph, gx, gy);
    const float k = (gy - static_cast<float>(kTop + 4)) / static_cast<float>(kSpacing);
    const int s = static_cast<int>(std::lround(k));
    if (gx < 60.0f || gx > 600.0f || s < 0 || s >= shown || std::fabs(k - s) >= 0.5f) return;
    const bool scrolls = (s == 0 && g_offset > 0) || (s == shown - 1 && g_offset + shown < total);
    if (scrolls && !click) return;
    cursor = s;
    if (!click) return;
    const int item = g_list[static_cast<std::size_t>(g_offset + s)];
    if (item < 0) {
        Row &row = g_rows[static_cast<std::size_t>(-1 - item)];
        if (row.spinner()) {
            if (row.step) row.step(gx < static_cast<float>(kSpinX) ? -1 : 1);
        } else if (row.set) {
            const int now = row.get ? row.get() : 0;
            const int want = gx < static_cast<float>(kPairX[0] - 40) ? 1 - now : (std::fabs(gx - kPairX[0]) <= std::fabs(gx - kPairX[1]) ? 0 : 1);
            if (want != now) row.set(want);
        }
        menu_paint();
    } else {
        g_click_press = gx >= static_cast<float>(kPairX[0] - 40) ? (std::fabs(gx - kPairX[0]) <= std::fabs(gx - kPairX[1]) ? kLeft : kRight) : kCross;
        g_click_press_at = SDL_GetTicks();
    }
}
}  // namespace nopt
bool options_list_up() { return nopt::g_list_at != 0; }

// v0.10.60 (a recording: "PS2 game saving mechanic needs to look like a PC native save feature, without the console GUI saying it's
// a console"): the save and load screen's texts (the overlay MCMENU\MCMENU.DAT, its words at 0x73DDD0 on) speak of a "memory card
// (8MB)(for PlayStation 2) in MEMORY CARD slot 1" and of switching off the console. Once the overlay is in (its first text there),
// they are written over with a PC's words, each in its own place (none longer than the one it replaces; the game reads them where
// they are). PS2_CONSOLE_SAVE_TEXTS=1 keeps the console's.
void pc_save_texts() {
    static const bool keep = std::getenv("PS2_CONSOLE_SAVE_TEXTS") != nullptr;
    if (keep) return;
    static const char kMark[] = "Checking memory card";
    for (std::uint32_t k = 0; k < sizeof kMark - 1; ++k)
        if (ps2::ld8(0x73DDD0u + k) != static_cast<std::uint8_t>(kMark[k])) return;
    struct Text { std::uint32_t at; std::uint32_t room; const char *text; };
    static const Text kTexts[] = {
        {0x73DDD0u, 159, "Checking the save data...\n\nDo not close the game."},
        {0x73DE70u, 175, "Preparing the save folder...\n\nDo not close the game."},
        {0x73DF20u, 175, "Clearing the save folder...\n\nDo not close the game."},
        {0x73DFD0u, 111, "Saving game data...\n\nDo not close the game."},
        {0x73E040u, 111, "Saving system data...\n\nDo not close the game."},
        {0x73E0B0u, 111, "Loading game data...\n\nDo not close the game."},
        {0x73E120u, 111, "Loading system data...\n\nDo not close the game."},
        {0x73E210u, 63, "No save folder found."},
        {0x73E250u, 239, "Not enough free disk space\nto save. At least <mc>KB\nis needed."},
        {0x73E340u, 239, "Not enough free disk space\nto save. At least <mn>KB\nis needed."},
        {0x73E430u, 159, "No save folder found.\nAt least <mc>KB of free\ndisk space is needed."},
        {0x73E520u, 63, "The save file is not ready."},
        {0x73E560u, 63, "Could not read the save file."},
        {0x73E5A0u, 63, "Could not prepare\nthe save folder."},
        {0x73E5E0u, 63, "Could not clear\nthe save folder."},
        {0x73E670u, 47, "Prepare the save folder?"},
        {0x73E6A0u, 47, "Clear the save folder?"},
        {0x73E730u, 119, "System data will not be saved.\nAt least <mn>KB of free disk\nspace is needed to save.\n\nDo you wish to continue?"},
    };
    for (const Text &t : kTexts) {
        const std::size_t n = std::min<std::size_t>(std::strlen(t.text), t.room);
        for (std::size_t k = 0; k < n; ++k) ps2::st8(t.at + static_cast<std::uint32_t>(k), static_cast<std::uint8_t>(t.text[k]));
        ps2::st8(t.at + static_cast<std::uint32_t>(n), 0);
    }
    static bool told = false;
    if (!told) told = true, std::fprintf(stderr, "[save] the save screen's texts in a PC's words (no memory card, no console)\n");
}

void keep_scene_request() {
    if (!g_scene_request) return;
    const DebugScenes &d = debug_scenes();
    if (ps2::ld32(d.address - 4) == g_scene_request || static_cast<Sint32>(SDL_GetTicks() - g_scene_request_until) > 0) {
        g_scene_request = 0;
        return;
    }
    if (ps2::ld32(d.address) != g_scene_request) ps2::st32(d.address, g_scene_request);
}

void set_notice(const std::string &text) {
    g_notice_text = text;
    g_notice_until = SDL_GetTicks() + 5000;
    refresh_title();
}

// the lines of keys.ini for these buttons, written with the keys now in force (comments and every other line stay as they are)
// rawdanger-recomp: the game's font shows the first key of Cross, Circle, Square and Triangle in place of their symbols
// rawdanger-recomp: the window's icon in the taskbar and Alt+Tab: the game's .ico (PS2_WINDOW_ICON, from RawDangerPC.exe), else the
// icon built into the program (PS2_EXE_ICON at the build: the one Task Manager and Explorer show)
void set_window_icon() {
#ifdef _WIN32
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(g_window, &info)) return;
    const HWND hwnd = info.info.win.window;
    HICON big = nullptr, small = nullptr;
    if (const char *path = std::getenv("PS2_WINDOW_ICON"); path && *path) {
        const int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, nullptr, 0);
        std::wstring w(static_cast<std::size_t>(n > 0 ? n : 1), L'\0');
        if (n > 0) MultiByteToWideChar(CP_UTF8, 0, path, -1, w.data(), n);
        big = static_cast<HICON>(LoadImageW(nullptr, w.c_str(), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_LOADFROMFILE));
        small = static_cast<HICON>(LoadImageW(nullptr, w.c_str(), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_LOADFROMFILE));
    }
    if (!big) big = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0));
    if (!small) small = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    if (big) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(big));
    if (small) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(small));
    std::fprintf(stderr, "[window] icon: %s\n", big ? "set" : "none (no PS2_WINDOW_ICON and none built in)");
#endif
}

bool g_using_pad = false;   // rawdanger-recomp: the last button pressed was a controller's (the game's texts show its symbols then)
void send_key_prompts() {
    // v0.10.51: a button with no key of its own in keys.ini takes the default key's name (an empty name left the symbol's box empty:
    // no key and no symbol), and the log says what the texts show
    std::string labels[4];
    if (g_keys.key_prompts && !g_using_pad) {
        const int actions[4] = {keymap::Cross, keymap::Circle, keymap::Square, keymap::Triangle};
        static const keymap::Config defaults = keymap::defaults();
        for (int i = 0; i < 4; ++i) {
            for (int input : g_keys.inputs[actions[i]])
                if (labels[i].empty()) labels[i] = keymap::short_input_name(input);
            for (int input : defaults.inputs[actions[i]])
                if (labels[i].empty()) labels[i] = keymap::short_input_name(input);
        }
    }
    static std::string told;
    const std::string now = !g_keys.key_prompts ? std::string("the PlayStation symbols (Settings > Controls > key prompts is off)")
                          : g_using_pad          ? std::string("the PlayStation symbols (a controller is in use)")
                                                 : "the keys " + labels[0] + ", " + labels[1] + ", " + labels[2] + ", " + labels[3] + " (Cross, Circle, Square, Triangle)";
    if (now != told) told = now, std::fprintf(stderr, "[keys] the game's texts show %s\n", now.c_str());
    ps2::set_button_prompts(labels);
}

void write_key_lines(const std::vector<int> &actions) {
    send_key_prompts();
    if (actions.empty()) return;
    rewrite_keys_file(
        [&](const std::string &text) {
            std::string out = text;
            for (int a : actions) out = keymap::with_inputs(out, a, g_keys.inputs[a]);
            return out;
        },
        "new keys");
}

// rawdanger-recomp v0.10.28: the controller line of keys.ini after a rebind or the defaults
void write_controller_line() {
    rewrite_keys_file([](const std::string &text) { return keymap::with_controller(text, g_keys); }, "controller buttons");
}

// the key card's and the menu's idea of a mouse button
int mouse_input(Uint8 button) {
    switch (button) {
    case SDL_BUTTON_LEFT: return keymap::kMouseLeft;
    case SDL_BUTTON_MIDDLE: return keymap::kMouseMiddle;
    case SDL_BUTTON_RIGHT: return keymap::kMouseRight;
    case SDL_BUTTON_X1: return keymap::kMouseX1;
    case SDL_BUTTON_X2: return keymap::kMouseX2;
    default: return 0;
    }
}

// The controls page waits for an input (3-second countdown): keyboard/mouse for KeyboardMouse column,
// controller button/axis for Controller column. Esc or clicking outside the active cell cancels.
bool capture_event(const SDL_Event &e) {
    int input = 0;
    switch (e.type) {
    case SDL_KEYDOWN:
        if (e.key.repeat) return true;
        if (e.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
            g_menu.stop_capture();
            g_key_note = "Nothing changed.";
            menu_paint();
            return true;
        }
        input = e.key.keysym.scancode;
        break;
    case SDL_MOUSEBUTTONDOWN: input = mouse_input(e.button.button); break;
    case SDL_MOUSEWHEEL: input = e.wheel.y > 0 ? keymap::kWheelUp : e.wheel.y < 0 ? keymap::kWheelDown : 0; break;
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERAXISMOTION: {
        // rawdanger-recomp v0.10.28: a controller button (or a trigger pulled past half) rebinds the line's pad button; Guide cancels
        int source = -1;
        if (e.type == SDL_CONTROLLERBUTTONDOWN) {
            if (e.cbutton.button == SDL_CONTROLLER_BUTTON_GUIDE) {
                g_menu.stop_capture();
                g_key_note = "Nothing changed.";
                menu_paint();
                return true;
            }
            source = e.cbutton.button < keymap::kPadButtonCount ? e.cbutton.button : -1;
        } else if (e.caxis.value > 16000 && (e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) {
            source = e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT ? keymap::kPadTriggerLeft : keymap::kPadTriggerRight;
        }
        if (source < 0) return true;
        std::string message;
        if (keymap::assign_pad(g_keys, g_menu.key_row(), source, pad_is_playstation(), message)) {
            g_menu.stop_capture();
            write_controller_line();
            std::fprintf(stderr, "[menu] controller: %s\n", message.c_str());
        }
        g_key_note = message;
        menu_paint();
        return true;
    }
    case SDL_KEYUP: case SDL_MOUSEBUTTONUP: case SDL_MOUSEMOTION: case SDL_CONTROLLERBUTTONUP: return true;
    default: return false;
    }
    if (input == 0) return true;
    std::vector<int> changed;
    std::string message;
    const int action = g_menu.key_row();
    if (!keymap::assign_input(g_keys, action, input, changed, message)) {
        g_key_note = message;  // (it stays waiting)
    } else {
        g_menu.stop_capture();
        g_key_note = message;
        write_key_lines(changed);
        std::fprintf(stderr, "[menu] keys: %s\n", message.c_str());
    }
    menu_paint();
    return true;
}

// --- the sound's settings (the quick menu's Sound page); all of this on the window's thread ---

void audio_callback(void *, Uint8 *stream, int length);

// How loud it should be now. Silence is still sound that the device takes, so the game's speed does not notice a mute.
float wanted_gain() {
    const bool away = g_keys.mute_background && !(g_window && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS));
    return g_keys.mute || away ? 0.0f : ps2sound::volume_gain(g_keys.volume);
}

void list_sound_devices() {
    g_sound_devices.clear();
    for (int i = 0, n = SDL_GetNumAudioDevices(0); i < n; ++i)
        if (const char *name = SDL_GetAudioDeviceName(i, 0)) g_sound_devices.push_back(name);
}

bool open_sound_device(const char *name) {
    SDL_AudioSpec want{}, have{};
    want.freq = 48000;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = audio_callback;
    const SDL_AudioDeviceID id = SDL_OpenAudioDevice(name, 0, &want, &have, 0);  // SDL converts to whatever the device itself runs at
    g_audio = id;
    return id != 0;
}

// Opens the device keys.ini asks for, or the system's default when that one is not there or does not open (keys.ini keeps the name, so it is
// taken again when it comes back). The device that plays now is closed first.
void choose_sound_device(bool wanted_is_gone = false) {
    if (const SDL_AudioDeviceID old = g_audio.exchange(0)) {
        SDL_CloseAudioDevice(old);  // its thread has ended after this: the pipe has one reader at any time
        g_pipe->flush();            // what waited is old by the time the next one starts
    }
    list_sound_devices();
    g_sound_wanted = g_keys.sound_device;
    const std::string wanted = g_device_locked ? std::string() : g_keys.sound_device;
    int at = ps2sound::find_device(g_sound_devices, wanted);
    if (wanted_is_gone && at >= 0) {
        g_sound_devices.erase(g_sound_devices.begin() + at);
        at = -1;
    }
    bool failed = false;
    g_sound_open.clear();
    g_sound_note.clear();
    if (at >= 0) {
        if (open_sound_device(g_sound_devices[static_cast<std::size_t>(at)].c_str())) g_sound_open = wanted;
        else failed = true;
        if (failed) std::fprintf(stderr, "[audio] %s does not open: %s\n", wanted.c_str(), SDL_GetError());
    }
    if (!g_audio) open_sound_device(nullptr);
    if (!g_audio) {
        std::fprintf(stderr, "[audio] no sound device: %s\n", SDL_GetError());
        g_sound_note = "No sound device was found.";
        return;
    }
    if (!wanted.empty() && g_sound_open.empty()) {
        g_sound_note = std::string(failed ? "Your device does not open" : "Your device is not there") + ": the default one plays.";
        std::fprintf(stderr, "[audio] the sound device of keys.ini (%s) %s: the system's default plays\n", wanted.c_str(), failed ? "does not open" : "is not there");
    }
    g_sound_played = true;
}

// While the game runs or waits: another device, playing from here on.
void switch_sound_device(bool wanted_is_gone = false) {
    choose_sound_device(wanted_is_gone);
    if (!g_audio) return;
    SDL_PauseAudioDevice(g_audio, 0);
    std::fprintf(stderr, "[audio] the sound now plays on %s\n", g_sound_open.empty() ? "the system's default device" : g_sound_open.c_str());
}

// keys.ini was read (again)
void sound_settings_changed() {
    if (!g_pipe) return;  // open_window has not got there yet
    if (!g_slow_locked) g_pipe->set_stretch(!g_keys.sound_as_it_comes);
    if (!g_device_locked && g_keys.sound_device != g_sound_wanted) switch_sound_device();
}

// A device was plugged in or out. The one that plays is gone: the default takes over. The chosen one is back: it plays again. (When the
// system's default changes, SDL follows by itself.)
void sound_device_event(const SDL_AudioDeviceEvent &e) {
    if (e.iscapture || !g_pipe) return;
    if (e.type == SDL_AUDIODEVICEREMOVED) {
        if (g_audio && e.which == g_audio) {
            std::fprintf(stderr, "[audio] the sound device is gone (unplugged?)\n");
            switch_sound_device(true);
        } else {
            list_sound_devices();
        }
    } else {
        const bool was_there = ps2sound::find_device(g_sound_devices, g_keys.sound_device) >= 0;  // (then it would not open: not tried again)
        list_sound_devices();
        const bool back = !was_there && !g_device_locked && g_sound_open.empty() && ps2sound::find_device(g_sound_devices, g_keys.sound_device) >= 0;
        if (!g_audio || back) switch_sound_device();
    }
    if (g_menu.is_open()) menu_paint();
}

void set_volume(int percent) {
    if (percent != g_keys.volume) {
        g_keys.volume = percent;
        rewrite_keys_file([percent](const std::string &t) { return keymap::with_volume(t, percent); }, "volume");
        set_notice("Volume " + std::to_string(percent) + "%");
        std::fprintf(stderr, "[menu] volume %d%%\n", percent);
    }
    g_gain.set(wanted_gain());
    if (g_beep_on) g_beep_request = kBeepVolumeKind;  // the game waits and is silent: this is how loud it is now
}

// what an entry does; step is -1 or 1 for left and right (Enter and a click go forward)
void menu_command(quickmenu::Command c, int step);
// the PC rows of the game's Options list (nopt above): every setting of the F1 menu's Settings pages, read and set through the
// same steps, then the live Game options of recomp.ini
void native_option_rows() {
    using quickmenu::Command;
    if (!nopt::g_rows.empty()) return;
    auto &rows = nopt::g_rows;
    const auto spin = [&](const char *label, const char *help, std::function<std::string()> text, std::function<void(int)> step) {
        nopt::Row r;
        r.label = label, r.help = help, r.text = std::move(text), r.step = std::move(step);
        rows.push_back(std::move(r));
    };
    const auto pick = [&](const char *label, const char *help, std::vector<std::string> values, std::function<int()> get, std::function<void(int)> set) {
        nopt::Row r;
        r.label = label, r.help = help, r.values = std::move(values), r.get = std::move(get), r.set = std::move(set);
        rows.push_back(std::move(r));
    };
    const auto command = [](Command c) { return [c](int d) { menu_command(c, d); }; };
    const auto toggle_to = [](Command c, std::function<int()> get) { return [c, get](int v) { if (get() != v) menu_command(c, 1); }; };
    // Display
    spin("Resolution", "How sharp the 3D picture is drawn", [] { return g_scale_next == keymap::kScaleAuto ? std::string("AUTO") : std::to_string(g_scale_next) + "x"; },
         command(Command::scale));
    spin("Keep full speed", "Lowers the resolution one step while the graphics card cannot keep up", [] { return std::string(g_keys.steady_speed ? "ON" : "OFF"); },
         [](int) { set_steady_speed(!g_keys.steady_speed); });
    spin("Graphics API", "Vulkan or Direct3D 12, from the next start. Above 4x needs Vulkan", [] {
            const std::string now = ps2::graphics_api();
            if (g_keys.graphics_api == 1) return std::string("VULKAN");
            if (g_keys.graphics_api == 2) return std::string("DIRECT3D 12");
            return now == "Vulkan" ? std::string("AUTO (VULKAN)") : std::string("AUTO (DIRECT3D 12)");
        }, command(Command::graphics_api));
    spin("Frame generation", "Adds pictures between the game's own. Smooth: cleanest, a little later. Predict: no delay. Follow: a mix of both", [] {
            static const char *const kNames[] = {"OFF", "SMOOTH", "PREDICT", "FOLLOW"};
            return std::string(kNames[std::clamp(g_keys.frame_generation, 0, 3)]);
        }, command(Command::frame_generation));
    spin("Frame rate limit", "The most pictures a second with frame generation on", [] {
            const std::string n = g_keys.fps_limit <= 0 ? std::string("NO LIMIT") : std::to_string(g_keys.fps_limit);
            return g_keys.frame_generation || g_keys.fps_limit == 60 ? n : n + " (FRAME GENERATION IS OFF)";   // v0.10.9: above 60 it needs it
        }, command(Command::fps_limit));
    spin("Window size", "The size of the game's window", [] {
            if (!g_window || (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN)) return std::string("FULL SCREEN");
            int ww = 0, wh = 0;
            SDL_GetWindowSize(g_window, &ww, &wh);
            const std::string t = std::to_string(ww) + " x " + std::to_string(wh);
            return nopt::has_art("D:" + t) || nopt::words_as_text() ? t : std::string("CUSTOM");
        }, command(Command::window_size));
    {
        const auto get = [] { return g_window && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) ? 0 : 1; };
        pick("Full screen", "Full screen or a window (F11)", {"ON", "OFF"}, get, [get](int v) { if (get() != v) toggle_fullscreen(); });
    }
    for (const recomp::Section &sec : recomp::sections())
        if (sec.aspect169 && sec.live) {
            const auto get = [] { return ps2::g_options.widescreen ? 0 : 1; };
            pick("Widescreen 16:9", "A 16:9 picture instead of 4:3", {"ON", "OFF"}, get, toggle_to(Command::widescreen, get));
            break;
        }
    {
        const auto get = [] { return g_keys.integer_scale ? 0 : 1; };
        pick("Integer scaling", "Every pixel row the same height; may leave borders", {"ON", "OFF"}, get, toggle_to(Command::integer_scale, get));
    }
    {
        const auto get = [] { return g_keys.pause_unfocused ? 0 : 1; };
        pick("Pause in background", "The game waits while another window is in front", {"ON", "OFF"}, get, toggle_to(Command::pause_unfocused, get));
    }
    {
        const auto get = [] { return g_keys.menu_game_runs ? 0 : 1; };
        pick("Game runs behind this menu", "The game goes on while the F1 menu is open", {"ON", "OFF"}, get, toggle_to(Command::menu_game_runs, get));
    }
    spin("Menu style", "The look of the F1 menu", [] {
            static const char *const kSkins[] = {"HAZARD", "JAPANESE", "GAME"};
            return std::string(kSkins[std::clamp(quickmenu::skin(), 0, 2)]);
        }, [](int d) {
            const int n = quickmenu::game_font_loaded() ? 3 : 2;
            for (int k = 0; k < (d > 0 ? 1 : n - 1); ++k) menu_command(Command::menu_skin, 1);
        });
    spin("F1 menu size", "How big the window's own menu (F1) is", [] {
            static const char *const kSizes[] = {"NORMAL", "LARGE", "HUGE"};
            return std::string(kSizes[std::clamp(g_keys.menu_size, 0, 2)]);
        }, command(Command::menu_size));
    spin("Pop-up size", "The size of achievements, notes and key hints", [] {
            static const char *const kSizes[] = {"SMALL", "NORMAL", "LARGE", "HUGE"};
            return std::string(kSizes[std::clamp(g_keys.popup_size, 0, 3)]);
        }, command(Command::popup_size));
    // Picture
    spin("Upscale filter", "How the picture is enlarged to the window (F2)", [] {
            static const char *const kFilters[] = {"RAW", "SOFT", "SHARP", "FSR 1"};
            return std::string(kFilters[std::clamp(g_look / 2, 0, 3)]);
        }, [](int d) { cycle_look(d); });
    spin("Field of view", "How wide the camera sees, in degrees", [] {
            const int game = keymap::game_field_of_view(ps2::g_options.widescreen);
            return g_keys.field_of_view <= 0 ? std::to_string(game) + "\xC2\xB0 (PS2)" : std::to_string(g_keys.field_of_view) + "\xC2\xB0";
        }, command(Command::field_of_view));
    spin("Anti-aliasing", "Smooths jagged edges", [] {
            static const char *const kAa[] = {"OFF", "EDGES", "SMAA LOW", "SMAA MEDIUM", "SMAA HIGH", "SMAA ULTRA", "FXAA", "SUPERSAMPLING", "TEMPORAL"};
            return std::string(kAa[std::clamp(g_keys.smaa ? 1 + g_keys.smaa : (g_look & 1) ? 1 : 0, 0, 8)]);
        }, command(Command::antialias));
    spin("Sharpen", "Brings out fine detail", [] {
            static const char *const kLevels[] = {"OFF", "LOW", "MEDIUM", "HIGH"};
            return std::string(kLevels[std::clamp(g_keys.sharpen, 0, 3)]);
        }, command(Command::sharpen));
    spin("Text and menu filter", "How the game's texts and 2D art are smoothed", [] {
            static const char *const kSharp[] = {"SOFT", "SHARP", "SHARPEST"};
            return std::string(kSharp[std::clamp(g_sharp_next, 0, 2)]);
        }, command(Command::sharp_2d));
    spin("Smooth light bands", "Smooths the bands of slow fades of light, on dark walls and skies", [] { return std::string(g_keys.deband == 2 ? "STRONG" : g_keys.deband ? "ON" : "OFF"); }, command(Command::deband));
    spin("Cutscene black bars", "How dark the black bars in cutscenes are", [] {
            const int b = std::clamp(g_keys.black_bars, 0, 100) / 10 * 10;
            return b == 0 ? std::string("OFF") : std::to_string(b) + " %";
        }, command(Command::black_bars));
    {
        const auto get = [] { return g_keys.wet_look ? 0 : 1; };
        pick("Wet clothes", "Clothes darken as they get soaked", {"ON", "OFF"}, get, toggle_to(Command::wet_look, get));
        // v0.10.29: the distance fog
        spin("Distance fog", "The game's haze in the distance: full, light or off", [] { return std::string(g_keys.fog == 2 ? "OFF" : g_keys.fog == 1 ? "LIGHT" : "GAME"); },
             [](int d) { set_fog_mode((g_keys.fog + (d < 0 ? 2 : 1)) % 3); });
        // v0.10.29: the wet sheen
        if (ps2::drive_steer_available())
            spin("Car windows", "Clear: see the driver and passenger in the taxi. PS2: dark glass", [] { return std::string(g_keys.car_windows ? "CLEAR" : "PS2"); }, [](int) { menu_command(Command::car_windows, 1); });
        spin("Wet shine", "Soaked clothes shine in the light", [] { return std::string(g_keys.wet_sheen ? "ON" : "OFF"); }, [](int) { set_wet_sheen(!g_keys.wet_sheen); });
        // v0.10.63: the hand lamps
        if (lens_rain::knows_when())
            spin("Rain", "Improved: finer, denser rain with rings on the ground. Game: the original streaks", [] { return std::string(g_keys.rain_look ? "IMPROVED" : "GAME"); },
                 [](int) { set_rain_look(!g_keys.rain_look); });
        if (ps2::water_drips_available())
            spin("Water off people", "The drops that fall off wet people. Improved: small and clear. Game: the original white blobs", [] { return std::string(g_keys.water_drips == 2 ? "OFF" : g_keys.water_drips ? "IMPROVED" : "GAME"); },
                 command(Command::water_drips));
        if (ps2::water_drips_available()) {   // v0.10.71
            static const char *const kNames[] = {"Drop size", "Drop length", "Drop brightness", "Number of drops"};
            static const char *const kHelp[] = {"How wide the drops off wet people are", "How long the drops off wet people are", "How bright the drops off wet people are", "How many drops fall off wet people"};
            for (int i = 0; i < 4; ++i)
                spin(kNames[i], kHelp[i], [i] { return g_keys.water_drips == 2 ? std::string("NO DROPS") : std::to_string(g_keys.drip_tune[i]) + " %"; },
                     command(static_cast<Command>(static_cast<int>(Command::drip_size) + i)));
        }
        if (ps2::hand_light_available())
            spin("Flashlight and lanterns", "Soft: a natural beam. Game: the original flat patch of light", [] { return std::string(g_keys.hand_light ? "SOFT" : "GAME"); },
                 [](int) { set_hand_light_mode(!g_keys.hand_light); });
        if (ps2::hand_light_available())   // v0.10.72
            spin("Shadows from lamps", "People and things throw shadows in the light of flashlights, lanterns and headlights", [] { return std::string(g_keys.lamp_shadows ? "ON" : "OFF"); }, command(Command::lamp_shadows));
        spin("The map cleans itself", "Never: he cleans it himself. Take the map out with dry clothes and he wipes it with his sleeve. Each hero has their own map",
             [] { static const char *const k[] = {"NEVER", "SLOWLY", "SOONER", "QUICKLY"}; return std::string(k[std::clamp(g_keys.map_dirt, 0, 3)]); }, command(Command::map_dirt));
        // v0.10.62: the crowd's cut-out people
        if (crowd_cards_available())
            spin("Distant crowd", "The flat people far away: standing upright, or always facing the camera", [] { return std::string(g_keys.crowd_cards ? "UPRIGHT" : "FACE CAMERA"); },
                 [](int) { set_crowd_cards_mode(!g_keys.crowd_cards); });
    }
    {
        spin("Rain on the camera", "Drops and snow on the screen while he is out in them: how much", [] { return nopt::upper(keymap::lens_rain_word(lens_rain::level())); }, command(Command::lens_rain));
        spin("Splashes on the camera", "Water, steam, dust, snow and fire close by reach the camera too", [] { return std::string(g_keys.lens_splash ? "ON" : "OFF"); }, command(Command::lens_splash));
        spin("Weather on map and HUD", "The map's paper gets wet, snow settles on it and the compass, a fire dries them", [] { return std::string(g_keys.ui_weather ? "ON" : "OFF"); }, command(Command::ui_weather));
        spin("Drops on the camera, size", "The size of the drops on the camera", [] { return nopt::upper(keymap::lens_size_word(g_keys.lens_size)); }, command(Command::lens_size));
    }
    // Sound
    spin("Master volume", "The volume of the game", [] {
            const int v = std::clamp(static_cast<int>(g_master_volume), 0, 100) / 10 * 10;
            return v == 0 ? std::string("MUTE") : std::to_string(v) + " %";
        }, command(Command::master_volume));
    {
        spin("Reverb", "Room: the echo of the place he is in. Game: the original. Or none", [] { return std::string(g_keys.reverb == 2 ? "ROOM" : g_keys.reverb ? "GAME" : "OFF"); },
             command(Command::reverb));
    }
    // v0.10.29: how the sound chip reads its voices between their samples
    spin("Sound quality", "High: clearer voices. Original: as on the PS2",
         [] { return std::string(g_keys.sound_quality ? "HIGH" : "ORIGINAL"); }, [](int) {
             g_keys.sound_quality = !g_keys.sound_quality;
             ps2::set_sound_quality(g_keys.sound_quality);
             rewrite_keys_file([](const std::string &t) { return keymap::with_sound_quality(t, g_keys.sound_quality); }, "sound quality");
             set_notice(g_keys.sound_quality ? "Sound quality: high (cubic interpolation)" : "Sound quality: original (linear interpolation)");
         });
    spin("3D sound", "Wide: for speakers. Headphones: the sound comes from around you",   // v0.10.35
         [] { return std::string(g_keys.sound_space == 2 ? "HEADPHONES" : g_keys.sound_space == 1 ? "WIDE" : "OFF"); }, command(Command::sound_space));
    if (ps2::subtitles_available() && subtitles_jp::loaded()) {
        const auto get = [] { return g_keys.subtitles_jp ? 1 : 0; };
        pick("Subtitles", "The language of the spoken lines' text", {"ENGLISH", "JAPANESE"}, get, toggle_to(Command::subtitles, get));
    }
    // Controls
    // rawdanger-recomp v0.10.28: the keys page (keyboard, mouse and controller buttons) from the game's own list
    spin("Controls", "Change keys and pad buttons", [] { return std::string("CHANGE"); },
         [](int) {
             open_menu("the game's Options screen: Keys and controller");
             g_menu.open_native_keys();
             g_key_note.clear();
             menu_paint();
         });
    parse_mouse_look();
    if (g_look_yaw.set) {
        const auto get = [] { return g_keys.mouse_look ? 0 : 1; };
        pick("Mouse look", "The mouse turns the camera", {"ON", "OFF"}, get, toggle_to(Command::mouse_look, get));
        if (ps2::camera_orbit_available()) {
            const auto get_orbit = [] { return g_keys.camera_orbit ? 0 : 1; };
            pick("Camera up / down", "Orbit: the camera circles him. PS2: it tilts up and down", {"ORBIT", "PS2"}, get_orbit, toggle_to(Command::camera_orbit, get_orbit));
        }
        if (ps2::free_camera_available()) {
            const auto get_free = [] { return g_keys.free_camera ? 1 : 0; };
            pick("Fixed cameras", "On: the game's fixed shots. Off: your own camera everywhere", {"ON", "OFF"}, get_free, toggle_to(Command::free_camera, get_free));
        }
        if (tilt_section() >= 0) {   // v0.10.74
            const auto get_tilt = [] { return tilt_on() ? 0 : 1; };
            pick("Camera tilt", "Wide: look further up and down. PS2: the original's small range", {"WIDE", "PS2"}, get_tilt, toggle_to(Command::camera_tilt, get_tilt));
        }
        if (ps2::first_view_available()) {   // v0.10.74
            const auto get_toggle = [] { return g_keys.first_person_toggle ? 1 : 0; };
            pick("First person", "Hold the key to look through his eyes, or press once to start and once to end", {"HOLD", "PRESS"}, get_toggle, toggle_to(Command::first_person_toggle, get_toggle));
            const auto get_walk = [] { return g_keys.first_person_walk ? 0 : 1; };
            pick("Walk in first person", "On: he walks as always. Off: he stands still, as on the PS2", {"ON", "OFF"}, get_walk, toggle_to(Command::first_person_walk, get_walk));
        }
        if (ps2::first_view_available()) {   // v0.10.32 (v0.10.33: the camera's words are enough, the host call is not needed)
            spin("First-person field of view", "How wide the view is while looking around (Triangle / right mouse)", [] {
                    const int game = keymap::game_field_of_view(ps2::g_options.widescreen);
                    return g_keys.first_person_fov <= 0 ? std::to_string(game) + "\xC2\xB0 (PS2)" : std::to_string(g_keys.first_person_fov) + "\xC2\xB0";
                }, command(Command::first_person_fov));
            const auto get_body = [] { return g_keys.first_person_body ? 0 : 1; };
            pick("Body in first person", "See his body and legs when looking down", {"ON", "OFF"}, get_body, toggle_to(Command::first_person_body, get_body));
        }
        if (ps2::drive_steer_available()) {   // v0.10.74
            const auto get_seat = [] { return g_keys.drive_view ? 1 : 0; };
            pick("Driving view", "Drive the taxi from behind it or from the driver's seat. X or L3 switches while driving", {"OUTSIDE", "DRIVER'S SEAT"}, get_seat, toggle_to(Command::drive_view, get_seat));
        }
        if (ps2::drive_steer_available()) {   // v0.10.33
            const auto get_steer = [] { return g_keys.drive_steer ? 0 : 1; };
            pick("Car steering", "Car: W drives ahead, A / D turn. Camera: the stick points where to go, as on the PS2", {"CAR", "CAMERA"}, get_steer, toggle_to(Command::drive_steer, get_steer));
        }
        if (ps2::drive_back_available()) {   // v0.10.32
            const auto get_back = [] { return g_keys.drive_back ? 0 : 1; };
            pick("Stick back reverses the car", "On: S brakes, then backs up. Off: it turns the car round, as on the PS2", {"ON", "OFF"}, get_back, toggle_to(Command::drive_back, get_back));
        }
        if (ps2::drive_steer_available()) {   // v0.10.68
            const auto get_row = [] { return g_keys.boat_steer ? 0 : 1; };
            pick("Rowing", "Hold: W keeps rowing, A / D turn, S backs up. PS2: one press of Cross is one stroke", {"HOLD", "PS2"}, get_row, toggle_to(Command::boat_steer, get_row));
        }
        if (ps2::head_follow_available()) {
            const auto get_head = [] { return g_keys.head_follow ? 0 : 1; };
            pick("Head follows camera", "His head turns to where you look", {"ON", "OFF"}, get_head, toggle_to(Command::head_follow, get_head));
            const auto get_anim = [] { return g_keys.anim_layers ? 0 : 1; };
            pick("Body language", "Breathing, shivering, leaning, glances, and the sway of clothes and hair", {"ON", "OFF"}, get_anim, toggle_to(Command::anim_layers, get_anim));
        }
        spin("Mouse speed", "How fast the mouse turns the camera", [] {
                char t[16];
                std::snprintf(t, sizeof t, "%.1f", std::clamp(std::round(g_keys.look_speed * 5.0) / 5.0, 0.2, 4.0));
                return std::string(t);
            }, command(Command::mouse_speed));
        const auto get_x = [] { return (g_keys.mouse_invert & 1) ? 1 : 0; };
        pick("Mouse left / right", "Which way the camera turns with the mouse", {"NORMAL", "INVERTED"}, get_x, toggle_to(Command::mouse_invert_x, get_x));
        spin("Mouse wheel", "What the wheel changes: his pace, the camera's distance or the field of view", [] { return std::string(g_keys.mouse_wheel == 1 ? "ZOOM" : g_keys.mouse_wheel == 2 ? "FOV" : "WALK / RUN"); },
             [](int d) { menu_command(Command::mouse_wheel, d); });
        spin("Click of the wheel", "Puts the camera's zoom (or the field of view the wheel changed) back", [] { return std::string(g_keys.wheel_click ? "RESET ZOOM" : "OFF"); },
             [](int d) { menu_command(Command::wheel_click, d); });
        const auto get_y = [] { return (g_keys.mouse_invert & 2) ? 1 : 0; };
        pick("Mouse up / down", "Which way the camera tilts with the mouse", {"NORMAL", "INVERTED"}, get_y, toggle_to(Command::mouse_invert, get_y));
    }
    if (std::getenv("PS2_PROMPT_FONT_KEY")) {
        const auto get = [] { return g_keys.key_prompts ? 0 : 1; };
        pick("Your keys in texts", "The game's texts name your keys instead of PlayStation buttons", {"ON", "OFF"}, get, toggle_to(Command::key_prompts, get));
    }
    {
        const auto get = [] { return g_keys.keys_on_screen ? 0 : 1; };
        pick("Keys on screen", "A list of your keys at the left (F10)", {"ON", "OFF"}, get, toggle_to(Command::keys_on_screen, get));

    // v0.10.28: rows with no painted words (the window draws their words, layer_texts): the rest of the F1 settings, and the Debug tab
    {
        spin("Overscan crop", "Cuts off the rough edges of the PS2's picture", [] {
                static const char *const kCrop[] = {"OFF", "3%", "5%", "7%", "10%"};
                return std::string(kCrop[std::clamp(g_overscan, 0, 4)]);
            }, command(Command::overscan));
        spin("Ambient occlusion", "Soft shading in corners and under things", [] {
                static const char *const kLevels[] = {"OFF", "LIGHT", "STRONG", "HIGH"};
                return std::string(kLevels[std::clamp(ps2::ambient_occlusion(), 0, 3)]);
            }, command(Command::ambient_occlusion));
        // v0.10.36: the picture's effects
        {
            static const char *const kNames[6][2] = {{"Bloom", "Bright lights glow"}, {"Depth of field", "Soft near and far, in scenes"},
                                                     {"Motion blur", "Smears as the camera turns"}, {"Colour grade", "A film look over the picture"},
                                                     {"Contact shadows", "Dark contact under feet and legs"}, {"Characters' shadows", "The game's own, or improved: soft edges"}};
            static const Command kCommands[6] = {Command::bloom, Command::depth_of_field, Command::motion_blur, Command::colour_grade, Command::contact_shadows, Command::hero_shadow};
            for (int k = 0; k < 6; ++k)
                spin(kNames[k][0], kNames[k][1], [k] {
                        std::string s = k == 1 && g_keys.post[1] == 1 ? "IN SCENES" : k == 3 && g_keys.post[3] == 4 ? "BLEACH BYPASS" : keymap::post_effect_value(k, g_keys.post[k]);
                        for (char &ch : s) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                        return s;
                    }, command(kCommands[k]));
        }
        if (blur_section() >= 0)
            spin("PS2 picture filter", "The game's original glow, tint and haze", [] { return std::string(post_filter_on() ? "ON" : "OFF"); }, command(Command::game_blur));
        // v0.10.28: the live map
        // v0.10.29: softer character lighting
        spin("Character lighting", "Soft: the light fades gently into shade. Game: as on the PS2", [] { return std::string(g_keys.char_light ? "SOFT" : "GAME"); },
             [](int) { set_char_light(!g_keys.char_light); });
        // v0.10.29: the rim light
        spin("Rim light", "A thin light along the characters' edges", [] { return std::string(g_keys.rim_light == 2 ? "STRONG" : g_keys.rim_light == 1 ? "SOFT" : "OFF"); },
             [](int d) { set_rim_light((g_keys.rim_light + (d < 0 ? 2 : 1)) % 3); });
        // v0.10.29: the dynamic HUD
        if (ps2::hud_fade_known()) {
            spin("Show the HUD", "Always, while he moves, only when he is wet, cold or hurt, or never",
                 [] { return nopt::upper(keymap::hud_word(g_keys.hud_show)); }, [](int d) { set_hud_show(g_keys.hud_show + d); });
            spin("HUD stays for", "How long it stays once it is no longer needed", [] { return std::to_string(g_keys.hud_after) + " S"; },
                     [](int d) { set_hud_after(d); });
        }
        // v0.10.29: the HUD's shape in widescreen
        if (ps2::hud_fade_known())
            spin("HUD shape", "In widescreen: 4:3 keeps the round icons round", [] { return std::string(g_keys.hud_shape ? "4:3" : "STRETCHED"); },
                 [](int) { set_hud_shape(!g_keys.hud_shape); });
        spin("Live map", "A small map in a corner (M opens it)", [] { return nopt::upper(keymap::live_map_size_word(g_keys.live_map)); },
             [](int d) { set_live_map(4, d); });
        spin("Live map scale", "1:1 is the scale of the game's map screen", [] { return std::string(g_keys.live_map_zoom == 1 ? "1:1" : g_keys.live_map_zoom == 2 ? "3/4" : "1/2"); },
             [](int d) { set_live_map(1, d); });
        spin("Show the live map", "Only while he moves, or always", [] { return std::string(g_keys.live_map_show ? "MOVING" : "ALWAYS"); },
             [](int d) { set_live_map(6, d); });
        spin("Live map stays for", "How long it stays once he stops", [] { return std::to_string(g_keys.live_map_after) + " S"; },
                 [](int d) { set_live_map(7, d); });
        spin("Live map in cutscenes", "Show it in cutscenes too", [] { return std::string(g_keys.live_map_events ? "ON" : "OFF"); },
             [](int d) { set_live_map(8, d); });
        spin("Live map while driving", "Show it while driving too", [] { return std::string(g_keys.live_map_car ? "ON" : "OFF"); },
             [](int d) { set_live_map(9, d); });
        spin("Live map turns", "With the player, or north always up", [] { return std::string(g_keys.live_map_turn ? "PLAYER" : "NORTH"); },
             [](int d) { set_live_map(5, d); });
        spin("Live map corner", "Where it is on the screen", [] { return nopt::upper(keymap::live_map_corner_word(g_keys.live_map_corner)); },
             [](int d) { set_live_map(2, d); });
        // v0.10.57: the rest of the live map's settings, out of Settings > Debug
        spin("Live map opacity", "How solid it is", [] { return std::to_string(g_keys.live_map_opacity) + " %"; },
             [](int d) { set_live_map(3, d); });
        spin("Live map title", "The area's name along its top", [] { return std::string(g_keys.live_map_name ? "ON" : "OFF"); },
             [](int d) { set_live_map(10, d); });
        spin("Live map place names", "Names beside the marked places", [] { return std::string(g_keys.live_map_labels ? "NAMED" : "PLAIN"); },
             [](int d) { set_live_map(11, d); });
        spin("Live map paper", "The sheet of paper behind the map, or the drawing alone", [] { return std::string(g_keys.live_map_paper ? "SHOWN" : "HIDDEN"); },
             [](int d) { set_live_map(16, d); });
        spin("Live map note slips", "The slip of paper at each marked place", [] { return std::string(g_keys.live_map_notes ? "SHOWN" : "HIDDEN"); },
             [](int d) { set_live_map(18, d); });
        spin("Live map save points", "Every save point, or only those he has been near", [] { return std::string(g_keys.live_map_saves ? "ALL" : "FOUND"); },
             [](int d) { set_live_map(17, d); });
        {   // v0.10.64 (v0.10.65: always there: the list is made once)
            static const char *const kLook[4][2] = {{"Names size", "How big the points' names are"}, {"Names colour", "The colour of the points' names"},
                                                    {"Names style", "On a dark band, outlined, or with a shadow"}, {"Names shown", "Every name on the sheet, or only those near the hero"}};
            for (int n = 0; n < 4; ++n) spin(kLook[n][0], kLook[n][1], [n] { return nopt::upper(live_map_label_text(n)); }, [n](int d) { set_live_map(12 + n, d); });
        }
        spin("Live map rooms", "The whole floor, or only the parts he has found", [] { return std::string(livemap::g_all ? "EVERY PART" : "FOUND"); },
             [](int) {
                 livemap::g_all = !livemap::g_all;
                 set_notice(livemap::g_all ? "Live map: every part of each floor" : "Live map: the parts found, as the game's map screen");
             });
#ifdef PS2_GPU
        unsigned packs = 0, pictures = 0, dumped = 0, streamed = 0;
        if (g_gpu_present && ps2::texture_replacing()) ps2::texture_counts(packs, pictures, dumped, streamed);
        if (packs)
            spin("Texture packs", "Use replacement textures", [] { return std::string(ps2::texture_packs() ? "ON" : "OFF"); },
                 [](int) { set_texture_packs_saved(!ps2::texture_packs()); });
#endif
        if (text_voice::available())
            spin("Extra voices", "Voices for the lines the game leaves silent", [] { return std::string(g_keys.ai_voices ? "ON" : "OFF"); },
                 command(Command::ai_voices));
        spin("Debug tools", "Test switches and logs", [] { return std::string("OPEN"); },
             [](int) {
                 open_menu("the game's Options screen: Debug tools");
                 g_menu.open_native_tab(quickmenu::Menu::kDebugTab);
                 if (quickmenu::game_font_loaded()) quickmenu::set_skin(2);
                 menu_paint();
             });
    }    }
    // Game options: the live sections of recomp.ini (the widescreen one is above)
    for (std::size_t i = 0; i < recomp::sections().size() && rows.size() < static_cast<std::size_t>(nopt::kMaxRows); ++i) {
        const recomp::Section &sec = recomp::sections()[i];
        if (!sec.live || sec.aspect169) continue;
        if (static_cast<int>(i) == blur_section() || static_cast<int>(i) == tilt_section()) continue;   // (v0.10.28: the "PS2 filter" row above; v0.10.74: the camera's)
        std::string label = nopt::has_art("L:" + sec.label) || nopt::words_as_text() ? sec.label : sec.name;
        std::string help = "Game option (recomp.ini)";
        nopt::Row r;
        r.label = label, r.help = help, r.values = {"ON", "OFF"};
        r.get = [i] { return recomp::sections()[i].on ? 0 : 1; };
        r.set = [i](int v) {
            if ((recomp::sections()[i].on ? 0 : 1) == v) return;
            std::string note;
            recomp::toggle(i, note), sync_jp_textures();
            set_notice(note.empty() ? recomp::sections()[i].label + (recomp::sections()[i].on ? ": on" : ": off") : note);
        };
        rows.push_back(std::move(r));
    }
    // v0.10.65 (a recording: "the options are bugged in the game, it keeps switching on and off on it's own"): the list had more rows
    // than kMaxRows since v0.10.64 (the names' four). The values the game sets are looked for in g_pending[row] for every row each
    // frame, so the rows past its end read whatever lies behind it as a value just set: they switched by themselves ("Debug tools"
    // opened at the start of the game), and their own reset wrote there. The list is never longer than the table now.
    if (rows.size() > static_cast<std::size_t>(nopt::kMaxRows)) {
        std::fprintf(stderr, "[options] %zu rows, room for %d: the last ones are left out\n", rows.size(), nopt::kMaxRows);
        rows.resize(static_cast<std::size_t>(nopt::kMaxRows));
    }
}

// rawdanger-recomp v0.10.29: softer character lighting, kept in keys.ini
void set_fog_mode(int mode) {
    g_keys.fog = std::clamp(mode, 0, 2);
    ps2::set_fog(g_keys.fog);
    rewrite_keys_file([](const std::string &t) { return keymap::with_fog(t, g_keys.fog); }, "fog");
}
void set_post_effect_value(int which, int value) {   // v0.10.36
    static const char *const kWhat[6] = {"Bloom", "Depth of field", "Motion blur", "Colour grade", "Contact shadows", "Characters' shadows"};
    static const char *const kFile[6] = {"bloom", "depth of field", "motion blur", "colour grade", "contact shadows", "characters' shadows"};
    g_keys.post[which] = value;
    if (!std::getenv("PS2_POST")) ps2::set_post_effect(which, value);
    rewrite_keys_file([which](const std::string &t) { return keymap::with_post_effect(t, which, g_keys.post[which]); }, kFile[which]);
    const std::string word = which == 1 && value == 1 ? "in scenes (while the black bars are up)" : which == 3 && value == 4 ? "bleach bypass" :
                             which == 5 && value == 0 ? "the game's (its blob from above)" : keymap::post_effect_value(which, value);
    set_notice(std::string(kWhat[which]) + ": " + word);
}
// v0.10.65 (recordings: "bad performance", at 3x with the card 85 to 97 % busy and 28 to 54 pictures a second): "Hold full speed". Each
// second: below 57 pictures with the card the reason, three seconds in a row, one resolution step down; back up one step once the
// higher one would fit (the card's time grows with the pixels) for eight seconds. A climb that had to be undone within half a minute
// is not tried again for two minutes. Only while playing at the game's full speed, never above the resolution chosen, never saved.
int chosen_scale() {
    int use = g_scale_next;
    if (use == keymap::kScaleAuto) {
        SDL_DisplayMode mode;
        use = SDL_GetDesktopDisplayMode(0, &mode) == 0 && mode.h > 0 ? std::clamp((mode.h + 447) / 448, 1, 6) : 2;
    }
    return std::min(use, static_cast<int>(ps2::max_internal_scale()));
}
void steady_speed_step(double pictures, double busy) {
    static int slow = 0, fine = 0;
    static Uint32 climbed_at = 0, wait_until = 0;
    static const char *test = std::getenv("PS2_STEADY_TEST");   // "FPS,BUSY": those numbers in place of the measured ones
    if (test) std::sscanf(test, "%lf,%lf", &pictures, &busy);
    const int chosen = chosen_scale(), now = g_steady_scale ? g_steady_scale : chosen;
    const auto go = [&](int to, const char *why) {
        g_steady_scale = to >= chosen ? 0 : to, slow = fine = 0;
        ps2::set_internal_scale(static_cast<unsigned>(std::min(to, chosen)));
        std::fprintf(stderr, "[steady] %dx to %dx: %s (%.0f pictures a second, the card %.0f %% busy)\n", now, std::min(to, chosen), why, pictures, busy);
    };
    if (!g_keys.steady_speed || g_scale_locked || g_keys.low_res || g_other_renderer || g_scale_next == keymap::kScaleAuto) {   // ("auto" has dynamic_scale)
        if (g_steady_scale) go(chosen, "switched off");
        return;
    }
    if (g_menu.is_open() || ps2::ld32(0x48F488u) != 21u) { slow = fine = 0; return; }
    const double full = ps2::g_options.pal ? 50.0 : 60.0;
    slow = pictures < full * 0.95 && busy >= 72.0 ? slow + 1 : 0;
    const double higher = busy * (now + 1.0) * (now + 1.0) / (now * static_cast<double>(now));
    fine = now < chosen && pictures > full * 0.985 && higher < 78.0 ? fine + 1 : 0;
    const Uint32 at = SDL_GetTicks();
    if (slow >= 3 && now > 1) {
        if (climbed_at && at - climbed_at < 30000) wait_until = at + 120000;
        go(now - 1, "the card cannot hold it");
    } else if (fine >= 8 && static_cast<Sint32>(at - wait_until) >= 0) {
        climbed_at = at;
        go(now + 1, "there is room");
    }
}
void set_steady_speed(bool on) {
    g_keys.steady_speed = on ? 1 : 0;
    rewrite_keys_file([](const std::string &t) { return keymap::with_steady_speed(t, g_keys.steady_speed); }, "hold full speed");
    set_notice(on ? "Keep full speed: on" : "Keep full speed: off (always the resolution you chose)");
    if (!on) steady_speed_step(60.0, 0.0);
}
void set_rain_look(bool improved) {   // v0.10.65
    g_keys.rain_look = improved ? 1 : 0;
    rewrite_keys_file([](const std::string &t) { return keymap::with_rain_look(t, g_keys.rain_look); }, "rain");
    set_notice(improved ? "Rain: improved" : "Rain: the game's");
}
void set_hand_light_mode(bool soft) {
    g_keys.hand_light = soft ? 1 : 0;
    ps2::set_hand_light(g_keys.hand_light);
    rewrite_keys_file([](const std::string &t) { return keymap::with_hand_light(t, g_keys.hand_light); }, "hand light");
}
void set_crowd_cards_mode(bool upright) {
    g_keys.crowd_cards = upright ? 1 : 0;
    ps2::set_crowd_cards(g_keys.crowd_cards);
    rewrite_keys_file([](const std::string &t) { return keymap::with_crowd_cards(t, g_keys.crowd_cards); }, "crowd cut-outs");
}
void set_wet_sheen(bool on) {
    g_keys.wet_sheen = on ? 1 : 0;
    ps2::set_wet_sheen(g_keys.wet_sheen);
    rewrite_keys_file([](const std::string &t) { return keymap::with_wet_sheen(t, g_keys.wet_sheen); }, "wet sheen");
}
void set_rim_light(int mode) {
    g_keys.rim_light = std::clamp(mode, 0, 2);
    ps2::set_rim_light(g_keys.rim_light);
    rewrite_keys_file([](const std::string &t) { return keymap::with_rim_light(t, g_keys.rim_light); }, "rim light");
}
void set_char_light(bool soft) {
    g_keys.char_light = soft ? 1 : 0;
    ps2::set_char_light(g_keys.char_light);
    rewrite_keys_file([](const std::string &t) { return keymap::with_char_light(t, g_keys.char_light); }, "character light");
    g_recomp_note = soft ? "Character lighting: soft" : "Character lighting: the game's";
    set_notice(g_recomp_note);
}

// rawdanger-recomp v0.10.29: the dynamic HUD on (moving) or off (always), kept in keys.ini
// v0.10.29: the HUD keeps its 4:3 shape in widescreen
void set_hud_shape(bool kept) {
    g_keys.hud_shape = kept ? 1 : 0;
    ps2::set_hud_aspect(kept);
    rewrite_keys_file([](const std::string &t) { return keymap::with_hud_shape(t, g_keys.hud_shape); }, "HUD shape");
    g_recomp_note = kept ? "HUD shape: as on a 4:3 screen (in widescreen)" : "HUD shape: stretched with the picture, as the game draws it";
    set_notice(g_recomp_note);
}
// v0.10.29: the HUD: 0 always, 1 while moving (or wet, cold, hurt), 2 only while needed (wet, cold, hurt), 3 off
void set_hud_show(int mode) {
    g_keys.hud_show = (mode + 4) % 4;
    rewrite_keys_file([](const std::string &t) { return keymap::with_hud(t, g_keys); }, "HUD");
    static const char *const say[] = {"HUD: always shown, as the game draws it", "HUD: shown while the hero moves, is wet, cold or hurt; it fades when he stands still",
                                      "HUD: shown only while it tells something: wet, cold or hurt", "HUD: hidden"};
    g_recomp_note = say[g_keys.hud_show];
    set_notice(g_recomp_note);
}
// v0.10.29: how long the HUD stays (seconds: 2, 4, 8, 15)
const int kStaySeconds[] = {2, 4, 8, 15};
int next_stay(int now, int d) {
    int i = 0;
    while (i < 3 && kStaySeconds[i] < now) ++i;
    return kStaySeconds[std::clamp(i + d, 0, 3)];
}
void set_hud_after(int d) {
    g_keys.hud_after = next_stay(g_keys.hud_after, d);
    rewrite_keys_file([](const std::string &t) { return keymap::with_hud(t, g_keys); }, "HUD");
    g_recomp_note = "HUD stays " + std::to_string(g_keys.hud_after) + " s after it is no longer needed";
    set_notice(g_recomp_note);
}

// v0.10.64: the names' settings in words: 0 the size, 1 the colour, 2 the style, 3 how near the hero has to be
std::string live_map_label_text(int what) {
    const keymap::Config &k = g_keys;
    if (what == 3) return k.live_map_label_range ? "within " + std::to_string(k.live_map_label_range) + " m" : std::string("all");
    return keymap::live_map_label_word(what, what == 0 ? k.live_map_label_size : what == 1 ? k.live_map_label_colour : k.live_map_label_style);
}
// rawdanger-recomp v0.10.28: the live map's settings, kept in keys.ini: what 0 size (off, small, medium, large), 1 zoom (1 to 3),
// 2 corner, 3 opacity (40 to 100 by 10); d the step (+1 / -1)
void set_live_map(int what, int d) {
    keymap::Config &k = g_keys;
    if (what == 4 || what == 0) k.live_map = (k.live_map + d + 4) % 4;
    else if (what == 1) k.live_map_zoom = (k.live_map_zoom - 1 + d + 3) % 3 + 1;   // (v0.10.57: wraps round: Enter alone was stuck at 3)
    else if (what == 2) k.live_map_corner = (k.live_map_corner + d + 4) % 4;
    else if (what == 5) k.live_map_turn = !k.live_map_turn;
    else if (what == 6) k.live_map_show = !k.live_map_show;
    else if (what == 7) k.live_map_after = next_stay(k.live_map_after, d);   // v0.10.29
    else if (what == 8) k.live_map_events = !k.live_map_events;
    else if (what == 9) k.live_map_car = !k.live_map_car;
    else if (what == 10) k.live_map_name = !k.live_map_name;   // v0.10.57
    else if (what == 11) {   // v0.10.60 (the pages laid out again)
        k.live_map_labels = !k.live_map_labels;
        for (auto &page : livemap::g_pages) page.second.flags_hash = ~0ull;
    }
    else if (what >= 12 && what <= 14) {   // v0.10.64: the names' size, colour and style
        int &v = what == 12 ? k.live_map_label_size : what == 13 ? k.live_map_label_colour : k.live_map_label_style;
        const int n = what == 12 ? 4 : what == 13 ? 6 : 3;
        v = (v + d + n) % n;
    } else if (what == 16) k.live_map_paper = !k.live_map_paper;   // v0.10.65
    else if (what == 18) k.live_map_notes = !k.live_map_notes;
    else if (what == 17) k.live_map_saves = !k.live_map_saves;
    else if (what == 15) {
        static constexpr int kMetres[5] = {5, 10, 20, 40, 0};
        int at = 4;
        for (int i = 0; i < 5; ++i) if (kMetres[i] == k.live_map_label_range) at = i;
        k.live_map_label_range = kMetres[(at + d + 5) % 5];
    }
    else k.live_map_opacity = 40 + ((std::clamp(k.live_map_opacity, 40, 100) - 40) / 10 + d + 7) % 7 * 10;   // (v0.10.57: 40 to 100, wraps round: Enter alone was stuck at 100)
    rewrite_keys_file([](const std::string &t) { return keymap::with_live_map(t, g_keys); }, "live map");
    g_recomp_note = std::string("Live map: ") + keymap::live_map_size_word(k.live_map) + ", zoom " + std::to_string(k.live_map_zoom) + ", " +
                    keymap::live_map_corner_word(k.live_map_corner) + ", " + std::to_string(k.live_map_opacity) + " %";
    if (what == 16) g_recomp_note = k.live_map_paper ? "Live map paper: shown" : "Live map paper: hidden, the drawing alone";
    if (what == 18) g_recomp_note = k.live_map_notes ? "Live map note slips: shown" : "Live map note slips: hidden (the names stay)";
    if (what == 17) g_recomp_note = k.live_map_saves ? "Live map save points: all" : "Live map save points: only those he has been near";
    if (what >= 12 && what <= 15) g_recomp_note = std::string("Live map names: ") + live_map_label_text(what - 12);
}

#ifdef PS2_GPU
// rawdanger-recomp v0.10.28: the texture packs on or off, kept in keys.ini
void set_texture_packs_saved(bool on) {
    ps2::set_texture_packs(on);
    g_keys.texture_packs = on ? 1 : 0;
    rewrite_keys_file([on](const std::string &t) { return keymap::with_texture_packs(t, on ? 1 : 0); }, "texture packs");
    g_recomp_note = on ? "Texture packs on (textures\\)" : "Texture packs off: the game's own pictures";
    set_notice(on ? "Texture packs: on" : "Texture packs: off");
}
#endif

// rawdanger-recomp: F10 / Settings > Controls: the keys at the left of the screen while playing, kept in keys.ini
void toggle_keys_on_screen() {
    g_keys.keys_on_screen = g_keys.keys_on_screen ? 0 : 1;
    rewrite_keys_file([](const std::string &t) { return keymap::with_keys_on_screen(t, g_keys.keys_on_screen); }, "keys on screen");
    set_notice(g_keys.keys_on_screen ? "Keys on screen: on (F10 hides them)" : "Keys on screen: off (F10 shows them)");
    menu_paint();
}

// v0.10.51: the fields of view by one degree (the game's own, then 30 to 130), round at the ends; held down (steps closer than a
// fifth of a second, after the fourth) they go by five, on the fives. which: 0 the follow camera, 1 first person (their own runs)
int next_field_of_view(int now, int step, int which) {
    static std::chrono::steady_clock::time_point last[2];
    static int run[2] = {0, 0};
    const auto t = std::chrono::steady_clock::now();
    run[which] = t - last[which] < std::chrono::milliseconds(200) ? run[which] + 1 : 0;
    last[which] = t;
    const int by = run[which] >= 4 ? 5 : 1;
    if (now <= 0) return step < 0 ? 130 : 30;
    int next = by == 5 ? (step < 0 ? (now - 1) / 5 * 5 : (now / 5 + 1) * 5) : now + (step < 0 ? -1 : 1);
    if (next < 30 || next > 130) return 0;
    return next;
}

void menu_command(quickmenu::Command c, int step) {
    using quickmenu::Command;
    switch (c) {
    case Command::recomp: g_recomp_note = recomp::loaded() ? "" : "Built without RawDangerPC.exe: nothing to switch"; break;
    case Command::graphics: break;  // (the menu has switched to its Graphics page)
    case Command::back: break;
    case Command::widescreen: {
        // the game's widescreen option, the same switch as on the Game options page
        bool found = false;
        for (std::size_t i = 0; i < recomp::sections().size(); ++i)
            if (recomp::sections()[i].aspect169 && recomp::sections()[i].live) {
                std::string note;
                const bool wide = ps2::g_options.widescreen;
                recomp::toggle(i, note), sync_jp_textures();
                if (wide != ps2::g_options.widescreen) { g_tex_w = 0; fit_window_to_shape(); }
                set_notice(note);
                found = true;
                break;
            }
        if (!found) set_notice("This game has no widescreen option");
        break;
    }
    case Command::antialias: {
        // off -> smooth edges (the edge blend of the looks) -> SMAA low, medium, high, ultra -> FXAA (on the picture) -> supersampling
        // -> off; at once
        int aa = g_keys.smaa ? 1 + g_keys.smaa : (g_look & 1) ? 1 : 0;
        const bool was_ssaa = g_keys.smaa == 6;
        aa = (aa + step + 9) % 9;
        g_look = (g_look & ~1) | (aa == 1 ? 1 : 0);
        g_keys.look = g_look;
        g_keys.smaa = aa >= 2 ? aa - 1 : 0;
        if (g_keys.smaa >= 1 && g_keys.smaa <= 5) ps2::set_smaa_quality(g_keys.smaa == 5 ? 8u : static_cast<unsigned>(g_keys.smaa));
        apply_video_options();
        if (!g_look_forced) rewrite_keys_file([](const std::string &t) { return keymap::with_look(t, g_look); }, "look");
        rewrite_keys_file([](const std::string &t) { return keymap::with_smaa(t, g_keys.smaa); }, "smaa");
        static const char *const kAa[] = {"off", "smooth edges", "SMAA low", "SMAA medium", "SMAA high", "SMAA ultra", "FXAA", "supersampling", "temporal"};
        ps2::set_temporal_aa(g_keys.smaa == 7);   // v0.10.73
        std::string extra;
        if ((g_keys.smaa == 6) != was_ssaa && !g_scale_locked) {
            // v0.10.13: supersampling draws the game at twice the screen's height (or the most the graphics hold) and the window
            // reduces it, every screen pixel the average of the ones it covers: the edges smooth on every picture, dark ones too
            const int use = g_keys.smaa == 6 ? ssaa_scale() : resolved_scale(g_keys.scale);
            ps2::set_internal_scale(static_cast<unsigned>(use));
            extra = "  (inner resolution " + std::to_string(640 * use) + " x " + std::to_string(448 * use) + ")";
            std::fprintf(stderr, "[menu] anti-aliasing %s: resolution %dx\n", kAa[aa], use);
        }
        // v0.10.17: a picture bigger than the window is reduced to it (every screen pixel the average of the area it covers):
        // that already smooths the edges, and the window's own edge blend ("smooth edges") is not run then; say so instead of
        // leaving a choice that changes nothing on screen
        {
            int ww = 0, wh = 0;
            window_pixels(ww, wh);
            const int inner_h = 448 * static_cast<int>(std::max(1u, ps2::internal_scale()));
            if (aa == 1 && wh > 0 && inner_h > wh + wh / 16)
                extra += "  (the picture is bigger than the window: its reduction already smooths the edges, this adds nothing; SMAA or FXAA work on top)";
        }
        set_notice(std::string("Anti-aliasing: ") + kAa[aa] + extra);
        break;
    }
    case Command::window_size: {
        // presets of the picture's shape (16:9 or 4:3), each a common screen height; full screen first goes back to a window
        if (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) toggle_fullscreen();
        SDL_RestoreWindow(g_window);
        static const int kHeights[] = {720, 900, 1080, 1440, 2160};
        int ww = 0, wh = 0;
        SDL_GetWindowSize(g_window, &ww, &wh);
        SDL_DisplayMode mode{};
        const int room_h = SDL_GetDesktopDisplayMode(SDL_GetWindowDisplayIndex(g_window), &mode) == 0 && mode.h > 0 ? mode.h : 1080;
        const int room_w = mode.w > 0 ? mode.w : 1920;
        std::vector<int> fit;
        for (int hh : kHeights) {
            const int w = ps2::g_options.widescreen ? hh * 16 / 9 : hh * 4 / 3;
            if (hh <= room_h - 60 && w <= room_w) fit.push_back(hh);   // leaves room for the title bar and the task bar
        }
        if (fit.empty()) fit.push_back(std::max(448, room_h - 120));
        int at = 0;
        for (std::size_t i = 0; i < fit.size(); ++i)
            if (std::abs(fit[i] - wh) < std::abs(fit[static_cast<std::size_t>(at)] - wh)) at = static_cast<int>(i);
        if (std::abs(fit[static_cast<std::size_t>(at)] - wh) > 8) step = 0;   // a size of its own: the nearest preset first
        at = (at + step + static_cast<int>(fit.size())) % static_cast<int>(fit.size());
        const int nh = fit[static_cast<std::size_t>(at)], nw = ps2::g_options.widescreen ? nh * 16 / 9 : nh * 4 / 3;
        SDL_SetWindowSize(g_window, nw, nh);
        SDL_SetWindowPosition(g_window, SDL_WINDOWPOS_CENTERED_DISPLAY(SDL_GetWindowDisplayIndex(g_window)), SDL_WINDOWPOS_CENTERED_DISPLAY(SDL_GetWindowDisplayIndex(g_window)));
        g_keys.window_w = nw;
        g_keys.window_h = nh;
        rewrite_keys_file([nw, nh](const std::string &t) { return keymap::with_window_size(t, nw, nh); }, "window size");
        set_notice("Window: " + std::to_string(nw) + " x " + std::to_string(nh));
        break;
    }
    case Command::game_blur: {
        const int blur = blur_section();
        if (blur < 0) break;
        recomp::toggle(static_cast<std::size_t>(blur), g_recomp_note), sync_jp_textures();
        set_notice(post_filter_on() ? "PS2 picture filter: on" : "PS2 picture filter: off");
        break;
    }
    case Command::mouse_look:
        parse_mouse_look();
        if (!g_look_yaw.set) break;
        g_keys.mouse_look = g_keys.mouse_look ? 0 : 1;
        rewrite_keys_file([](const std::string &t) { return keymap::with_mouse_look(t, g_keys.mouse_look); }, "mouse look");
        set_notice(g_keys.mouse_look ? "Mouse look on: the mouse turns the camera while you play" : "Mouse look off");
        break;
    case Command::free_camera:
        if (!ps2::free_camera_available()) break;
        g_keys.free_camera = g_keys.free_camera ? 0 : 1;
        ps2::set_free_camera(g_keys.free_camera != 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_free_camera(t, g_keys.free_camera); }, "fixed cameras");
        set_notice(g_keys.free_camera ? "Fixed cameras: off (from the next place that has one)" : "Fixed cameras: on (as on the PS2)");
        break;
    case Command::anim_layers:
        if (!ps2::head_follow_available()) break;
        g_keys.anim_layers = g_keys.anim_layers ? 0 : 1;
        ps2::set_anim_layers(g_keys.anim_layers != 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_anim_layers(t, g_keys.anim_layers); }, "body language");
        set_notice(g_keys.anim_layers ? "Body language: on (breath, out of breath after running, a hunch when soaked or hurt, shivers, leans, glances at people near, the coat's sway, a bust's and long hair's swing)" : "Body language: off (the game's animation as it is)");
        break;
    case Command::wet_look:
        g_keys.wet_look = g_keys.wet_look ? 0 : 1;
        ps2::set_wet_look_on(g_keys.wet_look != 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_wet_look(t, g_keys.wet_look); }, "wet look");
        set_notice(g_keys.wet_look ? "Wet clothes: on" : "Wet clothes: off");
        break;
    case Command::head_follow:
        if (!ps2::head_follow_available()) break;
        g_keys.head_follow = g_keys.head_follow ? 0 : 1;
        ps2::set_head_follow(g_keys.head_follow != 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_head_follow(t, g_keys.head_follow); }, "head follows camera");
        set_notice(g_keys.head_follow ? "Head follows camera: on" : "Head follows camera: off (as on the PS2)");
        break;
    case Command::camera_orbit:
        if (!ps2::camera_orbit_available()) break;
        g_keys.camera_orbit = g_keys.camera_orbit ? 0 : 1;
        ps2::set_camera_orbit(g_keys.camera_orbit != 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_camera_orbit(t, g_keys.camera_orbit); }, "camera up / down");
        set_notice(g_keys.camera_orbit ? "Camera up / down: orbit" : "Camera up / down: PS2 (it tilts)");
        break;
    case Command::mouse_speed: {
        // 0.2 to 4 in steps of 0.2 (Left / Right), round at the ends
        double v = std::round(g_keys.look_speed * 5.0) / 5.0 + (step < 0 ? -0.2 : 0.2);
        if (v > 4.01) v = 0.2;
        if (v < 0.19) v = 4.0;
        g_keys.look_speed = v;
        rewrite_keys_file([](const std::string &t) { return keymap::with_mouse_speed(t, g_keys.look_speed); }, "mouse look speed");
        break;
    }
    case Command::mouse_wheel:   // v0.10.57
        g_keys.mouse_wheel = (g_keys.mouse_wheel + (step < 0 ? 2 : 1)) % 3;
        rewrite_keys_file([](const std::string &t) { return keymap::with_mouse_wheel(t, g_keys.mouse_wheel); }, "mouse wheel");
        set_notice(std::string("Mouse wheel: ") + (g_keys.mouse_wheel == 1 ? "camera zoom (with the orbit camera; the first-person view's width when it is up)" : g_keys.mouse_wheel == 2 ? "field of view" : "walk / run pace"));
        break;
    case Command::mouse_invert_x:
        g_keys.mouse_invert ^= 1;
        rewrite_keys_file([](const std::string &t) { return keymap::with_mouse_invert(t, g_keys.mouse_invert); }, "mouse left and right");
        break;
    case Command::mouse_invert:
        g_keys.mouse_invert ^= 2;
        rewrite_keys_file([](const std::string &t) { return keymap::with_mouse_invert(t, g_keys.mouse_invert); }, "mouse up and down");
        break;
    case Command::sharpen: {
        g_keys.sharpen = (g_keys.sharpen + step + 4) % 4;
        apply_video_options();
        rewrite_keys_file([](const std::string &t) { return keymap::with_sharpen(t, g_keys.sharpen); }, "sharpen");
        static const char *const kLevels[] = {"off", "low", "medium", "high"};
        set_notice(std::string("Sharpen: ") + kLevels[g_keys.sharpen]);
        break;
    }
    case Command::black_bars:
        // 100 % (as the game draws them) down to 0 (left out) in steps of 10
        g_keys.black_bars = (std::clamp(g_keys.black_bars, 0, 100) / 10 * 10 + step * 10 + 110) % 110;
        ps2::set_bar_opacity(static_cast<unsigned>(g_keys.black_bars));
        rewrite_keys_file([](const std::string &t) { return keymap::with_black_bars(t, g_keys.black_bars); }, "cutscene bars");
        set_notice(g_keys.black_bars ? "Cutscene black bars: " + std::to_string(g_keys.black_bars) + " % opaque" : std::string("Cutscene black bars removed"));
        break;
    case Command::key_prompts:
        if (!std::getenv("PS2_PROMPT_FONT_KEY")) break;
        g_keys.key_prompts = g_keys.key_prompts ? 0 : 1;
        send_key_prompts();
        rewrite_keys_file([](const std::string &t) { return keymap::with_key_prompts(t, g_keys.key_prompts); }, "key pictures");
        set_notice(g_keys.key_prompts ? "Your keys in texts: on" : "Your keys in texts: off (PlayStation buttons)");
        break;
    case Command::subtitles:
        if (!ps2::subtitles_available() || !subtitles_jp::loaded()) break;
        g_keys.subtitles_jp = g_keys.subtitles_jp ? 0 : 1;
        apply_subtitles();
        rewrite_keys_file([](const std::string &t) { return keymap::with_subtitles(t, g_keys.subtitles_jp); }, "subtitles");
        set_notice(g_keys.subtitles_jp ? "Subtitles: Japanese (from the next line)" : "Subtitles: English");
        break;
    case Command::ai_voices:
        if (!text_voice::available()) break;
        g_keys.ai_voices = g_keys.ai_voices ? 0 : 1;
        text_voice::set_on(g_keys.ai_voices != 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_extra_voices(t, g_keys.ai_voices); }, "Extra voices");
        set_notice(g_keys.ai_voices ? "Extra voices: on (the silent English lines follow at the next Enhanced build)" : "Extra voices: off (the silent English lines leave at the next Enhanced build)");
        break;
    case Command::reverb:
        g_keys.reverb = (g_keys.reverb + (step < 0 ? 2 : 1)) % 3;
        ps2::set_reverb(g_keys.reverb != 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_reverb(t, g_keys.reverb); }, "reverb");
        set_notice(g_keys.reverb == 2 ? "Reverb: room (the echo of the place he is in)" : g_keys.reverb ? "Reverb: the game's" : "Reverb: off");
        break;
    case Command::menu_skin:
        // hazard -> Japanese -> the game's Options look -> the game's pause box (both when the game's font is there) -> hazard
        g_keys.menu_skin = (quickmenu::skin() + 1) % (quickmenu::game_font_loaded() ? 4 : 2);
        quickmenu::set_skin(g_keys.menu_skin);
        g_skin_chosen = g_keys.menu_skin;
        rewrite_keys_file([](const std::string &t) { return keymap::with_menu_skin(t, g_keys.menu_skin); }, "menu look");
        set_notice(g_keys.menu_skin == 3 ? "Menu style: Raw Danger's pause box" : g_keys.menu_skin == 2 ? "Menu look: Raw Danger's Options screen" : g_keys.menu_skin ? "Menu look: Japanese (blue on white)" : "Menu look: hazard (yellow on black)");
        break;
    case Command::integer_scale:
        g_keys.integer_scale = g_keys.integer_scale ? 0 : 1;
        apply_video_options();
        rewrite_keys_file([](const std::string &t) { return keymap::with_integer_scale(t, g_keys.integer_scale); }, "whole-number scaling");
        set_notice(std::string("Integer scaling: ") + (g_keys.integer_scale ? "on (every console row the same height)" : "off (fills the window)"));
        break;
    case Command::lens_rain: {
        const int level = (lens_rain::level() + (step < 0 ? 3 : 1)) % 4;
        lens_rain::set_level(level);
        g_keys.lens_rain = level;
        rewrite_keys_file([level](const std::string &t) { return keymap::with_lens_rain(t, level); }, "rain on the lens");
        set_notice(std::string("Rain on the camera: ") + keymap::lens_rain_word(level) + (level ? " (it follows how hard it rains)" : ""));
        break;
    }
    case Command::ui_weather:   // v0.10.68
        g_keys.ui_weather = !g_keys.ui_weather;
        lens_rain::set_ui_weather(g_keys.ui_weather != 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_ui_weather(t, g_keys.ui_weather); }, "the weather on the map and HUD");
        set_notice(g_keys.ui_weather ? "Weather on map and HUD: on" : "Weather on map and HUD: off");
        break;
    case Command::lens_splash:
        g_keys.lens_splash = !g_keys.lens_splash;
        lens_rain::set_splashes(g_keys.lens_splash != 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_lens_splash(t, g_keys.lens_splash); }, "splashes on the lens");
        set_notice(g_keys.lens_splash ? "Splashes on the camera: on" : "Splashes on the camera: off (only rain and snow)");
        break;
    case Command::lens_size:   // v0.10.66
        g_keys.lens_size = (g_keys.lens_size + (step < 0 ? 2 : 1)) % 3;
        lens_rain::set_size(g_keys.lens_size);
        rewrite_keys_file([](const std::string &t) { return keymap::with_lens_size(t, g_keys.lens_size); }, "drops on the lens");
        set_notice(std::string("Drops on the camera, size: ") + keymap::lens_size_word(g_keys.lens_size));
        break;
    case Command::master_volume: {
        // left / right (and Enter: up): 10 % steps
        const int v = std::clamp((g_master_volume + 10 * step + (step < 0 ? 9 : 0)) / 10 * 10, 0, 100);
        g_master_volume = v;
        g_keys.master_volume = v;
        rewrite_keys_file([v](const std::string &t) { return keymap::with_master_volume(t, v); }, "master volume");
        set_notice(v == 0 ? std::string("Master volume: muted") : "Master volume: " + std::to_string(v) + "%");
        break;
    }
    case Command::first_person_fov: {   // v0.10.32: the same steps as the follow camera's (v0.10.51: one degree, fives when held)
        g_keys.first_person_fov = next_field_of_view(g_keys.first_person_fov, step, 1);
        rewrite_keys_file([](const std::string &t) { return keymap::with_first_person_fov(t, g_keys.first_person_fov); }, "first-person field of view");
        const int game = keymap::game_field_of_view(ps2::g_options.widescreen);
        set_notice(g_keys.first_person_fov <= 0 ? "First-person field of view: " + std::to_string(game) + " degrees (as on the PS2)"
                                                : "First-person field of view: " + std::to_string(g_keys.first_person_fov) + " degrees");
        break;
    }
    case Command::fog:   // v0.10.33: the F1 rows of the game's Options screen ones
        set_fog_mode((g_keys.fog + (step < 0 ? 2 : 1)) % 3);
        break;
    case Command::wet_sheen:
        set_wet_sheen(!g_keys.wet_sheen);
        break;
    case Command::steady_speed:
        set_steady_speed(!g_keys.steady_speed);
        break;
    case Command::rain_look:
        set_rain_look(!g_keys.rain_look);
        break;
    case Command::hand_light:   // v0.10.63
        if (ps2::hand_light_available()) set_hand_light_mode(!g_keys.hand_light);
        break;
    case Command::crowd_cards:   // v0.10.62
        if (crowd_cards_available()) set_crowd_cards_mode(!g_keys.crowd_cards);
        break;
    case Command::sound_space:   // v0.10.35
        g_keys.sound_space = (g_keys.sound_space + (step < 0 ? 2 : 1)) % 3;
        space_sound::set_mode(g_keys.sound_space);
        rewrite_keys_file([](const std::string &t) { return keymap::with_sound_space(t, g_keys.sound_space); }, "3D sound");
        set_notice(g_keys.sound_space == 2 ? "3D sound: headphones (the sound out of the head, the room's echoes)"
                   : g_keys.sound_space == 1 ? "3D sound: wide (for speakers)" : "3D sound: off (as the game mixes it)");
        break;
    case Command::sound_quality:
        g_keys.sound_quality = !g_keys.sound_quality;
        ps2::set_sound_quality(g_keys.sound_quality);
        rewrite_keys_file([](const std::string &t) { return keymap::with_sound_quality(t, g_keys.sound_quality); }, "sound quality");
        set_notice(g_keys.sound_quality ? "Sound quality: high (cubic interpolation)" : "Sound quality: original (linear interpolation)");
        break;
    case Command::boat_steer:   // v0.10.68
        if (!ps2::drive_steer_available()) break;
        g_keys.boat_steer = g_keys.boat_steer ? 0 : 1;
        ps2::set_boat_steer(g_keys.boat_steer != 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_boat_steer(t, g_keys.boat_steer); }, "rowing");
        set_notice(g_keys.boat_steer ? "Rowing: hold (W rows, A / D turn, S backs up)" : "Rowing: PS2 (one press of Cross is one stroke)");
        break;
    case Command::drive_steer:   // v0.10.33
        if (!ps2::drive_steer_available()) break;
        g_keys.drive_steer = g_keys.drive_steer ? 0 : 1;
        ps2::set_drive_steer(g_keys.drive_steer != 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_drive_steer(t, g_keys.drive_steer); }, "car steering");
        set_notice(g_keys.drive_steer ? "Car steering: car (W drives ahead, A / D turn)" : "Car steering: camera (the stick points where to go, as on the PS2)");
        break;
    case Command::drive_back:   // v0.10.32
        if (!ps2::drive_back_available()) break;
        g_keys.drive_back = g_keys.drive_back ? 0 : 1;
        ps2::set_drive_back(g_keys.drive_back != 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_drive_back(t, g_keys.drive_back); }, "stick back reverses the car");
        set_notice(g_keys.drive_back ? "Stick back reverses the car: on" : "Stick back reverses the car: off (it turns the car round, as on the PS2)");
        break;
    case Command::camera_tilt: {   // v0.10.74
        const int t = tilt_section();
        if (t < 0) break;
        recomp::toggle(static_cast<std::size_t>(t), g_recomp_note);
        set_notice(tilt_on() ? "Camera tilt: wide" : "Camera tilt: as on the PS2");
        break;
    }
    case Command::first_person_toggle:   // v0.10.74
        if (!ps2::first_view_available()) break;
        g_keys.first_person_toggle = !g_keys.first_person_toggle;
        rewrite_keys_file([](const std::string &t) { return keymap::with_first_person_toggle(t, g_keys.first_person_toggle); }, "first person, hold or press");
        set_notice(g_keys.first_person_toggle ? "First person: one press in, one press out" : "First person: while the key is held");
        break;
    case Command::drive_view:   // v0.10.74
        if (!ps2::drive_steer_available()) break;
        g_keys.drive_view = g_keys.drive_view ? 0 : 1;
        rewrite_keys_file([](const std::string &t) { return keymap::with_drive_view(t, g_keys.drive_view); }, "driving view");
        set_notice(g_keys.drive_view ? "Driving view: driver's seat" : "Driving view: outside");
        break;
    case Command::car_windows:   // v0.10.74
        if (!ps2::drive_steer_available()) break;
        g_keys.car_windows = g_keys.car_windows ? 0 : 1;
        ps2::set_car_windows(g_keys.car_windows != 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_car_windows(t, g_keys.car_windows); }, "car windows");
        set_notice(g_keys.car_windows ? "Car windows: clear" : "Car windows: dark, as on the PS2");
        break;
    case Command::first_person_walk:
        if (!ps2::first_view_available()) break;
        g_keys.first_person_walk = !g_keys.first_person_walk;
        rewrite_keys_file([](const std::string &t) { return keymap::with_first_person_walk(t, g_keys.first_person_walk); }, "walk in first person");
        set_notice(g_keys.first_person_walk ? "Walk in first person: on" : "Walk in first person: off (he stands still, as on the PS2)");
        break;
    case Command::first_person_body:   // v0.10.32
        if (!ps2::first_view_available()) break;
        g_keys.first_person_body = g_keys.first_person_body ? 0 : 1;
        ps2::set_first_person_body(g_keys.first_person_body != 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_first_person_body(t, g_keys.first_person_body); }, "body in first person");
        set_notice(g_keys.first_person_body ? "Body in first person: on" : "Body in first person: off (as on the PS2)");
        break;
    case Command::field_of_view: {
        // v0.10.4: degrees (the game's own first, then 45 to 110 in fives), round at the ends; v0.10.51: 30 to 130 by one degree,
        // by five while the key is held (a step within a fifth of a second of the last, after the fourth), round at the ends
        g_keys.field_of_view = next_field_of_view(g_keys.field_of_view, step, 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_field_of_view(t, g_keys.field_of_view); }, "field of view");
        const int game = keymap::game_field_of_view(ps2::g_options.widescreen);
        set_notice(g_keys.field_of_view <= 0 ? "Field of view: " + std::to_string(game) + " degrees (as on the PS2)"
                                             : "Field of view: " + std::to_string(g_keys.field_of_view) + " degrees");
        break;
    }
    case Command::ambient_occlusion: {
        static const char *const kLevels[] = {"off", "light", "strong", "high (24 samples)"};
        g_keys.ambient_occlusion = (std::clamp(g_keys.ambient_occlusion, 0, 3) + (step < 0 ? 3 : 1)) % 4;
        ps2::set_ambient_occlusion(g_keys.ambient_occlusion);
        rewrite_keys_file([](const std::string &t) { return keymap::with_ambient_occlusion(t, g_keys.ambient_occlusion); }, "ambient occlusion");
        set_notice(std::string("Ambient occlusion: ") + kLevels[g_keys.ambient_occlusion]);
        break;
    }
    case Command::bloom:
    case Command::depth_of_field:
    case Command::motion_blur:
    case Command::colour_grade:
    case Command::contact_shadows:
    case Command::hero_shadow: {   // v0.10.36
        const int which = c == Command::bloom ? 0 : c == Command::depth_of_field ? 1 : c == Command::motion_blur ? 2 : c == Command::colour_grade ? 3 : c == Command::contact_shadows ? 4 : 5;
        const int n = keymap::post_effect_values(which);
        set_post_effect_value(which, (std::clamp(g_keys.post[which], 0, n - 1) + (step < 0 ? n - 1 : 1)) % n);
        break;
    }
    case Command::filter_pass:
        g_keys.filter_pass = ps2::game_filter_pass() ? 0 : 1;
        ps2::set_game_filter_pass(g_keys.filter_pass);
        rewrite_keys_file([](const std::string &t) { return keymap::with_filter_pass(t, g_keys.filter_pass); }, "post processing");
        set_notice(g_keys.filter_pass ? "PS2 picture filter: one GPU pass" : "PS2 picture filter: the game's own draws (slow, to compare)");
        break;
    case Command::menu_size: {   // v0.10.69
        static const char *const kSizes[] = {"normal", "large", "huge"};
        g_keys.menu_size = (g_keys.menu_size + (step < 0 ? 2 : 1)) % 3;
        quickmenu::set_menu_size(g_keys.menu_size);
        rewrite_keys_file([](const std::string &t) { return keymap::with_menu_size(t, g_keys.menu_size); }, "menu size");
        set_notice(std::string("Size of the menu: ") + kSizes[g_keys.menu_size]);
        break;
    }
    case Command::wheel_click:
        g_keys.wheel_click = g_keys.wheel_click ? 0 : 1;
        rewrite_keys_file([](const std::string &t) { return keymap::with_wheel_click(t, g_keys.wheel_click); }, "wheel click");
        set_notice(g_keys.wheel_click ? "A click of the wheel puts the camera's zoom back" : "A click of the wheel leaves the zoom alone");
        break;
    case Command::water_drips:
        if (!ps2::water_drips_available()) break;
        {   // improved, the game's, off
            static const int kOrder[] = {1, 0, 2};
            const int at = g_keys.water_drips == 1 ? 0 : g_keys.water_drips == 0 ? 1 : 2;
            g_keys.water_drips = kOrder[(at + (step < 0 ? 2 : 1)) % 3];
        }
        apply_drips();
        rewrite_keys_file([](const std::string &t) { return keymap::with_water_drips(t, g_keys.water_drips); }, "water drips");
        set_notice(g_keys.water_drips == 2 ? "Water dripping off people: off" : g_keys.water_drips ? "Water dripping off people: improved" : "Water dripping off people: the game's");
        break;
    case Command::deband: {   // v0.10.72
        g_keys.deband = (g_keys.deband + step + 3) % 3;
        apply_video_options();
        rewrite_keys_file([](const std::string &t) { return keymap::with_deband(t, g_keys.deband); }, "light bands");
        set_notice(g_keys.deband == 2 ? "Light bands: smoothed strongly" : g_keys.deband ? "Light bands: smoothed" : "Light bands: as the console draws them");
        break;
    }
    case Command::lamp_shadows:
        g_keys.lamp_shadows = !g_keys.lamp_shadows;
        ps2::set_lamp_shadows(g_keys.lamp_shadows != 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_lamp_shadows(t, g_keys.lamp_shadows); }, "lamp shadows");
        set_notice(g_keys.lamp_shadows ? "Shadows from lamps and headlights: on" : "Shadows from lamps and headlights: off");
        break;
    case Command::map_dirt: {
        static const char *const kPace[] = {"The map stays dirty until he wipes it (take it out with dry clothes)", "The map cleans itself slowly", "The map cleans itself sooner", "The map cleans itself quickly"};
        g_keys.map_dirt = (g_keys.map_dirt + step + 4) % 4;
        lens_rain::set_dirt(g_keys.map_dirt);
        rewrite_keys_file([](const std::string &t) { return keymap::with_map_dirt(t, g_keys.map_dirt); }, "map dirt");
        set_notice(kPace[g_keys.map_dirt]);
        break;
    }
    case Command::drip_size: case Command::drip_length: case Command::drip_light: case Command::drip_amount: {   // v0.10.71
        if (!ps2::water_drips_available() || g_keys.water_drips == 2) break;
        const int which = static_cast<int>(c) - static_cast<int>(Command::drip_size);
        int &v = g_keys.drip_tune[which];
        v = std::clamp(v + (step < 0 ? -1 : 1) * (which == 3 ? 10 : 25), keymap::kDripLow[which], keymap::kDripHigh[which]);
        apply_drips();
        rewrite_keys_file([which](const std::string &t) { return keymap::with_drip_tune(t, which, g_keys.drip_tune[which]); }, "water drips");
        static const char *const kNames[] = {"Drop size", "Drop length", "Drop brightness", "Number of drops"};
        set_notice(std::string(kNames[which]) + ": " + std::to_string(v) + " %");
        break;
    }
    case Command::popup_size:
        g_keys.popup_size = (g_keys.popup_size + (step < 0 ? 3 : 1)) % 4;
        quickmenu::set_popup_size(g_keys.popup_size);
        rewrite_keys_file([](const std::string &t) { return keymap::with_popup_size(t, g_keys.popup_size); }, "pop-up size");
        {
            static const char *const kSizes[] = {"small", "normal", "large", "huge"};
            set_notice(std::string("Pop-up size: ") + kSizes[g_keys.popup_size]);
        }
        break;
    case Command::keys_on_screen:
        toggle_keys_on_screen();
        break;
    case Command::menu_game_runs:
        g_keys.menu_game_runs = g_keys.menu_game_runs ? 0 : 1;
        rewrite_keys_file([](const std::string &t) { return keymap::with_menu_game_runs(t, g_keys.menu_game_runs); }, "game runs behind the menu");
        set_notice(std::string("Game runs behind this menu: ") + (g_keys.menu_game_runs ? "on" : "off (it waits)"));
        break;
    case Command::pause_unfocused:
        g_keys.pause_unfocused = g_keys.pause_unfocused ? 0 : 1;
        rewrite_keys_file([](const std::string &t) { return keymap::with_pause_unfocused(t, g_keys.pause_unfocused); }, "pause in the background");
        set_notice(std::string("Pause in background: ") + (g_keys.pause_unfocused ? "on (the menu opens when the window goes to the back)" : "off"));
        break;
    case Command::achievements: g_recomp_note.clear(); break;
    case Command::achievement_toggle: achievements::toggle(static_cast<std::size_t>(g_menu.recomp_row()), g_recomp_note); break;
    case Command::recomp_toggle: {
        const bool wide = ps2::g_options.widescreen;
        const std::size_t row = static_cast<std::size_t>(g_menu.recomp_row());
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kHeadingRow) break;   // v0.10.57: a group's title
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] <= kHiddenRow0 && g_recomp_row_section[row] > kHiddenRow0 - std::size(kHiddenSwitches)) {
            const HiddenSwitch &h = kHiddenSwitches[kHiddenRow0 - g_recomp_row_section[row]];   // v0.10.57: from the next start
            const bool on = !debug_env_has(h.env);
            std::string list;
            for (const HiddenSwitch &k : kHiddenSwitches)
                if (k.env == h.env ? on : debug_env_has(k.env)) list += (list.empty() ? "" : ",") + std::string(k.env);
            g_keys.debug_env = list;
            rewrite_keys_file([list](const std::string &t) { return keymap::with_debug_env(t, list); }, "debug_env");
            g_recomp_note = std::string(h.label) + (on ? ": on from the next start" : ": off from the next start");
            std::fprintf(stderr, "[debug] %s %s from the next start (keys.ini debug_env = %s)\n", h.env, on ? "on" : "off", list.c_str());
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kHealRow) {
            g_recomp_note = heal_hero() ? "The hero's health and body temperature are full" : "No hero to heal here (only while playing)";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kDebugTextRow) {
            g_debug_text = !g_debug_text;
            g_recomp_note = g_debug_text ? "The developers' debug text is shown (what the game prints for itself every frame)" : "The debug text is hidden again";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kDebugModelsRow) {
            g_debug_models = !g_debug_models;
            g_recomp_note = g_debug_models ? "The developers' debug models are shown (collision in colour, water, triggers)" : "The debug models are hidden again";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kKeepRow) {
            g_keep_hero = !g_keep_hero;
            g_recomp_note = g_keep_hero ? "The hero stays healthy and warm (until the game ends or you switch it off)" : "The hero's health and warmth are the game's again";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kViewRow) {
            static const char *const kViews[] = {"Picture: the game's", "Picture: the ambient occlusion alone (white: none)", "Picture: the depth (near white, far dark)",
                                                 "Picture: the wet look's capsules in blue"};
            const int k = (ps2::debug_view() + (step < 0 ? 3 : 1)) % 4;
            ps2::set_debug_view(k);
            g_recomp_note = kViews[k];
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kFrameViewRow) {
            static const char *const kNotes[] = {"Made pictures: the picture", "Made pictures: the gaps: magenta stretched from beside, cyan from the step before's picture",
                                                 "Made pictures: the depth moved instead of the colours (near bright)",
                                                 "Made pictures: the pixels moved with a character's bone, a colour per bone",
                                                 "Made pictures: the pixels moved with a thing that moved (car, debris, door), a colour per thing",
                                                 "Made pictures: the HUD's own pixels, kept where they are, in green (the rest of its boxes moves with the scene)"};
            const int k = (ps2::frame_generation_view() + (step < 0 ? 5 : 1)) % 6;
            ps2::set_frame_generation_view(k);
            g_recomp_note = kNotes[k];
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kFrameFillRow) {
            ps2::set_frame_generation_fill_before(!ps2::frame_generation_fill_before());
            g_recomp_note = ps2::frame_generation_fill_before() ? "Gaps take what the step before saw there (cyan in the gaps view), else are stretched from beside" : "Gaps are only stretched from beside them (to compare)";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kFrameHudRow) {
            ps2::set_frame_generation_hud_mask(!ps2::frame_generation_hud_mask());
            g_recomp_note = ps2::frame_generation_hud_mask() ? "Generated frames: only the HUD's own pixels stay still" : "Generated frames: the HUD's whole boxes stay still (to compare)";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kFrameObjectsListRow) {
            ps2::set_frame_generation_objects_list(!ps2::frame_generation_objects_list());
            g_recomp_note = ps2::frame_generation_objects_list() ? "Each thing found to have moved goes in the log (where, how far, how far off a rigid move)" : "Moved things are no longer listed in the log";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kFrameObjectsRow) {
            ps2::set_frame_generation_objects(!ps2::frame_generation_objects());
            g_recomp_note = ps2::frame_generation_objects() ? "Frame generation moves the things that moved between two steps" : "Frame generation leaves the things that moved where they were drawn (to compare)";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kFrameLogRow) {
            ps2::set_frame_generation_log(!ps2::frame_generation_log());
            g_recomp_note = ps2::frame_generation_log() ? "Frame generation writes each step and refresh to the log" : "Frame generation's log lines off";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kSavePicturesRow) {
            std::string dir = ps2::g_options.quick_dir.empty() ? std::string(".") : ps2::g_options.quick_dir;
            const std::time_t now = std::time(nullptr);
            char stamp[32];
            std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", std::localtime(&now));
            const std::string base = dir + "/pictures-" + stamp;
            ps2::dump_presents(base.c_str(), 6);
            g_recomp_note = "The next 6 pictures go to " + base + ".N.ppm (close the menu to let them be made)";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kStepsRow) {
            // the game's, 20, 30, 60 (vblanks a step 3, 2, 1)
            static const int kOrder[] = {0, 3, 2, 1};
            static std::uint32_t own = 0;   // v0.10.3: the build's own vblanks a step (3, or 2 / 1 in the 30 / 60 builds), put back after the test
            if (g_force_vblanks == 0 && debug_steps().set) {
                const std::uint32_t g = ps2::ld32(debug_steps().pointer);
                if (g >= 0x100000u && g < 0x2000000u) own = ps2::ld32(g + debug_steps().offset);
            }
            int k = 0;
            while (k < 4 && kOrder[k] != g_force_vblanks) ++k;
            k = ((k == 4 ? 0 : k) + (step < 0 ? 3 : 1)) % 4;
            g_force_vblanks = kOrder[k];
            if (g_force_vblanks == 0 && debug_steps().set) {
                const std::uint32_t g = ps2::ld32(debug_steps().pointer);
                if (g >= 0x100000u && g < 0x2000000u) ps2::st32(g + debug_steps().offset, own >= 1u && own <= 3u ? own : 3u);   // the build's own
            }
            g_recomp_note = g_force_vblanks == 0 ? "Game steps: the build's own (the launcher's Frame rate)"
                                                 : "Game steps: " + std::to_string(60 / g_force_vblanks) + " a second: a fixed-step game, everything runs faster (a test)";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kAnimGainRow) {
            ps2::set_anim_gain(ps2::anim_gain() > 1.5f ? 1.0f : 4.0f);
            g_recomp_note = ps2::anim_gain() > 1.5f ? "Body language: the layers four times bigger (a test)" : "Body language: the layers as made";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kStatsRow) {
            g_stats_on = !g_stats_on;
            g_stats_rows = {{"Stats", "in a second"}};
            g_recomp_note = g_stats_on ? "Stats on screen, at the left (in place of the keys)" : "Stats off";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kTextVoiceRow) {
            text_voice::set_on(!text_voice::on());
            g_recomp_note = text_voice::on() ? "Extra voices: on" : "Extra voices: off";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kTextVoiceLogRow) {
            text_voice::set_log(!text_voice::log());
            g_recomp_note = text_voice::log() ? "Each unvoiced line's key in the log ([text-voice] en KEY: playing / no dub for it)" : "Unvoiced lines: nothing in the log";
            break;
        }
        if (row < g_recomp_row_section.size() && (g_recomp_row_section[row] == kRecordAskRow || g_recomp_row_section[row] == kRecordPicturesRow)) {
            const bool ask = g_recomp_row_section[row] == kRecordAskRow;
            int &v = ask ? g_keys.record_ask : g_keys.record_pictures;
            v = v ? 0 : 1;
            if (!ask) ps2::set_record_pictures(v != 0);
            rewrite_keys_file([ask, v](const std::string &t) { return ask ? keymap::with_record_ask(t, v) : keymap::with_record_pictures(t, v); },
                              ask ? "F9 note" : "F9 pictures");
            g_recomp_note = ask ? (v ? "F9 asks what you are testing (Enter records, Esc records without a note)" : "F9 records at once")
                                : (v ? "F9 recordings keep every picture (frames/)" : "F9 recordings keep no pictures: data.csv, the states, the pad, the log");
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kGameMessageRow) {
            static int n = 0;
            static const char *const kTests[] = {"This message comes from the engine.\nThe game's own window types it.",
                                                 "A second line of text, to check\nthat a longer message wraps and waits.",
                                                 "Short one."};
            ps2::show_game_message(kTests[n++ % 3], -1);
            g_recomp_note = "Queued: it shows while playing, once the game's window is free (close the menu)";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kCharLightRow) {
            set_char_light(!g_keys.char_light);
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kWetSheenRow) {
            set_wet_sheen(!g_keys.wet_sheen);
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kSubmitThreadRow) {
            g_keys.submit_thread = (g_keys.submit_thread + 1) % 3;
            rewrite_keys_file([](const std::string &t) { return keymap::with_submit_thread(t, g_keys.submit_thread); }, "submit thread");
            g_recomp_note = "The picture helper thread changes from the next start";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kTileThreadRow) {
            g_keys.tile_thread = (g_keys.tile_thread + 1) % 3;
            rewrite_keys_file([](const std::string &t) { return keymap::with_tile_thread(t, g_keys.tile_thread); }, "tile thread");
            g_recomp_note = "The tile helper thread changes from the next start";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kRimLightRow) {
            set_rim_light((g_keys.rim_light + 1) % 3);
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kHudRow) {
            set_hud_show(g_keys.hud_show + 1);
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kHudShapeRow) {
            set_hud_shape(!g_keys.hud_shape);
            break;
        }
        if (row < g_recomp_row_section.size()) {
            const std::size_t sec = g_recomp_row_section[row];
            const int what = sec == kLiveMapRow ? 0 : sec == kLiveMapZoomRow ? 1 : sec == kLiveMapCornerRow ? 2 : sec == kLiveMapOpacityRow ? 3
                             : sec == kLiveMapTurnRow ? 5 : sec == kLiveMapShowRow ? 6 : sec == kLiveMapStaysRow ? 7 : sec == kLiveMapScenesRow ? 8
                             : sec == kLiveMapCarRow ? 9 : sec == kLiveMapNameRow ? 10 : sec == kLiveMapLabelsRow ? 11 : sec == kLiveMapPaperRow ? 16 : sec == kLiveMapSavesRow ? 17 : sec == kLiveMapNotesRow ? 18
                             : sec <= kLiveMapLabelLookRow0 && sec >= kLiveMapLabelLookRow0 - 3 ? 12 + static_cast<int>(kLiveMapLabelLookRow0 - sec) : -1;
            if (what >= 0) {
                set_live_map(what, 1);
                break;
            }
        }
#ifdef PS2_GPU
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kTexPackRow) {
            set_texture_packs_saved(!ps2::texture_packs());
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kTexReloadRow) {
            ps2::reload_textures();
            g_recomp_note = "The packs are read again at the next picture (the counts above follow)";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kTexDumpRow) {
            const bool on = !ps2::texture_dump();
            ps2::set_texture_dump(on);
            g_recomp_note = on ? "Each texture the game draws from now on goes to texture_dump\\ once (rd.py texpack makes a pack of the ones you edit)"
                               : "Texture dump off";
            std::fprintf(stderr, "[debug] texture dump: %s\n", on ? "on" : "off");
            break;
        }
#endif
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kPreOrderRow) {   // v0.10.37
            ps2::set_gpu_switch(4, !ps2::gpu_switch(4));
            g_recomp_note = ps2::gpu_switch(4) ? "Palette loads after the uploads: on (fewer GPU dispatches)" : "Palette loads after the uploads: off (in the game's order)";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] <= kGpuSwitchRow0 && g_recomp_row_section[row] > kGpuSwitchRow0 - 4) {
            const int n = static_cast<int>(kGpuSwitchRow0 - g_recomp_row_section[row]);
            if (!ps2::gpu_switch_applies(n)) {
                g_recomp_note = "Only with Direct3D 12 and the DXC compiler (this run has another)";
                break;
            }
            const bool on = !ps2::gpu_switch(n);
            ps2::set_gpu_switch(n, on);
            static const char *const kWhat[4] = {"uploads in 8 x 8 squares", "snapshot cut to the pages read", "DXC sums as fma()", "2D edge clamp"};
            g_recomp_note = std::string(kWhat[n]) + (on ? ": on (the merge's way)" : ": off (as before the merge)") +
                            (n == 0 ? ". Textures already in memory stay as they are: go through a door or load a save to see the change" : "");
            std::fprintf(stderr, "[debug] GPU (merge) %s: %s\n", kWhat[n], on ? "on" : "off");
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kPresentSkipRow) {
            ps2::set_present_skip(!ps2::present_skip());
            g_recomp_note = ps2::present_skip() ? "Unchanged pictures are not handed to the screen again (less work for the card in menus and pauses)"
                                                : "Every picture is handed to the screen, changed or not (as before v0.10.28)";
            std::fprintf(stderr, "[debug] skip unchanged pictures: %s\n", ps2::present_skip() ? "on" : "off");
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kFaceRow) {   // v0.10.66 (faces.inc)
            ps2::set_face_mode((ps2::face_mode() + (step < 0 ? 2 : 1)) % 3);
            static const char *const kNotes[] = {"Faces: the game's own blinks and expressions only",
                                                 "Faces: brows, lids and mouth follow the line spoken, breath, effort, pain, cold and worry (with Body language)",
                                                 "Faces: everyone shows each of their expressions in turn, a second each (a test)"};
            g_recomp_note = kNotes[ps2::face_mode()];
            std::fprintf(stderr, "[debug] faces: %d\n", ps2::face_mode());
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kSoftRow) {
            ps2::set_soft_mode((ps2::soft_mode() + (step < 0 ? 4 : 1)) % 5);
            static const char *const kNotes[] = {"Soft regions off: the models as made",
                                                 "Soft regions on: a bust's sides and long hair swing with the body (adult women whose models show it, and the models given one)",
                                                 "Soft regions: the nearest character's regions held up 8 cm and forward, to see which vertices move (a test)",
                                                 "Soft regions: every near character given a bust and held up, to see the regions (a test)",
                                                 "Soft regions: the nearest character's springs kicked every 1.5 s (down, to the side, in and out); the debug box shows the swing in mm"};
            g_recomp_note = kNotes[ps2::soft_mode()];
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kSoftMarkRow) {
            g_recomp_note = ps2::soft_mark_nearest();
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kSoftLogRow) {
            ps2::set_soft_log(!ps2::soft_log());
            g_recomp_note = ps2::soft_log() ? "Soft regions: each model read (its signature, height, regions) and every half second each region's swing, in the log"
                                            : "Soft regions: nothing in the log";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kNoclipRow) {
            toggle_noclip();
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kDryRow) {
            g_recomp_note = ps2::set_hero_wetness(0.0f) ? "The hero's clothes are dry" : "No hero here (only while playing)";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kSoakRow) {
            g_recomp_note = ps2::set_hero_wetness(1.0f) ? "The hero's clothes are soaked" : "No hero here (only while playing)";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kWetForceRow) {
            // the game's, 0, 25, 50, 75, 100 %
            const float now = ps2::wet_force();
            int k = now < 0.0f ? 0 : 1 + static_cast<int>(std::lround(now * 4.0f));
            k = (k + (step < 0 ? 5 : 1)) % 6;
            ps2::set_wet_force(k == 0 ? -1.0f : static_cast<float>(k - 1) / 4.0f);
            g_recomp_note = k == 0 ? "Wet clothes: the game's wetness" : "Wet clothes: shown as " + std::to_string((k - 1) * 25) + " % wet (a test; the game's own wetness is unchanged)";
            break;
        }
#ifdef PS2_GPU
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kBenchRow) {
            ps2::gpu_bench_request(10);
            g_recomp_note = "Measuring the frame after next: the game stands still a few seconds; the log gets [bench] and [bench-run] lines (send it with F9)";
            break;
        }
#endif
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kSubTestRow) {
            const std::size_t n = subtitles_jp::count();
            if (n) {
                g_sub_test = (g_sub_test + (step < 0 ? n - 1 : 1) - (g_sub_test ? 1 : 0)) % n + 1;
                g_sub_test_until = std::chrono::steady_clock::now() + std::chrono::seconds(6);
                g_recomp_note = "Test line " + std::to_string(g_sub_test) + " of " + std::to_string(n) + ": " + subtitles_jp::name_at(g_sub_test - 1) +
                                " (drawn where the game's subtitles go, for 6 s)";
                std::fprintf(stderr, "[subtitles] test line %s\n", subtitles_jp::name_at(g_sub_test - 1).c_str());
            }
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kCullRow) {   // v0.10.41
            ps2::set_cull_mode((ps2::cull_mode() + (step < 0 ? 3 : 1)) % 4);
            static const char *const kNotes[4] = {"Culling: the game's own box tests", "Culling: generous (each box tested 30 % larger)",
                                                  "Culling: edges kept (models left out only behind the camera or past the far plane)",
                                                  "Culling: nothing in front (a test: if a missing piece comes back now, culling took it; if not, it is not culling)"};
            g_recomp_note = kNotes[std::clamp(ps2::cull_mode(), 0, 3)];
            std::fprintf(stderr, "[cull] %s\n", g_recomp_note.c_str());
            break;
        }
        if (row < g_recomp_row_section.size() && (g_recomp_row_section[row] == kWarpRow || g_recomp_row_section[row] == kWarpGateRow ||
                                                   g_recomp_row_section[row] == kWarpGoRow)) {   // v0.10.42: the warp
            const std::vector<ps2::WarpMap> maps = ps2::warp_maps();
            if (maps.empty()) break;
            if (g_recomp_row_section[row] == kWarpRow) {
                g_warp_pick = (std::min(g_warp_pick, maps.size() - 1) + (step < 0 ? maps.size() - 1 : 1)) % maps.size();
                g_warp_gate = 0;
            } else if (g_recomp_row_section[row] == kWarpGateRow) {
                g_warp_gate = std::clamp(g_warp_gate + (step < 0 ? -1 : 1), -1, 99);
            } else {
                const ps2::WarpMap &m = maps[std::min(g_warp_pick, maps.size() - 1)];
                if (ps2::request_warp(m, g_warp_gate)) {
                    close_menu("Warp");
                    set_notice("Warp: " + m.name + ", gate " + std::to_string(g_warp_gate) + " (the story's scenes start from a save or a new game)");
                }
            }
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kPixelOpsRow) {   // v0.10.70
            ps2::set_pixel_ops(!ps2::pixel_ops());
            set_notice(ps2::pixel_ops() ? "Full-screen steps: together in one pass" : "Full-screen steps: one by one, as the game sends them (slower, to compare)");
            break;
        }
        if (row < g_recomp_row_section.size() && (g_recomp_row_section[row] == kTaaViewRow || g_recomp_row_section[row] == kTaaHoldRow || g_recomp_row_section[row] == kTaaAsideRow)) {   // v0.10.73
            int view = 0, most = 16;
            bool aside = true;
            ps2::temporal_aa_debug(view, most, aside);
            static constexpr int kMost[] = {4, 8, 16, 32};
            if (g_recomp_row_section[row] == kTaaViewRow) view = (view + (step < 0 ? 3 : 1)) % 4;
            else if (g_recomp_row_section[row] == kTaaAsideRow) aside = !aside;
            else {
                int at = 0;
                while (at < 3 && kMost[at] < most) ++at;
                most = kMost[(at + (step < 0 ? 3 : 1)) % 4];
            }
            ps2::set_temporal_aa_debug(view, most, aside);
            set_notice(ps2::temporal_aa() ? "Temporal anti-aliasing: changed" : "Temporal anti-aliasing is off: Settings > Picture > Anti-aliasing");
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kLatePresentRow) {   // v0.10.72
            ps2::set_late_present(!ps2::late_present());
            set_notice(ps2::late_present() ? "The wait for the screen: beside the drawing" : "The wait for the screen: before the next drawing (slower, to compare)");
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kPictureQueueRow) {
            ps2::set_picture_queue((ps2::picture_queue() - 2 + (step < 0 ? 2 : 1)) % 3 + 2);
            set_notice("Pictures waiting for the screen: " + std::to_string(ps2::picture_queue()));
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kWipeMapRow) {
            lens_rain::wipe();
            set_notice("The map is clean");
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kExactCopyRow) {   // v0.10.71
            ps2::set_exact_copy(!ps2::exact_copy());
            set_notice(ps2::exact_copy() ? "Finished picture: line for line" : "Finished picture: the game's stretched copy (blurry, to compare)");
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kLampSmoothRow) {
            static const float kSteps[] = {0.001f, 0.05f, 0.08f, 0.11f, 0.15f, 0.20f};
            int at = 0;
            for (int i = 0; i < 6; ++i) if (std::fabs(kSteps[i] - ps2::hand_light_smooth()) < std::fabs(kSteps[at] - ps2::hand_light_smooth())) at = i;
            ps2::set_hand_light_smooth(kSteps[(at + (step < 0 ? 5 : 1)) % 6]);
            const int cm = static_cast<int>(ps2::hand_light_smooth() * 100.0f + 0.5f);
            set_notice(cm < 1 ? "Lamp light: every triangle shows" : "Lamp light rounds surfaces over " + std::to_string(cm) + " cm");
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kSlowWatchRow) {   // v0.10.43
            g_keys.slow_watch = !g_keys.slow_watch;
            const int v = g_keys.slow_watch;
            rewrite_keys_file([v](const std::string &t) { return keymap::with_slow_watch(t, v); }, "slow_watch");
            g_recomp_note = v ? "Slow watchdog on: a slow moment writes a report into reports\\ (at most three a run)" : "Slow watchdog off";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kLowResRow) {   // v0.10.42
            g_keys.low_res = !g_keys.low_res;
            low_res_effects(g_keys.low_res != 0);
            const int v = g_keys.low_res;
            rewrite_keys_file([v](const std::string &t) { return keymap::with_low_res(t, v); }, "low_res");
            g_recomp_note = v ? "Low resolution on: the heavy effects are off now; restart the game for 1x"
                              : "Low resolution off: the effects are back; restart the game for your resolution (scale = " + std::to_string(g_keys.scale) + ")";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kLiveMapAllRow) {   // v0.10.41
            livemap::g_all = !livemap::g_all;
            g_recomp_note = livemap::g_all ? "Live map: every part of each floor" : "Live map: the parts found, as the game's map screen";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kSubLogRow) {
            ps2::set_subtitle_log(!ps2::subtitle_log());
            g_recomp_note = ps2::subtitle_log() ? "Each voiced line handed to a text box goes in the log ([subtitles])" : "Subtitles: no lines in the log";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kWetShowRow) {
            ps2::set_wet_show(!ps2::wet_show());
            g_recomp_note = ps2::wet_show() ? "The wet look's capsules are drawn in blue round the hero" : "The wet look's capsules are hidden";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kHeadTestRow) {
            // off, -60, -30, 30, 60 degrees
            static const float kTurns[] = {0.0f, -1.047f, -0.524f, 0.524f, 1.047f};
            int k = 0;
            while (k < 5 && std::fabs(kTurns[k] - ps2::head_test()) > 0.01f) ++k;
            k = ((k == 5 ? 0 : k) + (step < 0 ? 4 : 1)) % 5;
            ps2::set_head_test(kTurns[k]);
            g_recomp_note = k == 0 ? "The head follows the camera again" : "The head is held turned (a test)";
            break;
        }
        if (row < g_recomp_row_section.size() && g_recomp_row_section[row] == kInfoRow) {
            const std::string info = debug_info_text();
            std::fprintf(stderr, "[where] %s\n", info.c_str());
            g_recomp_note = info;
            break;
        }
        if (row < g_recomp_row_section.size() && (g_recomp_row_section[row] == kDebugRow || g_recomp_row_section[row] == kMapSelRow)) {
            open_debug_scene(g_recomp_row_section[row] == kMapSelRow);
            return;
        }
        if (row < g_recomp_row_section.size()) recomp::toggle(g_recomp_row_section[row], g_recomp_note), sync_jp_textures();
        if (wide != ps2::g_options.widescreen) { g_tex_w = 0; fit_window_to_shape(); }  // the SDL picture takes the new shape at the next frame
        break;
    }
    case Command::none: menu_paint(); return;  // (Quit asked once: the entry shows the question)
    case Command::resume: close_menu("Resume"); return;
    case Command::save:
        close_menu("Quick save");
        g_note_wanted = true;  // the answer ("Saved") is shown over the picture
        ps2::quick_request(ps2::QuickKey::save);
        return;
    case Command::load:
        close_menu("Quick load");
        g_note_wanted = true;
        ps2::quick_request(ps2::QuickKey::load);
        return;
    case Command::look: cycle_look(step); break;
    case Command::scale:
        if (g_scale_locked) {
            set_notice("The resolution is set by PS2_SCALE; remove it to choose here");
            break;
        }
        {
            // 1x to 6x, 8x, auto (the one at least as tall as the screen), round; it changes at once (ps2::set_internal_scale)
            const int order[8] = {1, 2, 3, 4, 5, 6, 8, keymap::kScaleAuto};
            int at = 0;
            for (int i = 0; i < 8; ++i) if (order[i] == g_scale_next) at = i;
            g_scale_next = order[(at + step + 8) % 8];
        }
        g_keys.scale = g_scale_next;
        rewrite_keys_file([](const std::string &t) { return keymap::with_scale(t, g_scale_next); }, "resolution");
        {
            int use = g_scale_next;
            if (use == keymap::kScaleAuto) {
                SDL_DisplayMode mode;
                use = SDL_GetDesktopDisplayMode(0, &mode) == 0 && mode.h > 0 ? std::clamp((mode.h + 447) / 448, 1, 6) : 2;
            }
            const int most = static_cast<int>(ps2::max_internal_scale());
            const bool held = use > most;
            if (held) use = most;   // (gpu.cpp holds it too; said here so the player knows why)
            ps2::set_internal_scale(static_cast<unsigned>(use));
            g_steady_scale = 0;
            g_scale_now = g_scale_next;
            set_notice("Resolution " + std::to_string(640 * use) + " x " + std::to_string(448 * use) + (g_scale_next == keymap::kScaleAuto ? " (auto)" : "") +
                       (held ? std::string(" (the most ") + ps2::graphics_api() + " holds; Vulkan allows more)" : std::string()));
            std::fprintf(stderr, "[menu] resolution %dx, now\n", use);
        }
        break;
    case Command::frame_generation: {
        g_keys.frame_generation = (g_keys.frame_generation + step + 4) % 4;
        ps2::set_frame_generation(g_keys.frame_generation);
        rewrite_keys_file([](const std::string &t) { return keymap::with_frame_generation(t, g_keys.frame_generation); }, "frame generation");
        static const char *const kNotes[] = {"Frame generation: off (each picture shown three times, as on the PS2)",
                                             "Frame generation: smooth (the camera between the last two game steps; a moment behind)",
                                             "Frame generation: predict (the camera carried on past the last step; no delay)",
                                             "Frame generation: follow (carried on while the move is steady, between the steps where it changes)"};
        set_notice(kNotes[g_keys.frame_generation]);
        break;
    }
    case Command::fps_limit: {
        int k = 0;
        while (k < keymap::kFpsLimitsCount && keymap::kFpsLimits[k] != g_keys.fps_limit) ++k;
        k = ((k == keymap::kFpsLimitsCount ? 0 : k) + step + keymap::kFpsLimitsCount) % keymap::kFpsLimitsCount;
        g_keys.fps_limit = keymap::kFpsLimits[k];
        ps2::set_fps_limit(g_keys.fps_limit);
        // v0.10.51: above 60 the pictures between the game's steps are made by frame generation; a limit above 60 (or none) with it
        // off turns it on (follow: leads while the move is steady, stays between the steps where it changes), so "uncapped" is one
        // choice; the game's own steps stay at their rate, the motion at its speed
        if (g_keys.fps_limit != 60 && !g_keys.frame_generation) {
            g_keys.frame_generation = 3;
            ps2::set_frame_generation(g_keys.frame_generation);
            rewrite_keys_file([](const std::string &t) { return keymap::with_frame_generation(t, g_keys.frame_generation); }, "frame generation");
        }
        rewrite_keys_file([](const std::string &t) { return keymap::with_fps_limit(t, g_keys.fps_limit); }, "pictures a second");
        const std::string n = g_keys.fps_limit <= 0 ? std::string("no limit") : std::to_string(g_keys.fps_limit);
        set_notice("Frame rate limit: " + n + (g_keys.frame_generation ? (g_keys.fps_limit == 60 ? " (as the console)" : " (made by frame generation)")
                                                                        : " (takes effect with frame generation on)"));
        break;
    }
    case Command::graphics_api: {
        g_keys.graphics_api = (g_keys.graphics_api + step + 3) % 3;
        rewrite_keys_file([](const std::string &t) { return keymap::with_graphics_api(t, g_keys.graphics_api); }, "graphics API");
        static const char *const kNames[] = {"auto", "Vulkan", "Direct3D 12"};
        set_notice(std::string("Graphics API: ") + kNames[g_keys.graphics_api] + " from the next start (now " + ps2::graphics_api() + ")");
        std::fprintf(stderr, "[menu] graphics API %s at the next start\n", kNames[g_keys.graphics_api]);
        break;
    }
    case Command::sharp_2d:
        if (g_sharp_locked) {
            set_notice("The text and menu filter is set by PS2_SHARP_2D; remove it to choose here");
            break;
        }
        g_sharp_next = (g_sharp_next + step + 3) % 3;
        g_keys.sharp_2d = g_sharp_next;
        rewrite_keys_file([](const std::string &t) { return keymap::with_sharp_2d(t, g_sharp_next); }, "2D art filter");
        ps2::set_sharp_2d(static_cast<unsigned>(g_sharp_next));   // at once (the programs are made again)
        g_sharp_now = g_sharp_next;
        set_notice(std::string("Text and menu filter: ") + keymap::sharp_2d_word(g_sharp_next));
        std::fprintf(stderr, "[menu] 2D art %s, now\n", keymap::sharp_2d_word(g_sharp_next));
        break;
    case Command::overscan: {
        static const char *const kCrop[] = {"off", "3%", "5%", "7%", "10%"};
        g_overscan = (g_overscan + step + kOverscanCount) % kOverscanCount;
        g_keys.overscan = g_overscan;
        apply_video_options();
        rewrite_keys_file([](const std::string &t) { return keymap::with_overscan(t, g_keys.overscan); }, "overscan crop");
        set_notice(std::string("Overscan crop: ") + kCrop[g_overscan]);
        std::fprintf(stderr, "[menu] overscan crop: %s\n", kCrop[g_overscan]);
        break;
    }
    case Command::fullscreen: toggle_fullscreen(); break;
    case Command::change_keys: g_key_note.clear(); break;  // (the menu has switched to its keys page)
    case Command::key_edit: g_key_note.clear(); break;     // (the highlighted line waits for a key now)
    case Command::key_defaults: {
        std::vector<int> changed;
        keymap::restore_default_inputs(g_keys, changed);
        write_key_lines(changed);
        const bool pad_changed = keymap::restore_default_pad(g_keys);   // rawdanger-recomp v0.10.28: and the controller's buttons
        if (pad_changed) write_controller_line();
        g_key_note = changed.empty() && !pad_changed ? "These are the default keys already." : "The default keys and controller buttons are back.";
        std::fprintf(stderr, "[menu] the default keys are back (%zu button%s changed)\n", changed.size(), changed.size() == 1 ? "" : "s");
        break;
    }
    case Command::keys:
        // the menu stays open behind the card (the game keeps holding); the card's own buttons close it when they save or load
        show_key_card("Keys in the quick menu");
        break;
    case Command::language: {
        // rawdanger-recomp: the launcher started this game with PS2_LANGUAGE_SWITCH_FILE; the file tells it, once the game has
        // ended, to carry the saves over to the other build's memory card and start that one (tools\rd_card.py)
        const char *file = std::getenv("PS2_LANGUAGE_SWITCH_FILE");
        const char *other = std::getenv("PS2_LANGUAGE_OTHER");
        if (!file || !*file || !other) { menu_paint(); return; }
        if (std::FILE *f = std::fopen(file, "wb")) {
            std::fprintf(f, "%s\n", other);
            std::fclose(f);
        }
        std::fprintf(stderr, "[menu] Language: restart in %s; the memory card is written, the game ends\n", other);
        ps2::flush_memory_card();
        ps2::halt("language switch from the quick menu");
        close_menu("Language");
        return;
    }
    case Command::quit:
        std::fprintf(stderr, "[menu] Quit to desktop: the memory card is written, the game ends\n");
        ps2::flush_memory_card();  // right away, as when the window is closed
        ps2::halt("quit from the quick menu");
        close_menu("Quit to desktop");  // a game that waits for the menu must go on to see the halt
        return;
    }
    menu_paint();
}

bool is_help_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Help];
    return std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

bool is_menu_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Menu];
    return k == SDL_SCANCODE_F1 || std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

// the pointer in window pixels (events can be in the SDL renderer's logical units; the mouse state is not)
// rawdanger-recomp: a click on Settings' tab row
bool menu_pointer_tab() {
    int x = 0, y = 0, ww = 1, wh = 1, pw = 0, ph = 0;
    SDL_GetMouseState(&x, &y);
    SDL_GetWindowSize(g_window, &ww, &wh);
    window_pixels(pw, ph);
    return g_menu.click_tab(x * pw / std::max(ww, 1), y * ph / std::max(wh, 1));
}

// v0.10.40: the pointer over the page drawn in the game's pause box (g_boxed): the page's line under it (0 to 6, -1 none). The page
// keeps the box's own lines, 18 game pixels apart from y 234 (their middle at 243), in the 640 x 448 picture. Before, the pointer
// went to the window panel's lines, which are not drawn then: a click in the box changed an unseen line, mostly the resolution.
int box_line_at() {
    int x = 0, y = 0, ww = 1, wh = 1, pw = 0, ph = 0;
    SDL_GetMouseState(&x, &y);
    SDL_GetWindowSize(g_window, &ww, &wh);
    window_pixels(pw, ph);
    const float px = static_cast<float>(x * pw / std::max(ww, 1)), py = static_cast<float>(y * ph / std::max(wh, 1));
    const float aspect = ps2::g_options.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
    const float vw = std::min(static_cast<float>(pw), ph * aspect), vh = vw / aspect;
    const float gx = (px - (pw - vw) * 0.5f) * 640.0f / vw, gy = (py - (ph - vh) * 0.5f) * 448.0f / vh;
    if (gx < 40.0f || gx > 600.0f) return -1;
    const float k = (gy - 243.0f) / 18.0f;
    const int r = static_cast<int>(std::lround(k));
    return r >= 0 && r < 7 && std::fabs(k - r) < 0.5f ? r : -1;
}

bool menu_pointer_select() {
    if (g_boxed) {
        const int line = box_line_at();
        if (line < 0) return false;
        g_menu.select_line(g_boxed_top + line);
        return true;
    }
    int x = 0, y = 0, ww = 1, wh = 1, pw = 0, ph = 0;
    SDL_GetMouseState(&x, &y);
    SDL_GetWindowSize(g_window, &ww, &wh);
    window_pixels(pw, ph);
    return g_menu.select_at(x * pw / std::max(ww, 1), y * ph / std::max(wh, 1));
}

// Keys, buttons and the mouse for the menu. True when the event was the menu's (while it is open every key and button is).
bool menu_event(const SDL_Event &e) {
    using quickmenu::Command;
    if (!g_menu.is_open()) {
        if (e.type == SDL_KEYDOWN && !e.key.repeat && is_menu_key(e.key.keysym.scancode)) {
            // (v0.10.37 opened the game's pause box on F1 while playing; v0.10.40: F1 is the window's menu again, Esc the game's pause)
            open_menu((std::string("key ") + SDL_GetScancodeName(e.key.keysym.scancode)).c_str());
            return true;
        }
        if (e.type == SDL_CONTROLLERBUTTONDOWN) {
            SDL_GameController *pad = SDL_GameControllerFromInstanceID(e.cbutton.which);
            const int b = e.cbutton.button;
            const bool both = pad && ((b == SDL_CONTROLLER_BUTTON_START && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK)) ||
                                      (b == SDL_CONTROLLER_BUTTON_BACK && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START)));
            if (b == SDL_CONTROLLER_BUTTON_GUIDE || both) {
                open_menu(b == SDL_CONTROLLER_BUTTON_GUIDE ? "the controller's Guide button" : "Select + Start on the controller");
                return true;
            }
        }
        return false;
    }
    const auto side = [](int step) {
        const quickmenu::Command c = g_menu.side();
        // the developers' menus are opened with Enter only (left / right on their lines does nothing)
        const std::size_t row = static_cast<std::size_t>(g_menu.recomp_row());
        if (c == Command::recomp_toggle && row < g_recomp_row_section.size() &&
            (g_recomp_row_section[row] == kDebugRow || g_recomp_row_section[row] == kMapSelRow || g_recomp_row_section[row] == kInfoRow ||
             g_recomp_row_section[row] == kHealRow || g_recomp_row_section[row] == kDryRow || g_recomp_row_section[row] == kSoakRow)) return;
        menu_command(c, step);
    };
    const auto move = [](int step) {
        g_menu.move(step);
        menu_paint();
    };
    // Esc, Circle, the right mouse button: one page back on the keys page, else the menu closes
    const auto back = [](const char *why) {
        if (g_menu.back()) menu_paint();
        else close_menu(why);
    };
    if (g_menu.capturing()) return capture_event(e);
    switch (e.type) {
    case SDL_KEYDOWN: {
        const SDL_Scancode k = e.key.keysym.scancode;
        if (!e.key.repeat && is_menu_key(k)) {
            close_menu("its key");
            return true;
        }
        switch (k) {
        case SDL_SCANCODE_UP: case SDL_SCANCODE_W: move(-1); break;
        case SDL_SCANCODE_DOWN: case SDL_SCANCODE_S: move(1); break;
        case SDL_SCANCODE_LEFT: case SDL_SCANCODE_A: side(-1); break;
        case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_D: side(1); break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE:
            if (!e.key.repeat) menu_command(g_menu.choose(), 1);
            break;
        // rawdanger-recomp: Settings' tabs
        case SDL_SCANCODE_TAB: case SDL_SCANCODE_Q: case SDL_SCANCODE_E: case SDL_SCANCODE_PAGEUP: case SDL_SCANCODE_PAGEDOWN:
            if (g_menu.on_settings_page()) {
                const bool back_tab = k == SDL_SCANCODE_Q || k == SDL_SCANCODE_PAGEUP || (k == SDL_SCANCODE_TAB && (SDL_GetModState() & KMOD_SHIFT));
                g_menu.tab(back_tab ? -1 : 1);
                menu_paint();
            }
            break;
        case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE:
            if (!e.key.repeat) back(k == SDL_SCANCODE_ESCAPE ? "Esc" : "Backspace");
            break;
        // the program's keys keep working; those that need the game running close the menu first
        case SDL_SCANCODE_F2: if (!e.key.repeat) menu_command(Command::look, 1); break;
        case SDL_SCANCODE_F5: if (!e.key.repeat) menu_command(Command::save, 1); break;
        case SDL_SCANCODE_F8: if (!e.key.repeat) menu_command(Command::load, 1); break;
        case SDL_SCANCODE_F9:
            if (!e.key.repeat) {
                close_menu("F9");
                ps2::quick_request((e.key.keysym.mod & KMOD_SHIFT) ? ps2::QuickKey::report : ps2::QuickKey::record);   // v0.10.11
            }
            break;
        case SDL_SCANCODE_F11: if (!e.key.repeat) menu_command(Command::fullscreen, 1); break;
        default:
            if (!e.key.repeat && is_help_key(k)) menu_command(Command::keys, 1);
            break;
        }
        return true;
    }
    case SDL_KEYUP: return true;
    case SDL_CONTROLLERBUTTONDOWN:
        switch (e.cbutton.button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: move(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: move(1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: side(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: side(1); break;
        case SDL_CONTROLLER_BUTTON_A: menu_command(g_menu.choose(), 1); break;  // Cross (the bottom button)
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:   // L1 / R1: Settings' tabs
            if (g_menu.on_settings_page()) {
                g_menu.tab(e.cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSHOULDER ? -1 : 1);
                menu_paint();
            }
            break;
        case SDL_CONTROLLER_BUTTON_B: back("Circle"); break;              // Circle (the right one)
        case SDL_CONTROLLER_BUTTON_GUIDE: close_menu("the Guide button"); break;
        case SDL_CONTROLLER_BUTTON_START: close_menu("Start"); break;
        default: break;
        }
        return true;
    case SDL_CONTROLLERBUTTONUP: return true;
    case SDL_CONTROLLERAXISMOTION:
        if (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
            // the left stick moves the highlight once per push
            int port = 0;
            for (int p = 0; p < 4; ++p)
                if (g_pads[p] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[p])) == e.caxis.which) port = p;
            int &was = g_stick_step[port];
            const int now = e.caxis.value < -20000 ? -1 : e.caxis.value > 20000 ? 1 : (std::abs(e.caxis.value) < 8000 ? 0 : was);
            if (now && now != was) move(now);
            was = now;
        }
        return true;
    case SDL_MOUSEMOTION:
        if ((e.motion.xrel || e.motion.yrel) && menu_pointer_select()) menu_paint();  // only a pointer that moved (not one that the window moved under)
        return true;
    case SDL_MOUSEBUTTONDOWN:
        if (e.button.button == SDL_BUTTON_LEFT && g_boxed) {
            // v0.10.40: a click on a line of the box's page: a value goes one step on, anything else is chosen; outside the lines nothing
            if (menu_pointer_select()) {
                if (g_menu.side() != Command::none) menu_command(g_menu.side(), 1);
                else menu_command(g_menu.choose(), 1);
                menu_paint();
            }
        }
        else if (e.button.button == SDL_BUTTON_LEFT && menu_pointer_tab()) menu_paint();
        else if (e.button.button == SDL_BUTTON_LEFT && menu_pointer_select()) {
            // rawdanger-recomp: a click on a line's "<" side steps back, on its ">" side forward; elsewhere the line is chosen
            int x = 0, y = 0, ww = 1, wh = 1, pw = 0, ph = 0;
            SDL_GetMouseState(&x, &y);
            SDL_GetWindowSize(g_window, &ww, &wh);
            window_pixels(pw, ph);
            const int step = g_menu.click_step(x * pw / std::max(ww, 1));
            if (step != 0 && g_menu.side() != Command::none) menu_command(g_menu.side(), step);
            else menu_command(g_menu.choose(), 1);
        }
        else if (e.button.button == SDL_BUTTON_RIGHT) back("the right mouse button");
        return true;
    case SDL_MOUSEBUTTONUP: return true;
    case SDL_MOUSEWHEEL:
        if (e.wheel.y) move(e.wheel.y > 0 ? -1 : 1);
        return true;
    default: return false;
    }
}

void show_notice() {
    ps2::QuickNotice n;
    if (ps2::quick_notice(n)) {
        if (n.kind == 5) {  // the choice stays for the next start
            const int renderer = ps2::gs::backend_on();
            g_keys.renderer = renderer;
            rewrite_keys_file([renderer](const std::string &t) { return keymap::with_renderer(t, renderer); }, "renderer");
            if (g_renderer_locked) n.text += " (PS2_GS still sets the next start)";
            else if (!renderer && ps2::gs::backend_automatic()) n.text += " (this PC still starts with PCSX2's: no graphics chip for the classic one)";
        }
        g_notice_text = n.text;
        g_notice_until = SDL_GetTicks() + (n.kind == 0 ? 5000u : 6000u);
        if (g_note_wanted && n.kind > 0) {  // the answer to a save or load that the menu asked for: shown over the picture for a moment
            g_note_wanted = false;
            if (!g_menu.is_open()) {
                g_note_text = n.text;
                g_toast = false;
                g_note_until = SDL_GetTicks() + 2500;
                menu_paint(false);
            }
        }
        if (n.kind == 2) g_slow_watch.reset();
        if (n.kind == 2 && g_pipe) g_pipe->flush();  // the sound from before the load (the tone comes on top of the game's sound, so it stays)
        if (g_beep_on && n.kind > 0 && n.kind < 5) g_beep_request = n.kind;
        refresh_title();
    } else if (!g_notice_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_notice_until) >= 0) {
        g_notice_text.clear();
        refresh_title();
    }
    // v0.10.11: while F9 records, the time on the screen (the recorded pictures are the game's own: this note is not in them)
    if (const double rec = ps2::quick_recording_seconds(); rec >= 0.0 && !g_menu.is_open() && !g_toast) {
        static Uint32 shown = 0;
        if (SDL_GetTicks() - shown >= 500 && (g_note_text.empty() || g_note_text.rfind("REC ", 0) == 0)) {
            shown = SDL_GetTicks();
            char text[64];
            std::snprintf(text, sizeof text, "REC %d:%02d   F9 stops", static_cast<int>(rec) / 60, static_cast<int>(rec) % 60);
            if (g_note_text != text) {
                g_note_text = text;
                g_note_until = SDL_GetTicks() + 1500;
                menu_paint(false);
            } else {
                g_note_until = SDL_GetTicks() + 1500;
            }
        }
    }
    if (!g_note_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_note_until) >= 0) {
        g_note_text.clear();
        g_toast = false;
        if (!g_menu.is_open()) menu_paint(false);
    }
    // rawdanger-recomp: an achievement just unlocked
    if (const std::string a = achievements::take_note(); !a.empty() && !g_menu.is_open()) {
        g_note_text = a;
        g_note_until = SDL_GetTicks() + 6000;
        // the pop-up: the achievement's picture (a .bmp RawDangerPC.exe made) beside "ACHIEVEMENT UNLOCKED" and its name
        g_toast = true;
        g_toast_title = a.substr(a.find(':') == std::string::npos ? 0 : a.find(':') + 2);
        g_toast_icon.clear();
        g_toast_w = g_toast_h = 0;
        if (const std::string icon = achievements::take_note_icon(); !icon.empty()) {
            if (SDL_Surface *bmp = SDL_LoadBMP(icon.c_str())) {
                if (SDL_Surface *rgba = SDL_ConvertSurfaceFormat(bmp, SDL_PIXELFORMAT_ABGR8888, 0)) {
                    g_toast_w = rgba->w;
                    g_toast_h = rgba->h;
                    g_toast_icon.resize(static_cast<std::size_t>(g_toast_w) * g_toast_h);
                    for (int y = 0; y < g_toast_h; ++y)
                        std::memcpy(g_toast_icon.data() + static_cast<std::size_t>(y) * g_toast_w, static_cast<const std::uint8_t *>(rgba->pixels) + y * rgba->pitch,
                                    static_cast<std::size_t>(g_toast_w) * 4);
                    SDL_FreeSurface(rgba);
                }
                SDL_FreeSurface(bmp);
            } else {
                std::fprintf(stderr, "[achievements] no picture %s (%s)\n", icon.c_str(), SDL_GetError());
            }
        }
        menu_paint(false);
    }
    if (!g_slow_text.empty() && g_note_text.empty() && !g_menu.is_open()) {
        g_note_text = std::move(g_slow_text);
        g_slow_text.clear();
        g_note_until = SDL_GetTicks() + 10000;
        menu_paint(false);
    }
}

// PS2_HITCH_LOG=<ms>: SDL_PollEvent also pumps the system's messages and looks for controllers; say when it, or the handling of
// one event, took long (docs/hitches.md).
bool timed_poll_event(SDL_Event &e) {
    window_stage("asking the system for window events (SDL_PollEvent)");
    if (!ps2::hitch::on()) return SDL_PollEvent(&e) != 0;
    const auto t0 = ps2::hitch::Clock::now();
    const bool got = SDL_PollEvent(&e) != 0;
    const double ms = ps2::hitch::ms_since(t0);
    if (ms > ps2::hitch::threshold_ms() / 3)
        std::fprintf(stderr, "[hitch] SDL_PollEvent took %.1f ms (it returned %s, event type 0x%x)%s", ms, got ? "an event" : "nothing", got ? e.type : 0u, "\n");
    return got;
}

// rawdanger-recomp v0.10.28: F9 asks what is being tested before the recording starts (a line over the picture; notes.txt and
// info.txt of the recording). Enter starts it with the note, Esc without; nothing reaches the game meanwhile. v0.10.65 (asked: "this
// GUI have priority and can be only closed by a ENTER or ESC"): F9, the mouse and a controller do not close it, and no other note
// (a save's answer, a slow moment, REC) takes its place: it is written again when one did (rec_prompt_hold, each pass).
bool g_rec_prompt = false;
std::string g_rec_text;
#define g_rec_ask (g_keys.record_ask != 0)
// (v0.10.72, asked: "make the recording box accept huge texts, and keep expanding the box downwards": lines of their own, draw_note breaks the long)
constexpr std::size_t kRecMost = 8000;
std::string rec_prompt_line() { return "WHAT ARE YOU TESTING?\n" + g_rec_text + "_\n\nEnter: record   Shift+Enter: new line   Ctrl+V: paste   Esc: record without a note"; }
void rec_prompt_add(const char *p) {
    for (; *p && g_rec_text.size() < kRecMost; ++p)
        if (static_cast<unsigned char>(*p) >= 32 && static_cast<unsigned char>(*p) < 127) g_rec_text += *p;   // (ASCII: the log and the overlay font)
        else if (*p == '\n') g_rec_text += '\n';
        else if (*p == '\t') g_rec_text += ' ';
}
void rec_prompt_paint() {
    g_note_text = rec_prompt_line();
    g_toast = false;
    g_note_until = SDL_GetTicks() + 600000;
    menu_paint(false);
}
void rec_prompt_open() {
    g_rec_prompt = true;
    g_rec_text.clear();
    SDL_StartTextInput();
    rec_prompt_paint();
}
void rec_prompt_hold() {
    if (!g_rec_prompt) return;
    if (g_note_text != rec_prompt_line() || g_toast) rec_prompt_paint();
    if (!SDL_IsTextInputActive()) SDL_StartTextInput();
}
void rec_prompt_close(bool with_note) {
    g_rec_prompt = false;
    SDL_StopTextInput();
    ps2::set_recording_note(with_note ? g_rec_text : std::string());
    if (with_note && !g_rec_text.empty()) {
        std::string line = g_rec_text;
        std::replace(line.begin(), line.end(), '\n', ' ');
        std::fprintf(stderr, "[record] note: %s\n", line.c_str());
    }
    g_note_text.clear();
    menu_paint(false);
    ps2::quick_request(ps2::QuickKey::record);
}
// every event while the line is up (true: taken)
bool rec_prompt_event(const SDL_Event &e) {
    switch (e.type) {
    case SDL_TEXTINPUT:
        rec_prompt_add(e.text.text);
        rec_prompt_paint();
        return true;
    case SDL_KEYDOWN:
        switch (e.key.keysym.scancode) {
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER:
            if (e.key.keysym.mod & KMOD_SHIFT) rec_prompt_add("\n"), rec_prompt_paint();
            else rec_prompt_close(true);
            break;
        case SDL_SCANCODE_ESCAPE: rec_prompt_close(false); break;
        case SDL_SCANCODE_V:
            if (e.key.keysym.mod & KMOD_CTRL)
                if (char *clip = SDL_GetClipboardText()) rec_prompt_add(clip), SDL_free(clip), rec_prompt_paint();
            break;
        case SDL_SCANCODE_BACKSPACE:
            if (!g_rec_text.empty()) g_rec_text.pop_back();
            rec_prompt_paint();
            break;
        default: break;
        }
        return true;
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_KEYUP: case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: case SDL_MOUSEWHEEL: case SDL_CONTROLLERBUTTONUP: return true;
    default: return false;
    }
}

struct EventTimer {
    Uint32 type;
    ps2::hitch::Clock::time_point t0 = ps2::hitch::on() ? ps2::hitch::Clock::now() : ps2::hitch::Clock::time_point{};
    ~EventTimer() {
        if (!ps2::hitch::on()) return;
        const double ms = ps2::hitch::ms_since(t0);
        if (ms > ps2::hitch::threshold_ms() / 3) std::fprintf(stderr, "[hitch] handling the event of type 0x%x took %.1f ms%s", type, ms, "\n");
    }
};

void poll() {
    window_stage("window thread: starting a pass of poll()");
    if (!g_script.empty()) play_pad_script();
    ps2::quick_watchdog();
    take_key_card_answer();
    keep_scene_request();
    pc_save_texts();   // v0.10.60
    rec_prompt_hold();   // v0.10.65
    if (debug_scenes().set) {   // rawdanger-recomp: the developers' scenes' text at its own size (gs.cpp, sjis)
        const DebugScenes &d = debug_scenes();
        const std::uint32_t scene = ps2::ld32(d.address - 4);
        static bool was = false;
        const bool on = (d.mapsel && scene == d.mapsel) || (d.debug && scene == d.debug);
        if (on != was) ps2::set_debug_text(was = on);
        const bool menu = d.debug && scene == d.debug;
        static int shown_cursor = -1;
        if (menu && !g_debug_menu_on.load()) g_debug_cursor.store(0);   // the menu starts on its first line
        if (menu != g_debug_menu_on.load() || (menu && shown_cursor != g_debug_cursor.load())) {
            g_debug_menu_on.store(menu);
            shown_cursor = menu ? g_debug_cursor.load() : -1;
            menu_paint();   // the panel drawn again (or taken away)
        }
    }
    native_option_rows();
    nopt::frame();
    // (black for a second more after it: the game's picture still holds its last screen until the next scene draws over it)
    static Uint32 skipped_until = 0;
    if (in_skipped_scene()) skipped_until = SDL_GetTicks() + 1000;
    if (const bool blank = static_cast<Sint32>(skipped_until - SDL_GetTicks()) > 0; blank != g_blank_picture) {
        g_blank_picture = blank;
        apply_video_options();
    }
    SDL_Event e;
    while (timed_poll_event(e)) {
        window_stage("handling a window event");
        const EventTimer event_timer{e.type};
        if (g_rec_prompt && rec_prompt_event(e)) continue;   // v0.10.28: the F9 note
        if (e.type == SDL_QUIT) {
            ps2::flush_memory_card();  // right away: a save made a moment ago must not wait for the emulation to wind down
            ps2::halt("window closed");
            close_menu("the window was closed");  // a game that waits for the menu must go on to see the halt
        }
        // rawdanger-recomp: the game's texts show the keys while the keyboard and mouse are used, the controller's symbols while a
        // controller is (the last one used decides)
        {
            int pad_now = -1;
            if (e.type == SDL_KEYDOWN || e.type == SDL_MOUSEBUTTONDOWN) pad_now = 0;
            if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT && !g_menu.is_open() && native_pause()) g_pause_click = true;   // v0.10.33
            // (v0.10.51: the sticks only: a trigger resting pressed, or one some drivers report at its far end, took the keys away)
            if (e.type == SDL_CONTROLLERBUTTONDOWN || (e.type == SDL_CONTROLLERAXISMOTION && e.caxis.axis <= SDL_CONTROLLER_AXIS_RIGHTY && std::abs(static_cast<int>(e.caxis.value)) > 20000)) pad_now = 1;
            if (pad_now >= 0 && (pad_now == 1) != g_using_pad) {
                g_using_pad = pad_now == 1;
                std::fprintf(stderr, "[keys] %s in use: the game's texts show %s\n", g_using_pad ? "a controller" : "the keyboard and mouse",
                             g_using_pad ? "the controller's symbols" : "the keys");
                send_key_prompts();
            }
        }
        if (e.type == SDL_AUDIODEVICEADDED || e.type == SDL_AUDIODEVICEREMOVED) {
            if (e.adevice.iscapture) ps2host::mic_device_event(e.type == SDL_AUDIODEVICEADDED, e.adevice.which);
            sound_device_event(e.adevice);
            continue;
        }
        if (menu_event(e)) continue;
        if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_F11 && !e.key.repeat) toggle_fullscreen();
        // F1 the quick menu (menu_event), F5 quick save, F8 quick load, F9 "something is wrong here" (the game's own buttons: keys.ini,
        // host/keymap.cpp); a help key of the player's own shows the key card at once
        if (e.type == SDL_KEYDOWN && !e.key.repeat) {
            if (is_help_key(e.key.keysym.scancode))
                show_key_card((std::string("key ") + SDL_GetScancodeName(e.key.keysym.scancode) + " went down").c_str());
            if (e.key.keysym.scancode == SDL_SCANCODE_F2) cycle_look();
            if (e.key.keysym.scancode == SDL_SCANCODE_F10) toggle_keys_on_screen();  // rawdanger-recomp: the keys on screen
            if (e.key.keysym.scancode == SDL_SCANCODE_F4) {  // rawdanger-recomp: the achievements page at once
                open_menu("F4");
                g_recomp_note.clear();
                g_menu.show_achievements();
                menu_paint();
            }
            if (e.key.keysym.scancode == SDL_SCANCODE_F3) {  // rawdanger-recomp: the Recomp options page at once
                open_menu("F3");
                g_menu.show_recomp();
                menu_command(quickmenu::Command::recomp, 1);
            }
            if (e.key.keysym.scancode == SDL_SCANCODE_F5) ps2::quick_request(ps2::QuickKey::save);
            else if (e.key.keysym.scancode == SDL_SCANCODE_F8) ps2::quick_request(ps2::QuickKey::load);
            // v0.10.11: F9 starts a recording (the game's pictures, its numbers, the pad) and stops it; Shift+F9 the problem report at once
            else if (e.key.keysym.scancode == SDL_SCANCODE_F9) {
                // v0.10.28: starting asks what is tested first (Settings > Debug can turn the question off); stopping does not ask
                if ((e.key.keysym.mod & KMOD_SHIFT)) ps2::quick_request(ps2::QuickKey::report);
                else if (ps2::quick_recording_seconds() < 0.0 && g_rec_ask && !e.key.repeat) rec_prompt_open();
                else ps2::quick_request(ps2::QuickKey::record);
            }
            // v0.10.29: Ctrl+N noclip on / off (where Settings > Debug offers it); PageUp / PageDown its speed while it is on
            if (e.key.keysym.scancode == SDL_SCANCODE_N && (e.key.keysym.mod & KMOD_CTRL) && !g_menu.is_open() && debug_hero().set && noclip_config().set) {
                toggle_noclip();
                set_notice(g_recomp_note);
                menu_paint();
            }
            if ((e.key.keysym.scancode == SDL_SCANCODE_PAGEUP || e.key.keysym.scancode == SDL_SCANCODE_PAGEDOWN) && g_noclip.load() && !g_menu.is_open()) {
                g_noclip_speed = std::clamp(g_noclip_speed.load() + (e.key.keysym.scancode == SDL_SCANCODE_PAGEUP ? 1 : -1), 0, 5);
                set_notice("Noclip speed: " + std::to_string(static_cast<int>(kNoclipSpeeds[g_noclip_speed.load()] + 0.5f)) + " m/s");
                menu_paint();
            }
            if (e.key.keysym.scancode == SDL_SCANCODE_F7 && !(e.key.keysym.mod & KMOD_CTRL) && !e.key.repeat && !g_menu.is_open() && debug_scenes().set)
                open_debug_scene(!(e.key.keysym.mod & KMOD_SHIFT) || !debug_scenes().debug);
            // rawdanger-recomp: F6 held: the game as fast as it can go (cutscenes, talk, walks it has no skip for); let go: normal
            if (e.key.keysym.scancode == SDL_SCANCODE_F6 && !e.key.repeat && !g_menu.is_open()) {
                g_fast_forward = true;
                set_notice("Fast forward (F6 held)");
            }
        }
        if (e.type == SDL_KEYUP && e.key.keysym.scancode == SDL_SCANCODE_F6 && g_fast_forward) {
            g_fast_forward = false;
            set_notice("Normal speed");
        }
        if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED && g_gpu_present) {
            int w = 0, h = 0;
            SDL_GetWindowSizeInPixels(g_window, &w, &h);
            ps2::resize_window(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h));
        }
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_EXPOSED) && g_overlay_on)
            menu_paint();  // the panel for the new size
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED || e.window.event == SDL_WINDOWEVENT_FOCUS_LOST)) {
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                g_focus_gained_ticks = SDL_GetTicks();
                reload_keys_if_changed();
            } else if (g_keys.pause_unfocused && !g_menu.is_open() && g_card.state.load() == 0) {
                open_menu("the window went to the background");  // rawdanger-recomp: the game waits until the player is back
            } else if (g_keys.pause_unfocused && g_menu.is_open() && !g_menu_hold.load()) {
                g_menu_hold.store(true, std::memory_order_release);   // the game ran behind the menu: it waits now
                perf::pause(true);
            }
            apply_mouse_mode();
        }
        if (e.type == SDL_MOUSEMOTION && SDL_GetRelativeMouseMode()) {
            g_look_dx += e.motion.xrel;
            g_look_dy += e.motion.yrel;
        }
        if (e.type == SDL_MOUSEMOTION && g_keys.mouse_stick) {
            g_mouse_sum_x += e.motion.xrel;
            g_mouse_sum_y += e.motion.yrel;
        }
        // v0.10.69 (asked: "if you click the middle mouse it resets to default"): what the wheel changes goes back to its own. (The middle button
        // is L2 as well by default, the camera behind him: the two go together.)
        if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_MIDDLE && g_keys.wheel_click && !g_menu.is_open() && g_keys.input_mode == keymap::InputMode::KeyboardMouse) {
            static const keymap::Config kFresh{};
            if (g_keys.mouse_wheel == 1 && !ps2::first_view_now()) {
                if (ps2::reset_camera_zoom()) set_notice("Camera zoom: back to normal (click of the wheel)");
            } else if (g_keys.mouse_wheel == 1 || g_keys.mouse_wheel == 2) {
                int &fov = ps2::first_view_now() ? g_keys.first_person_fov : g_keys.field_of_view;
                const int own = &fov == &g_keys.first_person_fov ? kFresh.first_person_fov : kFresh.field_of_view;
                if (fov != own) {
                    fov = own;
                    set_notice(std::string(&fov == &g_keys.first_person_fov ? "First-person field of view" : "Field of view") + ": back to normal (click of the wheel)");
                    g_fov_wheel_save = SDL_GetTicks() + 200;
                }
            }
        }
        if (e.type == SDL_MOUSEWHEEL && g_keys.input_mode == keymap::InputMode::KeyboardMouse) {
            // a turn of the wheel is a press of about a tenth of a second, which the game sees for a few frames
            (e.wheel.y > 0 ? g_wheel_up_until : g_wheel_down_until) = SDL_GetTicks() + 100;
            // rawdanger-recomp: or, when no button has the wheel, the walk speed of the walk keys
            // v0.10.57: Settings > Camera > Mouse wheel picks what it does: the walk keys' pace, the camera nearer or farther, or the
            // field of view (the first-person view's own while it is up)
            if (!g_menu.is_open() && e.wheel.y != 0 && !wheel_is_a_button()) {
                const bool up = e.wheel.y > 0;
                if (g_keys.mouse_wheel == 1) {
                    if (ps2::first_view_now()) {
                        g_keys.first_person_fov = std::clamp((g_keys.first_person_fov > 0 ? g_keys.first_person_fov : 58) + (up ? -3 : 3), 30, 130);
                        set_notice("First-person field of view: " + std::to_string(g_keys.first_person_fov) + " degrees (wheel)");
                        g_fov_wheel_save = SDL_GetTicks() + 1500;
                    } else if (ps2::add_camera_zoom(up ? -0.12f : 0.12f)) {
                        set_notice(up ? "Camera: nearer (wheel)" : "Camera: farther (wheel)");
                    } else {
                        set_notice("Camera zoom: with Settings > Camera > Camera up / down on \"orbit\"");
                    }
                } else if (g_keys.mouse_wheel == 2) {
                    int &fov = ps2::first_view_now() ? g_keys.first_person_fov : g_keys.field_of_view;
                    const int from = fov > 0 ? fov : keymap::game_field_of_view(ps2::g_options.widescreen);
                    fov = std::clamp(from + (up ? -2 : 2), 30, 130);
                    set_notice(std::string(&fov == &g_keys.first_person_fov ? "First-person field of view: " : "Field of view: ") + std::to_string(fov) + " degrees (wheel)");
                    g_fov_wheel_save = SDL_GetTicks() + 1500;   // written to keys.ini once the wheel rests
                } else {
                    g_walk_step = std::clamp(g_walk_step + (up ? 1 : -1), 1, kWalkSteps);
                    set_notice(g_walk_step == kWalkSteps ? "Walk keys: run (they hold Cross; wheel down: walk)" : "Walk keys: walk (wheel up: run)");
                }
            }
        }
        if (e.type == SDL_CONTROLLERDEVICEADDED) {
            open_pad(e.cdevice.which);
            match_port1_controller();
            if (g_menu.is_open() && g_menu.on_keys_page()) menu_paint();
        }
        if (e.type == SDL_CONTROLLERDEVICEREMOVED) {
            close_pad(e.cdevice.which);
            match_port1_controller();
            if (g_menu.is_open() && g_menu.on_keys_page()) menu_paint();
        }
        if (e.type == SDL_JOYDEVICEADDED && !SDL_IsGameController(e.jdevice.which))
            std::fprintf(stderr, "[pad] %s is not used: SDL knows no button layout for it (docs/sound-pad.md: gamecontrollerdb.txt)\n",
                         or_unknown(SDL_JoystickNameForIndex(e.jdevice.which)));
    }
    window_stage("reading the controllers");
    const auto after_events = ps2::hitch::on() ? ps2::hitch::Clock::now() : ps2::hitch::Clock::time_point{};
    for (int port = 0; port < ps2::pad_count(); ++port) poll_port(port);
    if (g_drive_view_asked.exchange(false)) menu_command(quickmenu::Command::drive_view, 1);   // v0.10.74
    if (g_fov_wheel_save && SDL_GetTicks() >= g_fov_wheel_save) {   // v0.10.57: the wheel's field of view, kept
        g_fov_wheel_save = 0;
        const int fov = g_keys.field_of_view, first = g_keys.first_person_fov;
        rewrite_keys_file([fov, first](const std::string &t) { return keymap::with_first_person_fov(keymap::with_field_of_view(t, fov), first); }, "field of view");
    }
    show_notice();
    g_gain.set(wanted_gain());  // (upstream: the window may have come to the front or left it: mute in the background)
    {
        // (v0.10.37: not over the pause box when it has the PC rows: SETTINGS, CONTROLS and DEBUG are in it; the "SELECT / Tab  PC
        // settings" box there was asked away)
        const bool want = !g_menu.is_open() && g_note_text.empty() && (native_scene() || (native_pause() && !pause_rows::on()));
        const int cursor = want ? native_cursor() : -1;
        const bool label = want && g_native_row.set && cursor >= 0 && cursor < 16;   // the list is up (not one of its pages)
        const bool selected = label && cursor == static_cast<int>(g_native_row.row);
        if (want) native_help_text();
        if (want != g_native_hint || label != g_native_label || selected != g_native_label_selected) {
            g_native_hint = want;
            g_native_label = label;
            g_native_label_selected = selected;
            menu_paint(false);
        }
    }
    // rawdanger-recomp: texture options switched in an area wait for the next area load (PS2_AREA_LOAD="ADDRESS=V1,V2,...": the
    // word has one of those values while the game loads an area; Raw Danger: the scene word 0x48F488, 0x13 and -1)
    {
        static bool parsed = false, set = false, in_area = false;
        static std::uint32_t address = 0;
        static std::vector<std::uint32_t> values;
        if (!parsed) {
            parsed = true;
            if (const char *v = std::getenv("PS2_AREA_LOAD"); v && *v) {
                const std::string t = v;
                const std::size_t eq = t.find('=');
                if (eq != std::string::npos) {
                    address = static_cast<std::uint32_t>(std::strtoul(t.substr(0, eq).c_str(), nullptr, 16));
                    for (std::size_t at = eq + 1; at < t.size();) {
                        const std::size_t end = std::min(t.find(',', at), t.size());
                        values.push_back(static_cast<std::uint32_t>(std::strtoul(t.substr(at, end - at).c_str(), nullptr, 16)));
                        at = end + 1;
                    }
                    set = address != 0 && !values.empty();
                }
            }
        }
        if (set) {
            const std::uint32_t word = ps2::ld32(address);
            const bool loading = std::find(values.begin(), values.end(), word) != values.end();
            if (g_look_when_set && word == g_look_when_value) in_area = true;
            if (loading) {
                in_area = false;
                if (recomp::apply_pending()) sync_jp_textures();
            }
            recomp::set_defer_textures(in_area);
        }
    }
    // rawdanger-recomp: the field of view (keys.ini field_of_view, % of the game's). PS2_CAMERA_ZOOM="@BLOCK,ZOOM,STATE": the camera
    // block, the offset of its zoom factor (a float, 1.0 normally: the projection's screen distance is 768 times it) and of the byte
    // that is non-zero while the game animates a zoom of its own. The factor is written only while the game's zoom is idle and
    // the factor is the game's 1.0 or the one written here last, so the game's own zooms play as they are.
    {
        static bool parsed = false, set = false;
        static std::uint32_t block = 0, zoom = 0, state = 0;
        static float written = 1.0f;
        if (!parsed) {
            parsed = true;
            if (const char *v = std::getenv("PS2_CAMERA_ZOOM"); v && *v == '@')
                set = std::sscanf(v + 1, "%x,%x,%x", &block, &zoom, &state) == 3;
        }
        if (set) {
            const auto get = [](std::uint32_t a) { const std::uint32_t w = ps2::ld32(a); float f; std::memcpy(&f, &w, 4); return f; };
            // v0.10.4: degrees. The game's half-width at the screen distance: 320 / 768 at 4:3, 320 / 576 with the 16:9 patch
            const float game_tan = ps2::g_options.widescreen ? 320.0f / 576.0f : 320.0f / 768.0f;
            const float want = g_keys.field_of_view <= 0 ? 1.0f
                                                         : game_tan / std::tan(static_cast<float>(std::clamp(g_keys.field_of_view, 30, 130)) * 0.5f * 0.0174533f);
            const auto apply = [&](std::uint32_t b, float wanted, float &last) {
                const float now = get(b + zoom);
                if ((ps2::ld32(b + state) & 0xFFu) == 0 && (now == 1.0f || now == last) && now != wanted) {
                    std::uint32_t w; std::memcpy(&w, &wanted, 4);
                    ps2::st32(b + zoom, w);
                    last = wanted;
                }
            };
            const bool walking_view = ps2::walk_view_now();   // v0.10.74: the follow camera's block shows his eyes: the first person's width
            static float written_first = 1.0f;
            const float want_first = g_keys.first_person_fov <= 0 ? 1.0f
                                     : game_tan / std::tan(static_cast<float>(std::clamp(g_keys.first_person_fov, 30, 130)) * 0.5f * 0.0174533f);
            apply(block, walking_view ? want_first : want, written);
            // v0.10.32: the first-person view's own (keys.ini first_person_fov): its block is the next one (mode 1, 0x490 bytes on),
            // with the same zoom factor (1.0: the same 58 degrees as the follow camera)
            apply(block + 0x490u, want_first, written_first);
            // v0.10.74: the driver's seat: the driving camera's block, the first person's width while he sits there, the game's 1.0 again after
            static std::uint32_t seat_block = 0;
            static float written_seat = 1.0f;
            const std::uint32_t cam = ps2::ld32(0x48F4E0u);
            if (walking_view && dynhud::driving() && livemap::ram(cam)) seat_block = cam;
            // (20 degrees more than on foot: the wheel is half a metre from his eyes)
            const int at_wheel = std::clamp((g_keys.first_person_fov <= 0 ? keymap::game_field_of_view(ps2::g_options.widescreen) : g_keys.first_person_fov) + 20, 30, 130);
            const float want_seat = game_tan / std::tan(static_cast<float>(at_wheel) * 0.5f * 0.0174533f);
            if (seat_block) apply(seat_block, walking_view && dynhud::driving() ? want_seat : 1.0f, written_seat);
            if (seat_block && !(walking_view && dynhud::driving())) seat_block = 0;
        }
    }

    // rawdanger-recomp: the camera's up / down range (PS2_CAMERA_PITCH="POINTER,LOW,HIGH,GAME_LOW,GAME_HIGH,NEW_LOW,NEW_HIGH": a word
    // holding the camera block's address, or "@" and the block itself, the offsets of its two limits (floats), the game's values and the
    // wider ones; written only while the block holds the game's values, so other cameras keep theirs. Raw Danger's follow camera tilts by
    // moving up and down behind the hero: its height runs 2.5 (looking up) to 6.5 (looking down), about 8 degrees up and 13 down;
    // 0.5 and 10 give about 25 up and 30 down: "@5FD7D0,14,18,2.5,6.5,0.5,10")
    {
        static bool parsed = false, set = false, absolute = false;
        static std::uint32_t pointer = 0, low = 0, high = 0;
        static float game_low = 0, game_high = 0, new_low = 0, new_high = 0;
        if (!parsed) {
            parsed = true;
            // "@ADDRESS,...": the camera block itself (Raw Danger's is at 0x5FD7D0; the pointer word is mostly 0 between the game's
            // camera updates, when the window reads it)
            if (const char *v = std::getenv("PS2_CAMERA_PITCH"); v && *v) {
                absolute = *v == '@';
                set = std::sscanf(v + (absolute ? 1 : 0), "%x,%x,%x,%f,%f,%f,%f", &pointer, &low, &high, &game_low, &game_high, &new_low, &new_high) == 7;
            }
        }
        if (set) {
            const std::uint32_t block = absolute ? pointer : ps2::ld32(pointer);
            if (block >= 0x100000u && block < 0x2000000u) {
                const auto get = [](std::uint32_t a) { const std::uint32_t w = ps2::ld32(a); float f; std::memcpy(&f, &w, 4); return f; };
                const auto put = [](std::uint32_t a, float f) { std::uint32_t w; std::memcpy(&w, &f, 4); ps2::st32(a, w); };
                if (get(block + low) == game_low && get(block + high) == game_high) {
                    put(block + low, new_low), put(block + high, new_high);
                    static bool told = false;
                    if (!told) told = true, std::fprintf(stderr, "[camera] up / down range %g..%g (the game's %g..%g)\n", new_low, new_high, game_low, game_high);
                }
            }
        }
    }
    // v0.10.15: the Japanese subtitle of the line the game's window shows now (it comes and goes with the game's own)
    {
        std::string now = g_keys.subtitles_jp && subtitles_jp::loaded() ? ps2::subtitle_now() : std::string();
        if (g_sub_test) {   // Settings > Debug's test line, over everything for 6 s
            if (std::chrono::steady_clock::now() < g_sub_test_until) now = subtitles_jp::name_at(g_sub_test - 1);
            else g_sub_test_until = {};
        }
        if (now != g_sub_shown) {
            g_sub_shown = std::move(now);
            menu_paint();
        }
    }
    // v0.10.28: the live map follows the hero (and comes and goes with the game's scenes)
    dynhud::frame();   // v0.10.29
    if (livemap::frame() && !g_menu.is_open()) menu_paint();
    // rawdanger-recomp: the keys on screen come and go with the setting (at the start, and when keys.ini is read again)
    if (!g_menu.is_open() && g_note_text.empty() && !g_native_hint && (keys_on_screen_now() || !g_sub_shown.empty() || livemap::showing()) != g_overlay_on) menu_paint();
    // v0.10.22: the overlay changed. While the game runs its next picture carries the new overlay anyway; showing the last one
    // again on top of it was a second present in the same refresh (with vsync: a refresh lost), every second with the stats on and
    // at each subtitle: the lag the stats made. Only when no game frame has run for 100 ms (a hold, a load) is it shown again here.
    if (g_menu_redraw) {
        static std::uint64_t frames_seen = 0;
        static Uint32 frames_at = 0;
        const std::uint64_t f = ps2::frames_run();
        const Uint32 t = SDL_GetTicks();
        if (f != frames_seen) frames_seen = f, frames_at = t;
        if (g_menu_hold.load() || t - frames_at > 100) menu_show_again();
        else g_menu_redraw = false;
    }
    if (ps2::hitch::on() && ps2::hitch::ms_since(after_events) > ps2::hitch::threshold_ms() / 3)
        std::fprintf(stderr, "[hitch] reading the controllers and the notice took %.1f ms%s", ps2::hitch::ms_since(after_events), "\n");
}

void show_pixels(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h) {
    static bool tex_wide = false;
    if (w != g_tex_w || h != g_tex_h || tex_wide != ps2::g_options.widescreen) {
        if (w != g_tex_w || h != g_tex_h) {
            if (g_texture) SDL_DestroyTexture(g_texture);
            g_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, static_cast<int>(w), static_cast<int>(h));
        }
        tex_wide = ps2::g_options.widescreen;  // the quick menu can switch it while the game runs
        SDL_RenderSetLogicalSize(g_renderer, static_cast<int>(w), static_cast<int>(w) * (tex_wide ? 9 : 3) / (tex_wide ? 16 : 4));
        g_tex_w = w;
        g_tex_h = h;
    }
    SDL_UpdateTexture(g_texture, nullptr, rgba, static_cast<int>(w * 4));
    SDL_RenderClear(g_renderer);
    SDL_RenderCopy(g_renderer, g_texture, nullptr, nullptr);
    draw_menu_sdl();
    SDL_RenderPresent(g_renderer);
}

void present() {
    if (g_gpu_present) {
        ps2::present_frame();
        return;
    }
    std::uint32_t w = 0, h = 0;
    if (ps2::display_frame(g_pixels, w, h)) show_pixels(g_pixels.data(), w, h);
}

double audio_seconds() { return static_cast<double>(SDL_GetPerformanceCounter()) / static_cast<double>(SDL_GetPerformanceFrequency()); }

double queued_ms() { return g_pipe ? g_pipe->queued_ms() : 0.0; }  // the game's sound waiting for the device, in milliseconds of game time

void write_audio_dumps();
void note_audio();

// PS2_NO_LIMIT=1 (docs/speed.md): a window run goes as fast as it can, with no wait for the sound device and no wait for the clock, to
// measure what the processor threads and the graphics chip can do. The sound plays out of step (it is dropped when it runs too far
// behind). Off unless set; "0" counts as off.
// rawdanger-recomp: a scene the player never sees. PS2_SKIP_SCENE="ADDRESS=VALUE" (Raw Danger: the scene word 0x48F488 = 3,
// the memory-card check at start): while the game is in it, it runs as fast as it can and the picture stays black, so the card
// is still read (the options and the unlocks in its system data) but no "Checking memory card" screen shows; PS2_AUTO_CROSS
// answers its one question.
std::pair<std::uint32_t, std::uint32_t> skip_scene_spec() {
    static const auto spec = [] {
        std::pair<std::uint32_t, std::uint32_t> r{0, 0};
        if (const char *v = std::getenv("PS2_SKIP_SCENE"); v && *v) {
            unsigned long a = 0, w = 0;
            if (std::sscanf(v, "%lx=%lu", &a, &w) == 2) r = {static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(w)};
        }
        return r;
    }();
    return spec;
}
bool in_skipped_scene() {
    const auto spec = skip_scene_spec();
    return spec.first && ps2::ld32(spec.first) == spec.second;
}

bool no_limit() {
    if (g_fast_forward || in_skipped_scene()) return true;
    static const bool on = [] {
        const std::string value = ps2::os::env("PS2_NO_LIMIT");
        const bool set = !value.empty() && value != "0";
        if (set) std::fprintf(stderr, "[pace] PS2_NO_LIMIT is set: the game runs with no speed limit; the sound plays out of step\n");
        return set;
    }();
    return on;
}

// PS2_PACE=audio: the sound device paces the game (the game waits while more than ~80 ms of sound is waiting), as before. A device
// that takes its sound in large blocks (wireless headsets over WASAPI) then makes the frames uneven: seven of 20 ms, one of 30 ms, one
// of 3 ms, about six times a second (measured with Urban Reign and a Corsair HS80), which shows as judder in every camera pan even
// at a steady 50 fps. By default the clock paces the game instead, one frame every 1/50 or 1/60 s, and the sound only steers that
// clock: frames up to 1% longer while more sound than kSteerMs is waiting, up to 1% shorter while less. The sound stretcher still
// covers a game that runs slow.
bool audio_paced() {
    static const bool on = ps2::os::env("PS2_PACE") == "audio";
    return on;
}

constexpr double kSteerMs = 90.0;  // the sound the clock-paced game keeps waiting for the device: enough that a device taking large blocks does not dip it under the stretcher's gap guard (~45 ms with a 20 ms frame), which would stretch the sound for no reason

// Waits until the performance counter reaches `target`: sleeps while more than 2 ms are left, then spins, for a frame edge within
// a few microseconds (SDL_Delay alone wakes up to a millisecond late, which is the unevenness this is meant to remove).
void wait_until(std::uint64_t target) {
    const std::uint64_t frequency = SDL_GetPerformanceFrequency();
    for (;;) {
        const std::uint64_t now = SDL_GetPerformanceCounter();
        if (now >= target) return;
        const double left_ms = static_cast<double>(target - now) * 1000.0 / static_cast<double>(frequency);
        if (left_ms > 2.0) SDL_Delay(static_cast<Uint32>(left_ms - 1.5));
        else std::this_thread::yield();
    }
}

void pace() {
    achievements::frame();
    {   // v0.10.65: the rain in the air needs the picture's focal lengths (game pixels a unit of slope)
        const int fov = g_keys.field_of_view > 0 ? g_keys.field_of_view : keymap::game_field_of_view(ps2::g_options.widescreen);
        const float across = 320.0f / std::tan(static_cast<float>(fov) * 0.5f * 0.01745329f);
        lens_rain::set_air(g_keys.rain_look != 0 && !g_keys.low_res, across, across * (ps2::g_options.widescreen ? 448.0f / 360.0f : 448.0f / 480.0f));
    }
    {   // v0.10.65: the place's echo
        static std::string floor;
        static std::uint32_t entry_was = 0;
        const bool playing = ps2::ld32(0x48F488u) == 21u;
        if (const std::uint32_t entry = ps2::ld32(0x67C294u); entry != entry_was) entry_was = entry, floor = livemap::page_title(entry);
        surroundings::frame(ps2::g_options.pal ? 1.0f / 50.0f : 1.0f / 60.0f, g_keys.reverb == 2 && playing, floor, dynhud::driving());
    }
    lens_rain::frame(ps2::g_options.pal ? 1.0f / 50.0f : 1.0f / 60.0f);
    perf::frame();
    if (no_limit()) return;
    static bool stuck = false;  // the device took no sound for a second; the clock paces the game until it takes some again
    if (g_audio && !audio_paced() && !stuck) {
        g_pipe->frame(audio_seconds());
        const double started = audio_seconds();
        const double frequency = static_cast<double>(SDL_GetPerformanceFrequency());
        const double steer = std::clamp((g_pipe->queued_ms() - kSteerMs) / kSteerMs * 0.02, -0.01, 0.01);
        const auto period = static_cast<std::uint64_t>(frequency / (ps2::g_options.pal ? 50.0 : 60000.0 / 1001.0) * (1.0 + steer));
        const std::uint64_t now = SDL_GetPerformanceCounter();
        // more than two frames behind (a load, a hold): start counting again from now rather than rushing to catch up
        if (g_last && now < g_last + 2 * period) {
            g_last += period;
            wait_until(g_last);
        } else {
            g_last = now;
        }
        // a device that takes far less than the game makes (or none at all) must still hold the game: the old wait, as a ceiling
        const double hold = audio_seconds();
        while (g_pipe->queued_ms() > 3.0 * kSteerMs && audio_seconds() - hold < 1.0) SDL_Delay(1);
        const double waited = audio_seconds() - started;
        g_pipe->note_wait(waited);
        note_audio();
        if (audio_seconds() - hold >= 1.0) {
            std::fprintf(stderr, "[audio] the sound device took no sound for a second (unplugged?); the clock paces the game until it does\n");
            stuck = true;
        }
        return;
    }
    if (g_audio && !(stuck && g_pipe->full())) {
        // The audio device clock paces emulation: wait while more than ~80 ms of sound is waiting. The pipe times the game between
        // the frames (how much it slows down decides how much the sound is stretched) and does not count this wait as slowness.
        g_pipe->frame(audio_seconds());
        const double started = audio_seconds();
        while (g_pipe->full() && audio_seconds() - started < 1.0) SDL_Delay(1);  // at most a second: a stopped device must not hold the game
        const double waited = audio_seconds() - started;
        g_pipe->note_wait(waited);
        note_audio();
        if (!stuck && waited >= 1.0) std::fprintf(stderr, "[audio] the sound device took no sound for a second (unplugged?); the clock paces the game until it does\n");
        stuck = waited >= 1.0;
        return;
    }
    const std::uint64_t frequency = SDL_GetPerformanceFrequency();
    const std::uint64_t period = ps2::g_options.pal ? frequency / 50 : frequency * 1001 / 60000;  // NTSC fields are 59.94 a second (system.cpp, frame_cycles)
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (g_last && now - g_last < period) {
        SDL_Delay(static_cast<Uint32>((period - (now - g_last)) * 1000 / frequency));
        g_last += period;
    } else {
        g_last = now;
    }
}

double process_cpu_seconds() {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    const auto ticks = [](const FILETIME &t) { return static_cast<double>((static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime); };
    return (ticks(kernel) + ticks(user)) / 1e7;
#else
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return static_cast<double>(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) + static_cast<double>(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
#endif
}

double resident_mb() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters);
    return static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0);
#elif defined(__APPLE__)
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS) return 0.0;
    return static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
#else
    long pages = 0, resident = 0;
    if (std::FILE *f = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(f, "%ld %ld", &pages, &resident) != 2) resident = 0;
        std::fclose(f);
    }
    return static_cast<double>(resident) * static_cast<double>(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
#endif
}

// v0.10.25: what the emulation thread waited for in the last second, per picture shown: the VU1 thread (as a whole, then by why: the
// VU1 register CMSAR1, a DMA into the VU window, the EE touching VU1 memory) and the window thread (two pictures already waiting)
std::string emulation_waits_text(std::uint64_t frames) {
    static ps2::EmulationWaits before;
    const ps2::EmulationWaits now = ps2::emulation_waits();
    const double f = static_cast<double>(std::max<std::uint64_t>(frames, 1));
    double vu = 0.0;
    std::uint64_t vu_n = 0;
    for (int i = 0; i < 4; ++i) vu += now.vu_ms[i] - before.vu_ms[i], vu_n += now.vu_times[i] - before.vu_times[i];
    char text[200];
    std::snprintf(text, sizeof text, "waited a picture: VU1 %.2f ms (%.1f times: reg %.2f, dma %.2f, memory %.2f ms), window %.2f ms",
                  vu / f, static_cast<double>(vu_n) / f, (now.vu_ms[1] - before.vu_ms[1]) / f, (now.vu_ms[2] - before.vu_ms[2]) / f,
                  (now.vu_ms[3] - before.vu_ms[3]) / f, (now.window_ms - before.window_ms) / f);
    before = now;
    return text;
}

// v0.10.64: the drawing thread's time a picture in the calls that hand its work to the graphics library (card_wait.hpp)
std::string g_loads_now, g_waits_now;   // the last second's (show_speed)
std::string hand_over_text(std::uint64_t frames) {
    static std::uint64_t before[ps2::card_wait::kStages] = {};
    std::string out = "drawing thread, a picture:";
    for (int i = 0; i < ps2::card_wait::kStages; ++i) {
        const std::uint64_t ns = ps2::card_wait::stage_ns(i).load(std::memory_order_relaxed);
        char part[80];
        std::snprintf(part, sizeof part, "%s %s %.2f ms", i ? "," : "", ps2::card_wait::stage_name(i), static_cast<double>(ns - before[i]) / 1e6 / static_cast<double>(std::max<std::uint64_t>(frames, 1)));
        before[i] = ns, out += part;
    }
    return out;
}

// rawdanger-recomp v0.10.40: the AUTO resolution follows the graphics card. AUTO starts at the screen's own (its height / 448); when the
// game runs slower than the TV's rate for 2 s while the drawing thread waits for the card (the card is the limit, not the processor),
// one step lower; after 12 s at full rate with the card mostly idle, one step back up, never above the screen's. A step up that was slow
// again within 15 s holds the lower one for 2 minutes (no going back and forth). The fixed resolutions (2x, 3x...) stay as chosen.
// PS2_DYNAMIC_SCALE=0 keeps AUTO fixed.
void dynamic_scale(double fps, double full, double wait_share) {
    static const bool off = ps2::os::env("PS2_DYNAMIC_SCALE") == "0";
    if (off) return;
    static int slow = 0, fast = 0;
    static Uint32 last_up = 0, hold_until = 0;
    const int now_scale = static_cast<int>(ps2::internal_scale());
    int top = 2;
    SDL_DisplayMode mode;
    if (SDL_GetDesktopDisplayMode(0, &mode) == 0 && mode.h > 0) top = std::clamp((mode.h + 447) / 448, 1, 6);
    top = std::min(top, static_cast<int>(ps2::max_internal_scale()));
    const Uint32 t = SDL_GetTicks();
    if (fps < full * 0.92 && wait_share > 0.25) {
        fast = 0;
        if (++slow >= 2 && now_scale > 2) {
            if (last_up && t - last_up < 15000) hold_until = t + 120000;
            ps2::set_internal_scale(static_cast<unsigned>(now_scale - 1));
            std::fprintf(stderr, "[video] auto resolution: %dx -> %dx (%.1f frames a second, the card the limit)\n", now_scale, now_scale - 1, fps);
            slow = 0, last_up = 0;
        }
    } else if (fps > full * 0.985 && wait_share < 0.10) {
        slow = 0;
        if (++fast >= 12 && now_scale < top && static_cast<Sint32>(t - hold_until) >= 0) {
            ps2::set_internal_scale(static_cast<unsigned>(now_scale + 1));
            std::fprintf(stderr, "[video] auto resolution: %dx -> %dx (the card has room)\n", now_scale, now_scale + 1);
            fast = 0, last_up = t;
        }
    } else slow = fast = 0;
}

// Once a second: is the classic renderer too slow for the chosen resolution? Then a line over the picture says so (slow motion looks like
// a bug), once per resolution. PS2_SLOW_HINT=0 turns it off.
void watch_slow(double seconds, double frames, double card_wait) {
    if (g_gpu_present && !g_other_renderer && g_scale_now == keymap::kScaleAuto && seconds > 0.0 && !no_limit() && !g_menu.is_open() &&
        !(SDL_GetWindowFlags(g_window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)))
        dynamic_scale(frames / seconds, ps2::g_options.pal ? 50.0 : 60000.0 / 1001.0, card_wait / seconds);
    static const bool off = ps2::os::env("PS2_SLOW_HINT") == "0";
    if (off || !g_gpu_present) return;
    slowhint::Sample s;
    s.seconds = seconds;
    s.frames = frames;
    s.full_rate = ps2::g_options.pal ? 50.0 : 60000.0 / 1001.0;
    s.card_wait = card_wait;
    s.scale = g_scale_now;
    s.classic = !g_other_renderer;
    s.may_show = !no_limit() && !g_menu.is_open() && !(SDL_GetWindowFlags(g_window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN));
    SDL_DisplayMode mode;
    if (const int display = SDL_GetWindowDisplayIndex(g_window); display >= 0 && SDL_GetCurrentDisplayMode(display, &mode) == 0) s.screen_hz = mode.refresh_rate;
    static const bool log = std::getenv("PS2_PRESENT_LOG") != nullptr;
    if (log) std::fprintf(stderr, "[waits] %.1f frames/s at %dx; the drawing thread waited for the graphics card %.0f%% of the time\n", frames / seconds, s.scale, card_wait / seconds * 100.0);
    if (!g_slow_watch.second(s)) return;
    std::fprintf(stderr, "[window] the classic renderer is slow at %dx: %.1f of %.1f frames a second, %.0f%% of the time waiting for the graphics card\n", s.scale,
                 frames / seconds, s.full_rate, card_wait / seconds * 100.0);
    g_slow_text = slowhint::text(s.scale, ps2::gs::offered_backend() != nullptr);
}

// v0.10.43 (asked: "a watchdog that reads memory, and if performance is bad it can RE after"): Settings > Debug "Slow watchdog"
// (keys.ini slow_watch, on by default). Once a second, in the game itself (its game scene, no menu, 20 s after a start or a state
// load), it reads how many console frames ran (full speed 59.94) and how many steps the game made against the steps it waits for
// (20, 30 or 60 a second: the vblanks a step it keeps), with the window's frame rate, the CPU and GPU, the threads' loads, the
// culling's counts and the shapes drawn. Four slow seconds in a row (under 90 % on either) write a report into reports\
// <time>_f<frame>_slow: the machine's state there (to load and reverse engineer the place later), the memory card, the picture, the
// log, slow.txt (the last 20 seconds of those numbers, the map from the game's own table, the scene, the camera, the player, the
// settings) and profile.txt (Windows: the emulation thread sampled for 5 s, its busiest functions; the recompiled game's are
// named by their address). At most three a run, three minutes apart.
std::deque<std::string> g_slow_history;
void slow_watchdog(double window_fps, const std::string &cpu_gpu) {
    static std::uint64_t frames_before = 0, steps_before = 0, prims_before = 0;
    static Uint32 last_at = 0, settle_until = 0, last_report = 0;
    static int slow_run = 0, reports = 0;
    static std::uint64_t last_frame_seen = 0;
    const Uint32 now = SDL_GetTicks();
    const std::uint64_t frame = ps2::frame_count(), steps = ps2::hero_steps(), prims = ps2::primitives_drawn();
    const double secs = last_at ? static_cast<double>(now - last_at) / 1000.0 : 0.0;
    const bool jumped = frame < last_frame_seen || (last_frame_seen && frame - last_frame_seen > 400);   // (a state loaded)
    last_frame_seen = frame;
    if (!last_at || jumped) settle_until = now + 20000;
    const double vblanks = secs > 0.0 && frame >= frames_before ? static_cast<double>(frame - frames_before) / secs : 0.0;
    const double step_rate = secs > 0.0 && steps >= steps_before ? static_cast<double>(steps - steps_before) / secs : 0.0;
    const double drawn = secs > 0.0 && prims >= prims_before ? static_cast<double>(prims - prims_before) / std::max(1.0, vblanks * secs) : 0.0;
    frames_before = frame, steps_before = steps, prims_before = prims, last_at = now;
    std::uint32_t wait = 0;
    if (debug_steps().set) {
        const std::uint32_t g = ps2::ld32(debug_steps().pointer);
        if (g >= 0x100000u && g < 0x2000000u) wait = ps2::ld32(g + debug_steps().offset);
    }
    const double want_steps = wait > 0 && wait < 10 ? 60.0 / wait : 0.0;
    const DebugScenes &ds = debug_scenes();
    const bool in_game = !ds.set || !ds.from || ps2::ld32(ds.address - 4) == ds.from;
    if (g_menu.is_open() || !in_game || secs <= 0.0 || secs > 3.0) {   // (a menu, a title or a load, a stop of the window: not counted)
        slow_run = 0;
        if (g_menu.is_open()) settle_until = std::max<Uint32>(settle_until, now + 5000);
        return;
    }
    std::uint64_t tests_all = 0, hidden_all = 0;
    ps2::cull_counts(tests_all, hidden_all);
    static std::uint64_t tests_before = 0, hidden_before = 0;
    const std::uint64_t tests = tests_all >= tests_before ? tests_all - tests_before : 0, hidden = hidden_all >= hidden_before ? hidden_all - hidden_before : 0;
    tests_before = tests_all, hidden_before = hidden_all;
    char line[320];
    std::snprintf(line, sizeof line, "frame %llu: %.1f console frames/s, game steps %.1f of %.0f, window %.1f fps, CPU/GPU %s, %.0f shapes a frame, culling %llu box tests %llu out this second, threads %s",
                  static_cast<unsigned long long>(frame), vblanks, step_rate, want_steps, window_fps, cpu_gpu.c_str(), drawn,
                  static_cast<unsigned long long>(tests), static_cast<unsigned long long>(hidden), g_loads_now.substr(0, 140).c_str());
    g_slow_history.push_back(std::string(line) + "; " + g_waits_now);
    while (g_slow_history.size() > 20) g_slow_history.pop_front();
    if (!g_keys.slow_watch) return;
    // v0.10.57 (a report: "the game made 0 of its 60 steps", 57 console frames a second): no steps at all at full speed is the game
    // paused or waiting (its own pause, a load, a scene that holds the hero), not a slow moment
    const bool waiting = step_rate < 1.0 && vblanks >= 59.94 * 0.9;
    const bool slow = !waiting && (vblanks < 59.94 * 0.9 || (want_steps > 0.0 && step_rate < want_steps * 0.9));
    slow_run = slow ? slow_run + 1 : 0;
    if (slow_run < 4 || static_cast<Sint32>(now - settle_until) < 0 || (last_report && now - last_report < 180000) || reports >= 3) return;
    ++reports, last_report = now, slow_run = 0;
    char stamp[48];
    const std::time_t t = std::time(nullptr);
    std::strftime(stamp, sizeof stamp, "%Y-%m-%d_%H-%M-%S", std::localtime(&t));
    const std::string folder = std::string(stamp) + "_f" + std::to_string(frame) + "_slow";
    std::string note = "Slow moment noted by the watchdog (Settings > Debug > Slow watchdog)\n\n";
    note += std::string("Why: ") + (vblanks < 59.94 * 0.9 ? "the console ran slower than full speed (" + std::to_string(static_cast<int>(vblanks + 0.5)) + " of 60 frames a second)" : "") +
            (want_steps > 0.0 && step_rate < want_steps * 0.9 ? std::string(vblanks < 59.94 * 0.9 ? "; " : "") + "the game made " + std::to_string(static_cast<int>(step_rate + 0.5)) + " of its " +
                 std::to_string(static_cast<int>(want_steps + 0.5)) + " steps a second" : std::string()) + "\n";
    note += "Map: " + ps2::map_now() + "\n";
    if (debug_info().set) note += debug_info_text() + "\n";
    note += "Settings: scale " + std::to_string(g_scale_now) + "x, frame generation " + std::to_string(g_keys.frame_generation) + ", ambient occlusion " +
            std::to_string(g_keys.ambient_occlusion) + ", culling " + std::to_string(ps2::cull_mode()) + ", low resolution " + (g_keys.low_res ? "on" : "off") + "\n";
    note += "\nThe last seconds, one a line:\n";
    for (const std::string &l : g_slow_history) note += "  " + l + "\n";
    note += "\nreport.state is the machine at the slow moment: ps2run <program> --load-state report.state\n";
#ifdef PS2_PROFILE
    note += "gpu.txt: a few pictures timed pass by pass on the graphics card, with the sums at the end\n";
    note += "profile.txt: the emulation thread sampled for 5 seconds from here (where it is not there, sampling is not built for this system)\n";
#endif
    std::error_code ec;
    const std::filesystem::path dir = ps2::os::path(ps2::reports_path()) / ps2::os::path(folder);
    std::filesystem::create_directories(dir, ec);
    if (!ps2::request_report(folder, note)) return;
#ifdef PS2_PROFILE
    ps2::gpu_profile(ps2::os::utf8(dir / "gpu.txt"));   // v0.10.70
    profile_burst(ps2::os::utf8(dir / "profile.txt"), 5.0);
#endif
    std::fprintf(stderr, "[watchdog] slow: %s\n", line);
}

void show_speed() {
    static std::uint64_t start = 0, frames = 0;
    static double cpu_start = 0.0, gpu_start = 0.0, card_start = 0.0;
    const std::uint64_t now = SDL_GetPerformanceCounter();
    // rawdanger-recomp (v0.10.29): upstream followed ps2::video_scale() here and wrote it into keys.ini, but that number was only
    // set when the graphics started, so every change made in the menu was undone at the next second (and saved as the old one):
    // the resolution looked stuck at the keys.ini value. The menu owns the setting; the scale it asks for is in g_scale_now, and
    // supersampling or "auto" are not numbers to write back.
    if (!start) {
        start = now;
        cpu_start = process_cpu_seconds();
        gpu_start = ps2::gpu_busy_ms();
        card_start = ps2::card_wait::total_seconds();
    }
    ++frames;
    const double seconds = static_cast<double>(now - start) / static_cast<double>(SDL_GetPerformanceFrequency());
    if (seconds < 1.0) return;
    const double cpu = process_cpu_seconds(), gpu = ps2::gpu_busy_ms();
    // v0.10.64: each second's numbers are taken once, here: the slow lines read them only now and then, and showed the waits of all the
    // seconds since the last such line as if they were one second's, and no threads at all (the watchdog had just asked)
    g_loads_now = ps2::os::thread_loads();
    g_waits_now = emulation_waits_text(frames) + "; " + hand_over_text(frames);
    char title[192];
    const double queued = queued_ms();
    char stretched[40] = "";  // "audio 62 ms" is the game's sound waiting; when it is played slower, by how much
    if (g_pipe && g_pipe->tempo() < 0.995) std::snprintf(stretched, sizeof stretched, ", stretched x%.1f", 1.0 / g_pipe->tempo());
    std::snprintf(title, sizeof title, "ps2-native-recomp  %.1f fps  CPU %.0f%%  GPU %.0f%%  RAM %.0f MB  audio %.0f ms%s", static_cast<double>(frames) / seconds,
                  (cpu - cpu_start) / seconds * 100.0, (gpu - gpu_start) / (seconds * 10.0), resident_mb(), queued, stretched);
    g_speed_title = title;
    refresh_title();
    steady_speed_step(static_cast<double>(frames) / seconds, (gpu - gpu_start) / (seconds * 10.0));   // v0.10.65
    {   // v0.10.43: the slow watchdog
        char cg[48];
        std::snprintf(cg, sizeof cg, "%.0f %% / %.0f %%", (cpu - cpu_start) / seconds * 100.0, (gpu - gpu_start) / (seconds * 10.0));
        slow_watchdog(static_cast<double>(frames) / seconds, cg);
    }
    if (g_stats_on) {
        char a[64], b[64], c[64];
        std::snprintf(a, sizeof a, "%.1f", static_cast<double>(frames) / seconds);
        std::snprintf(b, sizeof b, "%.0f %% / %.0f %%", (cpu - cpu_start) / seconds * 100.0, (gpu - gpu_start) / (seconds * 10.0));
        std::snprintf(c, sizeof c, "%.0f MB, audio %.0f ms", resident_mb(), queued);
        g_stats_rows = {{"FPS", a}, {"CPU / GPU", b}, {"Memory", c}};
        if (ps2::paced_presents()) {   // v0.10.7: the pictures shown (made by frame generation) and the game's
            static std::uint64_t made0 = 0, taken0 = 0;
            static double at0 = 0.0;
            std::uint64_t made = 0, taken = 0;
            ps2::paced_counts(made, taken);
            const double at = static_cast<double>(SDL_GetPerformanceCounter()) / static_cast<double>(SDL_GetPerformanceFrequency());
            if (at0 > 0.0 && at > at0) {
                char d[64];
                std::snprintf(d, sizeof d, "%.0f shown, %.0f from the game", static_cast<double>(made - made0) / (at - at0), static_cast<double>(taken - taken0) / (at - at0));
                g_stats_rows.push_back({"Pictures a second", d});
                // v0.10.9: FPS is what the screen gets: above 60 the pictures frame generation shows, not the game's 60 refreshes
                std::snprintf(a, sizeof a, "%.1f (frame generation)", static_cast<double>(made - made0) / (at - at0));
                g_stats_rows[0].second = a;
            }
            made0 = made, taken0 = taken, at0 = at;
        }
        if (debug_info().set) {
            const DebugInfo &d = debug_info();
            const std::uint32_t cam = ps2::ld32(d.camera);
            g_stats_rows.push_back({"Scene", std::to_string(ps2::ld32(d.scene)) + (cam >= 0x100000u && cam < 0x2000000u ? ", camera mode " + std::to_string(ps2::ld32(cam + d.mode)) : "")});
        }
        if (const float wet = ps2::hero_wetness(); wet >= 0.0f) g_stats_rows.push_back({"Clothes wet", std::to_string(static_cast<int>(wet * 100.0f + 0.5f)) + " %"});
        static const char *const kViews[] = {"the game's", "AO alone", "depth", "capsules"};
        g_stats_rows.push_back({"Picture", kViews[std::clamp(ps2::debug_view(), 0, 3)]});
        // v0.10.3: the game's steps a second as measured (the hero's, once a step) and the vblanks a step the game waits for
        // (20 steps: 3, 30: 2, 60: 1). Also written to the log while the stats show, for reports on the frame-rate builds.
        {
            static std::uint64_t steps_before = 0;
            const std::uint64_t steps = ps2::hero_steps();
            const double rate = steps_before && steps >= steps_before ? static_cast<double>(steps - steps_before) / seconds : 0.0;
            steps_before = steps;
            std::uint32_t wait = 0;
            if (debug_steps().set) {
                const std::uint32_t g = ps2::ld32(debug_steps().pointer);
                if (g >= 0x100000u && g < 0x2000000u) wait = ps2::ld32(g + debug_steps().offset);
            }
            char st[96];
            if (wait > 0 && wait < 10) std::snprintf(st, sizeof st, "%.1f a second (%u vblank%s a step = %u)", rate, wait, wait == 1 ? "" : "s", 60u / wait);
            else std::snprintf(st, sizeof st, "%.1f a second", rate);
            g_stats_rows.push_back({"Game steps", st});
            std::fprintf(stderr, "[steps] frame %llu: %.1f fps, game steps %.1f a second, vblanks a step %u%s, CPU %s\n",
                         static_cast<unsigned long long>(ps2::frame_count()), static_cast<double>(frames) / seconds, rate, wait,
                         g_force_vblanks > 0 ? " (forced: Settings > Debug)" : "", b);
        }
        g_stats_rows.push_back({"Frame", std::to_string(ps2::frame_count())});
        // v0.10.22: each thread's share of a core (the one near 100 % is what holds the frame rate back)
        const std::string &loads = g_loads_now;
        if (!loads.empty()) {
            std::string shown = loads;
            if (shown.size() > 60) shown = shown.substr(0, shown.rfind(',', 60));
            g_stats_rows.push_back({"Threads", shown});
            const std::string &waits = g_waits_now;
            g_stats_rows.push_back({"Waits", waits.substr(waits.find(':') + 2, 60)});
            std::fprintf(stderr, "[threads] frame %llu: %s; %s\n", static_cast<unsigned long long>(ps2::frame_count()), loads.c_str(), waits.c_str());
        }
        menu_paint(true);
    } else if (static const bool log = std::getenv("PS2_THREADS_LOG") != nullptr; log || ps2::report_recording()) {   // (and in F9's log)
        const std::string &loads = g_loads_now;
        if (!loads.empty())
            std::fprintf(stderr, "[threads] frame %llu: %.1f fps, %s; %s\n", static_cast<unsigned long long>(ps2::frame_count()), static_cast<double>(frames) / seconds, loads.c_str(),
                         g_waits_now.c_str());
    } else if (static_cast<double>(frames) / seconds < 54.0 && frames >= 10 && !g_menu.is_open() && !no_limit() && ps2::frame_count() > 600) {
        // v0.10.35: a slow second while playing is written down (at most one line in 5 s, 200 in all): what each thread did, what the
        // game waited for, how busy the graphics card was and how long the drawing thread waited for it. Until now these lines came
        // only while F9 recorded, and a recording slows the game itself, so the reports had nothing about a slow game without one.
        static std::uint64_t told_at = 0;
        static int told = 0;
        const std::uint64_t f = ps2::frame_count();
        if (told < 200 && f > told_at + 300) {
            told_at = f, ++told;
            const std::string &loads = g_loads_now;
            std::fprintf(stderr, "[slow] frame %llu: %.1f fps at %dx, graphics card busy %.0f%%, the drawing thread waited for it %.0f%%, CPU %.0f%%; %s; %s\n",
                         static_cast<unsigned long long>(f), static_cast<double>(frames) / seconds, g_scale_now, (gpu - gpu_start) / (seconds * 10.0),
                         (ps2::card_wait::total_seconds() - card_start) / seconds * 100.0, (cpu - cpu_start) / seconds * 100.0, loads.c_str(), g_waits_now.c_str());
        }
    }
    const double card = ps2::card_wait::total_seconds();
    watch_slow(seconds, static_cast<double>(frames), card - card_start);
    card_start = card;
    start = now;
    frames = 0;
    cpu_start = cpu;
    gpu_start = gpu;
}

// PS2_PRESENT_LOG=1: once a second, how long the emulation thread waited per frame for the window thread (post_present: the
// window thread is two pictures behind) and for the sound (pace), and how the window thread's time was spent (docs/speed.md).
struct WaitLog {
    using Clock = std::chrono::steady_clock;
    bool on = std::getenv("PS2_PRESENT_LOG") != nullptr;
    Clock::time_point since = Clock::now();
    double post = 0, sound = 0, seen_working = 0, seen_idle = 0;
    std::atomic<double> working{0}, idle{0};  // written by the window thread, read by the emulation thread
    std::uint32_t frames = 0;
    static double ms(Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); }
    void emulation_frame() {
        if (++frames < 60) return;
        const double seconds = std::chrono::duration<double>(Clock::now() - since).count();
        std::fprintf(stderr, "[waits] %.1f frames/s; emulation thread per frame: waiting for the window thread %.2f ms, for the sound %.2f ms; window thread per second: rendering %.0f ms, no work %.0f ms\n",
                     frames / seconds, post / frames, sound / frames, (working.load() - seen_working) / seconds, (idle.load() - seen_idle) / seconds);
        since = Clock::now();
        post = sound = 0;
        seen_working = working.load();
        seen_idle = idle.load();
        frames = 0;
    }
};
WaitLog &waits() {  // made on first use, not when the program loads, so switches.txt can set PS2_PRESENT_LOG
    static WaitLog log;
    return log;
}

// PS2_FRAME_LOG=<file>: one line per emulated frame, to find what happens when a scene suddenly gets slow (docs/speed.md, the arena).
// Columns: frame number, milliseconds since the previous frame, CPU milliseconds all the threads used meanwhile, milliseconds the emulation
// thread waited for the window thread and for the sound, shapes drawn, vector programs run by the slow interpreter, sound queued (ms).
struct FrameLog {
    std::FILE *file = nullptr;
    std::uint64_t last_counter = 0, last_prims = 0, last_interpreted = 0;
    double last_cpu = 0;
    FrameLog() {
        const std::string path = ps2::os::env("PS2_FRAME_LOG");
        if (!path.empty()) {
            file = ps2::os::open(path, "w");
            if (file) std::fprintf(file, "frame wall_ms cpu_ms wait_window_ms wait_sound_ms shapes interpreted audio_ms\n");
        }
    }
    void frame(double wait_window_ms, double wait_sound_ms, double queued_ms) {
        const std::uint64_t now = SDL_GetPerformanceCounter();
        const double cpu = process_cpu_seconds();
        const std::uint64_t prims = ps2::primitives_drawn(), interpreted = ps2::vu1_interpreted_calls();
        if (last_counter)
            std::fprintf(file, "%llu %.2f %.2f %.2f %.2f %llu %llu %.0f\n", static_cast<unsigned long long>(ps2::frames_run()),
                         static_cast<double>(now - last_counter) * 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency()), (cpu - last_cpu) * 1000.0,
                         wait_window_ms, wait_sound_ms, static_cast<unsigned long long>(prims - last_prims), static_cast<unsigned long long>(interpreted - last_interpreted), queued_ms);
        last_counter = now;
        last_cpu = cpu;
        last_prims = prims;
        last_interpreted = interpreted;
        if (ps2::frames_run() % 60 == 0) std::fflush(file);
    }
};
FrameLog &frame_log() {  // made on first use, so switches.txt can set PS2_FRAME_LOG
    static FrameLog log;
    return log;
}

void on_vblank() {
    show_speed();
    if (!ps2::g_options.before_latch) poll();
    present();
    pace();
    if (frame_log().file) frame_log().frame(0.0, 0.0, queued_ms());
    if (g_menu.is_open() && g_menu_hold.load()) {  // the quick menu: this thread is the window's too, so it answers the window while the game waits
        const double since = audio_seconds();
        while (g_menu.is_open() && g_menu_hold.load()) {
            poll();
            SDL_Delay(10);
        }
        if (g_pipe) g_pipe->note_wait(audio_seconds() - since);  // the wait is no slowness of the game: no stretched sound after it
        g_last = 0;
    }
}

// The quick menu with threads: the emulation thread waits here, at the end of its frame, until the menu closes.
void hold_for_menu() {
    if (!g_menu_hold.load(std::memory_order_acquire)) return;
    const double since = audio_seconds();
    while (g_menu_hold.load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    if (g_pipe) g_pipe->note_wait(audio_seconds() - since);  // the wait is no slowness of the game: no stretched sound after it
    g_last = 0;
}

// PS2_AUDIO_DUMP=<file.wav>: the sound exactly as the stretcher hands it to the sound device (no silence where it ran short),
// PS2_AUDIO_HEARD=<file.wav>: what the speaker got, silence included. 48000 Hz 16-bit stereo. The header is brought up to date
// about once a second, so a run that is killed keeps a file that plays up to there.
class WavOut {
public:
    ~WavOut() { close(); }
    bool open(const std::string &path) {
        file_ = ps2::os::open(path, "wb");
        if (!file_) std::fprintf(stderr, "[audio] cannot write %s\n", path.c_str());
        path_ = path;
        if (file_) header();
        return file_ != nullptr;
    }
    void write(const std::int16_t *samples, std::size_t frames) {
        if (!file_ || frames_ + frames > (0xFFFFFFFFull - 36) / 4) return;
        std::fwrite(samples, 4, frames, file_);
        frames_ += frames;
        if (frames_ - synced_ >= 48000) header();
    }
    void close() {
        if (!file_) return;
        header();
        std::fclose(file_);
        file_ = nullptr;
        std::fprintf(stderr, "[audio] wrote %llu samples (%.2f s) to %s\n", static_cast<unsigned long long>(frames_), static_cast<double>(frames_) / 48000.0, path_.c_str());
    }

private:
    void header() {
        const std::uint32_t bytes = static_cast<std::uint32_t>(frames_ * 4);
        const std::uint32_t words[] = {0x46464952u, 36 + bytes, 0x45564157u, 0x20746D66u, 16, 0x00020001u, 48000, 48000 * 4, 0x00100004u, 0x61746164u, bytes};
        std::fseek(file_, 0, SEEK_SET);
        std::fwrite(words, 4, sizeof words / 4, file_);
        std::fseek(file_, 0, SEEK_END);
        std::fflush(file_);
        synced_ = frames_;
    }
    std::FILE *file_ = nullptr;
    std::string path_;
    std::uint64_t frames_ = 0, synced_ = 0;
};

WavOut g_dump, g_heard;

// PS2_AUDIO_PUSHLOG=<file>: when the sound chip pushed its sound and when each video frame ended (time in seconds, kind and size, waiting
// ms, frame), written at the end. tests/stretch_test.cpp replay <file> runs the sound pipe on the real timing (docs/sound.md).
struct PushLog {
    struct Row {
        double time;
        int kind, frames;
        float waiting;
        unsigned frame;
    };
    std::vector<Row> rows;
    std::string path = ps2::os::env("PS2_AUDIO_PUSHLOG");
    void add(int kind, int frames, double now) {
        if (!path.empty()) rows.push_back({now, kind, frames, static_cast<float>(queued_ms()), static_cast<unsigned>(ps2::frames_run())});
    }
    void write() {
        if (path.empty()) return;
        if (std::FILE *f = ps2::os::open(path, "w")) {
            for (const Row &r : rows) std::fprintf(f, "%.6f %d %.1f %u\n", r.time, r.kind * 100000 + r.frames, static_cast<double>(r.waiting), r.frame);
            std::fclose(f);
        }
        path.clear();
    }
};
PushLog &pushlog() {  // made on first use, so switches.txt can set PS2_AUDIO_PUSHLOG
    static PushLog log;
    return log;
}

struct Tone {
    int hz, ms;
};
constexpr Tone kBeepSaved[] = {{1047, 90}};
constexpr Tone kBeepLoaded[] = {{784, 80}, {0, 40}, {1047, 80}};
constexpr Tone kBeepReport[] = {{1047, 70}, {0, 40}, {784, 70}, {0, 40}, {523, 110}};
constexpr Tone kBeepTrouble[] = {{196, 300}};
constexpr Tone kBeepVolume[] = {{0, 15}, {660, 150}};  // (first the volume's own ramp, so that the tone begins as loud as it stays)
bool g_beep_running = false;

// Adds the tone that was asked for to the game's sound (48000 Hz stereo), in place. Runs on the sound device's thread.
void mix_beep(std::int16_t *samples, std::size_t frames) {
    static const Tone *seq = nullptr;
    static std::size_t count = 0, index = 0;
    static int left = 0, total = 0;
    static double phase = 0.0;
    const int kind = g_beep_request.exchange(0);
    if (kind == kBeepVolumeKind && seq == kBeepVolume) {
        // the volume again while its tone still sounds (a held key, the bar dragged): the tone goes on at the loudness its own ramp has now
        if (const int position = total - left; seq[index].hz && position > 240) left = total - std::min(240, left);
    } else if (kind) {
        seq = kind == kBeepVolumeKind ? kBeepVolume : kind == 1 ? kBeepSaved : kind == 2 ? kBeepLoaded : kind == 3 ? kBeepReport : kBeepTrouble;
        count = kind == kBeepVolumeKind ? std::size(kBeepVolume) : kind == 1 ? std::size(kBeepSaved) : kind == 2 ? std::size(kBeepLoaded) : kind == 3 ? std::size(kBeepReport) : std::size(kBeepTrouble);
        index = 0;
        total = left = seq[0].ms * 48;
        phase = 0.0;
    }
    g_beep_running = seq != nullptr;
    for (std::size_t i = 0; seq && i < frames; ++i) {
        while (left == 0) {
            if (++index >= count) {
                seq = nullptr;
                g_beep_running = false;
                return;
            }
            total = left = seq[index].ms * 48;
            phase = 0.0;
        }
        const int position = total - left--;
        if (!seq[index].hz) continue;
        const double ramp = std::min({1.0, position / 240.0, left / 240.0});  // 5 ms in and out, so the tone does not click
        const int v = static_cast<int>(std::sin(phase) * ramp * 3500.0);
        phase += 2.0 * 3.14159265358979 * seq[index].hz / 48000.0;
        for (int ch = 0; ch < 2; ++ch) samples[i * 2 + ch] = static_cast<std::int16_t>(std::clamp(samples[i * 2 + ch] + v, -32768, 32767));
    }
}

// The sound chip's batches of 32 frames arrive here on the emulation thread.
void queue_audio(const std::int16_t *samples, std::size_t frames) {
    const double now = audio_seconds();
    pushlog().add(0, static_cast<int>(frames), now);
    g_pipe->push(samples, frames, now);
}

// The tone, then the player's volume on both: what comes out of here is what the device gets.
void finish_block(std::int16_t *samples, std::size_t frames) {
    mix_beep(samples, frames);
    g_gain.apply(samples, frames);
}

// The sound device asks for its next block (its own thread): the pipe hands over the game's sound, stretched when the game is slow,
// and the tone for F5, F8 and F9 is mixed on top, and the player's volume comes last.
void audio_callback(void *, Uint8 *stream, int length) {
    static thread_local bool named = false;  // the sound device's own thread
    if (!named) {
        named = true;
        ps2::crash::enter_thread(ps2::crash::Thread::Sound);
    }
    ps2::crash::test_poll(ps2::crash::Thread::Sound);
    g_pipe->render(reinterpret_cast<std::int16_t *>(stream), static_cast<std::size_t>(length) / 4, audio_seconds(), finish_block);
    text_voice::mix(reinterpret_cast<std::int16_t *>(stream), static_cast<std::size_t>(length) / 4);   // v0.10.27: unvoiced lines' dub
    space_sound::process(reinterpret_cast<std::int16_t *>(stream), static_cast<std::size_t>(length) / 4);   // v0.10.35: 3D sound
    // rawdanger-recomp: the master volume (keys.ini, the menu's Graphics and sound page); a curve, so each step sounds alike
    const int volume = g_master_volume.load(std::memory_order_relaxed);
    if (volume < 100) {
        const int gain = volume * volume * 256 / 10000;  // 0 ... 256
        std::int16_t *samples = reinterpret_cast<std::int16_t *>(stream);
        for (int i = 0; i < length / 2; ++i) samples[i] = static_cast<std::int16_t>(samples[i] * gain / 256);
    }
}

void write_audio_dumps() {
    static std::vector<std::int16_t> chunk;
    if (g_pipe->device_tap.on) {
        chunk.clear();
        g_pipe->device_tap.take(chunk);
        g_dump.write(chunk.data(), chunk.size() / 2);
    }
    if (g_pipe->heard_tap.on) {
        chunk.clear();
        g_pipe->heard_tap.take(chunk);
        g_heard.write(chunk.data(), chunk.size() / 2);
    }
}

// once per video frame (from pace): the dump files, and a line when the sound had to stop for lack of sound
void note_audio() {
    static std::uint64_t seen = 0, last_report = 0;
    write_audio_dumps();
    pushlog().add(1, 0, audio_seconds());
    const std::uint64_t dry = g_pipe->stats().dry;
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (dry > seen && (!last_report || now - last_report > 5 * SDL_GetPerformanceFrequency())) {
        std::fprintf(stderr, "[audio] the sound ran dry at frame %llu (%llu times so far): the game runs slower than real time%s\n", static_cast<unsigned long long>(ps2::frames_run()),
                     static_cast<unsigned long long>(dry), g_pipe->stretch() ? " than the sound can be stretched to" : "");
        last_report = now;
    }
    seen = dry;
}

// at the end of a window run: how much sound the game made, how it was played, and how much silence there was
void finish_audio() {
    {
        std::string extra = std::string("picture ") + (ps2::g_options.widescreen ? "16:9" : "4:3");
        if (g_pipe) extra += ", the sound ran dry " + std::to_string(g_pipe->stats().dry) + " times";
        perf::write(extra);
    }
    ps2host::mic_stop();
    if (g_sound_played && g_pipe) {
        if (const SDL_AudioDeviceID id = g_audio.exchange(0)) SDL_CloseAudioDevice(id);  // the device thread stops here
        write_audio_dumps();
        const ps2sound::PipeStats s = g_pipe->stats();
        const double wall = s.first >= 0.0 ? s.last - s.first : 0.0;
        std::fprintf(stderr, "[audio] the device got %.2f s of sound in %.2f s; the queue ran dry %llu times (about %.2f s of silence in between), %llu samples dropped\n",
                     static_cast<double>(s.pushed) / 48000.0, wall, static_cast<unsigned long long>(s.dry), static_cast<double>(s.silence) / 48000.0,
                     static_cast<unsigned long long>(s.dropped));
        if (g_pipe->stretch())
            std::fprintf(stderr, "[audio] stretching: %.2f s of game sound played as %.2f s, %.2f s of that stretched (slowest tempo x%.2f; %.2f s at the limit of x%.1f, where it runs dry like without stretching)\n",
                         s.consumed / 48000.0, static_cast<double>(s.played) / 48000.0, static_cast<double>(s.stretched) / 48000.0, 1.0 / s.slowest,
                         static_cast<double>(s.at_cap) / 48000.0, g_pipe->config().max_ratio);
        else
            std::fprintf(stderr, "[audio] stretching is off (PS2_AUDIO_STRETCH=0, or 'as it comes' in the quick menu)\n");
        pushlog().write();
        g_dump.close();
        g_heard.close();
    }
}

}

void poll_input() { poll(); }

// rawdanger-recomp: a picture-shape switch also gives a window of its own size the new shape (16:9 <-> 4:3 at the same height), so
// 4:3 is not a narrow picture between black bars; a full-screen or maximized window keeps its size (bars at the sides).
void fit_window_to_shape() {
    if (!g_window) return;
    const Uint32 flags = SDL_GetWindowFlags(g_window);
    if (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED)) return;
    int w = 0, h = 0;
    SDL_GetWindowSize(g_window, &w, &h);
    const int want = ps2::g_options.widescreen ? h * 16 / 9 : h * 4 / 3;
    if (h > 0 && want != w) {
        int x = 0, y = 0;
        SDL_GetWindowPosition(g_window, &x, &y);
        SDL_SetWindowSize(g_window, want, h);
        SDL_SetWindowPosition(g_window, x - (want - w) / 2, y);
    }
}

// Between open_window and run_window the runner loads what earlier runs compiled (the live vector programs and translated code windows,
// main.cpp). That can take long: on one player's PC a single library of the cache took 11 s to load (a virus scanner most likely) and the
// window took no message for about a minute. Windows marks such a window "not responding" after 5 s and ends the program when it is clicked
// (exit code CFFFFFFF, no crash line in the log). So the work runs on a helper thread (with the emulation's big stack)
// while this thread lets SDL take the window's messages. SDL_PumpEvents only queues the events: a close request waits in the queue for
// run_window, which handles it as usual.
void while_window_answers(const std::function<void()> &work) {
    std::atomic<bool> finished{false};
    ps2::host::BigStackThread helper([&] {
        work();
        finished.store(true);
    });
    while (!finished.load()) {
        SDL_PumpEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    helper.join();
}

bool open_window(bool fullscreen) {
    // rawdanger-recomp: the game's options first, so the window opens in the shape the player chose (recomp.ini)
    if (!recomp::loaded() && recomp::load(std::getenv("PS2_RECOMP_OPTIONS"))) recomp::apply_startup(), sync_jp_textures();
    const std::string script = ps2::os::env("PS2_PAD_SCRIPT"), pad_log = ps2::os::env("PS2_PAD_LOG"), no_beep = ps2::os::env("PS2_NO_BEEP");
    g_beep_on = no_beep.empty() || no_beep == "0";
    g_pad_log = !pad_log.empty() && pad_log != "0";
    if (!script.empty()) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    // button layouts for pads SDL does not know by itself: a gamecontrollerdb.txt next to ps2run (SDL_GAMECONTROLLERCONFIG_FILE
    // and SDL_GAMECONTROLLERCONFIG work too)
    if (char *base = SDL_GetBasePath()) {
        const std::string db = std::string(base) + "gamecontrollerdb.txt";
        SDL_free(base);
        if (SDL_RWops *file = SDL_RWFromFile(db.c_str(), "rb")) std::fprintf(stderr, "[pad] %d button layouts from %s\n", SDL_GameControllerAddMappingsFromRW(file, 1), db.c_str());
    }
    if (!script.empty()) load_pad_script(script);
    g_keys_path = ps2::os::env("PS2_KEYS");
    if (g_keys_path.empty()) g_keys_path = ps2::quick_folder("keys.ini");  // next to the memory card, like the quick saves
    if (const std::string word = ps2::os::env("PS2_LOOK"); !word.empty()) {
        for (int i = 0; i < keymap::kLookCount; ++i)
            if (word == keymap::look_word(i) || word == std::to_string(i)) g_look = i, g_look_forced = true;
        if (!g_look_forced) std::fprintf(stderr, "[video] PS2_LOOK=%s is not crisp, crisp_edges, soft, soft_edges, sharp, sharp_edges, fsr, fsr_edges or 0 to 7, ignored\n", word.c_str());
    }
    load_keys();
    // v0.10.57: Settings > Debug "From the next start": keys.ini debug_env's switches set to 1 (one set by hand is left as it is)
    for (std::size_t from = 0; from < g_keys.debug_env.size();) {
        const std::size_t comma = g_keys.debug_env.find(',', from);
        const std::string env = g_keys.debug_env.substr(from, comma == std::string::npos ? std::string::npos : comma - from);
        if (!env.empty() && ps2::os::env(env.c_str()).empty() && ps2::os::set_env(env.c_str(), "1")) std::fprintf(stderr, "[debug] %s=1 (keys.ini debug_env)\n", env.c_str());
        if (comma == std::string::npos) break;
        from = comma + 1;
    }
    // Widescreen: the 'widescreen' line of keys.ini (the quick menu writes it) wins over --widescreen, so the player's last choice stays.
    if (g_keys.widescreen >= 0 && ps2::g_options.widescreen_built) {
        std::fprintf(stderr, "[video] widescreen = %s in %s is ignored: this game's 16:9 patch is built in\n", g_keys.widescreen ? "on" : "off", g_keys_path.c_str());
    } else if (g_keys.widescreen >= 0) {
        ps2::g_options.widescreen = g_keys.widescreen != 0;
        std::fprintf(stderr, "[video] widescreen %s from %s\n", g_keys.widescreen ? "on" : "off", g_keys_path.c_str());
    }
    // The inner resolution: PS2_SCALE when it is set, else the 'scale' line of keys.ini (the quick menu writes it), else 1. It is read
    // when the graphics start (run_window, after this), so setting it here is in time.
    g_scale_locked = !ps2::os::env("PS2_SCALE").empty();
    if (!g_scale_locked && g_keys.smaa == 6) {
        // v0.10.13: supersampling (keys.ini smaa = ssaa): the inner resolution twice the screen's height, reduced by the window
        const int use = ssaa_scale();
        ps2::os::set_env("PS2_SCALE", std::to_string(use));
        std::fprintf(stderr, "[video] resolution %dx for supersampling (smaa = ssaa)\n", use);
    } else if (!g_scale_locked && g_keys.scale == keymap::kScaleAuto) {
        // auto: the inner resolution whose picture is at least as tall as the screen (so the window shows it reduced, never
        // enlarged: no filter is needed), at most 4x
        SDL_DisplayMode mode;
        int fit = 2;
        if (SDL_GetDesktopDisplayMode(0, &mode) == 0 && mode.h > 0) fit = std::clamp((mode.h + 447) / 448, 1, 6);
        ps2::os::set_env("PS2_SCALE", std::to_string(fit));
        std::fprintf(stderr, "[video] resolution auto: %dx for a %dx%d screen\n", fit, mode.w, mode.h);
    } else if (!g_scale_locked && g_keys.scale >= 1 && g_keys.scale <= 8) {
        ps2::os::set_env("PS2_SCALE", std::to_string(g_keys.scale));
        std::fprintf(stderr, "[video] resolution %dx from %s (scale = %d)\n", g_keys.scale, g_keys_path.c_str(), g_keys.scale);
    }
    if (!g_scale_locked && g_keys.low_res) {   // v0.10.42: Settings > Debug "Low resolution for quick tests"
        ps2::os::set_env("PS2_SCALE", "1");
        std::fprintf(stderr, "[video] resolution 1x: low_res = on in %s (Settings > Debug; the 'scale' line is kept)\n", g_keys_path.c_str());
    }
    // rawdanger-recomp (v0.10.5): frame generation (keys.ini frame_generation), unless PS2_FRAME_GEN is set
    if (ps2::os::env("PS2_FRAME_GEN").empty()) ps2::set_frame_generation(g_keys.low_res ? 0 : g_keys.frame_generation);
    else g_keys.frame_generation = ps2::frame_generation();
    // v0.10.7: the pictures a second (keys.ini fps_limit), unless PS2_FPS_LIMIT is set
    if (ps2::os::env("PS2_FPS_LIMIT").empty()) ps2::set_fps_limit(g_keys.fps_limit);
    else g_keys.fps_limit = ps2::fps_limit();
    // rawdanger-recomp (v0.10.4): the graphics API (keys.ini graphics_api), unless PS2_GPU_BACKEND is set. Vulkan or Direct3D 12 is
    // tried first and the other one when it cannot start. Auto: Windows' default (Direct3D 12, the faster painter on the PCs measured),
    // but Vulkan first when the resolution asked for is more than Direct3D 12 can hold (it binds 128 MB of one buffer: 4x at most).
    if (ps2::os::env("PS2_GPU_BACKEND").empty()) {
        const int want_scale = std::atoi(ps2::os::env("PS2_SCALE").c_str());
        const char *api = g_keys.graphics_api == 1 ? "vulkan-first" : g_keys.graphics_api == 2 ? "dx12-first" : want_scale > 4 ? "vulkan-first" : nullptr;
        if (api) {
            ps2::os::set_env("PS2_GPU_BACKEND", api);
            std::fprintf(stderr, "[video] graphics API: %s first (%s)\n", api[0] == 'v' ? "Vulkan" : "Direct3D 12",
                         g_keys.graphics_api ? "keys.ini graphics_api" : "auto: the resolution is above 4x");
        }
    }
    // The picture pace (ps2/pace.hpp): the 'pace' line of keys.ini, unless PS2_PACE is set. The runtime reads it at boot, after this.
    if (!g_keys.pace.empty() && ps2::os::env("PS2_PACE").empty()) {
        ps2::os::set_env("PS2_PACE", g_keys.pace);
        ps2::os::set_env("PS2_PACE_FROM", g_keys_path);
    }
    g_scale_now = std::clamp(std::atoi(ps2::os::env("PS2_SCALE").c_str()), 1, 8);
    g_scale_next = g_scale_locked ? g_scale_now : (g_keys.scale >= 1 ? g_keys.scale : g_scale_now);
    if (!g_scale_locked && g_keys.scale == keymap::kScaleAuto) g_scale_now = keymap::kScaleAuto;  // shown as "auto" while it is the choice
    // the 2D art filter the same way: PS2_SHARP_2D, else the 'sharp_2d' line of keys.ini, else sharp (gpu.cpp reads it at its start)
    g_sharp_locked = !ps2::os::env("PS2_SHARP_2D").empty();
    if (!g_sharp_locked && g_keys.sharp_2d >= 0) ps2::os::set_env("PS2_SHARP_2D", std::to_string(g_keys.sharp_2d));
    g_sharp_now = ps2::os::env("PS2_SHARP_2D").empty() ? 1 : std::clamp(std::atoi(ps2::os::env("PS2_SHARP_2D").c_str()), 0, 2);
    g_sharp_next = g_sharp_locked ? g_sharp_now : (g_keys.sharp_2d >= 0 ? g_keys.sharp_2d : g_sharp_now);
    Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0u);
#ifdef __APPLE__
    if (!std::getenv("PS2_SDL_RENDERER")) flags |= SDL_WINDOW_METAL;
#endif
    const bool hidden = ps2::os::env("PS2_WINDOW_HIDDEN") == "1";  // for tests while somebody works on the PC: the window is never shown
    if (hidden) flags |= SDL_WINDOW_HIDDEN;
    g_game_title = ps2::os::env("PS2_WINDOW_TITLE");
    const std::string initial_title = g_game_title.empty() ? g_speed_title : g_game_title + "   |   " + g_speed_title;
    // rawdanger-recomp: the size picked in F1 -> Settings -> Display (keys.ini window_size), else 960 x 720 / 1280 x 720
    const int start_w = g_keys.window_w > 0 ? g_keys.window_w : ps2::g_options.widescreen ? 1280 : 960, start_h = g_keys.window_h > 0 ? g_keys.window_h : 720;
    g_window = SDL_CreateWindow(initial_title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, start_w, start_h, flags);
    if (!g_window) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    set_window_icon();
    if (!hidden) {
        SDL_ShowWindow(g_window);
        SDL_RaiseWindow(g_window);
    }
#ifdef _WIN32
    SDL_SysWMinfo wm_info;
    SDL_VERSION(&wm_info.version);
    if (!hidden && SDL_GetWindowWMInfo(g_window, &wm_info) && wm_info.subsystem == SDL_SYSWM_WINDOWS) {
        ShowWindow(static_cast<HWND>(wm_info.info.win.window), SW_SHOWNORMAL);
        SetForegroundWindow(static_cast<HWND>(wm_info.info.win.window));
    }
#endif
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    // PS2_AUDIO_STRETCH=0 plays the sound as it comes (silence where it runs short); PS2_AUDIO_STRETCH_MAX=<ratio> changes the limit.
    // Without the first of them the 'sound_when_slow' line of keys.ini counts (the quick menu writes it).
    static ps2sound::PipeConfig config;
    const std::string stretch = ps2::os::env("PS2_AUDIO_STRETCH"), stretch_max = ps2::os::env("PS2_AUDIO_STRETCH_MAX");
    g_slow_locked = !stretch.empty();
    config.stretch = g_slow_locked ? stretch != "0" : !g_keys.sound_as_it_comes;
    if (const double limit = std::atof(stretch_max.c_str()); limit >= 1.5 && limit <= 20.0) config.max_ratio = limit;
    static ps2sound::SoundPipe pipe(config);
    g_pipe = &pipe;
    const char *named = SDL_getenv("SDL_AUDIO_DEVICE_NAME");  // SDL's own switch: which device "the default" is
    g_device_locked = named && *named;
    g_gain.start(wanted_gain());
    choose_sound_device();
    if (g_keys.volume != 100 || g_keys.mute || g_keys.mute_background)
        std::fprintf(stderr, "[audio] volume %d%%%s%s (%s)\n", g_keys.volume, g_keys.mute ? ", muted" : "", g_keys.mute_background ? ", muted in the background" : "", g_keys_path.c_str());
    if (g_audio) {
        SDL_AudioSpec device{};
        char *name = nullptr;
        if (!g_sound_open.empty())
            std::fprintf(stderr, "[audio] sound device %s (%s), from %s; the game's sound is 48000 Hz stereo\n", g_sound_open.c_str(), SDL_GetCurrentAudioDriver(), g_keys_path.c_str());
        else if (SDL_GetDefaultAudioInfo(&name, &device, 0) == 0)
            std::fprintf(stderr, "[audio] sound device %s (%s): %d Hz, %d channels; the game's sound is 48000 Hz stereo\n", name ? name : "?",
                         SDL_GetCurrentAudioDriver(), device.freq, device.channels);
        SDL_free(name);
        const std::string dump = ps2::os::env("PS2_AUDIO_DUMP");
        if (!dump.empty() && g_dump.open(dump)) {
            g_pipe->device_tap.on = true;
            std::fprintf(stderr, "[audio] writing the sound that goes to the device to %s\n", dump.c_str());
        }
        const std::string heard = ps2::os::env("PS2_AUDIO_HEARD");
        if (!heard.empty() && g_heard.open(heard)) {
            g_pipe->heard_tap.on = true;
            std::fprintf(stderr, "[audio] writing what the speaker plays (silence included) to %s\n", heard.c_str());
        }
        std::fprintf(stderr, "[audio] %s\n", config.stretch ? "when the game runs slower than real time its sound is played slower, with the same pitch (PS2_AUDIO_STRETCH=0 switches that off)"
                                                          : "stretching is off: the sound is played as it comes, with silence where the game was too slow");
        SDL_PauseAudioDevice(g_audio, 0);
    }
    // Also without a device: one can come later (plugged in, chosen in the menu). Until then the pipe drops what it cannot hold.
    if (g_audio || ps2::os::env("PS2_DUMP_AUDIO").empty()) ps2::set_audio_sink(queue_audio);
    ps2host::mic_start();
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_IsGameController(i)) open_pad(i);
    match_port1_controller();
    SDL_ShowCursor(SDL_DISABLE);  // no pointer over the game (the title bar and the window's edge still show it)
    // (v0.10.37: no "F1 = menu" over the title any more: the settings are in the game's pause box and its Options)
    std::fprintf(stderr, "[menu] the quick menu: F1%s on the keyboard, hold Select then press Start (or Guide) on a controller\n",
                 g_keys.inputs[keymap::Menu].empty() ? "" : (" or " + keymap::input_name(g_keys.inputs[keymap::Menu][0])).c_str());
    g_notice_until = SDL_GetTicks() + 30000;
    refresh_title();
    apply_mouse_mode();
    return true;
}

#ifdef __linux__
// A window run whose game stops (no new frame) used to stay silent: the owner closed the window, nothing answered, the compositor's
// "not responding" window killed the process, and the log ended without a word about where the threads were. This watches the frame
// counter; after kWatchdogSeconds without a new frame it writes one line and the stack of every thread (each thread is sent SIGUSR2 and
// writes its own, which is what the unwinder needs), once per stall. Nothing here touches the game.
namespace {
constexpr int kWatchdogSeconds = 10;
std::atomic<int> g_stack_done{0};

void write_number(long long value) {
    char digits[24];
    int n = 0;
    unsigned long long v = value < 0 ? 0ull : static_cast<unsigned long long>(value);
    do digits[n++] = static_cast<char>('0' + v % 10);
    while ((v /= 10) && n < 23);
    char text[24];
    for (int i = 0; i < n; ++i) text[i] = digits[n - 1 - i];
    ssize_t ignored = write(2, text, static_cast<std::size_t>(n));
    (void)ignored;
}

void on_stack_request(int) {
    const int saved = errno;
    char name[32] = {};
    prctl(PR_GET_NAME, name, 0, 0, 0);
    ssize_t ignored = write(2, "[watchdog] thread ", 18);
    write_number(syscall(SYS_gettid));
    ignored = write(2, " (", 2);
    ignored = write(2, name, std::strlen(name));
    ignored = write(2, "):\n", 3);
    (void)ignored;
#ifdef __GLIBC__
    void *frames[48];
    const int count = backtrace(frames, 48);
    backtrace_symbols_fd(frames, count, 2);
#endif
    g_stack_done.fetch_add(1);
    errno = saved;
}

void report_threads(std::uint64_t frame, int stalled_seconds) {
    std::fprintf(stderr, "[watchdog] no new frame for %d s (stuck at frame %llu); the stack of every thread, as addresses in ps2run (addr2line -f -C -e ps2run <address>):\n", stalled_seconds,
                 static_cast<unsigned long long>(frame));
    {
        const ps2::hitch::PresentStage &stage = ps2::hitch::present_stage();
        const char *where = stage.name.load(std::memory_order_acquire);
        if (where)
            std::fprintf(stderr, "[watchdog] the window thread has been in \"%s\" for %.1f s\n", where,
                         static_cast<double>(ps2::hitch::now_ns() - stage.since_ns.load(std::memory_order_relaxed)) / 1e9);
        else
            std::fprintf(stderr, "[watchdog] the window thread is not in the hand-over of a picture to the screen\n");
        const char *loop = g_window_stage.load(std::memory_order_acquire);
        if (loop)
            std::fprintf(stderr, "[watchdog] the window thread's loop has been in \"%s\" for %.1f s\n", loop,
                         static_cast<double>(ps2::hitch::now_ns() - g_window_stage_since_ns.load(std::memory_order_relaxed)) / 1e9);
        if (g_card.state.load() == 1) std::fprintf(stderr, "[watchdog] the key card is open (its box runs on a thread of its own)\n");
    }
    std::fflush(stderr);
    const pid_t self = getpid();
    std::error_code error;
    for (const auto &entry : std::filesystem::directory_iterator("/proc/self/task", error)) {
        const long tid = std::strtol(entry.path().filename().string().c_str(), nullptr, 10);
        if (tid <= 0 || tid == syscall(SYS_gettid)) continue;
        const int before = g_stack_done.load();
        if (syscall(SYS_tgkill, self, tid, SIGUSR2) != 0) continue;
        for (int waited = 0; g_stack_done.load() == before && waited < 500; ++waited) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (g_stack_done.load() == before) std::fprintf(stderr, "[watchdog] thread %ld did not answer in 1 s (blocked inside the kernel)\n", tid);
    }
}

void watchdog() {
    ps2::crash::enter_thread(ps2::crash::Thread::Watchdog);
    std::signal(SIGUSR2, on_stack_request);
#ifdef __GLIBC__
    void *warm[2];
    backtrace(warm, 2);  // loads the unwinder now, not inside the handler
#endif
    std::uint64_t seen = ps2::frames_run();
    auto since = std::chrono::steady_clock::now();
    bool reported = false;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const std::uint64_t frame = ps2::frames_run();
        const auto now = std::chrono::steady_clock::now();
        const int stalled = static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(now - since).count());
        if (g_menu_hold.load()) since = now;  // the game waits for the quick menu: no stall
        if (frame != seen) {
            if (reported) std::fprintf(stderr, "[watchdog] the game runs again at frame %llu after %d s\n", static_cast<unsigned long long>(frame), stalled);
            seen = frame;
            since = now;
            reported = false;
        } else if (!reported && stalled >= kWatchdogSeconds) {
            reported = true;
            report_threads(frame, stalled);
        }
    }
}
}  // namespace
#endif

int run_window(const std::function<int()> &emulate) {
    // rawdanger-recomp: the game's patch options (games\\<name>\\recomp.ini, from RawDangerPC.exe), applied before the game starts
    if (!recomp::loaded() && recomp::load(std::getenv("PS2_RECOMP_OPTIONS"))) recomp::apply_startup(), sync_jp_textures();
    // rawdanger-recomp: offline achievements (PS2_ACHIEVEMENTS=<set file>; unlocks kept in PS2_ACHIEVEMENTS_UNLOCKS or next to the set)
    if (const char *set = std::getenv("PS2_ACHIEVEMENTS")) {
        const char *u = std::getenv("PS2_ACHIEVEMENTS_UNLOCKS");
        achievements::load(set, u && *u ? std::string(u) : std::string(set) + ".unlocked");
    }
    // v0.10.15: the Japanese subtitles (PS2_SUBTITLES_JP=<subtitles_jp.bin>, made by rd_subtitles.py from the US and the JP discs)
    if (const char *f = std::getenv("PS2_SUBTITLES_JP"); f && *f) {
        subtitles_jp::load(f);   // (it says what it read, or why not)
    }
    text_voice::init();   // v0.10.27: the dub of unvoiced lines (PS2_DUB_TEXT)
    if (text_voice::available()) text_voice::set_on(g_keys.ai_voices != 0);   // v0.10.28: Settings > Sound > Extra voices (keys.ini extra_voices, ai_voices before v0.10.29)
#ifdef _WIN32
    // The graphics start compiles the shaders: about 4 s with DXC on the test laptop (7 s without an answer from the window), 37 s with FXC
    // on a weak PC (Tekken 5's log). Windows marks a window "not responding" after 5 s, so it runs as the cache loading does
    // (while_window_answers). The live resolution switch, the same kind of work, gets the same through while_busy (system.hpp). wgpu's
    // device, queue and pipelines may be made on any thread; the surface is made and set up below (attach_gpu), on this thread as before.
    // Only on Windows: the other systems keep their path as it was.
    while_window_answers([] { ps2::init_graphics(); });
    ps2::g_options.while_busy = while_window_answers;
#else
    ps2::init_graphics();
#endif
    g_gpu_present = attach_gpu();
    g_other_renderer = ps2::gs::backend_on();
    if (g_other_renderer) g_scale_now = g_scale_next = static_cast<int>(ps2::video_scale());  // PS2_SCALE can say more than the painter's 4
    std::fprintf(stderr, "[window] %s\n", !g_gpu_present ? "presenting through SDL" : ps2::gs::backend_on() ? "presented by PCSX2's renderer" : "presenting through WebGPU");
    if (g_other_renderer && ps2::gs::backend_automatic()) {  // said once, in the title bar, for as long as the start note
        g_notice_text = "No graphics chip for the classic renderer here: PCSX2's draws. F1 = menu";
        g_notice_until = SDL_GetTicks() + 30000;
        refresh_title();
    }
    if (!g_gpu_present && !create_renderer()) return 1;
    const bool threads = !ps2::g_options.run_ahead && !std::getenv("PS2_ONE_THREAD") && !std::getenv("PS2_TIME") && ps2::g_options.frames_dir.empty();
    if (!threads) {
        ps2::g_options.on_vblank = on_vblank;
        if (ps2::g_options.run_ahead) ps2::g_options.before_latch = poll;
        // The game runs on this thread, so while it waits for a live translation (15 to 35 s) it must still take the window's messages, or
        // Windows marks the window "not responding" and ends the program when it is clicked (ee_live.cpp, while_pumping).
        ps2::g_options.keep_alive = [] { poll(); };
        const int result = emulate();
        ps2::gs::close_backend();  // before its window and the libraries under it go, as in the branch with threads below
        finish_audio();
#ifdef __APPLE__
        destroy_metal_view();
#endif
        return result;
    }
    ps2::g_options.on_vblank = [] {
        const auto t0 = WaitLog::Clock::now();
        ps2::post_present();
        const auto t1 = WaitLog::Clock::now();
        pace();
        hold_for_menu();
        if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: a frame of the emulation thread that took long, and what it waited for (docs/hitches.md)
            static auto last = WaitLog::Clock::now();
            static double last_cpu = ps2::hitch::thread_cpu_ms();
            const auto now = WaitLog::Clock::now();
            const double frame_ms = std::chrono::duration<double, std::milli>(now - last).count(), cpu = ps2::hitch::thread_cpu_ms();
            if (frame_ms > ps2::hitch::threshold_ms())
                std::fprintf(stderr, "[hitch] frame %llu took %.1f ms: waited for the window thread %.1f ms, for the sound %.1f ms; the emulation thread itself used %.1f ms of CPU; sound queued %.0f ms\n",
                             static_cast<unsigned long long>(ps2::frames_run()), frame_ms, std::chrono::duration<double, std::milli>(t1 - t0).count(), WaitLog::ms(t1), cpu - last_cpu, queued_ms());
            last = now;
            last_cpu = cpu;
        }
        if (frame_log().file)
            frame_log().frame(std::chrono::duration<double, std::milli>(t1 - t0).count(), WaitLog::ms(t1), queued_ms());
        if (waits().on) {
            waits().post += std::chrono::duration<double, std::milli>(t1 - t0).count();
            waits().sound += WaitLog::ms(t1);
            waits().emulation_frame();
        }
    };
    ps2::start_render_thread();
    if (!std::getenv("PS2_NO_VU_THREAD")) {
        ps2::start_vu_thread();
        std::thread(ps2::run_vu_thread).detach();
    }
#ifdef __linux__
    if (!std::getenv("PS2_NO_WATCHDOG")) std::thread(watchdog).detach();
#endif
    std::atomic<bool> done{false};
    int result = 0;
    ps2::host::BigStackThread emulation([&] {
        result = emulate();
        done.store(true);
        ps2::wake_render_thread();
    });
    const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> copy = show_pixels, none;
    ps2::set_paced_threads(g_gpu_present);   // v0.10.7: the window keeps the pace of the pictures shown (frame generation above 60)
    // v0.10.7: one picture made by frame generation when its time has come; the milliseconds until the next one (0: none waits)
    const auto paced_present = []() -> int {
        using Clock = std::chrono::steady_clock;
        static Clock::time_point next{};
        if (!ps2::paced_presents()) return 4;
        const int limit = ps2::fps_limit();
        const auto now = Clock::now();
        const auto interval = std::chrono::nanoseconds(limit > 0 ? 1000000000LL / limit : 0);
        if (now >= next) {
            window_stage("showing a picture made by frame generation (present_paced)");
            ps2::present_paced();
            next = limit > 0 ? std::max(next + interval, now - interval) : now;
        }
        // (v0.10.59: with no limit and a swap chain that does not wait for the screen, 0 here spun the loop at full speed, a whole
        // core taken from the emulation and poll() run thousands of times a second; a millisecond's wait still allows 1000 pictures)
        if (limit <= 0) return 1;
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(next - Clock::now()).count();
        return static_cast<int>(std::clamp<long long>(left, 0, 4));
    };
    // v0.10.59 (high frame rates): the window's events, the menus and the game-memory checks of poll() at most every 2 ms; the loop
    // itself runs once a picture, 240 times a second and more above 60 with frame generation
    const auto poll_due = [] {
        static Uint32 last = 0;
        const Uint32 now = SDL_GetTicks();
        if (now - last < 2) return false;
        last = now;
        return true;
    };
    while (!done.load()) {
        if (!poll_due()) {
        } else if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: the window's own event handling
            const auto p0 = WaitLog::Clock::now();
            poll();
            const double p_ms = WaitLog::ms(p0);
            if (p_ms > ps2::hitch::threshold_ms() / 3) std::fprintf(stderr, "[hitch] window event polling took %.1f ms (around frame %llu)\n", p_ms, static_cast<unsigned long long>(ps2::frames_run()));
        } else {
            poll();
        }
        window_stage("drawing the pictures of the emulation (render_pending)");
        if (!waits().on) {
            const bool pacing = ps2::paced_presents();
            const bool idle = ps2::render_pending(g_gpu_present, g_gpu_present ? none : copy, show_speed, pacing ? 2.0 : 8.0) == ps2::Rendered::idle;
            const int wait_ms = paced_present();
            if (idle && wait_ms > 0) {
                window_stage("waiting for the emulation to post work (wait_render_work)");
                ps2::wait_render_work(wait_ms);
            }
            continue;
        }
        const auto t0 = WaitLog::Clock::now();
        const bool idle = ps2::render_pending(g_gpu_present, g_gpu_present ? none : copy, show_speed, ps2::paced_presents() ? 2.0 : 8.0) == ps2::Rendered::idle;
        const int paced_wait = paced_present();
        const auto t1 = WaitLog::Clock::now();
        if (idle && paced_wait > 0) {
            window_stage("waiting for the emulation to post work (wait_render_work)");
            ps2::wait_render_work(4);
        }
        waits().working.store(waits().working.load() + std::chrono::duration<double, std::milli>(t1 - t0).count());
        if (idle) waits().idle.store(waits().idle.load() + WaitLog::ms(t1));
    }
    emulation.join();
    ps2::gs::close_backend();
    ps2::flush_memory_card();
    finish_audio();
#ifdef __APPLE__
    destroy_metal_view();
#endif
    if (g_card.state.load() == 0) SDL_Quit();  // a key card still open is on a thread inside SDL: the program ends without taking SDL down under it
    if (ps2::g_options.on_exit) ps2::g_options.on_exit();  // the host's log copy hands over the last lines before the process ends
    std::fflush(nullptr);
    std::_Exit(result);
}
