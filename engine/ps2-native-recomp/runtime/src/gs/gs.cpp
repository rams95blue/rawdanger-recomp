#include "gs.hpp"

#include <cmath>
#include <limits>
#include <unordered_map>

#include "backend.hpp"
#include "gif.hpp"
#include "queue.hpp"
#include "raster.hpp"
#include "../hw.hpp"
#include "../kernel.hpp"
#ifdef PS2_GPU
#include "gpu/gpu.hpp"
#endif

#include "ps2/hitch.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/snapshot.hpp"
#include "ps2/state.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <stdexcept>
#include <string>
#include <functional>
#include <map>
#include <array>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>

namespace ps2 { bool frame_generation_log(); }   // (the frame generation log switch, Settings > Debug)

namespace ps2::vu { extern std::uint32_t g_trace_vu1_pc; void trace_dump(const char *path); }

namespace ps2::gs {

void interp_step(const float *data, int n);   // rawdanger-recomp (v0.10.8): a step's mark with its moving things (below)
// rawdanger-recomp (v0.10.29, docs/GRAPHICS.md "Distance fog"): the GS's fog, lighter or off. Each vertex carries a fog amount F (255:
// none, 0: all FOGCOL); the console's games used it to hide how short their drawing distance was. A table turns the game's F into the
// one drawn: the game's (identity), light (half the fog: 255 - (255 - F) / 2) or off (255). Every vertex comes through vertex() or
// the PACKED run, both look it up. PS2_FOG=0|1|2 without a window.
std::uint8_t g_fog_lut[256];
std::atomic<int> g_fog_mode{-1};
void make_fog_lut(int mode) {
    for (int f = 0; f < 256; ++f) g_fog_lut[f] = static_cast<std::uint8_t>(mode == 2 ? 255 : mode == 1 ? 255 - (255 - f) / 2 : f);
    g_fog_mode.store(mode, std::memory_order_release);
}
[[maybe_unused]] const bool g_fog_ready = [] {
    const char *v = std::getenv("PS2_FOG");
    make_fog_lut(v && *v ? std::clamp(std::atoi(v), 0, 2) : 0);
    return true;
}();
namespace trace {  // defined further down (PS2_TRACE_DRAWS)
extern std::uint64_t g_frame, g_number;
extern int g_path;
bool traced(std::uint64_t frame);
void offset_set(int ctx, std::uint64_t value);
bool any();  // PS2_TRACE_DRAWS is set: kick() looks at this flag instead of calling into the trace code for every shape
}

State g_state;
std::uint32_t g_setup_generation = 0;

void serve_state(const void *payload);

namespace {

alignas(4096) std::uint8_t g_memory[kMemorySize];  // whole pages for the snapshot write guard

std::uint64_t g_pmode, g_smode1, g_smode2, g_srfsh, g_synch1, g_synch2, g_syncv;
std::uint64_t g_dispfb[2], g_display[2], g_extbuf, g_extdata, g_extwrite, g_bgcolor;
std::uint64_t g_csr = 0x551B4000ull, g_imr = 0x7F00ull, g_busdir, g_siglblid;
std::uint32_t g_finish_pending = 0;  // FINISH events that arrived while CSR.FINISH was still set; raised as the game clears the bit
bool g_path1_drawing = false;  // one thread: write() is drawing a PATH1 packet (path1_drawing)
std::uint32_t g_finish_queued = 0;   // FINISH writes that came while an earlier one was still on its way; each gets its own event (not in a state)
std::uint64_t g_primitives = 0;
constexpr std::uint64_t kFinishDelay = 1000; // EE cycles from the FINISH write to CSR.FINISH

#ifdef PS2_GPU
bool gpu_on() { return gpu::mode() != gpu::Mode::off; }
bool cpu_raster() { return gpu::mode() != gpu::Mode::primary; }
#else
constexpr bool gpu_on() { return false; }
constexpr bool cpu_raster() { return true; }
#endif

bool trace_display() {
    static const bool enabled = std::getenv("PS2_TRACE_DISPLAY") != nullptr;
    return enabled && !snapshot::speculating();
}
// The lines of the picture the video mode displays: DH+1 lines at most, no more than the mode has (PAL 288 a field, NTSC 240; twice
// that interlaced), and fewer when the game moves the display rectangle down. DY counts lines from the top of the frame and the mode's
// first line is `top` (36 PAL, 25 NTSC; doubled interlaced): a rectangle that starts `below` lines under it loses that many lines at
// the bottom of the TV picture. Follows upstream a75fcdd and fe11596 (snuri00/ps2-web-recomp).
// Only the TV modes have those limits: NTSC (2) and PAL (3) of SetGsCrt, and 0 when it was never called. Progressive scan (480p 0x50),
// 1080i, 720p and VGA (the mode values of ps2sdk's graph library) show DH+1 lines whatever DY says, so a game moved to 480p by a
// no-interlacing patch is not cut to half of its height (upstream has this fault).
std::uint32_t shown_lines(std::uint32_t dh, std::uint32_t dy, std::uint64_t smode2) {
    const std::uint32_t mode = hw::crt_mode();
    if (mode != 0u && mode != 2u && mode != 3u) return dh;
    const std::uint32_t scale = (smode2 & 1u) ? 2u : 1u;
    const std::uint32_t lines = (ps2::g_options.pal ? 288u : 240u) * scale;
    const std::uint32_t top = (ps2::g_options.pal ? 36u : 25u) * scale, span = (ps2::g_options.pal ? 256u : 224u) * scale;
    const std::uint32_t below = dy > top ? std::min(dy - top, span) : 0u;
    return std::min({dh, lines, below ? span - below : lines});
}
// Height of the displayed picture in lines. The display rectangle's height DH+1 counts lines of the video frame, and a TV picture
// cannot have more than 576 of them (PAL; NTSC has 480). A game in interlaced field mode (SMODE2 INT=1, FFMD=0) that still asks for
// more (Silent Hill 2 sets 896 for a 448 line picture) counts the lines of both fields: the picture is half of it.
// `crop` is false for circuit 1 of the merged display: its rectangle sits where it sits to land in the picture, so its DY says nothing
// about lines lost at the bottom (Devil May Cry's message strip).
std::uint32_t display_height(std::uint64_t disp, std::uint64_t smode2, bool crop = true) {
    const std::uint32_t magv = (static_cast<std::uint32_t>(disp >> 27) & 3u) + 1;
    std::uint32_t dh = (static_cast<std::uint32_t>(disp >> 44) & 0x7FFu) + 1;
    if ((smode2 & 3u) == 1u && dh / magv > 576) dh /= 2;
    return shown_lines(dh, crop ? static_cast<std::uint32_t>(disp >> 12) & 0x7FFu : 0u, smode2) / magv;
}
// The two read circuits of the display (PMODE bits EN1 and EN2). With both on, the picture is circuit 2's, and circuit 1 shows over its own
// rectangle of it, blended by PMODE's fixed alpha ALP (MMOD set, bits 8-15). Devil May Cry shows its typed message windows this way: a
// 512x32 strip with the text sits at the end of video memory, circuit 1 puts it at the bottom of the picture, ALP is 0xFF (all of circuit 1),
// and nothing else of the picture shows the text. Positions come from DISPLAY1/DISPLAY2 (DX, DY: where the rectangle starts, in video
// clocks and lines, so the offset between the two is the offset in the picture).
// Only that case is merged: ALP 0xFF, SLBG clear (circuit 2 is the base, not the background colour), the same magnification. Other
// blends stay as they were, circuit 2 alone. In particular God of War and Resident Evil 4 turn both circuits on with ALP 0x80 and
// the same picture one line apart: the hardware's anti-flicker filter, a blur that emulators usually leave out as well.
// Source: the PMODE and DISPLAYx register descriptions of the GS user's manual, and what Devil May Cry shows.
DisplayOverlay display_overlay(std::uint64_t pmode, std::uint64_t smode2, std::uint64_t fb1, std::uint64_t disp1, std::uint64_t disp2) {
    DisplayOverlay o;
    if ((pmode & 3u) != 3u || !(pmode & 0x20u) || (pmode & 0x80u) || ((pmode >> 8) & 0xFFu) != 0xFFu) return o;
    const std::uint32_t magh1 = (static_cast<std::uint32_t>(disp1 >> 23) & 0xFu) + 1, magh2 = (static_cast<std::uint32_t>(disp2 >> 23) & 0xFu) + 1;
    const std::uint32_t magv1 = (static_cast<std::uint32_t>(disp1 >> 27) & 3u) + 1, magv2 = (static_cast<std::uint32_t>(disp2 >> 27) & 3u) + 1;
    if (magh1 != magh2 || magv1 != magv2) return o;
    o.width = ((static_cast<std::uint32_t>(disp1 >> 32) & 0xFFFu) + 1) / magh1;
    o.height = display_height(disp1, smode2, false);
    if (!o.width || !o.height || o.width > 2048 || o.height > 2048) return o;
    o.x = (static_cast<std::int32_t>(disp1 & 0xFFFu) - static_cast<std::int32_t>(disp2 & 0xFFFu)) / static_cast<std::int32_t>(magh2);
    o.y = (static_cast<std::int32_t>((disp1 >> 12) & 0x7FFu) - static_cast<std::int32_t>((disp2 >> 12) & 0x7FFu)) / static_cast<std::int32_t>(magv2);
    o.fbp = (static_cast<std::uint32_t>(fb1) & 0x1FFu) * 32;
    o.fbw = static_cast<std::uint32_t>(fb1 >> 9) & 0x3Fu;
    o.psm = static_cast<std::uint32_t>(fb1 >> 15) & 0x1Fu;
    o.dbx = static_cast<std::uint32_t>(fb1 >> 32) & 0x7FFu;
    o.dby = static_cast<std::uint32_t>(fb1 >> 43) & 0x7FFu;
    o.active = true;
    return o;
}
std::uint64_t g_writes[128];
std::vector<std::uint32_t> g_gpu_frame;
bool g_odd_field = false;
// For another renderer only: when the vertical blank began, and whether the game's last read of CSR came so soon after it that the
// console's FIELD bit would still have shown the old field (see priv_regs).
std::uint64_t g_vblank_at = 0;
bool g_field_read_early = false;

struct Transfer {
    bool active = false;
    std::uint8_t reserved[3]{};  // initialize the serialized alignment gap
    std::uint32_t x = 0, y = 0;
    // For a renderer other than the one that saved (Extras). Both stood here unused (zero) before: `mark` is kMarked plus the kMark bits,
    // `cbp` the colour table's CBP0 and CBP1 plus 1, 0 for none.
    std::uint32_t cbp = 0, mark = 0;
} g_transfer;
static_assert(sizeof(Transfer) == 20);

constexpr std::uint32_t kMarked = 0x67730000u, kMarkClut = 1, kMarkEarly = 2;
std::uint32_t g_clut_cbp[2] = {~0u, ~0u};  // CBP0 and CBP1 (TEX0's CLD 2 to 5)

std::uint32_t g_off32[32][64], g_offz32[32][64];
std::uint32_t g_off16[64][64], g_off16s[64][64], g_offz16[64][64], g_offz16s[64][64];
std::uint32_t g_off8[64][128], g_off4[128][128];

const int kBlock32[4][8] = {{0, 1, 4, 5, 16, 17, 20, 21}, {2, 3, 6, 7, 18, 19, 22, 23}, {8, 9, 12, 13, 24, 25, 28, 29}, {10, 11, 14, 15, 26, 27, 30, 31}};
const int kBlockZ32[4][8] = {{24, 25, 28, 29, 8, 9, 12, 13}, {26, 27, 30, 31, 10, 11, 14, 15}, {16, 17, 20, 21, 0, 1, 4, 5}, {18, 19, 22, 23, 2, 3, 6, 7}};
const int kColumn32[2][8] = {{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}};
const int kBlock16[8][4] = {{0, 2, 8, 10}, {1, 3, 9, 11}, {4, 6, 12, 14}, {5, 7, 13, 15}, {16, 18, 24, 26}, {17, 19, 25, 27}, {20, 22, 28, 30}, {21, 23, 29, 31}};
const int kBlock16S[8][4] = {{0, 2, 16, 18}, {1, 3, 17, 19}, {8, 10, 24, 26}, {9, 11, 25, 27}, {4, 6, 20, 22}, {5, 7, 21, 23}, {12, 14, 28, 30}, {13, 15, 29, 31}};
const int kBlockZ16[8][4] = {{24, 26, 16, 18}, {25, 27, 17, 19}, {28, 30, 20, 22}, {29, 31, 21, 23}, {8, 10, 0, 2}, {9, 11, 1, 3}, {12, 14, 4, 6}, {13, 15, 5, 7}};
const int kBlockZ16S[8][4] = {{24, 26, 8, 10}, {25, 27, 9, 11}, {16, 18, 0, 2}, {17, 19, 1, 3}, {28, 30, 12, 14}, {29, 31, 13, 15}, {20, 22, 4, 6}, {21, 23, 5, 7}};
const int kColumn16[2][16] = {{0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27}, {4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31}};
const int kColumnWord[2][2][8] = {{{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}}, {{8, 9, 12, 13, 0, 1, 4, 5}, {10, 11, 14, 15, 2, 3, 6, 7}}};

void build_tables() {
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 64; ++x) {
            const int column = (y & 7) / 2, cy = y & 1, cx = x & 7;
            g_off32[y][x] = static_cast<std::uint32_t>(kBlock32[y / 8][x / 8] * 256 + column * 64 + kColumn32[cy][cx] * 4);
            g_offz32[y][x] = static_cast<std::uint32_t>(kBlockZ32[y / 8][x / 8] * 256 + column * 64 + kColumn32[cy][cx] * 4);
        }
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            const int column = (y & 7) / 2, cy = y & 1, cx = x & 15;
            const int inner = column * 64 + kColumn16[cy][cx] * 2;
            g_off16[y][x] = static_cast<std::uint32_t>(kBlock16[y / 8][x / 16] * 256 + inner);
            g_off16s[y][x] = static_cast<std::uint32_t>(kBlock16S[y / 8][x / 16] * 256 + inner);
            g_offz16[y][x] = static_cast<std::uint32_t>(kBlockZ16[y / 8][x / 16] * 256 + inner);
            g_offz16s[y][x] = static_cast<std::uint32_t>(kBlockZ16S[y / 8][x / 16] * 256 + inner);
        }
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 128; ++x) {
            const int block = kBlock32[(y / 16) & 3][(x / 16) & 7];
            int wx = x % 16, wy = y % 16;
            const int column = wy / 4;
            wy %= 4;
            std::uint32_t table = static_cast<std::uint32_t>((wy & 2) >> 1);
            const std::uint32_t byte = static_cast<std::uint32_t>(((wx & 8) >> 2) + ((wy & 2) >> 1));
            table ^= static_cast<std::uint32_t>((y / 4) & 1);
            g_off8[y][x] = static_cast<std::uint32_t>(block * 256 + column * 64 + kColumnWord[table][wy & 1][wx & 7] * 4) + byte;
        }
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x) {
            const int block = kBlock16[(y / 16) & 7][(x / 32) & 3];
            int wx = x % 32, wy = y % 16;
            const int column = wy / 4;
            wy %= 4;
            const std::uint32_t shift = static_cast<std::uint32_t>((wx & 0x18) + ((wy & 2) << 1));
            const std::uint32_t nibble = shift / 4;
            std::uint32_t table = static_cast<std::uint32_t>((wy & 2) >> 1);
            table ^= static_cast<std::uint32_t>(column & 1);
            g_off4[y][x] = static_cast<std::uint32_t>((column * 64 + block * 256 + kColumnWord[table][wy & 1][wx & 7] * 4) * 2) + nibble;
        }
}

std::uint32_t wrap(std::uint32_t a) { return a & (kMemorySize - 1); }

template <typename T>
T get(std::uint32_t a) {
    T v;
    std::memcpy(&v, g_memory + wrap(a), sizeof v);
    return v;
}

template <typename T>
void put(std::uint32_t a, T v) { std::memcpy(g_memory + wrap(a), &v, sizeof v); }

std::uint32_t page_address(std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y, std::uint32_t pw, std::uint32_t ph) {
    const std::uint32_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    return bp * 256 + ((x / pw) + (y / ph) * per_row) * 8192;
}

void raise(std::uint32_t bit) {
    g_csr |= bit;
    if (!(g_imr & (bit << 8))) hw::intc_raise(0);
}

std::uint32_t bits_per_pixel(std::uint32_t psm) {
    switch (psm) {
    case PSMCT24: case PSMZ24: return 24;
    case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: return 16;
    case PSMT8: return 8;
    case PSMT4: return 4;
    case PSMT8H: return 8;
    case PSMT4HL: case PSMT4HH: return 4;
    default: return 32;
    }
}

struct DownloadKey {
    std::uint64_t buf, pos, reg;
    std::uint32_t offset, qwords;
    bool operator==(const DownloadKey &) const = default;
};

struct CachedDownload {
    DownloadKey key;
    std::vector<std::uint8_t> data;
    std::uint64_t used;
    std::uint64_t frame = 0;  // the frame the game last asked for this rectangle (frames_run)
    std::uint32_t vram_lo = 0, vram_hi = 0;  // source VRAM byte range [lo, hi) for invalidation on host->local/local->local writes
};

// Conservative byte range [lo, hi) in GS VRAM touched by a transfer rectangle (source when src=true, destination when src=false).
std::pair<std::uint32_t, std::uint32_t> transfer_vram_range(std::uint64_t buf, std::uint64_t pos, std::uint64_t reg, bool src) {
    const std::uint32_t shift = src ? 0u : 32u;
    const std::uint32_t bp = static_cast<std::uint32_t>(buf >> shift) & 0x3FFFu;
    const std::uint32_t bw = static_cast<std::uint32_t>(buf >> (shift + 16u)) & 0x3Fu;
    const std::uint32_t psm = static_cast<std::uint32_t>(buf >> (shift + 24u)) & 0x3Fu;
    const std::uint32_t x = static_cast<std::uint32_t>(pos >> shift) & 0x7FFu;
    const std::uint32_t y = static_cast<std::uint32_t>(pos >> (shift + 16u)) & 0x7FFu;
    const std::uint32_t w = static_cast<std::uint32_t>(reg) & 0xFFFu;
    const std::uint32_t h = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    if (!w || !h) return {0, kMemorySize};
    const bool half = bits_per_pixel(psm) == 16;
    const std::uint32_t pw = psm == PSMT8 || psm == PSMT4 ? 128 : 64;
    const std::uint32_t ph = psm == PSMT4 ? 128 : psm == PSMT8 || half ? 64 : 32;
    const std::uint32_t lo = page_address(bp, bw, x, y, pw, ph);
    const std::uint32_t hi = page_address(bp, bw, x + w - 1, y + h - 1, pw, ph) + 8192;
    if (lo >= hi || hi > kMemorySize) return {0, kMemorySize};
    return {lo, hi};
}

// A cached download stands in for a fresh one only while the game reads the same rectangle every frame or so (the case the cache is
// for: the answer is then one frame old). A read of a rectangle last asked for longer ago than this waits for the real contents:
// Urban Reign reads its pause background once per pause, and the cache gave it the picture of the pause before.
constexpr std::uint64_t kCacheFrames = 2;

std::mutex g_cache_mutex;
std::vector<CachedDownload> g_download_cache;
std::atomic<std::uint32_t> g_download_cache_count{0};
std::uint64_t g_cache_clock = 0;
DownloadKey g_shadow{};
// The GS-to-memory download the last TRXDIR seen by the emulation thread started, latched at that write as the GS does (the game may
// set up its next transfer's registers before it is done reading). None while that TRXDIR started no download: a rectangle set up
// where the GIF scan does not see it (REGLIST, PATH1 on the vector thread) then keeps the FIFO reading as full (download_left).
struct ShadowDownload {
    bool active = false;
    std::uint32_t w = 0, h = 0, psm = 0;
    std::uint64_t qwords = 0;  // the rectangle's size, a last part-filled quadword counted
    std::uint32_t reads = 0;   // read_image calls since (PS2_TRACE_DOWNLOADS)
};
ShadowDownload g_shadow_download{};

// `refresh`: the drawing thread's fresh copy after a cache hit (kDownloadAsync). It updates the data of an entry that is still there and keeps
// the frame the game asked in: stamped with the drawing thread's later frame, a read in the next frame would look like a same-frame re-read
// and wait; an entry an upload or copy removed meanwhile stays removed (the copy was read before that write).
void remember(const DownloadKey &key, const std::uint8_t *data, std::size_t bytes, bool refresh = false) {
    std::lock_guard lock(g_cache_mutex);
    auto it = std::find_if(g_download_cache.begin(), g_download_cache.end(), [&](const CachedDownload &c) { return c.key == key; });
    if (refresh) {
        if (it == g_download_cache.end()) return;
        it->data.assign(data, data + bytes);
        return;
    }
    if (it == g_download_cache.end()) {
        if (g_download_cache.size() >= 16)
            g_download_cache.erase(std::min_element(g_download_cache.begin(), g_download_cache.end(),
                                                    [](const CachedDownload &a, const CachedDownload &b) { return a.used < b.used; }));
        it = g_download_cache.insert(g_download_cache.end(), CachedDownload{key, {}, 0});
    }
    const auto [lo, hi] = transfer_vram_range(key.buf, key.pos, key.reg, true);
    it->data.assign(data, data + bytes);
    it->used = ++g_cache_clock;
    it->frame = frames_run();
    it->vram_lo = lo;
    it->vram_hi = hi;
    g_download_cache_count.store(static_cast<std::uint32_t>(g_download_cache.size()), std::memory_order_relaxed);
}

void forget(const DownloadKey &key) {
    std::lock_guard lock(g_cache_mutex);
    std::erase_if(g_download_cache, [&](const CachedDownload &c) { return c.key == key; });
    g_download_cache_count.store(static_cast<std::uint32_t>(g_download_cache.size()), std::memory_order_relaxed);
}

// Evict any cached GS->host download whose source VRAM range is overwritten by a host->local or local->local transfer.
// Games like Ratchet: Deadlocked use the GS as a hardware texture swizzler by repeatedly uploading textures into the
// same scratch VRAM slot and downloading them back; without invalidation, the cache returns the previous texture's pixels.
void invalidate_download_cache(std::uint32_t lo, std::uint32_t hi) {
    if (!g_download_cache_count.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(g_cache_mutex);
    std::erase_if(g_download_cache, [&](const CachedDownload &c) { return c.vram_lo < hi && lo < c.vram_hi; });
    g_download_cache_count.store(static_cast<std::uint32_t>(g_download_cache.size()), std::memory_order_relaxed);
}

#ifdef PS2_GPU
std::vector<std::pair<std::uint32_t, std::uint32_t>> g_seen_ranges;
std::uint32_t g_transfer_serial = 0, g_stale_first = 0, g_stale_bytes = 0;
bool g_transfer_stale = false;

void download_source(const State &s) {
    const std::uint32_t sbp = static_cast<std::uint32_t>(s.bitbltbuf) & 0x3FFFu, sbw = static_cast<std::uint32_t>(s.bitbltbuf >> 16) & 0x3Fu;
    const std::uint32_t spsm = static_cast<std::uint32_t>(s.bitbltbuf >> 24) & 0x3Fu;
    const std::uint32_t x = static_cast<std::uint32_t>(s.trxpos) & 0x7FFu, y = static_cast<std::uint32_t>(s.trxpos >> 16) & 0x7FFu;
    const std::uint32_t w = static_cast<std::uint32_t>(s.trxreg) & 0xFFFu, h = static_cast<std::uint32_t>(s.trxreg >> 32) & 0xFFFu;
    const bool half = bits_per_pixel(spsm) == 16;
    const std::uint32_t pw = spsm == PSMT8 || spsm == PSMT4 ? 128 : 64, ph = spsm == PSMT4 ? 128 : spsm == PSMT8 || half ? 64 : 32;
    const std::uint32_t first = page_address(sbp, sbw, x, y, pw, ph);
    const std::uint32_t end = page_address(sbp, sbw, x + w - 1, y + h - 1, pw, ph) + 8192;
    ++g_transfer_serial;
    g_transfer_stale = false;
    if (!w || !h || x + w > 2048 || y + h > 2048 || end > kMemorySize) {
        gpu::download(g_memory);
        return;
    }
    const std::pair<std::uint32_t, std::uint32_t> range{first, end - first};
    const bool seen = std::find(g_seen_ranges.begin(), g_seen_ranges.end(), range) != g_seen_ranges.end();
    // A download started ahead lands before the game's next read of the cache (read_image); when none can be started (every slot waits) the
    // rectangle is read now: ignoring that left the emulation's copy of it as it was, and the cached answer with it (issue #135, the bottom
    // half of Code: Veronica X's blurred picture stayed at the effect's first frame).
    if (queue::active() && seen && gpu::download_async(g_memory, first, end - first, g_transfer_serial)) {
        g_transfer_stale = true;
        g_stale_first = first;
        g_stale_bytes = end - first;
        return;
    }
    gpu::download(g_memory, first, end - first);
    if (seen) return;
    g_seen_ranges.push_back(range);
    if (g_seen_ranges.size() > 8) g_seen_ranges.erase(g_seen_ranges.begin());
}
#endif

void exact_download() {
#ifdef PS2_GPU
    if (!g_transfer_stale) return;
    g_transfer_stale = false;
    if (!gpu::finish_download(g_transfer_serial)) gpu::download(g_memory, g_stale_first, g_stale_bytes);
#endif
}

void transfer_pixel(std::uint32_t value) {
    const std::uint64_t buf = g_state.bitbltbuf, pos = g_state.trxpos, reg = g_state.trxreg;
    const std::uint32_t dbp = static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu;
    const std::uint32_t dbw = static_cast<std::uint32_t>(buf >> 48) & 0x3Fu;
    const std::uint32_t dpsm = static_cast<std::uint32_t>(buf >> 56) & 0x3Fu;
    const std::uint32_t dsax = static_cast<std::uint32_t>(pos >> 32) & 0x7FFu;
    const std::uint32_t dsay = static_cast<std::uint32_t>(pos >> 48) & 0x7FFu;
    const std::uint32_t rrw = static_cast<std::uint32_t>(reg) & 0xFFFu;
    const std::uint32_t rrh = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    if (!g_transfer.active || !rrw) return;
    write_pixel(dpsm, dbp, dbw, (dsax + g_transfer.x) & 0x7FFu, (dsay + g_transfer.y) & 0x7FFu, value);
    if (++g_transfer.x >= rrw) {
        g_transfer.x = 0;
        if (++g_transfer.y >= rrh) g_transfer.active = false;
    }
}

std::uint8_t g_carry[4];
std::size_t g_carried = 0;

// rawdanger-recomp (v0.10.29, docs/UI.md "The game's font"): uploads kept for the window. The GPU renderer keeps no CPU copy of the
// graphics memory, so the host could not read the game's own pictures there; the uploads into the blocks PS2_KEEP_UPLOADS names (hex,
// "370F,390F,371F": Raw Danger's font sheet and the palettes it is written with) are copied here as they pass, in raster order, onto a
// canvas per block (index or colour per pixel), for ps2::kept_upload.
namespace keep {
struct Canvas { std::uint32_t psm = 0, width = 0, height = 0; std::vector<std::uint32_t> px; std::uint64_t serial = 0; };
std::mutex g_mutex;
std::map<std::uint64_t, Canvas> g_canvas;   // by block and buffer width (bp << 8 | bw): a block can hold pictures of several widths in turn
std::uint64_t g_key = 0;
std::vector<std::uint32_t> g_blocks = [] {
    std::vector<std::uint32_t> v;
    if (const char *e = std::getenv("PS2_KEEP_UPLOADS"))
        for (const char *p = e; *p;) {
            char *end = nullptr;
            const unsigned long b = std::strtoul(p, &end, 16);
            if (end == p) break;
            v.push_back(static_cast<std::uint32_t>(b));
            p = *end == ',' ? end + 1 : end;
        }
    return v;
}();
bool g_active = false;
std::uint32_t g_bp = 0, g_x = 0, g_y = 0, g_sx = 0, g_sy = 0, g_w = 0, g_h = 0, g_bits = 0;
std::uint64_t g_serial = 0;
void begin(const State &s) {
    g_active = false;
    if (g_blocks.empty()) return;
    const std::uint64_t buf = s.bitbltbuf;
    const std::uint32_t dbp = static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu;
    if (std::find(g_blocks.begin(), g_blocks.end(), dbp) == g_blocks.end()) return;
    const std::uint32_t psm = static_cast<std::uint32_t>(buf >> 56) & 0x3Fu, bits = bits_per_pixel(psm);
    if (bits != 4 && bits != 8 && bits != 32) return;
    g_bp = dbp, g_bits = bits, g_x = g_y = 0;
    g_sx = static_cast<std::uint32_t>(s.trxpos >> 32) & 0x7FFu, g_sy = static_cast<std::uint32_t>(s.trxpos >> 48) & 0x7FFu;
    g_w = static_cast<std::uint32_t>(s.trxreg) & 0xFFFu, g_h = static_cast<std::uint32_t>(s.trxreg >> 32) & 0xFFFu;
    if (!g_w || !g_h || g_sx + g_w > 2048 || g_sy + g_h > 2048) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_key = static_cast<std::uint64_t>(dbp) << 8 | ((buf >> 48) & 0x3Fu);
    Canvas &c = g_canvas[g_key];
    const std::uint32_t width = std::max<std::uint32_t>(64u * std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu), g_sx + g_w);
    const std::uint32_t height = std::max(c.height, g_sy + g_h);
    if (c.psm != psm || c.width != width || c.height != height) {
        std::vector<std::uint32_t> grown(static_cast<std::size_t>(width) * height, 0u);
        if (c.psm == psm)
            for (std::uint32_t y = 0; y < std::min(c.height, height); ++y)
                for (std::uint32_t x = 0; x < std::min(c.width, width); ++x) grown[static_cast<std::size_t>(y) * width + x] = c.px[static_cast<std::size_t>(y) * c.width + x];
        c.px = std::move(grown), c.psm = psm, c.width = width, c.height = height;
    }
    g_active = true;
}
void data(const std::uint8_t *bytes, std::size_t n) {
    if (!g_active) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    Canvas &c = g_canvas[g_key];
    for (std::size_t bit = 0; bit + g_bits <= n * 8 && g_active; bit += g_bits) {
        std::uint32_t v = 0;
        if (g_bits == 4) v = (bytes[bit / 8] >> (bit & 4)) & 15u;
        else std::memcpy(&v, bytes + bit / 8, g_bits / 8);
        c.px[static_cast<std::size_t>(g_sy + g_y) * c.width + g_sx + g_x] = v;
        if (++g_x >= g_w) {
            g_x = 0;
            if (++g_y >= g_h) g_active = false, c.serial = ++g_serial;
        }
    }
}
}

void feed_image(const std::uint8_t *data, std::size_t bytes) {
#ifdef PS2_GPU
    if (gpu_on() && (g_state.trxdir & 3u) == 0) gpu::image_data(data, bytes);
#endif
    if (keep::g_active) [[unlikely]] keep::data(data, bytes);
    if (!cpu_raster()) return;
    if (!g_transfer.active || (g_state.trxdir & 3u) != 0) return;
    const std::uint32_t psm = static_cast<std::uint32_t>(g_state.bitbltbuf >> 56) & 0x3Fu;
    const std::uint32_t bits = bits_per_pixel(psm);
    if (bits == 24) {
        for (std::size_t i = 0; i < bytes && g_transfer.active; ++i) {
            g_carry[g_carried++] = data[i];
            if (g_carried == 3) {
                transfer_pixel(g_carry[0] | (g_carry[1] << 8) | (g_carry[2] << 16));
                g_carried = 0;
            }
        }
        return;
    }
    for (std::size_t bit = 0; bit + bits <= bytes * 8 && g_transfer.active; bit += bits) {
        std::uint32_t v = 0;
        if (bits == 4) v = (data[bit / 8] >> (bit & 4)) & 15u;
        else std::memcpy(&v, data + bit / 8, bits / 8);
        transfer_pixel(v);
    }
}

void local_copy() {
    const std::uint64_t buf = g_state.bitbltbuf, pos = g_state.trxpos, reg = g_state.trxreg;
    const std::uint32_t sbp = static_cast<std::uint32_t>(buf) & 0x3FFFu, sbw = static_cast<std::uint32_t>(buf >> 16) & 0x3Fu, spsm = static_cast<std::uint32_t>(buf >> 24) & 0x3Fu;
    const std::uint32_t dbp = static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, dbw = static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, dpsm = static_cast<std::uint32_t>(buf >> 56) & 0x3Fu;
    const std::uint32_t ssax = static_cast<std::uint32_t>(pos) & 0x7FFu, ssay = static_cast<std::uint32_t>(pos >> 16) & 0x7FFu;
    const std::uint32_t dsax = static_cast<std::uint32_t>(pos >> 32) & 0x7FFu, dsay = static_cast<std::uint32_t>(pos >> 48) & 0x7FFu;
    const std::uint32_t rrw = static_cast<std::uint32_t>(reg) & 0xFFFu, rrh = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    // TRXPOS.DIR (bits 59..60) selects the GS pixel-transmission scan order for overlapping copies;
    // it does NOT flip or mirror the copied rectangle (dst(x, y) always receives src(x, y)).
    // Buffering the source rectangle first already preserves overlap semantics without flipping.
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(rrw) * rrh);
    for (std::uint32_t y = 0; y < rrh; ++y)
        for (std::uint32_t x = 0; x < rrw; ++x)
            pixels[y * rrw + x] = read_pixel(spsm, sbp, sbw, (ssax + x) & 0x7FFu, (ssay + y) & 0x7FFu);
    for (std::uint32_t y = 0; y < rrh; ++y)
        for (std::uint32_t x = 0; x < rrw; ++x)
            write_pixel(dpsm, dbp, dbw, (dsax + x) & 0x7FFu, (dsay + y) & 0x7FFu, pixels[y * rrw + x]);
}

// The colours a TEX0 loads, from g_memory into g_state.clut.
void read_clut(std::uint64_t tex0) {
    const std::uint32_t cbp = static_cast<std::uint32_t>(tex0 >> 37) & 0x3FFFu;
    const std::uint32_t psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu;
    // The CLUT is a 32-bit container even when TEX0.CPSM says 24-bit: the
    // hardware reads palette entries as 32-bit words (PCSX2 GSClut.cpp reads
    // CPSM 24/32 identically as 32-bit). Masking to 24 bits here strips the
    // alpha byte the game uploads (0x7f), so every indexed CPSM=1 draw blends
    // against alpha 0 — the Hitz 2002 gray-silhouette failure.
    const std::uint32_t cpsm_raw = static_cast<std::uint32_t>(tex0 >> 51) & 0xFu;
    const std::uint32_t cpsm = (cpsm_raw == 0 || cpsm_raw == PSMCT24) ? PSMCT32 : cpsm_raw;
    const std::uint32_t csm = static_cast<std::uint32_t>(tex0 >> 55) & 1u;
    const std::uint32_t csa = static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu;
    const bool eight = psm == PSMT8 || psm == PSMT8H;
    const std::uint32_t entries = eight ? 256u : 16u;
    const std::uint32_t texclut = static_cast<std::uint32_t>(g_state.texclut);
    for (std::uint32_t i = 0; i < entries; ++i) {
        std::uint32_t x, y;
        if (csm) {
            const std::uint32_t cbw = texclut & 0x3Fu, cou = (texclut >> 6) & 0x3Fu, cov = (texclut >> 12) & 0x3FFu;
            x = cou * 16 + i;
            y = cov;
            const std::uint32_t c = read_pixel(cpsm == 0 ? PSMCT32 : cpsm, cbp, cbw, x, y);
            const std::uint32_t slot = (csa * 16 + i) & 511u;
            g_state.clut[slot] = c;
            continue;
        }
        if (eight) {
            const std::uint32_t j = (i & ~0x18u) | ((i & 0x08u) << 1) | ((i & 0x10u) >> 1);
            x = j & 15u;
            y = j >> 4;
        } else {
            x = i & 7u;
            y = i >> 3;
        }
        const std::uint32_t c = read_pixel(cpsm == 0 ? PSMCT32 : cpsm, cbp, 1, x, y);
        const std::uint32_t slot = eight ? i : ((csa & 15u) * 16u + i) & 255u;
        g_state.clut[slot] = c;
    }
}

void load_clut(std::uint64_t tex0) {
    const std::uint32_t cld = static_cast<std::uint32_t>(tex0 >> 61) & 7u;
    std::uint32_t &cbp0 = g_clut_cbp[0], &cbp1 = g_clut_cbp[1];
    const std::uint32_t cbp = static_cast<std::uint32_t>(tex0 >> 37) & 0x3FFFu;
    const std::uint32_t before0 = cbp0, before1 = cbp1;
    bool skipped = false;
    switch (cld) {
    case 0: skipped = true; break;
    case 1: break;
    case 2: cbp0 = cbp; break;
    case 3: cbp1 = cbp; break;
    case 4: if (cbp0 == cbp) skipped = true; cbp0 = cbp; break;
    case 5: if (cbp1 == cbp) skipped = true; cbp1 = cbp; break;
    default: skipped = true; break;
    }
    if (trace::traced(trace::g_frame))
        std::fprintf(stderr, "[gs-clut] f%llu after #%llu tex0 %016llX cld %u cbp %X csa %llu csm %llu cpsm %llX psm %llX | cbp0 %X cbp1 %X | %s\n", static_cast<unsigned long long>(trace::g_frame),
                     static_cast<unsigned long long>(trace::g_number), static_cast<unsigned long long>(tex0), cld, cbp, static_cast<unsigned long long>((tex0 >> 56) & 0x1Fu),
                     static_cast<unsigned long long>((tex0 >> 55) & 1u), static_cast<unsigned long long>((tex0 >> 51) & 0xFu), static_cast<unsigned long long>((tex0 >> 20) & 0x3Fu), before0, before1,
                     skipped ? "skipped" : "loaded");
    if (skipped) return;
#ifdef PS2_GPU
    if (gpu_on()) gpu::load_clut(tex0, g_state.texclut);
#endif
    if (cpu_raster()) read_clut(tex0);
}

}

std::uint8_t *memory() { return g_memory; }

void swizzle_tables(std::vector<std::uint32_t> &out) {
    out.clear();
    for (auto &row : g_off32) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_offz32) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_off16) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_off16s) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_offz16) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_offz16s) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_off8) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_off4) out.insert(out.end(), std::begin(row), std::end(row));
}

// The base pointer (in 256-byte blocks) and buffer width of mip levels 0 to 6 (GS User's Manual: TEX0, TEX1 MTBA, MIPTBP1/2; docs/mipmap.md).
// MIPTBP1 holds levels 1 to 3 and MIPTBP2 levels 4 to 6, each as a 14-bit base pointer and a 6-bit width, 20 bits a level.
// With MTBA = 1 the chip works out levels 1 to 3 itself; the rule used here (each level right after the one before, the buffer width halved)
// is the natural packing and a guess in its details: the manual's restrictions on that mode are not checked.
void mip_levels(const Context &c, std::uint32_t bp[7], std::uint32_t bw[7]) {
    bp[0] = static_cast<std::uint32_t>(c.tex0) & 0x3FFFu;
    bw[0] = static_cast<std::uint32_t>(c.tex0 >> 14) & 0x3Fu;
    for (int n = 1; n <= 6; ++n) {
        const std::uint64_t r = n <= 3 ? c.miptbp1 : c.miptbp2;
        const int shift = ((n - 1) % 3) * 20;
        bp[n] = static_cast<std::uint32_t>(r >> shift) & 0x3FFFu;
        bw[n] = static_cast<std::uint32_t>(r >> (shift + 14)) & 0x3Fu;
    }
    if (!((c.tex1 >> 9) & 1u)) return;
    const std::uint32_t psm = static_cast<std::uint32_t>(c.tex0 >> 20) & 0x3Fu;
    const std::uint32_t tw = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 26) & 0xFu, 10u), th = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 30) & 0xFu, 10u);
    for (std::uint32_t n = 1; n <= 3; ++n) {
        const std::uint32_t w = 1u << (tw > n - 1 ? tw - (n - 1) : 0u), h = 1u << (th > n - 1 ? th - (n - 1) : 0u);
        const std::uint32_t bytes = w * h * bits_per_pixel(psm) / 8u;
        bp[n] = (bp[n - 1] + std::max(1u, (bytes + 255u) / 256u)) & 0x3FFFu;
        bw[n] = std::max(1u, bw[n - 1] / 2u);
    }
}

std::uint32_t address32(std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y) {
    return wrap(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]);
}

std::uint32_t address_z32(std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y) {
    return wrap(page_address(bp, bw, x, y, 64, 32) + g_offz32[y & 31][x & 63]);
}

std::uint32_t address32_page_row(std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y, const std::uint32_t *&offsets) {
    offsets = g_off32[y & 31];
    return page_address(bp, bw, x, y, 64, 32);
}

std::uint32_t read_pixel(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y) {
    switch (psm) {
    case PSMCT32: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]);
    case PSMCT24: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]) & 0xFFFFFFu;
    case PSMZ32: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_offz32[y & 31][x & 63]);
    case PSMZ24: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_offz32[y & 31][x & 63]) & 0xFFFFFFu;
    case PSMCT16: return get<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_off16[y & 63][x & 63]);
    case PSMCT16S: return get<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_off16s[y & 63][x & 63]);
    case PSMZ16: return get<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_offz16[y & 63][x & 63]);
    case PSMZ16S: return get<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_offz16s[y & 63][x & 63]);
    case PSMT8: return get<std::uint8_t>(page_address(bp, bw, x, y, 128, 64) + g_off8[y & 63][x & 127]);
    case PSMT4: {
        const std::uint32_t n = g_off4[y & 127][x & 127];
        const std::uint8_t b = get<std::uint8_t>(page_address(bp, bw, x, y, 128, 128) + n / 2);
        return (n & 1u) ? b >> 4 : b & 15u;
    }
    case PSMT8H: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]) >> 24;
    case PSMT4HL: return (get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]) >> 24) & 15u;
    case PSMT4HH: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]) >> 28;
    default: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]);
    }
}

void write_pixel(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y, std::uint32_t value) {
    switch (psm) {
    case PSMCT32: put<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63], value); break;
    case PSMZ32: put<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_offz32[y & 31][x & 63], value); break;
    case PSMCT24: {
        const std::uint32_t a = page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63];
        put<std::uint32_t>(a, (get<std::uint32_t>(a) & 0xFF000000u) | (value & 0xFFFFFFu));
        break;
    }
    case PSMZ24: {
        const std::uint32_t a = page_address(bp, bw, x, y, 64, 32) + g_offz32[y & 31][x & 63];
        put<std::uint32_t>(a, (get<std::uint32_t>(a) & 0xFF000000u) | (value & 0xFFFFFFu));
        break;
    }
    case PSMCT16: put<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_off16[y & 63][x & 63], static_cast<std::uint16_t>(value)); break;
    case PSMCT16S: put<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_off16s[y & 63][x & 63], static_cast<std::uint16_t>(value)); break;
    case PSMZ16: put<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_offz16[y & 63][x & 63], static_cast<std::uint16_t>(value)); break;
    case PSMZ16S: put<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_offz16s[y & 63][x & 63], static_cast<std::uint16_t>(value)); break;
    case PSMT8: put<std::uint8_t>(page_address(bp, bw, x, y, 128, 64) + g_off8[y & 63][x & 127], static_cast<std::uint8_t>(value)); break;
    case PSMT4: {
        const std::uint32_t n = g_off4[y & 127][x & 127];
        const std::uint32_t a = page_address(bp, bw, x, y, 128, 128) + n / 2;
        std::uint8_t b = get<std::uint8_t>(a);
        b = (n & 1u) ? static_cast<std::uint8_t>((b & 0x0Fu) | ((value & 15u) << 4)) : static_cast<std::uint8_t>((b & 0xF0u) | (value & 15u));
        put<std::uint8_t>(a, b);
        break;
    }
    case PSMT8H: {
        const std::uint32_t a = page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63];
        put<std::uint32_t>(a, (get<std::uint32_t>(a) & 0x00FFFFFFu) | (value << 24));
        break;
    }
    case PSMT4HL: {
        const std::uint32_t a = page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63];
        put<std::uint32_t>(a, (get<std::uint32_t>(a) & 0xF0FFFFFFu) | ((value & 15u) << 24));
        break;
    }
    case PSMT4HH: {
        const std::uint32_t a = page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63];
        put<std::uint32_t>(a, (get<std::uint32_t>(a) & 0x0FFFFFFFu) | ((value & 15u) << 28));
        break;
    }
    default: put<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63], value); break;
    }
}

// Another renderer than the painter and the software one (backend.hpp): PS2_GS=<its name>.
std::atomic<const Backend *> g_backend{nullptr};
bool g_backend_open = false;
static const Backend *g_offered = nullptr;
static std::uint32_t g_backend_scale = 1;
static std::uint32_t g_scale_beyond = 0;  // the resolution asked for when it is more than the painter takes: the other renderer gets it again

void offer(const Backend &backend) { g_offered = &backend; }
const char *offered_backend() { return g_offered ? g_offered->name : nullptr; }

// The graphics API the other renderer is told when it was chosen at the start because the classic one has no real graphics chip here (init):
// Direct3D 11. Empty: it was chosen by PS2_GS or keys.ini, and PS2_GS_API or its own automatic choice picks.
static std::string g_automatic_api;
bool backend_automatic() { return !g_automatic_api.empty(); }  // host/window.cpp: the note in the title bar

// The other renderer lost its graphics device. It says so on the drawing thread, in the middle of its work, so this only
// notes it; the emulation thread asks at every vertical blank and changes to the classic renderer at the next safe point (quick_keys.inc).
static std::atomic<bool> g_backend_lost{false};
static std::atomic<void (*)(const char *)> g_backend_stays{nullptr};

static void backend_lost(const char *why, void (*stays)(const char *why)) {
    std::fprintf(stderr, "[gs] the classic renderer takes over: %s\n", why);
    g_backend_stays.store(stays);
    g_backend_lost.store(true);
}

bool backend_is_lost() { return g_backend_lost.load(std::memory_order_relaxed); }

bool leave_lost_backend(std::string &why) {
    if (!g_backend_lost.exchange(false) || !backend_on()) return true;  // the player changed it in the meantime
    if (use_backend(false, why)) return true;
    if (void (*stays)(const char *) = g_backend_stays.load()) stays(("The graphics device is lost and the classic renderer could not take over: " + why).c_str());
    return false;
}

static bool backend_stats() {
    static const bool on = !os::env("PS2_GS_STATS").empty();
    return on;
}

// PS2_GS_API=auto|d3d11|d3d12|vulkan, PS2_GS_CACHE=<folder> for its compiled shaders (next to the quick saves unless set)
static bool open_offered(std::uint32_t scale) {
    const Backend *b = g_offered;
    BackendOptions options;
    options.api = os::env("PS2_GS_API");
    if (options.api.empty()) options.api = g_automatic_api.empty() ? "auto" : g_automatic_api;
    options.cache_folder = os::env("PS2_GS_CACHE");
    if (options.cache_folder.empty()) options.cache_folder = quick_folder("gs-cache");
    if (!options.cache_folder.empty()) {
        std::error_code error;
        std::filesystem::create_directories(os::path(options.cache_folder), error);
        if (error) options.cache_folder.clear();
    }
    g_backend_scale = std::clamp<std::uint32_t>(scale, 1u, b->max_scale);
    options.scale = static_cast<float>(g_backend_scale);
    options.widescreen = g_options.widescreen;
    if (const std::string blend = os::env("PS2_GS_BLEND"); !blend.empty()) options.blending = std::clamp(std::atoi(blend.c_str()), 0, 5);
    options.fixes = os::env("PS2_GS_FIXES");
    options.stats = backend_stats();
    options.lost = backend_lost;
    const auto start = std::chrono::steady_clock::now();
    if (b->open(options)) {
        g_backend_open = true;
        set_video_scale(g_backend_scale);
        std::fprintf(stderr, "[gs] drawing with %s's renderer (%s, %gx), opened in %.0f ms\n", b->name, options.api.c_str(), static_cast<double>(options.scale),
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        return true;
    }
    std::fprintf(stderr, "[gs] %s's renderer (%s) could not start, the painter draws\n", b->name, options.api.c_str());
    return false;
}

const Backend *open_backend() {
    if (open_offered(static_cast<std::uint32_t>(std::max(std::atoi(os::env("PS2_SCALE").c_str()), 1)))) return g_offered;
    g_backend.store(nullptr);
#ifdef PS2_GPU
    if (!gpu::init(gpu::Mode::primary)) std::fprintf(stderr, "[gs] WebGPU unavailable, using the software renderer\n");
#endif
    return nullptr;
}

// What the display circuits read at this moment, with the field the picture is for (emulation thread). Our SetGsCrt does not write
// SMODE1 and SYNCV as the BIOS does; a renderer that tells the video mode by them gets the BIOS's values.
//
// `field` is the one the coming vertical blank begins, which is what PCSX2's core hands its renderer. But the console swaps CSR's FIELD
// about 3.5 lines after the blank begins (3 in PAL; PCSX2's Counters.cpp), and we swap it at the blank itself. A game that reads it
// at the blank (the kernel's SetVSyncFlag, which sceGsSyncV uses, writes CSR into the game's memory right then) is told the old field
// on the console and the new one here, so it draws each picture for the other field. A renderer that weaves the fields (field mode,
// SMODE2.FFMD) then puts every line pair the wrong way round: Gran Turismo 4's fixed texts break into lines. So when the game's last
// read came that early, the renderer gets the field the game was told. The painter does not weave and never asks.
static PrivRegs priv_regs(bool field) {
    field = field != g_field_read_early;
    PrivRegs r{g_pmode, g_smode1, g_smode2, g_srfsh, g_synch1, g_synch2, g_syncv, g_dispfb[0], g_display[0], g_dispfb[1], g_display[1], g_extbuf, g_extdata, g_extwrite, g_bgcolor, field};
    const std::uint32_t mode = hw::crt_mode();
    const bool pal = mode == 3u || (mode < 2u && g_options.pal);
    if (!r.smode1) {
        const std::uint64_t lc = mode == 0x51u || mode == 0x52u ? 22 : 32, cmod = mode >= 0x50u ? 0 : pal ? 3 : 2;  // GS manual, SMODE1
        r.smode1 = 4u | (lc << 3) | (cmod << 13);
    }
    if (!r.syncv) r.syncv = (pal ? 0x00A9000502101400ull : 0x00C7800601A01800ull) | ((r.smode2 & 1u) ? 1u : pal ? 4u : 2u);  // an odd front porch: interlaced
    return r;
}

// PS2_GS_STATS=1: every 60 vertical blanks, per frame: the graphics chip's time, the drawing thread's processor time (with one thread: all
// of the program's), draws and downloads. With the painter only the processor time (it has PS2_GPU_LIVE_TIME for the chip).
static void frame_stats(const Backend *b) {
    if (!backend_stats()) return;
    static std::uint32_t frames = 0;
    static double cpu = hitch::thread_cpu_ms(), chip = 0;
    static BackendStats last{};
    BackendStats now{};
    if (b) {
        now = b->stats();
        chip += now.chip_ms;
    }
    if (++frames < 60) return;
    const double cpu_now = hitch::thread_cpu_ms();
    if (!b) std::fprintf(stderr, "[gs-stats] frame %llu: drawing thread %.2f ms a frame (painter)\n", static_cast<unsigned long long>(frame_count()), (cpu_now - cpu) / frames);
    else std::fprintf(stderr, "[gs-stats] frame %llu: chip %.2f ms, drawing thread %.2f ms, %.0f draws, %.1f downloads a frame\n", static_cast<unsigned long long>(frame_count()),
                 chip / frames, (cpu_now - cpu) / frames, static_cast<double>(now.draws - last.draws) / frames, static_cast<double>(now.reads - last.reads) / frames);
    frames = 0, chip = 0, cpu = cpu_now, last = now;
}

static bool g_backend_vsynced = false;  // the picture of the coming vertical blank is made already (a present or a read picture just before it)

// The renderer makes (and, with a window, shows) a picture once per vertical blank: at the present or the read of the picture right before
// it, so the picture belongs to that frame as the painter's does, else at the blank itself.
static void backend_vsync(const Backend &b, const PrivRegs &r) {
    if (g_backend_vsynced) return;
    g_backend_vsynced = true;
    if (trace_display()) [[unlikely]] {
        static PrivRegs shown{};
        PrivRegs now = r;
        now.field = 0;
        if (std::memcmp(&now, &shown, sizeof now))
            std::fprintf(stderr, "[gs] display pmode %llX smode1 %llX smode2 %llX syncv %llX fb1 %llX disp1 %llX fb2 %llX disp2 %llX extwrite %llX bgcolor %llX\n",
                         static_cast<unsigned long long>(r.pmode), static_cast<unsigned long long>(r.smode1), static_cast<unsigned long long>(r.smode2),
                         static_cast<unsigned long long>(r.syncv), static_cast<unsigned long long>(r.dispfb1), static_cast<unsigned long long>(r.display1),
                         static_cast<unsigned long long>(r.dispfb2), static_cast<unsigned long long>(r.display2), static_cast<unsigned long long>(r.extwrite),
                         static_cast<unsigned long long>(r.bgcolor));
        shown = now;
    }
    b.set_widescreen(g_options.widescreen);
    b.vsync(r);
    frame_stats(&b);
    // PS2_GS_SCALE_EVERY=<n>, for tests: another resolution every n pictures, always the same list, 1x often in it
    static const std::uint32_t every = static_cast<std::uint32_t>(std::max(std::atoi(os::env("PS2_GS_SCALE_EVERY").c_str()), 0));
    if (every) [[unlikely]] {
        static std::uint32_t pictures = 0, seed = 1;
        if (++pictures % every == 0) {
            seed = seed * 1103515245u + 12345u;
            const std::uint32_t pick = seed >> 16;
            set_video_scale(pick & 1u ? 1u : 1u + (pick >> 1) % b.max_scale);
        }
    }
    // the resolution the quick menu asks for: from the next picture on
    if (const std::uint32_t wanted = std::clamp<std::uint32_t>(video_scale(), 1u, b.max_scale); wanted != g_backend_scale) {
        g_backend_scale = b.set_scale(wanted);
        set_video_scale(g_backend_scale);
        std::fprintf(stderr, "[gs] resolution switched to %ux\n", g_backend_scale);
    }
}

void init() {
    static bool built = false;
    if (built) return;
    build_tables();
    built = true;
    // Run-ahead rewinds the CPU painter's own VRAM. A card's commands and private memory cannot be rolled back with it.
    if (g_options.run_ahead || g_options.netplay_enabled) return;
    const std::string chosen = os::env("PS2_GS");
    if (const int scale = std::atoi(os::env("PS2_SCALE").c_str()); scale > 4) g_scale_beyond = static_cast<std::uint32_t>(scale);
    if (g_offered && chosen == g_offered->name) {
        g_backend.store(g_offered);  // opened on the drawing thread, with the window if there is one (attach_window) or at its first use
        return;
    }
    if (chosen == "pcsx2") std::fprintf(stderr, "[gs] PS2_GS=pcsx2: this program was built without that renderer, the painter draws\n");
#ifdef PS2_GPU
    const char *backend = std::getenv("PS2_GS");
    // PS2_GS=classic is the painter, as gpu (the word keys.ini and the quick menu use)
    const gpu::Mode wanted = !backend || std::strcmp(backend, "gpu") == 0 || chosen == "classic" || chosen == "pcsx2" ? gpu::Mode::primary
                             : std::strcmp(backend, "both") == 0                                                       ? gpu::Mode::mirror
                                                                                                                          : gpu::Mode::off;
#ifdef _WIN32
    // Nobody set PS2_GS (keys.ini's "renderer = pcsx2" sets it; "classic" does not) and the other renderer is in the program: the painter takes
    // only a real graphics chip first. Some PCs have none for Direct3D 12 or Vulkan (an old GeForce driver, an Intel HD 4000; issues
    // #150 and #151), and the painter on Direct3D's software adapter (WARP) crawls. PCSX2's renderer also draws with Direct3D 11, which such chips
    // have: it draws then, for this run only (keys.ini is not touched, the quick menu can still change it). If Direct3D 11 also has no real
    // chip, the painter takes what there is, as before. PS2_GS=classic keeps the painter on any PC.
    if (g_offered && chosen.empty() && wanted == gpu::Mode::primary) {
        if (gpu::init_hardware_only(wanted)) return;
        std::string adapter;
        if (gpu::hardware_d3d11(adapter)) {
            g_automatic_api = "d3d11";
            std::fprintf(stderr, "[gs] the classic renderer has no real graphics chip on this PC (only a software adapter or none on Direct3D 12 and Vulkan): "
                                 "PCSX2's renderer draws instead, with Direct3D 11 on %s (PS2_GS=classic keeps the classic one)\n",
                         adapter.c_str());
            g_backend.store(g_offered);  // opened on the drawing thread, as when PS2_GS chose it
            return;
        }
        std::fprintf(stderr, "[gs] Direct3D 11 has no real graphics chip either: the classic renderer takes what there is\n");
    }
#endif
    if (wanted != gpu::Mode::off && !gpu::init(wanted)) std::fprintf(stderr, "[gs] WebGPU unavailable, using the software renderer\n");
#endif
}

void render_reset() {
#ifdef PS2_GPU
    g_seen_ranges.clear();
    g_transfer_stale = false;
#endif
    init();
    std::memset(&g_state, 0, sizeof g_state);
    std::memset(g_memory, 0, sizeof g_memory);
    ++g_setup_generation;
    g_transfer = Transfer{};
    g_primitives = 0;
    raster::reset();
    if (const Backend *b = backend()) b->reset(true);
}

// A reset through CSR clears the drawing environment, not just the vertex queue,
// as PCSX2 does: Downhill Domination's movie player leaves SCANMSK set for it.
void soft_reset() {
    std::uint32_t clut[512];
    std::memcpy(clut, g_state.clut, sizeof clut);
    std::memset(&g_state, 0, sizeof g_state);
    std::memcpy(g_state.clut, clut, sizeof clut);
    ++g_setup_generation;
    if (const Backend *b = backend()) b->reset(false);
}

void reset() {
    g_shadow = DownloadKey{};
    g_shadow_download = ShadowDownload{};
    {
        std::lock_guard lock(g_cache_mutex);
        g_download_cache.clear();
        g_download_cache_count.store(0, std::memory_order_relaxed);
    }
    g_csr = 0x551B4000ull;
    g_imr = 0x7F00ull;
    g_finish_pending = 0;
    g_finish_queued = 0;
    if (queue::active()) queue::post(queue::kReset, 0, 0, nullptr, 0);
    else render_reset();
}

// Draw trace, to find which draws make a part of the picture (docs/gow2-shadows.md, "The draw trace"):
// PS2_TRACE_DRAWS=<frame>[,<count>] prints the GS draws of <count> frames (default 1) from <frame> on, to stderr. A frame
// is the time from one vertical blank to the next, numbered like the --frames-dir pictures and --press (the numbers go on
// after --load-state); the draws of frame N first show in the picture of frame N+1 or later. Primitives in a row that draw
// with the same registers share one line: their numbers within the frame, how many, the box they cover, the first one's
// vertices (with the context's offset already taken off), then the registers, the context's XYOFFSET in pixels ("ofs x,y": a
// vertex's raw value is its printed one plus this) and the GIF path whose data drew it ("path 1" VU1 XGKICK, "2" VIF1 DIRECT,
// "3" GIF DMA). Every XYOFFSET write gets a [gs-ofs] line in order with the draws: which context, which path, the new offset.
// Image transfers into GS memory and copies inside it get a [gs-xfer] line.
// PS2_DRAW_RANGE=<first>,<last> draws only the primitives with those numbers in the traced frames and skips the others,
// to see what the frame looks like part way through; PS2_DRAW_SKIP=<first>,<last> skips just those, to see what they add.
// PS2_TRACE_PIXEL=<x>,<y> adds a [gs-pixel] line for every primitive of the traced frames that reaches that pixel (of any
// buffer): what became of it (drawn, or which test stopped it), the pixel and depth before and after (software renderer).
// Exact frame borders need one thread (--frames-dir or PS2_ONE_THREAD=1); with threads they can be off by a few draws.
namespace trace {

const char *spec() {
    static const char *value = std::getenv("PS2_TRACE_DRAWS");
    return value;
}

bool any() {  // read on first use, not when the program loads, so switches.txt can set it
    static const bool on = spec() != nullptr;
    return on;
}

std::uint64_t g_frame = 0;  // frame of the draws the render side is doing now
int g_path = 0;             // GIF path (1-3) of the data the render side is reading now (gif::render sets it; 0 before any)
std::uint64_t g_number = 0; // primitives so far in this frame
std::string g_state;        // registers of the line being collected
std::uint64_t g_first = 0, g_count = 0, g_line_frame = 0;
int g_x0, g_y0, g_x1, g_y1;
std::string g_vertices;

bool traced(std::uint64_t frame) {
    if (!spec()) [[likely]] return false;
    static const std::uint64_t from = std::strtoull(spec(), nullptr, 10);
    static const std::uint64_t count = std::strchr(spec(), ',') ? std::strtoull(std::strchr(spec(), ',') + 1, nullptr, 10) : 1;
    return frame >= from && frame < from + count;
}

void flush() {
    if (!g_count) return;
    std::fprintf(stderr, "[gs-draw] f%llu #%llu-%llu n%llu box %d,%d-%d,%d | %s| %s\n", static_cast<unsigned long long>(g_line_frame),
                 static_cast<unsigned long long>(g_first), static_cast<unsigned long long>(g_first + g_count - 1), static_cast<unsigned long long>(g_count), g_x0, g_y0,
                 g_x1, g_y1, g_vertices.c_str(), g_state.c_str());
    g_count = 0;
}

// An XYOFFSET write (A+D or REGLIST) in a traced frame: in order with the draws, so a sprite drawn with the offset before or after
// the one meant for it shows (issue #128).
void offset_set(int ctx, std::uint64_t value) {
    if (!traced(g_frame) || snapshot::speculating()) return;
    flush();
    std::fprintf(stderr, "[gs-ofs] f%llu after #%llu ctx%d path %d ofs %.4g,%.4g\n", static_cast<unsigned long long>(g_frame), static_cast<unsigned long long>(g_number), ctx,
                 g_path, static_cast<double>(value & 0xFFFFu) / 16.0, static_cast<double>((value >> 32) & 0xFFFFu) / 16.0);
}

void frame_start(std::uint64_t frame) {
    if (spec() && !snapshot::speculating()) flush();
    // rawdanger-recomp v0.10.32: PS2_GS_DUMP=FRAME,FILE writes the GS memory (4 MB, as the console has it: the GPU's copy taken
    // down first) when that frame starts, for reading a frame or depth buffer exactly (docs/DEBUG.md)
    if (static const char *dump = std::getenv("PS2_GS_DUMP"); dump && std::strchr(dump, ',') && !snapshot::speculating() &&
        frame == std::strtoull(dump, nullptr, 10)) {
#ifdef PS2_GPU
        if (gpu_on() && !cpu_raster()) gpu::download(g_memory);
#endif
        if (FILE *f = std::fopen(std::strchr(dump, ',') + 1, "wb")) {
            std::fwrite(g_memory, 1, kMemorySize, f);
            std::fclose(f);
            std::fprintf(stderr, "[gs] GS memory written to %s (frame %llu)\n", std::strchr(dump, ',') + 1, static_cast<unsigned long long>(frame));
        }
    }
    g_frame = frame;
    g_number = 0;
    raster::g_probe.on = false;
}

std::string registers(const State &s, std::uint64_t attr) {
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const auto u = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
    char line[1024];
    std::snprintf(line, sizeof line,
                  "prim %llu%s%s%s%s%s%s ctx%llu | FRAME fbp %llX fbw %llu psm %02llX fbmsk %08llX | ZBUF zbp %llX psm %02llX zmsk %llu | TEST ate %llu atst %llu aref %02llX"
                  " afail %llu date %llu datm %llu zte %llu ztst %llu | ALPHA a%llu b%llu c%llu d%llu fix %02llX pabe %llu fba %llu colclamp %llu | TEX0 tbp %llX tbw %llu"
                  " psm %02llX %llux%llu tcc %llu tfx %llu cbp %llX cpsm %02llX csm %llu csa %llu | TEX1 lcm %llu mxl %llu mmag %llu mmin %llu l %llu k %llu | CLAMP wms %llu"
                  " wmt %llu u %llu-%llu v %llu-%llu | TEXA ta0 %02llX aem %llu ta1 %02llX | dthe %llu dimx %016llX | scissor %llu,%llu-%llu,%llu scanmsk %llu ",
                  u(s.prim & 7u), (attr & 0x8u) ? " IIP" : "", (attr & 0x10u) ? " TME" : "", (attr & 0x20u) ? " FGE" : "", (attr & 0x40u) ? " ABE" : "",
                  (attr & 0x80u) ? " AA1" : "", (attr & 0x100u) ? " FST" : "", u((attr >> 9) & 1u), u(c.frame & 0x1FFu) * 32, u((c.frame >> 16) & 0x3Fu),
                  u((c.frame >> 24) & 0x3Fu), u(c.frame >> 32), u(c.zbuf & 0x1FFu) * 32, u(0x30u | ((c.zbuf >> 24) & 0xFu)), u((c.zbuf >> 32) & 1u), u(c.test & 1u),
                  u((c.test >> 1) & 7u), u((c.test >> 4) & 0xFFu), u((c.test >> 12) & 3u), u((c.test >> 14) & 1u), u((c.test >> 15) & 1u), u((c.test >> 16) & 1u),
                  u((c.test >> 17) & 3u), u(c.alpha & 3u), u((c.alpha >> 2) & 3u), u((c.alpha >> 4) & 3u), u((c.alpha >> 6) & 3u), u((c.alpha >> 32) & 0xFFu),
                  u(s.pabe & 1u), u(c.fba & 1u), u(s.colclamp & 1u), u(c.tex0 & 0x3FFFu), u((c.tex0 >> 14) & 0x3Fu), u((c.tex0 >> 20) & 0x3Fu),
                  1ull << ((c.tex0 >> 26) & 0xFu), 1ull << ((c.tex0 >> 30) & 0xFu), u((c.tex0 >> 34) & 1u), u((c.tex0 >> 35) & 3u), u((c.tex0 >> 37) & 0x3FFFu),
                  u((c.tex0 >> 51) & 0xFu), u((c.tex0 >> 55) & 1u), u((c.tex0 >> 56) & 0x1Fu), u(c.tex1 & 1u), u((c.tex1 >> 2) & 7u), u((c.tex1 >> 5) & 1u),
                  u((c.tex1 >> 6) & 7u), u((c.tex1 >> 19) & 3u), u((c.tex1 >> 32) & 0xFFFu), u(c.clamp & 3u), u((c.clamp >> 2) & 3u), u((c.clamp >> 4) & 0x3FFu),
                  u((c.clamp >> 14) & 0x3FFu), u((c.clamp >> 24) & 0x3FFu), u((c.clamp >> 34) & 0x3FFu), u(s.texa & 0xFFu), u((s.texa >> 15) & 1u),
                  u((s.texa >> 32) & 0xFFu), u(s.dthe & 1u), u(s.dimx), u(c.scissor & 0x7FFu), u((c.scissor >> 32) & 0x7FFu), u((c.scissor >> 16) & 0x7FFu),
                  u((c.scissor >> 48) & 0x7FFu), u(s.scanmsk & 3u));
    return line;
}

// PS2_DUMP_TEXAT=<n>,<path prefix>: at primitive <n> of the traced frame, writes the texture it uses (raw indices or colours,
// <prefix>_tex.pgm / .ppm) and the 256 palette entries the software renderer holds (<prefix>_clut.txt).
void dump_texture(const State &s, std::uint64_t attr, const char *spec) {
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const char *comma = std::strchr(spec, ',');
    if (!comma) return;
    const std::string prefix = comma + 1;
    const std::uint32_t tbp = static_cast<std::uint32_t>(c.tex0 & 0x3FFFu), tbw = static_cast<std::uint32_t>((c.tex0 >> 14) & 0x3Fu), psm = static_cast<std::uint32_t>((c.tex0 >> 20) & 0x3Fu);
    const std::uint32_t w = 1u << ((c.tex0 >> 26) & 0xFu), h = 1u << ((c.tex0 >> 30) & 0xFu);
    const bool indexed = psm == PSMT8 || psm == PSMT4;
    std::FILE *f = os::open((prefix + (indexed ? "_tex.pgm" : "_tex.ppm")).c_str(), "wb");
    if (f) {
        std::fprintf(f, indexed ? "P5\n%u %u\n255\n" : "P6\n%u %u\n255\n", w, h);
        for (std::uint32_t y = 0; y < h; ++y)
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::uint32_t v = read_pixel(psm, tbp, tbw, x, y);
                const std::uint8_t px[3] = {static_cast<std::uint8_t>(v), static_cast<std::uint8_t>(v >> 8), static_cast<std::uint8_t>(v >> 16)};
                std::fwrite(px, 1, indexed ? 1 : 3, f);
            }
        std::fclose(f);
    }
    f = os::open((prefix + "_clut.txt").c_str(), "wb");
    if (f) {
        for (int i = 0; i < 256; ++i) std::fprintf(f, "%02X %08X\n", i, s.clut[i]);
        std::fclose(f);
    }
}

// Called for every primitive; false: skip drawing it (PS2_DRAW_RANGE).
bool draw(const State &s, int needed) {
    if (!traced(g_frame)) [[likely]] return true;
    static const char *range = std::getenv("PS2_DRAW_RANGE");
    static const std::uint64_t first = range ? std::strtoull(range, nullptr, 10) : 0;
    static const std::uint64_t last = range && std::strchr(range, ',') ? std::strtoull(std::strchr(range, ',') + 1, nullptr, 10) : ~0ull;
    static const char *skip = std::getenv("PS2_DRAW_SKIP");
    static const std::uint64_t skip_first = skip ? std::strtoull(skip, nullptr, 10) : 1;
    static const std::uint64_t skip_last = skip && std::strchr(skip, ',') ? std::strtoull(std::strchr(skip, ',') + 1, nullptr, 10) : skip_first;
    const std::uint64_t n = g_number++;
    const bool show = n >= first && n <= last && !(skip && n >= skip_first && n <= skip_last);
    if (snapshot::speculating()) {  // keep draw-range selection, leave trace files and the current line alone
        raster::g_probe.on = false;
        return show;
    }
    if (static const char *vd = std::getenv("PS2_DUMP_VU1AT"); vd && std::strchr(vd, ',') && n == std::strtoull(vd, nullptr, 10)) ps2::vu::trace_dump(std::strchr(vd, ',') + 1);
    static const char *dump_at = std::getenv("PS2_DUMP_TEXAT");
    if (dump_at && n == std::strtoull(dump_at, nullptr, 10)) dump_texture(s, s.prmodecont & 1u ? s.prim : (s.prim & 7u) | (s.prmode & ~7ull), dump_at);
    raster::g_probe = raster::Probe{std::getenv("PS2_TRACE_PIXEL") != nullptr, g_frame, n};
    std::uint64_t attr = s.prim;
    if (!(s.prmodecont & 1u)) attr = (s.prim & 7u) | (s.prmode & ~7ull);
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const int ofx = static_cast<int>(c.xyoffset & 0xFFFFu), ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30);
    for (int i = 0; i < needed; ++i) {
        const int x = (static_cast<int>(s.queue[i].x) - ofx) >> 4, y = (static_cast<int>(s.queue[i].y) - ofy) >> 4;
        x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
    }
    if (static const char *tv = std::getenv("PS2_TRACE_VERTS"); tv && n >= std::strtoull(tv, nullptr, 10) && n <= (std::strchr(tv, ',') ? std::strtoull(std::strchr(tv, ',') + 1, nullptr, 10) : ~0ull)) {
        std::fprintf(stderr, "[gs-vert] f%llu #%llu", static_cast<unsigned long long>(g_frame), static_cast<unsigned long long>(n));
        for (int i = 0; i < needed; ++i) {
            const Vertex &v = s.queue[i];
            std::fprintf(stderr, " | %.3f %.3f %u %.5f %.5f %.5f", (static_cast<int>(v.x) - ofx) / 16.0, (static_cast<int>(v.y) - ofy) / 16.0, v.z, v.s, v.t, v.q);
        }
        std::fprintf(stderr, "\n");
    }
    std::string state = registers(s, attr);
    {
        char tail[80];
        std::snprintf(tail, sizeof tail, "| ofs %.4g,%.4g | path %d | vu1pc %X ", ofx / 16.0, ofy / 16.0, g_path, ps2::vu::g_trace_vu1_pc);
        state += tail;
    }
    if (g_count && state == g_state && n == g_first + g_count) {
        ++g_count;
        g_x0 = std::min(g_x0, x0), g_y0 = std::min(g_y0, y0), g_x1 = std::max(g_x1, x1), g_y1 = std::max(g_y1, y1);
    } else {
        flush();
        g_state.swap(state);
        g_first = n, g_count = 1, g_line_frame = g_frame;
        g_x0 = x0, g_y0 = y0, g_x1 = x1, g_y1 = y1;
        g_vertices.clear();
        for (int i = 0; i < needed; ++i) {
            const Vertex &v = s.queue[i];
            char text[192];
            std::snprintf(text, sizeof text, "v%d %.4g,%.4g z %X rgba %02X%02X%02X%02X stq %.4g,%.4g,%.4g uv %.4g,%.4g ", i, (static_cast<int>(v.x) - ofx) / 16.0,
                          (static_cast<int>(v.y) - ofy) / 16.0, v.z, v.r, v.g, v.b, v.a, v.s, v.t, v.q, v.u / 16.0, v.v / 16.0);
            g_vertices += text;
        }
    }
    return show;
}

void transfer(const State &s, std::uint64_t dir) {
    if (!traced(g_frame) || snapshot::speculating()) [[likely]] return;
    flush();
    const auto u = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
    const std::uint64_t b = s.bitbltbuf;
    std::fprintf(stderr, "[gs-xfer] f%llu after #%llu dir %llu | src bp %llX bw %llu psm %02llX at %llu,%llu | dst bp %llX bw %llu psm %02llX at %llu,%llu | %llux%llu\n",
                 u(g_frame), u(g_number), u(dir & 3u), u(b & 0x3FFFu), u((b >> 16) & 0x3Fu), u((b >> 24) & 0x3Fu), u(s.trxpos & 0x7FFu), u((s.trxpos >> 16) & 0x7FFu),
                 u((b >> 32) & 0x3FFFu), u((b >> 48) & 0x3Fu), u((b >> 56) & 0x3Fu), u((s.trxpos >> 32) & 0x7FFu), u((s.trxpos >> 48) & 0x7FFu), u(s.trxreg & 0xFFFu),
                 u((s.trxreg >> 32) & 0xFFFu));
}

}

// rawdanger-recomp: the cutscenes' black bars (Raw Danger draws them as two untextured opaque black sprites the width of the
// screen, 0-64 and 368-448 of 448): drawn at the opacity set_bar_opacity asks for (0: left out).
std::atomic<int> g_bar_opacity{[] { const char *v = std::getenv("PS2_BAR_OPACITY"); return v && *v ? std::clamp(std::atoi(v), 0, 100) : 100; }()};
// 0: not a bar, 1: a bar drawn blended (its opacity can be lowered), 2: a bar drawn without blending (only left out or kept)
[[gnu::noinline]] static int cinema_bar(const State &s) {
    std::uint64_t attr = s.prim;
    if (!(s.prmodecont & 1u)) attr = (s.prim & 7u) | (s.prmode & ~7ull);
    if (attr & 0x10u) return 0;   // textured
    const Vertex &a = s.queue[0], &b = s.queue[1];
    if (b.r | b.g | b.b) return 0;
    // v0.10.3: the bars as they slide in and out between play and a cutscene count too (thin, or fading in with alpha under 0x80):
    // only the finished bars were found, so "Cutscene bars: OFF" still showed them in every transition
    if (b.a < 0x10) return 0;
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const int ofx = static_cast<int>(c.xyoffset & 0xFFFFu), ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    const int x0 = (static_cast<int>(std::min(a.x, b.x)) - ofx) >> 4, x1 = (static_cast<int>(std::max(a.x, b.x)) - ofx) >> 4;
    const int y0 = (static_cast<int>(std::min(a.y, b.y)) - ofy) >> 4, y1 = (static_cast<int>(std::max(a.y, b.y)) - ofy) >> 4;
    if (x0 > 0 || x1 < 512) return 0;
    const bool bar = (y0 <= 0 && y1 >= 1 && y1 <= 120) || (y1 >= 400 && y0 >= 300 && y0 <= 447);
    if (!bar) return 0;
    return (attr & 0x40u) ? 1 : 2;
}

// rawdanger-recomp: when the cutscenes' bars were last drawn (steady clock, ms), for the follow camera to leave the cutscenes' own
// cameras alone (system.cpp, PS2_FREE_CAMERA); watched only while that asks for it
std::atomic<bool> g_watch_bars{false};
std::atomic<std::int64_t> g_bars_ms{0};
std::int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// rawdanger-recomp (v0.10.29, docs/UI.md "The HUD"): the dynamic HUD. Raw Danger draws its HUD after the last full-screen pass of a
// picture, into the 640-wide picture: the clothes' state ("Dry", the drops, the temperature arrow) as sprites in the bottom left, and the
// compass as a small 3D model in the bottom right, all from textures at blocks 0x3700 to 0x37FF (PS2_HUD_TEX=LO-HI, hex; the font sheet
// and the message windows lie elsewhere). The host says how visible it is (set_hud_fade, 0 to 128): those draws get their alpha scaled
// (the blended ones) or are left out below half (the others).
namespace hudfade {
std::atomic<int> g_alpha{128};
std::uint32_t g_lo = 0, g_hi = 0;
std::uint32_t g_font = 0, g_font_clut = 0;   // the game's font sheet in that range: only with this palette is it the HUD's ("Dry")
std::uint32_t g_text[4] = {};                // v0.10.45: sheets in that range that are texts only (the message windows' font)
bool g_read = false;
void read_env() {
    if (!g_read) {
        g_read = true;
        if (const char *v = std::getenv("PS2_HUD_TEX")) {
            char *end = nullptr;
            g_lo = static_cast<std::uint32_t>(std::strtoul(v, &end, 16));
            if (end && *end == '-') g_hi = static_cast<std::uint32_t>(std::strtoul(end + 1, nullptr, 16));
        }
        // PS2_HUD_FONT=SHEET:CLUT (hex): the font sheet the game also writes its texts with (the map screen's title, prompts, the
        // message windows); its letters are the HUD's only with the HUD's palette
        if (const char *v = std::getenv("PS2_HUD_FONT")) {
            char *end = nullptr;
            g_font = static_cast<std::uint32_t>(std::strtoul(v, &end, 16));
            if (end && *end == ':') g_font_clut = static_cast<std::uint32_t>(std::strtoul(end + 1, nullptr, 16));
        }
        // v0.10.45: PS2_HUD_TEXT=SHEET[,SHEET...] (hex): sheets in the HUD's range that only ever hold texts (Raw Danger: 3718, the
        // message windows' and subtitles' font); never the HUD
        if (const char *v = std::getenv("PS2_HUD_TEXT"))
            for (int i = 0; i < 4 && *v;) {
                char *end = nullptr;
                const unsigned long t = std::strtoul(v, &end, 16);
                if (end == v) break;
                g_text[i++] = static_cast<std::uint32_t>(t);
                v = *end ? end + 1 : end;
            }
    }
}
bool known() { read_env(); return g_hi > g_lo; }
std::atomic<std::uint32_t> g_drawn{0};   // v0.10.29: HUD primitives the game drew since the host last asked
bool active() { return known() && g_alpha.load(std::memory_order_relaxed) < 128; }
// The primitive is a piece of the HUD (a bottom corner of the 640-wide picture, drawn from the HUD's textures): its left and right edge
// in pixels, and the X offset of its context
bool is_hud(const State &s, int needed, int &x0, int &x1, int &ofx, std::uint64_t &attr) {
    attr = s.prim;
    if (!(s.prmodecont & 1u)) attr = (s.prim & 7u) | (s.prmode & ~7ull);
    const Context &c = s.ctx[(attr >> 9) & 1u];
    if (((c.frame >> 16) & 0x3Fu) != 10u) return false;   // not the 640-wide picture
    const std::uint32_t tbp = static_cast<std::uint32_t>(c.tex0 & 0x3FFFu);
    if (tbp < g_lo || tbp >= g_hi) return false;
    // v0.10.45 (recordings: "flashing subtitles", "subtitles blinking", "weird graphical glitches"): the HUD is 2D, drawn with UV
    // coordinates. The range also holds the floor's light patches (0x3753, 3D fans with perspective) and the message windows' font
    // (0x3718): a subtitle's letters at the left and right of its line and the patches' pieces in a bottom corner were taken for
    // the HUD, narrowed to 3/4 towards the edge (the line's ends drawn twice, apart) and faded with the dynamic HUD (they came and went)
    if (!(attr & 0x100u)) return false;
    const bool hud_font = g_font && tbp == g_font && static_cast<std::uint32_t>((c.tex0 >> 37) & 0x3FFFu) == g_font_clut;
    if (!hud_font) {
        if (g_font && tbp == g_font) return false;   // a text, not the HUD
        for (const std::uint32_t t : g_text)
            if (t && tbp == t) return false;
        // v0.10.57 (a recording: "subtitles getting cut off"): the message windows' font sheet is not always at 0x3718 (here 0x3775,
        // after a TV report): its letters at a line's ends were taken for the HUD again (narrowed towards the edge in widescreen:
        // gaps in the line, its ends off the side; faded with the dynamic HUD). Known by its shape instead: a 512x512 4-bit sheet
        // read in its 384x384 corner (region clamp) is a font, never the HUD
        const unsigned tw = static_cast<unsigned>((c.tex0 >> 26) & 0xFu), th = static_cast<unsigned>((c.tex0 >> 30) & 0xFu);
        const unsigned psm = static_cast<unsigned>((c.tex0 >> 20) & 0x3Fu);
        const unsigned wms = static_cast<unsigned>(c.clamp & 3u), wmt = static_cast<unsigned>((c.clamp >> 2) & 3u);
        const unsigned maxu = static_cast<unsigned>((c.clamp >> 14) & 0x3FFu), maxv = static_cast<unsigned>((c.clamp >> 34) & 0x3FFu);
        if (tw == 9 && th == 9 && (psm == 0x14 || psm == 0x24 || psm == 0x2C) && wms == 2 && wmt == 2 && maxu == 383 && maxv == 383) return false;
    }
    ofx = static_cast<int>(c.xyoffset & 0xFFFFu);
    const int ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    int y0 = 1 << 30;
    x0 = 1 << 30, x1 = -(1 << 30);
    for (int i = 0; i < needed; ++i) {
        const int x = (static_cast<int>(s.queue[i].x) - ofx) >> 4, y = (static_cast<int>(s.queue[i].y) - ofy) >> 4;
        x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y);
    }
    const bool corner = y0 >= 340 && !(x1 > 180 && x0 < 460);   // in a bottom corner
    if (static const bool log = std::getenv("PS2_HUD_LOG") != nullptr; log && corner && ps2::frame_count() % 30 == 0) {
        int y1 = -(1 << 30);
        for (int i = 0; i < needed; ++i) y1 = std::max(y1, (static_cast<int>(s.queue[i].y) - ofy) >> 4);
        std::fprintf(stderr, "[hud] tbp %X clut %X piece %d..%d x %d..%d y, uv %u,%u, z %08X, a %u, rgb %u %u %u, prim %llX, corner %d\n", tbp, static_cast<unsigned>((c.tex0 >> 37) & 0x3FFFu), x0, x1, y0, y1, s.queue[0].u >> 4, s.queue[0].v >> 4,
                     s.queue[0].z, s.queue[0].a, s.queue[0].r, s.queue[0].g, s.queue[0].b, static_cast<unsigned long long>(attr), corner ? 1 : 0);
    }
    return corner;
}
// false: leave the draw out
[[gnu::noinline]] bool step(State &s, int needed) {
    int x0, x1, ofx;
    std::uint64_t attr;
    if (!is_hud(s, needed, x0, x1, ofx, attr)) return true;
    const int a = g_alpha.load(std::memory_order_relaxed);
    if (!(attr & 0x40u)) return a >= 64;   // not blended: on or off
    if (a <= 2) return false;
    for (int i = 0; i < needed; ++i) s.queue[i].a = static_cast<std::uint8_t>(s.queue[i].a * a / 128);
    return true;
}
}

// rawdanger-recomp (v0.10.29, docs/UI.md "The HUD"): the HUD's shape in widescreen. The game draws its HUD for a 4:3 screen; shown
// 16:9 it is stretched a third wider (the clothes' state an oval, the compass flat). With the switch on and the picture 16:9, every
// piece of the HUD (hudfade::is_hud) is narrowed to 3/4 towards the screen's edge it sits at, so it keeps its shape and the distance from
// the edge it had on a 4:3 screen. The vertices are put back after the draw (a strip's next triangle reuses them).
namespace hudaspect {
std::atomic<int> g_on{-1};   // -1: not set yet (PS2_HUD_ASPECT=0 / 1, else on)
bool on() {
    int v = g_on.load(std::memory_order_relaxed);
    if (v < 0) {
        const char *e = std::getenv("PS2_HUD_ASPECT");
        v = (e && *e == '0') ? 0 : 1;
        g_on.store(v, std::memory_order_relaxed);
    }
    return v && ps2::g_options.widescreen && hudfade::known();
}
// true: the vertices were moved (saved holds their X)
[[gnu::noinline]] bool step(State &s, int needed, std::uint32_t *saved) {
    int x0, x1, ofx;
    std::uint64_t attr;
    if (!hudfade::is_hud(s, needed, x0, x1, ofx, attr)) return false;
    const int edge = ofx + ((x0 + x1 < 640) ? 0 : 640 * 16);   // 12.4 fixed point, as the vertices
    for (int i = 0; i < needed; ++i) {
        saved[i] = s.queue[i].x;
        const int x = static_cast<int>(s.queue[i].x);
        s.queue[i].x = static_cast<std::uint32_t>(std::clamp(edge + (x - edge) * 3 / 4, 0, 0xFFFF));
    }
    return true;
}
}

// rawdanger-recomp: where the game's 2D lies on the picture (its HUD, texts, subtitles, the cutscenes' bars), for the rain on
// the lens to stay under it (blit.wgsl, ui boxes). The game draws its 2D as sprites at the front of the depth range (z of
// 0xFFFF0000 and up); its full-screen passes (the blur strips, fades) are left out by size. Sprites next to each other are
// joined into one box; a picture's boxes are handed over at the next vertical blank that follows draws (the game draws one
// picture every 3 blanks, so the boxes of the last picture stay until the next one).
namespace ui {
constexpr int kMax = 32;
int g_box[kMax][4];
int g_n = 0;
std::mutex g_mutex;
float g_out[kMax * 4];
unsigned g_out_n = 0;
bool g_before = false;   // the picture before this one's 2D was kept (gpu.cpp hud_picture)
std::uint32_t g_before_fbp = 0, g_before_psm = 0, g_box_fbp = 0x1180u;
int g_copy_seen = 0;        // blanks for which the copy of the finished picture is still expected
bool g_3d_seen = false;     // something of the 3D has been drawn since
bool g_2d_next = false;     // the colour passes are done: what comes is 2D
std::atomic<bool> g_on{false};
std::atomic<bool> g_for_frames{[] { const char *v = std::getenv("PS2_FRAME_GEN"); return v && std::atoi(v) > 0; }()};   // v0.10.5: frame generation keeps the HUD's boxes where they are

// A picture of the game: full-screen strips (a copy of the last picture), its 3D, full-screen strips again (colour and blur),
// its 2D, then the vertical blanks it waits for. So what is drawn after the last strips until a blank is the 2D; it is handed
// over at the next picture's first strip if nothing was drawn in between (a blank in the middle of the 3D is not the end).
bool g_after_post = false;   // strips were drawn: what follows is collected
int g_held_n = 0;            // what was collected up to the last blank, waiting for the next strip
int g_held[kMax][4];
int g_blanks_without_strips = 0;

// v0.10.34: joined with any box it touches, not only the last one, and with a full list joined with the nearest on its line instead
// of left out. A message window's outlined text is drawn word by word several times over (the outline, then the letters): its
// words made more boxes than the list holds, the later ones were dropped, and generated pictures showed the window's text with
// words missing for a frame (a recording: "subtitles blinking", the start of each line cut away).
void push(int x0, int y0, int x1, int y1) {
    const auto join = [&](int *l) {
        const int nx0 = std::min(l[0], x0), ny0 = std::min(l[1], y0), nx1 = std::max(l[2], x1), ny1 = std::max(l[3], y1);
        if ((nx1 - nx0) * (ny1 - ny0) > 640 * 448 / 4) return false;   // joined it would cover too much: not the HUD
        l[0] = nx0, l[1] = ny0, l[2] = nx1, l[3] = ny1;
        return true;
    };
    for (int i = g_n - 1; i >= 0; --i) {
        int *l = g_box[i];
        if (x0 <= l[2] + 6 && x1 >= l[0] - 6 && y0 <= l[3] + 6 && y1 >= l[1] - 6) {
            if (join(l)) return;
            if (i == g_n - 1) return;
        }
    }
    if (g_n == kMax) {
        int best = -1, best_d = 1 << 30;
        for (int i = 0; i < g_n; ++i) {
            const int *l = g_box[i];
            if (y0 > l[3] + 6 || y1 < l[1] - 6) continue;   // another line
            const int d = std::max(0, std::max(l[0] - x1, x0 - l[2]));
            if (d < best_d) best_d = d, best = i;
        }
        if (best >= 0) join(g_box[best]);
        return;
    }
    g_box[g_n][0] = x0, g_box[g_n][1] = y0, g_box[g_n][2] = x1, g_box[g_n][3] = y1;
    ++g_n;
}

// every primitive while the rain is on: its box when it is part of the game's 2D
[[gnu::noinline]] void add(const State &s, int needed) {
    std::uint64_t attr = s.prim;
    if (!(s.prmodecont & 1u)) attr = (s.prim & 7u) | (s.prmode & ~7ull);
    const Context &c = s.ctx[(attr >> 9) & 1u];
    if (((c.frame >> 16) & 0x3Fu) != 10u) return;   // not the 640-wide picture (the game's smaller work pictures)
    const int ofx = static_cast<int>(c.xyoffset & 0xFFFFu), ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30);
    for (int i = 0; i < needed; ++i) {
        const int x = (static_cast<int>(s.queue[i].x) - ofx) >> 4, y = (static_cast<int>(s.queue[i].y) - ofy) >> 4;
        x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
    }
    const Vertex &last = s.queue[needed - 1];
    // a strip of a full-screen pass (the game's colour and blur passes): the 3D under it is done, its 2D comes next
    if ((s.prim & 7u) == 6u && y0 <= 0 && y1 >= 440) {
        // v0.10.68: the finished picture's copy to the screen's buffer (every bit, from the buffer the 2D was drawn in) says that all of
        // the 2D is there, whatever blanks fell in the middle of it (the upper half of the compass had no box when one did)
        const std::uint32_t fbp = static_cast<std::uint32_t>(c.frame & 0x1FFu) << 5, mask = static_cast<std::uint32_t>(c.frame >> 32);
        const bool copy_out = mask == 0 && (attr & 0x10u) && fbp != g_box_fbp && static_cast<std::uint32_t>(c.tex0 & 0x3FFFu) == g_box_fbp;
        if (copy_out) g_copy_seen = 60;
#ifdef PS2_GPU
        if (copy_out && x0 <= 0 && gpu_on()) gpu::picture_out();
#endif
        else if (g_2d_next && g_n && last.z >= 0xFFFF0000u) return;   // (a fade laid over the finished 2D: not the end of it)
        else if (g_copy_seen > 0 && g_3d_seen) g_2d_next = true;   // (a pass over the finished 3D; not the clearing before it)
        const bool done = g_copy_seen > 0 ? copy_out && x0 <= 0 : g_held_n && !g_n;   // (the copy is ten strips: at the first)
        if (done) {
            for (int k = 0; k < g_n && g_held_n < kMax; ++k) std::memcpy(g_held[g_held_n++], g_box[k], sizeof(int) * 4);
            g_n = 0;
        }
#ifdef PS2_GPU
        if (g_before && done && g_held_n && gpu_on()) gpu::hud_picture(1, g_before_fbp, 10u, g_before_psm);
        g_before = false;
#endif
        if (done) {
            std::lock_guard<std::mutex> lock(g_mutex);
            for (int i = 0; i < g_held_n; ++i) {
                g_out[i * 4 + 0] = g_held[i][0] / 640.0f, g_out[i * 4 + 1] = g_held[i][1] / 448.0f;
                g_out[i * 4 + 2] = g_held[i][2] / 640.0f, g_out[i * 4 + 3] = g_held[i][3] / 448.0f;
            }
            g_out_n = static_cast<unsigned>(g_held_n);
        }
        if (copy_out) g_2d_next = g_3d_seen = false;
        g_held_n = 0;
        g_n = 0;
        g_after_post = true;
        g_blanks_without_strips = 0;
        return;
    }
    g_3d_seen = true;
    if (g_copy_seen > 0 && !g_2d_next) return;   // (the 3D before the colour passes)
    if (static_cast<std::uint32_t>(c.frame >> 32) != 0) return;   // (a shadow's volume counted in some of the bits, not a picture)
    x0 = std::max(x0, 0), y0 = std::max(y0, 0), x1 = std::min(x1, 640), y1 = std::min(y1, 448);
    if (x1 <= x0 || y1 <= y0) return;
    if (y1 - y0 > 240 || (x1 - x0) * (y1 - y0) > 640 * 448 / 4) return;   // a full-screen fade, not a piece of the HUD
    if (!(attr & 0x10u) && (last.r | last.g | last.b) == 0 && last.a < 0x60) return;  // a light shade (the bars when removed)
    // after the full-screen passes everything is 2D (the compass is a small 3D model); before them only the front of the depth
    // range is (the HUD of pictures without those passes)
    if (!g_after_post && last.z < 0xFFFF0000u) return;
#ifdef PS2_GPU
    if (g_after_post && (g_2d_next || g_copy_seen <= 0) && !g_before && !g_n && gpu_on() && gpu::hud_picture_wanted()) {   // v0.10.68: the picture just before its 2D
        g_before = true, g_before_fbp = static_cast<std::uint32_t>(c.frame & 0x1FFu) << 5, g_before_psm = static_cast<std::uint32_t>((c.frame >> 24) & 0x3Fu);
        gpu::hud_picture(0, g_before_fbp, 10u, g_before_psm);
    }
#endif
    push(x0, y0, x1, y1);
    g_box_fbp = static_cast<std::uint32_t>(c.frame & 0x1FFu) << 5;
}

void vblank() {
    if (g_copy_seen > 0) --g_copy_seen;
    if (g_after_post && ++g_blanks_without_strips < 8) {
        if (g_n) {
            if (g_copy_seen <= 0) g_held_n = 0;   // (else: with those before it, v0.10.68)
            for (int k = 0; k < g_n && g_held_n < kMax; ++k) std::memcpy(g_held[g_held_n++], g_box[k], sizeof(int) * 4);
            g_n = 0;
        }
        return;
    }
    // pictures without full-screen strips (or none for a while): the front of the depth range only, handed over at once
    if (g_after_post) g_after_post = false, g_n = 0, g_held_n = 0;
    if (!g_n) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    for (int i = 0; i < g_n; ++i) {
        g_out[i * 4 + 0] = g_box[i][0] / 640.0f, g_out[i * 4 + 1] = g_box[i][1] / 448.0f;
        g_out[i * 4 + 2] = g_box[i][2] / 640.0f, g_out[i * 4 + 3] = g_box[i][3] / 448.0f;
    }
    g_out_n = static_cast<unsigned>(g_n);
    g_n = 0;
}
}

unsigned ui_boxes(float *out) {
    std::lock_guard<std::mutex> lock(ui::g_mutex);
    std::memcpy(out, ui::g_out, ui::g_out_n * 16u);
    return ui::g_out_n;
}

// rawdanger-recomp: the developers' scene select (DEBSEL) prints Shift-JIS strings (full-width letters, from the Japanese
// build) byte by byte through the US font sheet, a 16 x 16 grid of 24-pixel cells in ASCII order (PS2_SJIS_TEXT=<the sheet's
// texture base>, 3592 for Raw Danger): a lead byte's cell holds no letter (a grey checker), the trail byte's cell an unrelated one.
// A sprite of that sheet on a lead byte's cell is not drawn; the sprite after it on the trail's cell, at the next place on the
// same line, is moved to the cell of the same character in ASCII (full-width A-Z, a-z, 0-9, space and the common signs); a
// pair with no ASCII form (kana, kanji) is not drawn at all.
namespace sjis {
std::atomic<bool> g_debug_text{false};   // a developers' scene (map select, scene select) is on screen: the window says (set_debug_text)
const std::uint32_t g_tbp = [] { const char *v = std::getenv("PS2_SJIS_TEXT"); return v && *v ? static_cast<std::uint32_t>(std::strtoul(v, nullptr, 16)) : 0u; }();
struct Lead { int x, y; std::uint32_t byte; };
Lead g_leads[8];
int g_nleads = 0;

int ascii(std::uint32_t lead, std::uint32_t trail) {
    if (lead == 0x82) {
        if (trail >= 0x4F && trail <= 0x58) return '0' + static_cast<int>(trail - 0x4F);
        if (trail >= 0x60 && trail <= 0x79) return 'A' + static_cast<int>(trail - 0x60);
        if (trail >= 0x81 && trail <= 0x9A) return 'a' + static_cast<int>(trail - 0x81);
        return -1;
    }
    if (lead == 0x81) {
        static const struct { std::uint8_t t; char c; } kSigns[] = {
            {0x40, ' '}, {0x41, ','}, {0x42, '.'}, {0x43, ','}, {0x44, '.'}, {0x46, ':'}, {0x47, ';'}, {0x48, '?'}, {0x49, '!'},
            {0x5B, '-'}, {0x5C, '-'}, {0x5D, '-'}, {0x5E, '/'}, {0x5F, '\\'}, {0x60, '~'}, {0x62, '|'}, {0x65, '\''}, {0x66, '\''},
            {0x67, '"'}, {0x68, '"'}, {0x69, '('}, {0x6A, ')'}, {0x6D, '['}, {0x6E, ']'}, {0x6F, '{'}, {0x70, '}'}, {0x7B, '+'},
            {0x7C, '-'}, {0x7E, '*'}, {0x81, '='}, {0x83, '<'}, {0x84, '>'}, {0x8F, '\\'}, {0x90, '$'}, {0x93, '%'}, {0x94, '#'},
            {0x95, '&'}, {0x96, '*'}, {0x97, '@'},
            {0x9B, 'o'}, {0x9C, '*'}, {0x9E, '*'}, {0x9F, '*'}, {0xA0, '#'}, {0xA1, '#'}, {0xA2, '^'}, {0xA3, '^'}, {0xA4, 'v'}, {0xA5, 'v'},
            {0xA8, '>'}, {0xA9, '<'}, {0xAA, '^'}, {0xAB, 'v'}};
        for (const auto &k : kSigns)
            if (k.t == trail) return k.c;
    }
    return -1;
}

// where each line of converted text starts this frame (the first lead seen at that height)
struct Line { int y, x; std::uint64_t frame; };
Line g_lines[32];
int &line_start(int y, int x) {
    const std::uint64_t now = frame_count();
    Line *free = nullptr;
    for (Line &l : g_lines) {
        if (l.frame == now && std::abs(l.y - y) <= 2) {
            if (x < l.x) l.x = x;
            return l.x;
        }
        if (l.frame != now && !free) free = &l;
    }
    if (!free) free = &g_lines[0];
    *free = {y, x, now};
    return free->x;
}

// false: not drawn
bool step(State &s, std::uint64_t attr) {
    if ((attr & 7u) != 6 || !(attr & 0x10u) || !(attr & 0x100u)) return true;   // textured sprites with UV
    const Context &c = s.ctx[(attr >> 9) & 1u];
    if ((static_cast<std::uint32_t>(c.tex0) & 0x3FFFu) != g_tbp || ((c.tex0 >> 20) & 0x3Fu) != 0x14u) return true;
    Vertex &a = s.queue[0], &b = s.queue[1];
    const std::uint32_t cu = (std::min(a.u, b.u) >> 4) / 24u, cv = (std::min(a.v, b.v) >> 4) / 24u;
    if (cu >= 16 || cv >= 16) return true;
    const std::uint32_t byte = cv * 16u + cu;
    const int ofx = static_cast<int>(c.xyoffset & 0xFFFFu), ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    const int x = (static_cast<int>(std::min(a.x, b.x)) - ofx) >> 4, y = (static_cast<int>(std::min(a.y, b.y)) - ofy) >> 4;
    const int w = (static_cast<int>(std::max(a.x, b.x)) - static_cast<int>(std::min(a.x, b.x))) >> 4;
    if (g_debug_text.load(std::memory_order_relaxed) && w >= 30 && w <= 34 && byte < 0x80) {
        // the developers' text: the 24-pixel letters were stretched to 32 with filtering (soft, and the lines touch): drawn at their
        // own size, 4 pixels down in their 32-pixel line, the letters three quarters as far from where the line starts
        int &start = line_start(y, x);
        const int nx = start + (x - start) * 3 / 4;
        Vertex &lo = a.x <= b.x ? a : b, &hi = a.x <= b.x ? b : a;
        lo.x = static_cast<std::uint32_t>((nx << 4) + ofx), hi.x = lo.x + (24u << 4);
        Vertex &top = a.y <= b.y ? a : b, &bottom = a.y <= b.y ? b : a;
        top.y = static_cast<std::uint32_t>(((y + 4) << 4) + ofy), bottom.y = top.y + (24u << 4);
        return true;
    }
    if ((byte >= 0x81 && byte <= 0x9F) || (byte >= 0xE0 && byte <= 0xEF)) {   // a lead byte: its trail comes next, one cell on
        g_leads[g_nleads++ % 8] = {x + w, y, byte};
        return false;
    }
    for (int i = 0; i < std::min(g_nleads, 8); ++i) {
        Lead &l = g_leads[i];
        if (l.byte && std::abs(l.x - x) <= 2 && l.y == y) {
            const int ch = ascii(l.byte, byte);
            l.byte = 0;
            if (ch < 0) return false;
            const std::uint32_t nu = static_cast<std::uint32_t>(ch % 16) * 24u, nv = static_cast<std::uint32_t>(ch / 16) * 24u;
            for (Vertex *v : {&a, &b}) {
                v->u = v->u - cu * 24u * 16u + nu * 16u;
                v->v = v->v - cv * 24u * 16u + nv * 16u;
            }
            // a full-width letter's place is twice an ASCII one: the letter goes half as far from where its line starts
            int &start = line_start(y, l.x - w);
            const int nx = start + (l.x - w - start) / 2;
            const std::uint32_t back = static_cast<std::uint32_t>(x - nx) << 4;
            a.x -= back, b.x -= back;
            return true;
        }
    }
    return true;
}
}  // namespace sjis

// The subtitles' halo: the font drawn in black at a low alpha, many times, in the bars' rows (Raw Danger: rgba 0,0,0,0x13)
[[gnu::noinline]] static bool subtitle_shade(const State &s) {
    std::uint64_t attr = s.prim;
    if (!(s.prmodecont & 1u)) attr = (s.prim & 7u) | (s.prmode & ~7ull);
    if (!(attr & 0x10u) || !(attr & 0x40u)) return false;   // textured and blended
    const Vertex &a = s.queue[0], &b = s.queue[1];
    if (b.r | b.g | b.b) return false;
    if (b.a == 0 || b.a >= 0x40) return false;
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const int ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    const int y0 = (static_cast<int>(std::min(a.y, b.y)) - ofy) >> 4, y1 = (static_cast<int>(std::max(a.y, b.y)) - ofy) >> 4;
    return y0 >= 300 || y1 <= 120;
}

// rawdanger-recomp: Raw Danger's colour filter in one pass (PS2_GAME_FILTER_PASS=1; docs/GRAPHICS.md, "The game's colour filter").
// After its bloom the game walks the finished frame one 64 x 32 page at a time: per page about twenty small draws into 64-wide
// scratch buffers (the page's depth and colour copied as 16-bit, read back byte by byte through palettes, added up) and four
// writes back through more palettes. Worked out from them, and checked against the game's own result to the last bit on every
// pixel (software renderer, a whole gameplay frame):
//   L  = brightness: P_luma[B].g * w0 >> 7, + P_luma[G].g * w1 >> 7, + P_luma[R].g * w2 >> 7 (each sum held at 255)
//   d  = min(255, P_dset[z byte 2].g + P_dadd[z byte 1].g)                     (the depth, through two palettes)
//   c1 = c + ((P_mix[L].c - c) * P_mixa[d].a >> 7)                             (towards a curve of the brightness)
//   c2 = min(255, c1 + (P_add[L].c * P_adda[d].a >> 7)), alpha P_adda[d].a     (the haze, by depth)
// About 2,800 draws a frame, each reading what the one before wrote (2,065 GPU runs a frame instead of about 100): here they are
// left out, their palettes and weights noted as they pass (the game builds the palettes each frame from its scene presets), and
// the formula runs once over the frame at the end of the walk (every sample at any internal resolution).
namespace rdfilter {
// rawdanger-recomp: Raw Danger's colour filter ("Original PS2 Post Processing Filter", docs/GRAPHICS.md) walks the frame one 64 x 32
// page at a time with a few dozen small draws a page (2,800 a frame). The walk is the same for every page, so the first page is drawn
// as the game draws it while its steps are written down; when the second page starts and the steps are ones this knows, the rest of
// the walk is left out and done in one pass over the frame (the CPU or the GPU, gs.wgsl game_filter) with the same arithmetic. A
// walk with a step this does not know is drawn the game's way to the end (correct, only slower). The maps differ: three or two
// palettes for the depth; the last writes from palettes or in one flat colour (AREA 01). v0.10.17: some maps (the offices of
// scene 21) have no depth stage at all: the page's colour, not its depth, is the first thing copied into the 64-wide buffer, the
// brightness alone picks the palettes and the writes blend by a fixed amount. That walk was not recognised and drawn the game's way
// (2,155 GPU commands a frame instead of about 330: the game ran at two thirds of its speed at 3x); it is now done in one pass too.
std::atomic<int> g_mode{[] { const char *v = std::getenv("PS2_GAME_FILTER_PASS"); return v && *v == '1' ? 1 : 0; }()};
bool g_on = true;   // (the walk is looked for always: g_mode says whether it is replaced)
constexpr int kMaxDepth = 3, kMaxOps = 8;
constexpr std::uint32_t kWetCaps = 13;   // capsules of the wet look in one AO pass (4 words each after 9)
struct Op {
    bool alpha = false;          // writes the alpha only (else the colour only)
    int src = 0;                 // 0 the depth's palette, 1 the brightness' palette, 2 a flat colour
    std::uint32_t value = 0;     // the palette (cbp) or the colour (RGBA, red low)
    std::uint32_t abcd = 0, fix = 0;
};
struct Walk {
    bool active = false, decided = false, ok = false, replace = false;
    bool colour = false;         // v0.10.17: the walk started with the colour page (no depth stage)
    std::uint32_t page_src = 0;  // the first page the walk copies (the depth's, or the picture's): the next pages follow it
    int acc_kind = 0;            // what the accumulator holds now: 1 the depth's sum, 2 the brightness sum
    std::uint32_t zbp = 0, zpsm = 0x30, buf = 0, acc = 0, dbuf = 0, lbuf = 0, luma = 0, first_page = 0, pages = 0, copies = 0;
    std::uint32_t weights[3] = {};
    int nweights = 0, ndepth = 0, nops = 0;
    std::uint32_t depth[kMaxDepth] = {};
    bool depth_add[kMaxDepth] = {};
    Op ops[kMaxOps];
    bool unknown = false;
    const char *why = "";
} g_walk;
std::uint32_t g_last_bp[8] = {}, g_last_bw[8] = {};   // the widths of the last few buffers drawn into (the frame's is not in the walk)
int g_last_n = 0;
std::uint32_t g_scene_bp = 0, g_scene_bw = 0;   // the last 32-bit buffer wider than a page drawn into before the walk: the 3D picture
std::uint32_t g_ao_draws = 0;   // v0.10.5: the draws with the depth test before this AO pass (frame generation keeps the step's biggest)
std::uint64_t g_scene_xyoffset = 0;              // rawdanger-recomp (wet look): that picture's window offset (XYOFFSET)
// rawdanger-recomp (v0.9.5): the wet look. The EE side (system.cpp) sends the hero's limbs as capsules on the screen (GS window
// coordinates: x0 y0 x1 y1, radius, nearest and farthest depth) and how wet the hero is; the AO pass darkens the pixels inside them
// at the hero's depth.
std::mutex g_wet_lock;
float g_wet_amount = 0.0f;
std::vector<float> g_wet_caps;
float g_wet_others_amount = 0.0f;      // v0.10.35: the partner's (and any other hero's) capsules, their own pass
std::vector<float> g_wet_others;
int g_wet_age = 0;
std::atomic<int> g_debug_view{[] { const char *v = std::getenv("PS2_DEBUG_VIEW"); return v ? std::atoi(v) : 0; }()};   // v0.10.32: PS2_DEBUG_VIEW=N starts with it (tests)   // v0.9.6 (Settings > Debug): 0 the picture, 1 the AO alone, 2 the depth, 3 the hero's capsules   // pictures since they came: the capsules of a hero no longer drawn (another scene, the title) are dropped
std::atomic<int> g_ao{[] { const char *v = std::getenv("PS2_AO"); return v ? std::atoi(v) : 0; }()};   // 0 off, 1 light, 2 strong, 3 high (v0.10.36)
// v0.10.36: the picture's effects after the 3D (gs.wgsl game_post; Settings > Picture; PS2_POST="bloom,dof,motion,grade,contact")
enum PostEffect { kPostBloom, kPostDof, kPostMotion, kPostGrade, kPostContact, kPostShadow, kPostEffects };
std::atomic<int> g_post[kPostEffects] = {};
std::atomic<std::uint32_t> g_rain[11] = {};   // v0.10.65: the rain in the air (float bits): how hard, time, yaw, pitch, pixels a slope across and down, slant, the camera's place
std::mutex g_post_view_lock;   // v0.10.74: ps2/video.hpp set_post_view
struct PostView { bool set = false; float back[16] = {}, hero[5] = {}, seconds = 1.0f / 30.0f, horizon = 0.0f; } g_post_view;
const bool g_post_env = [] {
    if (const char *v = std::getenv("PS2_POST")) {
        int i = 0;
        for (const char *c = v; *c && i < kPostEffects; ++i) {
            g_post[i] = std::atoi(c);
            while (*c && *c != ',') ++c;
            if (*c) ++c;
        }
    }
    return true;
}();

std::uint32_t entry(std::uint32_t cbp, std::uint32_t i) {   // palette entry i of a 256-entry 32-bit palette stored at cbp (CSM1)
    const std::uint32_t j = (i & 0xE7u) | ((i & 8u) << 1) | ((i & 0x10u) >> 1);
    return read_pixel(0x00, cbp, 1, j % 16u, j / 16u);
}

// one blend of the GS on one channel: ((A - B) * C >> 7) + D, A B D from Cs / Cd / 0, C from As / Ad / FIX
int blend(std::uint32_t abcd, int cs, int cd, int as, int ad, int fix) {
    const auto pick = [&](std::uint32_t k) { return k == 0 ? cs : k == 1 ? cd : 0; };
    const int a = pick(abcd & 3u), b = pick((abcd >> 2) & 3u), d = pick((abcd >> 6) & 3u);
    const std::uint32_t ck = (abcd >> 4) & 3u;
    const int c = ck == 0 ? as : ck == 1 ? ad : fix;
    return std::clamp(((a - b) * c >> 7) + d, 0, 255);
}

// the steps on one pixel (the same in gs.wgsl, game_filter)
std::uint32_t apply(const Walk &w, std::uint32_t c, std::uint32_t z, const std::uint32_t *luma, const std::uint32_t (*depth)[256],
                    const std::uint32_t (*pal)[256]) {
    const auto g = [](std::uint32_t v) { return static_cast<int>((v >> 8) & 255u); };
    int L = 0;
    for (int k = 0; k < 3; ++k) L = std::min(255, L + ((g(luma[(c >> (8 * (2 - k))) & 255u]) * static_cast<int>(w.weights[k])) >> 7));
    int d = 0;
    for (int k = 0; k < w.ndepth; ++k) {
        const int v = g(depth[k][(z >> (16 - 8 * k)) & 255u]);
        d = w.depth_add[k] ? std::min(255, d + v) : v;
    }
    int a = static_cast<int>(c >> 24);
    int ch[3] = {static_cast<int>(c & 255u), static_cast<int>((c >> 8) & 255u), static_cast<int>((c >> 16) & 255u)};
    for (int o = 0; o < w.nops; ++o) {
        const Op &op = w.ops[o];
        const std::uint32_t sv = op.src == 0 ? pal[o][d] : op.src == 1 ? pal[o][L] : op.value;
        if (op.alpha) { a = static_cast<int>(sv >> 24); continue; }
        const int as = static_cast<int>(sv >> 24);
        for (int k = 0; k < 3; ++k) ch[k] = blend(op.abcd, static_cast<int>((sv >> (8 * k)) & 255u), ch[k], as, a, static_cast<int>(op.fix));
    }
    return static_cast<std::uint32_t>(ch[0]) | static_cast<std::uint32_t>(ch[1]) << 8 | static_cast<std::uint32_t>(ch[2]) << 16 | static_cast<std::uint32_t>(a) << 24;
}

void run_ao(std::uint32_t zbp, std::uint32_t zpsm);
void run_post(std::uint32_t zbp, std::uint32_t zpsm);
void finish_pass();
// v0.10.3: the AO goes after the colour filter, not before it. The filter's brightness curve is steep in the dark (the haze and
// contrast of each map's preset): AO laid under it came out two or three times as dark as set, black halos round people against
// a wall. After it, the AO darkens the finished colours by what it is set to. Still before the HUD (the walk's end is the first
// draw after it).
void finish() {
    Walk &w = g_walk;
    if (!w.active) return;
    g_ao_draws = 1u << 30;   // the filter's walk ends once a picture, after all of its 3D
    const std::uint32_t zbp = w.zbp, zpsm = w.zpsm;
    finish_pass();
    run_ao(zbp, zpsm);
}

void finish_pass() {
    Walk &w = g_walk;
    if (!w.active) return;
    w.active = false;
    if (!w.replace) return;   // drawn the game's way
    std::uint32_t bw = 0;
    for (int i = 0; i < std::min(g_last_n, 8); ++i)
        if (g_last_bp[i] == w.first_page) bw = g_last_bw[i];
    static int told = 0;
    if (!bw || !w.pages || w.pages % bw) {
        if (told++ < 3) std::fprintf(stderr, "[gs] the game's colour filter: %u pages of a frame %u pages wide, left as drawn\n", w.pages, bw);
        return;
    }
    const std::uint32_t width = bw * 64, height = w.pages / bw * 32;
    if (told++ == 0 || std::getenv("PS2_FILTER_LOG"))
        std::fprintf(stderr, "[gs] the game's colour filter: one pass over %ux%u (frame %X, depth %X, %d depth palettes, %d writes)\n", width, height,
                     w.first_page, w.zbp, w.ndepth, w.nops);
    if (cpu_raster()) {
        std::uint32_t luma[256], depth[kMaxDepth][256], pal[kMaxOps][256];
        for (std::uint32_t i = 0; i < 256; ++i) {
            luma[i] = entry(w.luma, i);
            for (int k = 0; k < w.ndepth; ++k) depth[k][i] = entry(w.depth[k], i);
            for (int o = 0; o < w.nops; ++o) pal[o][i] = w.ops[o].src < 2 ? entry(w.ops[o].value, i) : 0;
        }
        for (std::uint32_t y = 0; y < height; ++y)
            for (std::uint32_t x = 0; x < width; ++x)
                if (x >= 64 || y >= 32)   // the first page was drawn the game's way
                    write_pixel(0x00, w.first_page, bw, x, y, apply(w, read_pixel(0x00, w.first_page, bw, x, y), read_pixel(w.zpsm, w.zbp, bw, x, y), luma, depth, pal));
    }
#ifdef PS2_GPU
    if (gpu_on()) {
        std::vector<std::uint32_t> p = {w.first_page, bw, width, height, w.zbp, w.zpsm, w.luma, w.weights[0], w.weights[1], w.weights[2],
                                        static_cast<std::uint32_t>(w.ndepth)};
        for (int k = 0; k < kMaxDepth; ++k) p.push_back(k < w.ndepth ? w.depth[k] : 0);
        for (int k = 0; k < kMaxDepth; ++k) p.push_back(k < w.ndepth && w.depth_add[k] ? 1u : 0u);
        p.push_back(static_cast<std::uint32_t>(w.nops));
        for (int o = 0; o < kMaxOps; ++o) {
            const Op &op = w.ops[o];
            p.push_back(o < w.nops ? (op.alpha ? 1u : 0u) | static_cast<std::uint32_t>(op.src) << 1 : 0u);
            p.push_back(op.value), p.push_back(op.abcd), p.push_back(op.fix);
        }
        gpu::game_filter(p.data(), static_cast<std::uint32_t>(p.size()));
    }
#endif
}

// the steps of the first page, checked when the second one starts
void decide(Walk &w) {
    w.decided = true;
    if (w.unknown) w.ok = false;
    else if ((w.ndepth < 1 && !w.colour) || w.nops < 1 || !w.first_page) w.ok = false, w.why = "not all of the steps were seen";
    else if (w.ndepth < 1 && std::any_of(w.ops, w.ops + w.nops, [](const Op &op) { return op.src == 0; }))
        w.ok = false, w.why = "a write from the depth without its steps";
    else if (std::any_of(w.ops, w.ops + w.nops, [](const Op &op) { return op.src == 1; }) && (w.nweights != 3 || !w.luma))
        w.ok = false, w.why = "a write from the brightness without its steps";   // (AREA 01's streets: no brightness stage at all)
    else w.ok = true;
    w.replace = w.ok && g_mode.load(std::memory_order_relaxed) == 1;
    static int told = 0;
    if (!w.ok && told++ < 3) std::fprintf(stderr, "[gs] the game's colour filter: steps this does not know (%s), drawn the game's way\n", w.why);
}

// false: a draw of the walk, left out
// ambient occlusion (and the wet look) on the 3D picture: before the game's colour filter tints it, or, in the places that have no
// filter (the tutorial), when the finished 3D picture is first read (v0.10.1, below). Only with the GPU.
std::uint64_t scene_offset(std::uint32_t fbp);   // (below)
void run_ao(std::uint32_t zbp, std::uint32_t zpsm) {
    // v0.10.73: the 3D's own window offset, from the last shape drawn with the depth test: a flat piece laid over the picture after it (offset 0, 0: where
    // one drives the car) took its place, and frame generation's moves and the wet look's bodies were off by it
    if (const std::uint64_t o = scene_offset(g_scene_bp)) g_scene_xyoffset = o;
    // v0.10.32: PS2_GS_DUMP_AO=FRAME,FILE: the GS memory where the AO runs (the 3D finished, its depth whole), like PS2_GS_DUMP
    if (static const char *dump = std::getenv("PS2_GS_DUMP_AO"); dump && std::strchr(dump, ',') && !snapshot::speculating() &&
        trace::g_frame == std::strtoull(dump, nullptr, 10)) {
        static bool done = false;
#ifdef PS2_GPU
        if (!done && gpu_on() && !cpu_raster()) gpu::download(g_memory);
#endif
        if (FILE *f = !done ? std::fopen(std::strchr(dump, ',') + 1, "wb") : nullptr) {
            std::fwrite(g_memory, 1, kMemorySize, f);
            std::fclose(f);
            std::fprintf(stderr, "[gs] GS memory at the AO written to %s (frame %llu, depth %X psm %02X)\n", std::strchr(dump, ',') + 1,
                         static_cast<unsigned long long>(trace::g_frame), zbp, zpsm);
        }
        done = true;
    }
#ifdef PS2_GPU
    // v0.10.5: frame generation takes the finished 3D's depth here (gpu.cpp interp_capture)
    if (gpu_on() && g_scene_bp && g_scene_bw >= 8 && g_scene_bw <= 16 && gpu::motion_wanted()) {
        gpu::interp_capture(zbp, zpsm, g_scene_bw, g_scene_bw * 64u, 448u, static_cast<float>(g_scene_xyoffset & 0xFFFFu) / 16.0f,
                            static_cast<float>((g_scene_xyoffset >> 32) & 0xFFFFu) / 16.0f, g_ao_draws, g_scene_bp, 0u);   // (32-bit: PSMCT32)
    }
        float wet = 0.0f, others_wet = 0.0f;
        std::vector<float> caps, others;
        {
            std::lock_guard<std::mutex> hold(g_wet_lock);
            wet = g_wet_amount, caps = g_wet_caps, others_wet = g_wet_others_amount, others = g_wet_others;
            if (++g_wet_age > 4) wet = others_wet = 0.0f, caps.clear(), others.clear();
        }
        const int ao = g_ao.load(std::memory_order_relaxed);
        const int view = g_debug_view.load(std::memory_order_relaxed);
        if (view == 3 && caps.size() >= 8) wet = -1.0f;
        const bool show = wet < 0.0f;   // debug: the capsules drawn plainly
        const bool wet_on = (wet > 0.01f || show) && caps.size() >= 8;
        static const bool wet_log = std::getenv("PS2_WET_LOG") != nullptr;
        if (wet_log) std::fprintf(stderr, "[wet] run_ao wet %.2f caps %zu, others %.2f caps %zu, ao %d bp %x bw %u gpu %d\n", wet, caps.size() / 8, others_wet, others.size() / 8, g_ao.load(), g_scene_bp, g_scene_bw, gpu_on() ? 1 : 0);
        if ((ao > 0 || wet_on || view > 0) && gpu_on() && g_scene_bp && g_scene_bw >= 8 && g_scene_bw <= 16) {
            // the AO view shows the strong AO even with AO off
            std::uint32_t p[64] = {g_scene_bp, g_scene_bw, g_scene_bw * 64u, 448u, zbp, zpsm, ao >= 2 || view == 1 ? 245u : ao > 0 ? 170u : 0u, 80u};   // v0.8.7: radius 80 (38 hardly showed)
            p[62] = ao >= 3 ? 1u : 0u;   // v0.10.36: high: more samples, turned at each pixel
            p[63] = static_cast<std::uint32_t>(view == 3 ? 0 : view);
            // the capsules in the picture's pixels, a quarter pixel a step, +4096 pixels so a part off the left or the top fits; each
            // capsule's share of the amount in its radius word's top byte (v0.10.35; 0 there: all of it)
            const float ofx = static_cast<float>(g_scene_xyoffset & 0xFFFFu) / 16.0f, ofy = static_cast<float>((g_scene_xyoffset >> 32) & 0xFFFFu) / 16.0f;
            const auto pack = [&](std::uint32_t *q, const std::vector<float> &list, float amount, bool plain) {
                const auto pos = [](float v) { return static_cast<std::uint32_t>(std::clamp((v + 4096.0f) * 4.0f, 0.0f, 65535.0f)); };
                const auto depth = [](float v) { return static_cast<std::uint32_t>(std::clamp(v / 256.0f, 0.0f, 65535.0f)); };
                std::uint32_t n = 0;
                for (std::size_t i = 0; i + 8 <= list.size() && n < kWetCaps; i += 8, ++n) {
                    const float *c = list.data() + i;
                    const std::uint32_t share = plain ? 255u : static_cast<std::uint32_t>(std::clamp(c[7], 0.0f, 1.0f) * 254.0f + 1.0f);
                    q[9 + 4 * n] = pos(c[0] - ofx) | pos(c[1] - ofy) << 16;
                    q[10 + 4 * n] = pos(c[2] - ofx) | pos(c[3] - ofy) << 16;
                    q[11 + 4 * n] = static_cast<std::uint32_t>(std::clamp(c[4] * 4.0f, 0.0f, 65535.0f)) | share << 24;
                    q[12 + 4 * n] = depth(c[5]) | depth(c[6]) << 16;
                }
                q[8] = (plain ? 0x8100u : static_cast<std::uint32_t>(std::clamp(amount, 0.0f, 1.0f) * 256.0f)) | n << 16;
            };
            if (wet_on) pack(p, caps, wet, show);
            {   // v0.10.74: the horizon's line (gs.wgsl ao_level)
                std::lock_guard<std::mutex> hold(g_post_view_lock);
                static const bool off = std::getenv("PS2_AO_LEVEL") != nullptr;   // (=0: as before, to compare)
                if (const float y = g_post_view.horizon - ofy; g_post_view.horizon != 0.0f && std::fabs(y) < 4000.0f && !off)
                    p[6] |= static_cast<std::uint32_t>((y + 4096.0f) * 8.0f) << 16;
            }
            gpu::game_ao(p);
            // v0.10.35: the partner's wet look, a pass of its own without the AO (its capsules do not fit beside the player's)
            if (others_wet > 0.01f && others.size() >= 8 && !show) {
                std::uint32_t q[64] = {p[0], p[1], p[2], p[3], p[4], p[5], 0u, 80u};
                pack(q, others, others_wet, false);
                gpu::game_ao(q);
            }
        }
        run_post(zbp, zpsm);
#endif
}
#ifdef PS2_GPU
// v0.10.36: bloom, depth of field (scenes: while the cinema bars were drawn in the last half second), the camera's motion blur,
// the colour grade and contact shadows, one pass after the AO and the wet look (gs.wgsl game_post)
void run_post(std::uint32_t zbp, std::uint32_t zpsm) {
    const int bloom = g_post[kPostBloom].load(std::memory_order_relaxed), dof = g_post[kPostDof].load(std::memory_order_relaxed);
    const int motion = g_post[kPostMotion].load(std::memory_order_relaxed), grade_look = g_post[kPostGrade].load(std::memory_order_relaxed);
    const int contact = g_post[kPostContact].load(std::memory_order_relaxed), shadow = g_post[kPostShadow].load(std::memory_order_relaxed);
    (void)shadow;   // (v0.10.42: the hero's shadow is drawn in the game's own round shadow's place, heroblob below, not here)
    float fall[11];
    for (int i = 0; i < 11; ++i) { const std::uint32_t b = g_rain[i].load(std::memory_order_relaxed); std::memcpy(&fall[i], &b, 4); }
    const bool rain = fall[0] > 0.004f || fall[10] > 0.004f;   // v0.10.65
    if (!(bloom || dof || motion || grade_look || contact || rain) || !gpu_on() || !g_scene_bp || g_scene_bw < 8 || g_scene_bw > 16) return;
    std::uint32_t flags = 0;
    if (bloom) flags |= 1u;
    if (dof == 2) flags |= 2u;
    if (dof == 1) {
        g_watch_bars.store(true, std::memory_order_relaxed);
        const std::int64_t at = g_bars_ms.load(std::memory_order_relaxed);
        if (at && now_ms() - at < 500) flags |= 2u;
    }
    PostView view;
    if (motion || dof) {
        std::lock_guard<std::mutex> hold(g_post_view_lock);
        view = g_post_view;
    }
    float share = 0.0f, most = motion >= 2 ? 32.0f : 16.0f;
    if (motion) {
        static const char *forced = std::getenv("PS2_POST_MOTION");   // "DX,DY": a fixed blur, to look at it
        if (forced && std::strchr(forced, ',')) {
            view = {};
            for (int k = 0; k < 4; ++k) view.back[k * 5] = 1.0f;
            view.back[12] = std::strtof(forced, nullptr), view.back[13] = std::strtof(std::strchr(forced, ',') + 1, nullptr);
            view.set = true;
        }
        // the shutter is open for a 60th of a second (light) or a 30th (strong), whatever a step lasts
        share = std::clamp((motion >= 2 ? 1.0f / 30.0f : 1.0f / 60.0f) / std::max(view.seconds, 1.0f / 120.0f), 0.1f, 2.0f);
        if (view.set) flags |= 4u;
    }
    if (grade_look) flags |= 8u;
    if (contact) flags |= 16u;
    if (rain) flags |= 64u;
    if (!flags) return;
    static const bool log = std::getenv("PS2_POST_LOG") != nullptr;
    if (log) std::fprintf(stderr, "[post] frame %llu flags %X frame bp %X bw %u depth %X psm %02X motion %.2f of a step, hero %.0f %.0f at %.1f m thread %zx draws %u\n", static_cast<unsigned long long>(trace::g_frame), flags,
                          g_scene_bp, g_scene_bw, zbp, zpsm, share, view.hero[0], view.hero[1], view.hero[2], std::hash<std::thread::id>{}(std::this_thread::get_id()) & 0xFFFF, g_ao_draws);
    std::uint32_t p[64] = {g_scene_bp, g_scene_bw, g_scene_bw * 64u, 448u, zbp, zpsm, 0u, flags};
    p[8] = bloom >= 2 ? 160u : 100u, p[9] = bloom >= 2 ? 160u : 180u;
    p[10] = contact >= 2 ? 200u : 130u;
    p[11] = dof == 2 ? 6u * 16u : 8u * 16u;
    {   // v0.10.74: 12 how much of the step is smeared, 13 the longest (game pixels), 32 ... 47 the way back, 48 49 the window's offset, 50 ... 54 the hero, 55 playing
        const float ofx = static_cast<float>(g_scene_xyoffset & 0xFFFFu) / 16.0f, ofy = static_cast<float>((g_scene_xyoffset >> 32) & 0xFFFFu) / 16.0f;
        const std::int64_t at = ps2::ms_since_cinema_bars();
        const float more[8] = {ofx, ofy, view.hero[0] - ofx, view.hero[1] - ofy, view.hero[2], view.hero[3], view.hero[4], at > 500 ? 1.0f : 0.0f};
        std::memcpy(&p[12], &share, 4), std::memcpy(&p[13], &most, 4);
        std::memcpy(&p[32], view.back, 64), std::memcpy(&p[48], more, 32);
    }
    p[14] = static_cast<std::uint32_t>(std::clamp(grade_look, 1, 5)), p[15] = 256u;
    if (rain) std::memcpy(&p[20], fall, sizeof fall);
    gpu::game_post(p);
}
#endif
// v0.10.1: the frames without the depth filter (the tutorial: its filter is a glow made from the picture, so the walk above never
// starts and the AO never ran there). The 3D is drawn into the picture with the depth test; the first textured sprite that
// reads that picture into another buffer starts the post-processing (the glow, a copy): the 3D is finished, the HUD not drawn
// yet, so the AO goes there, once per frame. Only when no depth filter walk was seen for 60 such frames (in the maps with the
// filter the walk's own place is used, before the filter reads the depth).
struct NoFilter { int zdraws = 0; int walk_seen = 60; std::uint64_t walk_frame = 0; std::uint32_t zbp = 0, zpsm = 0x30, fbp = ~0u, fbw = 0; std::uint64_t xyoffset = 0; std::uint32_t copies[4] = {~0u, ~0u, ~0u, ~0u}; int ncopies = 0; };
NoFilter g_nofilter;
void note_depth_draw(const Context &c, std::uint32_t fbp, std::uint32_t fbw) {   // a draw with the depth test into a 32-bit picture wider than a page
    NoFilter &n = g_nofilter;
    const std::uint64_t test = c.test;
    if (!((test >> 16) & 1u) || ((test >> 17) & 3u) == 1u) return;   // no depth test, or "always" (a clear)
    // v0.10.48: only the full-width picture counts (the shadow's 256 x 128 and the floor's reflection, drawn with depth in the middle
    // of the 3D, set the count back to nothing every time, so with the PS2 filter off the AO and the effects never found the 3D's end)
    if (fbw < 10) return;
    if (fbp != n.fbp) n.fbp = fbp, n.zdraws = 0;
    n.fbw = fbw, n.xyoffset = c.xyoffset;
    ++n.zdraws;
    n.zbp = static_cast<std::uint32_t>(c.zbuf & 0x1FFu) * 32u, n.zpsm = 0x30u | (static_cast<std::uint32_t>(c.zbuf >> 24) & 0xFu);
}
std::uint64_t scene_offset(std::uint32_t fbp) { return g_nofilter.fbp == fbp ? g_nofilter.xyoffset : 0u; }
void note_picture_read(std::uint32_t fbp, std::uint32_t tbp, std::uint32_t) {   // a textured sprite: does it read the finished 3D picture?
    NoFilter &n = g_nofilter;
    if (tbp == n.fbp && fbp != n.fbp) {   // v0.10.36: the buffers the 3D picture is copied into (the water's distortion)
        bool known = false;
        for (std::uint32_t b : n.copies) known = known || b == fbp;
        if (!known) n.copies[n.ncopies++ % 4] = fbp;
    }
    if (tbp != n.fbp || fbp == n.fbp || n.zdraws < 100 || n.fbw < 10) return;   // (a narrower 3D picture: a picture in the picture)
    const std::uint32_t draws = static_cast<std::uint32_t>(n.zdraws);
    // v0.10.36: with no filter walk the AO no longer runs here: the picture is read several times a frame where the water runs
    // (its copy for the distortion, mid-3D) and once more after the HUD, and the AO and the effects ran at each read (five
    // times a frame in the hotel's flooded hall with the PS2 filter off; the HUD greyed by the colour grade). note_flat_draw.
    if (n.walk_seen <= 0) return;   // (the HUD faded out by the dynamic HUD is still drawn, with less alpha: its first piece comes)
    g_ao_draws = draws;
    n.zdraws = 0;   // once per frame: the next frame's 3D counts again
    if (n.walk_seen > 0) {
        --n.walk_seen;
#ifdef PS2_GPU
        // v0.10.5: frame generation does not wait for the AO's 60 pictures (it would be off for 3 s after every load)
        if (gpu_on() && gpu::motion_wanted() && n.fbw >= 8 && n.fbw <= 16)
            gpu::interp_capture(n.zbp, n.zpsm, n.fbw, n.fbw * 64u, 448u, static_cast<float>(n.xyoffset & 0xFFFFu) / 16.0f,
                                static_cast<float>((n.xyoffset >> 32) & 0xFFFFu) / 16.0f, draws, n.fbp, 0u);
#endif
        return;
    }
    g_scene_bp = n.fbp, g_scene_bw = n.fbw, g_scene_xyoffset = n.xyoffset;   // the 3D picture (not the last buffer drawn into)
    run_ao(n.zbp, n.zpsm);
}
// v0.10.36: with no filter walk (the PS2 filter off, the tutorial), the AO and the effects go before the first flat sprite drawn
// into the 3D picture after its 3D (no depth test, or "always"), not textured from a copy of the picture: the HUD's first piece,
// the cinema bars. Once a frame: the depth draws count again from there.
void note_flat_draw(const Context &c, std::uint32_t fbp, bool sprite, bool textured) {
    NoFilter &n = g_nofilter;
    static const char *flat_log = std::getenv("PS2_FLAT_LOG");
    if (flat_log && trace::g_frame == std::strtoull(flat_log, nullptr, 10) && fbp == n.fbp)
        std::fprintf(stderr, "[flat] sprite %d after %d depth draws: test %llX tex0 %llX alpha %llX xyoff %llX copies %X %X\n", sprite ? 1 : 0, n.zdraws,
                     static_cast<unsigned long long>(c.test), static_cast<unsigned long long>(c.tex0), static_cast<unsigned long long>(c.alpha),
                     static_cast<unsigned long long>(c.xyoffset), n.copies[0], n.copies[1]);
    // v0.10.48 (a report: "PS2 post processing option should be an isolated option, turning it off also disables the AO"): the PS2
    // filter counts as on only while its walk was seen in the last few frames. The count of reads before (walk_seen) only went down
    // when a sprite read the finished picture, which some places never do with the filter off: switched off in play (or loaded from
    // a state made with it on), the AO and the effects waited for good.
    const bool walking = n.walk_frame != 0 && ps2::frame_count() < n.walk_frame + 8;
    if (!walking) n.walk_seen = 0;
    if (!sprite || fbp != n.fbp || n.zdraws < 100 || n.fbw < 10 || walking) return;
    const std::uint64_t test = c.test;
    if (((test >> 16) & 1u) && ((test >> 17) & 3u) != 1u) return;   // depth-tested: still the 3D
    // a copy of the 3D picture laid back (the water's distortion mid-3D, textured from the copy, no alpha test): still the 3D. The
    // HUD's pieces have the alpha test on (the hotel's flooded hall: 3000D after 3785 depth draws); the cinema bars are untextured.
    if (!(test & 1u)) {   // (the PRIM word can say untextured for these; tex0 is what counts)
        const std::uint32_t tbp = static_cast<std::uint32_t>(c.tex0) & 0x3FFFu;
        for (std::uint32_t b : n.copies)
            if (b != ~0u && tbp >= b && tbp < b + 0x800u) return;
    }
    // (v0.10.48: in the office the end is the floor's reflection laid back with the alpha test, the depth still whole; by the time
    // the 3D picture is laid into the shown buffer, the depth holds the reflection's pass and the AO finds nothing)
    static const bool log = std::getenv("PS2_POST_LOG") != nullptr;
    if (log) std::fprintf(stderr, "[post] flat sprite after %d depth draws: test %llX tex0 %llX alpha %llX\n", n.zdraws, static_cast<unsigned long long>(c.test),
                          static_cast<unsigned long long>(c.tex0), static_cast<unsigned long long>(c.alpha));
    g_ao_draws = static_cast<std::uint32_t>(n.zdraws);
    n.zdraws = 0;
    g_scene_bp = n.fbp, g_scene_bw = n.fbw, g_scene_xyoffset = n.xyoffset;
    run_ao(n.zbp, n.zpsm);
}
// v0.10.37: the same test for a sprite the engine then leaves out (the HUD faded out to nothing, the cinema bars hidden, a subtitle
// box): it marks the end of the 3D as well. Without it, with the PS2 filter off, a frame whose HUD was faded or a scene whose bars
// were hidden had its AO and effects put on the next frame's first sprite: on the picture already shown, so the blur of the depth
// of field came and went in scenes and the subtitles flashed (the recordings of December 26).
void early_flat(const State &s) {
    std::uint64_t attr = s.prim;
    if (!(s.prmodecont & 1u)) attr = (s.prim & 7u) | (s.prmode & ~7ull);
    if ((attr & 7u) != 6u || g_walk.active) return;
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const std::uint32_t fbp = static_cast<std::uint32_t>(c.frame & 0x1FFu) * 32u, fbw = static_cast<std::uint32_t>(c.frame >> 16) & 0x3Fu;
    const std::uint32_t fpsm = static_cast<std::uint32_t>(c.frame >> 24) & 0x3Fu;
    if (fbw > 1 && fpsm == 0x00) note_flat_draw(c, fbp, true, (attr & 0x10u) != 0);
}
bool step(const State &s, std::uint64_t attr) {
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const std::uint32_t fbp = static_cast<std::uint32_t>(c.frame & 0x1FFu) * 32u, fbw = static_cast<std::uint32_t>(c.frame >> 16) & 0x3Fu;
    const std::uint32_t fpsm = static_cast<std::uint32_t>(c.frame >> 24) & 0x3Fu, fbmsk = static_cast<std::uint32_t>(c.frame >> 32);
    const std::uint32_t tbp = static_cast<std::uint32_t>(c.tex0) & 0x3FFFu, tbw = static_cast<std::uint32_t>(c.tex0 >> 14) & 0x3Fu;
    const std::uint32_t tpsm = static_cast<std::uint32_t>(c.tex0 >> 20) & 0x3Fu, cbp = static_cast<std::uint32_t>(c.tex0 >> 37) & 0x3FFFu;
    const std::uint32_t fix = static_cast<std::uint32_t>(c.alpha >> 32) & 0xFFu, abcd = static_cast<std::uint32_t>(c.alpha) & 0xFFu, dmode = (abcd >> 6) & 3u;
    const bool textured = (attr & 0x10u) != 0, sprite = (attr & 7u) == 6;
    Walk &w = g_walk;
    if (!w.active) {
        if (fbw > 1) {   // remember the width of each buffer drawn into
            int i = 0;
            while (i < std::min(g_last_n, 8) && g_last_bp[i] != fbp) ++i;
            if (i == std::min(g_last_n, 8)) i = g_last_n++ % 8;
            g_last_bp[i] = fbp, g_last_bw[i] = fbw;
            if (sprite && textured) note_picture_read(fbp, tbp, fbw);
            if (fpsm == 0x00) {
                note_flat_draw(c, fbp, sprite, textured);   // v0.10.36 (before g_scene_bp moves: the AO's picture)
                g_scene_bp = fbp, g_scene_bw = fbw, g_scene_xyoffset = c.xyoffset;
                note_depth_draw(c, fbp, fbw);
            }
            return true;
        }
        if (sprite && textured) note_picture_read(fbp, tbp, fbw);
        const std::uint32_t zbp = static_cast<std::uint32_t>(c.zbuf & 0x1FFu) * 32u;
        // the walk starts: the first page of the depth (or, v0.10.17, of the 3D picture: the maps without a depth stage) copied as
        // 16-bit into a 64-wide buffer
        const bool copy16 = sprite && textured && fbw == 1 && fpsm == 0x0A && tpsm == 0x0A && tbw == 1;
        const bool colour = copy16 && tbp != zbp && g_scene_bp && tbp == g_scene_bp;
        if (!(copy16 && (tbp == zbp || colour))) return true;
        w = Walk{};
        w.active = true, w.zbp = zbp, w.zpsm = 0x30u | ((static_cast<std::uint32_t>(c.zbuf >> 24)) & 0xFu), w.buf = fbp, w.pages = 1, w.copies = 1;
        w.colour = colour, w.page_src = tbp;
        g_nofilter.walk_seen = 60, g_nofilter.zdraws = 0, g_nofilter.walk_frame = ps2::frame_count();   // (the AO: when the walk ends, finish())
        return true;
    }
    if (fbw != 1) {   // the walk is over
        finish();
        return step(s, attr);
    }
    // a page starts: its depth copied into the walk's buffer
    if (sprite && textured && fbp == w.buf && tpsm == 0x0A && tbp == w.page_src + 32u * w.pages && (w.decided || w.nops > 0)) {
        if (!w.decided) decide(w);
        ++w.pages;
        return !w.replace;
    }
    if (w.decided) return !w.replace;
    // the first page: written down, and drawn
    const auto unknown = [&](const char *why) { if (!w.unknown) w.unknown = true, w.why = why; };
    if (textured && tpsm == 0x13) {   // a byte read through a palette into the accumulator
        w.acc = fbp;
        if (fix == 0x80 && w.nweights == 0 && !w.colour) {   // the depth: the first palette sets, the next ones add
            w.acc_kind = 1;
            int k = 0;
            while (k < w.ndepth && w.depth[k] != cbp) ++k;
            if (k == w.ndepth) {
                if (w.ndepth == kMaxDepth) unknown("more than three depth palettes");
                else w.depth[w.ndepth] = cbp, w.depth_add[w.ndepth] = dmode == 1, ++w.ndepth;
            }
        } else {
            w.acc_kind = 2;
            w.luma = cbp;
            if ((w.nweights == 0 || w.weights[w.nweights - 1] != fix) && w.nweights < 3) w.weights[w.nweights++] = fix;
        }
    } else if (textured && tpsm == 0x0A && tbp == w.acc && w.acc) {   // the accumulator copied out: first the depth's result, then the brightness'
        // (v0.10.17: by what the accumulator holds: a walk without the depth stage copies the brightness out first)
        if (w.acc_kind == 1 && !w.dbuf) w.dbuf = fbp;
        else if (w.acc_kind == 2 && !w.lbuf && fbp != w.dbuf) w.lbuf = fbp;
    } else if (fbmsk == 0x00FFFFFFu || fbmsk == 0xFF000000u) {   // a write into the frame's page
        if (fbp != w.buf && fbp != w.acc && fbp != w.dbuf && fbp != w.lbuf) {
            if (!w.first_page) w.first_page = fbp;
            if (w.nops == kMaxOps) unknown("more than eight writes");
            else {
                Op &op = w.ops[w.nops++];
                op.alpha = fbmsk == 0x00FFFFFFu, op.abcd = abcd, op.fix = fix;
                if (textured && tpsm == 0x1B && tbp == w.dbuf) op.src = 0, op.value = cbp;
                else if (textured && tpsm == 0x1B && tbp == w.lbuf) op.src = 1, op.value = cbp;
                else if (!textured) op.src = 2, op.value = static_cast<std::uint32_t>(s.queue[1].r) | static_cast<std::uint32_t>(s.queue[1].g) << 8 |
                                                         static_cast<std::uint32_t>(s.queue[1].b) << 16 | static_cast<std::uint32_t>(s.queue[1].a) << 24;
                else unknown("a write from another picture");
                if (!op.alpha && ((abcd & 3u) == 3u || ((abcd >> 2) & 3u) == 3u || ((abcd >> 6) & 3u) == 3u)) unknown("a blend this does not know");
                if (op.alpha && !textured) unknown("a flat alpha");
            }
        }
    }
    return true;
}
}  // namespace rdfilter

// rawdanger-recomp v0.10.63: the hand lamps' light (docs/GRAPHICS.md, "The hand lamps"). The game turns the depth buffer over, draws
// the lamp's volume (a cone, an egg) into the picture's alpha as a stencil, turns the depth back and lays ONE flat colour on every
// pixel inside: x3 for a flashlight, + (16, 14, 12) for a lantern. No falloff, no angle, a hard edge. With the setting on, that
// full-screen sprite (drawn as 32-pixel strips) is left out and gs.wgsl hand_light works the light out for every sample from the depth.
namespace handlamp {
std::atomic<int> g_mode{[] { const char *v = std::getenv("PS2_HAND_LIGHT"); return v ? std::atoi(v) : 1; }()};
std::atomic<std::uint64_t> g_lit{0};
constexpr int kHead = 17, kEach = 13;
float g_data[kHead + 6 * kEach] = {};
std::atomic<int> g_shadows{[] { const char *v = std::getenv("PS2_LAMP_SHADOWS"); return v ? std::atoi(v) : 1; }()};   // v0.10.72: what stands in a lamp's light throws a shadow
int g_n = 0;
unsigned g_used = 0;       // lamps already lit in this picture (a bit each)
// v0.10.74 (a recording: "flashlight blinking?": two officers, one lamp lit twice and the other not for a picture, several times a second): g_used was
// cleared when news of the lamps came, which with a still camera can be between two lamps of one picture. Now by the picture itself: the
// lamps' light is laid one after the other, with nothing solid drawn between
int g_solid = 0;           // solid triangles since the last lamp
bool g_group = false;      // the strips of a sprite being left out
void take(const float *d, int n) {
    if (n < kHead || n > static_cast<int>(sizeof g_data / 4)) return;
    std::memcpy(g_data, d, static_cast<std::size_t>(n) * 4);
    g_n = static_cast<int>(d[16]);
}
#ifdef PS2_GPU
bool inverse(const double (&m)[4][4], double (&o)[4][4]) {
    double a[4][8];
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 8; ++c) a[r][c] = c < 4 ? m[r][c] : (c - 4 == r ? 1.0 : 0.0);
    for (int i = 0; i < 4; ++i) {
        int p = i;
        for (int r = i + 1; r < 4; ++r) if (std::fabs(a[r][i]) > std::fabs(a[p][i])) p = r;
        if (std::fabs(a[p][i]) < 1e-12) return false;
        if (p != i) for (int c = 0; c < 8; ++c) std::swap(a[p][c], a[i][c]);
        const double d = 1.0 / a[i][i];
        for (double &v : a[i]) v *= d;
        for (int r = 0; r < 4; ++r) if (r != i) { const double f = a[r][i]; for (int c = 0; c < 8; ++c) a[r][c] -= f * a[i][c]; }
    }
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) o[r][c] = a[r][4 + c];
    return true;
}
#endif
// a draw: false when it is one of the lamp's strips (its light is done here)
bool step(const State &s, std::uint64_t attr) {
    if (!g_n || g_mode.load(std::memory_order_relaxed) != 1) return true;
#ifdef PS2_GPU
    if (!gpu_on() || cpu_raster()) return true;
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const std::uint32_t abcd = static_cast<std::uint32_t>(c.alpha) & 0xFFu, fix = static_cast<std::uint32_t>(c.alpha >> 32) & 0xFFu;
    const std::uint32_t fbw = static_cast<std::uint32_t>(c.frame >> 16) & 0x3Fu;
    // a flat blended sprite on the colours only, where the alpha's top bit is set (DATE 1, DATM 1)
    const bool lamp = (attr & 7u) == 6 && !(attr & 0x10u) && (attr & 0x40u) && fbw >= 8 && ((c.frame >> 24) & 0x3Fu) == 0 &&
                      static_cast<std::uint32_t>(c.frame >> 32) == 0xFF000000u && ((c.test >> 14) & 1u) &&
                      (abcd == (0u | 2u << 2 | 2u << 4 | 1u << 6) || abcd == (1u | 2u << 2 | 0u << 4 | 1u << 6));
    if (!lamp) {
        g_group = false;
        const std::uint32_t kind = static_cast<std::uint32_t>(attr) & 7u;
        if (kind >= 3u && kind <= 5u && !((c.zbuf >> 32) & 1u) && static_cast<std::uint32_t>(c.frame >> 32) == 0u && ++g_solid > 64) g_used = 0;
        if (static const bool log = std::getenv("PS2_LAMP_LOG") != nullptr; log && kind == 6u && !(attr & 0x10u) && ((c.test >> 14) & 1u))
            std::fprintf(stderr, "[lamp] not one: attr %llX alpha %llX test %llX frame %llX colour %u %u %u box %.0f %.0f\n", static_cast<unsigned long long>(attr), static_cast<unsigned long long>(c.alpha), static_cast<unsigned long long>(c.test), static_cast<unsigned long long>(c.frame), s.queue[1].r, s.queue[1].g, s.queue[1].b, s.queue[0].x / 16.0f, s.queue[1].x / 16.0f);
        return true;
    }
    if (g_group) return false;   // the next strips
    g_solid = 0;
    const auto &v = s.queue[1];
    int at = -1;
    // (two rounds: a lamp not lit in this picture yet, then any of that colour, so a picture sent without news of its lamps never falls
    // back to the flat light for one frame)
    for (int j = 0; j < 2 * g_n && at < 0; ++j) {
        const int i = j % g_n;
        const float *l = g_data + kHead + i * kEach;
        if ((j >= g_n || !(g_used >> i & 1u)) && l[7] == v.r && l[8] == v.g && l[9] == v.b && (l[11] == 2.0f || l[11] == 5.0f)) at = i;
    }
    if (static const bool log = std::getenv("PS2_LAMP_LOG") != nullptr; log)
        std::fprintf(stderr, "[lamp] frame %llu: colour %u %u %u alpha %llX -> lamp %d of %d (lit %X)\n", static_cast<unsigned long long>(ps2::frame_count()), v.r, v.g, v.b, static_cast<unsigned long long>(c.alpha), at, g_n, g_used);
    if (at < 0 || ((abcd & 3u) == 0u && fix != 0x80u)) return true;   // not a lamp this knows: the game's way
    const float *l = g_data + kHead + at * kEach;
    double m[4][4], inv[4][4];
    for (int r = 0; r < 4; ++r) for (int k = 0; k < 4; ++k) m[r][k] = g_data[r * 4 + k];
    // the world measured from the lamp, the screen from the picture's corner
    for (int k = 0; k < 4; ++k) m[3][k] += l[0] * m[0][k] + l[1] * m[1][k] + l[2] * m[2][k];
    const double ox = static_cast<double>(c.xyoffset & 0xFFFFu) / 16.0, oy = static_cast<double>((c.xyoffset >> 32) & 0xFFFFu) / 16.0;
    for (int r = 0; r < 4; ++r) m[r][0] -= ox * m[r][3], m[r][1] -= oy * m[r][3];
    if (!inverse(m, inv)) return true;
    std::uint32_t p[64] = {static_cast<std::uint32_t>(c.frame & 0x1FFu) * 32u, fbw, fbw * 64u, 448u, static_cast<std::uint32_t>(c.zbuf & 0x1FFu) * 32u,
                           0x30u | (static_cast<std::uint32_t>(c.zbuf >> 24) & 0xFu), l[11] == 2.0f ? 0u : 1u};
    const auto put = [&](int i, double x) { const float f = static_cast<float>(x); std::memcpy(p + i, &f, 4); };
    for (int r = 0; r < 4; ++r) for (int k = 0; k < 4; ++k) put(8 + r * 4 + k, inv[r][k]);
    for (int k = 0; k < 3; ++k) put(24 + k, l[3 + k]);
    put(27, l[6]);
    for (int k = 0; k < 3; ++k) put(28 + k, l[7 + k]);
    static const std::array<float, 4> tune = [] {   // PS2_HAND_LIGHT_TUNE="strength,reach,width,spill" (tests)
        std::array<float, 4> t = {1.0f, 1.0f, 1.0f, 1.0f};
        if (const char *e = std::getenv("PS2_HAND_LIGHT_TUNE")) std::sscanf(e, "%f,%f,%f,%f", &t[0], &t[1], &t[2], &t[3]);
        return t;
    }();
    const bool car = l[12] == 9.0f;   // v0.10.72: a headlight: farther and wider, little of it scattered
    static const float kCar[4] = {0.36f, 1.75f, 1.35f, 0.7f};
    for (int k = 0; k < 4; ++k) put(32 + k, tune[static_cast<std::size_t>(k)] * (car ? kCar[k] : 1.0f));
    // v0.10.72: for the shadows: the lamp's world to the screen, the eye's place, and how near the lamp nothing counts (the hand and the arm
    // that hold it; a headlight's own bonnet)
    if (g_shadows.load(std::memory_order_relaxed)) {
        double a[4][4] = {{m[0][0], m[1][0], m[2][0], -m[3][0]}, {m[0][1], m[1][1], m[2][1], -m[3][1]}, {m[0][3], m[1][3], m[2][3], -m[3][3]}, {0, 0, 0, 1}}, b[4][4];
        if (inverse(a, b)) {
            for (int r = 0; r < 4; ++r) for (int k = 0; k < 4; ++k) put(44 + r * 4 + k, m[r][k]);
            for (int k = 0; k < 3; ++k) put(36 + k, -b[k][3]);
            put(39, car ? 0.6 : 0.9);
        }
    }
    gpu::hand_light(p);
    g_used |= 1u << at, g_group = true;
    g_lit.fetch_add(1, std::memory_order_relaxed);
    return false;
#else
    (void)s, (void)attr;
    return true;
#endif
}
}  // namespace handlamp

// Inlined into the PACKED run (write_packed_run): as a call of its own it cost the ship about 0.15 ms of the drawing thread a frame.


// rawdanger-recomp (v0.10.8): frame generation of things that are not characters (cars, debris, doors). Each step the 3D drawn
// into the 640-wide picture with the depth test is kept as batches (a batch: the vertices drawn with one set-up, keyed by its
// texture, primitive and picture), their GS place (x, y in pixels, depth). At the step's mark they go back to the world through the
// inverse of the step's matrix and are matched with the step before (the n-th batch of a key with the n-th, the same number of
// vertices): a batch that moved (more than its places' own precision, less than 3 m) gives its turn and shift (Horn's method), and
// batches next to each other that moved alike become one object: its box in the world and the matrix back to where it was.
namespace motion {
struct Batch { std::uint64_t key; std::uint32_t first, count; bool edge = false; };
std::vector<Batch> g_batches;
std::vector<float> g_places;   // x y depth per vertex
std::vector<std::uint8_t> g_inside;   // v0.10.9: per vertex, well inside the picture (not a corner the game's clipper made at its edge)
std::uint64_t g_key = ~0ull;
std::uint32_t g_gen = ~0u;
std::vector<Batch> g_prev_batches;
std::vector<float> g_prev_world;   // x y z per vertex (nan where it had no place)
bool g_prev_valid = false;
std::uint64_t g_stats[4] = {};    // last step: batches, matched, moved, objects
std::atomic<bool> g_list{[] { const char *v = std::getenv("PS2_FRAME_GEN_OBJECTS_LOG"); return v && *v && *v != '0'; }()};   // Settings > Debug
std::uint64_t g_why[5] = {};      // last step, not matched: no such batch before, no place (behind the camera), none near, on a character, a sprite

[[gnu::noinline]] void note(const State &s, const Vertex &v) {
    std::uint64_t attr = s.prim;
    if (!(s.prmodecont & 1u)) attr = (s.prim & 7u) | (s.prmode & ~7ull);
    const std::uint32_t prim = static_cast<std::uint32_t>(s.prim) & 7u;
    if (prim < 3 || prim > 5) return;
    const Context &c = s.ctx[(attr >> 9) & 1u];
    if (!((c.test >> 16) & 1u) || ((c.test >> 17) & 3u) == 1u) return;   // no depth test, or "always" (a clear)
    if ((c.zbuf >> 32) & 1u) return;   // no depth written: rain, splashes, smoke and glow (they change as they go; the things are solid)
    if (((c.frame >> 16) & 0x3Fu) != 10u || ((c.frame >> 24) & 0x3Fu) != 0u) return;   // the 640-wide 32-bit picture only
    const std::uint64_t key = (c.tex0 & 0x3FFFFFFFFull) ^ ((attr & 0x7FFull) << 40) ^ ((c.frame & 0x1FFull) << 51);
    if (key != g_key || g_setup_generation != g_gen || g_batches.empty()) {
        g_key = key, g_gen = g_setup_generation;
        g_batches.push_back({key, static_cast<std::uint32_t>(g_places.size() / 3), 0});
    }
    // on or past the picture's edge: the game cuts what crosses it there, and those corners are not points of the thing
    const float ofx = static_cast<float>(c.xyoffset & 0xFFFFu) / 16.0f, ofy = static_cast<float>((c.xyoffset >> 32) & 0xFFFFu) / 16.0f;
    const float px = static_cast<float>(v.x) / 16.0f - ofx, py = static_cast<float>(v.y) / 16.0f - ofy;
    const bool inside = px >= 2.0f && px <= 638.0f && py >= 2.0f && py <= 446.0f;
    if (!inside) g_batches.back().edge = true;
    g_inside.push_back(inside ? 1u : 0u);
    g_places.push_back(static_cast<float>(v.x) / 16.0f);
    g_places.push_back(static_cast<float>(v.y) / 16.0f);
    g_places.push_back(static_cast<float>(v.z));
    ++g_batches.back().count;
}

bool invert(const float *m, double *out) {
    double a[4][8];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 8; ++j) a[i][j] = j < 4 ? m[i * 4 + j] : (j - 4 == i ? 1.0 : 0.0);
    for (int c = 0; c < 4; ++c) {
        int best = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[best][c])) best = r;
        if (std::fabs(a[best][c]) < 1e-12) return false;
        if (best != c) for (int j = 0; j < 8; ++j) std::swap(a[c][j], a[best][j]);
        const double d = a[c][c];
        for (int j = 0; j < 8; ++j) a[c][j] /= d;
        for (int r = 0; r < 4; ++r) {
            if (r == c) continue;
            const double f = a[r][c];
            if (f != 0.0) for (int j = 0; j < 8; ++j) a[r][j] -= f * a[c][j];
        }
    }
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) out[i * 4 + j] = a[i][j + 4];
    return true;
}

// the rotation R (row-major, applied as R * column vector) that best turns the points a (centred) onto b (centred): Horn's quaternion
void rotation_fit(const std::vector<double> &a, const std::vector<double> &b, double R[9]) {
    double S[3][3] = {};
    for (std::size_t i = 0; i + 2 < a.size(); i += 3)
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) S[r][c] += a[i + r] * b[i + c];
    const double N[4][4] = {
        {S[0][0] + S[1][1] + S[2][2], S[1][2] - S[2][1], S[2][0] - S[0][2], S[0][1] - S[1][0]},
        {S[1][2] - S[2][1], S[0][0] - S[1][1] - S[2][2], S[0][1] + S[1][0], S[2][0] + S[0][2]},
        {S[2][0] - S[0][2], S[0][1] + S[1][0], -S[0][0] + S[1][1] - S[2][2], S[1][2] + S[2][1]},
        {S[0][1] - S[1][0], S[2][0] + S[0][2], S[1][2] + S[2][1], -S[0][0] - S[1][1] + S[2][2]}};
    double shift = 0.0;   // the largest eigenvector by power iteration (shifted to be the largest in size)
    for (int i = 0; i < 4; ++i) {
        double row = 0.0;
        for (int j = 0; j < 4; ++j) row += std::fabs(N[i][j]);
        shift = std::max(shift, row);
    }
    double q[4] = {1, 0, 0, 0};
    for (int it = 0; it < 64; ++it) {
        double n[4];
        for (int i = 0; i < 4; ++i) {
            n[i] = shift * q[i];
            for (int j = 0; j < 4; ++j) n[i] += N[i][j] * q[j];
        }
        const double len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2] + n[3] * n[3]);
        if (!(len > 1e-30)) break;
        for (int i = 0; i < 4; ++i) q[i] = n[i] / len;
    }
    const double w = q[0], x = q[1], y = q[2], z = q[3];
    R[0] = 1 - 2 * (y * y + z * z), R[1] = 2 * (x * y - w * z), R[2] = 2 * (x * z + w * y);
    R[3] = 2 * (x * y + w * z), R[4] = 1 - 2 * (x * x + z * z), R[5] = 2 * (y * z - w * x);
    R[6] = 2 * (x * z - w * y), R[7] = 2 * (y * z + w * x), R[8] = 1 - 2 * (x * x + y * y);
}

// The step's mark (m: its matrix): the objects that moved, appended to out as how many, then 24 floats each (the box's corners, then
// the matrix, rows, that takes a point of the object back to where it was a step before)
void on_mark(const float *m, int n_after, std::vector<float> &out) {
    const std::size_t at = out.size();
    out.push_back(0.0f);
    double inv[16];
    const bool ok = invert(m, inv);
    // the eye: where x, y and w all come to 0 (the matrix's rows applied to a row vector)
    double eye[3] = {0, 0, 0};
    {
        const double a[3][3] = {{m[0], m[4], m[8]}, {m[1], m[5], m[9]}, {m[3], m[7], m[11]}}, r[3] = {-m[12], -m[13], -m[15]};
        const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) + a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
        if (std::fabs(det) > 1e-12)
            for (int k = 0; k < 3; ++k) {
                double b[3][3];
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j) b[i][j] = j == k ? r[i] : a[i][j];
                eye[k] = (b[0][0] * (b[1][1] * b[2][2] - b[1][2] * b[2][1]) - b[0][1] * (b[1][0] * b[2][2] - b[1][2] * b[2][0]) + b[0][2] * (b[1][0] * b[2][1] - b[1][1] * b[2][0])) / det;
            }
    }
    static double prev_eye[3] = {0, 0, 0};
    const double eye_move[3] = {eye[0] - prev_eye[0], eye[1] - prev_eye[1], eye[2] - prev_eye[2]};
    std::vector<float> world(g_places.size(), std::numeric_limits<float>::quiet_NaN());
    if (ok)
        for (std::size_t i = 0; i + 2 < g_places.size(); i += 3) {
            // v0.10.9: a corner at or past the picture's edge has no place (the clipper made it there): the thing is compared by its
            // other corners, so one crossing the edge of the screen moves too
            if (i / 3 < g_inside.size() && !g_inside[i / 3]) continue;
            const double x = g_places[i], y = g_places[i + 1], z = g_places[i + 2];
            double h[4];
            for (int c = 0; c < 4; ++c) h[c] = x * inv[c] + y * inv[4 + c] + z * inv[8 + c] + inv[12 + c];
            if (std::fabs(h[3]) < 1e-9) continue;
            const double wx = h[0] / h[3], wy = h[1] / h[3], wz = h[2] / h[3];
            // (v0.10.9: and a corner at the near plane, where the game cut what goes behind the eye: it is on the plane, with the eye)
            if (std::hypot(wx - eye[0], wy - eye[1], wz - eye[2]) < 1.5) continue;
            world[i] = static_cast<float>(wx), world[i + 1] = static_cast<float>(wy), world[i + 2] = static_cast<float>(wz);
        }
    std::uint64_t matched = 0, moved = 0;
    struct Obj { double lo[3], hi[3], t[3], R[9]; };
    std::vector<Obj> objs;
    if (g_prev_valid && ok) {
        // the characters (their bones' spheres): their batches move with the bones, not as things
        std::vector<float> spheres;   // x y z radius
        {
            const int limbs = n_after > 16 ? static_cast<int>(m[16]) : 0;
            const int at_bones = 17 + limbs * 8;
            if (n_after > at_bones) {
                const int nb = static_cast<int>(m[at_bones]);
                float last = -1.0f;
                std::vector<float> pts;
                const auto flush = [&] {
                    if (pts.empty()) return;
                    // round the first bone (the root), out to the farthest bone within 2.5 m of it (a bone left at the world's
                    // origin, unused, would make the sphere cover the whole place)
                    const double c[3] = {pts[0], pts[1], pts[2]};
                    double r = 0.0;
                    for (std::size_t i = 0; i < pts.size(); i += 3) {
                        const double d = std::hypot(pts[i] - c[0], pts[i + 1] - c[1], pts[i + 2] - c[2]);
                        if (d < 2.5) r = std::max(r, d);
                    }
                    spheres.insert(spheres.end(), {static_cast<float>(c[0]), static_cast<float>(c[1]), static_cast<float>(c[2]), static_cast<float>(r + 0.4)});
                    pts.clear();
                };
                for (int b = 0; b < nb && at_bones + 1 + (b + 1) * 21 <= n_after; ++b) {
                    const float *r = m + at_bones + 1 + b * 21;
                    if (r[1] != last) flush(), last = r[1];
                    pts.insert(pts.end(), {r[17], r[18], r[19]});
                }
                flush();
            }
        }
        const auto centroid = [](const std::vector<float> &w, const Batch &b, double c[3]) {
            c[0] = c[1] = c[2] = 0.0;
            std::uint32_t n = 0;
            for (std::uint32_t v = 0; v < b.count; ++v) {
                const float *q = &w[(b.first + v) * 3u];
                if (!std::isfinite(q[0])) continue;   // (at the edge, or behind the eye)
                c[0] += q[0], c[1] += q[1], c[2] += q[2], ++n;
            }
            if (n < 3) return false;
            for (int k = 0; k < 3; ++k) c[k] /= n;
            return true;
        };
        struct Cand { std::uint32_t index; double c[3]; };
        std::unordered_map<std::uint64_t, std::vector<Cand>> before;
        for (std::uint32_t i = 0; i < g_prev_batches.size(); ++i) {
            Cand cd{i, {}};
            if (centroid(g_prev_world, g_prev_batches[i], cd.c)) before[g_prev_batches[i].key ^ (static_cast<std::uint64_t>(g_prev_batches[i].count) << 32)].push_back(cd);
        }
        std::unordered_map<std::uint64_t, std::uint32_t> seen;
        for (const Batch &b : g_batches) {
            const std::uint64_t k2 = b.key ^ (static_cast<std::uint64_t>(b.count) << 32);
            const std::uint32_t nth = seen[k2]++;
            if (b.count < 3) continue;
            {   // one depth for all its places: a sprite set to face the screen (a light, a flare), turning with the camera
                // or pressed to the edge of the drawing space (the game's clipper puts far-off corners there: not where they are)
                // (v0.10.9: corners at the picture's edge are left out of the comparison below, not the whole thing)
                bool flat = true;
                float z0 = -1.0f;
                std::uint32_t in = 0;
                for (std::uint32_t v = 0; v < b.count; ++v) {
                    if (!g_inside[b.first + v]) continue;
                    const float z = g_places[(b.first + v) * 3u + 2];
                    if (z0 < 0.0f) z0 = z;
                    flat &= z == z0;
                    ++in;
                }
                if (flat || in < 4) { ++g_why[4]; continue; }
            }
            const auto it = before.find(k2);
            if (it == before.end()) { ++g_why[0]; continue; }
            double cb0[3];
            if (!centroid(world, b, cb0)) { ++g_why[1]; continue; }
            // at the eye (drawn with its depth pressed to the nearest: it comes back to the camera's place, and goes with it)
            {
                bool at_eye = false;
                for (std::uint32_t v = 0; v < b.count && !at_eye; ++v) {
                    const float *q = &world[(b.first + v) * 3u];
                    at_eye = std::hypot(q[0] - eye[0], q[1] - eye[1], q[2] - eye[2]) < 0.5;
                }
                if (at_eye) { ++g_why[1]; continue; }
            }
            // the same kind of batch (key, number of vertices) nearest to it a step before (around the same place in the order)
            const std::vector<Cand> &list = it->second;
            const std::size_t span = list.size() <= 512 ? list.size() : 256;   // all of them, or those round the same place in the order
            const std::size_t from = list.size() <= 512 ? 0 : (nth > span ? nth - span : 0), to = list.size() <= 512 ? list.size() : std::min<std::size_t>(list.size(), nth + span + 1);
            double best = 3.0;
            const Cand *pick = nullptr;
            for (std::size_t i = from; i < to; ++i) {
                const double d = std::hypot(list[i].c[0] - cb0[0], list[i].c[1] - cb0[1], list[i].c[2] - cb0[2]);
                if (d < best) best = d, pick = &list[i];
            }
            if (!pick) { ++g_why[2]; continue; }
            bool on_character = false;
            for (std::size_t i = 0; i + 4 <= spheres.size(); i += 4)
                on_character |= std::hypot(cb0[0] - spheres[i], cb0[1] - spheres[i + 1], cb0[2] - spheres[i + 2]) < spheres[i + 3];
            if (on_character) { ++g_why[3]; continue; }
            const Batch &p = g_prev_batches[pick->index];
            ++matched;
            // how far its places moved, against how precise they are (a quarter pixel across, two depth steps along the view)
            double most = 0.0, ca[3] = {}, cb[3] = {};
            std::uint32_t used = 0;
            bool bad = false;
            for (std::uint32_t v = 0; v < b.count; ++v) {
                const float *q = &world[(b.first + v) * 3u];
                const float *o = &g_prev_world[(p.first + v) * 3u];
                if (!std::isfinite(q[0]) || !std::isfinite(o[0])) continue;   // at the edge in either step
                const double d = std::hypot(q[0] - o[0], q[1] - o[1], q[2] - o[2]);
                most = std::max(most, d);
                for (int k = 0; k < 3; ++k) ca[k] += o[k], cb[k] += q[k];
                ++used;
            }
            if (bad || used < 4) continue;
            double precision = 0.0;
            {
                const std::uint32_t mid = b.first + b.count / 2;
                const double x = g_places[mid * 3], y = g_places[mid * 3 + 1], z = g_places[mid * 3 + 2];
                const auto un = [&](double xx, double yy, double zz, double o[3]) {
                    double h[4];
                    for (int c = 0; c < 4; ++c) h[c] = xx * inv[c] + yy * inv[4 + c] + zz * inv[8 + c] + inv[12 + c];
                    for (int k = 0; k < 3; ++k) o[k] = h[k] / h[3];
                };
                double a0[3], a1[3], a2[3];
                un(x, y, z, a0), un(x + 0.25, y, z, a1), un(x, y, std::max(1.0, z - 2.0), a2);
                precision = std::hypot(a1[0] - a0[0], a1[1] - a0[1], a1[2] - a0[2]) + std::hypot(a2[0] - a0[0], a2[1] - a0[1], a2[2] - a0[2]);
            }
            if (most < 0.02 + 2.0 * precision || most > 3.0) continue;   // still (or a jump: a new place, a different thing)
            {   // and moved on the screen: a step before's places, seen from where the camera is now, a game pixel or more away
                double px = 0.0;
                for (std::uint32_t v = 0; v < b.count; ++v) {
                    const float *o = &g_prev_world[(p.first + v) * 3u];
                    if (!std::isfinite(o[0]) || !std::isfinite(world[(b.first + v) * 3u])) continue;
                    double h[4];
                    for (int c = 0; c < 4; ++c) h[c] = o[0] * m[c] + o[1] * m[4 + c] + o[2] * m[8 + c] + m[12 + c];
                    if (!(std::fabs(h[3]) > 1e-9)) { px = 0.0; break; }
                    px = std::max(px, std::hypot(h[0] / h[3] - g_places[(b.first + v) * 3u], h[1] / h[3] - g_places[(b.first + v) * 3u + 1]));
                }
                if (px < 1.0) continue;
            }
            ++moved;
            for (int k = 0; k < 3; ++k) ca[k] /= used, cb[k] /= used;
            std::vector<double> pa, pb;
            pa.reserve(used * 3), pb.reserve(used * 3);
            Obj o{};
            for (int k = 0; k < 3; ++k) o.lo[k] = 1e30, o.hi[k] = -1e30;
            for (std::uint32_t v = 0; v < b.count; ++v) {
                const float *q = &world[(b.first + v) * 3u];
                const float *pr = &g_prev_world[(p.first + v) * 3u];
                if (!std::isfinite(q[0]) || !std::isfinite(pr[0])) continue;
                for (int k = 0; k < 3; ++k) {
                    pa.push_back(pr[k] - ca[k]), pb.push_back(q[k] - cb[k]);
                    o.lo[k] = std::min(o.lo[k], static_cast<double>(q[k])), o.hi[k] = std::max(o.hi[k], static_cast<double>(q[k]));
                }
            }
            if (used >= 4) rotation_fit(pa, pb, o.R);
            else o.R[0] = o.R[4] = o.R[8] = 1.0;
            {   // a rigid move must explain it (not a bad match, not something bending)
                double worst = 0.0;
                for (std::size_t i = 0; i + 2 < pa.size(); i += 3) {
                    for (int r = 0; r < 3; ++r) {
                        const double e = o.R[r * 3] * pa[i] + o.R[r * 3 + 1] * pa[i + 1] + o.R[r * 3 + 2] * pa[i + 2] - pb[i + r];
                        worst = std::max(worst, std::fabs(e));
                    }
                }
                // (rain splashes, ripples and other effects change shape as they go: a tenth of the move off is too much)
                if (worst > 0.01 + precision + 0.1 * most) { --moved; continue; }
                if (g_list.load(std::memory_order_relaxed) && moved <= 40) {
                    const double cam = std::hypot(cb[0] - eye[0], cb[1] - eye[1], cb[2] - eye[2]);
                    float zlo = 1e30f, zhi = -1e30f, xlo = 1e30f, xhi = -1e30f, ylo = 1e30f, yhi = -1e30f;
                    for (std::uint32_t v = 0; v < b.count; ++v) {
                        const float *q = &g_places[(b.first + v) * 3u];
                        xlo = std::min(xlo, q[0]), xhi = std::max(xhi, q[0]), ylo = std::min(ylo, q[1]), yhi = std::max(yhi, q[1]), zlo = std::min(zlo, q[2]), zhi = std::max(zhi, q[2]);
                    }
                    std::fprintf(stderr, "[frame gen] moved: key %016llx, %u places, at (%.2f %.2f %.2f) %.1f m away, %.3f m most, %.3f precision, %.3f off rigid, "
                                 "screen %.0f..%.0f x %.0f..%.0f, depth %.0f..%.0f; moved (%.2f %.2f %.2f), the eye (%.2f %.2f %.2f)\n",
                                 (unsigned long long)b.key, b.count, cb[0], cb[1], cb[2], cam, most, precision, worst, xlo, xhi, ylo, yhi, zlo, zhi,
                                 cb[0] - ca[0], cb[1] - ca[1], cb[2] - ca[2], eye_move[0], eye_move[1], eye_move[2]);
                }
            }
            // q = R (p - ca) + cb  ->  t = cb - R ca
            for (int r = 0; r < 3; ++r) o.t[r] = cb[r] - (o.R[r * 3] * ca[0] + o.R[r * 3 + 1] * ca[1] + o.R[r * 3 + 2] * ca[2]);
            // one object with the last one when it moved alike (a car drawn in many strips)
            if (!objs.empty()) {
                Obj &l = objs.back();
                double dt = 0.0, dr = 0.0;
                for (int k = 0; k < 3; ++k) dt += std::fabs(l.t[k] - o.t[k]);
                for (int k = 0; k < 9; ++k) dr += std::fabs(l.R[k] - o.R[k]);
                if (dt < 0.03 && dr < 0.02) {
                    for (int k = 0; k < 3; ++k) l.lo[k] = std::min(l.lo[k], o.lo[k]), l.hi[k] = std::max(l.hi[k], o.hi[k]);
                    continue;
                }
            }
            if (objs.size() < 128) objs.push_back(o);
        }
    }
    for (const Obj &o : objs) {
        // back to a step before: p = R^T (q - t); as rows for a row vector q: G = [R (3x3 transposed twice), -t R]
        float rec[24] = {};
        for (int k = 0; k < 3; ++k) rec[k] = static_cast<float>(o.lo[k]), rec[4 + k] = static_cast<float>(o.hi[k]);
        // row-vector form: p_j = sum_i q_i R[i][j] - sum_i t_i R[i][j]
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) rec[8 + i * 4 + j] = static_cast<float>(o.R[i * 3 + j]);
        for (int j = 0; j < 3; ++j) rec[8 + 12 + j] = static_cast<float>(-(o.t[0] * o.R[0 * 3 + j] + o.t[1] * o.R[1 * 3 + j] + o.t[2] * o.R[2 * 3 + j]));
        rec[8 + 15] = 1.0f;
        out.insert(out.end(), rec, rec + 24);
    }
    // PS2_FRAME_GEN_OBJECTS_TEST=metres (a check of the whole path): everything not on a character is taken to have come that far
    // along x since the step before (one object as big as the world), so the in-between pictures show it sliding
    static const double test_move = [] { const char *v = std::getenv("PS2_FRAME_GEN_OBJECTS_TEST"); return v ? std::atof(v) : 0.0; }();
    if (test_move != 0.0 && ok) {
        float rec[24] = {-1e5f, -1e5f, -1e5f, 0, 1e5f, 1e5f, 1e5f, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, static_cast<float>(-test_move), 0, 0, 1};
        out.insert(out.end(), rec, rec + 24);
        out[at] = static_cast<float>(objs.size() + 1);
    } else
    out[at] = static_cast<float>(objs.size());
    g_stats[0] = g_batches.size(), g_stats[1] = matched, g_stats[2] = moved, g_stats[3] = objs.size();
    if (ps2::frame_generation_log())
        std::fprintf(stderr, "[frame gen] things not matched: %llu new, %llu without a place (behind or at the eye), %llu none near, %llu on a character, %llu sprites or under 4 corners inside the picture\n", (unsigned long long)g_why[0],
                     (unsigned long long)g_why[1], (unsigned long long)g_why[2], (unsigned long long)g_why[3], (unsigned long long)g_why[4]);
    std::fill(std::begin(g_why), std::end(g_why), 0ull);
    g_prev_batches.swap(g_batches);
    g_prev_world.swap(world);
    g_prev_valid = ok;
    for (int k = 0; k < 3; ++k) prev_eye[k] = eye[k];
    g_batches.clear();
    g_places.clear();
    g_inside.clear();
    g_key = ~0ull;
}
}

// v0.10.8: a step's mark (on the drawing side, in order with the drawing): its moving things found, then all handed to frame
// generation
void interp_step(const float *data, int n) {
#ifdef PS2_GPU
    if (n < 16) return;
    static std::vector<float> objects;
    objects.clear();
    motion::on_mark(data, n, objects);
    gpu::interp_mark(data, n);
    gpu::interp_objects(objects.data(), static_cast<int>(objects.size()), motion::g_stats);
#else
    (void)data, (void)n;
#endif
}

// v0.10.40: the game's round shadow under the hero, left out while his own shadow is on (Settings > Picture > Hero's shadow): a
// recording, "shadows are duped". Each character's is 8 see-through triangles (a 2 x 2 grid; v0.10.42: drawn as fans, the middle
// vertex alpha 0x2C and the rim 0, prim 5: v0.10.40 looked at triangle lists only and caught none) of a 64 x 64 8-bit texture with a low
// vertex alpha (about 0x0C), blended over the floor (A0 B1 C0 D1); the hero's is the one whose triangles touch the point under his
// hips (system.cpp hero_shadow_feet). The guests keep theirs. PS2_SHADOW_BLOB=1 keeps the hero's too.
// v0.10.42: the title screen's list (reverse engineered: the overlay RD_TITLE draws each row as two strips over VIF1 DIRECT, 160 x 32
// at x 488 and y 264 + 22 per row: first a bar from the 4-bit sheet at block 0x3CB8 (palette 0x3D38; v 192 to 224, the white fill,
// its alpha 0x7F for the chosen row and 0 for the others), then the row's words, from that sheet or from 0x3D39 / 0x3DBA. The
// sheet 0x3CB8 also holds, unused by the US game, GAME, NAME EDIT, SAVE/LOAD, OPTION (v 96), EXIT (v 128), FROM THE BEGINNING,
// AFTER TYPE - A; 0x3D39 START GAME, LOAD GAME, COLLECTION, MEMORIES, GAME, FREE MODE, EPILOGUE; 0x3DBA NEW, CONTINUE, TUTORIAL,
// SETTINGS, INSTALL, EASY, NORMAL, HARD: docs/BETA_FINDINGS.md). Here: the whole list is drawn 24 pixels higher, clear of the
// RAW DANGER art under it (asked), and under OPTION a fifth row, EXIT, is drawn from the game's own words (OPTION's strips again,
// 22 pixels lower and 32 texels further down the sheet) with its own bar; host/window.cpp moves the cursor onto it and quits.
// g_state: 0 not the title's list, 1 the list with EXIT, 2 EXIT chosen (OPTION's bar is put out, EXIT's lit), 3 another list of the
// title (START GAME / EASY / NORMAL...): only higher.
namespace titlelist {
std::atomic<int> g_state{0};
constexpr int kLift = 24, kRow = 22;
// 0: not the list; 1 a bar of row 3 (OPTION); 2 OPTION's words; 3 another piece of the list
int classify(const State &s, std::uint64_t attr, int needed) {
    if (!(attr & 0x10u) || !(attr & 0x100u)) return 0;   // (textured, UV)
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const std::uint32_t tbp = static_cast<std::uint32_t>(c.tex0 & 0x3FFFu);
    const std::uint32_t psm = static_cast<std::uint32_t>((c.tex0 >> 20) & 0x3Fu);   // (4-bit sheets, 0x3DBA 8-bit)
    if ((psm != 0x14u && psm != 0x13u) || (tbp != 0x3CB8u && tbp != 0x3D39u && tbp != 0x3DBAu)) return 0;
    const float ofx = static_cast<float>(c.xyoffset & 0xFFFFu) / 16.0f, ofy = static_cast<float>((c.xyoffset >> 32) & 0xFFFFu) / 16.0f;
    float x0 = 1e9f, y0 = 1e9f, y1 = -1e9f, v0 = 1e9f, v1 = -1e9f;
    for (int i = 0; i < needed; ++i) {
        x0 = std::min(x0, static_cast<float>(s.queue[i].x) / 16.0f - ofx);
        const float y = static_cast<float>(s.queue[i].y) / 16.0f - ofy;
        y0 = std::min(y0, y), y1 = std::max(y1, y);
        const float v = static_cast<float>(s.queue[i].v) / 16.0f;
        v0 = std::min(v0, v), v1 = std::max(v1, v);
    }
    if (x0 < 470.0f || y0 < 240.0f || y1 > 380.0f) return 0;
    const bool row3 = y0 >= 264.0f + 3 * kRow - 2.0f && y0 <= 264.0f + 3 * kRow + 2.0f;
    if (row3 && tbp == 0x3CB8u && v0 >= 190.0f && v1 <= 226.0f) return 1;
    if (row3 && tbp == 0x3CB8u && v0 >= 94.0f && v1 <= 130.0f) return 2;
    return 3;
}
}  // namespace titlelist

namespace heroblob {
bool hide(const State &s, std::uint64_t attr) {
    static const bool keep = std::getenv("PS2_SHADOW_BLOB") != nullptr;
    if (keep) return false;
    const Context &c = s.ctx[(attr >> 9) & 1u];
    if (((c.tex0 >> 20) & 0x3Fu) != 0x13u || ((c.tex0 >> 26) & 0xFu) != 6u || ((c.tex0 >> 30) & 0xFu) != 6u) return false;
    if ((c.alpha & 0xFFu) != 0x44u) return false;
    for (int i = 0; i < 3; ++i) if (s.queue[i].a > 0x30u) return false;
    float fx = 0, fy = 0;
    if (!ps2::hero_shadow_feet(fx, fy)) return false;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < 3; ++i) {
        const float x = static_cast<float>(s.queue[i].x) / 16.0f, y = static_cast<float>(s.queue[i].y) / 16.0f;
        x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
    }
    const float dx = std::max({x0 - fx, 0.0f, fx - x1}), dy = std::max({y0 - fy, 0.0f, fy - y1});
    if (static const bool log = std::getenv("PS2_SHADOW_LOG") != nullptr; log && (ps2::frame_count() % 30) == 0)
        std::fprintf(stderr, "[shadow] a round shadow at %.0f..%.0f, %.0f..%.0f (alpha %u), the hips' point %.0f, %.0f\n", x0, x1, y0, y1, s.queue[0].a, fx, fy);
    return dx * dx + dy * dy < 20.0f * 20.0f && x1 - x0 < 260.0f && y1 - y0 < 200.0f;
}
// v0.10.42 (a recording: "hero shadow just only replace the original one with more accuracy to the model, this one made by the
// ground up should be deleted"): v0.10.38's shadow, a darkening in the picture's effects pass, is gone. The game's own round shadow
// of the hero is reshaped instead: at its first triangle each frame, a mesh in the hero's shape is drawn in its place with its own
// state (the same texture, its middle texel, the same blending, the same depth test), and the round one's triangles are left out.
// The shape is his limbs laid on the floor (system.cpp update_hero_shadow: two ends on the screen and a radius each) as a grid of
// 3-pixel cells whose corners carry the darkness in their alpha (the union of the limbs: each pixel darkened once, with a soft
// edge a cell wide); the depth is the round shadow's own plane (its triangle's three corners), so it lies on the floor as it did.
// Its darkness: the round shadow's middle vertex alpha (Settings > Picture > Hero's shadow: soft 1.5 times, strong 2.2 times).
// NOT FINISHED, so for tests only (PS2_SHADOW_RESHAPE=1): on the December 24 rain recording (6857) the draws this catches (texture
// 0x3753, 64 x 64, 8-bit, fans with the middle at alpha 0x2C and the rim 0, drawn again from 0x370F) are the floor's light patches,
// not the hero's shadow; the dark round shadow under him stayed with every texture of those draws left out (PS2_SKIP_TBP), and the
// fans over his feet textured from 0x34C0 (512 x 256, 32-bit: a picture the game draws itself) are the next lead (docs/GRAPHICS.md).
std::uint64_t g_done = ~0ull;
std::vector<float> g_caps;
bool reshape(State &s, int strength_setting) {
    const std::uint64_t frame = ps2::frame_count();
    if (g_done == frame) return true;   // (this frame's shape drawn: the round shadow's other triangles left out)
    // (the template must be a triangle with the fan's middle in it: its rim-only pieces are all alpha 0, invisible anyway)
    if (std::max({s.queue[0].a, s.queue[1].a, s.queue[2].a}) < 0x20u) return false;
    g_caps = ps2::hero_shadow_capsules();
    if (g_caps.size() < 8) return false;   // (no shape this frame: the round one stays)
    g_done = frame;
    float fx = 0, fy = 0;
    ps2::hero_shadow_feet(fx, fy);
    // the middle: the corner with the most alpha (the fan's middle, the texture's darkest), else the nearest to the point under his hips
    int mid = 0;
    float best = 1e30f;
    double X[3], Y[3], Z[3];
    for (int i = 0; i < 3; ++i) {
        X[i] = s.queue[i].x / 16.0, Y[i] = s.queue[i].y / 16.0, Z[i] = static_cast<double>(s.queue[i].z);
        // (the fan's middle has the most alpha, 0x2C, the rim 0: by that first, then the nearest)
        const float d = static_cast<float>((X[i] - fx) * (X[i] - fx) + (Y[i] - fy) * (Y[i] - fy)) - 1e6f * static_cast<float>(s.queue[i].a);
        if (d < best) best = d, mid = i;
    }
    // the floor's plane on the screen from the three corners (depth = a x + b y + c)
    double pa = 0.0, pb = 0.0, pc = Z[mid];
    {
        const double ux = X[1] - X[0], uy = Y[1] - Y[0], uz = Z[1] - Z[0], vx = X[2] - X[0], vy = Y[2] - Y[0], vz = Z[2] - Z[0];
        const double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        if (std::fabs(nz) > 1e-6) pa = -nx / nz, pb = -ny / nz, pc = Z[0] - pa * X[0] - pb * Y[0];
    }
    const Vertex tmpl = s.queue[mid];
    const float gain = strength_setting >= 2 ? 2.2f : 1.5f;
    const float top_alpha = std::min(127.0f, static_cast<float>(tmpl.a) * gain);
    static const bool log = std::getenv("PS2_SHADOW_LOG") != nullptr;
    // the cells: the limbs' box, 3 pixels a cell (a 200 x 150 pixel box at most: 66 x 50 cells)
    float bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f;
    for (std::size_t i = 0; i + 8 <= g_caps.size(); i += 8) {
        const float *c = g_caps.data() + i, r = c[4] * 1.2f + 3.0f;
        bx0 = std::min({bx0, c[0] - r, c[2] - r}), bx1 = std::max({bx1, c[0] + r, c[2] + r});
        by0 = std::min({by0, c[1] - r, c[3] - r}), by1 = std::max({by1, c[1] + r, c[3] + r});
    }
    const float cell = 3.0f;
    const int nx = std::clamp(static_cast<int>((bx1 - bx0) / cell) + 2, 1, 120), ny = std::clamp(static_cast<int>((by1 - by0) / cell) + 2, 1, 100);
    if (!(bx1 > bx0) || bx1 - bx0 > 600.0f || by1 - by0 > 500.0f) return false;
    std::vector<float> cover(static_cast<std::size_t>((nx + 1) * (ny + 1)), 0.0f);
    for (int gy = 0; gy <= ny; ++gy)
        for (int gx = 0; gx <= nx; ++gx) {
            const float px = bx0 + gx * cell, py = by0 + gy * cell;
            float most = 0.0f;
            for (std::size_t i = 0; i + 8 <= g_caps.size(); i += 8) {
                const float *c = g_caps.data() + i;
                const float abx = c[2] - c[0], aby = c[3] - c[1], l2 = abx * abx + aby * aby;
                const float t = l2 > 1e-4f ? std::clamp(((px - c[0]) * abx + (py - c[1]) * aby) / l2, 0.0f, 1.0f) : 0.0f;
                const float dx = px - (c[0] + abx * t), dy = py - (c[1] + aby * t), d = std::sqrt(dx * dx + dy * dy), r = std::max(c[4], 1.0f);
                // (inside to 0.9 of the radius full, gone a cell past it: a crisp edge, a little soft)
                const float e = std::clamp((r + cell * 0.5f - d) / (r * 0.1f + cell), 0.0f, 1.0f);
                most = std::max(most, e * e * (3.0f - 2.0f * e) * std::clamp(c[7], 0.0f, 1.0f));
            }
            cover[static_cast<std::size_t>(gy * (nx + 1) + gx)] = most;
        }
    // drawn with the round shadow's state; Gouraud on (the alphas blend across a cell), put back after
    const std::uint64_t prim_was = s.prim, prmode_was = s.prmode;
    s.prim |= 8u, s.prmode |= 8u;
    const auto corner = [&](int gx, int gy) {
        Vertex v = tmpl;
        const double px = bx0 + gx * cell, py = by0 + gy * cell;
        v.x = static_cast<std::uint32_t>(std::lround(px * 16.0)), v.y = static_cast<std::uint32_t>(std::lround(py * 16.0));
        v.z = static_cast<std::uint32_t>(std::clamp(pa * px + pb * py + pc, 0.0, 4294967295.0));
        v.a = static_cast<std::uint8_t>(std::lround(top_alpha * cover[static_cast<std::size_t>(gy * (nx + 1) + gx)]));
        return v;
    };
    int tris = 0;
    for (int gy = 0; gy < ny; ++gy)
        for (int gx = 0; gx < nx; ++gx) {
            const float c00 = cover[static_cast<std::size_t>(gy * (nx + 1) + gx)], c10 = cover[static_cast<std::size_t>(gy * (nx + 1) + gx + 1)];
            const float c01 = cover[static_cast<std::size_t>((gy + 1) * (nx + 1) + gx)], c11 = cover[static_cast<std::size_t>((gy + 1) * (nx + 1) + gx + 1)];
            if (c00 + c10 + c01 + c11 < 0.004f) continue;
            const Vertex a = corner(gx, gy), b = corner(gx + 1, gy), c = corner(gx, gy + 1), d = corner(gx + 1, gy + 1);
            const Vertex t1[3] = {a, b, c}, t2[3] = {b, d, c};
            for (const Vertex *t : {t1, t2}) {
                if (cpu_raster()) raster::draw(s, t, 3);
#ifdef PS2_GPU
                if (gpu_on()) gpu::draw(s, t, 3);
#endif
                ++tris;
            }
        }
    s.prim = prim_was, s.prmode = prmode_was;
    static int calls = 0;
    if (log && calls++ % 60 == 0)
        std::fprintf(stderr, "[shadow] frame %llu: the round shadow reshaped: middle alpha %u (drawn %.0f), uv %u,%u stq %.3f %.3f %.3f, depth plane %.2f %.2f, %zu limbs, %d triangles\n",
                     static_cast<unsigned long long>(frame), tmpl.a, top_alpha, tmpl.u >> 4, tmpl.v >> 4, tmpl.s, tmpl.t, tmpl.q, pa, pb, g_caps.size() / 8, tris);
    return true;
}
}  // namespace heroblob

[[gnu::always_inline]] static inline void kick(bool draw) {
    State &s = g_state;
    const std::uint32_t prim = static_cast<std::uint32_t>(s.prim) & 7u;
    const int needed = prim == 0 ? 1 : (prim == 1 || prim == 2 || prim == 6) ? 2 : prim == 7 ? 1 : 3;
    if (s.count < needed) return;
    if (draw && prim == 6 && g_watch_bars.load(std::memory_order_relaxed) && cinema_bar(s)) [[unlikely]]
        g_bars_ms.store(now_ms(), std::memory_order_relaxed);
    if (draw && prim == 6 && rdfilter::g_on && rdfilter::g_mode.load(std::memory_order_relaxed) >= 0) [[unlikely]] rdfilter::early_flat(s);
    if (draw && prim == 6) {
        const int opacity = g_bar_opacity.load(std::memory_order_relaxed);
        if (opacity < 100) {
            const int bar = cinema_bar(s);
            if (!bar && subtitle_shade(s)) {
                // the subtitles' dark halo, made for the black bar it sits on: over the picture it reads as a dark box, so it
                // fades with the bar (down to half, which keeps the letters readable over bright scenes)
                const int keep = 50 + 50 * opacity / 100;
                s.queue[0].a = static_cast<std::uint8_t>(s.queue[0].a * keep / 100);
                s.queue[1].a = static_cast<std::uint8_t>(s.queue[1].a * keep / 100);
            }
            if (bar && opacity == 0) draw = false;
            else if (bar == 1) s.queue[0].a = s.queue[1].a = static_cast<std::uint8_t>(0x80 * opacity / 100);
            else if (bar == 2 && opacity < 50) draw = false;
        }
    }
    std::uint32_t hud_z[3];
    bool hud_z_moved = false;
    if (draw && hudfade::known()) [[unlikely]] {
        // v0.10.29: the game drew a piece of its HUD (counted for the host: no HUD for a while while playing = a scene is playing)
        int hx0, hx1, hofx;
        std::uint64_t hattr;
        if (hudfade::is_hud(s, needed, hx0, hx1, hofx, hattr)) {
            hudfade::g_drawn.fetch_add(1, std::memory_order_relaxed);
            // v0.10.34: the compass is a small 3D model projected with the camera and depth-tested (GEQUAL) against the scene's
            // depth: with the wider up / down range (window.cpp, PS2_CAMERA_PITCH) the floor came nearer than parts of the dial,
            // which were cut away (a recording: half a dial, or the needle alone). Its pieces get their depth raised above anything
            // the scene can hold (their order among themselves kept), put back after the draw. PS2_HUD_DEPTH=0: as drawn.
            static const bool raise = [] { const char *e = std::getenv("PS2_HUD_DEPTH"); return !(e && *e == '0'); }();
            const Context &c = s.ctx[(hattr >> 9) & 1u];
            const std::uint32_t ztst = static_cast<std::uint32_t>((c.test >> 17) & 3u);
            if (raise && hx0 > 460 && (c.test & 0x10000u) && ztst >= 2u) {
                bool ok = true;
                for (int i = 0; i < needed; ++i) ok = ok && s.queue[i].z < 0x80000000u;
                if (ok) {
                    for (int i = 0; i < needed; ++i) hud_z[i] = s.queue[i].z, s.queue[i].z += 0x80000000u;
                    hud_z_moved = true;
                }
            }
        }
    }
    if (draw && hudfade::active()) [[unlikely]] draw = hudfade::step(s, needed);
    std::uint32_t hud_x[3];
    const bool hud_moved = draw && hudaspect::on() && hudaspect::step(s, needed, hud_x);   // v0.10.29: the HUD's shape in widescreen
    if (draw && sjis::g_tbp) [[unlikely]] {
        std::uint64_t attr = s.prim;
        if (!(s.prmodecont & 1u)) attr = (s.prim & 7u) | (s.prmode & ~7ull);
        draw = sjis::step(s, attr);
    }
    if (draw && rdfilter::g_on && rdfilter::g_mode.load(std::memory_order_relaxed) >= 0) [[unlikely]] {
        std::uint64_t attr = s.prim;
        if (!(s.prmodecont & 1u)) attr = (s.prim & 7u) | (s.prmode & ~7ull);
        draw = rdfilter::step(s, attr);
    }
    if (draw && handlamp::g_n) [[unlikely]] {   // v0.10.63
        std::uint64_t attr = s.prim;
        if (!(s.prmodecont & 1u)) attr = (s.prim & 7u) | (s.prmode & ~7ull);
        draw = handlamp::step(s, attr);
    }
    if (draw && (ui::g_on.load(std::memory_order_relaxed) || ui::g_for_frames.load(std::memory_order_relaxed))) [[unlikely]] ui::add(s, needed);
#ifdef PS2_GPU
    // (PS2_PROBE_XY=x,y in the GS's own pixels, with the offset: every draw over that point is logged, each 30th frame; docs/DEBUG.md)
    if (static const std::pair<float, float> probe = [] {
            const char *e = std::getenv("PS2_PROBE_XY");
            return e && std::strchr(e, ',') ? std::pair<float, float>{std::strtof(e, nullptr), std::strtof(std::strchr(e, ',') + 1, nullptr)} : std::pair<float, float>{-1.0f, -1.0f};
        }(); probe.first >= 0.0f && draw && needed >= 2 && ps2::frame_count() % 30 == 0) [[unlikely]] {
        const std::uint64_t attr = (s.prmodecont & 1u) ? s.prim : ((s.prim & 7u) | (s.prmode & ~7ull));
        const Context &c = s.ctx[(attr >> 9) & 1u];
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (int i = 0; i < needed; ++i)
            x0 = std::min(x0, s.queue[i].x / 16.0f), x1 = std::max(x1, s.queue[i].x / 16.0f), y0 = std::min(y0, s.queue[i].y / 16.0f), y1 = std::max(y1, s.queue[i].y / 16.0f);
        static const float reach = std::getenv("PS2_PROBE_REACH") ? std::strtof(std::getenv("PS2_PROBE_REACH"), nullptr) : 0.0f;   // (and a box that far round it, small draws only)
        if (reach > 0.0f ? (x1 >= probe.first - reach && x0 <= probe.first + reach && y1 >= probe.second - reach && y0 <= probe.second + reach && x1 - x0 < 4 * reach && y1 - y0 < 4 * reach)
                         : (probe.first >= x0 && probe.first <= x1 && probe.second >= y0 && probe.second <= y1))
            std::fprintf(stderr, "[probe] f%llu prim %u attr %llX tbp %llX psm %02X %ux%u alpha %02llX test %llX frame %llX box %.0f..%.0f %.0f..%.0f a %u %u %u\n", static_cast<unsigned long long>(ps2::frame_count()), prim,
                         static_cast<unsigned long long>(attr), static_cast<unsigned long long>(c.tex0 & 0x3FFFu), static_cast<unsigned>((c.tex0 >> 20) & 0x3Fu), 1u << ((c.tex0 >> 26) & 0xFu), 1u << ((c.tex0 >> 30) & 0xFu),
                         static_cast<unsigned long long>(c.alpha & 0xFFu), static_cast<unsigned long long>(c.test), static_cast<unsigned long long>(c.frame & 0x1FFu), x0, x1, y0, y1, s.queue[0].a, s.queue[1].a, needed > 2 ? s.queue[2].a : 0u);
    }
    // (PS2_RT_LOG=1: each 120th frame (=N: each Nth), the pictures drawn into, with the textures drawn from: what the game renders off screen)
    if (static const std::uint64_t rt_log = std::getenv("PS2_RT_LOG") ? std::max(1L, std::atol(std::getenv("PS2_RT_LOG")) > 1 ? std::atol(std::getenv("PS2_RT_LOG")) : 120L) : 0;
        rt_log && draw && needed >= 1) [[unlikely]] {
        static std::map<std::uint64_t, std::array<std::uint32_t, 4>> census;   // key: fbp, fbw, psm, tbp; value: draws, prims, box
        static std::uint64_t census_frame = 0;
        const std::uint64_t f = ps2::frame_count();
        if (f % rt_log == 0) {
            if (census_frame != f && !census.empty()) census.clear();
            census_frame = f;
            const std::uint64_t attr = (s.prmodecont & 1u) ? s.prim : ((s.prim & 7u) | (s.prmode & ~7ull));
            const Context &c = s.ctx[(attr >> 9) & 1u];
            const std::uint64_t key = ((c.frame & 0x1FFu) << 40) | (((c.frame >> 16) & 0x3Fu) << 32) | (((c.frame >> 24) & 0x3Fu) << 24) |
                                      ((attr & 0x10u) ? (c.tex0 & 0x3FFFu) : 0x3FFFu) | ((attr & 7u) << 16);
            auto &v = census[key];
            ++v[0], v[1] += static_cast<std::uint32_t>(needed);
            const std::uint32_t sc = static_cast<std::uint32_t>(((c.scissor >> 16) & 0x7FFu) | (((c.scissor >> 48) & 0x7FFu) << 16));
            v[2] = sc;
            v[3] = static_cast<std::uint32_t>(c.tex0 >> 26 & 0xFFu);
        } else if (census_frame && f == census_frame + 1) {
            for (const auto &[k, v] : census)
                std::fprintf(stderr, "[rt] f%llu fbp %03llX fbw %llu psm %02llX prim %llu tbp %04llX tex %ux%u: %u draws, scissor to %u,%u\n",
                             static_cast<unsigned long long>(census_frame), k >> 40, (k >> 32) & 0x3F, (k >> 24) & 0x3F, (k >> 16) & 7, k & 0x3FFF,
                             1u << (v[3] & 0xF), 1u << ((v[3] >> 4) & 0xF), v[0], v[2] & 0xFFFF, v[2] >> 16);
            census.clear();
            census_frame = 0;
        }
    }
    // (PS2_SKIP_TBP=hex[,hex...]: draws textured from those blocks left out, to find what a texture is; docs/DEBUG.md)
    if (static const std::vector<long> skip = [] {
            std::vector<long> v;
            if (const char *e = std::getenv("PS2_SKIP_TBP"))
                for (const char *c = e; *c;) { char *end = nullptr; v.push_back(std::strtol(c, &end, 16)); if (end == c) break; c = *end ? end + 1 : end; }
            return v;
        }(); !skip.empty() && draw) [[unlikely]] {
        const std::uint64_t attr = (s.prmodecont & 1u) ? s.prim : ((s.prim & 7u) | (s.prmode & ~7ull));
        if ((attr & 0x10u) && std::find(skip.begin(), skip.end(), static_cast<long>(s.ctx[(attr >> 9) & 1u].tex0 & 0x3FFFu)) != skip.end()) draw = false;
    }
    static const bool reshape_on = std::getenv("PS2_SHADOW_RESHAPE") != nullptr;   // (v0.10.42: tests only, heroblob below)
    if (reshape_on && draw && prim >= 3 && prim <= 5) [[unlikely]] {
        const std::uint64_t attr = (s.prmodecont & 1u) ? s.prim : ((s.prim & 7u) | (s.prmode & ~7ull));
        if ((attr & 0x50u) == 0x50u && heroblob::hide(s, attr) && heroblob::reshape(s, 1))
            draw = false;   // (TME and ABE: the round shadow left out, its shape drawn once in its place)
    }
#endif
    // v0.10.42: the title screen's list higher, with its fifth row EXIT (titlelist above)
    std::uint32_t title_y[3];
    std::uint8_t title_a[3];
    bool title_moved = false;
    Vertex title_extra[3];
    bool title_extra_on = false;
    if (draw && needed == 3 && titlelist::g_state.load(std::memory_order_relaxed) > 0) [[unlikely]] {
        const std::uint64_t attr = (s.prmodecont & 1u) ? s.prim : ((s.prim & 7u) | (s.prmode & ~7ull));
        const int kind = titlelist::classify(s, attr, needed);
        if (kind) {
            const int st = titlelist::g_state.load(std::memory_order_relaxed);
            const bool chosen = st == 2;
            if ((kind == 1 || kind == 2) && st <= 2) {   // the copy for EXIT: a row lower, the words 32 texels further down the sheet
                for (int i = 0; i < 3; ++i) {
                    title_extra[i] = s.queue[i];
                    title_extra[i].y -= static_cast<std::uint32_t>((titlelist::kLift - titlelist::kRow) * 16);
                    if (kind == 2) title_extra[i].v += 32u * 16u;
                    // (v0.10.44, a recording: "exit button on main menu does not have the animation of the rest": the chosen bar's
                    // alpha breathes; while EXIT is chosen the game's cursor stays on OPTION, so OPTION's bar carries that breathing
                    // alpha: EXIT's bar takes it, as it comes, instead of a fixed 0x7F)
                    else title_extra[i].a = chosen ? s.queue[i].a : 0u;
                }
                title_extra_on = true;
            }
            for (int i = 0; i < 3; ++i) {
                title_y[i] = s.queue[i].y, title_a[i] = s.queue[i].a;
                s.queue[i].y -= static_cast<std::uint32_t>(titlelist::kLift * 16);
                if (kind == 1 && chosen) s.queue[i].a = 0;   // (OPTION's bar out while EXIT is chosen; put back below)
            }
            title_moved = true;
        }
    }
    if (draw) {
        if (!trace::any() || trace::draw(s, needed)) {
            if (cpu_raster()) raster::draw(s, s.queue, needed);
#ifdef PS2_GPU
            if (gpu_on()) gpu::draw(s, s.queue, needed);
#endif
            if (title_extra_on) {
                if (cpu_raster()) raster::draw(s, title_extra, needed);
#ifdef PS2_GPU
                if (gpu_on()) gpu::draw(s, title_extra, needed);
#endif
            }
        }
        ++g_primitives;
    }
    if (title_moved) [[unlikely]]
        for (int i = 0; i < 3; ++i) s.queue[i].y = title_y[i], s.queue[i].a = title_a[i];
    if (hud_moved) [[unlikely]]
        for (int i = 0; i < needed; ++i) s.queue[i].x = hud_x[i];
    if (hud_z_moved) [[unlikely]]
        for (int i = 0; i < needed; ++i) s.queue[i].z = hud_z[i];
    switch (prim) {
    case 2:
        s.queue[0] = s.queue[1];
        s.count = 1;
        break;
    case 4:
        s.queue[0] = s.queue[1];
        s.queue[1] = s.queue[2];
        s.count = 2;
        break;
    case 5:
        s.queue[1] = s.queue[2];
        s.count = 2;
        break;
    default:
        s.count = 0;
        break;
    }
}

[[gnu::always_inline]] static inline void vertex(std::uint32_t x, std::uint32_t y, std::uint32_t z, std::uint8_t f, bool draw) {
    State &s = g_state;
    if (s.count >= 3) s.count = 2;
    Vertex &v = s.queue[s.count++];
    v.x = x;
    v.y = y;
    v.z = z;
    v.f = g_fog_lut[f];
    v.r = static_cast<std::uint8_t>(s.rgbaq);
    v.g = static_cast<std::uint8_t>(s.rgbaq >> 8);
    v.b = static_cast<std::uint8_t>(s.rgbaq >> 16);
    v.a = static_cast<std::uint8_t>(s.rgbaq >> 24);
    std::uint32_t qbits = static_cast<std::uint32_t>(s.rgbaq >> 32), sbits = static_cast<std::uint32_t>(s.st), tbits = static_cast<std::uint32_t>(s.st >> 32);
    std::memcpy(&v.q, &qbits, 4);
    std::memcpy(&v.s, &sbits, 4);
    std::memcpy(&v.t, &tbits, 4);
    v.u = static_cast<std::uint32_t>(s.uv) & 0x3FFFu;
    v.v = static_cast<std::uint32_t>(s.uv >> 16) & 0x3FFFu;
    if (ui::g_for_frames.load(std::memory_order_relaxed)
#ifdef PS2_GPU
        && !gpu::frame_generation_rests()
#endif
    ) [[unlikely]] motion::note(s, v);   // v0.10.8: frame generation's moving things
    kick(draw);
}

// PS2_TRACE_GSSEQ=<n>: the register writes from the n-th on. Read on first use, so switches.txt can set it.
static const char *gsseq() {
    static const char *const value = std::getenv("PS2_TRACE_GSSEQ");
    return value;
}

void write(std::uint32_t reg, std::uint64_t value) {
    State &s = g_state;
    ++g_writes[reg & 127u];
    constexpr std::uint64_t kVertexRegs = (1ull << 0x01) | (1ull << 0x02) | (1ull << 0x03) | (1ull << 0x04) | (1ull << 0x05) | (1ull << 0x0A) | (1ull << 0x0C) | (1ull << 0x0D);
    if (reg >= 64 || !((kVertexRegs >> reg) & 1u)) ++g_setup_generation;
    if (gsseq() && !snapshot::speculating()) [[unlikely]] {
        static std::uint64_t n = 0, start = std::strtoull(gsseq(), nullptr, 10);
        if (++n >= start && n < start + 100000) std::fprintf(stderr, "[gs] w %02X %016llX\n", reg, static_cast<unsigned long long>(value));
    }
    // With one thread the GIF does not scan its packets (gif.cpp, out()): the emulation thread's copy of the transfer registers
    // (download_left, the VIF1 FIFO count) is kept here, since this is the emulation thread then
    if (reg >= 0x50 && reg <= 0x53 && !queue::active()) note_transfer(reg, value);
    switch (reg) {
    case 0x00:
        s.prim = value;
        s.count = 0;
        break;
    case 0x01: s.rgbaq = value; break;
    case 0x02: s.st = value; break;
    case 0x03: s.uv = value; break;
    case 0x04: vertex(static_cast<std::uint32_t>(value) & 0xFFFFu, static_cast<std::uint32_t>(value >> 16) & 0xFFFFu,
                      static_cast<std::uint32_t>(value >> 32) & 0xFFFFFFu, static_cast<std::uint8_t>(value >> 56), true); break;
    case 0x05: vertex(static_cast<std::uint32_t>(value) & 0xFFFFu, static_cast<std::uint32_t>(value >> 16) & 0xFFFFu,
                      static_cast<std::uint32_t>(value >> 32), static_cast<std::uint8_t>(s.fog >> 56), true); break;
    case 0x06: case 0x07:
        s.ctx[reg - 6].tex0 = value;
        load_clut(value);
        break;
    case 0x08: case 0x09: s.ctx[reg - 8].clamp = value; break;
    case 0x0A: s.fog = value; break;
    case 0x0C: vertex(static_cast<std::uint32_t>(value) & 0xFFFFu, static_cast<std::uint32_t>(value >> 16) & 0xFFFFu,
                      static_cast<std::uint32_t>(value >> 32) & 0xFFFFFFu, static_cast<std::uint8_t>(value >> 56), false); break;
    case 0x0D: vertex(static_cast<std::uint32_t>(value) & 0xFFFFu, static_cast<std::uint32_t>(value >> 16) & 0xFFFFu,
                      static_cast<std::uint32_t>(value >> 32), static_cast<std::uint8_t>(s.fog >> 56), false); break;
    case 0x14: case 0x15: s.ctx[reg - 0x14].tex1 = value; break;
    case 0x16: case 0x17: {
        Context &c = s.ctx[reg - 0x16];
        const std::uint64_t mask = 0xFFFFFFE0'03F00000ull;
        c.tex0 = (c.tex0 & ~mask) | (value & mask);
        load_clut(c.tex0);
        break;
    }
    case 0x18: case 0x19:
        s.ctx[reg - 0x18].xyoffset = value;
        if (trace::any()) [[unlikely]] trace::offset_set(static_cast<int>(reg - 0x18), value);
        break;
    case 0x1A: s.prmodecont = value; break;
    case 0x1B: s.prmode = value; break;
    case 0x1C: s.texclut = value; break;
    case 0x22: s.scanmsk = value; break;
    case 0x34: case 0x35: s.ctx[reg - 0x34].miptbp1 = value; break;
    case 0x36: case 0x37: s.ctx[reg - 0x36].miptbp2 = value; break;
    case 0x3B: s.texa = value; break;
    case 0x3D: s.fogcol = value; break;
    case 0x3F:
#ifdef PS2_GPU
        if (gpu_on()) gpu::texflush();
#endif
        break;
    case 0x40: case 0x41: s.ctx[reg - 0x40].scissor = value; break;
    case 0x42: case 0x43: s.ctx[reg - 0x42].alpha = value; break;
    case 0x44: s.dimx = value; break;
    case 0x45: s.dthe = value; break;
    case 0x46: s.colclamp = value; break;
    case 0x47: case 0x48: s.ctx[reg - 0x47].test = value; break;
    case 0x49: s.pabe = value; break;
    case 0x4A: case 0x4B: s.ctx[reg - 0x4A].fba = value; break;
    case 0x4C: case 0x4D:
        s.ctx[reg - 0x4C].frame = value;
        // one thread: PATH2 and PATH3 reach the GS here, unread by gif.cpp's scan (as SIGNAL below); PATH1's FRAME is the scan's then
        if (!queue::active() && !g_path1_drawing) frame_set(trace::g_path, value);
        break;
    case 0x4E: case 0x4F: s.ctx[reg - 0x4E].zbuf = value; break;
    case 0x50: s.bitbltbuf = value; break;
    case 0x51: s.trxpos = value; break;
    case 0x52: s.trxreg = value; break;
    case 0x53:
        if (trace_display()) {
            std::fprintf(stderr, "[gs] trx dir %llu buf 0x%016llX pos 0x%016llX reg 0x%016llX\n", static_cast<unsigned long long>(value & 3u),
                         static_cast<unsigned long long>(s.bitbltbuf), static_cast<unsigned long long>(s.trxpos), static_cast<unsigned long long>(s.trxreg));
        }
        trace::transfer(s, value);
        if (rdfilter::g_on) rdfilter::finish();   // a transfer in the middle of the walk: the pass runs before it
        s.trxdir = value;
        g_transfer = Transfer{};
        g_carried = 0;
        if ((value & 3u) == 0) keep::begin(s);   // rawdanger-recomp (v0.10.29)
        else keep::g_active = false;
#ifdef PS2_GPU
        if (gpu_on()) {
            if ((value & 3u) == 0) gpu::image_begin(s);
            else if ((value & 3u) == 2) gpu::local_copy(s);
            else if ((value & 3u) == 1 && !cpu_raster()) download_source(s);
        }
#endif
        if ((value & 3u) == 0) g_transfer.active = true;
        else if ((value & 3u) == 2) { if (cpu_raster()) local_copy(); }
        else if ((value & 3u) == 1) g_transfer.active = true;
        break;
    case 0x54:
        feed_image(reinterpret_cast<const std::uint8_t *>(&value), 8);
        break;
    case 0x60: case 0x61: case 0x62:
        if (!queue::active() && !g_path1_drawing) signal(reg, value);
        break;
    case 0x7E: {   // rawdanger-recomp v0.10.48: the engine's own register (vu_micro.cpp meshshadow): 1 the characters' shadows' state, 0 back
        static Context saved[2];
        static std::uint64_t saved_prmodecont = 0, saved_pabe = 0;
        static bool held = false;
        if (value == 1 && !held) {
            held = true;
            saved[0] = s.ctx[0], saved[1] = s.ctx[1], saved_prmodecont = s.prmodecont, saved_pabe = s.pabe;
            s.pabe = 0;   // (blended whatever the source alpha: the game leaves pixel alpha blending on, which would draw the shadow black)
            if (static int told = 0; told < 2 && std::getenv("PS2_MESH_SHADOW_LOG")) {
                ++told;
                std::fprintf(stderr, "[shadow] gs: zbuf %016llX test %016llX frame %016llX alpha %016llX\n", (unsigned long long)s.ctx[0].zbuf,
                             (unsigned long long)s.ctx[0].test, (unsigned long long)s.ctx[0].frame, (unsigned long long)s.ctx[0].alpha);
            }
            Context &c = s.ctx[0];
            c.alpha = 0x46u;                                   // (0 - floor) x alpha + floor: the floor times 1 - alpha
            // the depth only tested (where the floor is, or nearer), not written; the strips carry only the triangles facing the light
            // (vu_micro.cpp), so each pixel is darkened about once
            c.test = (1u << 16) | (2u << 17);
            c.zbuf |= (1ull << 32);
            c.fba = 0;
            if (static const char *v = std::getenv("PS2_MESH_SHADOW_DATE"); v && *v == '1') c.test |= (1u << 14), c.fba = 1;   // (tests: once a pixel by the picture's alpha)
            if (static const char *v = std::getenv("PS2_MESH_SHADOW_TEST"); v && *v == '1') c.test = (1u << 16) | (1u << 17);   // (tests: always)
            if (static const char *v = std::getenv("PS2_MESH_SHADOW_TEST"); v && *v == '2') c.test = (1u << 16) | (3u << 17), c.zbuf &= ~(1ull << 32);   // (tests: depth only)
            s.prmodecont = 1;
        } else if (value == 0 && held) {
            held = false;
            s.ctx[0] = saved[0], s.ctx[1] = saved[1], s.prmodecont = saved_prmodecont, s.pabe = saved_pabe;
        }
        break;
    }
    default:
        break;
    }
}

// A game that counts FINISH events (Metal Gear Solid 3) would lose those that land while CSR.FINISH is still set from the one
// before: they merge into one. So a FINISH that arrives with the bit set waits and is raised, one by one, as the game clears the
// bit (follows upstream 75ccb0b, where the FINISH is raised at the write itself).
static bool trace_finish() {
    static const bool on = !ps2::os::env("PS2_TRACE_FINISH").empty();   // debugging: one line for every FINISH event and every write to CSR
    return on && !snapshot::speculating();
}

void raise_finish() {
    if (trace_finish()) std::fprintf(stderr, "[gs] FINISH event f%llu csr %llX imr %llX pending %u\n", static_cast<unsigned long long>(frame_count()),
                                     static_cast<unsigned long long>(g_csr), static_cast<unsigned long long>(g_imr), g_finish_pending);
    if (g_csr & 2u) ++g_finish_pending;
    else raise(2);
    if (g_finish_queued) {
        --g_finish_queued;
        schedule(hw::kEventGsFinish, now() + kFinishDelay, raise_finish);
    }
}

void path1_drawing(bool on) { g_path1_drawing = on; }

bool path1_may_interrupt() { return (g_imr & 0x300u) != 0x300u; }

void signal(std::uint32_t reg, std::uint64_t value) {
    const std::uint32_t mask = static_cast<std::uint32_t>(value >> 32), id = static_cast<std::uint32_t>(value);
    switch (reg) {
    case 0x60:
        g_siglblid = (g_siglblid & ~static_cast<std::uint64_t>(mask)) | (id & mask);
        raise(1);
        break;
    case 0x61:
        if (!snapshot::speculating()) queue::note_finish();   // PS2_WAIT_STATS only
        // The GS only gets to FINISH after it has drawn what came before, so it must not be visible the
        // moment the DMA starts: ps2sdk's graph_wait_vsync writes CSR back right after starting the DMA,
        // and a FINISH that is already set would be wiped before draw_wait_finish ever sees it.
        // The scheduler keeps one event per id, so a second FINISH written before the first has fired would replace it and one event
        // would be lost; a game that counts them (Metal Gear Solid 3 sends three in a row and waits for all three) then waits for ever.
        // The later ones wait in g_finish_queued and follow one kFinishDelay apart.
        if (scheduled_at(hw::kEventGsFinish) != UINT64_MAX) {
            ++g_finish_queued;
            if (trace_finish()) std::fprintf(stderr, "[gs] FINISH write f%llu queued behind an earlier one (%u waiting)\n",
                                             static_cast<unsigned long long>(frame_count()), g_finish_queued);
        } else schedule(hw::kEventGsFinish, now() + kFinishDelay, raise_finish);
        break;
    case 0x62: {
        const std::uint64_t label = (g_siglblid >> 32 & ~static_cast<std::uint64_t>(mask)) | (id & mask);
        g_siglblid = (g_siglblid & 0xFFFFFFFFull) | (label << 32);
        break;
    }
    default: break;
    }
}

void frame_set(int path, std::uint64_t value) {
    if (!pace::into_shown(value, g_pmode, g_dispfb[0], g_dispfb[1])) return;
    if (trace_display())
        std::fprintf(stderr, "[gs] frame 0x%llX into the shown buffer (path %d) f%llu\n", static_cast<unsigned long long>(value), path,
                     static_cast<unsigned long long>(frame_count()));
    kernel::pace_copy();  // the end-of-run count; the hold of a game with 'pace = 30 copy'
}

static void write_packed_generic(std::uint32_t reg, const Reg128 &q);

// The register writes of the PACKED mode that make up almost every shape (colour, texture coordinates, vertices) go straight to the code that
// stores them; write() would unpack the vertex words into one 64-bit value just for vertex() to take them apart again. It counts the register
// in g_writes (statistics) and does not change g_setup_generation for these registers, as write() does. The rest, and everything while
// PS2_TRACE_GSSEQ prints the writes, goes the old way.
[[gnu::always_inline]] static inline void packed_one(std::uint32_t reg, const Reg128 &q) {
    State &s = g_state;
    switch (reg) {
    case 0x1: {
        std::uint32_t qbits;
        std::memcpy(&qbits, &s.q, 4);
        s.rgbaq = (q.w[0] & 0xFFu) | ((q.w[1] & 0xFFu) << 8) | ((q.w[2] & 0xFFu) << 16) | ((q.w[3] & 0xFFu) << 24) |
                  (static_cast<std::uint64_t>(qbits) << 32);
        break;
    }
    case 0x2:
        s.st = q.d[0];
        std::memcpy(&s.q, &q.w[2], 4);
        break;
    case 0x3: s.uv = (q.w[0] & 0x3FFFu) | ((q.w[1] & 0x3FFFu) << 16); break;
    case 0x4: {
        const bool adc = (q.d[1] >> 47) & 1u;
        ++g_writes[adc ? 0x0C : 0x04];
        vertex(q.w[0] & 0xFFFFu, q.w[1] & 0xFFFFu, (q.w[2] >> 4) & 0xFFFFFFu, static_cast<std::uint8_t>((q.w[3] >> 4) & 0xFFu), !adc);
        break;
    }
    case 0x5: {
        const bool adc = (q.d[1] >> 47) & 1u;
        ++g_writes[adc ? 0x0D : 0x05];
        vertex(q.w[0] & 0xFFFFu, q.w[1] & 0xFFFFu, q.w[2], static_cast<std::uint8_t>(s.fog >> 56), !adc);
        break;
    }
    default: write_packed_generic(reg, q); break;
    }
}

void write_packed(std::uint32_t reg, const Reg128 &q) {
    if (gsseq()) [[unlikely]] {
        write_packed_generic(reg, q);
        return;
    }
    packed_one(reg, q);
}

// Fast path for the dominant 3-register PACKED vertex triplet (ST, RGBAQ, XYZF2/XYZ2 -> regs 0x412 / 0x512).
// Keeps g_state (st, q, rgbaq, queue, count), g_writes, and g_primitives bit-identical to running packed_one() on
// each qword, while eliminating per-qword register decode, switch dispatch, wrap checks, rgbaq/st pack-then-unpack,
// per-vertex 80-byte triangle-strip queue shifts, and 4x8-bit -> 32-bit store-forwarding stalls on Vertex::r..a.
#ifdef PS2_GPU
// v0.10.68: a run of a strip that is part of the game's 2D (the upper half of its compass): its boxes too, which the quick path never gave
[[gnu::noinline]] static void ui_strip(State &s, const Vertex *strip, std::uint64_t mask) {
    Vertex was[3];
    std::memcpy(was, s.queue, sizeof was);
    for (int i = 0; mask; ++i, mask >>= 1)
        if (mask & 1u) {
            std::memcpy(s.queue, strip + i, sizeof was);
            ui::add(s, 3);
        }
    std::memcpy(s.queue, was, sizeof was);
}
[[gnu::always_inline]] static inline bool ui_strip_wanted() {
    return ui::g_2d_next && (ui::g_on.load(std::memory_order_relaxed) || ui::g_for_frames.load(std::memory_order_relaxed));
}
#endif
template <bool Xyzf>
[[gnu::always_inline]] static inline std::uint32_t packed_run_st_rgbaq_xyz(const std::uint8_t *data, std::uint32_t count) {
    State &s = g_state;
    const std::uint32_t triplets = count / 3u;
    const std::uint8_t *p = data;
    const std::uint32_t prim = static_cast<std::uint32_t>(s.prim) & 7u;
    const std::uint32_t uv_u = static_cast<std::uint32_t>(s.uv) & 0x3FFFu;
    const std::uint32_t uv_v = static_cast<std::uint32_t>(s.uv >> 16) & 0x3FFFu;
    const std::uint8_t fixed_fog = static_cast<std::uint8_t>(s.fog >> 56);
#ifdef PS2_GPU
    // Fast triangle-strip path (prim == 4, GPU active, no CPU raster or draw trace):
    // Accumulate up to 64 vertices into a sliding stack buffer with a draw bitmask and submit the entire chunk
    // in one gpu::draw_strip() call instead of shifting 80 bytes of s.queue[0..1] and crossing into gpu::draw()
    // on every single vertex.
    if (prim == 4u && gpu_on() && !cpu_raster() && !trace::any()) [[likely]] {
        static_assert(offsetof(Vertex, g) == offsetof(Vertex, r) + 1 && offsetof(Vertex, b) == offsetof(Vertex, r) + 2 &&
                      offsetof(Vertex, a) == offsetof(Vertex, r) + 3);
        constexpr std::uint32_t kChunk = 64u;
        Vertex strip[kChunk + 2u];
        std::uint32_t n = static_cast<std::uint32_t>(std::min(s.count, 2));
        for (std::uint32_t i = 0; i < n; ++i) strip[i] = s.queue[i];
        std::uint64_t draw_mask = 0;
        std::uint64_t w_draw = 0, w_adc = 0, prims_drawn = 0;
        std::uint64_t last_st = 0;
        std::uint32_t last_qbits = 0, last_rgba = 0;
        for (std::uint32_t t = 0; t < triplets; ++t, p += 48) {
            if (t + 4u < triplets) __builtin_prefetch(p + 192, 0, 1);
            if (n == kChunk + 2u) [[unlikely]] {
                if (draw_mask && ui_strip_wanted()) [[unlikely]] ui_strip(s, strip, draw_mask);
                if (draw_mask) gpu::draw_strip(s, strip, static_cast<int>(n), draw_mask);
                draw_mask = 0;
                strip[0] = strip[kChunk];
                strip[1] = strip[kChunk + 1u];
                n = 2u;
            }
            Reg128 q0, q1, q2;
            std::memcpy(&q0, p, 16);
            std::memcpy(&q1, p + 16, 16);
            std::memcpy(&q2, p + 32, 16);
            last_st = q0.d[0];
            last_qbits = q0.w[2];
            last_rgba = (q1.w[0] & 0xFFu) | ((q1.w[1] & 0xFFu) << 8) | ((q1.w[2] & 0xFFu) << 16) | ((q1.w[3] & 0xFFu) << 24);
            const bool adc = (q2.d[1] >> 47) & 1u;
            if (adc) ++w_adc; else ++w_draw;
            Vertex &v = strip[n++];
            v.x = q2.w[0] & 0xFFFFu;
            v.y = q2.w[1] & 0xFFFFu;
            v.z = Xyzf ? ((q2.w[2] >> 4) & 0xFFFFFFu) : q2.w[2];
            v.f = g_fog_lut[Xyzf ? static_cast<std::uint8_t>((q2.w[3] >> 4) & 0xFFu) : fixed_fog];   // (rawdanger-recomp v0.10.29: the distance fog setting)
            std::memcpy(&v.r, &last_rgba, 4);
            const std::uint32_t sbits = static_cast<std::uint32_t>(last_st), tbits = static_cast<std::uint32_t>(last_st >> 32);
            std::memcpy(&v.q, &last_qbits, 4);
            std::memcpy(&v.s, &sbits, 4);
            std::memcpy(&v.t, &tbits, 4);
            v.u = uv_u;
            v.v = uv_v;
            if (n >= 3u && !adc) {
                draw_mask |= 1ull << (n - 3u);
                ++prims_drawn;
            }
        }
        if (draw_mask && ui_strip_wanted()) [[unlikely]] ui_strip(s, strip, draw_mask);
                if (draw_mask) gpu::draw_strip(s, strip, static_cast<int>(n), draw_mask);
        s.st = last_st;
        std::memcpy(&s.q, &last_qbits, 4);
        s.rgbaq = static_cast<std::uint64_t>(last_rgba) | (static_cast<std::uint64_t>(last_qbits) << 32);
        g_writes[Xyzf ? 0x04 : 0x05] += w_draw;
        g_writes[Xyzf ? 0x0C : 0x0D] += w_adc;
        g_primitives += prims_drawn;
        // only the fields: the padding behind `f` is whatever was on the stack here, and a save state holds the queue byte for byte
        const auto keep = [&s](int slot, const Vertex &from) { std::memcpy(&s.queue[slot], &from, offsetof(Vertex, f) + sizeof from.f); };
        if (n >= 2u) {
            keep(0, strip[n - 2u]);
            keep(1, strip[n - 1u]);
            if (n >= 3u) keep(2, strip[n - 1u]);  // keep dead slot bit-identical for save-state SHA-256
            s.count = 2;
        } else {
            for (std::uint32_t i = 0; i < n; ++i) keep(static_cast<int>(i), strip[i]);
            s.count = static_cast<int>(n);
        }
        return triplets * 3u;
    }
#endif
    for (std::uint32_t t = 0; t < triplets; ++t, p += 48) {
        if (t + 4u < triplets) __builtin_prefetch(p + 192, 0, 1);
        Reg128 q0, q1, q2;
        std::memcpy(&q0, p, 16);
        std::memcpy(&q1, p + 16, 16);
        std::memcpy(&q2, p + 32, 16);
        // 0x2: ST + Q
        const std::uint64_t st = q0.d[0];
        const std::uint32_t qbits = q0.w[2];
        s.st = st;
        std::memcpy(&s.q, &qbits, 4);
        // 0x1: RGBAQ
        const std::uint32_t rgba = (q1.w[0] & 0xFFu) | ((q1.w[1] & 0xFFu) << 8) | ((q1.w[2] & 0xFFu) << 16) | ((q1.w[3] & 0xFFu) << 24);
        s.rgbaq = static_cast<std::uint64_t>(rgba) | (static_cast<std::uint64_t>(qbits) << 32);
        // 0x4 (XYZF2) or 0x5 (XYZ2)
        const bool adc = (q2.d[1] >> 47) & 1u;
        ++g_writes[Xyzf ? (adc ? 0x0C : 0x04) : (adc ? 0x0D : 0x05)];
        if (s.count >= 3) s.count = 2;
        Vertex &v = s.queue[s.count++];
        v.x = q2.w[0] & 0xFFFFu;
        v.y = q2.w[1] & 0xFFFFu;
        v.z = Xyzf ? ((q2.w[2] >> 4) & 0xFFFFFFu) : q2.w[2];
        v.f = g_fog_lut[Xyzf ? static_cast<std::uint8_t>((q2.w[3] >> 4) & 0xFFu) : fixed_fog];   // (rawdanger-recomp v0.10.29: the distance fog setting)
        std::memcpy(&v.r, &rgba, 4);
        const std::uint32_t sbits = static_cast<std::uint32_t>(st), tbits = static_cast<std::uint32_t>(st >> 32);
        std::memcpy(&v.q, &qbits, 4);
        std::memcpy(&v.s, &sbits, 4);
        std::memcpy(&v.t, &tbits, 4);
        v.u = uv_u;
        v.v = uv_v;
        kick(!adc);
    }
    return triplets * 3u;
}

// `count` qwords of PACKED data in a row, the first for descriptor `reg` of `regs` (`nreg` of them): the same writes in the same order as
// write_packed for each one, but one call for the run instead of one per qword. On the God of War ship (about 53,000 small triangles a
// frame, nine qwords each) the calls, the trace check and the reloads around them took about 0.3 ms of the drawing thread a frame.
void write_packed_run(const std::uint8_t *data, std::uint32_t count, std::uint64_t regs, std::uint32_t nreg, std::uint32_t reg) {
    if (gsseq()) [[unlikely]] {
        for (std::uint32_t k = 0; k < count; ++k) {
            Reg128 q;
            std::memcpy(&q, data + static_cast<std::size_t>(k) * 16, 16);
            const std::uint32_t r = static_cast<std::uint32_t>(regs >> (reg * 4)) & 0xFu;
            write_packed_generic(r, q);
            if (++reg >= nreg) reg = 0;
        }
        return;
    }
    std::uint32_t k = 0;
    if (nreg == 3 && reg == 0 && count >= 3) {
        const std::uint32_t pat = static_cast<std::uint32_t>(regs) & 0xFFFu;
        if (pat == 0x412u) k = packed_run_st_rgbaq_xyz<true>(data, count);
        else if (pat == 0x512u) k = packed_run_st_rgbaq_xyz<false>(data, count);
    }
    for (; k < count; ++k) {
        Reg128 q;
        std::memcpy(&q, data + static_cast<std::size_t>(k) * 16, 16);
        const std::uint32_t r = static_cast<std::uint32_t>(regs >> (reg * 4)) & 0xFu;
        packed_one(r, q);
        if (++reg >= nreg) reg = 0;
    }
}

static void write_packed_generic(std::uint32_t reg, const Reg128 &q) {
    State &s = g_state;
    static const char *const seq = std::getenv("PS2_TRACE_GSSEQ");
    if (seq && !snapshot::speculating()) [[unlikely]] {
        static std::uint64_t n = 0, start = std::strtoull(seq, nullptr, 10);
        if (++n >= start && n < start + 100000) std::fprintf(stderr, "[gs] w %02X %016llX\n", reg, static_cast<unsigned long long>(q.d[0]));
    }
    switch (reg) {
    case 0x0: write(0x00, q.d[0] & 0x7FFu); break;
    case 0x1: {
        std::uint32_t qbits;
        std::memcpy(&qbits, &s.q, 4);
        s.rgbaq = (q.w[0] & 0xFFu) | ((q.w[1] & 0xFFu) << 8) | ((q.w[2] & 0xFFu) << 16) | ((q.w[3] & 0xFFu) << 24) |
                  (static_cast<std::uint64_t>(qbits) << 32);
        break;
    }
    case 0x2:
        s.st = q.d[0];
        std::memcpy(&s.q, &q.w[2], 4);
        break;
    case 0x3: s.uv = (q.w[0] & 0x3FFFu) | ((q.w[1] & 0x3FFFu) << 16); break;
    case 0x4: {
        const std::uint64_t v = (q.w[0] & 0xFFFFu) | (static_cast<std::uint64_t>(q.w[1] & 0xFFFFu) << 16) |
                                (static_cast<std::uint64_t>((q.w[2] >> 4) & 0xFFFFFFu) << 32) |
                                (static_cast<std::uint64_t>((q.w[3] >> 4) & 0xFFu) << 56);
        write(((q.d[1] >> 47) & 1u) ? 0x0C : 0x04, v);
        break;
    }
    case 0x5: {
        const std::uint64_t v = (q.w[0] & 0xFFFFu) | (static_cast<std::uint64_t>(q.w[1] & 0xFFFFu) << 16) | (static_cast<std::uint64_t>(q.w[2]) << 32);
        write(((q.d[1] >> 47) & 1u) ? 0x0D : 0x05, v);
        break;
    }
    case 0xA: s.fog = static_cast<std::uint64_t>((q.w[3] >> 4) & 0xFFu) << 56; break;
    case 0xC: write(0x0C, (q.w[0] & 0xFFFFu) | (static_cast<std::uint64_t>(q.w[1] & 0xFFFFu) << 16) |
                              (static_cast<std::uint64_t>((q.w[2] >> 4) & 0xFFFFFFu) << 32) |
                              (static_cast<std::uint64_t>((q.w[3] >> 4) & 0xFFu) << 56)); break;
    case 0xD: write(0x0D, (q.w[0] & 0xFFFFu) | (static_cast<std::uint64_t>(q.w[1] & 0xFFFFu) << 16) | (static_cast<std::uint64_t>(q.w[2]) << 32)); break;
    case 0xE: write(static_cast<std::uint32_t>(q.d[1] & 0xFFu), q.d[0]); break;
    case 0xF: break;
    default: write(reg, q.d[0]); break;
    }
}

void write_image(const std::uint8_t *data, std::uint32_t qwords) { feed_image(data, static_cast<std::size_t>(qwords) * 16); }

std::atomic<std::uint32_t> g_downloads{0};

// The depth round trip (issue #122). Digital Devil Saga reads its whole depth buffer back every frame and later
// writes the same bytes back, never looking at them on the EE; waiting for the drawing thread for that was half of its emulation
// thread's time. Here such a download does not wait: the drawing thread copies the depth (every sample) where the download stands in
// the drawing order, and main memory is left as it was under a page guard. Exact for every game, because no one sees the missing bytes:
//  - any touch of the guarded pages (a load or store of the game, a DMA, the IOP, a save state; any thread, any code) stops in the
//    guard handler, which waits for the real bytes, writes them and drops the guard, before the access goes on;
//  - a GIF upload whose data are exactly those bytes (same address, same length, still guarded, so unchanged since the download) is
//    sent as a ticket; the drawing thread puts the saved depth back when that upload is the download's rectangle and format and has
//    had no data yet, and otherwise uploads the real bytes, read from the copy.
// Only rectangles that are whole pages of PSMZ32, PSMZ16 or PSMZ16S, downloaded in one piece into main memory, on the compute path,
// where page guards exist (Windows, Linux). On by default on Windows since a player's Digital Devil Saga confirmed it (#122: no hang,
// no touch, same pictures, the frame 9.4 to 5.5 ms); off by default on Linux until it has been checked on more machines (#173);
// elsewhere guard() says no anyway. PS2_DEPTH_TRIP=0 turns it off (every depth download waits, as before), =1 on;
// PS2_DEPTH_TRIP_LOG=1 prints what it did once in a while.
namespace {
namespace trip {
#ifdef PS2_GPU
constexpr std::uint32_t kSlots = gpu::kTripSlots;

bool enabled() {
    if (g_options.run_ahead || g_options.netplay_enabled) return false;  // the snapshot already owns the RAM page protections
    static const bool on = [] {
        const char *v = std::getenv("PS2_DEPTH_TRIP");
        if (!v || !*v) {  // the default: on on Windows, off on Linux for now (read on first use, so switches.txt is seen)
#if defined(_WIN32) && !defined(__EMSCRIPTEN__)
            return true;
#else
            return false;
#endif
        }
        return std::atoi(v) != 0;
    }();
    return on;
}

// Any thread: the renderer in use can keep a copy on the card (whether it does is decided at the download's place in the drawing order).
bool supported() {
    const Backend *b = g_backend.load();
    return b ? b->trip_save != nullptr : gpu::trip_supported();
}

bool log_on() {
    static const bool on = [] {
        const char *v = std::getenv("PS2_DEPTH_TRIP_LOG");
        return v && std::atoi(v) != 0;
    }();
    return on;
}

// The download's rectangle as whole pages: first byte and length in graphics memory (equal to the bytes the download gives).
bool shape(std::uint64_t buf, std::uint64_t pos, std::uint64_t reg, std::uint32_t &first, std::uint32_t &bytes) {
    const std::uint32_t sbp = static_cast<std::uint32_t>(buf) & 0x3FFFu, sbw = static_cast<std::uint32_t>(buf >> 16) & 0x3Fu;
    const std::uint32_t spsm = static_cast<std::uint32_t>(buf >> 24) & 0x3Fu;
    const std::uint32_t ssax = static_cast<std::uint32_t>(pos) & 0x7FFu, ssay = static_cast<std::uint32_t>(pos >> 16) & 0x7FFu;
    const std::uint32_t rrw = static_cast<std::uint32_t>(reg) & 0xFFFu, rrh = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    if (spsm != PSMZ32 && spsm != PSMZ16 && spsm != PSMZ16S) return false;
    const std::uint32_t ph = spsm == PSMZ32 ? 32u : 64u;  // a page is 64 pixels wide in all three
    if (!sbw || sbp % 32u || ssax || rrw != sbw * 64u || rrw > 2048 || !rrh || ssay % ph || rrh % ph || ssay + rrh > 2048) return false;
    const std::uint64_t at = static_cast<std::uint64_t>(sbp) * 256 + static_cast<std::uint64_t>(ssay / ph) * sbw * 8192;
    const std::uint64_t size = static_cast<std::uint64_t>(rrh / ph) * sbw * 8192;
    if (at + size > kMemorySize) return false;
    first = static_cast<std::uint32_t>(at);
    bytes = static_cast<std::uint32_t>(size);
    return true;
}

// What a download of this rectangle gives, read from g_memory (16- and 32-bit formats: the pixels one after another).
void decode_rect(std::uint64_t buf, std::uint64_t pos, std::uint64_t reg, std::uint8_t *out, std::uint32_t bytes) {
    const std::uint32_t sbp = static_cast<std::uint32_t>(buf) & 0x3FFFu, sbw = static_cast<std::uint32_t>(buf >> 16) & 0x3Fu;
    const std::uint32_t spsm = static_cast<std::uint32_t>(buf >> 24) & 0x3Fu;
    const std::uint32_t ssax = static_cast<std::uint32_t>(pos) & 0x7FFu, ssay = static_cast<std::uint32_t>(pos >> 16) & 0x7FFu;
    const std::uint32_t rrw = static_cast<std::uint32_t>(reg) & 0xFFFu;
    const std::uint32_t step = bits_per_pixel(spsm) / 8;
    for (std::uint32_t i = 0; (i + 1) * step <= bytes; ++i) {
        const std::uint32_t v = read_pixel(spsm, sbp, sbw, (ssax + i % rrw) & 0x7FFu, (ssay + i / rrw) & 0x7FFu);
        std::memcpy(out + static_cast<std::size_t>(i) * step, &v, step);
    }
}

struct Payload {
    std::uint64_t buf, pos, reg;
    std::uint32_t slot, id;
};

// The drawing thread's side, one per slot.
struct Slot {
    std::uint32_t id = 0;
    bool saved = false, have_real = false;
    std::uint64_t buf = 0, pos = 0, reg = 0;
    std::uint32_t first = 0, bytes = 0;
    std::vector<std::uint8_t> real;
    std::atomic<std::uint32_t> wanted{0}, ready{0};
};
Slot g_slots[kSlots];
std::atomic<std::uint32_t> g_wants{0};
std::uint32_t g_served = 0;

// The emulation side: downloads whose bytes are not in main memory yet. A slot is free, armed (its bytes still missing, the pages
// guarded) or being made right by one thread (resolve). Only the emulation thread arms; any thread that touches the pages makes them
// right. The state changes under g_mutex, but nobody ever waits while holding it (issue #122: the emulation thread waited for the
// drawing thread inside it while the vector thread, which has to pass the download on, blocked on it in trip_match). trip_match reads
// a slot without the lock (state, id and bytes are atomics; it checks state and id again after reading the bytes).
constexpr std::uint32_t kFree = 0, kArmed = 1, kResolving = 2;
struct Armed {
    std::atomic<std::uint32_t> state{kFree}, id{0};
    std::atomic<std::uint8_t *> lo{nullptr}, hi{nullptr};  // the bytes the download wrote
    std::uint8_t *page_lo = nullptr, *page_hi = nullptr;  // the guarded pages around them (under g_mutex)
    std::atomic<std::uint32_t> freed{0};                   // counts the times it was made right, for a thread that waits for another's
};
std::recursive_mutex g_mutex;
Armed g_armed[kSlots];
std::atomic<std::uint32_t> g_armed_count{0};  // slots that are not free
std::uint32_t g_next_id = 0;

struct Counts {
    std::atomic<std::uint32_t> kept{0}, restored{0}, uploaded{0}, resolved{0}, touches{0};
} g_counts;

bool log_every() {  // PS2_DEPTH_TRIP_LOG=2: after every event (tests/depth_trip.py)
    static const bool on = [] {
        const char *v = std::getenv("PS2_DEPTH_TRIP_LOG");
        return v && std::atoi(v) >= 2;
    }();
    return on;
}

void report() {
    if (!log_on()) return;
    static std::atomic<std::uint32_t> last{0};
    const std::uint32_t kept = g_counts.kept.load();
    if (kept - last.load() < 300 && kept != 1 && !log_every()) return;
    last = kept;
    std::fprintf(stderr, "[depth-trip] frame %llu: %u depth downloads not waited for, %u uploads put back from the copy, %u uploads from its bytes, %u times the game touched them first (%u guard stops)\n",
                 static_cast<unsigned long long>(frame_count()), kept, g_counts.restored.load(), g_counts.uploaded.load(), g_counts.resolved.load(), g_counts.touches.load());
}

// Drawing thread: the real bytes of slot k, from its copy.
void decode(std::uint32_t k) {
    Slot &s = g_slots[k];
    if (const Backend *b = backend()) {
        s.real.assign(s.bytes, 0);
        if (!b->trip_read(k, s.real.data(), s.bytes)) std::fprintf(stderr, "[depth-trip] the renderer lost its copy of a depth download\n");
        s.have_real = true;
        return;
    }
    std::vector<std::uint8_t> pages(s.bytes), keep(g_memory + s.first, g_memory + s.first + s.bytes);
    gpu::trip_read(k, s.bytes, pages.data());
    std::memcpy(g_memory + s.first, pages.data(), s.bytes);
    s.real.assign(s.bytes, 0);
    decode_rect(s.buf, s.pos, s.reg, s.real.data(), s.bytes);
    std::memcpy(g_memory + s.first, keep.data(), s.bytes);
    s.have_real = true;
}

void serve(std::uint32_t k) {
    Slot &s = g_slots[k];
    const std::uint32_t want = s.wanted.load(std::memory_order_acquire);
    if (!want || want != s.id || s.ready.load(std::memory_order_acquire) == want || !(s.saved || s.have_real)) return;
    if (!s.have_real) decode(k);
    s.ready.store(want, std::memory_order_release);
    queue::notify(s.ready);
}

void serve_all() {
    const std::uint32_t w = g_wants.load(std::memory_order_acquire);
    if (w == g_served) return;
    g_served = w;
    for (std::uint32_t k = 0; k < kSlots; ++k) serve(k);
}

// Drawing thread, at the download's place in the drawing order.
void on_download(const Payload &p, std::uint32_t qwords) {
    Slot &s = g_slots[p.slot % kSlots];
    s.id = p.id;
    s.saved = s.have_real = false;
    s.buf = p.buf, s.pos = p.pos, s.reg = p.reg;
    if (!shape(p.buf, p.pos, p.reg, s.first, s.bytes)) s.bytes = qwords * 16;
    const Backend *b = backend();  // it looks at its own transfer; ours stands still then
    const bool same = !b && g_transfer.active && (g_state.trxdir & 3u) == 1 && g_state.bitbltbuf == p.buf && g_state.trxpos == p.pos && g_state.trxreg == p.reg &&
                      g_transfer.x == 0 && g_transfer.y == 0 && s.bytes == qwords * 16;
    if (b && s.bytes == qwords * 16 && b->trip_save(p.slot % kSlots, p.buf, p.pos, p.reg, s.bytes)) {
        s.saved = true;
    } else if (same && gpu_on() && !cpu_raster() && gpu::trip_supported()) {
        g_transfer_stale = false;  // the download started by download_source is not needed
        gpu::trip_save(p.slot % kSlots, s.first, s.bytes);
        s.saved = true;
        g_transfer.active = false;
    } else {  // not the transfer the emulation side saw (never expected), or the other renderer has no such depth: as kDownload does, and keep that
        exact_download();
        s.real.assign(static_cast<std::size_t>(qwords) * 16, 0);
        render_read_image(s.real.data(), qwords);
        s.have_real = true;
    }
    serve(p.slot % kSlots);
}

// Any thread but the drawing one: the real bytes of the trip in slot k, id; waits for the drawing thread to reach the download.
std::vector<std::uint8_t> fetch(std::uint32_t k, std::uint32_t id) {
    Slot &s = g_slots[k];
    if (queue::role() == queue::Role::Render) {  // the drawing thread touched the memory itself: it cannot wait for itself
        if (s.id == id && (s.saved || s.have_real)) {
            if (!s.have_real) decode(k);
            return s.real;
        }
        std::fprintf(stderr, "[depth-trip] the drawing thread touched a download it has not reached yet\n");
        return {};
    }
    if (queue::role() == queue::Role::Vu) queue::outbox().flush();  // its held batch may hold the download
    s.wanted.store(id, std::memory_order_release);
    g_wants.fetch_add(1, std::memory_order_acq_rel);
    queue::render().wake();
    for (std::uint32_t r = s.ready.load(std::memory_order_acquire); r != id; r = s.ready.load(std::memory_order_acquire)) queue::wait(s.ready, r, queue::Wait::Download);
    return s.real;
}

// Two trips may share a page at their ends (Digital Devil Saga downloads two depth buffers straight after each other into main memory,
// neither on a page boundary). A shared page can only be opened once the bytes of every trip on it are in place, so trips that share
// pages, directly or through others, are made right together: a group.
bool share_pages(const Armed &a, const Armed &b) { return a.page_lo < b.page_hi && b.page_lo < a.page_hi; }

// Makes right every trip pick() chooses, with its whole group (called under g_mutex for each slot that is not free): the armed ones
// are marked as being made right, their real bytes are taken from the drawing thread (waiting for it if need be) with g_mutex
// released, then all of them are written into main memory and their guards dropped at once. A group another thread is making right
// is waited for (on its count, not on the mutex). So no thread ever waits for the drawing thread while holding g_mutex.
template <class Pick>
void resolve(Pick pick) {
    for (;;) {
        std::uint32_t mine[kSlots], ids[kSlots], n = 0, theirs = kSlots, seen = 0;
        {
            std::lock_guard lock(g_mutex);
            bool in[kSlots] = {};
            for (std::uint32_t k = 0; k < kSlots; ++k) in[k] = g_armed[k].state.load() != kFree && pick(g_armed[k]);
            for (bool grew = true; grew;) {  // the groups of the picked ones
                grew = false;
                for (std::uint32_t k = 0; k < kSlots; ++k) {
                    if (in[k] || g_armed[k].state.load() == kFree) continue;
                    for (std::uint32_t j = 0; j < kSlots && !in[k]; ++j) in[k] = in[j] && share_pages(g_armed[j], g_armed[k]);
                    grew = grew || in[k];
                }
            }
            for (std::uint32_t k = 0; k < kSlots && theirs == kSlots; ++k)
                if (in[k] && g_armed[k].state.load() == kResolving) {
                    theirs = k;
                    seen = g_armed[k].freed.load();
                }
            // While another thread makes a group right, take nothing: a trip that shares its pages is in that group and its thread's.
            for (std::uint32_t k = 0; k < kSlots && theirs == kSlots; ++k) {
                Armed &a = g_armed[k];
                if (!in[k]) continue;
                a.state.store(kResolving);
                ids[n] = a.id.load();
                mine[n++] = k;
            }
        }
        if (!n && theirs == kSlots) return;
        if (n) {
            std::vector<std::uint8_t> real[kSlots];
            for (std::uint32_t i = 0; i < n; ++i) real[i] = fetch(mine[i], ids[i]);
            std::lock_guard lock(g_mutex);
            for (std::uint32_t i = 0; i < n; ++i) {
                const Armed &a = g_armed[mine[i]];
                queue::guard(a.page_lo, static_cast<std::size_t>(a.page_hi - a.page_lo), false);
            }
            for (std::uint32_t i = 0; i < n; ++i) {
                Armed &a = g_armed[mine[i]];
                std::uint8_t *lo = a.lo.load(), *hi = a.hi.load();
                if (real[i].size() == static_cast<std::size_t>(hi - lo)) std::memcpy(lo, real[i].data(), real[i].size());
                a.state.store(kFree);
                g_armed_count.fetch_sub(1);
                g_counts.resolved.fetch_add(1);
                a.freed.fetch_add(1);
                queue::notify(a.freed);
            }
        } else {
            if (queue::role() == queue::Role::Vu) queue::outbox().flush();  // its held batch may hold the download the other thread waits for
            Armed &a = g_armed[theirs];
            for (std::uint32_t f = a.freed.load(); f == seen; f = a.freed.load()) queue::wait(a.freed, f, queue::Wait::Download);
        }
        report();
    }
}

std::uint8_t *page_down(std::uint8_t *p) { return reinterpret_cast<std::uint8_t *>(reinterpret_cast<std::uintptr_t>(p) & ~(queue::guard_page() - 1)); }
std::uint8_t *page_up(std::uint8_t *p) { return page_down(p + queue::guard_page() - 1); }

bool on_fault(std::uintptr_t address) {
    const std::uintptr_t ram = reinterpret_cast<std::uintptr_t>(g_ram);
    if (address < ram || address >= ram + kRamSize) return false;
    g_counts.touches.fetch_add(1);
    const auto covers = [&](const Armed &a) { return address >= reinterpret_cast<std::uintptr_t>(a.page_lo) && address < reinterpret_cast<std::uintptr_t>(a.page_hi); };
    for (;;) {
        resolve(covers);
        std::lock_guard lock(g_mutex);
        bool held = false;
        for (const Armed &a : g_armed) held = held || (a.state.load() != kFree && covers(a));
        if (held) continue;  // armed again meanwhile: that one too
        // Nothing holds the page (any more): it was made right just now or by another thread meanwhile. Nothing else guards main
        // memory, so open the page.
        queue::guard(page_down(reinterpret_cast<std::uint8_t *>(address)), queue::guard_page(), false);
        return true;
    }
}

// Emulation side: every trip whose pages meet these bytes is made right first (a download into that memory).
void touch(const std::uint8_t *data, std::size_t bytes) {
    if (!g_armed_count.load(std::memory_order_acquire)) return;
    resolve([&](const Armed &a) { return a.page_lo < data + bytes && data < a.page_hi; });
}

// Emulation side, for a depth download: true when it was left to the drawing thread.
bool arm(const DownloadKey &key, std::uint8_t *data, std::uint32_t qwords) {
    const std::size_t bytes = static_cast<std::size_t>(qwords) * 16;
    std::uint32_t first = 0, size = 0;
    if (!enabled() || key.offset || !shape(key.buf, key.pos, key.reg, first, size) || size != bytes || !supported()) return false;
    std::uint8_t *lo = data, *hi = data + bytes, *page_lo = page_down(lo), *page_hi = page_up(hi);
    if (page_lo < g_ram || page_hi > g_ram + kRamSize) return false;
    static const bool handler = (queue::on_guard_fault(on_fault), true);
    (void)handler;
    const auto meets = [&](const Armed &a) { return a.page_lo < page_hi && page_lo < a.page_hi; };
    // the same bytes again: the new download overwrites all of them, so the old ones are never seen; it takes the old one's slot
    const auto same = [&](const Armed &a) { return a.state.load() == kArmed && a.lo.load() == lo && a.hi.load() == hi; };
    // In the way: a trip whose bytes this download overwrites in part, or one on these pages that is being made right (that thread
    // opens its pages when it is done). One that only shares a page at the ends, with bytes of its own, stays: the two are a group.
    const auto in_way = [&](const Armed &a) {
        return meets(a) && !same(a) && ((a.lo.load() < hi && lo < a.hi.load()) || a.state.load() == kResolving);
    };
    for (bool full = false;;) {
        // Trips in the way are made right first, with g_mutex released (only this thread arms, so they stay so).
        resolve([&](const Armed &a) { return full || in_way(a); });
        std::lock_guard lock(g_mutex);
        std::uint32_t slot = kSlots;
        bool busy = false;
        for (std::uint32_t k = 0; k < kSlots; ++k) {
            const Armed &a = g_armed[k];
            if (same(a)) slot = k;
            else if (a.state.load() != kFree && in_way(a)) busy = true;  // another thread began to make it right meanwhile
        }
        if (busy) continue;
        for (std::uint32_t k = 0; k < kSlots && slot == kSlots; ++k)
            if (g_armed[k].state.load() == kFree) slot = k;
        if (slot == kSlots) {  // all four in use: make them right first
            full = true;
            continue;
        }
        if (!queue::guard(page_lo, static_cast<std::size_t>(page_hi - page_lo), true)) return false;
        Armed &a = g_armed[slot];
        const bool replaced = a.state.load() == kArmed;
        if (!++g_next_id) ++g_next_id;
        a.id.store(g_next_id);
        a.lo.store(lo);
        a.hi.store(hi);
        a.page_lo = page_lo;
        a.page_hi = page_hi;
        if (!replaced) g_armed_count.fetch_add(1);
        a.state.store(kArmed);
        const Payload p{key.buf, key.pos, key.reg, slot, g_next_id};
        queue::post(queue::kDownloadTrip, qwords, 0, &p, sizeof p);
        g_counts.kept.fetch_add(1);
        report();
        return true;
    }
}
#else
void serve_all() {}
void touch(const std::uint8_t *, std::size_t) {}
bool arm(const DownloadKey &, std::uint8_t *, std::uint32_t) { return false; }
#endif
}  // namespace trip
}  // namespace

// Without g_mutex: any thread may ask at any time (gif::out on the vector thread, for every XGKICK while a trip is armed), and the
// answer "no" is always safe (the real bytes go, and a touch of them makes them right first).
bool trip_match(const std::uint8_t *data, std::uint32_t qwc, TripTicket &ticket) {
#ifdef PS2_GPU
    if (!trip::g_armed_count.load(std::memory_order_acquire)) return false;
    const std::uint8_t *end = data + static_cast<std::size_t>(qwc) * 16;
    for (std::uint32_t k = 0; k < trip::kSlots; ++k) {
        const trip::Armed &a = trip::g_armed[k];
        if (a.state.load() != trip::kArmed) continue;
        const std::uint32_t id = a.id.load();
        if (a.lo.load() != data || a.hi.load() != end || a.state.load() != trip::kArmed || a.id.load() != id) continue;
        ticket = TripTicket{k, id};
        return true;
    }
#else
    (void)data, (void)qwc, (void)ticket;
#endif
    return false;
}

TripCounts trip_counts() {
#ifdef PS2_GPU
    const trip::Counts &c = trip::g_counts;
    return TripCounts{c.kept.load(), c.restored.load(), c.uploaded.load(), c.resolved.load(), c.touches.load()};
#else
    return {};
#endif
}

std::vector<std::uint8_t> trip_fetch(const TripTicket &ticket) {
#ifdef PS2_GPU
    return trip::fetch(ticket.slot % trip::kSlots, ticket.id);
#else
    (void)ticket;
    return {};
#endif
}

bool trip_restore(const TripTicket &ticket, std::uint32_t qwc, int path) {
#ifdef PS2_GPU
    trip::Slot &s = trip::g_slots[ticket.slot % trip::kSlots];
    if (s.id != ticket.id || !s.saved || static_cast<std::size_t>(qwc) * 16 != s.bytes) return false;
    if (const Backend *b = backend()) {
        if (!b->trip_restore(ticket.slot % trip::kSlots, path, qwc)) return false;
        trip::g_counts.restored.fetch_add(1);
        trip::report();
        return true;
    }
    const std::uint64_t buf = g_state.bitbltbuf, pos = g_state.trxpos, reg = g_state.trxreg;
    const bool same = g_transfer.active && (g_state.trxdir & 3u) == 0 && g_transfer.x == 0 && g_transfer.y == 0 && ((buf >> 32) & 0x3FFFu) == (s.buf & 0x3FFFu) && ((buf >> 48) & 0x3Fu) == ((s.buf >> 16) & 0x3Fu) &&
                      ((buf >> 56) & 0x3Fu) == ((s.buf >> 24) & 0x3Fu) && ((pos >> 32) & 0x7FFu) == (s.pos & 0x7FFu) && ((pos >> 48) & 0x7FFu) == ((s.pos >> 16) & 0x7FFu) &&
                      (reg & 0xFFFu) == (s.reg & 0xFFFu) && ((reg >> 32) & 0xFFFu) == ((s.reg >> 32) & 0xFFFu);
    if (!same || !gpu::trip_restore(ticket.slot % trip::kSlots, s.first, s.bytes)) return false;
    // g_transfer stays as it is: an upload on this path (the card's) hands its data to gpu::image_data, which does not count x and y,
    // so after a whole upload the transfer is still active until the next TRXDIR, and a save state must say the same either way.
    trip::g_counts.restored.fetch_add(1);
    trip::report();
    return true;
#else
    (void)ticket, (void)qwc, (void)path;
    return false;
#endif
}

const std::vector<std::uint8_t> &trip_bytes(const TripTicket &ticket) {
    static const std::vector<std::uint8_t> none;
#ifdef PS2_GPU
    trip::Slot &s = trip::g_slots[ticket.slot % trip::kSlots];
    if (s.id != ticket.id || !(s.saved || s.have_real)) {
        std::fprintf(stderr, "[depth-trip] an upload ticket for a download the drawing thread does not have\n");
        return none;
    }
    if (!s.have_real) trip::decode(ticket.slot % trip::kSlots);
    trip::g_counts.uploaded.fetch_add(1);
    trip::report();
    return s.real;
#else
    (void)ticket;
    return none;
#endif
}

void read_image(std::uint8_t *data, std::uint32_t qwords) {
    DownloadKey key = g_shadow;
    key.qwords = qwords;
    g_shadow.offset += qwords * 16;  // with one thread too: download_left follows it
    ++g_shadow_download.reads;
    if (!queue::active()) {
        render_read_image(data, qwords);
        return;
    }
    const std::size_t bytes = static_cast<std::size_t>(qwords) * 16;
    const std::uint32_t kind = static_cast<std::uint32_t>(key.buf >> 24) & 0x3Fu;
    if ((kind == PSMZ32 || kind == PSMZ16 || kind == PSMZ16S) && trip::arm(key, data, qwords)) return;
    trip::touch(data, bytes);  // a download into memory a depth trip still holds: that one is made right first
    // A depth buffer is always read as it is now: a game that reads its depth and writes it back (Digital Devil Saga does it in
    // every frame) would otherwise put the depth of the frame before back and draw against it (lights that are tested against
    // the ceiling go missing while the camera moves).
    const std::uint32_t spsm = static_cast<std::uint32_t>(key.buf >> 24) & 0x3Fu;
    const bool depth = spsm == PSMZ32 || spsm == PSMZ24 || spsm == PSMZ16 || spsm == PSMZ16S;
    if (!depth) {
        std::lock_guard lock(g_cache_mutex);
        const auto it = std::find_if(g_download_cache.begin(), g_download_cache.end(), [&](const CachedDownload &c) { return c.key == key; });
        const std::uint64_t age = it != g_download_cache.end() ? frames_run() - it->frame : 0;
        if (it != g_download_cache.end() && it->data.size() == bytes && age >= 1 && age <= kCacheFrames) {
            std::memcpy(data, it->data.data(), bytes);
            it->used = ++g_cache_clock;
            it->frame = frames_run();
            queue::post(queue::kDownloadAsync, qwords, 0, &key, sizeof key);
            return;
        }
    }
    const std::uint32_t seen = g_downloads.load();
    const std::uintptr_t target = reinterpret_cast<std::uintptr_t>(data);
    queue::post(queue::kDownload, qwords, 0, &target, sizeof target);
    while (g_downloads.load() == seen) queue::wait(g_downloads, seen, queue::Wait::Download);
    remember(key, data, bytes);
}

void note_transfer(std::uint32_t reg, std::uint64_t value) {
    switch (reg) {
    case 0x50: g_shadow.buf = value; break;
    case 0x51: g_shadow.pos = value; break;
    case 0x52: g_shadow.reg = value; break;
    default: {
        ShadowDownload &d = g_shadow_download;
        if (static const bool trace = std::getenv("PS2_TRACE_DOWNLOADS") != nullptr; trace && d.active && !snapshot::speculating())
            // One line per download, written when the next transfer starts: the rectangle and how much of it the game read
            std::fprintf(stderr, "[gs] download %ux%u psm %02X: %llu qwords, read %u in %u reads (frame %llu)\n", d.w, d.h, d.psm,
                         static_cast<unsigned long long>(d.qwords), g_shadow.offset / 16, d.reads,
                         static_cast<unsigned long long>(frames_run()));
        g_shadow.offset = 0;
        d = ShadowDownload{};
        const std::uint32_t xdir = static_cast<std::uint32_t>(value & 3u);
        if (xdir == 0u || xdir == 2u) {
            // Host->local upload or local->local copy overwrites destination VRAM; invalidate any overlapping cached download.
            const auto [lo, hi] = transfer_vram_range(g_shadow.buf, g_shadow.pos, g_shadow.reg, false);
            invalidate_download_cache(lo, hi);
        } else if (xdir == 1u && g_shadow.reg) {
            d.active = true;
            d.w = g_shadow.reg & 0xFFFu;
            d.h = (g_shadow.reg >> 32) & 0xFFFu;
            d.psm = (g_shadow.buf >> 24) & 0x3Fu;
            d.qwords = (std::uint64_t{d.w} * d.h * bits_per_pixel(d.psm) + 127) / 128;
        }
        break;
    }
    }
}

int download_left() {
    const ShadowDownload &d = g_shadow_download;
    if (!d.active) return -1;
    // A last part-filled quadword counts as waiting: a game that polls FQC before each quadword it reads from the FIFO gets it. (Before
    // this count the FIFO read as full all the time, so a game that reads fewer quadwords than this and then waits for an empty FIFO
    // would have waited before too. ATV Offroad Fury 3 reads whole rectangles: 512x256 PSMCT32 in one DMA transfer.)
    const std::uint64_t read = g_shadow.offset / 16;
    return read >= d.qwords ? 0 : static_cast<int>(std::min<std::uint64_t>(d.qwords - read, 0x7FFFFFFF));
}

void render_read_image(std::uint8_t *data, std::uint32_t qwords) {
    if (const Backend *b = backend()) {
        b->read_image(data, qwords);
        return;
    }
    const std::size_t bytes = static_cast<std::size_t>(qwords) * 16;
    std::memset(data, 0, bytes);
    if (!g_transfer.active || (g_state.trxdir & 3u) != 1) return;
    const std::uint64_t buf = g_state.bitbltbuf, pos = g_state.trxpos, reg = g_state.trxreg;
    const std::uint32_t sbp = static_cast<std::uint32_t>(buf) & 0x3FFFu, sbw = static_cast<std::uint32_t>(buf >> 16) & 0x3Fu;
    const std::uint32_t spsm = static_cast<std::uint32_t>(buf >> 24) & 0x3Fu;
    const std::uint32_t ssax = static_cast<std::uint32_t>(pos) & 0x7FFu, ssay = static_cast<std::uint32_t>(pos >> 16) & 0x7FFu;
    const std::uint32_t rrw = static_cast<std::uint32_t>(reg) & 0xFFFu, rrh = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    const std::uint32_t bits = bits_per_pixel(spsm);
    auto next = [&]() {
        const std::uint32_t v = read_pixel(spsm, sbp, sbw, (ssax + g_transfer.x) & 0x7FFu, (ssay + g_transfer.y) & 0x7FFu);
        if (++g_transfer.x >= rrw) {
            g_transfer.x = 0;
            if (++g_transfer.y >= rrh) g_transfer.active = false;
        }
        return v;
    };
    if (bits == 24) {
        for (std::size_t i = 0; i < bytes && (g_transfer.active || g_carried); ++i) {
            if (!g_carried) {
                const std::uint32_t v = next();
                g_carry[0] = static_cast<std::uint8_t>(v);
                g_carry[1] = static_cast<std::uint8_t>(v >> 8);
                g_carry[2] = static_cast<std::uint8_t>(v >> 16);
                g_carried = 3;
            }
            data[i] = g_carry[3 - g_carried--];
        }
        return;
    }
    for (std::size_t bit = 0; bit + bits <= bytes * 8 && g_transfer.active; bit += bits) {
        const std::uint32_t v = next();
        if (bits == 4) data[bit / 8] |= static_cast<std::uint8_t>((v & 15u) << (bit & 4));
        else std::memcpy(data + bit / 8, &v, bits / 8);
    }
}

std::uint64_t read_privileged(std::uint32_t address) {
    // CSR and SIGLBLID show PATH1's SIGNAL, FINISH and LABEL: in a run that uses them, what VU1 kicked before this read is in them (gif.hpp)
    if (gif::path1_live() && ((address & 0x1FFFu) == 0x1000 || (address & 0x1FFFu) == 0x1080)) gif::deliver_path1_live();
    switch (address & 0x1FFFu) {
    case 0x1000:
        if (g_offered) g_field_read_early = now() - g_vblank_at < hblank_cycles() * (g_options.pal ? 6u : 7u) / 2u;
        return g_csr | (g_odd_field ? 0x2000u : 0u);
    case 0x1010: return g_imr;
    case 0x1040: return g_busdir;
    case 0x1080: return g_siglblid;
    default: return 0;
    }
}

void write_privileged(std::uint32_t address, std::uint64_t value) {
    // in a run that uses PATH1's SIGNAL, FINISH and LABEL, a write to CSR, IMR or SIGLBLID acts on what was sent before it (gif.hpp)
    if (const std::uint32_t a = address & 0x1FF0u; gif::path1_live() && (a == 0x1000 || a == 0x1010 || a == 0x1080)) gif::deliver_path1_live();
    switch (address & 0x1FF0u) {
    case 0x0000:
        if (trace_display() && value != g_pmode) std::fprintf(stderr, "[gs] pmode 0x%llX\n", static_cast<unsigned long long>(value));
        g_pmode = value;
        break;
    case 0x0010: g_smode1 = value; break;
    case 0x0020:
        if (trace_display() && value != g_smode2) std::fprintf(stderr, "[gs] smode2 0x%llX\n", static_cast<unsigned long long>(value));
        g_smode2 = value;
        break;
    case 0x0030: g_srfsh = value; break;
    case 0x0040: g_synch1 = value; break;
    case 0x0050: g_synch2 = value; break;
    case 0x0060: g_syncv = value; break;
    case 0x0070:
        if (value != g_dispfb[0]) {
            if (trace_display()) std::fprintf(stderr, "[gs] dispfb1 0x%llX f%llu\n", static_cast<unsigned long long>(value), static_cast<unsigned long long>(frame_count()));
            kernel::pace_picture(pace::lead_circuit(g_pmode) == 0);  // a new picture shown (the end-of-run count; the hold of a game with a picture pace)
        }
        g_dispfb[0] = value;
        break;
    case 0x0080:
        if (trace_display() && value != g_display[0]) std::fprintf(stderr, "[gs] display1 0x%llX\n", static_cast<unsigned long long>(value));
        g_display[0] = value;
        break;
    case 0x0090:
        if (value != g_dispfb[1]) {
            if (trace_display()) std::fprintf(stderr, "[gs] dispfb2 0x%llX f%llu\n", static_cast<unsigned long long>(value), static_cast<unsigned long long>(frame_count()));
            kernel::pace_picture(pace::lead_circuit(g_pmode) == 1);  // a new picture shown (the end-of-run count; the hold of a game with a picture pace)
        }
        g_dispfb[1] = value;
        break;
    case 0x00A0:
        if (trace_display() && value != g_display[1]) std::fprintf(stderr, "[gs] display2 0x%llX\n", static_cast<unsigned long long>(value));
        g_display[1] = value;
        break;
    case 0x00B0: g_extbuf = value; break;
    case 0x00C0: g_extdata = value; break;
    case 0x00D0: g_extwrite = value; break;
    case 0x00E0: g_bgcolor = value; break;
    case 0x1000:
        if (trace_finish()) std::fprintf(stderr, "[gs] CSR write %llX f%llu csr %llX pending %u\n", static_cast<unsigned long long>(value),
                                         static_cast<unsigned long long>(frame_count()), static_cast<unsigned long long>(g_csr), g_finish_pending);
        g_csr &= ~(value & 0x1Fu);
        if ((value & 2u) && g_finish_pending) {
            --g_finish_pending;
            raise(2);
        }
        if (value & 0x200u) {
            g_finish_pending = 0;
            g_finish_queued = 0;
            g_csr = 0x551B4000ull;
            if (queue::active()) queue::post(queue::kSoftReset, 0, 0, nullptr, 0);
            else soft_reset();
        }
        break;
    case 0x1010:
        g_imr = value;
        if (g_csr & ~(g_imr >> 8) & 0x1Fu) hw::intc_raise(0);
        break;
    case 0x1040: g_busdir = value; break;
    case 0x1080: g_siglblid = value; break;
    default: break;
    }
}

void vblank(bool start) {
    if (start) {
        g_vblank_at = now();
        g_odd_field = !g_odd_field;
        raise(8);
        if (backend_on()) {
            const PrivRegs regs = priv_regs(g_odd_field);
            if (queue::active()) queue::post(queue::kRegisters, 0, 0, &regs, sizeof regs);
            else if (const Backend *b = backend()) {
                backend_vsync(*b, regs);
                g_backend_vsynced = false;
            }
        }
        if (queue::active()) queue::post(queue::kVblank, static_cast<std::uint32_t>(frame_count()), 0, nullptr, 0);
        else {
            ui::vblank();
            trace::frame_start(frame_count());
#ifdef PS2_GPU
            if (gpu_on()) gpu::flush();
#endif
        }
    }
}

bool interlaced_odd_field() { return g_odd_field; }

// The window pictures go to, kept so that another renderer can take it over while the game runs.
static struct {
    bool known = false;
    int kind = 0;
    void *display = nullptr;
    std::uint64_t window = 0;
    void *surface = nullptr;
    const char *selector = nullptr;
    std::uint32_t width = 0, height = 0;
} g_window;

bool attach_window(int kind, void *display, std::uint64_t window, void *surface, const char *selector, std::uint32_t width, std::uint32_t height) {
    g_window = {true, kind, display, window, surface, selector, width, height};
    if (backend_on() && g_backend.load()->set_window(kind, display, window, surface, width, height) && backend()) return true;
    if (backend_on()) return false;
#ifdef PS2_GPU
    if (gpu::mode() != gpu::Mode::primary) return false;
    const gpu::SurfaceTarget target{static_cast<gpu::SurfaceTarget::Kind>(kind), display, window, surface, selector, width, height};
    return gpu::attach_surface(target);
#else
    (void)kind, (void)display, (void)window, (void)surface, (void)selector, (void)width, (void)height;
    return false;
#endif
}

void resize_window(std::uint32_t width, std::uint32_t height) {
    g_window.width = width, g_window.height = height;
    if (const Backend *b = backend()) {
        b->resize_window(width, height);
        return;
    }
#ifdef PS2_GPU
    gpu::resize_surface(width, height);
#else
    (void)width, (void)height;
#endif
}

double gpu_busy_ms() {
    if (backend_on()) return g_backend_open ? g_backend.load()->busy_ms() : 0.0;
#ifdef PS2_GPU
    return gpu::busy_ms();
#else
    return 0.0;
#endif
}

DisplayRegs display_regs() { return DisplayRegs{g_pmode, g_smode2, {g_dispfb[0], g_dispfb[1]}, {g_display[0], g_display[1]}}; }

bool present() { return present(display_regs()); }

bool present(const DisplayRegs &r) {
    if (const Backend *b = backend()) {
        if (!queue::active()) backend_vsync(*b, priv_regs(!g_odd_field));  // with threads the registers came through the queue (kRegisters)
        return true;
    }
#ifdef PS2_GPU
    if (!gpu::has_surface()) return false;
    const int circuit = (r.pmode & 2u) ? 1 : (r.pmode & 1u) ? 0 : -1;
    if (circuit < 0) return true;
    const std::uint64_t fb = r.dispfb[circuit], disp = r.display[circuit];
    const std::uint32_t magh = (static_cast<std::uint32_t>(disp >> 23) & 0xFu) + 1;
    const std::uint32_t width = ((static_cast<std::uint32_t>(disp >> 32) & 0xFFFu) + 1) / magh, height = display_height(disp, r.smode2);
    if (!width || !height || width > 2048 || height > 2048) return true;
    const gpu::DisplaySource src{(static_cast<std::uint32_t>(fb) & 0x1FFu) * 32, static_cast<std::uint32_t>(fb >> 9) & 0x3Fu, static_cast<std::uint32_t>(fb >> 15) & 0x1Fu,
                                 static_cast<std::uint32_t>(fb >> 32) & 0x7FFu, static_cast<std::uint32_t>(fb >> 43) & 0x7FFu, width, height, (r.smode2 & 3u) == 3u, display_overlay(r.pmode, r.smode2, r.dispfb[0], r.display[0], r.display[1])};
    return gpu::present(src);
#else
    return false;
#endif
}

bool display(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) { return display(display_regs(), rgba, width, height); }

bool display(const DisplayRegs &r, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    if (const Backend *b = backend()) {
        if (!queue::active()) backend_vsync(*b, priv_regs(!g_odd_field));
        return b->picture(rgba, width, height);
    }
    const int circuit = (r.pmode & 2u) ? 1 : (r.pmode & 1u) ? 0 : -1;
    if (circuit < 0) return false;
    const std::uint64_t fb = r.dispfb[circuit], disp = r.display[circuit];
    const std::uint32_t fbp = static_cast<std::uint32_t>(fb) & 0x1FFu, fbw = static_cast<std::uint32_t>(fb >> 9) & 0x3Fu;
    const std::uint32_t psm = static_cast<std::uint32_t>(fb >> 15) & 0x1Fu;
    const std::uint32_t dbx = static_cast<std::uint32_t>(fb >> 32) & 0x7FFu, dby = static_cast<std::uint32_t>(fb >> 43) & 0x7FFu;
    const std::uint32_t magh = (static_cast<std::uint32_t>(disp >> 23) & 0xFu) + 1;
    const std::uint32_t dw = (static_cast<std::uint32_t>(disp >> 32) & 0xFFFu) + 1;
    width = dw / magh;
    height = display_height(disp, r.smode2);
    if (!width || !height || width > 2048 || height > 2048) return false;
    const bool halved = (r.smode2 & 3u) == 3u;
#ifdef PS2_GPU
    if (gpu_on()) {
        const gpu::DisplaySource src{fbp * 32, fbw, psm, dbx, dby, width, height, halved, display_overlay(r.pmode, r.smode2, r.dispfb[0], r.display[0], r.display[1])};
        if (!cpu_raster()) return gpu::display(src, rgba, width, height);
        static const bool compare = std::getenv("PS2_GS_COMPARE") != nullptr;
        std::uint32_t gw = 0, gh = 0;
        if (compare) g_gpu_frame.clear(), gpu::display(src, g_gpu_frame, gw, gh);
    }
#endif
    rgba.resize(static_cast<std::size_t>(width) * height);
    for (std::uint32_t y = 0; y < height; ++y)
        for (std::uint32_t x = 0; x < width; ++x) {
            std::uint32_t c = read_pixel(psm, fbp * 32, fbw, dbx + x, dby + (halved ? y / 2 : y));
            if (psm == PSMCT16 || psm == PSMCT16S)
                c = ((c & 0x1Fu) << 3) | ((c & 0x3E0u) << 6) | ((c & 0x7C00u) << 9) | 0xFF000000u;
            rgba[static_cast<std::size_t>(y) * width + x] = c | 0xFF000000u;
        }
    if (const DisplayOverlay o = display_overlay(r.pmode, r.smode2, r.dispfb[0], r.display[0], r.display[1]); o.active) {
        const std::uint32_t ofbp = o.fbp, ofbw = o.fbw, opsm = o.psm;
        for (std::uint32_t y = 0; y < o.height; ++y) {
            const std::int32_t py = o.y + static_cast<std::int32_t>(y);
            if (py < 0 || py >= static_cast<std::int32_t>(height)) continue;
            for (std::uint32_t x = 0; x < o.width; ++x) {
                const std::int32_t px = o.x + static_cast<std::int32_t>(x);
                if (px < 0 || px >= static_cast<std::int32_t>(width)) continue;
                std::uint32_t c = read_pixel(opsm, ofbp, ofbw, o.dbx + x, o.dby + (halved ? y / 2 : y));
                if (opsm == PSMCT16 || opsm == PSMCT16S) c = ((c & 0x1Fu) << 3) | ((c & 0x3E0u) << 6) | ((c & 0x7C00u) << 9);
                rgba[static_cast<std::size_t>(py) * width + static_cast<std::uint32_t>(px)] = c | 0xFF000000u;
            }
        }
    }
#ifdef PS2_GPU
    if (!g_gpu_frame.empty() && g_gpu_frame.size() == rgba.size()) {
        std::size_t differ = 0;
        int worst = 0;
        for (std::size_t i = 0; i < rgba.size(); ++i) {
            int delta = 0;
            for (int ch = 0; ch < 24; ch += 8)
                delta = std::max(delta, std::abs(static_cast<int>((rgba[i] >> ch) & 0xFFu) - static_cast<int>((g_gpu_frame[i] >> ch) & 0xFFu)));
            if (delta > 2) ++differ;
            worst = std::max(worst, delta);
        }
        std::fprintf(stderr, "[gs] gpu differs in %zu of %zu pixels (max %d)\n", differ, rgba.size(), worst);
        if (std::strcmp(std::getenv("PS2_GS_COMPARE"), "show") == 0) rgba.swap(g_gpu_frame);
    }
#endif
    return true;
}

bool copy_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) { return copy_frame(display_regs(), rgba, width, height); }

bool display_without_waiting(const DisplayRegs &r, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
#ifdef PS2_GPU
    if (!backend_on() && gpu_on() && !cpu_raster()) {
        const int circuit = (r.pmode & 2u) ? 1 : (r.pmode & 1u) ? 0 : -1;
        if (circuit < 0) return false;
        const std::uint64_t fb = r.dispfb[circuit], disp = r.display[circuit];
        const std::uint32_t magh = (static_cast<std::uint32_t>(disp >> 23) & 0xFu) + 1;
        const std::uint32_t w = ((static_cast<std::uint32_t>(disp >> 32) & 0xFFFu) + 1) / magh, h = display_height(disp, r.smode2);
        if (!w || !h || w > 2048 || h > 2048) return false;
        const gpu::DisplaySource src{(static_cast<std::uint32_t>(fb) & 0x1FFu) * 32, static_cast<std::uint32_t>(fb >> 9) & 0x3Fu, static_cast<std::uint32_t>(fb >> 15) & 0x1Fu,
                                     static_cast<std::uint32_t>(fb >> 32) & 0x7FFu, static_cast<std::uint32_t>(fb >> 43) & 0x7FFu, w, h, (r.smode2 & 3u) == 3u, display_overlay(r.pmode, r.smode2, r.dispfb[0], r.display[0], r.display[1])};
        return gpu::display_async(src, rgba, width, height);
    }
#endif
    return display(r, rgba, width, height);
}

bool copy_frame(const DisplayRegs &r, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    if (backend_on()) return display(r, rgba, width, height);  // its fields are put together already
    static std::vector<std::uint32_t> previous;
    bool got = false;
#ifdef PS2_GPU
    if (gpu_on() && !cpu_raster()) {
        const int circuit = (r.pmode & 2u) ? 1 : (r.pmode & 1u) ? 0 : -1;
        if (circuit < 0) return false;
        const std::uint64_t fb = r.dispfb[circuit], disp = r.display[circuit];
        const std::uint32_t magh = (static_cast<std::uint32_t>(disp >> 23) & 0xFu) + 1;
        const std::uint32_t w = ((static_cast<std::uint32_t>(disp >> 32) & 0xFFFu) + 1) / magh, h = display_height(disp, r.smode2);
        if (!w || !h || w > 2048 || h > 2048) return false;
        const gpu::DisplaySource src{(static_cast<std::uint32_t>(fb) & 0x1FFu) * 32, static_cast<std::uint32_t>(fb >> 9) & 0x3Fu, static_cast<std::uint32_t>(fb >> 15) & 0x1Fu,
                                     static_cast<std::uint32_t>(fb >> 32) & 0x7FFu, static_cast<std::uint32_t>(fb >> 43) & 0x7FFu, w, h, (r.smode2 & 3u) == 3u, display_overlay(r.pmode, r.smode2, r.dispfb[0], r.display[0], r.display[1])};
        got = gpu::display_async(src, rgba, width, height);
    } else
#endif
        got = display(r, rgba, width, height);
    if (!got) return false;
    if (previous.size() != rgba.size()) {
        previous = rgba;
        return true;
    }
    static const bool weave_off = std::getenv("PS2_NO_DEINTERLACE") != nullptr;
    const bool blend = (r.smode2 & 3u) == 3u && !weave_off;
    for (std::size_t i = 0; i < rgba.size(); ++i) {
        const std::uint32_t c = rgba[i];
        if (blend) rgba[i] = (c & previous[i]) + (((c ^ previous[i]) & 0xFEFEFEFEu) >> 1);
        previous[i] = c;
    }
    return true;
}

std::atomic<std::uint32_t> g_presented{0};
std::uint32_t g_posted_presents = 0;

std::atomic<std::uint32_t> g_idle_done{0};

// Returns once everything sent to the GS so far is drawn. With a drawing thread (a window, PS2_THREADS=1) the graphics card's command
// stream is that thread's: another thread (PS2_TIME) sends a kIdle message behind what it sent and waits for the answer, as a state does
// (state() below). Calling gpu::wait_idle here as well flushed and submitted from two threads at once ("Encoding must not have ended",
// a hung card), and without the graphics card it returned before the drawing thread had drawn anything.
void flush_and_wait() {
    if (queue::active() && queue::role() != queue::Role::Render) {
        const std::uint32_t seen = g_idle_done.load();
        queue::post(queue::kIdle, 0, 0, nullptr, 0);
        while (g_idle_done.load() == seen) queue::wait(g_idle_done, seen);
        return;
    }
    if (const Backend *b = backend()) {
        b->wait_idle();
        return;
    }
#ifdef PS2_GPU
    if (gpu_on()) gpu::wait_idle();
#endif
}

// The drawing thread's ring, 8 MiB: the largest message seen in nine games is 256 KiB, anything over
// 2 MiB goes through a heap copy (queue.cpp), and a smaller ring keeps the copy in the cache (Silent Hill 2 6 % faster than with 32 MiB).
// PS2_GS_RING_MB=<n> sets another size (a power of two is taken).
void start_thread() {
    const char *mb = std::getenv("PS2_GS_RING_MB");
    queue::render().start((mb && std::atoi(mb) > 0 ? static_cast<std::size_t>(std::atoi(mb)) : 8u) << 20);
}

std::uint32_t g_present_frame = 0;

std::uint32_t present_frame() { return g_present_frame; }

void post_present() {
    const DisplayRegs regs = display_regs();
    if (backend_on()) {
        const PrivRegs all = priv_regs(!g_odd_field);
        queue::post(queue::kRegisters, 1, 0, &all, sizeof all);
    }
    queue::post(queue::kPresent, static_cast<std::uint32_t>(frame_count()), 0, &regs, sizeof regs);
    ++g_posted_presents;
    queue::stats_vblank(static_cast<std::uint32_t>(frame_count()), g_posted_presents - g_presented.load(), kernel::pace_pictures(),
                        kernel::pace_refreshes(), kernel::pace_copies());   // PS2_WAIT_STATS only
    if (g_posted_presents - g_presented.load() <= 2) return;
    const auto t0 = std::chrono::steady_clock::now();
    for (std::uint32_t done = g_presented.load(); g_posted_presents - done > 2; done = g_presented.load()) queue::wait(g_presented, done, queue::Wait::Present);
    note_window_wait(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());   // v0.10.25: the [threads] line's "window"
}

// The end-of-run dumps (PS2_DUMP_VRAM, PS2_DUMP_VRAM_RAW) read the graphics card's memory. That is the drawing thread's: from the emulation
// thread it raced the window thread's tile jobs ("[tiles] BAD job" at the end of a run, v0.10.22). The emulation thread asks, and the drawing thread
// reads once its queue is empty (the window loop runs until the emulation thread returns, so it always gets there; a slow card can be seconds behind).
// When no drawing thread answers in 60 s (a run without one), the emulation thread reads it itself.
std::atomic<int> g_exit_download{0};  // 1 asked, 2 done

void serve_exit_download() {
#ifdef PS2_GPU
    if (g_exit_download.load(std::memory_order_acquire) != 1) return;
    gpu::download(g_memory);
    g_exit_download.store(2, std::memory_order_release);
#endif
}

void exit_download() {
#ifdef PS2_GPU
    if (!gpu_on() || cpu_raster() || g_exit_download.load() == 2) return;
    g_exit_download.store(1, std::memory_order_release);
    for (int i = 0; i < 6000 && g_exit_download.load(std::memory_order_acquire) != 2; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    int expect = 1;
    if (g_exit_download.compare_exchange_strong(expect, 2)) gpu::download(g_memory);
#endif
}

static void serve_renderer(bool other);

Rendered render_pending(const std::function<void(const DisplayRegs &)> &on_present, double budget_ms) {
    queue::role() = queue::Role::Render;
    queue::Header h;
    const std::uint8_t *payload = nullptr;
    const auto start = std::chrono::steady_clock::now();
    struct BusyNote {   // PS2_WAIT_STATS only: how long the window thread works, for the share of its time
        std::chrono::steady_clock::time_point from;
        ~BusyNote() { if (queue::wait_stats()) queue::note_window_busy(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - from).count())); }
    } busy_note{start};
    // PS2_HITCH_LOG=<ms>: per picture, how long the window thread worked on each kind of message (wall clock and its own CPU time), and any
    // single message that took longer than the limit (docs/hitches.md). The picture's lines are printed when it is handed to the screen.
    static double busy[16] = {};
    static std::uint32_t messages[16] = {}, last_frame = 0;
    static double cpu_at_start = 0;
    const bool hitch_on = hitch::on();
    trip::serve_all();
    for (std::uint32_t n = 1; queue::render().peek(h, payload); ++n) {
        trip::serve_all();  // a thread that touched a depth download's memory waits for its bytes
        if (!(n & 7u) && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() > budget_ms) return Rendered::busy;
        bool presented = false;
        hitch::Clock::time_point step_start{};
        double step_cpu = 0;
        if (hitch_on) {
            step_start = hitch::Clock::now();
            step_cpu = hitch::thread_cpu_ms();
            if (!cpu_at_start) cpu_at_start = step_cpu;
        }
        switch (h.type) {
        case queue::kGif: gif::render(static_cast<int>(h.arg0), payload, h.arg1); break;
        case queue::kGifReset: gif::render_reset(); break;
        case queue::kReset: render_reset(); break;
        case queue::kSoftReset: soft_reset(); break;
        case queue::kVblank:
            ui::vblank();
            trace::frame_start(h.arg0);
            if (!backend_on()) frame_stats(nullptr);  // PS2_GS_STATS only
#ifdef PS2_GPU
            if (gpu_on()) gpu::flush();
#endif
            break;
        case queue::kRegisters:  // another renderer's vertical blank, right before kPresent (arg0 1) or kVblank (0)
            if (const Backend *b = backend()) {
                PrivRegs regs;
                std::memcpy(&regs, payload, sizeof regs);
                backend_vsync(*b, regs);
                if (!h.arg0) g_backend_vsynced = false;
            }
            break;
        case queue::kPresent: {
            DisplayRegs regs;
            std::memcpy(&regs, payload, sizeof regs);
            g_present_frame = h.arg0;
            on_present(regs);
            presented = true;
            break;
        }
        case queue::kState: serve_state(payload); break;
#ifdef PS2_GPU
        case queue::kInterpMark: {
            static std::vector<float> m;
            m.resize(std::min<std::uint32_t>(h.arg0, 1u << 20));   // (a big one goes through the heap: its size is in arg0)
            if (!m.empty()) std::memcpy(m.data(), payload, m.size() * 4u);
            interp_step(m.data(), static_cast<int>(m.size()));
            break;
        }
#endif
        case queue::kHandLamp: {   // v0.10.63
            float d[17 + 4 * 13] = {};
            const std::uint32_t n = std::min<std::uint32_t>(h.arg0, sizeof d / 4);
            std::memcpy(d, payload, n * 4u);
            handlamp::take(d, static_cast<int>(n));
            break;
        }
        case queue::kRenderer: serve_renderer(h.arg0 != 0); break;
        case queue::kIdle:
            flush_and_wait();
            g_idle_done.fetch_add(1);
            queue::notify(g_idle_done);
            break;
        case queue::kDownload: {
            std::uintptr_t target;
            std::memcpy(&target, payload, sizeof target);
            exact_download();
            render_read_image(reinterpret_cast<std::uint8_t *>(target), h.arg0);
            g_downloads.fetch_add(1);
            queue::notify(g_downloads);
            break;
        }
        case queue::kDownloadTrip: {
#ifdef PS2_GPU
            trip::Payload p;
            std::memcpy(&p, payload, sizeof p);
            trip::on_download(p, h.arg0);
#endif
            break;
        }
        case queue::kDownloadAsync: {
            DownloadKey key;
            std::memcpy(&key, payload, sizeof key);
            std::vector<std::uint8_t> fresh(static_cast<std::size_t>(h.arg0) * 16);
            render_read_image(fresh.data(), h.arg0);
            if (const Backend *b = backend()) b->transfer_registers(g_state.bitbltbuf, g_state.trxpos, g_state.trxreg);
            if (key.buf == g_state.bitbltbuf && key.pos == g_state.trxpos && key.reg == g_state.trxreg) remember(key, fresh.data(), fresh.size(), true);
            else forget(key);
            break;
        }
        default: break;
        }
        if (hitch_on) {
            const double ms = hitch::ms_since(step_start);
            const unsigned kind = h.type < 16 ? h.type : 15;
            busy[kind] += ms;
            ++messages[kind];
            if (h.type == queue::kVblank) last_frame = h.arg0;
            if (ms > hitch::threshold_ms())
                std::fprintf(stderr, "[hitch] window thread: one message of kind %u (arg %u, %u bytes) took %.1f ms (its CPU time %.1f ms), around frame %u\n", h.type, h.arg0, h.arg1, ms,
                             hitch::thread_cpu_ms() - step_cpu, last_frame);
            if (presented) {
                double total = 0;
                for (const double b : busy) total += b;
                static std::FILE *const table = [] {  // PS2_HITCH_PICTURES=<file>: one line per picture
                    const std::string path = os::env("PS2_HITCH_PICTURES");
                    std::FILE *f = path.empty() ? nullptr : os::open(path.c_str(), "w");
                    if (f) std::fprintf(f, "frame gap_ms gif_msgs gif_ms other_ms flush_ms acquire_ms submit_ms present_ms\n");
                    return f;
                }();
                if (table) {
                    static hitch::Clock::time_point last_picture = hitch::Clock::now();
                    const auto now = hitch::Clock::now();
                    const hitch::PictureTimes &pt = hitch::picture_times();
                    std::fprintf(table, "%u %.2f %u %.2f %.2f %.2f %.2f %.2f %.2f\n", last_frame, std::chrono::duration<double, std::milli>(now - last_picture).count(), messages[queue::kGif],
                                 busy[queue::kGif], total - busy[queue::kGif] - busy[queue::kPresent], pt.flush, pt.acquire, pt.submit, pt.present);
                    last_picture = now;
                }
                if (total > hitch::threshold_ms()) {
                    std::fprintf(stderr, "[hitch] window thread, picture after frame %u: %.1f ms busy (CPU %.1f ms):", last_frame, total, hitch::thread_cpu_ms() - cpu_at_start);
                    static const char *const names[] = {"wrap", "gif", "gif-reset", "reset", "soft-reset", "vblank", "present", "download", "vif1", "vif1-write", "vu-reset", "state", "vu-fence", "download-async", "path3-idle"};
                    for (unsigned k = 0; k < 16; ++k)
                        if (messages[k]) std::fprintf(stderr, " %s %u msgs %.1f ms;", k < sizeof names / sizeof *names ? names[k] : "other", messages[k], busy[k]);
                    std::fprintf(stderr, "\n");
                }
                for (unsigned k = 0; k < 16; ++k) busy[k] = 0, messages[k] = 0;
                cpu_at_start = 0;
            }
        }
        queue::render().pop(h);
        if (presented) {
            g_presented.fetch_add(1);
            queue::notify(g_presented);
            return Rendered::presented;
        }
    }
    serve_exit_download();
    return Rendered::idle;
}

std::uint64_t primitives_drawn() { return g_primitives; }  // another renderer counts its own (PS2_GS_STATS)

// Another renderer's picture memory, for the two dumps below (one thread only: the renderer belongs to the drawing thread).
static void fetch_memory() {
    const Backend *b = queue::active() ? nullptr : backend();
    static State none;
    Extras extras;
    if (b) b->save(none, g_memory, extras);
}

void close_backend() {
    if (!g_backend_open) return;
    g_backend.load()->close();
    g_backend_open = false;
    g_backend.store(nullptr);
}

void dump_region(const char *spec) {
    fetch_memory();
    exit_download();
    unsigned bp = 0, bw = 0, psm = 0, w = 0, h = 0;
    char path[256] = {};
    if (std::sscanf(spec, "%x,%u,%u,%u,%u,%255s", &bp, &bw, &psm, &w, &h, path) != 6) return;
    std::FILE *f = os::open(path, "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (unsigned y = 0; y < h; ++y)
        for (unsigned x = 0; x < w; ++x) {
            const std::uint32_t c = read_pixel(psm, bp, bw, x, y);
            const std::uint8_t px[3] = {static_cast<std::uint8_t>(c), static_cast<std::uint8_t>(c >> 8), static_cast<std::uint8_t>(c >> 16)};
            std::fwrite(px, 1, 3, f);
        }
    std::fclose(f);
}

// PS2_DUMP_VRAM_RAW=<path>: the 4 MB of graphics memory as the program ends, and its hash on the log.
void dump_raw(const char *path) {
    fetch_memory();
    exit_download();
    std::uint64_t h = 1469598103934665603ull;
    for (std::uint32_t i = 0; i < kMemorySize; ++i) h = (h ^ g_memory[i]) * 1099511628211ull;
    std::fprintf(stderr, "[gs] graphics memory hash %016llx\n", static_cast<unsigned long long>(h));
    if (std::FILE *f = os::open(path, "wb")) {
        std::fwrite(g_memory, 1, kMemorySize, f);
        std::fclose(f);
    }
}

void stats() {
    if (const std::string spec = os::env("PS2_DUMP_VRAM"); !spec.empty()) dump_region(spec.c_str());
    if (const std::string raw = os::env("PS2_DUMP_VRAM_RAW"); !raw.empty()) dump_raw(raw.c_str());
#ifdef PS2_GPU
    gpu::stats();
#endif
    std::fprintf(stderr, "[gs] %llu primitives drawn, register writes:", static_cast<unsigned long long>(g_primitives));
    for (int r = 0; r < 128; ++r)
        if (g_writes[r]) std::fprintf(stderr, " %02X:%llu", r, static_cast<unsigned long long>(g_writes[r]));
    std::fprintf(stderr, "\n");
}

}

namespace ps2::gs {

namespace {

std::atomic<std::uint32_t> g_state_done{0};
std::string g_state_error;

// The colour table of the texture in use from g_memory into g_state.clut, for a state whose own is not known.
void reread_clut() {
    const Context &c = g_state.ctx[(g_state.prim >> 9) & 1u];
    const std::uint32_t psm = static_cast<std::uint32_t>(c.tex0 >> 20) & 0x3Fu;
    if ((psm & 7u) == 3u || (psm & 7u) == 4u) read_clut(c.tex0);
}

// What the painter has besides g_state, for a state or another renderer; its picture memory is in g_memory already.
void painter_extras(Extras &e) {
#ifdef PS2_GPU
    if (gpu_on() && !cpu_raster() && (g_state.trxdir & 3u) == 0 && g_transfer.active) {  // the graphics chip's side knows where an upload is
        g_transfer.active = gpu::image_progress(g_transfer.x, g_transfer.y, g_carry, e.part_bytes);
        g_carried = g_transfer.active ? e.part_bytes : 0;
        if (!g_transfer.active) g_transfer.x = g_transfer.y = 0;
    }
#endif
    e.transfer = g_transfer.active && (g_state.trxdir & 3u) < 2;
    e.x = g_transfer.x, e.y = g_transfer.y;
    e.part_bytes = static_cast<std::uint32_t>(g_carried);
    std::memcpy(e.part, g_carry, sizeof e.part);
    e.clut = true;
    std::memcpy(e.clut_cbp, g_clut_cbp, sizeof e.clut_cbp);
}

// The other direction: g_state and g_memory are another renderer's or a state's.
void extras_to_painter(const Extras &e) {
    g_transfer.active = e.transfer;
    g_transfer.x = e.x, g_transfer.y = e.y;
    g_carried = e.part_bytes;
    std::memcpy(g_carry, e.part, sizeof e.part);
    if (!e.clut) reread_clut();
    std::memcpy(g_clut_cbp, e.clut_cbp, sizeof e.clut_cbp);
}

void render_state(ps2::state::Stream &s) {
    // The single-threaded CPU painter reads directly from VRAM. It has no pending draws, download cache or renderer extras.
    if (!s.transient()) flush_and_wait();
    if (!s.transient() && s.loading()) {
        // What was read back from the picture memory of the program that has run on is not the picture memory that is loaded now: the
        // copies kept to answer the next read (and the ranges that are read a frame late) start again, as in a program that was
        // started to load the state.
        {
            std::lock_guard lock(g_cache_mutex);
            g_download_cache.clear();
            g_download_cache_count.store(0, std::memory_order_relaxed);
        }
#ifdef PS2_GPU
        g_seen_ranges.clear();
        g_transfer_stale = false;
#endif
    }
    std::vector<std::uint32_t> vram, clut;
    std::uint32_t scale = 1;
    Extras extras;
    if (!s.transient() && s.saving()) {
        if (const Backend *b = backend()) {
            if (!b->save(g_state, g_memory, extras)) throw std::runtime_error("the renderer gave no state");
            extras_to_painter(extras);
        } else {
#ifdef PS2_GPU
            if (gpu_on()) {
                gpu::download(g_memory);
                gpu::read_state(vram, scale, clut);
                if (!cpu_raster()) std::copy_n(clut.begin(), std::min<std::size_t>(clut.size(), 512), g_state.clut);
            }
#endif
            painter_extras(extras);
        }
        g_transfer.mark = kMarked | kMarkClut | (g_field_read_early ? kMarkEarly : 0u);
        g_transfer.cbp = ((g_clut_cbp[0] + 1) & 0x7FFFu) | ((g_clut_cbp[1] + 1) & 0x7FFFu) << 16;
    }
    s.pod(g_state);
    if (!s.transient()) ++g_setup_generation;
    s.pod(g_pmode);
    s.pod(g_smode1);
    s.pod(g_smode2);
    s.pod(g_srfsh);
    s.pod(g_synch1);
    s.pod(g_synch2);
    s.pod(g_syncv);
    s.pod(g_dispfb);
    s.pod(g_display);
    s.pod(g_extbuf);
    s.pod(g_extdata);
    s.pod(g_extwrite);
    s.pod(g_bgcolor);
    s.pod(g_csr);
    s.pod(g_imr);
    s.pod(g_busdir);
    s.pod(g_siglblid);
    if (s.transient() || s.version() >= 9) s.pod(g_finish_pending);
    else g_finish_pending = 0;
    if (!s.transient() && s.loading()) g_finish_queued = 0;   // a file keeps only the event that is on its way
    s.pod(g_primitives);
    s.pod(g_odd_field);
    s.pod(g_transfer);
    s.pod(g_carry);
    s.size(g_carried);
    s.pages(g_memory, kMemorySize);
    if (s.transient()) {
        // Keep the exact transfer (including partial reads), field timing and interrupt queue. The file format
        // reconstructs some of these from renderer-independent metadata and discards the rest.
        s.pod(g_finish_queued);
        s.pod(g_path1_drawing);
        s.pod(g_field_read_early);
        s.pod(g_vblank_at);
        s.pod(g_clut_cbp);
        s.pod(g_shadow);
        s.pod(g_shadow_download);
        s.pod(g_setup_generation);
        s.pod(g_writes);
        s.pod(trace::g_frame);
        s.pod(trace::g_number);
        s.pod(trace::g_path);
        s.pod(raster::g_probe);
        return;
    }
    s.pod(scale);
    s.vec(vram);
    s.vec(clut);
    if (s.loading()) {
        const bool marked = (g_transfer.mark & 0xFFFF0000u) == kMarked;
        const auto any = [](std::uint32_t word) { return word != 0; };
        if (clut.size() >= 512) std::copy_n(clut.begin(), 512, g_state.clut);
        // an older state: the painter's has the table, PCSX2's renderer's had none (all zero)
        extras.clut = marked ? (g_transfer.mark & kMarkClut) != 0 : std::any_of(std::begin(g_state.clut), std::end(g_state.clut), any);
        for (int i = 0; i < 2; ++i) extras.clut_cbp[i] = marked ? ((g_transfer.cbp >> (i * 16)) & 0x7FFFu) - 1 : Extras::kNoCbp;
        extras.transfer = g_transfer.active;
        extras.x = g_transfer.x, extras.y = g_transfer.y;
        extras.part_bytes = static_cast<std::uint32_t>(g_carried);
        std::memcpy(extras.part, g_carry, sizeof extras.part);
        g_field_read_early = marked && (g_transfer.mark & kMarkEarly);
        if (!backend_on()) extras_to_painter(extras);
    }
#ifdef PS2_GPU
    if (s.loading() && gpu_on()) {
        if (vram.empty()) {
            vram.resize(kMemorySize / 4);
            std::memcpy(vram.data(), g_memory, kMemorySize);
            clut.assign(g_state.clut, g_state.clut + 512);
            scale = 1;
        }
        gpu::write_state(vram, scale, clut);
        if (extras.transfer && (g_state.trxdir & 3u) == 0 && (g_transfer.mark & 0xFFFF0000u) == kMarked) gpu::image_resume(g_state, extras.x, extras.y, extras.part, extras.part_bytes);
    }
#endif
    if (const Backend *b = s.loading() ? backend() : nullptr) b->load(g_state, g_memory, extras);
}

std::atomic<std::uint32_t> g_renderer_done{0};
std::string g_renderer_error;

// A long stop of the drawing thread with the window still answering, where the host offers that (Windows).
void while_busy(const std::function<void()> &work) {
    if (g_options.while_busy) g_options.while_busy(work);
    else work();
}

bool window_to_painter() {
#ifdef PS2_GPU
    if (!g_window.known) return true;
    const gpu::SurfaceTarget target{static_cast<gpu::SurfaceTarget::Kind>(g_window.kind), g_window.display, g_window.window, g_window.surface, g_window.selector, g_window.width, g_window.height};
    return gpu::attach_surface(target);
#else
    return !g_window.known;
#endif
}

// The state in g_state, g_memory and `extras` into the painter that has just been opened.
void fill_painter(const Extras &extras) {
    extras_to_painter(extras);
    ++g_setup_generation;
#ifdef PS2_GPU
    g_seen_ranges.clear();
    g_transfer_stale = false;
    if (!gpu_on()) return;
    std::vector<std::uint32_t> vram(kMemorySize / 4);
    std::memcpy(vram.data(), g_memory, kMemorySize);
    gpu::write_state(vram, 1, std::vector<std::uint32_t>(g_state.clut, g_state.clut + 512));
    if (extras.transfer && (g_state.trxdir & 3u) == 0) gpu::image_resume(g_state, extras.x, extras.y, extras.part, extras.part_bytes);
#endif
}

bool open_for_window(std::uint32_t scale) {
    if (g_window.known && !g_offered->set_window(g_window.kind, g_window.display, g_window.window, g_window.surface, g_window.width, g_window.height)) return false;
    return open_offered(scale);
}

// On the drawing thread, between two frames. The new renderer is opened before the old one is given up, except for the window, which takes
// only one swap chain.
bool change_renderer(bool other, std::string &why) {
    if (!g_offered) {
        why = "this program has only one renderer";
        return false;
    }
    if (other == backend_on()) return true;
    if (g_options.run_ahead || g_options.netplay_enabled) {
        why = "rollback and run-ahead use the software renderer";
        return false;
    }
    const auto start = std::chrono::steady_clock::now();
    Extras extras;
    flush_and_wait();
    if (other) {
#ifdef PS2_GPU
        if (gpu_on() && (cpu_raster() || !gpu::can_suspend())) {
            why = "the graphics switches of this run keep the classic renderer";
            return false;
        }
        std::vector<std::uint32_t> vram, clut;
        std::uint32_t at_scale = 1;
        if (gpu_on()) {
            gpu::download(g_memory);
            gpu::read_state(vram, at_scale, clut);
            std::copy_n(clut.begin(), std::min<std::size_t>(clut.size(), 512), g_state.clut);
            vram = {};
        }
#endif
        painter_extras(extras);
#ifdef PS2_GPU
        if (gpu_on()) gpu::detach_surface();
#endif
        const std::uint32_t now_at = video_scale();
        if (!open_for_window(g_scale_beyond && now_at == 4 ? g_scale_beyond : now_at)) {
            why = std::string(g_offered->name) + "'s renderer could not start";
            set_video_scale(now_at);
            if (!window_to_painter()) std::fprintf(stderr, "[gs] the painter did not get the window back: no picture until the next start\n");
            return false;
        }
        g_backend.store(g_offered);
        g_backend_vsynced = false;
        g_offered->load(g_state, g_memory, extras);
#ifdef PS2_GPU
        if (gpu_on()) gpu::suspend();
#endif
    } else {
        if (!g_backend_open) {  // chosen, but nothing was drawn yet
            why = "the renderer is not open yet";
            return false;
        }
        if (!g_offered->save(g_state, g_memory, extras)) {
            why = "the renderer gave no state";
            return false;
        }
        const std::uint32_t asked = video_scale();
        g_scale_beyond = asked > 4 ? asked : 0;
        const std::uint32_t scale = std::min(asked, 4u);
#ifdef PS2_GPU
        bool ready = false;
        while_busy([&] { ready = gpu::suspended() ? gpu::resume(scale) : gpu::init(gpu::Mode::primary, scale); });
        if (!ready) {
            set_video_scale(asked);
            why = "the classic renderer could not start";
            return false;
        }
#endif
        g_offered->close();
        g_backend_open = false;
        g_backend.store(nullptr);
        if (!window_to_painter()) {
            why = "the classic renderer did not get the window";
#ifdef PS2_GPU
            gpu::suspend();
#endif
            if (open_for_window(asked)) {
                g_backend.store(g_offered);
                g_offered->load(g_state, g_memory, extras);
            }
            return false;
        }
        fill_painter(extras);
        set_video_scale(scale);
    }
    gif::renderer_changed(other);
    std::fprintf(stderr, "[gs] frame %llu: %s draws from here on (%ux), changed in %.0f ms\n", static_cast<unsigned long long>(frame_count()),
                 other ? (std::string(g_offered->name) + "'s renderer").c_str() : "the painter", video_scale(),
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    return true;
}

}

static bool g_renderer_ok = false;

static void serve_renderer(bool other) {
    g_renderer_ok = change_renderer(other, g_renderer_error);
    g_renderer_done.fetch_add(1);
    queue::notify(g_renderer_done);
}

bool use_backend(bool other, std::string &why) {
#ifdef PS2_GPU
    trip::resolve([](const trip::Armed &) { return true; });  // a depth download that only the old renderer holds
#endif
    g_renderer_error.clear();
    if (queue::active()) {
        const std::uint32_t seen = g_renderer_done.load();
        queue::post(queue::kRenderer, other, 0, nullptr, 0);
        while (g_renderer_done.load() == seen) queue::wait(g_renderer_done, seen, queue::Wait::State);
    } else {
        serve_renderer(other);
    }
    why = g_renderer_error;
    if (!g_renderer_ok) std::fprintf(stderr, "[gs] the renderer stays: %s\n", why.c_str());
    return g_renderer_ok;
}

void serve_state(const void *payload) {
    std::uintptr_t target;
    std::memcpy(&target, payload, sizeof target);
    try {
        render_state(*reinterpret_cast<ps2::state::Stream *>(target));
    } catch (const std::exception &e) {
        g_state_error = e.what();
    }
    g_state_done.fetch_add(1);
    queue::notify(g_state_done);
}

void state(ps2::state::Stream &s) {
    s.tag("gs");
    if (s.transient() && (queue::active() || queue::vu_active() || gpu_on() || backend_on()))
        throw std::runtime_error("snapshots require single-threaded software rendering");
    if (!queue::active()) {
        render_state(s);
        return;
    }
    g_state_error.clear();
    const std::uint32_t seen = g_state_done.load();
    const std::uintptr_t target = reinterpret_cast<std::uintptr_t>(&s);
    queue::post(queue::kState, 0, 0, &target, sizeof target);
    while (g_state_done.load() == seen) queue::wait(g_state_done, seen, queue::Wait::State);
    if (!g_state_error.empty()) throw std::runtime_error(g_state_error);
}

}

namespace ps2 {
void set_debug_text(bool on) { ps2::gs::sjis::g_debug_text.store(on, std::memory_order_relaxed); }
void set_wet_look(float amount, const float *capsules, int count) {
    std::lock_guard<std::mutex> hold(ps2::gs::rdfilter::g_wet_lock);
    ps2::gs::rdfilter::g_wet_amount = amount;
    ps2::gs::rdfilter::g_wet_caps.assign(capsules, capsules + 8 * std::max(count, 0));
    ps2::gs::rdfilter::g_wet_age = 0;
}
void set_wet_look_others(float amount, const float *capsules, int count) {
    std::lock_guard<std::mutex> hold(ps2::gs::rdfilter::g_wet_lock);
    ps2::gs::rdfilter::g_wet_others_amount = amount;
    ps2::gs::rdfilter::g_wet_others.assign(capsules, capsules + 8 * std::max(count, 0));
}
void set_fog(int mode) { if (mode != ps2::gs::g_fog_mode.load(std::memory_order_relaxed)) ps2::gs::make_fog_lut(std::clamp(mode, 0, 2)); }
int fog() { return ps2::gs::g_fog_mode.load(std::memory_order_relaxed); }
void set_lamp_shadows(bool on) { ps2::gs::handlamp::g_shadows = on ? 1 : 0; }
bool lamp_shadows() { return ps2::gs::handlamp::g_shadows.load() != 0; }
void set_hand_light(int mode) { ps2::gs::handlamp::g_mode = mode ? 1 : 0; }
int hand_light() { return ps2::gs::handlamp::g_mode.load(); }
void gs::hand_lamps(const float *data, int n) {
    if (gs::queue::active()) gs::queue::post(gs::queue::kHandLamp, static_cast<std::uint32_t>(n), 0, data, static_cast<std::uint32_t>(n) * 4u);
    else gs::handlamp::take(data, n);
}
void set_debug_view(int view) { ps2::gs::rdfilter::g_debug_view = std::clamp(view, 0, 3); }
int debug_view() { return ps2::gs::rdfilter::g_debug_view.load(); }
void set_ambient_occlusion(int level) { ps2::gs::rdfilter::g_ao.store(std::clamp(level, 0, 3), std::memory_order_relaxed); }
void set_title_row(int state) { ps2::gs::titlelist::g_state.store(std::clamp(state, 0, 3), std::memory_order_relaxed); }   // v0.10.42
void set_post_effect(int which, int value) { if (which >= 0 && which < ps2::gs::rdfilter::kPostEffects) ps2::gs::rdfilter::g_post[which].store(std::max(value, 0), std::memory_order_relaxed); }
int post_effect(int which) { return which >= 0 && which < ps2::gs::rdfilter::kPostEffects ? ps2::gs::rdfilter::g_post[which].load(std::memory_order_relaxed) : 0; }
bool far_shares(float (&all)[16], float (&top)[16]) {
#ifdef PS2_GPU
    if (ps2::gs::gpu_on()) return ps2::gs::gpu::far_shares(all, top), true;
#endif
    return false;
}
void set_rain(const float *v) {
    for (int i = 0; i < 11; ++i) { std::uint32_t b; std::memcpy(&b, &v[i], 4); ps2::gs::rdfilter::g_rain[i].store(b, std::memory_order_relaxed); }
}
void set_post_view(const float back[16], const float hero[5], float seconds, float horizon) {
#ifdef PS2_GPU
    using namespace ps2::gs::rdfilter;
    std::lock_guard<std::mutex> hold(g_post_view_lock);
    std::memcpy(g_post_view.back, back, 64), std::memcpy(g_post_view.hero, hero, 20);
    g_post_view.seconds = seconds, g_post_view.horizon = horizon, g_post_view.set = true;
#else
    (void)back, (void)hero, (void)seconds, (void)horizon;
#endif
}
int ambient_occlusion() { return ps2::gs::rdfilter::g_ao.load(std::memory_order_relaxed); }
void set_game_filter_pass(int mode) { ps2::gs::rdfilter::g_mode.store(mode ? 1 : 0, std::memory_order_relaxed); }
int game_filter_pass() { return ps2::gs::rdfilter::g_mode.load(std::memory_order_relaxed); }
std::int64_t ms_since_cinema_bars() {
    ps2::gs::g_watch_bars.store(true, std::memory_order_relaxed);
    const std::int64_t at = ps2::gs::g_bars_ms.load(std::memory_order_relaxed);
    return at ? ps2::gs::now_ms() - at : 1000000;
}
void set_bar_opacity(unsigned percent) { ps2::gs::g_bar_opacity.store(static_cast<int>(std::min(percent, 100u)), std::memory_order_relaxed); }
void set_ui_boxes(bool on) { ps2::gs::ui::g_on.store(on, std::memory_order_relaxed); }
// rawdanger-recomp (v0.10.5): frame generation. The emulation side tells, in order with the drawing, that a game step began and
// which world-to-screen matrix the pictures before it were drawn with.
void frame_step(const float *data, int n) {
#ifdef PS2_GPU
    if (!ps2::gs::gpu::motion_wanted() || n < 16) return;
    if (ps2::gs::queue::active()) ps2::gs::queue::post(ps2::gs::queue::kInterpMark, static_cast<std::uint32_t>(n), 0, data, static_cast<std::uint32_t>(n) * 4u);
    else ps2::gs::interp_step(data, n);
#else
    (void)data, (void)n;
#endif
}
void set_frame_generation(int mode) {
#ifdef PS2_GPU
    ps2::gs::gpu::set_frame_generation(mode);
#endif
    ps2::gs::ui::g_for_frames.store(mode > 0 || temporal_aa(), std::memory_order_relaxed);
}
// v0.10.73: temporal anti-aliasing (gpu.cpp taa)
void set_temporal_aa(bool on) {
#ifdef PS2_GPU
    ps2::gs::gpu::set_temporal_aa(on);
#endif
    ps2::gs::ui::g_for_frames.store(on || frame_generation() > 0, std::memory_order_relaxed);
}
bool temporal_aa() {
#ifdef PS2_GPU
    return ps2::gs::gpu::temporal_aa();
#else
    return false;
#endif
}
bool motion_wanted() {
#ifdef PS2_GPU
    return ps2::gs::gpu::motion_wanted();
#else
    return false;
#endif
}
void set_temporal_aa_debug(int view, int hold, bool aside) {
#ifdef PS2_GPU
    ps2::gs::gpu::set_temporal_aa_debug(view, hold, aside);
#else
    (void)view, (void)hold, (void)aside;
#endif
}
void temporal_aa_debug(int &view, int &hold, bool &aside) {
    view = 0, hold = 16, aside = true;
#ifdef PS2_GPU
    ps2::gs::gpu::temporal_aa_debug(view, hold, aside);
#endif
}
int frame_generation() {
#ifdef PS2_GPU
    return ps2::gs::gpu::frame_generation();
#else
    return 0;
#endif
}
// rawdanger-recomp (v0.10.29): an upload kept for the window (gs.cpp, keep): the canvas of block `bp` (index or colour per pixel)
bool kept_upload(std::uint32_t bp, std::uint32_t bw, std::uint32_t &psm, std::uint32_t &width, std::uint32_t &height, std::vector<std::uint32_t> &px,
                 std::uint64_t *serial) {
    std::lock_guard<std::mutex> lock(ps2::gs::keep::g_mutex);
    const auto it = ps2::gs::keep::g_canvas.find(static_cast<std::uint64_t>(bp) << 8 | (bw & 0x3Fu));
    if (it == ps2::gs::keep::g_canvas.end() || it->second.px.empty()) return false;
    psm = it->second.psm, width = it->second.width, height = it->second.height, px = it->second.px;
    if (serial) *serial = it->second.serial;
    return true;
}
// rawdanger-recomp (v0.10.29): the dynamic HUD's visibility, 0 to 1 (gs.cpp, hudfade)
void set_hud_fade(float visible) { ps2::gs::hudfade::g_alpha.store(static_cast<int>(std::clamp(visible, 0.0f, 1.0f) * 128.0f + 0.5f), std::memory_order_relaxed); }
bool hud_fade_known() { return ps2::gs::hudfade::known(); }
// v0.10.29: the HUD keeps its 4:3 shape when the picture is shown 16:9
std::uint32_t hud_draws_take() { return ps2::gs::hudfade::g_drawn.exchange(0, std::memory_order_relaxed); }
void set_hud_aspect(bool on) { ps2::gs::hudaspect::g_on.store(on ? 1 : 0, std::memory_order_relaxed); }
#ifdef PS2_GPU
void set_fps_limit(int fps) { ps2::gs::gpu::set_fps_limit(fps); }
void set_frame_generation_objects(bool on) { ps2::gs::gpu::set_frame_generation_objects(on); }
void set_frame_generation_hud_mask(bool on) { ps2::gs::gpu::set_frame_generation_hud_mask(on); }
void set_frame_generation_fill_before(bool on) { ps2::gs::gpu::set_frame_generation_fill_before(on); }
bool frame_generation_fill_before() { return ps2::gs::gpu::frame_generation_fill_before(); }
bool frame_generation_hud_mask() { return ps2::gs::gpu::frame_generation_hud_mask(); }
bool frame_generation_objects() { return ps2::gs::gpu::frame_generation_objects(); }
int fps_limit() { return ps2::gs::gpu::fps_limit(); }
void set_paced_threads(bool on) { ps2::gs::gpu::set_paced_threads(on); }
bool paced_presents() { return ps2::gs::gpu::paced(); }
bool present_paced() { return ps2::gs::gpu::has_surface() && ps2::gs::gpu::present_paced(); }
void paced_counts(std::uint64_t &made, std::uint64_t &taken) { ps2::gs::gpu::paced_counts(made, taken); }
void set_frame_generation_view(int view) { ps2::gs::gpu::set_frame_generation_view(view); }
int frame_generation_view() { return ps2::gs::gpu::frame_generation_view(); }
void set_frame_generation_log(bool on) { ps2::gs::gpu::set_frame_generation_log(on); }
bool frame_generation_log() { return ps2::gs::gpu::frame_generation_log(); }
void dump_presents(const char *base, int count) { ps2::gs::gpu::dump_presents(base ? base : "", count); }
void set_frame_generation_objects_list(bool on) { ps2::gs::motion::g_list.store(on, std::memory_order_relaxed); }
bool frame_generation_objects_list() { return ps2::gs::motion::g_list.load(std::memory_order_relaxed); }
#else
void set_frame_generation_objects_list(bool) {}
bool frame_generation_objects_list() { return false; }
void set_fps_limit(int) {}
void set_frame_generation_objects(bool) {}
void set_frame_generation_hud_mask(bool) {}
void set_frame_generation_fill_before(bool) {}
bool frame_generation_fill_before() { return false; }
bool frame_generation_hud_mask() { return false; }
bool frame_generation_objects() { return false; }
int fps_limit() { return 60; }
void set_paced_threads(bool) {}
bool paced_presents() { return false; }
bool present_paced() { return false; }
void paced_counts(std::uint64_t &made, std::uint64_t &taken) { made = taken = 0; }
void set_frame_generation_view(int) {}
int frame_generation_view() { return 0; }
void set_frame_generation_log(bool) {}
bool frame_generation_log() { return false; }
void dump_presents(const char *, int) {}
#endif
}
