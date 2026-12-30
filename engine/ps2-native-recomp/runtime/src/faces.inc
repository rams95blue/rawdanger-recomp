// rawdanger-recomp v0.10.66 (asked: "faces: keep going"): the game's own expressions, while playing. Part of system.cpp.
//
// Found: a head's model (IMD\CHR\*\PARTS\PARTS_*_HEAD_*.IMD) has pieces of a second kind, header 0x6C, whose vertices are kept two
// to seven times: the face at rest and one more place (and normal) for each of up to six shapes. The ones for playing hold
//   five shapes: brows down, eyes shut, brows worried, mouth wide open, mouth half open (the heroes, the partners, named people)
//   four: the same with one mouth; three: eyes shut and two of (brows down, brows worried, mouth); two: eyes shut, mouth
//   one: eyes shut (everybody in a crowd)
// Just before a piece is drawn the game sends VU1 eight weights (UNPACK V4-32 x2 to 0x5C): the face at rest first, then the shapes.
// The game has eighteen expressions a person (records +0xBE4: a motion each, 0x143690 and 0x1439D0 start one, +0xBD0 / +0xBDC the one
// shown) which events set; while playing nearly everybody has number 1, at rest with blinks (0x143470). Here the shapes are given
// values from what the person does: the line spoken, breath, effort, pain, cold, worry. Where the game gives an expression, its own.
//
// The piece: 0x00 0x6C,0,4,counts; 0x10 eight bone numbers; 0x30 the shapes' channels (-1 the face at rest); 0x50 eight weights
// (as made); 0x70 the number of shapes; 0x90 a ret tag and the batches (a vertex: place and normal for each shape, then ST).
enum FaceKind : std::uint8_t { kFaceNone, kFaceFrown, kFaceShut, kFaceWorry, kFaceWide, kFaceHalf, kFaceMouth, kFaceKinds };
struct FaceFile { std::uint32_t base = 0, check = 0; int shapes = 0; std::uint8_t kind[8] = {}; };
std::unordered_map<std::uint32_t, FaceFile> g_face_files;   // by the piece's address
struct Face {
    float w[kFaceKinds] = {};
    float blink = -1.0f, wait = 1.0f, mood = 0.0f, exert_phase = 0.0f, talk = 0.0f, ask = 0.0f, shout = 0.0f, drift = 0.0f;
    bool twice = false;
    float own = 1.0f;            // how much of ours is shown: eased away while the game gives this face an expression
    mutable std::uint64_t theirs = 0, shut = 0;   // the frame the game last gave it one, and the last blink of the game's own
    std::uint32_t seed = 1;
    std::uint32_t ch = 0;
    std::uint64_t seen = 0;
};
std::unordered_map<std::uint32_t, Face> g_faces;   // by the character's record
std::atomic<int> g_face_mode{[] { const char *v = std::getenv("PS2_FACES"); return v && *v ? std::atoi(v) : 1; }()};   // 0 off, 1 on, 2 test: each shape in turn
struct FaceSent { float game[8], ours[8]; };
std::unordered_map<std::uint32_t, FaceSent> g_face_sent;   // (a packet sent again: what the game had put in it)

// what the shapes of the head at `piece` mean, from how far, how much and where they move the face
const FaceFile *face_file(std::uint32_t piece) {
    std::uint32_t check = ld32(piece + 0x90);   // (how long it is, too: another head may be loaded at the same place)
    for (std::uint32_t k = 0; k < 0x50; k += 4) check = check * 31u + ld32(piece + k);
    if (const auto it = g_face_files.find(piece); it != g_face_files.end() && it->second.check == check) return &it->second;
    if (g_face_files.size() > 256) g_face_files.clear();
    FaceFile f;
    f.check = check, f.shapes = static_cast<int>(ld32(piece + 0x70)) - 1;
    for (std::uint32_t a = piece; a >= 0x100000u && a + 0x100000u > piece; a -= 16)
        if (ld32(a) == 0x20444D49u && ld32(a + 4) == 0x200u) { f.base = a; break; }
    if (f.shapes >= 1 && f.shapes <= 7 && f.base) {
        double amount[8] = {}, high[8] = {}, down[8] = {};
        float most = 0.0f;
        for (std::uint32_t p = f.base; p < f.base + 0x100000u && in_ram(p + 0x100); p += 16) {
            if (p != f.base && ld32(p) == 0x20444D49u && ld32(p + 4) == 0x200u) break;
            if (ld32(p) != 0x6Cu || ld32(p + 4) || ld32(p + 8) != 4u || static_cast<int>(ld32(p + 0x70)) - 1 != f.shapes) continue;
            const std::uint32_t end = p + 0xA0u + (ld32(p + 0x90) & 0xFFFFu) * 16u;
            std::uint32_t loops = 0;
            for (std::uint32_t q = p + 0xA0u; q < end && in_ram(end);) {
                const std::uint32_t code = ld32(q), num = (code >> 16) & 0xFFu ? (code >> 16) & 0xFFu : 256u;
                if ((code >> 24) == 0x6Cu) loops = ld32(q + 4) & 0x7FFFu, q += 4u + 16u * num;
                else if ((code >> 24) == 0x6Du) {
                    const std::uint32_t per = loops ? num / loops : 0u;
                    if (per >= 2u * (f.shapes + 1u) + 1u)
                        for (std::uint32_t v = 0; v < loops; ++v) {
                            const std::uint32_t at = q + 4u + 8u * per * v;
                            const auto place = [&](int s, int k) { return static_cast<float>(static_cast<std::int16_t>(ld16(at + 16u * s + 2u * k))) * static_cast<float>(static_cast<std::int16_t>(ld16(at + 16u * s + 14u))) / 32768.0f; };
                            for (int s = 1; s <= f.shapes; ++s) {
                                float d[3];
                                for (int k = 0; k < 3; ++k) d[k] = place(s, k) - place(0, k);
                                const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                                amount[s] += len, high[s] += len * place(0, 1), down[s] += len * d[1], most = std::max(most, len);
                            }
                        }
                    q += 4u + 8u * num;
                } else q += 4u;
            }
        }
        for (int s = 1; s <= f.shapes; ++s) high[s] /= amount[s] + 1e-9, down[s] /= amount[s] + 1e-9;
        const auto set = [&](std::initializer_list<FaceKind> kinds) { int s = 1; for (FaceKind k : kinds) f.kind[s++] = k; };
        if (f.shapes == 5) set({kFaceFrown, kFaceShut, kFaceWorry, kFaceWide, kFaceHalf});
        else if (f.shapes == 4) set({kFaceFrown, kFaceShut, kFaceWorry, kFaceMouth});
        else if (f.shapes == 3 && high[3] - high[1] > 0.06) { if (down[2] > down[1]) set({kFaceFrown, kFaceShut, kFaceMouth}); else set({kFaceShut, kFaceWorry, kFaceMouth}); }
        else if (f.shapes == 3) set({kFaceFrown, kFaceShut, kFaceWorry});
        else if (f.shapes == 2) set({kFaceShut, kFaceMouth});
        else if (f.shapes == 1 && most < 0.03f && down[1] > 0.0) set({kFaceShut});   // (some hair and hats have one shape too: they swing)
        // (six shapes: the scenes' heads, whose shapes the scenes move)
        if (std::getenv("PS2_FACE_LOG"))
            std::fprintf(stderr, "[face] head %08X piece %08X: %d shapes, kinds %d %d %d %d %d (most %.1f mm)\n", f.base, piece, f.shapes, f.kind[1], f.kind[2], f.kind[3], f.kind[4], f.kind[5], most * 1000.0f);
    }
    return &(g_face_files[piece] = f);
}

float face_random(Face &f) {
    f.seed ^= f.seed << 13, f.seed ^= f.seed >> 17, f.seed ^= f.seed << 5;
    return static_cast<float>(f.seed & 0xFFFFFFu) / 16777216.0f;
}

// once a frame, everybody with a model
void face_step(float dt) {
    if (g_face_mode.load(std::memory_order_relaxed) == 0 || !g_head.table || (!g_anim_on.load(std::memory_order_relaxed) && g_face_mode.load(std::memory_order_relaxed) != 2)) { g_faces.clear(); return; }
    const std::uint32_t player = ld32(g_head.player);
    talk::poll();
    const std::uint64_t now = g_frames;
    for (std::uint32_t c = 0; c < 235; ++c) {
        const std::uint32_t ch = ld32(g_head.table + 4u * c);
        if (!in_ram(ch) || !in_ram(ld32(ch + g_head.model))) continue;
        Face &f = g_faces[ch];
        if (!f.ch) f.ch = ch, f.seed = (ch * 2654435761u) | 1u, f.wait = 0.3f + 4.0f * face_random(f), f.drift = 100.0f * face_random(f);
        if (f.shut > now || f.theirs > now) f.shut = f.theirs = 0;   // (a state loaded or a rewind: the frames went back)
        f.seen = now;
        float exert = 0.0f, hurt = 0.0f, cold = 0.0f, worry = 0.0f, start = 0.0f;
        if (c == player) exert = g_hb.exertion, hurt = g_hb.hurt, cold = g_hb.cold;
        else
            for (const Other &o : g_others)
                if (o.ch == ch) { exert = o.exertion, hurt = o.hurt, cold = o.cold, worry = o.concern, start = o.startle; break; }
        // the line spoken: the mouth, and the brows by how it ends (a question lifts them, a shout draws them down)
        const float mouth = talk::mouth(static_cast<int>(c));
        const bool speaks = talk::speaking(static_cast<int>(c));
        const char last = speaks ? talk::ends() : 0;
        const auto ease = [&](float &v, float to, float rate) { v += (to - v) * std::min(1.0f, dt * rate); };
        ease(f.talk, mouth, 22.0f), ease(f.ask, last == '?' ? 1.0f : 0.0f, 4.0f), ease(f.shout, last == '!' ? 1.0f : 0.0f, 5.0f);
        // blinking: the game does it (records +0xBE8: a wait of 20 to 60 steps, patches/framerate) while the face is at rest; a face
        // it has given an expression stares, so one that has not blinked for 5 seconds gets ours: every 2 to 6 seconds, sooner
        // when speaking or cold, now and then twice; down in 60 ms, up in 110
        if (f.shut + 300 > now) f.blink = -1.0f;
        else if (f.blink < 0.0f) {
            f.wait -= dt * (1.0f + 0.5f * (speaks ? 1.0f : 0.0f) + 0.5f * cold);
            if (f.wait <= 0.0f) f.blink = 0.0f;
        } else {
            f.blink += dt;
            if (f.blink > 0.19f) {
                f.blink = -1.0f;
                f.wait = f.twice ? 2.0f + 4.0f * face_random(f) : (f.twice = face_random(f) < 0.15f) ? 0.09f : 2.0f + 4.0f * face_random(f);
                if (f.wait > 0.1f) f.twice = false;
            }
        }
        const float lid = f.blink < 0.0f ? 0.0f : f.blink < 0.06f ? f.blink / 0.06f : f.blink < 0.08f ? 1.0f : std::max(0.0f, 1.0f - (f.blink - 0.08f) / 0.11f);
        f.drift += dt;
        // out of breath: the mouth with each breath
        f.exert_phase = std::fmod(f.exert_phase + dt * (0.45f + 0.75f * exert), 1.0f);
        const float puff = exert > 0.15f ? exert * (0.20f + 0.35f * (0.5f - 0.5f * std::cos(6.2831853f * f.exert_phase))) : 0.0f;
        // teeth chattering, in fits, when really cold
        const float fit = 0.5f + 0.5f * std::sin(f.drift * 1.7f) * std::sin(f.drift * 0.63f + 1.0f);
        const float chatter = cold > 0.45f ? (cold - 0.3f) * 0.32f * fit * std::fabs(std::sin(f.drift * 26.7f)) : 0.0f;
        const float open = std::max({f.talk, puff, chatter}) * f.own;
        // at rest: a little more or less of each, slowly, so no two faces wait alike
        const float slow = std::sin(f.drift * 0.37f) * std::sin(f.drift * 0.23f + 1.3f);
        float frown = std::max({0.5f * std::max(0.0f, exert - 0.2f), 0.55f * hurt, 0.5f * f.shout, 0.16f * std::max(0.0f, slow)});
        float sad = std::max({0.6f * cold, 0.7f * worry, 0.45f * hurt, 0.6f * f.ask, 0.7f * std::min(1.0f, start), 0.18f * std::max(0.0f, -slow)});
        if (const float sum = frown + sad; sum > 0.8f) frown *= 0.8f / sum, sad *= 0.8f / sum;
        const float squint = std::min(0.35f, 0.16f * std::max(0.0f, exert - 0.4f) + 0.22f * hurt + 0.16f * cold);
        ease(f.own, f.theirs && f.theirs + 20 > now ? 0.0f : 1.0f, 5.0f);
        frown *= f.own, sad *= f.own;
        f.w[kFaceFrown] = frown, f.w[kFaceWorry] = sad;
        f.w[kFaceShut] = squint + (1.0f - squint) * lid;
        f.w[kFaceMouth] = 0.85f * open;
        f.w[kFaceHalf] = open < 0.5f ? 1.7f * open : 1.7f * (1.0f - open);   // (half open on the way to wide)
        f.w[kFaceWide] = open < 0.5f ? 0.0f : 1.7f * (open - 0.5f);
        if (g_face_mode.load(std::memory_order_relaxed) == 2) {   // the test: each shape in turn, a second each
            const int k = static_cast<int>((now / 60) % 6);
            for (float &v : f.w) v = 0.0f;
            if (k > 0) f.w[k] = 1.0f, f.w[kFaceMouth] = k >= kFaceWide ? 1.0f : 0.0f;
        }
    }
    for (auto it = g_faces.begin(); it != g_faces.end();) it = it->second.seen + 120 < now ? g_faces.erase(it) : std::next(it);
    if (g_face_sent.size() > 512) g_face_sent.clear();
}

// dmac.cpp: a tag on VIF1's chain that carries a face's eight weights (its data 16 bytes on). The piece they are for is the next
// call; the matrix between them says where the head is, and so whose it is
void face_weights(std::uint32_t tag_at) {
    if (g_faces.empty() || tag_at + 0x400u >= kRamSize) return;
    std::uint32_t at = tag_at + 48u, matrix = 0, piece = 0;
    for (int n = 0; n < 8; ++n) {
        if (at + 0x420u >= kRamSize) return;
        const std::uint32_t tag = ld32(at), id = (tag >> 28) & 7u;
        if (id == 5) { piece = ld32(at + 4) & 0x7FFFFFF0u; break; }
        if (id != 1 || (tag & 0xFFFFu) > 0x40u) return;
        if ((ld32(at + 12) & 0xFF00FFFFu) == 0x6C000003u) matrix = at + 32u;   // (a count, then the bones' matrices)
        at += 16u + (tag & 0xFFFFu) * 16u;
    }
    if (piece < 0x100090u || piece >= kRamSize || !matrix) return;
    piece -= 0x90u;
    if (ld32(piece) != 0x6Cu || ld32(piece + 8) != 4u) return;
    const FaceFile *file = face_file(piece);
    if (!file->kind[1]) return;
    // whose head: the character whose bone of that number is nearest to where the matrix puts it
    const std::uint32_t number = ld32(piece + 0x10);
    const Face *face = nullptr;
    float best = 0.36f;
    // (a head's pieces are one person's, and two records can stand at one place: the head's last owner first, by 5 cm)
    static std::unordered_map<std::uint32_t, std::uint32_t> owners;
    if (owners.size() > 512) owners.clear();
    std::uint32_t &owner = owners[file->base];
    for (const auto &[ch, f] : g_faces) {
        const std::uint32_t model = ld32(ch + g_head.model);
        if (!in_ram(model)) continue;
        std::uint32_t b = ld32(model + 4u);
        for (int k = 0; k < 96 && in_ram(b); ++k, b = ld32(b + 4u)) {
            const std::uint32_t blk = ld32(b + 0xE4);
            if (!in_ram(blk) || ld32(blk + 12) != number) continue;
            float d2 = 0.0f;
            for (int j = 0; j < 3; ++j) {
                float p = word_float(ld32(matrix + 48u + 4u * j));
                for (int i = 0; i < 3; ++i) p += word_float(ld32(blk + 0x80 + 4u * i)) * word_float(ld32(matrix + 16u * i + 4u * j));
                const float d = p - word_float(ld32(b + 0x40 + 4u * j));
                d2 += d * d;
            }
            if (d2 < 0.36f && ch == owner) d2 = std::max(0.0f, std::sqrt(d2) - 0.05f), d2 *= d2;
            if (d2 < best || (d2 == best && ch == owner)) best = d2, face = &f;
            break;
        }
    }
    owner = face ? face->ch : 0u;
    float game[8];
    for (int i = 0; i < 8; ++i) game[i] = word_float(ld32(tag_at + 16u + 4u * i));
    if (const auto it = g_face_sent.find(tag_at); it != g_face_sent.end() && std::equal(game, game + 8, it->second.ours)) std::copy_n(it->second.game, 8, game);
    if (static const bool log = std::getenv("PS2_FACE_LOG") != nullptr; log && (g_frames % 30 == 0 || game[0] != 1.0f))
        std::fprintf(stderr, "[face] frame %llu piece %08X owner %06X (%.2f m) the game's %.2f %.2f %.2f %.2f %.2f %.2f\n", static_cast<unsigned long long>(g_frames), piece, face ? face->ch : 0u,
                     std::sqrt(best), game[0], game[1], game[2], game[3], game[4], game[5]);
    if (!face) return;
    if (static const bool only = std::getenv("PS2_FACE_WATCH") != nullptr; only) return;   // (tests: the game's own values, read only)
    FaceSent sent;
    std::copy_n(game, 8, sent.game);
    std::copy_n(game, 8, sent.ours);
    float moved = 0.0f, theirs = 0.0f;
    for (int s = 1; s <= file->shapes; ++s)
        if (file->kind[s] == kFaceShut) { if (game[s] > 0.5f) face->shut = g_frames; }
        else theirs += std::fabs(game[s]);
    if (theirs > 0.02f) face->theirs = g_frames;
    for (int s = 1; s <= file->shapes; ++s) {
        const int kind = file->kind[s];
        const float want = kind ? face->w[kind] : 0.0f;
        sent.ours[s] = std::max(game[s], want);
        moved += sent.ours[s] - game[s];
    }
    if (moved <= 0.0f) return;
    sent.ours[0] = game[0] - moved;   // (the shapes are places, not moves: what they take, the face at rest gives)
    g_face_sent[tag_at] = sent;
    for (int i = 0; i < 8; ++i) st32(tag_at + 16u + 4u * i, float_word(sent.ours[i]));
}
int face_mode() { return g_face_mode.load(); }
void set_face_mode(int mode) { g_face_mode = std::clamp(mode, 0, 2); }
