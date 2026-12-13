#include "recomp_options.hpp"

#include "ps2/disc.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include "ps2/os.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace recomp {
namespace {

std::vector<Section> g_sections;
std::string g_path;
bool g_loaded = false;

std::string trim(const std::string &s) {
    const auto a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

// Puts the section's words in (or back to the original values) in memory now, and in the patch list the game thread
// writes every frame (patch=1 lines are written again at each frame, so the list has to say the same thing).
void set_words(const Section &s, bool on) {
    for (const Word &w : s.words) {
        const std::uint32_t value = on ? w.patched : w.original;
        for (ps2::Patch &p : ps2::g_options.patches)
            if (p.address == w.address && p.bytes == 4) p.value = value;
        ps2::st32(w.address, value);
    }
}

void save() {
    if (g_path.empty()) return;
    // only the on= lines change: the rest of the file is the launcher's, so it is copied as it is
    std::ifstream in(g_path);
    if (!in) return;
    std::stringstream out;
    std::string line, section;
    while (std::getline(in, line)) {
        const std::string t = trim(line);
        if (t.size() > 2 && t.front() == '[' && t.back() == ']') section = t.substr(1, t.size() - 2);
        else if (t.rfind("on", 0) == 0 && t.find('=') != std::string::npos && trim(t.substr(0, t.find('='))) == "on") {
            for (const Section &s : g_sections)
                if (s.name == section) { line = std::string("on = ") + (s.on ? "1" : "0"); break; }
        }
        out << line << "\n";
    }
    in.close();
    // v0.10.14: written whole and then put in place: a crash while writing keeps the old recomp.ini, never half of one
    const std::string text = out.str();
    std::string why;
    if (!ps2::os::replace_file(g_path, text.data(), text.size(), &why))
        std::fprintf(stderr, "[recomp] cannot write %s: %s\n", g_path.c_str(), why.c_str());
}

// Each area a section moves gets a slot of its own: the n-th area of the file the n-th slot (v0.10.18). Before, a section's slot
// was its place in the file modulo 8 and its second area's the place + 4: with 17 sections the Enhanced Edition's opening film
// (a section 4 places after the voices) took the slot of the voices' second area, the sound banks with the hero's shouts and
// lines, so those stayed Japanese with the Japanese voices off (whichever was applied last won).
int remap_slot(const Section &s, bool second) {
    int slot = 0;
    for (const Section &x : g_sections) {
        if (&x == &s) return slot + (second && s.remap_count ? 1 : 0);
        slot += (x.remap_count ? 1 : 0) + (x.remap2_count ? 1 : 0);
    }
    return slot;
}
void apply_remap(const Section &s) {
    const int first = remap_slot(s, false), second = remap_slot(s, true);
    if ((s.remap_count && first >= ps2::disc::kRemapSlots) || (s.remap2_count && second >= ps2::disc::kRemapSlots)) {
        static bool said = false;
        if (!said) said = true, std::fprintf(stderr, "[recomp] more than %d disc areas to move: [%s] and the ones after it are not moved\n", ps2::disc::kRemapSlots, s.name.c_str());
        return;
    }
    if (s.remap_count) ps2::disc::set_remap_slot(first, s.remap_from, s.remap_to, s.remap_count, s.remap_when_on ? s.on : !s.on);
    if (s.remap2_count) ps2::disc::set_remap_slot(second, s.remap2_from, s.remap2_to, s.remap2_count, s.remap2_when_on ? s.on : !s.on);
}

}  // namespace

bool loaded() { return g_loaded; }

namespace {
bool g_defer_textures = false;
}
void set_defer_textures(bool defer) { g_defer_textures = defer; }
bool apply_pending() {
    bool any = false;
    for (Section &s : g_sections)
        if (s.pending) {
            s.pending = false;
            set_words(s, s.on);
            apply_remap(s);
            any = true;
            std::fprintf(stderr, "[recomp] %s: %s from this area load\n", s.label.c_str(), s.on ? "on" : "off");
        }
    return any;
}
std::vector<Section> &sections() { return g_sections; }

bool load(const char *path) {
    g_sections.clear();
    g_loaded = false;
    if (!path || !*path) return false;
    std::ifstream in(path);
    if (!in) {
        std::fprintf(stderr, "[recomp] no options file %s\n", path);
        return false;
    }
    g_path = path;
    std::string line;
    Section *cur = nullptr;
    while (std::getline(in, line)) {
        const std::string t = trim(line);
        if (t.empty() || t[0] == '#' || t[0] == ';') continue;
        if (t.front() == '[' && t.back() == ']') {
            g_sections.push_back(Section());
            cur = &g_sections.back();
            cur->name = cur->label = t.substr(1, t.size() - 2);
            continue;
        }
        const auto eq = t.find('=');
        if (!cur || eq == std::string::npos) continue;
        const std::string k = trim(t.substr(0, eq)), v = trim(t.substr(eq + 1));
        if (k == "label") cur->label = v;
        else if (k == "live") cur->live = v == "1";
        else if (k == "on") cur->on = v != "0";
        else if (k == "aspect") cur->aspect169 = v == "16:9";
        else if (k == "remap_off" || k == "remap_on") {
            unsigned f = 0, t = 0, n = 0;
            if (std::sscanf(v.c_str(), "%u %u %u", &f, &t, &n) == 3) { cur->remap_from = f; cur->remap_to = t; cur->remap_count = n; cur->remap_when_on = k == "remap_on"; }
        }
        else if (k == "remap2_off" || k == "remap2_on") {
            unsigned f = 0, t = 0, n = 0;
            if (std::sscanf(v.c_str(), "%u %u %u", &f, &t, &n) == 3) { cur->remap2_from = f; cur->remap2_to = t; cur->remap2_count = n; cur->remap2_when_on = k == "remap2_on"; }
        }
        else if (k == "word") {
            Word w;
            unsigned a = 0, p = 0, o = 0;
            if (std::sscanf(v.c_str(), "%x %x %x", &a, &p, &o) == 3) {
                w.address = a; w.patched = p; w.original = o;
                cur->words.push_back(w);
            }
        }
    }
    g_loaded = true;
    std::fprintf(stderr, "[recomp] %zu options from %s\n", g_sections.size(), path);
    return true;
}

void apply_startup() {
    for (Section &s : g_sections) {
        if (!s.live) continue;
        // the patch list was read from patches.txt (everything the build turned on); a live section switched off keeps its
        // original values instead, from the first frame on
        for (const Word &w : s.words) {
            bool listed = false;
            for (ps2::Patch &p : ps2::g_options.patches)
                if (p.address == w.address && p.bytes == 4) { p.value = s.on ? w.patched : w.original; listed = true; }
            // a switch variable (recomp.ini "word" of an option whose code the build made switchable, pnach.py toggles) is in no
            // patch file: it becomes a patch written every frame, so the translated code reads the chosen value from the start
            if (!listed) ps2::g_options.patches.push_back(ps2::Patch{1, 4, w.address, s.on ? w.patched : w.original});
        }
        if (s.aspect169) ps2::g_options.widescreen = s.on;
        apply_remap(s);
        std::fprintf(stderr, "[recomp] %s: %s\n", s.label.c_str(), s.on ? "on" : "off");
    }
}

bool toggle(std::size_t index, std::string &note) {
    if (index >= g_sections.size()) return false;
    Section &s = g_sections[index];
    if (!s.live) {
        note = s.label + " is built into the game: change it in RawDangerPC.exe and build again";
        return false;
    }
    s.on = !s.on;
    save();
    if (g_defer_textures && s.name.rfind("Textures:", 0) == 0) {
        s.pending = !s.pending;   // switched back before the load: nothing waits
        note = s.label + (s.on ? ": on" : ": off") + (s.pending ? " from the next area load (a door, a map, a loaded save)" : "");
        std::fprintf(stderr, "[recomp] %s switched %s in the game; %s\n", s.label.c_str(), s.on ? "on" : "off", s.pending ? "waits for the next area load" : "as it was");
        return true;
    }
    s.pending = false;
    set_words(s, s.on);
    if (s.aspect169) ps2::g_options.widescreen = s.on;
    apply_remap(s);
    note = s.label + (s.on ? ": on" : ": off");
    // v0.10.20: a section that moves disc areas (the Japanese voices, faces...) changes the files from now on, but what the game
    // already read stays in its memory (the characters on screen, an area's sound banks) until it reads them again
    if (s.remap_count || s.remap2_count) note += " (what is already loaded, like the characters here, changes at the next area load: a door, a map, a loaded save)";
    std::fprintf(stderr, "[recomp] %s switched %s in the game\n", s.label.c_str(), s.on ? "on" : "off");
    return true;
}

}  // namespace recomp
