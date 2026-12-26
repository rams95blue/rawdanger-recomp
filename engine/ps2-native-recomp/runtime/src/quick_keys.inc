// The quick keys of a window run: F5 saves a state, F8 loads the newest one, F9 writes a problem report (docs/play-keys.md).
//
// This is not a header of its own. system.cpp includes it once, inside namespace ps2, after the machine state code it uses
// (machine_state, g_frames, g_options); it is kept in a file apart only because system.cpp is long. Everything here that is not
// in namespace quick is the small public interface declared at the end of ps2/system.hpp.
//
// Who does what. The window thread only sets a request (quick_request) and shows the answer (quick_notice). The emulation thread
// does the work at the first frame boundary after the request, the same safe point `--save-state` uses (a request makes vblank
// ask for it, run() serves it): it serializes the machine into memory, which is the only part that must stand still. The files
// are written by a worker thread, so a save costs the game the time of the serializing (about a tenth of a second for God of War
// II), not the time of the disk. The picture of a report is read back by the thread that draws, at its next present.

namespace quick {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr std::size_t kKeepQuick = 20;           // quick saves kept in the states folder
constexpr std::size_t kReportLines = 300;        // lines of the log in a report
constexpr unsigned kSave = 1, kLoad = 2, kReport = 4, kHang = 8;  // kHang: only for tests, see test_keys()
constexpr unsigned kRecord = 128;   // (v0.10.31: upstream took 16 to 64)
constexpr unsigned kPictures = 256;               // rawdanger-recomp v0.10.13: tests only: the next 6 presents saved (PS2_TEST_KEYS N:pictures)                 // rawdanger-recomp v0.10.11: F9 starts a recording, F9 again stops it
constexpr unsigned kWide = 16, kNarrow = 32;    // only for tests: widescreen on / off (set_widescreen), see test_keys()
constexpr unsigned kRenderer = 64;              // the other renderer
constexpr std::int64_t kGiveUpMs = 4000;         // a request the emulation has not answered in this time is dropped (the game hangs)

std::atomic<unsigned> g_requests{0};
std::atomic<std::int64_t> g_asked_at{0};         // when the oldest unanswered request was made
const Clock::time_point g_started = Clock::now();
std::size_t g_size_hint = 48u << 20;             // size of the last state, so the next one does not grow its buffer step by step

std::int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count(); }

// ---- messages for the player ----

std::mutex g_notice_lock;
QuickNotice g_notice;
bool g_notice_fresh = false;

void notice(int kind, const std::string &text) {
    {
        std::lock_guard<std::mutex> hold(g_notice_lock);
        g_notice = {text, kind};
        g_notice_fresh = true;
    }
    std::fprintf(stderr, "[keys] %s\n", text.c_str());
}

// ---- frame times, for the speed line of a report ----

constexpr std::size_t kRing = 1024;
std::atomic<std::int64_t> g_frame_ns[kRing];
std::atomic<std::uint64_t> g_frame_n{0};

void note_frame() {
    const std::uint64_t n = g_frame_n.load(std::memory_order_relaxed);
    g_frame_ns[n % kRing].store(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(), std::memory_order_relaxed);
    g_frame_n.store(n + 1, std::memory_order_release);
}

// frames a second over the last `seconds` seconds up to now (less when the game has run for a shorter time); also how long ago the
// last frame was, which is long when the game hangs
double recent_fps(double seconds, double &last_frame_ago) {
    const std::int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
    const std::uint64_t n = g_frame_n.load(std::memory_order_acquire);
    last_frame_ago = 0.0;
    if (!n) return 0.0;
    last_frame_ago = static_cast<double>(now - g_frame_ns[(n - 1) % kRing].load(std::memory_order_relaxed)) / 1e9;
    std::uint64_t count = 0;
    while (count < n && count < kRing && static_cast<double>(now - g_frame_ns[(n - 1 - count) % kRing].load(std::memory_order_relaxed)) < seconds * 1e9) ++count;
    const double span = std::min(seconds, std::chrono::duration<double>(Clock::now() - g_started).count());
    return span > 0.0 ? static_cast<double>(count) / span : 0.0;
}

// ---- where things go ----

// One folder holds the three kinds of files: states\, reports\ and logs\. Next to the memory card file, since every way of
// starting a game passes --memcard (the app's Play button, the desktop shortcut, play.py), so a card and its saves stay together
// and each game has its own. Without a card: in the game folder, else next to the program. --quick-dir names it explicitly.
fs::path base_dir() {
    fs::path base;
    if (!g_options.quick_dir.empty()) base = os::path(g_options.quick_dir);
    else if (!g_options.memcard_path.empty()) base = os::path(g_options.memcard_path).parent_path();
    else if (!g_options.game_dir.empty()) base = os::path(g_options.game_dir);
    else if (!g_options.program_path.empty()) base = os::path(g_options.program_path).parent_path();
    if (base.empty()) base = ".";
    std::error_code error;
    const fs::path full = fs::absolute(base, error);
    return error ? base : full.lexically_normal();
}

fs::path states_dir() { return base_dir() / "states"; }
fs::path reports_dir() { return base_dir() / "reports"; }

std::string stamp() {
    const std::time_t t = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    char text[32];
    std::strftime(text, sizeof text, "%Y-%m-%d_%H-%M-%S", &local);
    return text;
}

std::string frame_text() {
    char text[32];
    std::snprintf(text, sizeof text, "f%06llu", static_cast<unsigned long long>(g_frames));
    return text;
}

fs::path with_suffix(fs::path p, const char *suffix) {
    p += suffix;
    return p;
}

// ---- files ----

// The finished file appears in one step (os::replace_file in ps2/os.hpp): the bytes go to "<file>.tmp", are forced to the disk, and
// the finished file then replaces the target, with a few retries when a virus scanner holds it for a moment. A reader (F8, another
// program) never sees half a file, and a crash in the middle leaves no broken state behind.
bool write_whole(const fs::path &target, const void *data, std::size_t size, std::string &why) {
    return os::replace_file(os::utf8(target), data, size, &why);
}

bool read_whole(const fs::path &file, std::vector<std::uint8_t> &out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), {});
    return true;
}

std::string megabytes(std::size_t bytes) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1f MB", static_cast<double>(bytes) / 1048576.0);
    return text;
}

// One thread that writes the files, in the order they were handed over.
class Worker {
public:
    ~Worker() { stop(); }
    void post(std::function<void()> job) {
        std::lock_guard<std::mutex> hold(m_);
        if (!thread_.joinable()) thread_ = std::thread([this] { loop(); });
        jobs_.push_back(std::move(job));
        wake_.notify_one();
    }
    // waits until everything handed over so far is written
    bool drain(int ms) {
        std::unique_lock<std::mutex> hold(m_);
        return idle_.wait_for(hold, std::chrono::milliseconds(ms), [this] { return jobs_.empty() && !busy_; });
    }
    void stop() {
        {
            std::lock_guard<std::mutex> hold(m_);
            stop_ = true;
            wake_.notify_all();
        }
        if (thread_.joinable()) thread_.join();
    }

private:
    void loop() {
        std::unique_lock<std::mutex> hold(m_);
        for (;;) {
            wake_.wait(hold, [this] { return stop_ || !jobs_.empty(); });
            if (jobs_.empty()) return;
            std::function<void()> job = std::move(jobs_.front());
            jobs_.pop_front();
            busy_ = true;
            hold.unlock();
            try {
                job();
            } catch (const std::exception &e) {
                std::fprintf(stderr, "[keys] a file could not be written: %s\n", e.what());
            }
            hold.lock();
            busy_ = false;
            idle_.notify_all();
        }
    }
    std::mutex m_;
    std::condition_variable wake_, idle_;
    std::deque<std::function<void()>> jobs_;
    std::thread thread_;
    bool busy_ = false, stop_ = false;
};

Worker &worker() {
    static Worker w;
    return w;
}

// The machine can only be written out between two interrupt handlers of the game (state.cpp in kernel.cpp says so). A frame boundary
// is that almost always; when it is not, the key is tried again at the next frame, for a second.
constexpr int kTries = 60;
int g_tries[4] = {};   // save, load, report, record (v0.10.11)

enum class Serialized { done, busy, failed };

Serialized serialize(state::Writer &w, std::string &why) {
    w.out.clear();
    w.out.reserve(g_size_hint);
    try {
        machine_state(w);
    } catch (const std::exception &e) {
        why = e.what();
        return why.find("interrupt handler") != std::string::npos ? Serialized::busy : Serialized::failed;
    }
    g_size_hint = w.out.size() + (1u << 20);
    return Serialized::done;
}

// true when the key has to be tried again at the next frame
bool retry_later(unsigned bit, int slot) {
    if (++g_tries[slot] >= kTries) return false;
    g_requests.fetch_or(bit);
    return true;
}

// ---- recording and replaying the controller ports (docs/replay.md) ----
//
// A window run writes down, for every frame in which the pad state the game gets changes, the state of the port (buttons, the four
// stick values, the pressure of L2 and R2, plugged in or not), and every kCheckEvery frames a checkpoint: a hash of what the game has
// done so far. The file is text, one line each, next to the quick save it began from (<state>.inputs). A replay (--replay) gives the
// game the same pad states at the same frames, and compares each checkpoint; the first one that differs says where the game went
// another way. Only the emulation thread touches this; the host's keys reach it through latch_pads in system.cpp, which is what makes
// a window run the same as a headless one (the game gets the host's state at the frame boundary, not at some moment inside a frame).
//
// What a checkpoint covers: kSlices slices of the EE memory, one slice per frame in turn (the whole memory within kSlices frames, at
// about 0.1 ms a frame: measured 90 us for a slice of 512 KB), the scratchpad, the main registers of the CPU, the frame number and the emulated time. Everything chains: a
// checkpoint also holds all the ones before it.

constexpr unsigned kCheckEvery = 15;
constexpr unsigned kSlices = 64;
unsigned g_slices = kSlices;  // a replay uses the recording's own number
constexpr int kFlushEvery = 60;        // frames; the file is written this often, so a crash loses at most a second
constexpr std::size_t kKeepRuns = 10;  // run_*.inputs files kept

constexpr std::uint64_t kMul = 0x9E3779B97F4A7C15ull;

std::uint64_t mix(std::uint64_t h, std::uint64_t v) {
    h = (h ^ v) * kMul;
    return h ^ (h >> 29);
}

// four independent lanes (a multiply each) so that a slice of memory costs a fraction of a millisecond
std::uint64_t hash_bytes(const void *data, std::size_t bytes) {
    const std::uint8_t *p = static_cast<const std::uint8_t *>(data);
    std::uint64_t h[4] = {1, 2, 3, 4};
    std::size_t i = 0;
    for (; i + 32 <= bytes; i += 32) {
        std::uint64_t w[4];
        std::memcpy(w, p + i, 32);
        for (int k = 0; k < 4; ++k) {
            h[k] = (h[k] ^ w[k]) * kMul;
            h[k] ^= h[k] >> 31;
        }
    }
    std::uint64_t r = bytes;
    for (; i < bytes; ++i) r = mix(r, p[i]);
    return mix(mix(mix(mix(r, h[0]), h[1]), h[2]), h[3]);
}

std::uint64_t frame_digest() {
    const std::size_t slice = kRamSize / g_slices;
    std::uint64_t d = hash_bytes(g_ram + (g_frames % g_slices) * slice, slice);
    d = mix(d, hash_bytes(g_spr, kScratchpadSize));
    d = mix(d, hash_bytes(g_cpu.r, sizeof g_cpu.r));
    d = mix(d, hash_bytes(&g_cpu.hi, sizeof g_cpu.hi));
    d = mix(d, hash_bytes(&g_cpu.lo, sizeof g_cpu.lo));
    d = mix(d, hash_bytes(g_cpu.f, sizeof g_cpu.f));
    d = mix(d, g_cpu.sa);
    d = mix(d, g_cpu.pc & ~kUnwind);
    d = mix(d, now());
    return mix(d, g_frames);
}

struct Recorder {
    std::FILE *file = nullptr;
    std::string buffer;
    fs::path path;
    fs::path state;  // the quick save it began from, empty for the power-on
    PadSample last[kPads];
    bool first = true;
    std::uint64_t chain = 0;
    std::uint64_t began = 0;
    int unflushed = 0;
    std::uint64_t last_frame = 0;  // the newest frame in the file (a quick load changes g_frames before the recording ends)
};
Recorder g_rec;

void rec_flush() {
    if (!g_rec.file) return;
    if (!g_rec.buffer.empty()) std::fwrite(g_rec.buffer.data(), 1, g_rec.buffer.size(), g_rec.file);
    g_rec.buffer.clear();
    std::fflush(g_rec.file);
    g_rec.unflushed = 0;
}

void record_stop() {
    if (!g_rec.file) return;
    g_rec.buffer += "e " + std::to_string(g_rec.last_frame) + "\n";
    rec_flush();
    std::fclose(g_rec.file);
    g_rec.file = nullptr;
}

// Where the memory card of a recording is. The card is part of what the game sees (it reads it at the start and at every save), so a
// replay needs the card as it was when the recording began: `state` is the copy beside the quick save that the recording began with
// (F5 writes it, <state>.ps2); `own` is a copy of the card at this moment, written beside the recording (<recording>.ps2) - the start of a
// run, and a quick load, which leaves the card as it is and so does not go back to the copy beside the state.
enum class CardAt { own, state };

void record_start(const fs::path &file, const fs::path &state, CardAt card_at) {
    record_stop();
    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    g_rec.file = os::open(os::utf8(file), "wb");
    if (!g_rec.file) {
        std::fprintf(stderr, "[replay] cannot write the recording %s\n", os::utf8(file).c_str());
        return;
    }
    g_rec.path = file;
    g_rec.state = state;
    g_rec.first = true;
    g_rec.chain = 0;
    g_rec.began = g_frames;
    g_rec.last_frame = g_frames;
    g_rec.buffer = "ps2-inputs 1\ncheck-every " + std::to_string(kCheckEvery) + " slices " + std::to_string(kSlices) + "\n";
    g_rec.buffer += std::string("pal ") + (g_options.pal ? "1" : "0") + "\n";
    if (!g_options.program_path.empty()) g_rec.buffer += "program " + g_options.program_path + "\n";
    if (g_options.disc_program) g_rec.buffer += "disc-program 1\n";
    if (!g_options.game_dir.empty()) g_rec.buffer += "game-dir " + g_options.game_dir + "\n";
    if (!g_options.disc_path.empty()) g_rec.buffer += "disc " + g_options.disc_path + "\n";
    if (state.empty()) g_rec.buffer += "start power-on frame 0\n";
    else g_rec.buffer += "start state " + os::utf8(state.filename()) + " frame " + std::to_string(g_frames) + "\n";
    g_rec.buffer += "recorded " + stamp() + "\n";
    if (g_options.rtc_epoch) g_rec.buffer += "rtc " + std::to_string(g_options.rtc_epoch) + "\n";
    g_rec.buffer += pace::line_of(kernel::pace_setting()) + "\n";  // how the game is held (ps2/pace.hpp); a replay holds it the same way
    const char *card_line = "card none\n";
    if (!g_options.memcard_path.empty()) {
        if (card_at == CardAt::state) {
            card_line = "card state\n";
        } else {
            std::vector<std::uint8_t> card;
            if (memory_card_image(card, true)) {
                card_line = "card file\n";
                worker().post([copy = with_suffix(file, ".ps2"), card = std::move(card)]() {
                    std::string why;
                    if (!write_whole(copy, card.data(), card.size(), why)) std::fprintf(stderr, "[replay] the card copy of the recording was not written: %s\n", why.c_str());
                });
            }
        }
    }
    g_rec.buffer += card_line;
    rec_flush();
    std::fprintf(stderr, "[replay] recording the pad from frame %llu into %s\n", static_cast<unsigned long long>(g_frames), os::utf8(file).c_str());
}

// ---- the replay ----

struct Replay {
    bool active = false;
    bool first = true;
    bool finished = false;
    int status = 4;  // see replay_status()
    std::uint64_t began = 0;
    std::uint64_t end = 0;
    std::uint64_t checked = 0;
    std::uint64_t last_good = 0;
    std::uint64_t first_bad = 0;  // --replay-continue: the checkpoint where the game first went another way, 0 until then
    std::uint64_t chain = 0;
    std::map<std::uint64_t, std::vector<std::pair<int, PadSample>>> pads;
    std::map<std::uint64_t, std::uint32_t> checks;
};
Replay g_rep;

void replay_end(int status, const std::string &why) {
    g_rep.status = status;
    g_rep.finished = true;
    halt(why);
}

// the pad states of this frame (system.cpp, latch_pads)
void pads_hook(PadSample (&pads)[kPads], unsigned &apply) {
    if (g_rep.active) {
        if (g_rep.finished) return;
        if (g_rep.first) {
            g_rep.first = false;
            if (g_rep.began + 1 != g_frames) {
                std::fprintf(stderr, "[replay] the recording began at frame %llu, but this run is at frame %llu: wrong state for this recording?\n",
                             static_cast<unsigned long long>(g_rep.began), static_cast<unsigned long long>(g_frames - 1));
                replay_end(5, "wrong start for the recording");
                return;
            }
        }
        apply = 0;
        const auto it = g_rep.pads.find(g_frames);
        if (it != g_rep.pads.end())
            for (const auto &entry : it->second) {
                pads[entry.first] = entry.second;
                apply |= 1u << entry.first;
            }
        return;
    }
    if (!g_rec.file) return;
    // With the multitap off a recording is the two controller ports it always was: same lines, same replays.
    const int ports = ps2::pad_count();
    if (g_rec.first) apply = ports == 4 ? 15u : 3u;  // the first frame gives the game the whole state, whatever the state it was loaded from held
    char line[96];
    for (int p = 0; p < ports; ++p) {
        if (!g_rec.first && pads[p] == g_rec.last[p]) continue;
        g_rec.last[p] = pads[p];
        const PadSample &s = pads[p];
        std::snprintf(line, sizeof line, "p%d %llu %04X %u %u %u %u %u %u %d\n", p + 1, static_cast<unsigned long long>(g_frames), s.buttons, s.axes[0], s.axes[1],
                      s.axes[2], s.axes[3], s.l2, s.r2, s.connected ? 1 : 0);
        g_rec.buffer += line;
    }
    g_rec.first = false;
}

void frame_check() {
    if (g_rep.active) {
        if (g_rep.finished) return;
        g_rep.chain = mix(g_rep.chain, frame_digest());
        if (g_frames % kCheckEvery == 0 && !g_rep.first_bad) {
            const auto it = g_rep.checks.find(g_frames);
            if (it != g_rep.checks.end()) {
                ++g_rep.checked;
                if (static_cast<std::uint32_t>(g_rep.chain ^ (g_rep.chain >> 32)) != it->second) {
                    std::fprintf(stderr, "[replay] DIFFERENT: the game went another way between frame %llu and frame %llu (the checkpoint at %llu differs)\n",
                                 static_cast<unsigned long long>(g_rep.last_good), static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(g_frames));
                    if (!g_options.replay_continue) {
                        replay_end(3, "the replay went another way");
                        return;
                    }
                    g_rep.first_bad = g_frames;  // every later checkpoint differs too (they are chained): play on without comparing
                }
                g_rep.last_good = g_frames;
            }
        }
        if (g_frames >= g_rep.end && g_rep.first_bad) {
            std::fprintf(stderr, "[replay] played on to frame %llu as asked (--replay-continue); the game went another way at the checkpoint of frame %llu\n",
                         static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(g_rep.first_bad));
            replay_end(3, "the replay is over, another way");
        } else if (g_frames >= g_rep.end) {
            std::fprintf(stderr, "[replay] same to the end: frames %llu to %llu, %llu checkpoints all equal\n", static_cast<unsigned long long>(g_rep.began),
                         static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(g_rep.checked));
            replay_end(0, "the replay is over");
        }
        return;
    }
    if (!g_rec.file) return;
    g_rec.last_frame = g_frames;
    g_rec.chain = mix(g_rec.chain, frame_digest());
    if (g_frames % kCheckEvery == 0) {
        char line[48];
        std::snprintf(line, sizeof line, "h %llu %08x\n", static_cast<unsigned long long>(g_frames), static_cast<unsigned>(g_rec.chain ^ (g_rec.chain >> 32)));
        g_rec.buffer += line;
    }
    if (++g_rec.unflushed >= kFlushEvery) rec_flush();
}

// run_*.inputs: only the newest few are kept
void prune_runs() {
    std::vector<std::pair<fs::file_time_type, fs::path>> found;
    std::error_code error;
    for (fs::directory_iterator it(states_dir(), error), end; !error && it != end; it.increment(error)) {
        const std::string name = os::utf8(it->path().filename());
        if (name.size() > 14 && name.compare(0, 4, "run_") == 0 && name.compare(name.size() - 7, 7, ".inputs") == 0) {
            std::error_code time_error;
            found.emplace_back(fs::last_write_time(it->path(), time_error), it->path());
        }
    }
    std::sort(found.begin(), found.end());
    for (std::size_t i = 0; i + kKeepRuns < found.size(); ++i) {
        fs::remove(found[i].second, error);
        fs::remove(with_suffix(found[i].second, ".ps2"), error);
    }
}

// The recording of a run begins when the run begins (power-on, or the state --load-state gave); with every quick save and quick load a
// new one begins (record_for_state). --record names one file and keeps to it.
// The game reads the console's clock (sceCdReadClock) and keeps what it reads in memory (Shadow of the Colossus does it in every frame
// of the shrine), so two runs that read the host's clock go another way within 15 frames, and a recording would never replay. A run
// that records therefore lets the clock run with the emulated time from here on, and the recording says where it started (`rtc`).
void pin_rtc() {
    if (g_options.rtc_epoch) return;
    const std::uint64_t wall = static_cast<std::uint64_t>(std::time(nullptr)), played = now() / kEeClock;
    g_options.rtc_epoch = wall > played ? wall - played : wall;
}

void record_run_start() {
    if (!g_options.record_path.empty() || g_options.auto_record) pin_rtc();
    if (!g_options.record_path.empty()) {
        record_start(os::path(g_options.record_path), os::path(g_options.load_state_path), CardAt::own);
        return;
    }
    if (!g_options.auto_record) return;
    prune_runs();
    record_start(states_dir() / ("run_" + stamp() + "_" + frame_text() + ".inputs"), os::path(g_options.load_state_path), CardAt::own);
}

// A recording belongs to a state: <state>.inputs. The one before it (the attempt that ended with a quick load) is kept as <state>.prev.inputs.
void record_for_state(const fs::path &state_file, CardAt card_at) {
    if (!g_options.auto_record || !g_options.record_path.empty()) return;
    record_stop();
    std::error_code error;
    const fs::path file = with_suffix(state_file, ".inputs");
    if (fs::exists(file, error)) {
        fs::rename(file, with_suffix(state_file, ".prev.inputs"), error);
        worker().drain(10000);  // the card copy of that recording may still be on its way
        fs::rename(with_suffix(file, ".ps2"), with_suffix(state_file, ".prev.inputs.ps2"), error);
    }
    record_start(file, state_file, card_at);
}

// ---- the quick saves ----

// quick_<date>_<time>_f<frame>.state, oldest first. By the time the file was written, not by its name: the clock of the PC goes back
// an hour once a year, and the names of that hour would sort before the ones of the hour before.
std::vector<fs::path> quick_states() {
    std::vector<std::pair<fs::file_time_type, fs::path>> found;
    std::error_code error;
    for (fs::directory_iterator it(states_dir(), error), end; !error && it != end; it.increment(error)) {
        const std::string name = os::utf8(it->path().filename());
        if (name.size() <= 12 || name.compare(0, 6, "quick_") != 0 || name.compare(name.size() - 6, 6, ".state") != 0) continue;
        std::error_code time_error;
        found.emplace_back(fs::last_write_time(it->path(), time_error), it->path());
    }
    std::sort(found.begin(), found.end());
    std::vector<fs::path> paths;
    for (auto &entry : found) paths.push_back(std::move(entry.second));
    return paths;
}

// keeps the newest kKeepQuick quick saves; each one's card copy goes with it. Also clears the half-written files that a run which
// was ended in the middle of a write left behind (this runs on the writing thread, so none of them is being written now).
void prune() {
    std::vector<fs::path> all = quick_states();
    std::error_code error;
    for (std::size_t i = 0; i + kKeepQuick < all.size(); ++i) {
        fs::remove(all[i], error);
        fs::remove(with_suffix(all[i], ".ps2"), error);
        fs::remove(with_suffix(all[i], ".inputs"), error);
        fs::remove(with_suffix(all[i], ".prev.inputs"), error);
        fs::remove(with_suffix(all[i], ".inputs.ps2"), error);
        fs::remove(with_suffix(all[i], ".prev.inputs.ps2"), error);
    }
    for (fs::directory_iterator it(states_dir(), error), end; !error && it != end; it.increment(error)) {
        const std::string name = os::utf8(it->path().filename());
        std::error_code remove_error;
        if (name.size() > 4 && name.compare(0, 6, "quick_") == 0 && name.compare(name.size() - 4, 4, ".tmp") == 0) fs::remove(it->path(), remove_error);
    }
}

std::string unique_name(const fs::path &dir, const std::string &name) {
    std::error_code error;
    std::string candidate = name;
    for (int n = 2; fs::exists(dir / (candidate + ".state"), error) && n < 100; ++n) candidate = name + "_" + std::to_string(n);
    return candidate;
}

// A state file that machine_state can read: right magic and version at the start, the "end" tag at the end. Checked before a load
// that replaces a running machine, since a file that fails half way would leave nothing to go on with.
bool looks_like_state(const std::vector<std::uint8_t> &data) {
    if (data.size() < 12 + 8 + kRamSize || std::memcmp(data.data(), kStateMagic, sizeof kStateMagic) != 0) return false;
    std::uint32_t version = 0;
    std::memcpy(&version, data.data() + sizeof kStateMagic, sizeof version);
    static const char kEnd[8] = {'e', 'n', 'd', 0, 0, 0, 0, 0};
    // 4: before the HLE replies; every version machine_state() can load is accepted, so quick saves made before an update still load
    return version >= 4 && version <= kStateVersion && std::memcmp(data.data() + data.size() - 8, kEnd, 8) == 0;
}

// A state does not hold the memory card, so a quick save has a copy of the card beside it (<state>.ps2). Loading a state never
// changes the card: a player who goes back to an older state must keep the saves made since. This says so in the log when the
// card in use differs from the copy, and returns a short text for the window (empty when they are the same or there is no copy).
std::string card_note(const fs::path &state_file) {
    if (g_options.memcard_path.empty()) return {};
    const fs::path copy = with_suffix(state_file, ".ps2");
    std::vector<std::uint8_t> saved, current;
    if (!read_whole(copy, saved) || !memory_card_image(current, true)) return {};
    if (saved == current) return {};
    std::fprintf(stderr, "[state] note: the memory card is not the one that was in use when %s was saved.\n", os::utf8(state_file.filename()).c_str());
    std::fprintf(stderr, "[state]       The card was not changed, so saves made since then stay on it. To go back to the card of that\n");
    std::fprintf(stderr, "[state]       moment, close the game and copy %s over %s.\n", os::utf8(copy).c_str(), g_options.memcard_path.c_str());
    return "memory card left as it is";
}

void save() {
    const fs::path dir = states_dir();
    std::error_code error;
    fs::create_directories(dir, error);
    if (error) {
        notice(4, "Could not save: no folder " + os::utf8(dir));
        return;
    }
    state::Writer w;
    std::string why;
    switch (serialize(w, why)) {
    case Serialized::busy:
        if (retry_later(kSave, 0)) return;
        [[fallthrough]];
    case Serialized::failed:
        g_tries[0] = 0;
        notice(4, "Could not save (F5): " + why);
        return;
    case Serialized::done: break;
    }
    g_tries[0] = 0;
    const std::string name = unique_name(dir, "quick_" + stamp() + "_" + frame_text());
    std::vector<std::uint8_t> card;
    const bool has_card = memory_card_image(card, true);
    const fs::path file = dir / (name + ".state");
    record_for_state(file, CardAt::state);  // the pad recording of the time after this save; its card is the copy beside the save
    worker().post([file, bytes = std::move(w.out), card = std::move(card), has_card]() {
        std::string why;
        if (!write_whole(file, bytes.data(), bytes.size(), why)) {
            notice(4, "Could not save (F5): " + why);
            return;
        }
        if (has_card && !write_whole(with_suffix(file, ".ps2"), card.data(), card.size(), why)) std::fprintf(stderr, "[keys] the card copy was not written: %s\n", why.c_str());
        prune();
        std::fprintf(stderr, "[state] quick save %s (%s)\n", os::utf8(file).c_str(), megabytes(bytes.size()).c_str());
        notice(1, "Saved (F5)");
    });
}

// The window thread plays the audio queue, which still holds the sound from before the load; it clears it when it sees the notice.
void load() {
    worker().drain(10000);  // a save made a moment ago must be in the folder
    const std::vector<fs::path> all = quick_states();
    if (all.empty()) {
        notice(4, "No quick save yet. Press F5 to make one.");
        return;
    }
    const fs::path file = all.back();
    std::vector<std::uint8_t> data;
    if (!read_whole(file, data) || !looks_like_state(data)) {
        notice(4, "The newest quick save cannot be used: " + os::utf8(file.filename()));
        return;
    }
    // What the machine is now, so a load that fails half way (a bug, not a damaged file: that was checked above) can be undone.
    state::Writer before;
    std::string why;
    if (serialize(before, why) != Serialized::done) before.out.clear();
    try {
        state::Reader r(data.data(), data.size());
        machine_state(r);
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[state] quick load failed: %s\n", e.what());
        try {
            if (before.out.empty()) throw std::runtime_error("nothing to go back to");
            state::Reader back(before.out.data(), before.out.size());
            machine_state(back);
            notice(4, "Could not load the quick save; the game goes on where it was");
        } catch (const std::exception &) {
            halt("a quick load failed and could not be undone");
            notice(4, "The quick load failed and the game cannot go on");
        }
        return;
    }
    // As load_state() does: the state's memory may come from a build with other patches (a cave's data words, a switch table), and
    // the emulation goes on from this point at once, not at the next frame boundary where the patches would be put back.
    program_after_load();
    apply_patches(false);
    check_program_units();   // as load_state(): look at the units again now that the patches are back
    g_resumed = true;
    record_for_state(file, CardAt::own);  // a new recording from this state; the card is the one in use now, not the copy beside the state
    std::fprintf(stderr, "[state] quick load %s (frame %llu)\n", os::utf8(file).c_str(), static_cast<unsigned long long>(g_frames));
    const std::string note = card_note(file);
    notice(2, note.empty() ? "Loaded (F8)" : "Loaded (F8) - " + note);
}

// ---- the picture of a report ----

std::atomic<bool> g_shot_wanted{false};
std::mutex g_shot_lock;
std::condition_variable g_shot_cv;
std::vector<std::uint32_t> g_shot;
std::uint32_t g_shot_w = 0, g_shot_h = 0;
bool g_shot_done = false, g_shot_ok = false;
gs::DisplayRegs g_last_regs{};  // the last picture the drawing thread presented
bool g_have_regs = false;

// rawdanger-recomp v0.10.28: one picture for the window, asked without waiting (the live map keeps the game's map screen)
std::atomic<bool> g_pic_wanted{false};
std::mutex g_pic_lock;
std::vector<std::uint32_t> g_pic;
std::uint32_t g_pic_w = 0, g_pic_h = 0;
bool g_pic_ready = false;

// Called by the thread that draws, for every picture it presents. It is the one thread that may read the GPU back.
void session_picture(const gs::DisplayRegs &regs);
void on_present(const gs::DisplayRegs &regs) {
    g_last_regs = regs;
    g_have_regs = true;
    session_picture(regs);
    if (g_pic_wanted.load(std::memory_order_relaxed) && g_pic_wanted.exchange(false)) {
        std::vector<std::uint32_t> pixels;
        std::uint32_t w = 0, h = 0;
        if (gs::display(regs, pixels, w, h) && w && h) {
            std::lock_guard<std::mutex> hold(g_pic_lock);
            g_pic.swap(pixels);
            g_pic_w = w, g_pic_h = h, g_pic_ready = true;
        }
    }
    if (!g_shot_wanted.load(std::memory_order_relaxed) || !g_shot_wanted.exchange(false)) return;
    std::vector<std::uint32_t> pixels;
    std::uint32_t w = 0, h = 0;
    const bool ok = gs::display(regs, pixels, w, h);
    {
        std::lock_guard<std::mutex> hold(g_shot_lock);
        g_shot.swap(pixels);
        g_shot_w = w;
        g_shot_h = h;
        g_shot_ok = ok;
        g_shot_done = true;
    }
    g_shot_cv.notify_all();
}

// The picture on the screen now. With a drawing thread that thread takes it at its next present (a frame away); without one the
// calling thread draws, so it takes the picture itself. `drawing_thread` is the emergency path: the window thread is the drawing
// thread, and the emulation does not answer.
bool take_picture(std::vector<std::uint32_t> &pixels, std::uint32_t &w, std::uint32_t &h, bool drawing_thread) {
    if (drawing_thread) return g_have_regs && gs::display(g_last_regs, pixels, w, h);
    if (!gs::queue::active()) {
        g_shot_wanted = false;
        return gs::display(pixels, w, h);
    }
    std::unique_lock<std::mutex> hold(g_shot_lock);
    if (!g_shot_cv.wait_for(hold, std::chrono::milliseconds(500), [] { return g_shot_done; }) || !g_shot_ok) return false;
    pixels = g_shot;
    w = g_shot_w;
    h = g_shot_h;
    return true;
}

// A PNG with the pixels as they are: the data is stored in the zlib stream without compression, which needs no library. About
// 0.9 MB for a normal picture.
std::vector<std::uint8_t> make_png(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h) {
    static std::uint32_t crc_table[256];
    static bool have_table = false;
    if (!have_table) {
        for (std::uint32_t n = 0; n < 256; ++n) {
            std::uint32_t c = n;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            crc_table[n] = c;
        }
        have_table = true;
    }
    std::vector<std::uint8_t> raw;
    raw.reserve(static_cast<std::size_t>(h) * (1 + 3u * w));
    for (std::uint32_t y = 0; y < h; ++y) {
        raw.push_back(0);  // filter: none
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::uint32_t p = rgba[static_cast<std::size_t>(y) * w + x];
            raw.push_back(static_cast<std::uint8_t>(p));
            raw.push_back(static_cast<std::uint8_t>(p >> 8));
            raw.push_back(static_cast<std::uint8_t>(p >> 16));
        }
    }
    std::vector<std::uint8_t> z{0x78, 0x01};
    std::uint32_t a = 1, b = 0;
    for (std::uint8_t byte : raw) {
        a = (a + byte) % 65521u;
        b = (b + a) % 65521u;
    }
    for (std::size_t at = 0; at < raw.size() || at == 0;) {
        const std::size_t n = std::min<std::size_t>(65535, raw.size() - at);
        const bool last = at + n >= raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back(static_cast<std::uint8_t>(n));
        z.push_back(static_cast<std::uint8_t>(n >> 8));
        z.push_back(static_cast<std::uint8_t>(~n));
        z.push_back(static_cast<std::uint8_t>(~n >> 8));
        z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(at), raw.begin() + static_cast<std::ptrdiff_t>(at + n));
        at += n;
        if (last) break;
    }
    const std::uint32_t adler = (b << 16) | a;
    for (int shift = 24; shift >= 0; shift -= 8) z.push_back(static_cast<std::uint8_t>(adler >> shift));
    std::vector<std::uint8_t> png{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    const auto chunk = [&](const char *type, const std::vector<std::uint8_t> &body) {
        const auto be32 = [&](std::uint32_t v) {
            for (int shift = 24; shift >= 0; shift -= 8) png.push_back(static_cast<std::uint8_t>(v >> shift));
        };
        be32(static_cast<std::uint32_t>(body.size()));
        const std::size_t from = png.size();
        png.insert(png.end(), type, type + 4);
        png.insert(png.end(), body.begin(), body.end());
        std::uint32_t c = 0xFFFFFFFFu;
        for (std::size_t i = from; i < png.size(); ++i) c = crc_table[(c ^ png[i]) & 0xFFu] ^ (c >> 8);
        be32(c ^ 0xFFFFFFFFu);
    };
    std::vector<std::uint8_t> header;
    for (std::uint32_t v : {w, h})
        for (int shift = 24; shift >= 0; shift -= 8) header.push_back(static_cast<std::uint8_t>(v >> shift));
    header.insert(header.end(), {8, 2, 0, 0, 0});  // 8 bits, RGB, the usual compression, filter and no interlace
    chunk("IHDR", header);
    chunk("IDAT", z);
    chunk("IEND", {});
    return png;
}

// ---- the problem report (F9) ----

std::string minutes_text(double seconds) {
    char text[48];
    const long total = static_cast<long>(seconds);
    if (total >= 3600) std::snprintf(text, sizeof text, "%ld h %ld min %ld s", total / 3600, (total / 60) % 60, total % 60);
    else std::snprintf(text, sizeof text, "%ld min %ld s", total / 60, total % 60);
    return text;
}

// lines of `text` that start with one of the prefixes, one per line
std::string pick_lines(const std::string &text, std::initializer_list<const char *> prefixes) {
    std::string out;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        const std::string line = text.substr(at, end - at);
        for (const char *p : prefixes)
            if (line.rfind(p, 0) == 0) {
                out += "    " + line + "\n";
                break;
            }
        at = end + 1;
    }
    return out;
}

std::string report_info(bool emergency, const fs::path &dir, bool has_state, bool has_card, bool has_picture, std::size_t state_bytes) {
    std::string t;
    const auto add = [&](const std::string &label, const std::string &value) {
        t += label;
        t.append(label.size() < 18 ? 18 - label.size() : 1, ' ');
        t += value + "\n";
    };
    t += "Problem report of ps2run (pressed F9 in the game window)\n\n";
    add("written:", stamp() + " (local time)");
    const double fps_target = g_options.pal ? 50.0 : 60000.0 / 1001.0;
    add("frame:", std::to_string(g_frames) + " (about " + minutes_text(static_cast<double>(g_frames) / fps_target) + " of game time)");
    add("time since start:", minutes_text(std::chrono::duration<double>(Clock::now() - g_started).count()));
    char speed[200];
    double ago = 0.0;
    const double fps = recent_fps(5.0, ago);
    std::snprintf(speed, sizeof speed, "%.1f frames a second over the last 5 seconds (the game runs at %.0f); the last frame was %.1f s ago", fps, fps_target, ago);
    add("speed:", speed);
    add("runner built:", std::string(__DATE__) + " " + __TIME__);
    add("program:", g_options.program_path);
    add("command line:", g_options.command_line);
    add("memory card:", g_options.memcard_path.empty() ? "none" : g_options.memcard_path);
    add("report folder:", os::utf8(dir));
    t += "\nfiles:\n";
    t += has_state ? "    report.state       the machine at that moment (ps2run <program> --load-state report.state)\n" : "    (no save state)\n";
    t += has_card ? "    report.state.ps2   the memory card at that moment\n" : "    (no memory card copy)\n";
    t += has_picture ? "    picture.png        the picture on the screen\n" : "    (no picture)\n";
    t += "    log.txt            the last lines of the runner's log\n";
    if (has_state) t += "\nsave state size: " + megabytes(state_bytes) + "\n";
    if (emergency) t += "\nThe emulation did not answer F9 within " + std::to_string(kGiveUpMs / 1000) + " seconds, so this report was written by the window.\nThe game is probably hanging inside the runner.\n";
    t += "\nsound (what the sound chip did):\n" + iop::spu2::summary();
    // The thread lists are read on this thread, between two instructions. An emergency report is written by the window while the
    // emulation is stuck, where the maps could be half changed, so it gets none.
    t += "\nthreads (what each game thread waits for):\n";
    t += kernel::routine_report("    ");  // an interrupt handler or callback the EE is stuck in, safe to read here
    if (emergency) {
        t += "    (not listed: the emulation did not answer, so the lists could not be read safely)\n";
    } else {
        t += "    reading: " + kernel::thread_summary() + "\n";
        t += "    reading: " + iop::thread_summary() + "\n";
        t += kernel::thread_report() + iop::thread_report();
        const std::string calls = sif::open_calls_text();
        t += calls.empty() ? std::string("    no RPC call the EE sent is waiting for a reply\n") : calls;
        // Interrupts on or off, the INTC/DMAC mask and status and the handlers the game installed. Read on this thread too.
        t += "\nEE interrupts (are they on, and which handlers could run):\n" + kernel::interrupt_report("    ");
    }
    const std::string first = g_options.first_log ? g_options.first_log(80) : std::string();
    const std::string startup = pick_lines(first, {"[env]", "[switches]", "[gpu]", "[window]", "[audio] sound device", "[pad]"});
    t += "\nfrom the start of the log:\n" + (startup.empty() ? std::string("    (not captured)\n") : startup);
    return t;
}

// rawdanger-recomp v0.10.43: the slow watchdog's report (request_report): its folder's name and a note written beside the rest
std::mutex g_report_named_lock;
std::string g_report_named, g_report_note;
void report(bool emergency) {
    std::string named, note;
    {
        std::lock_guard<std::mutex> hold(g_report_named_lock);
        named.swap(g_report_named), note.swap(g_report_note);
    }
    std::vector<std::uint8_t> state;
    bool has_state = false;
    if (!emergency) {
        state::Writer w;
        std::string why;
        const Serialized result = serialize(w, why);
        if (result == Serialized::busy && retry_later(kReport, 2)) {
            std::lock_guard<std::mutex> hold(g_report_named_lock);   // (kept for the try again)
            g_report_named = named, g_report_note = note;
            return;
        }
        g_tries[2] = 0;
        if (result == Serialized::done) {
            state = std::move(w.out);
            has_state = true;
        } else {
            std::fprintf(stderr, "[keys] the report has no save state: %s\n", why.c_str());
        }
    }
    const fs::path dir = reports_dir() / (!named.empty() ? fs::path(named) : fs::path(stamp() + "_" + frame_text() + (emergency ? "_noanswer" : "")));
    std::error_code error;
    fs::create_directories(dir, error);
    if (error) {
        notice(4, "Could not write the report: no folder " + os::utf8(dir));
        return;
    }
    std::vector<std::uint8_t> card;
    const bool has_card = memory_card_image(card, !emergency);
    std::vector<std::uint32_t> pixels;
    std::uint32_t w = 0, h = 0;
    const bool has_picture = take_picture(pixels, w, h, emergency) && w && h;
    // the pad recording since the last quick save or load (or the start of the run), and the state it began from: with those the
    // report can be replayed (docs/replay.md)
    std::string inputs;
    fs::path inputs_state, inputs_card;
    if (!emergency && g_rec.file) {
        rec_flush();
        std::vector<std::uint8_t> bytes;
        if (read_whole(g_rec.path, bytes)) {
            inputs.assign(bytes.begin(), bytes.end());
            inputs += "e " + std::to_string(g_rec.last_frame) + "\n";
            inputs_state = g_rec.state;
            inputs_card = with_suffix(g_rec.path, ".ps2");  // the recording's own card copy, if it has one (header line "card file")
        }
    }
    // The home folder shows as "~" in the text files of the report (ps2/hide_home.hpp): a report is posted in public,
    // and the paths in it would name the player. The log copy has it already; the paths of info.txt and the recording's header do not.
    const std::string log = os::hide_home(g_options.recent_log ? g_options.recent_log(kReportLines) : std::string("(the log was not captured in this run)\n"));
    const std::string info = os::hide_home(report_info(emergency, dir, has_state, has_card, has_picture, state.size()));
    if (!inputs.empty()) inputs = os::hide_home(std::move(inputs));  // only the report's copy: the recording itself keeps the real paths
    worker().post([dir, state = std::move(state), card = std::move(card), pixels = std::move(pixels), w, h, log, info, has_state, has_card, has_picture, inputs = std::move(inputs), inputs_state, inputs_card, note]() {
        std::string why;
        bool ok = write_whole(dir / "info.txt", info.data(), info.size(), why);
        if (!note.empty()) ok = write_whole(dir / "slow.txt", note.data(), note.size(), why) && ok;   // (v0.10.43: the watchdog's)
        ok = write_whole(dir / "log.txt", log.data(), log.size(), why) && ok;
        if (has_picture) {
            const std::vector<std::uint8_t> png = make_png(pixels.data(), w, h);
            ok = write_whole(dir / "picture.png", png.data(), png.size(), why) && ok;
        }
        if (has_card) ok = write_whole(dir / "report.state.ps2", card.data(), card.size(), why) && ok;
        if (has_state) ok = write_whole(dir / "report.state", state.data(), state.size(), why) && ok;
        if (!inputs.empty()) {
            // recording.state.inputs goes with recording.state (the quick save it began from); a recording from the power-on has no state
            std::error_code copy_error;
            const bool with_state = !inputs_state.empty() && fs::exists(inputs_state, copy_error);
            if (with_state) {
                fs::copy_file(inputs_state, dir / "recording.state", fs::copy_options::overwrite_existing, copy_error);
                if (copy_error) std::fprintf(stderr, "[keys] the state of the recording was not copied: %s\n", copy_error.message().c_str());
                fs::copy_file(with_suffix(inputs_state, ".ps2"), dir / "recording.state.ps2", fs::copy_options::overwrite_existing, copy_error);
            }
            const std::string recording_name = with_state ? "recording.state.inputs" : "recording.inputs";
            ok = write_whole(dir / recording_name, inputs.data(), inputs.size(), why) && ok;
            if (!inputs_card.empty() && fs::exists(inputs_card, copy_error)) fs::copy_file(inputs_card, dir / (recording_name + ".ps2"), fs::copy_options::overwrite_existing, copy_error);
        }
        std::fprintf(stderr, "[keys] report written: %s%s\n", os::utf8(dir).c_str(), ok ? "" : (" (a file failed: " + why + ")").c_str());
        notice(ok ? 3 : 4, ok ? (note.empty() ? std::string("Problem noted (F9), thank you") : std::string("Slow moment noted (Settings > Debug > Slow watchdog)"))
                              : "The report could not be written completely: " + why);
    });
}


// ---- F9 recordings (rawdanger-recomp v0.10.11) ----
//
// F9 starts one, F9 again stops it (Shift+F9 is the old problem report, at once). A recording is a folder in reports/,
// <date>_<time>_f<frame>_recording, with:
//   start.state (+ .ps2)          the machine and the memory card when it began
//   start.state.inputs            the pad from there on: ps2run <program> --load-state start.state --replay start.state.inputs plays
//                                 it again, picture for picture (docs/replay.md)
//   frames/000000.qoi ...         every new picture the game showed, named by the refresh it came at (a picture shown again, as
//                                 at 20 steps a second, is not written twice); QOI, a simple lossless format: `rd.py rec <folder>`
//                                 makes a video with ffmpeg, or PNGs
//   data.csv                      one row a refresh: the frame, the time, and the game's own numbers (PS2_RECORD_WATCH, below)
//   end.state (+ .ps2), info.txt, log.txt
// It stops by itself after PS2_RECORD_MINUTES (10) or when less than 2 GB is left on the disk. The pictures are read back and
// written by a thread of their own; when the disk cannot keep up a picture is left out (counted in info.txt), never the game slowed.

// What data.csv has, one column each: name=expression:type, comma separated. An expression starts at an address (hex) and goes on:
// [A] adds four times the word at A (a table indexed by a number), * reads the word there (a pointer), +H adds H. Types: w (32-bit
// word), h (16-bit), b (byte), f (float). PS2_RECORD_WATCH replaces the list; PS2_RECORD_WATCH=+... adds to it.
const char *kWatchRawDanger =
    "scene=48F488:w,player=48F3E4:w,"
    "x=5EAC80[48F3E4]*+40:f,y=5EAC80[48F3E4]*+44:f,z=5EAC80[48F3E4]*+48:f,"
    "root_x=5EAC80[48F3E4]*+F0*+4*+40:f,root_y=5EAC80[48F3E4]*+F0*+4*+44:f,root_z=5EAC80[48F3E4]*+F0*+4*+48:f,"
    "health=5EAC80[48F3E4]*+368:f,body_temp=5EAC80[48F3E4]*+370:f,"
    "vblanks_a_step=490000*+24C:w,vblanks_since_picture=490000*+254:w,vblanks=490000*+23C:w,"
    "camera_yaw=5FDBAC:f,camera_height=5FDB88:f,camera_mode=48F4E0*+3EC:w,"
    "camera_x=48F4E0*+160:f,camera_y=48F4E0*+164:f,camera_z=48F4E0*+168:f,weather=48F310:w,load_done=48F530:b,"
    "filter=7F04:b";   // v0.10.17: the game's post-processing filter switch (recomp.ini, 1 on)

struct Watch {
    std::string name;
    struct Op { char kind; std::uint32_t v; };   // 'a' address, '[' index, '*' read, '+' add
    std::vector<Op> ops;
    char type = 'w';
};

std::uint32_t ram_word(std::uint32_t a) {
    a &= 0x1FFFFFFFu;
    if (a > kRamSize - 4) return 0;
    std::uint32_t v;
    std::memcpy(&v, g_ram + (a & ~3u), 4);
    return v;
}

std::vector<Watch> parse_watch(const std::string &spec) {
    std::vector<Watch> out;
    std::size_t at = 0;
    while (at <= spec.size()) {
        std::size_t end = spec.find(',', at);
        if (end == std::string::npos) end = spec.size();
        const std::string item = spec.substr(at, end - at);
        at = end + 1;
        const std::size_t eq = item.find('='), colon = item.rfind(':');
        if (item.empty() || eq == std::string::npos || colon == std::string::npos || colon < eq) continue;
        Watch w;
        w.name = item.substr(0, eq);
        w.type = item[colon + 1];
        const std::string e = item.substr(eq + 1, colon - eq - 1);
        std::size_t i = 0;
        const auto hex = [&]() {
            std::uint32_t v = 0;
            while (i < e.size() && std::isxdigit(static_cast<unsigned char>(e[i]))) v = v * 16 + static_cast<std::uint32_t>(std::stoul(std::string(1, e[i++]), nullptr, 16));
            return v;
        };
        w.ops.push_back({'a', hex()});
        bool ok = true;
        while (i < e.size() && ok) {
            const char c = e[i++];
            if (c == '[') { w.ops.push_back({'[', hex()}); ok = i < e.size() && e[i++] == ']'; }
            else if (c == '*') w.ops.push_back({'*', 0});
            else if (c == '+') w.ops.push_back({'+', hex()});
            else ok = false;
        }
        if (ok) out.push_back(w);
        else std::fprintf(stderr, "[record] PS2_RECORD_WATCH: '%s' is not understood, left out\n", item.c_str());
    }
    return out;
}

std::string watch_value(const Watch &w) {
    std::uint32_t v = 0;
    for (const Watch::Op &o : w.ops) {
        if (o.kind == 'a') v = o.v;
        else if (o.kind == '[') v += 4u * ram_word(o.v);
        else if (o.kind == '*') v = ram_word(v);
        else v += o.v;
    }
    const std::uint32_t a = v & 0x1FFFFFFFu;
    if (a >= kRamSize) return "";
    char text[40];
    if (w.type == 'f') {
        float f;
        const std::uint32_t word = ram_word(a);
        std::memcpy(&f, &word, 4);
        std::snprintf(text, sizeof text, "%.5g", static_cast<double>(f));
    } else if (w.type == 'h') {
        std::uint16_t h;
        std::memcpy(&h, g_ram + (a & ~1u), 2);
        std::snprintf(text, sizeof text, "%u", static_cast<unsigned>(h));
    } else if (w.type == 'b') {
        std::snprintf(text, sizeof text, "%u", static_cast<unsigned>(g_ram[a]));
    } else {
        std::snprintf(text, sizeof text, "%u", ram_word(a));
    }
    return text;
}

// QOI (qoiformat.org), RGB: about a quarter of the raw size for a game picture, and fast enough to keep up with the refreshes
std::vector<std::uint8_t> qoi_encode(const std::uint32_t *px, std::uint32_t w, std::uint32_t h) {
    std::vector<std::uint8_t> o;
    o.reserve(static_cast<std::size_t>(w) * h * 2 + 32);
    const auto u32 = [&](std::uint32_t v) { for (int k = 3; k >= 0; --k) o.push_back(static_cast<std::uint8_t>(v >> (8 * k))); };
    o.insert(o.end(), {'q', 'o', 'i', 'f'});
    u32(w), u32(h);
    o.push_back(3), o.push_back(0);
    std::uint8_t idx[64][4] = {};
    std::uint8_t pr = 0, pg = 0, pb = 0, pa = 255;
    int run = 0;
    const std::size_t n = static_cast<std::size_t>(w) * h;
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t c = px[i];
        const std::uint8_t r = c & 255, g = (c >> 8) & 255, b = (c >> 16) & 255, a = 255;
        if (r == pr && g == pg && b == pb) {
            if (++run == 62 || i + 1 == n) { o.push_back(static_cast<std::uint8_t>(0xC0 | (run - 1))); run = 0; }
            continue;
        }
        if (run) { o.push_back(static_cast<std::uint8_t>(0xC0 | (run - 1))); run = 0; }
        const int hi = (r * 3 + g * 5 + b * 7 + a * 11) % 64;
        if (idx[hi][0] == r && idx[hi][1] == g && idx[hi][2] == b && idx[hi][3] == a) {
            o.push_back(static_cast<std::uint8_t>(hi));
        } else {
            idx[hi][0] = r, idx[hi][1] = g, idx[hi][2] = b, idx[hi][3] = a;
            const int dr = static_cast<std::int8_t>(r - pr), dg = static_cast<std::int8_t>(g - pg), db = static_cast<std::int8_t>(b - pb);
            const int dr_dg = dr - dg, db_dg = db - dg;
            if (dr > -3 && dr < 2 && dg > -3 && dg < 2 && db > -3 && db < 2) {
                o.push_back(static_cast<std::uint8_t>(0x40 | (dr + 2) << 4 | (dg + 2) << 2 | (db + 2)));
            } else if (dr_dg > -9 && dr_dg < 8 && dg > -33 && dg < 32 && db_dg > -9 && db_dg < 8) {
                o.push_back(static_cast<std::uint8_t>(0x80 | (dg + 32)));
                o.push_back(static_cast<std::uint8_t>((dr_dg + 8) << 4 | (db_dg + 8)));
            } else {
                o.push_back(0xFE), o.push_back(r), o.push_back(g), o.push_back(b);
            }
        }
        pr = r, pg = g, pb = b, pa = a;
    }
    (void)pa;
    for (int k = 0; k < 7; ++k) o.push_back(0);
    o.push_back(1);
    return o;
}

// rawdanger-recomp v0.10.28: what the player wrote when F9 started it (the window asks), and whether the pictures are kept (Settings
// > Debug; PS2_RECORD_PICTURES=0: data.csv, the states, the pad and the log only, a few MB instead of hundreds)
std::mutex g_rec_note_lock;
std::string g_rec_note;
std::atomic<bool> g_rec_pictures{os::env("PS2_RECORD_PICTURES") != "0"};

struct Session {
    std::atomic<bool> on{false};
    bool pictures = true;   // v0.10.28: kept in this recording (the switch when it began)
    std::string note;       // v0.10.28: what is being tested
    fs::path dir;
    std::uint64_t first_frame = 0;
    Clock::time_point began;
    std::FILE *data = nullptr;
    std::string rows;
    std::vector<Watch> watch;
    bool pads = false;          // the pad is recorded into the folder (not with --record, which keeps its own file)
    std::uint64_t limit_frames = 0;
    // the pictures: the drawing thread hands them over, the writer encodes and writes them
    std::mutex lock;
    std::condition_variable wake;
    // v0.10.17: each picture with its own size (the inner resolution can change while recording); held back by memory, not by
    // count (90 pictures at 5x were 2.5 GB)
    struct Picture { std::uint64_t no; std::vector<std::uint32_t> px; std::uint32_t w, h; };
    std::deque<Picture> queue;
    std::size_t queued_bytes = 0;
    std::uint32_t qw = 0, qh = 0, out_w = 0, out_h = 0;
    std::thread writer;
    bool writer_stop = false;
    std::atomic<std::uint64_t> kept{0}, dropped{0}, bytes{0}, again{0};
    std::uint64_t last_hash = 0;
    std::uint64_t picture_no = 0;
    std::atomic<bool> stop_asked{false};
};
Session g_ses;

// v0.10.17: a picture taller than 896 lines (2x) is reduced before it is written (every pixel the average of the ones it covers):
// at 5x a picture was 28 MB to encode and 2 MB on disk, the writer fell behind (727 of 6,565 pictures left out in 3 minutes) and
// a recording took 12.6 GB. PS2_RECORD_FULL=1 keeps the inner resolution.
const bool g_record_full = [] { const std::string v = os::env("PS2_RECORD_FULL"); return !v.empty() && v != "0"; }();
std::vector<std::uint32_t> reduce_picture(const std::vector<std::uint32_t> &px, std::uint32_t w, std::uint32_t h, std::uint32_t &ow, std::uint32_t &oh) {
    const std::uint32_t k = (h + 895) / 896;   // the whole factor that brings it to 896 lines or fewer
    ow = w / k, oh = h / k;
    std::vector<std::uint32_t> out(static_cast<std::size_t>(ow) * oh);
    for (std::uint32_t y = 0; y < oh; ++y)
        for (std::uint32_t x = 0; x < ow; ++x) {
            std::uint32_t r = 0, g = 0, b = 0;
            for (std::uint32_t j = 0; j < k; ++j) {
                const std::uint32_t *row = px.data() + static_cast<std::size_t>(y * k + j) * w + x * k;
                for (std::uint32_t i = 0; i < k; ++i) r += row[i] & 255u, g += (row[i] >> 8) & 255u, b += (row[i] >> 16) & 255u;
            }
            const std::uint32_t n = k * k;
            out[static_cast<std::size_t>(y) * ow + x] = (r / n) | (g / n) << 8 | (b / n) << 16 | 0xFF000000u;
        }
    return out;
}

void session_writer() {
    for (;;) {
        Session::Picture job;
        {
            std::unique_lock<std::mutex> hold(g_ses.lock);
            g_ses.wake.wait(hold, [] { return g_ses.writer_stop || !g_ses.queue.empty(); });
            if (g_ses.queue.empty()) return;
            job = std::move(g_ses.queue.front());
            g_ses.queue.pop_front();
            g_ses.queued_bytes -= job.px.size() * 4;
        }
        // the same picture as the one before (the game shows each picture for as many refreshes as a step takes): counted, not written
        // (v0.10.17: compared here, not on the game's thread, where hashing 7 million pixels a picture at 5x cost it time)
        const std::uint64_t hash = mix(hash_bytes(job.px.data(), job.px.size() * 4), (static_cast<std::uint64_t>(job.w) << 32) | job.h);
        if (hash == g_ses.last_hash) {
            g_ses.again.fetch_add(1, std::memory_order_relaxed);
            continue;
        }
        g_ses.last_hash = hash;
        std::uint32_t w = job.w, h = job.h;
        std::vector<std::uint32_t> small;
        if (!g_record_full && h > 896) small = reduce_picture(job.px, job.w, job.h, w, h);
        g_ses.out_w = w, g_ses.out_h = h;
        const std::vector<std::uint8_t> q = qoi_encode(small.empty() ? job.px.data() : small.data(), w, h);
        char name[32];
        std::snprintf(name, sizeof name, "%06llu.qoi", static_cast<unsigned long long>(job.no));
        if (std::FILE *f = os::open(os::utf8(g_ses.dir / "frames" / name), "wb")) {
            std::fwrite(q.data(), 1, q.size(), f);
            std::fclose(f);
            g_ses.kept.fetch_add(1, std::memory_order_relaxed);
            g_ses.bytes.fetch_add(q.size(), std::memory_order_relaxed);
        } else {
            g_ses.dropped.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

std::string session_info(const char *ended) {
    const double seconds = std::chrono::duration<double>(Clock::now() - g_ses.began).count();
    std::string t = "Recording of ps2run (F9 started it, F9 stopped it)\n\n";
    if (!g_ses.note.empty()) t += "what is tested:    " + g_ses.note + "\n";   // v0.10.28: the player's own words (notes.txt)
    t += "began at frame:    " + std::to_string(g_ses.first_frame) + "\n";
    t += "ended at frame:    " + std::to_string(g_frames) + " (" + std::to_string(g_frames - g_ses.first_frame) + " refreshes, " + minutes_text(seconds) + ")\n";
    t += std::string("ended:             ") + ended + "\n";
    t += "pictures kept:     " + std::to_string(g_ses.kept.load()) + " (" + megabytes(g_ses.bytes.load()) + ")\n";
    t += "pictures left out: " + std::to_string(g_ses.dropped.load()) + " (the disk did not keep up, or a picture could not be read)\n";
    t += "shown again:       " + std::to_string(g_ses.again.load()) + " (the same picture as the refresh before: not written again)\n";
    if (g_ses.qh)
        t += "picture size:      " + std::to_string(g_ses.qw) + " x " + std::to_string(g_ses.qh) + " drawn, " + std::to_string(g_ses.out_w) + " x " +
             std::to_string(g_ses.out_h) + " kept" + (g_record_full ? " (PS2_RECORD_FULL)" : " (reduced to 2x at most; PS2_RECORD_FULL=1 keeps it whole)") + "\n";
    t += "program:           " + g_options.program_path + "\n";
    t += "command line:      " + g_options.command_line + "\n\nfiles:\n";
    t += "    start.state, start.state.ps2   the machine and the memory card when it began\n";
    t += g_ses.pads ? "    start.state.inputs             the pad: ps2run <program> --load-state start.state --replay start.state.inputs\n"
                    : "    (no pad recording here: --record keeps its own file)\n";
    t += "    end.state, end.state.ps2       the machine when it ended\n";
    t += g_ses.pictures ? "    frames/                        every new picture the game showed, frames/<refresh since the start>.qoi (rd.py rec <this folder>)\n"
                        : "    (no frames/: the pictures were off, Settings > Debug > F9 recordings keep pictures)\n";
    if (!g_ses.note.empty()) t += "    notes.txt                      what the player wrote when it began\n";
    t += "    data.csv                       a row a refresh: frame, ms, pictures, then the game's numbers (PS2_RECORD_WATCH)\n";
    t += "    log.txt                        the last lines of the log\n";
    return t;
}

void session_start() {
    worker().drain(10000);
    const fs::path dir = reports_dir() / (stamp() + "_" + frame_text() + "_recording");
    std::error_code error;
    g_ses.pictures = g_rec_pictures.load();
    {
        std::lock_guard<std::mutex> hold(g_rec_note_lock);
        g_ses.note = std::move(g_rec_note);
        g_rec_note.clear();
    }
    fs::create_directories(g_ses.pictures ? dir / "frames" : dir, error);
    if (error) {
        notice(4, "Could not start a recording: no folder " + os::utf8(dir));
        return;
    }
    state::Writer w;
    std::string why;
    const Serialized result = serialize(w, why);
    if (result == Serialized::busy && retry_later(kRecord, 3)) return;
    g_tries[3] = 0;
    if (result != Serialized::done) {
        notice(4, "Could not start a recording: " + why);
        return;
    }
    std::vector<std::uint8_t> card;
    const bool has_card = memory_card_image(card, true);
    const fs::path start = dir / "start.state";
    worker().post([start, bytes = std::move(w.out), card = std::move(card), has_card]() {
        std::string why;
        if (!write_whole(start, bytes.data(), bytes.size(), why)) notice(4, "The recording's start state was not written: " + why);
        if (has_card) write_whole(with_suffix(start, ".ps2"), card.data(), card.size(), why);
    });
    if (!g_ses.note.empty()) {
        const std::string note = g_ses.note + "\n";
        worker().post([dir, note]() {
            std::string why;
            write_whole(dir / "notes.txt", note.data(), note.size(), why);
        });
    }
    g_ses.dir = dir;
    g_ses.first_frame = g_frames;
    g_ses.began = Clock::now();
    g_ses.kept = 0, g_ses.dropped = 0, g_ses.bytes = 0;
    g_ses.picture_no = 0;
    g_ses.again = 0;
    g_ses.last_hash = 0;
    g_ses.stop_asked = false;
    const std::string mine = os::env("PS2_RECORD_WATCH");
    g_ses.watch = parse_watch(mine.empty() ? std::string(kWatchRawDanger) : mine[0] == '+' ? std::string(kWatchRawDanger) + "," + mine.substr(1) : mine);
    double minutes = 10.0;
    if (!os::env("PS2_RECORD_MINUTES").empty()) minutes = std::max(0.1, std::atof(os::env("PS2_RECORD_MINUTES").c_str()));
    g_ses.limit_frames = static_cast<std::uint64_t>(minutes * 60.0 * (g_options.pal ? 50.0 : 60.0));
    g_ses.data = os::open(os::utf8(dir / "data.csv"), "wb");
    // v0.10.17: the picture's settings too (the inner resolution, the anti-aliasing: 0 off, 1 smooth edges, 2-5 SMAA low-ultra, 6 FXAA;
    // supersampling shows as the bigger scale), so a recording tells what was on when the speed changed
    g_ses.rows = "frame,ms,picture,scale,aa";
    for (const Watch &x : g_ses.watch) g_ses.rows += "," + x.name;
    g_ses.rows += "\n";
    g_ses.pads = g_options.record_path.empty();
    if (g_ses.pads) record_start(with_suffix(start, ".inputs"), start, CardAt::state);
    {
        std::lock_guard<std::mutex> hold(g_ses.lock);
        g_ses.writer_stop = false;
        g_ses.queue.clear(), g_ses.queued_bytes = 0;
    }
    g_ses.writer = std::thread(session_writer);
    g_ses.on = true;
    std::fprintf(stderr, "[record] recording into %s\n", os::utf8(dir).c_str());
    notice(1, "Recording (F9 stops it)");
}

void session_stop(const char *ended) {
    if (!g_ses.on.exchange(false)) return;
    {
        std::lock_guard<std::mutex> hold(g_ses.lock);
        g_ses.writer_stop = true;
    }
    g_ses.wake.notify_all();
    if (g_ses.writer.joinable()) g_ses.writer.join();
    if (g_ses.data) {
        std::fwrite(g_ses.rows.data(), 1, g_ses.rows.size(), g_ses.data);
        std::fclose(g_ses.data);
        g_ses.data = nullptr;
    }
    g_ses.rows.clear();
    if (g_ses.pads) record_stop();
    const fs::path dir = g_ses.dir;
    state::Writer w;
    std::string why;
    const bool has_state = serialize(w, why) == Serialized::done;
    std::vector<std::uint8_t> card;
    const bool has_card = memory_card_image(card, true);
    const std::string info = session_info(ended), log = g_options.recent_log ? g_options.recent_log(kReportLines) : std::string("(the log was not captured)\n");
    const fs::path end = dir / "end.state";
    worker().post([dir, end, state = std::move(w.out), card = std::move(card), has_state, has_card, info, log]() {
        std::string why;
        bool ok = write_whole(dir / "info.txt", info.data(), info.size(), why);
        ok = write_whole(dir / "log.txt", log.data(), log.size(), why) && ok;
        if (has_state) ok = write_whole(end, state.data(), state.size(), why) && ok;
        if (has_card) write_whole(with_suffix(end, ".ps2"), card.data(), card.size(), why);
        std::fprintf(stderr, "[record] recording written: %s%s\n", os::utf8(dir).c_str(), ok ? "" : (" (a file failed: " + why + ")").c_str());
        notice(ok ? 3 : 4, ok ? "Recording saved (F9): reports\\" + os::utf8(dir.filename()) : "The recording could not be written completely: " + why);
    });
    // the pad recording of the run goes on from here, in the states folder (from the recording's end state, as after a quick save)
    if (g_ses.pads && has_state && g_options.auto_record) record_start(states_dir() / ("run_" + stamp() + "_" + frame_text() + ".inputs"), end, CardAt::state);
}

// every refresh, on the emulation thread
void session_tick() {
    if (!g_ses.on.load(std::memory_order_relaxed)) return;
    char head[64];
    std::snprintf(head, sizeof head, "%llu,%.1f,%llu", static_cast<unsigned long long>(g_frames),
                  std::chrono::duration<double, std::milli>(Clock::now() - g_ses.began).count(), static_cast<unsigned long long>(g_ses.picture_no));
    g_ses.rows += head;
    {
        const std::uint32_t v = video_options();
        unsigned scale = 1, aa = (v & 1u) ? 1u : 0u;
#ifdef PS2_GPU
        scale = internal_scale();
        if (v & 16u) aa = smaa_quality() == 8u ? 6u : 1u + smaa_quality();
#endif
        g_ses.rows += "," + std::to_string(scale) + "," + std::to_string(aa);
    }
    for (const Watch &x : g_ses.watch) g_ses.rows += "," + watch_value(x);
    g_ses.rows += "\n";
    if ((g_ses.rows.size() > (256u << 10) || (g_frames - g_ses.first_frame) % 60 == 59) && g_ses.data) {   // (a second at most kept back:
        std::fwrite(g_ses.rows.data(), 1, g_ses.rows.size(), g_ses.data);                                    // a crash keeps the rest)
        std::fflush(g_ses.data);
        g_ses.rows.clear();
    }
    bool stop = g_frames - g_ses.first_frame >= g_ses.limit_frames;
    if (!stop && (g_frames & 255) == 0) {
        std::error_code error;
        const fs::space_info space = fs::space(g_ses.dir, error);
        stop = !error && space.available < (2ull << 30);
    }
    if (stop && !g_ses.stop_asked.exchange(true)) {
        if (g_requests.fetch_or(kRecord) == 0) g_asked_at.store(now_ms());
    }
}

// every picture the game shows, on the drawing thread
void session_picture(const gs::DisplayRegs &regs) {
    if (!g_ses.pictures) return;   // v0.10.28: pictures off for this recording
    if (!g_ses.on.load(std::memory_order_relaxed)) return;
    std::vector<std::uint32_t> pixels;
    std::uint32_t w = 0, h = 0;
    g_ses.picture_no++;
    // v0.10.35: read back without waiting for the GPU (gs::display_without_waiting): the picture that arrives is the one started a
    // call or two before, so it is named by the refresh it was started at. Reading each picture back at once had the game wait for
    // the GPU to finish all its work every picture: a recording ran at 25 to 40 fps where the game ran at 60 (the December 24
    // recordings, "window 23 ms" a picture). PS2_RECORD_WAIT=1: the old way.
    static const bool wait = os::env("PS2_RECORD_WAIT") == "1";
    static std::deque<std::uint64_t> started;
    const std::uint64_t now_no = g_frames - g_ses.first_frame;   // the refresh it came at
    bool got;
    std::uint64_t no = now_no;
    if (wait) got = gs::display(regs, pixels, w, h);
    else {
        got = gs::display_without_waiting(regs, pixels, w, h);
        started.push_back(now_no);
        if (got) {
            // the copies arrive in order; at most 3 are on their way (gpu.cpp g_copies)
            while (started.size() > 3) started.pop_front();
            no = started.front();
            started.pop_front();
        }
        if (started.size() > 8) started.pop_front();
    }
    if (!got || !w || !h) {
        if (wait) g_ses.dropped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    {
        std::lock_guard<std::mutex> hold(g_ses.lock);
        const std::size_t bytes = pixels.size() * 4;
        if (g_ses.queue.size() >= 90 || g_ses.queued_bytes + bytes > (std::size_t{768} << 20)) {   // the writer is behind: this one is left out
            g_ses.dropped.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        g_ses.qw = w, g_ses.qh = h;
        g_ses.queued_bytes += bytes;
        g_ses.queue.push_back(Session::Picture{no, std::move(pixels), w, h});
    }
    g_ses.wake.notify_one();
}

// ---- called by the rest of system.cpp ----

struct TestKey {
    std::uint64_t frame;
    unsigned bits;
    bool done = false;  // pressed once only: a load goes back in time and would press it again
};

// PS2_TEST_KEYS=<frame>:<save|load|report|renderer|hang|wide|narrow|record|pictures>[,<frame>:<key>...] presses the keys at those frames, for tests
// without a window. "hang" makes the emulation thread stand still for 12 seconds, to see what the window does when the game hangs;
// "wide" and "narrow" switch widescreen on and off (the quick menu's switch). Not for players.
std::vector<TestKey> &test_keys() {
    static std::vector<TestKey> keys = [] {
        std::vector<TestKey> list;
        const std::string spec = os::env("PS2_TEST_KEYS");
        std::size_t at = 0;
        while (at < spec.size()) {
            std::size_t end = spec.find(',', at);
            if (end == std::string::npos) end = spec.size();
            const std::string item = spec.substr(at, end - at);
            const std::size_t colon = item.find(':');
            if (colon != std::string::npos) {
                const std::string what = item.substr(colon + 1);
                const unsigned bits = what == "save" ? kSave : what == "load" ? kLoad : what == "report" ? kReport : what == "renderer" ? kRenderer
                                    : what == "hang" ? kHang : what == "wide" ? kWide : what == "narrow" ? kNarrow
                                    : what == "record" ? kRecord : what == "pictures" ? kPictures : 0u;
                if (bits) list.push_back({std::strtoull(item.c_str(), nullptr, 10), bits});
            }
            at = end + 1;
        }
        return list;
    }();
    return keys;
}

// every frame, on the emulation thread: true when a key is waiting to be served
void session_tick();
bool vblank_tick() {
    note_frame();
    session_tick();
    for (TestKey &k : test_keys())
        if (!k.done && k.frame == g_frames) {
            k.done = true;
            if (k.bits == kWide || k.bits == kNarrow) {
                std::fprintf(stderr, "[keys] test: widescreen %s\n", k.bits == kWide ? "on" : "off");
                set_widescreen(k.bits == kWide);
                continue;
            }
            if (k.bits == kHang) {
                std::fprintf(stderr, "[keys] test: the emulation stands still for 12 seconds\n");
                std::this_thread::sleep_for(std::chrono::seconds(12));
                continue;
            }
            if (k.bits == kPictures) {   // straight away: the next presents (pictures-fFRAME.N.ppm in the quick folder)
                const std::string dir = g_options.quick_dir.empty() ? std::string(".") : g_options.quick_dir;
                ps2::dump_presents((dir + "/pictures-f" + std::to_string(g_frames)).c_str(), 6);
                std::fprintf(stderr, "[keys] test: the next 6 pictures saved as %s/pictures-f%llu.N.ppm\n", dir.c_str(), static_cast<unsigned long long>(g_frames));
                continue;
            }
            if (k.bits == kReport) {
                {
                    std::lock_guard<std::mutex> hold(g_shot_lock);
                    g_shot_done = false;
                }
                g_shot_wanted = true;
            }
            if (g_requests.fetch_or(k.bits) == 0) g_asked_at.store(now_ms());
        }
    return g_requests.load(std::memory_order_relaxed) != 0 || gs::backend_is_lost();
}

// PCSX2's renderer lost the graphics device: the same change, not asked for by the player, so keys.ini keeps the choice
void leave_lost_renderer() {
    sync_vu_thread();
    const bool was_on = gs::backend_on();
    std::string why;
    if (!gs::leave_lost_backend(why)) notice(4, "The graphics driver lost the device, and the classic renderer could not start: " + why);
    else if (was_on) {
        std::fprintf(stderr, "[keys] the graphics driver lost the device: the classic renderer draws now\n");
        notice(4, "The graphics driver lost the device: the classic renderer draws now. F1 = menu");
    }
}

// the game goes on with the other renderer
void change_renderer() {
    sync_vu_thread();
    const bool other = !gs::backend_on();
    std::string why;
    if (gs::use_backend(other, why)) notice(5, std::string("Renderer: ") + (other ? "PCSX2" : "classic"));
    else notice(4, "Renderer not changed: " + why);
}

// on the emulation thread, at the safe point
void service() {
    const bool lost = gs::backend_is_lost();
    unsigned want = g_requests.exchange(0);
    if (!want && !lost) return;
    const auto start = Clock::now();
    if (lost) {  // before a save reads the renderer's state
        leave_lost_renderer();
        want &= ~kRenderer;  // a player who pressed it as well wanted to leave, too
    }
    if (want & kReport) report(false);
    if (want & kRecord) {
        if (g_ses.on.load()) session_stop(g_ses.stop_asked ? "by itself (the time limit, or the disk nearly full)" : "F9");
        else session_start();
    }
    if (want & kSave) save();
    if (want & kLoad) load();
    if (want & kRenderer) change_renderer();
    std::fprintf(stderr, "[keys] the game stood still for %.0f ms\n", std::chrono::duration<double, std::milli>(Clock::now() - start).count());
}

// the emulation is over: the files that are still being written are finished
void finish() {
    session_stop("the game was closed");
    record_stop();
    worker().drain(20000);
    worker().stop();
}

}  // namespace quick

bool replay_active() { return quick::g_rep.active; }
bool report_recording() { return quick::g_ses.on.load(); }   // v0.10.22: an F9 recording runs (the thread loads go to its log)
int replay_status() { return quick::g_rep.status; }
void record_begin_run() { quick::record_run_start(); }

// Reads the file named by --replay: lines "p1".."p4 <frame> <buttons hex> <rx> <ry> <lx> <ly> <l2> <r2> <connected>", "h <frame> <hash>",
// "start state <name> frame <n>" / "start power-on frame 0", "e <frame>"; other lines are the header or comments.
bool replay_begin() {
    std::FILE *f = os::open(g_options.replay_path, "rb");
    if (!f) {
        std::fprintf(stderr, "[replay] cannot open %s\n", g_options.replay_path.c_str());
        quick::g_rep.status = 5;
        return false;
    }
    quick::Replay &r = quick::g_rep;
    char line[256];
    bool magic = false;
    pace::Setting held{1};  // a recording without a 'pace' line was made before the picture pace existed: off
    while (std::fgets(line, sizeof line, f)) {
        unsigned long long frame = 0, begin = 0;
        unsigned buttons, a0, a1, a2, a3, l2, r2, conn;
        char name[200];
        int port = 0;
        if (std::strncmp(line, "ps2-inputs 1", 12) == 0) magic = true;
        else if (std::sscanf(line, "p%d %llu %x %u %u %u %u %u %u %u", &port, &frame, &buttons, &a0, &a1, &a2, &a3, &l2, &r2, &conn) == 10 && (port >= 1 && port <= 4)) {
            PadSample s;
            s.buttons = static_cast<std::uint16_t>(buttons);
            s.axes[0] = static_cast<std::uint8_t>(a0);
            s.axes[1] = static_cast<std::uint8_t>(a1);
            s.axes[2] = static_cast<std::uint8_t>(a2);
            s.axes[3] = static_cast<std::uint8_t>(a3);
            s.l2 = static_cast<std::uint8_t>(l2);
            s.r2 = static_cast<std::uint8_t>(r2);
            s.connected = conn != 0;
            r.pads[frame].emplace_back(port - 1, s);
            r.end = std::max<std::uint64_t>(r.end, frame);
        } else if (std::sscanf(line, "h %llu %x", &frame, &a0) == 2) {
            r.checks[frame] = a0;
            r.end = std::max<std::uint64_t>(r.end, frame);
        } else if (std::sscanf(line, "e %llu", &frame) == 1) {
            r.end = std::max<std::uint64_t>(r.end, frame);
        } else if (std::sscanf(line, "start state %199s frame %llu", name, &begin) == 2 || std::sscanf(line, "start power-on frame %llu", &begin) == 1) {
            r.began = begin;
        } else if (pace::read_line(line, held)) {
        } else if (std::sscanf(line, "rtc %llu", &begin) == 1) {
            if (!g_options.rtc_epoch) g_options.rtc_epoch = begin;  // the clock the game read when this was recorded (--rtc wins)
        } else if (std::sscanf(line, "check-every %u slices %u", &a0, &a1) == 2 && a0 == quick::kCheckEvery && a1 >= 1 && a1 <= 4096 && kRamSize % a1 == 0) {
            quick::g_slices = a1;
        }
    }
    std::fclose(f);
    if (!magic || r.pads.empty()) {
        std::fprintf(stderr, "[replay] %s is not a recording of this program\n", g_options.replay_path.c_str());
        r.status = 5;
        return false;
    }
    r.active = true;
    if (held != kernel::pace_setting()) kernel::pace_setup(held, "as the recording was made");
    std::fprintf(stderr, "[replay] %s: frames %llu to %llu, %zu checkpoints\n", g_options.replay_path.c_str(), static_cast<unsigned long long>(r.began),
                 static_cast<unsigned long long>(r.end), r.checks.size());
    return true;
}

void quick_request(QuickKey key) {
    unsigned bit = quick::kSave;
    const char *text = "Saving (F5)...";
    if (key == QuickKey::load) {
        bit = quick::kLoad;
        text = "Loading (F8)...";
    } else if (key == QuickKey::record) {
        bit = quick::kRecord;
        text = quick::g_ses.on.load() ? "Stopping the recording (F9)..." : "Starting a recording (F9)...";
    } else if (key == QuickKey::renderer) {
        bit = quick::kRenderer;
        text = "Changing the renderer...";
    } else if (key == QuickKey::report) {
        bit = quick::kReport;
        text = "Writing a report (F9)...";
        {
            std::lock_guard<std::mutex> hold(quick::g_shot_lock);
            quick::g_shot_done = false;
        }
        quick::g_shot_wanted = true;
    }
    if (quick::g_requests.fetch_or(bit) == 0) quick::g_asked_at.store(quick::now_ms());
    quick::notice(0, text);
}

// rawdanger-recomp v0.10.28: the F9 recording's note (asked by the window before it starts) and its pictures switch
void set_recording_note(const std::string &text) {
    std::lock_guard<std::mutex> hold(quick::g_rec_note_lock);
    quick::g_rec_note = text;
}
void set_record_pictures(bool on) { quick::g_rec_pictures = on; }
void request_game_picture() { quick::g_pic_wanted = true; }
bool game_picture(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    std::lock_guard<std::mutex> hold(quick::g_pic_lock);
    if (!quick::g_pic_ready) return false;
    rgba.swap(quick::g_pic);
    width = quick::g_pic_w, height = quick::g_pic_h, quick::g_pic_ready = false;
    return true;
}
std::vector<std::uint8_t> png_of(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height) { return quick::make_png(rgba, width, height); }
bool record_pictures() { return quick::g_rec_pictures.load(); }

double quick_recording_seconds() {
    if (!quick::g_ses.on.load(std::memory_order_relaxed)) return -1.0;
    return std::chrono::duration<double>(quick::Clock::now() - quick::g_ses.began).count();
}

bool quick_notice(QuickNotice &out) {
    std::lock_guard<std::mutex> hold(quick::g_notice_lock);
    if (!quick::g_notice_fresh) return false;
    out = quick::g_notice;
    quick::g_notice_fresh = false;
    return true;
}

// The window thread calls this in its loop. A request that the emulation does not answer for a few seconds means the game hangs
// inside the runner: the report is then written from here (without a save state), which is the case F9 matters most in.
void quick_watchdog() {
    static std::int64_t last_call = 0;
    const std::int64_t now = quick::now_ms();
    // a window that was dragged or blocked stops the game as well; that is not a hang, so the time starts again
    const bool stalled = last_call && now - last_call > 1000;
    last_call = now;
    if (!quick::g_requests.load(std::memory_order_relaxed)) return;
    if (stalled) {
        quick::g_asked_at.store(now);
        return;
    }
    if (now - quick::g_asked_at.load() < quick::kGiveUpMs) return;
    const unsigned dropped = quick::g_requests.exchange(0);
    if (dropped & quick::kReport) quick::report(true);
    if (dropped & (quick::kSave | quick::kLoad)) quick::notice(4, "The game does not answer; nothing was saved or loaded");
}

std::string quick_newest_state() {
    const std::vector<std::filesystem::path> all = quick::quick_states();
    return all.empty() ? std::string() : os::utf8(all.back());
}

std::string quick_folder(const char *kind) { return os::utf8(quick::base_dir() / kind); }
