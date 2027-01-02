struct Params {
    v: array<vec4<u32>, 16>,
}

@group(0) @binding(0) var<storage, read_write> vram: array<atomic<u32>>;
@group(0) @binding(1) var<storage, read> tables: array<u32>;
@group(0) @binding(2) var<uniform> params: Params;
@group(0) @binding(3) var<storage, read> data: array<u32>;
@group(0) @binding(4) var<storage, read_write> clut: array<u32>;
@group(0) @binding(5) var<storage, read_write> scratch: array<u32>;
@group(0) @binding(6) var<storage, read> cache: array<u32>;
@group(0) @binding(7) var<storage, read_write> decoded: array<u32>;

override SCALE: u32 = 1u;
override TILE: u32 = 16u;
// The tile lists are kept per strip of two pixel rows (gpu.cpp PS2_GPU_STRIPS, tiles.hpp): a tile's table entry holds one list per strip, and each
// strip is drawn by a workgroup of its own (TILE x 2 threads: ROWS = 2), which walks only the strip's list. One workgroup per strip, not four strips in
// one TILE x TILE workgroup: the list's start and length must be the same for the whole workgroup, or the compiler reads every shape per thread
// (a first try that took the strip from the thread's row ran the raster program 2.8 times as long on Intel graphics, with the same pictures).
override STRIPS: bool = false;
override ROWS: u32 = 16u;  // rows of a raster workgroup: TILE, or 2 with STRIPS or SPLIT (set by gpu.cpp)
// Split tiles (gpu.cpp PS2_GPU_STRIPS=2): the lists stay per tile, as without strips, but each strip of two pixel rows of a tile is drawn by a
// workgroup of its own (TILE x 2 threads, ROWS = 2), which walks the tile's whole list. On a laptop's Intel graphics this alone gave most of what
// the lists per strip saved in the God of War fights, with no extra work for the processor.
override SPLIT: bool = false;

override EXPLICIT_FMA: bool = false;
// Mipmap levels (docs/mipmap.md). The program that reads them takes about twice as long to translate on FXC (Direct3D 12 without DXC), so
// the host builds the draw program twice: HAS_MIP = false (plain, the one every draw without mipmap words uses, built at start) and
// HAS_MIP = true (built in the background, used by the batches that carry a mipmap table). With false every use below folds away.
override HAS_MIP: bool = false;

// Where a*b+c is fused into one rounding differs between shader compilers: FXC and the graphics drivers fuse their own way and
// Microsoft's DXC another, which moved a colour or a texel position by the last bit on a few pixels (docs/speed.md, section DXC).
// With EXPLICIT_FMA the sums below are written as fma() in the order the other compilers' pictures show (checked by the memory
// fingerprint of two saved frames), so DXC draws the same picture. Without it the plain expressions stay as they always were.
fn lerp1(a: f32, b: f32, t: f32) -> f32 {
    if (EXPLICIT_FMA) {
        return fma(b - a, t, a);
    }
    return a + (b - a) * t;
}

fn lerp4(a: vec4<f32>, b: vec4<f32>, t: f32) -> vec4<f32> {
    if (EXPLICIT_FMA) {
        return fma(b - a, vec4<f32>(t), a);
    }
    return a + (b - a) * t;
}

fn bary1(a: f32, b: f32, c: f32, w1: f32, w2: f32) -> f32 {
    if (EXPLICIT_FMA) {
        return fma(c - a, w2, fma(b - a, w1, a));
    }
    return a + (b - a) * w1 + (c - a) * w2;
}

fn bary4(a: vec4<f32>, b: vec4<f32>, c: vec4<f32>, w1: f32, w2: f32) -> vec4<f32> {
    if (EXPLICIT_FMA) {
        return fma(c - a, vec4<f32>(w2), fma(b - a, vec4<f32>(w1), a));
    }
    return a + (b - a) * w1 + (c - a) * w2;
}

fn weighted4(a: vec4<f32>, b: vec4<f32>, c: vec4<f32>, w0: f32, w1: f32, w2: f32) -> vec4<f32> {
    if (EXPLICIT_FMA) {
        return fma(c, vec4<f32>(w2), fma(a, vec4<f32>(w0), b * w1));
    }
    return a * w0 + b * w1 + c * w2;
}

fn weighted2(a: vec4<f32>, b: vec4<f32>, t: f32) -> vec4<f32> {
    if (EXPLICIT_FMA) {
        return fma(b, vec4<f32>(t), a * (1.0 - t));
    }
    return a * (1.0 - t) + b * t;
}

fn cross2(a: f32, b: f32, c: f32, d: f32) -> f32 {
    if (EXPLICIT_FMA) {
        return fma(a, b, -(c * d));
    }
    return a * b - c * d;
}

fn sum2(a: f32, b: f32, w1: f32, w2: f32) -> f32 {
    if (EXPLICIT_FMA) {
        return fma(b, w2, a * w1);
    }
    return a * w1 + b * w2;
}

const PSMCT32: u32 = 0x00u;
const PSMCT24: u32 = 0x01u;
const PSMCT16: u32 = 0x02u;
const PSMCT16S: u32 = 0x0Au;
const PSMT8: u32 = 0x13u;
const PSMT4: u32 = 0x14u;
const PSMT8H: u32 = 0x1Bu;
const PSMT4HL: u32 = 0x24u;
const PSMT4HH: u32 = 0x2Cu;
const PSMZ32: u32 = 0x30u;
const PSMZ24: u32 = 0x31u;
const PSMZ16: u32 = 0x32u;
const PSMZ16S: u32 = 0x3Au;

const T_OFF32: u32 = 0u;
const T_OFFZ32: u32 = 2048u;
const T_OFF16: u32 = 4096u;
const T_OFF16S: u32 = 8192u;
const T_OFFZ16: u32 = 12288u;
const T_OFFZ16S: u32 = 16384u;
const T_OFF8: u32 = 20480u;
const T_OFF4: u32 = 28672u;
const T_LOD: u32 = T_OFF4 + 128u * 128u;

const CLUT_ENTRIES: u32 = 512u;

fn prm(i: u32) -> u32 {
    return params.v[i / 4u][i % 4u];
}

struct Loc {
    word: u32,
    shift: u32,
    mask: u32,
}

fn page_addr(bp: u32, bw: u32, x: u32, y: u32, pw: u32, ph: u32) -> u32 {
    let per_row = max(1u, bw * 64u / pw);
    return bp * 256u + ((x / pw) + (y / ph) * per_row) * 8192u;
}

fn locate(psm: u32, bp: u32, bw: u32, x: u32, y: u32) -> Loc {
    var a = 0u;
    var shift = 0u;
    var mask = 0xFFFFFFFFu;
    switch psm {
        case 0x30u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFFZ32 + (y & 31u) * 64u + (x & 63u)];
        }
        case 0x31u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFFZ32 + (y & 31u) * 64u + (x & 63u)];
            mask = 0xFFFFFFu;
        }
        case 0x01u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            mask = 0xFFFFFFu;
        }
        case 0x02u {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFF16 + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x0Au {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFF16S + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x32u {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFFZ16 + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x3Au {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFFZ16S + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x13u {
            a = page_addr(bp, bw, x, y, 128u, 64u) + tables[T_OFF8 + (y & 63u) * 128u + (x & 127u)];
            shift = (a & 3u) * 8u;
            mask = 0xFFu;
        }
        case 0x14u {
            let n = tables[T_OFF4 + (y & 127u) * 128u + (x & 127u)];
            a = page_addr(bp, bw, x, y, 128u, 128u) + n / 2u;
            shift = (a & 3u) * 8u + (n & 1u) * 4u;
            mask = 0xFu;
        }
        case 0x1Bu {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 24u;
            mask = 0xFFu;
        }
        case 0x24u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 24u;
            mask = 0xFu;
        }
        case 0x2Cu {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 28u;
            mask = 0xFu;
        }
        default {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
        }
    }
    return Loc((a & 0x3FFFFFu) >> 2u, shift, mask);
}

struct Fmt {
    base: u32,
    per_row: u32,
    table: u32,
    bits: u32,
    mask: u32,
}

// The three formats of a setup (colour read by the texture, frame, depth) are worked out once per setup by the processor (fmt_words in gpu.cpp)
// and stored after the setup's 25 fields: worked out here they cost every tile pass the same long switch again.
fn fmt_at(at: u32) -> Fmt {
    return Fmt(data[at], data[at + 1u], data[at + 2u], data[at + 3u], data[at + 4u]);
}

fn addr(f: Fmt, x: u32, y: u32) -> Loc {
    let pws = f.bits & 15u;
    let phs = (f.bits >> 4u) & 15u;
    let amask = (f.bits >> 8u) & 3u;
    let nbit = (f.bits >> 10u) & 1u;
    let n = tables[f.table + ((y & ((1u << phs) - 1u)) << pws) + (x & ((1u << pws) - 1u))];
    let a = f.base + ((x >> pws) + (y >> phs) * f.per_row) * 8192u + (n >> nbit);
    return Loc((a & 0x3FFFFFu) >> 2u, (f.bits >> 11u) + (a & amask) * 8u + (n & nbit) * 4u, f.mask);
}

fn load_at(l: Loc, k: u32) -> u32 {
    return (atomicLoad(&vram[l.word * SCALE * SCALE + k]) >> l.shift) & l.mask;
}

fn read_sample(psm: u32, bp: u32, bw: u32, x: u32, y: u32, k: u32) -> u32 {
    let l = locate(psm, bp, bw, x, y);
    return (atomicLoad(&vram[l.word * SCALE * SCALE + k]) >> l.shift) & l.mask;
}

fn read_pixel(psm: u32, bp: u32, bw: u32, x: u32, y: u32) -> u32 {
    return read_sample(psm, bp, bw, x, y, 0u);
}

// Changes the bits of one pixel that is only part of a word (16-bit and 24-bit formats, 8- and 4-bit uploads) while the threads
// of its neighbours change theirs: `old` is what the pixel's bits are now (shifted down, as load_at gives them), `value` what they
// become. One atomic XOR flips exactly the bits that differ, whatever the neighbours do to their own bits in the meantime; the
// earlier atomic AND followed by an atomic OR cost two read-modify-write trips to memory (lane glow, docs/speed.md). Nothing is
// written when nothing changes.
fn store_diff(l: Loc, k: u32, old: u32, value: u32) {
    let flip = (old ^ value) & l.mask;
    if (flip != 0u) {
        atomicXor(&vram[l.word * SCALE * SCALE + k], flip << l.shift);
    }
}

fn store(l: Loc, k: u32, value: u32) {
    let w = l.word * SCALE * SCALE + k;
    if (l.mask == 0xFFFFFFFFu) {
        atomicStore(&vram[w], value);
        return;
    }
    store_diff(l, k, (atomicLoad(&vram[w]) >> l.shift) & l.mask, value);
}

fn write_sample(psm: u32, bp: u32, bw: u32, x: u32, y: u32, k: u32, value: u32) {
    store(locate(psm, bp, bw, x, y), k, value);
}

fn write_pixel(psm: u32, bp: u32, bw: u32, x: u32, y: u32, value: u32) {
    let l = locate(psm, bp, bw, x, y);
    for (var k = 0u; k < SCALE * SCALE; k = k + 1u) {
        store(l, k, value);
    }
}

fn bits_at(offset: u32, bit: u32, count: u32) -> u32 {
    let w = offset + bit / 32u;
    let s = bit % 32u;
    var v = data[w] >> s;
    if (s + count > 32u) {
        v = v | (data[w + 1u] << (32u - s));
    }
    if (count == 32u) {
        return v;
    }
    return v & ((1u << count) - 1u);
}

fn cache_bits_at(offset: u32, bit: u32, count: u32) -> u32 {
    let w = offset + bit / 32u;
    let s = bit % 32u;
    var v = cache[w] >> s;
    if (s + count > 32u) {
        v = v | (cache[w + 1u] << (32u - s));
    }
    if (count == 32u) {
        return v;
    }
    return v & ((1u << count) - 1u);
}


// One upload command: records of 12 words (prm(0) where, prm(1) how many), one thread per pixel in the order the pixels arrive. With prm(3) = 1
// (gpu.cpp emit_pre, PS2_GPU_UPLOAD_BLOCKS) the records have 16 words and each workgroup takes an 8 x 8 square of a record's rectangle instead:
// word 11 is the record's first square, 12 and 13 the column and row of its top-left square, 14 the squares per row. The same pixel gets the same
// value through the same write as before; only which thread does it changes. The squares make the threads that run side by side write
// neighbouring places of graphics memory (a 32-bit texture's 8 x 8 block is 256 bytes in a row), and the search for the record and the
// division of a pixel's number by the row width are done once per square instead of once per pixel.
@compute @workgroup_size(64)
fn upload(@builtin(global_invocation_id) gid: vec3<u32>, @builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_index) lid: u32) {
    let records = prm(0u);
    var r = 0u;
    var k = 0u;
    var x = 0u;
    var y = 0u;
    if (prm(3u) == 1u) {
        let g = wid.x + wid.y * 1024u;
        if (g >= prm(2u)) {
            return;
        }
        var lo = 0u;
        var hi = prm(1u);
        while (hi - lo > 1u) {
            let mid = (lo + hi) / 2u;
            if (data[records + mid * 16u + 11u] <= g) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        r = records + lo * 16u;
        let b = g - data[r + 11u];
        let across = data[r + 14u];
        let row = b / across;
        let ux = (data[r + 12u] + b - row * across) * 8u + (lid & 7u);
        let uy = (data[r + 13u] + row) * 8u + (lid >> 3u);
        let rrw = data[r + 5u];
        let dx = ux - data[r + 3u];
        let dy = uy - data[r + 4u];
        k = dy * rrw + dx - data[r + 6u];
        if (dx >= rrw || dy > 0x7FFu || k >= data[r + 7u]) {
            return;
        }
        x = ux & 0x7FFu;
        y = uy & 0x7FFu;
    } else {
    let i = gid.x + gid.y * 64u * 1024u;
    if (i >= prm(2u)) {
        return;
    }
    var lo = 0u;
    var hi = prm(1u);
    while (hi - lo > 1u) {
        let mid = (lo + hi) / 2u;
        if (data[records + mid * 12u + 11u] <= i) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    r = records + lo * 12u;
    k = i - data[r + 11u];
    let rrw = data[r + 5u];
    let p = data[r + 6u] + k;
    x = (data[r + 3u] + p % rrw) & 0x7FFu;
    y = (data[r + 4u] + p / rrw) & 0x7FFu;
    }
    let bpp = data[r + 10u] & 0xFFu;
    var v = 0u;
    if ((data[r + 10u] & 0x80000000u) != 0u) {
        v = cache_bits_at(data[r + 8u], data[r + 9u] + k * bpp, bpp);
    } else {
        v = bits_at(data[r + 8u], data[r + 9u] + k * bpp, bpp);
    }
    let psm = data[r + 2u];
    // A depth buffer that is put back as it was read (Digital Devil Saga reads its depth and writes it back in every frame)
    // keeps its finer samples: a read gives the first sample of each pixel, and a write of that same value would otherwise
    // replace the finer depth of a scaled picture with one value per pixel, and the shapes drawn against it afterwards (lights
    // a hair in front of a slanted ceiling) would fail in stripes. A changed value is written to every sample as before.
    if (SCALE > 1u && (psm == 0x30u || psm == 0x31u || psm == 0x32u || psm == 0x3Au)) {
        let l = locate(psm, data[r], data[r + 1u], x, y);
        if (((atomicLoad(&vram[l.word * SCALE * SCALE]) >> l.shift) & l.mask) == (v & l.mask)) {
            return;
        }
    }
    write_pixel(psm, data[r], data[r + 1u], x, y, v);
}

@compute @workgroup_size(64)
fn copy_read(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    let w = prm(5u);
    let n = SCALE * SCALE;
    if (i >= w * prm(6u) * n) {
        return;
    }
    let pixel = i / n;
    let x = (prm(3u) + pixel % w) & 0x7FFu;
    let y = (prm(4u) + pixel / w) & 0x7FFu;
    // TRXREG allows up to 4095 x 4095 pixels, more than the copy area of `scratch` holds: such a copy keeps what fits (an explicit
    // bound, so the draw program needs no run-time checks from wgpu, gpu.cpp PS2_GPU_TRUSTED)
    if (i >= arrayLength(&scratch)) {
        return;
    }
    scratch[i] = read_sample(prm(2u), prm(0u), prm(1u), x, y, i % n);
}

@compute @workgroup_size(64)
fn copy_write(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    let w = prm(5u);
    let h = prm(6u);
    let n = SCALE * SCALE;
    if (i >= w * h * n) {
        return;
    }
    let k = i % n;
    let x = (i / n) % w;
    let y = (i / n) / w;
    // TRXPOS.DIR (prm(7)) only sets the GS scan order for overlapping local-to-local transfers,
    // never mirroring or flipping coordinates; copy_read already snapshots the source into scratch.
    let src_at = (y * w + x) * n + k;
    if (src_at >= arrayLength(&scratch)) {
        return;
    }
    write_sample(prm(2u), prm(0u), prm(1u), (prm(3u) + x) & 0x7FFu, (prm(4u) + y) & 0x7FFu, k, scratch[src_at]);
}

// rawdanger-recomp: Raw Danger's colour filter in one pass (gs.cpp, rdfilter: the formula and how it was checked). Params: 0 frame
// bp, 1 bw, 2 width, 3 height, 4 depth bp, 5 depth psm, 6 brightness palette, 7-9 its weights (B, G, R), 10 / 11 the depth
// palettes, 12-15 the palettes of the four writes. Palettes: 256 entries of 32 bits, CSM1, read from sample 0.
fn rd_entry(cbp: u32, i: u32) -> u32 {
    let j = (i & 0xE7u) | ((i & 8u) << 1u) | ((i & 0x10u) >> 1u);
    return read_pixel(0u, cbp, 1u, j % 16u, j / 16u);
}

fn rd_g(v: u32) -> i32 {
    return i32((v >> 8u) & 255u);
}

fn rd_blend(abcd: u32, cs: i32, cd: i32, a_s: i32, ad: i32, fix: i32) -> i32 {
    let ka = abcd & 3u;
    let kb = (abcd >> 2u) & 3u;
    let kc = (abcd >> 4u) & 3u;
    let kd = (abcd >> 6u) & 3u;
    let a = select(select(0, cd, ka == 1u), cs, ka == 0u);
    let b = select(select(0, cd, kb == 1u), cs, kb == 0u);
    let d = select(select(0, cd, kd == 1u), cs, kd == 0u);
    let c = select(select(fix, ad, kc == 1u), a_s, kc == 0u);
    return clamp(((a - b) * c >> 7u) + d, 0, 255);
}

// rawdanger-recomp: the game's colour filter (gs.cpp rdfilter): the steps of its first page, on every pixel but the first page's.
// prm: 0 frame page, 1 width in pages, 2 3 width height, 4 depth, 5 its format, 6 brightness palette, 7..9 weights (B G R),
// 10 depth palettes, 11..13 them, 14..16 add (1) or set (0), 17 writes (up to 8), 18.. 4 words each: alpha-only | source << 1 (0 depth's
// palette, 1 brightness', 2 a colour), the palette or the colour, the blend (ABCD), FIX
@compute @workgroup_size(64)
fn game_filter(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    let n = SCALE * SCALE;
    let w = prm(2u);
    if (i >= w * prm(3u) * n) {
        return;
    }
    let k = i % n;
    let x = (i / n) % w;
    let y = (i / n) / w;
    if (x < 64u && y < 32u) {
        return;   // the first page: drawn the game's way
    }
    let fl = locate(0u, prm(0u), prm(1u), x, y);
    let c = load_at(fl, k);
    let z = read_sample(prm(5u), prm(4u), prm(1u), x, y, k);
    var l = 0;
    l = min(255, l + ((rd_g(rd_entry(prm(6u), (c >> 16u) & 255u)) * i32(prm(7u))) >> 7u));
    l = min(255, l + ((rd_g(rd_entry(prm(6u), (c >> 8u) & 255u)) * i32(prm(8u))) >> 7u));
    l = min(255, l + ((rd_g(rd_entry(prm(6u), c & 255u)) * i32(prm(9u))) >> 7u));
    var d = 0;
    for (var j = 0u; j < prm(10u) && j < 3u; j = j + 1u) {
        let v = rd_g(rd_entry(prm(11u + j), (z >> (16u - 8u * j)) & 255u));
        d = select(v, min(255, d + v), prm(14u + j) == 1u);
    }
    var a = i32(c >> 24u);
    var ch = array<i32, 3>(i32(c & 255u), i32((c >> 8u) & 255u), i32((c >> 16u) & 255u));
    for (var o = 0u; o < prm(17u) && o < 8u; o = o + 1u) {
        let kind = prm(18u + 4u * o);
        let src = (kind >> 1u) & 3u;
        var sv = prm(19u + 4u * o);
        if (src == 0u) {
            sv = rd_entry(sv, u32(d));
        } else if (src == 1u) {
            sv = rd_entry(sv, u32(l));
        }
        if ((kind & 1u) != 0u) {
            a = i32(sv >> 24u);
            continue;
        }
        let abcd = prm(20u + 4u * o);
        let fix = i32(prm(21u + 4u * o));
        let a_s = i32(sv >> 24u);
        for (var b = 0u; b < 3u; b = b + 1u) {
            ch[b] = rd_blend(abcd, i32((sv >> (8u * b)) & 255u), ch[b], a_s, a, fix);
        }
    }
    store(fl, k, u32(ch[0]) | (u32(ch[1]) << 8u) | (u32(ch[2]) << 16u) | (u32(a) << 24u));
}

// The colour palette load `k` of record `r` reads from graphics memory.
fn clut_read(r: u32, k: u32) -> u32 {
    let cbp = data[r + 2u];
    let cpsm = data[r + 3u];
    if (data[r + 4u] != 0u) {
        return read_pixel(cpsm, cbp, data[r + 7u], data[r + 8u] * 16u + k, data[r + 9u]);
    }
    var x = k & 7u;
    var y = k >> 3u;
    if (data[r + 6u] != 0u) {
        let j = (k & ~0x18u) | ((k & 0x08u) << 1u) | ((k & 0x10u) >> 1u);
        x = j & 15u;
        y = j >> 4u;
    }
    return read_pixel(cpsm, cbp, 1u, x, y);
}

// Which of its own entries a palette load with the slot entries `d` writes into slot entry j: 0 .. d >> 16 - 1, else d >> 16 or more. `d` is
// record word 10 (gpu.cpp, load_clut): the first slot entry it writes in the low half (CSA * 16 with CSM2, CSA's 16 of the low 256 with CSM1,
// 0 for 8-bit indices with CSM1) and how many it writes in the high half (16 for 4-bit indices, 256 for 8-bit); the entries wrap at 512.
fn clut_entry(d: u32, j: u32) -> u32 {
    return (j - (d & 0xFFFFu)) & 511u;
}

const CLUT_CHUNK: u32 = 16u;
const CLUT_NONE: u32 = 0xFFFFFFFFu;

// The palette loads of one command, records prm(0) on, prm(1) of them. Load n fills slot data[r + 1] with the slot before it (data[r]) and
// then its own 16 or 256 entries; the loads of a command use consecutive slots, each the one before's destination (gpu.cpp, load_clut), and
// no slot twice. One after another in one workgroup with a barrier between them, a command of a few hundred loads kept one part of the chip
// busy for most of a millisecond. Now every thread keeps two of the 512 entries in hand and writes them into each load's slot itself, so no
// load waits for the slot before it to land in memory, and the loads are cut into chunks of CLUT_CHUNK, one chunk per workgroup: a chunk's
// entries start from what the last earlier load that writes each entry read (looked for four loads at a time), else from the slot before the
// first load, which is what they held one by one. Graphics memory does not change during the command, so every read gives what it gave then.
@compute @workgroup_size(256)
fn load_clut(@builtin(local_invocation_index) k: u32, @builtin(workgroup_id) wid: vec3<u32>, @builtin(num_workgroups) groups: vec3<u32>) {
    let first = prm(0u);
    let count = prm(1u);
    let before = data[first] * CLUT_ENTRIES;
    let j0 = k;
    let j1 = k + 256u;
    for (var c = wid.x * CLUT_CHUNK; c < count; c = c + groups.x * CLUT_CHUNK) {
        var m0 = CLUT_NONE;
        var m1 = CLUT_NONE;
        var e0 = 0u;
        var e1 = 0u;
        var m = c;
        while (m > 0u && (m0 == CLUT_NONE || m1 == CLUT_NONE)) {
            var d = vec4<u32>(0u);  // 0: writes no entry
            d.x = data[first + (m - 1u) * 12u + 10u];
            if (m > 1u) {
                d.y = data[first + (m - 2u) * 12u + 10u];
            }
            if (m > 2u) {
                d.z = data[first + (m - 3u) * 12u + 10u];
            }
            if (m > 3u) {
                d.w = data[first + (m - 4u) * 12u + 10u];
            }
            for (var i = 0u; i < 4u; i = i + 1u) {
                let di = d[i];
                let a = clut_entry(di, j0);
                let b = clut_entry(di, j1);
                if (m0 == CLUT_NONE && a < (di >> 16u)) {
                    m0 = m - 1u - i;
                    e0 = a;
                }
                if (m1 == CLUT_NONE && b < (di >> 16u)) {
                    m1 = m - 1u - i;
                    e1 = b;
                }
            }
            m = m - min(m, 4u);
        }
        var v0 = 0u;
        var v1 = 0u;
        if (m0 != CLUT_NONE) {
            v0 = clut_read(first + m0 * 12u, e0);
        } else {
            v0 = clut[before + j0];
        }
        if (m1 != CLUT_NONE) {
            v1 = clut_read(first + m1 * 12u, e1);
        } else {
            v1 = clut[before + j1];
        }
        let end = min(c + CLUT_CHUNK, count);
        for (var n = c; n < end; n = n + 1u) {
            let r = first + n * 12u;
            let d = data[r + 10u];
            let a = clut_entry(d, j0);
            let b = clut_entry(d, j1);
            if (a < (d >> 16u)) {
                v0 = clut_read(r, a);
            }
            if (b < (d >> 16u)) {
                v1 = clut_read(r, b);
            }
            let dst = data[r + 1u] * CLUT_ENTRIES;
            clut[dst + j0] = v0;
            clut[dst + j1] = v1;
        }
    }
}

@compute @workgroup_size(8, 8)
fn display(@builtin(global_invocation_id) gid: vec3<u32>) {
    let w = prm(5u) * SCALE;
    let h = prm(6u) * SCALE;
    if (gid.x >= w || gid.y >= h) {
        return;
    }
    let psm = prm(2u);
    var sy = gid.y;
    if (prm(7u) != 0u) {
        sy = gid.y / 2u;
    }
    var c = read_sample(psm, prm(0u), prm(1u), prm(3u) + gid.x / SCALE, prm(4u) + sy / SCALE, (sy % SCALE) * SCALE + gid.x % SCALE);
    if (psm == PSMCT16 || psm == PSMCT16S) {
        c = ((c & 0x1Fu) << 3u) | ((c & 0x3E0u) << 6u) | ((c & 0x7C00u) << 9u);
    }
    c = c | 0xFF000000u;
    // The second read circuit (prm 9..18): its rectangle goes over the picture of the main one (PMODE ALP is 0xFF, all of it shows).
    if (prm(9u) != 0u) {
        let lx = i32(gid.x) - bitcast<i32>(prm(15u)) * i32(SCALE);
        let ly = i32(gid.y) - bitcast<i32>(prm(16u)) * i32(SCALE);
        if (lx >= 0 && ly >= 0 && u32(lx) < prm(17u) * SCALE && u32(ly) < prm(18u) * SCALE) {
            var oy = u32(ly);
            if (prm(7u) != 0u) {
                oy = oy / 2u;
            }
            let opsm = prm(12u);
            var o = read_sample(opsm, prm(10u), prm(11u), prm(13u) + u32(lx) / SCALE, prm(14u) + oy / SCALE, (oy % SCALE) * SCALE + u32(lx) % SCALE);
            if (opsm == PSMCT16 || opsm == PSMCT16S) {
                o = ((o & 0x1Fu) << 3u) | ((o & 0x3E0u) << 6u) | ((o & 0x7C00u) << 9u);
            }
            c = o | 0xFF000000u;
        }
    }
    // DISPLAY allows pictures up to 2048 x 2048, more than a field's area of `scratch` holds: never write past its end
    let at = prm(8u) + gid.y * w + gid.x;
    if (at < arrayLength(&scratch)) {
        scratch[at] = c;
    }
}

struct Setup {
    flags: u32,
    fbp: u32,
    fbw: u32,
    fpsm: u32,
    fbmsk: u32,
    zbp: u32,
    zpsm: u32,
    modes: u32,
    aref: u32,
    fix: u32,
    scax0: i32,
    scax1: i32,
    scay0: i32,
    scay1: i32,
    tbp: u32,
    tbw: u32,
    tpsm: u32,
    tw: u32,
    th: u32,
    cpsm: u32,
    csa: u32,
    minu: u32,
    maxu: u32,
    minv: u32,
    maxv: u32,
    ta0: u32,
    ta1: u32,
    fogcol: u32,
    clut: u32,
    zmax: u32,
    dec: u32,
    tf: Fmt,
    ff: Fmt,
    zf: Fmt,
    // Mipmapping (make_mip in gpu.cpp, docs/mipmap.md): 0 when the texture is sampled as before, else TEX1's fields; `mip_at` is where the
    // setup's table entry starts (word 0 is `mip`, words 1 to 6 the base pointer and buffer width of levels 1 to 6).
    mip: u32,
    mip_at: u32,
}

const F_IIP: u32 = 1u;
const F_TME: u32 = 2u;
const F_FGE: u32 = 4u;
const F_ABE: u32 = 8u;
const F_FST: u32 = 16u;
const F_ZMSK: u32 = 32u;
const F_ATE: u32 = 64u;
const F_DATE: u32 = 128u;
const F_DATM: u32 = 256u;
const F_ZTE: u32 = 512u;
const F_PABE: u32 = 1024u;
const F_COLCLAMP: u32 = 2048u;
const F_FBA: u32 = 4096u;
const F_TCC: u32 = 8192u;
const F_BILINEAR: u32 = 16384u;
const F_AEM: u32 = 32768u;
// rawdanger-recomp v0.10.32: the AO's screen-effect marks (docs/GRAPHICS.md, "The wet pillar and the AO"). F_AO_MARKS: the AO is on;
// the flags' bits 18 to 31 are then the draw's state number (a hash of its texture and alpha test, gpu.cpp, 1 to 16383).
// Past the console's memory in vram (1M words a sample, so from 1M * SCALE^2): first a 16-bit state number per depth half word
// (2M of them, 1M words: the state of the draw that last wrote that depth), then a bit per state number (512 words), set once a
// draw of that state wrote depth while sampling a picture drawn this frame (F_AO_SCREEN: a screen effect, such as the hotel's
// running water: the scene redrawn through a distorting mesh 10 to 18 cm in front of the pillars). The AO neither darkens a pixel
// whose depth came from such a draw nor takes it as an occluder: its triangles' edges came out as stepped dark triangles.
const F_AO_MARKS: u32 = 65536u;
// v0.10.32: the draw samples a picture drawn this frame (gpu.cpp): a screen effect
const F_AO_SCREEN: u32 = 131072u;
fn ao_state(s: Setup) -> u32 {
    return s.flags >> 18u;
}
fn ao_slot(l: Loc) -> u32 {
    return (l.word << 1u) | (l.shift >> 4u);
}
fn ao_base() -> u32 {
    return 1048576u * SCALE * SCALE;
}
fn ao_writer_set(l: Loc, state: u32) {
    let slot = ao_slot(l);
    let w = ao_base() + (slot >> 1u);
    let sh = (slot & 1u) * 16u;
    let old = (atomicLoad(&vram[w]) >> sh) & 0xFFFFu;
    if (old != state) {
        atomicXor(&vram[w], (old ^ state) << sh);
    }
}
fn ao_screen_note(state: u32) {
    let w = ao_base() + 1048576u + (state >> 5u);
    let m = 1u << (state & 31u);
    if ((atomicLoad(&vram[w]) & m) == 0u) {
        atomicOr(&vram[w], m);
    }
}
fn ao_screen_at(l: Loc) -> bool {
    let slot = ao_slot(l);
    let state = (atomicLoad(&vram[ao_base() + (slot >> 1u)]) >> ((slot & 1u) * 16u)) & 0xFFFFu;
    if (state == 0u) {
        return false;
    }
    return (atomicLoad(&vram[ao_base() + 1048576u + (state >> 5u)]) & (1u << (state & 31u))) != 0u;
}

fn load_setup(at: u32) -> Setup {
    var s: Setup;
    s.flags = data[at];
    s.fbp = data[at + 1u];
    s.fbw = data[at + 2u];
    s.fpsm = data[at + 3u];
    s.fbmsk = data[at + 4u];
    s.zbp = data[at + 5u];
    s.zpsm = data[at + 6u];
    s.modes = data[at + 7u];
    s.aref = data[at + 8u];
    s.fix = data[at + 9u];
    s.scax0 = i32(data[at + 10u] & 0xFFFFu);
    s.scax1 = i32(data[at + 10u] >> 16u);
    s.scay0 = i32(data[at + 11u] & 0xFFFFu);
    s.scay1 = i32(data[at + 11u] >> 16u);
    s.tbp = data[at + 12u];
    s.tbw = data[at + 13u];
    s.tpsm = data[at + 14u];
    s.tw = data[at + 15u] & 0xFFu;
    s.th = data[at + 15u] >> 8u;
    s.cpsm = data[at + 16u];
    s.csa = data[at + 17u];
    s.minu = data[at + 18u] & 0xFFFFu;
    s.maxu = data[at + 18u] >> 16u;
    s.minv = data[at + 19u] & 0xFFFFu;
    s.maxv = data[at + 19u] >> 16u;
    s.ta0 = data[at + 20u] & 0xFFu;
    s.ta1 = (data[at + 20u] >> 8u) & 0xFFu;
    s.fogcol = data[at + 21u];
    s.clut = data[at + 22u];
    s.zmax = data[at + 23u];
    s.dec = data[at + 24u];
    s.tf = fmt_at(at + 25u);
    s.ff = fmt_at(at + 30u);
    s.zf = fmt_at(at + 35u);
    s.mip = 0u;
    s.mip_at = 0u;
    return s;
}

fn has(s: Setup, f: u32) -> bool {
    return (s.flags & f) != 0u;
}

fn mode(s: Setup, shift: u32, bits: u32) -> u32 {
    return (s.modes >> shift) & ((1u << bits) - 1u);
}

fn clamp255(v: i32) -> i32 {
    return clamp(v, 0, 255);
}

fn expand16(c: u32, s: Setup) -> u32 {
    let r = (c & 0x1Fu) << 3u;
    let g = ((c >> 5u) & 0x1Fu) << 3u;
    let b = ((c >> 10u) & 0x1Fu) << 3u;
    var a = s.ta0;
    if ((c & 0x8000u) != 0u) {
        a = s.ta1;
    } else if (has(s, F_AEM) && (c & 0x7FFFu) == 0u) {
        a = 0u;
    }
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

fn wrap_coord(v: i32, size: i32, m: u32, mn: u32, mx: u32) -> i32 {
    switch m {
        case 0u {
            return v & (size - 1);
        }
        case 1u {
            return clamp(v, 0, size - 1);
        }
        case 2u {
            return clamp(v, i32(mn), i32(mx));
        }
        default {
            return i32((u32(v) & mn) | mx);
        }
    }
}

fn texel_x(s: Setup, xi: i32) -> u32 {
    return u32(wrap_coord(xi, 1 << s.tw, mode(s, 24u, 2u), s.minu, s.maxu));
}

fn texel_y(s: Setup, yi: i32) -> u32 {
    return u32(wrap_coord(yi, 1 << s.th, mode(s, 26u, 2u), s.minv, s.maxv));
}

var<private> snapshot_lo: u32 = 0u;
var<private> snapshot_hi: u32 = 0u;
// The copy keeps `snapshot_run` words of every `snapshot_stride` (whole pages of a rectangle of the frame); between the runs it holds old data, never read.
var<private> snapshot_stride: u32 = 1u;
var<private> snapshot_run: u32 = 1u;
// A sprite that copies a rendered picture (a colour or depth format) at almost 1:1 but not exactly, with a slight zoom or a
// fractional offset, reads it on the inner-resolution grid (rt_copy, set per pixel in shade_at): texel X / SCALE and sub-sample
// X % SCALE on each axis. Read on the console's grid with the output pixel's own sub-sample, such a copy lands up to one console
// pixel off at SCALE > 1, and the picture blended over the frame draws a blocky fringe around everything with contrast. Digital
// Devil Saga blends the last frame, 0.2 % larger and half a pixel off, over each new one (an afterimage glow); exact 1:1 copies
// are unchanged.
var<private> rt_copy: bool = false;
// 1 / snapshot_stride, so that in_snapshot finds the place in a run without an integer division (the chip has none: it costs a long sequence)
var<private> snapshot_inv: f32 = 1.0;

// Whether graphics memory word `word` is in the batch's snapshot: inside its range and within one of its runs. The remainder by the stride
// comes from a float quotient that is at most one off for these numbers (word counts below 2^24), then put right: exactly what % gives.
fn in_snapshot(word: u32) -> bool {
    if (word < snapshot_lo || word >= snapshot_hi) {
        return false;
    }
    if (snapshot_run >= snapshot_stride) {
        return true;
    }
    let d = word - snapshot_lo;
    var r = i32(d) - i32(u32(f32(d) * snapshot_inv) * snapshot_stride);
    if (r < 0) {
        r = r + i32(snapshot_stride);
    }
    if (r >= i32(snapshot_stride)) {
        r = r - i32(snapshot_stride);
    }
    return u32(r) < snapshot_run;
}

fn load_texel(l: Loc, k: u32) -> u32 {
    if (in_snapshot(l.word)) {
        return (scratch[(l.word - snapshot_lo) * SCALE * SCALE + k] >> l.shift) & l.mask;
    }
    return load_at(l, k);
}

fn fetch_sub(s: Setup, xs: i32, ys: i32) -> u32 {
    let n = i32(SCALE);
    let tx = select(xs / n, (xs - n + 1) / n, xs < 0);
    let ty = select(ys / n, (ys - n + 1) / n, ys < 0);
    return fetch(s, tx, ty, u32(ys - ty * n) * SCALE + u32(xs - tx * n));
}

fn unpack4(c: u32) -> vec4<u32> {
    return vec4<u32>(c & 0xFFu, (c >> 8u) & 0xFFu, (c >> 16u) & 0xFFu, c >> 24u);
}

// The console's bilinear filter spreads over one console texel each way (a tent of half-width 1); on the inner grid that tent is
// exactly the sum of inner-grid bilinear reads at offsets m = -(SCALE-1)..SCALE-1 inner texels, weighted (SCALE - |m|) per axis
// (the tent is linear between multiples of 1/SCALE). So the copy keeps the inner resolution and the blur the game asked for: a
// narrower blur showed the previous frame's fine stripes crisp next to the current ones (flickering lines on striped lights).
fn sample_scaled(s: Setup, uin: f32, vin: f32) -> u32 {
    let nf = f32(SCALE);
    if (!has(s, F_BILINEAR)) {
        return fetch_sub(s, i32(floor(uin * nf)), i32(floor(vin * nf)));
    }
    // The same sum, taken apart by axis: each inner row is filtered across and cut, then the rows are filtered down and cut, in whole
    // numbers, as blend4 cuts its two mixes (rounded once at the end, a copy came out brighter than at native size). The position is
    // taken in whole sixteenths of a console texel first, as the console does; on the inner grid that is SCALE * k + 8 * SCALE - 8
    // sixteenths of an inner texel (k: the console position less half a texel, in sixteenths). Inner pixel x0 + i weighs
    // tent(i) * (16 - g) + tent(i - 1) * g, which is the bilinear sum above, gathered by pixel.
    let n = i32(SCALE);
    let us = n * i32(floor((uin - 0.5) * 16.0)) + 8 * n - 8;
    let vs = n * i32(floor((vin - 0.5) * 16.0)) + 8 * n - 8;
    let x0 = us >> 4u;
    let y0 = vs >> 4u;
    let gx = us & 15;
    let gy = vs & 15;
    let den = u32(16 * n * n);
    var acc = vec4<u32>(0u);
    for (var j = 1 - n; j <= n; j = j + 1) {
        var row = vec4<u32>(0u);
        for (var i = 1 - n; i <= n; i = i + 1) {
            row = row + tent_weight(i, n, gx) * unpack4(fetch_sub(s, x0 + i, y0 + j));
        }
        acc = acc + tent_weight(j, n, gy) * (row / den);
    }
    let o = min(acc / den, vec4<u32>(255u));
    return o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u);
}

// Weight of inner pixel i (from the one left of the position) in sample_scaled: the tent at i and at i - 1, by the position g in sixteenths
fn tent_weight(i: i32, n: i32, g: i32) -> u32 {
    return u32(max(n - abs(i), 0) * (16 - g) + max(n - abs(i - 1), 0) * g);
}

fn unpack4f(c: u32) -> vec4<f32> {
    return vec4<f32>(unpack4(c));
}

// rawdanger-recomp: a bilinear read on the inner-resolution grid (u, v in inner texels, the half-texel shift already taken off), for
// sample_inner (RT_TENT 0). (v0.10.18: a sample a weight of 0 would take is not read: lerp4 gives its first value exactly at 0, so
// the picture is the same to the bit; v0.10.31: kept here, upstream's sample_scaled no longer uses it)
fn bilinear_sub(s: Setup, u: f32, v: f32) -> vec4<f32> {
    let x0 = i32(floor(u));
    let y0 = i32(floor(v));
    let fx = u - f32(x0);
    let fy = v - f32(y0);
    var top = unpack4f(fetch_sub(s, x0, y0));
    if (fx != 0.0) {
        top = lerp4(top, unpack4f(fetch_sub(s, x0 + 1, y0)), fx);
    }
    if (fy == 0.0) {
        return top;
    }
    var bottom = unpack4f(fetch_sub(s, x0, y0 + 1));
    if (fx != 0.0) {
        bottom = lerp4(bottom, unpack4f(fetch_sub(s, x0 + 1, y0 + 1)), fx);
    }
    return lerp4(top, bottom, fy);
}

fn texel_x_hd(s: Setup, xi: i32, hd_shift: u32) -> u32 {
    let m = mode(s, 24u, 2u);
    let mn = select(s.minu << hd_shift, (s.minu << hd_shift) | ((1u << hd_shift) - 1u), m == 3u);
    let mx = select(((s.maxu + 1u) << hd_shift) - 1u, s.maxu << hd_shift, m == 3u);
    return u32(wrap_coord(xi, 1 << (s.tw + hd_shift), m, mn, mx));
}

fn texel_y_hd(s: Setup, yi: i32, hd_shift: u32) -> u32 {
    let m = mode(s, 26u, 2u);
    let mn = select(s.minv << hd_shift, (s.minv << hd_shift) | ((1u << hd_shift) - 1u), m == 3u);
    let mx = select(((s.maxv + 1u) << hd_shift) - 1u, s.maxv << hd_shift, m == 3u);
    return u32(wrap_coord(yi, 1 << (s.th + hd_shift), m, mn, mx));
}

fn fetch(s: Setup, xi: i32, yi: i32, k: u32) -> u32 {
    return fetch_at(s, texel_x(s, xi), texel_y(s, yi), k);
}

fn fetch_at(s: Setup, x: u32, y: u32, k: u32) -> u32 {
    if (s.dec != 0xFFFFFFFFu) {
        // plan_decodes (gpu.cpp) gives a decoded texture only to a setup whose clamp or repeat region lies inside it, so x and y stay inside the
        // texture; the bound keeps the index inside the buffer in any case (in place of wgpu's run-time check, PS2_GPU_TRUSTED)
        let hd_shift = (s.dec >> 28u) & 7u;
        let dec_base = s.dec & 0x0FFFFFFFu;
        return decoded[min(dec_base + (y << (s.tw + hd_shift)) + x, arrayLength(&decoded) - 1u)];
    }
    return convert(s, load_texel(addr(s.tf, x, y), k));
}

fn convert(s: Setup, raw: u32) -> u32 {
    switch s.tpsm {
        case 0x00u, 0x30u {
            return raw;
        }
        case 0x01u, 0x31u {
            var a = s.ta0;
            if (has(s, F_AEM) && (raw & 0xFFFFFFu) == 0u) {
                a = 0u;
            }
            return (raw & 0xFFFFFFu) | (a << 24u);
        }
        case 0x02u, 0x0Au, 0x32u, 0x3Au {
            return expand16(raw, s);
        }
        case 0x13u, 0x1Bu {
            let e = clut[s.clut * CLUT_ENTRIES + (raw & 255u)];
            if (s.cpsm == PSMCT32 || s.cpsm == PSMCT24) {
                return e;
            }
            return expand16(e, s);
        }
        case 0x14u, 0x24u, 0x2Cu {
            let e = clut[s.clut * CLUT_ENTRIES + (((s.csa & 15u) * 16u + (raw & 15u)) & 511u)];
            if (s.cpsm == PSMCT32 || s.cpsm == PSMCT24) {
                return e;
            }
            return expand16(e, s);
        }
        default {
            return raw;
        }
    }
}

fn spread_x(x: u32) -> u32 {
    return (x & 1u) | ((x & 6u) << 1u) | ((x & 8u) << 3u) | ((x & 16u) << 4u) | ((x & 32u) << 5u);
}

fn spread_y(y: u32) -> u32 {
    return ((y & 1u) << 1u) | ((y & 6u) << 3u) | ((y & 8u) << 4u) | ((y & 16u) << 5u);
}

fn tap32(s: Setup, page: u32, n: u32, k: u32) -> u32 {
    let word = ((page + (n << 2u)) & 0x3FFFFFu) >> 2u;
    var raw = 0u;
    if (in_snapshot(word)) {
        raw = scratch[(word - snapshot_lo) * SCALE * SCALE + k];
    } else {
        raw = atomicLoad(&vram[word * SCALE * SCALE + k]);
    }
    return convert(s, raw & s.tf.mask);
}

// The 2D art of a game (text, icons, menus) is mostly sprites that map one texel to one pixel at the PS2's resolution. Upscaled,
// bilinear filtering spreads every texel edge over SCALE pixels and the text looks soft. With SHARP set (PS2_SHARP_2D), such a
// sprite narrows the blend between two texels to the middle of the step: 1 to two upscaled pixels, 2 to one. Inside a texel the
// colour is the texel's own and the edges stay smooth. A sprite that copies an upscaled picture one to one gets closer to the
// picture's own samples too (plain bilinear blends each with the same sample of the neighbouring pixel).
override SHARP: u32 = 0u;
// A 2D piece drawn as two triangles reads its texture only within the native pixels it covers when upscaled, as a sprite does (shade_at;
// PS2_SCALE_EDGES=0 turns it off)
override EDGE_CLAMP: bool = true;
var<private> sharp_sprite: bool = false;
var<private> upscaled_source: bool = false;
var<private> self_tex: bool = false;
var<private> soft_shadow: bool = false;
var<private> soft_cov: f32 = 1.0;   // (v0.10.57: the improved shadow's coverage, the alpha test made soft)

fn sharpen(f: f32) -> f32 {
    return clamp((f - 0.5) * f32(SCALE) * 0.5 * f32(SHARP) + 0.5, 0.0, 1.0);
}

// One sample of an upscaled texture by its position in samples (SCALE per texel each way): the texel, then the sample in it.
fn tap_upscaled(s: Setup, hx: i32, hy: i32) -> u32 {
    let n = i32(SCALE);
    let tx = select(hx / n, (hx - n + 1) / n, hx < 0);
    let ty = select(hy / n, (hy - n + 1) / n, hy < 0);
    return fetch(s, tx, ty, u32(hy - ty * n) * SCALE + u32(hx - tx * n));
}

// Bilinear filtering of a texture the GS drew at the upscaled size (upscaled_source): between its own samples. Filtering between whole
// texels, each read at the sample the target pixel has, put the native pixel grid into copies that are not one to one (Urban
// Reign's knockout trail, a slightly zoomed copy of the last picture laid over the next, showed a mesh of dots and lines).
fn sample_upscaled(s: Setup, uin: f32, vin: f32) -> u32 {
    let u = uin * f32(SCALE) - 0.5;
    let v = vin * f32(SCALE) - 0.5;
    let x0 = i32(floor(u));
    let y0 = i32(floor(v));
    let fx = u - f32(x0);
    let fy = v - f32(y0);
    // rawdanger-recomp v0.10.19: the samples a weight of 0 would take are not read, as in bilinear_sub (blend4 gives the same bits)
    let c00 = tap_upscaled(s, x0, y0);
    var c10 = c00;
    var c01 = c00;
    if (fx != 0.0) {
        c10 = tap_upscaled(s, x0 + 1, y0);
    }
    if (fy != 0.0) {
        c01 = tap_upscaled(s, x0, y0 + 1);
    }
    var c11 = c01;
    if (fx != 0.0 && fy != 0.0) {
        c11 = tap_upscaled(s, x0 + 1, y0 + 1);
    }
    return blend4(c00, c10, c01, c11, fx, fy);
}

// rawdanger-recomp: RT_TENT 0 (PS2_RT_COPY_TENT=0) reads a near 1:1 copy of a rendered picture by its own inner samples
// (bilinear between them) instead of the console's one-texel tent: Raw Danger copies each finished picture into the shown buffer
// with 449 rows from 448 (the tent then softened every edge by about one console pixel at any inner resolution); the tent was
// kept for games that blend an almost 1:1 copy of the last frame over the next.
override RT_TENT: u32 = 1u;

fn sample_inner(s: Setup, uin: f32, vin: f32) -> u32 {
    if (!has(s, F_BILINEAR)) {
        return fetch_sub(s, i32(floor(uin * f32(SCALE))), i32(floor(vin * f32(SCALE))));
    }
    let c = bilinear_sub(s, uin * f32(SCALE) - 0.5, vin * f32(SCALE) - 0.5);
    let o = vec4<u32>(clamp(c + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    return o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u);
}

// rawdanger-recomp v0.10.57: Settings > Picture > Characters' shadows "improved": the game's shadow picture (256 x 128, drawn from a
// light above the characters and laid on the floor pieces under them, gpu.cpp kSoftShadow) read through a small disc of taps instead
// of one: its one-texel hard, stair-stepped edge becomes a soft one about five texels wide (a few centimetres, the shape kept). One
// call site of sample_one in a loop (each copy of the sampler slows the shader's compile); one tap and the same bits otherwise.
fn sample(s: Setup, uin: f32, vin: f32, k: u32) -> u32 {
    let n = select(1u, 9u, soft_shadow);
    var acc = vec4<f32>(0.0);
    var weight = 0.0;
    for (var t = 0u; t < n; t = t + 1u) {
        var du = 0.0;
        var dv = 0.0;
        var w = 1.0;
        if (t >= 1u && t <= 4u) {
            du = select(-1.1, 1.1, (t & 1u) == 1u);
            dv = select(-1.1, 1.1, t >= 3u);
        } else if (t >= 5u) {
            du = select(select(-2.2, 2.2, t == 6u), 0.0, t >= 7u);
            dv = select(0.0, select(-2.2, 2.2, t == 8u), t >= 7u);
            w = 0.5;
        }
        let c = sample_one(s, uin + du, vin + dv, k);
        if (n == 1u) {
            return c;
        }
        acc = acc + w * vec4<f32>(vec4<u32>(c & 0xFFu, (c >> 8u) & 0xFFu, (c >> 16u) & 0xFFu, c >> 24u));
        weight = weight + w;
    }
    let o = vec4<u32>(clamp(acc / weight + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    return o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u);
}

fn sample_one(s: Setup, uin: f32, vin: f32, k: u32) -> u32 {
    if (self_tex) {
        return convert(s, load_at(pix_fl, k));
    }
    if (rt_copy) {
        if (RT_TENT == 0u) {
            return sample_inner(s, uin, vin);
        }
        return sample_scaled(s, uin, vin);
    }
    if (s.dec != 0xFFFFFFFFu) {
        let hd_shift = (s.dec >> 28u) & 7u;
        if (hd_shift > 0u) {
            let scale_f = f32(1u << hd_shift);
            let uhd = uin * scale_f;
            let vhd = vin * scale_f;
            if (!has(s, F_BILINEAR)) {
                return fetch_at(s, texel_x_hd(s, i32(floor(uhd)), hd_shift), texel_y_hd(s, i32(floor(vhd)), hd_shift), k);
            }
            let u = uhd - 0.5;
            let v = vhd - 0.5;
            let x0 = i32(floor(u));
            let y0 = i32(floor(v));
            let xa = texel_x_hd(s, x0, hd_shift);
            let xb = texel_x_hd(s, x0 + 1, hd_shift);
            let ya = texel_y_hd(s, y0, hd_shift);
            let yb = texel_y_hd(s, y0 + 1, hd_shift);
            let hfx = u - f32(x0);
            let hfy = v - f32(y0);
            // (v0.10.19: no read for a weight of 0, as below)
            let h00 = fetch_at(s, xa, ya, k);
            var h10 = h00;
            var h01 = h00;
            if (hfx != 0.0) {
                h10 = fetch_at(s, xb, ya, k);
            }
            if (hfy != 0.0) {
                h01 = fetch_at(s, xa, yb, k);
            }
            var h11 = h01;
            if (hfx != 0.0 && hfy != 0.0) {
                h11 = fetch_at(s, xb, yb, k);
            }
            return blend4(h00, h10, h01, h11, hfx, hfy);
        }
    }
    if (!has(s, F_BILINEAR)) {
        return fetch(s, i32(floor(uin)), i32(floor(vin)), k);
    }
    if (SCALE > 1u && upscaled_source) {
        return sample_upscaled(s, uin, vin);
    }
    let u = uin - 0.5;
    let v = vin - 0.5;
    let x0 = i32(floor(u));
    let y0 = i32(floor(v));
    var fx = u - f32(x0);
    var fy = v - f32(y0);
    if (sharp_sprite) {
        fx = sharpen(fx);
        fy = sharpen(fy);
    }
    let xa = texel_x(s, x0);
    let xb = texel_x(s, x0 + 1);
    let ya = texel_y(s, y0);
    let yb = texel_y(s, y0 + 1);
    if (s.dec == 0xFFFFFFFFu && s.tpsm <= 1u) {
        // 32-bit colour: the page position and the position inside the page are separate sums of the x and the y part
        let pxa = (xa >> 6u) * 8192u + s.tf.base;
        let pxb = (xb >> 6u) * 8192u + s.tf.base;
        let pya = (ya >> 5u) * s.tf.per_row * 8192u;
        let pyb = (yb >> 5u) * s.tf.per_row * 8192u;
        let nxa = spread_x(xa);
        let nxb = spread_x(xb);
        let nya = spread_y(ya);
        let nyb = spread_y(yb);
        // (v0.10.18: the taps a weight of 0 would take are not read; blend4 then gives the same value: see bilinear_sub)
        // (WGSL's select reads both sides: plain branches, so the skipped taps are really not read)
        let t00 = tap32(s, pxa + pya, nxa | nya, k);
        var t10 = t00;
        var t01 = t00;
        if (fx != 0.0) {
            t10 = tap32(s, pxb + pya, nxb | nya, k);
        }
        if (fy != 0.0) {
            t01 = tap32(s, pxa + pyb, nxa | nyb, k);
        }
        var t11 = t01;
        if (fx != 0.0 && fy != 0.0) {
            t11 = tap32(s, pxb + pyb, nxb | nyb, k);
        }
        return blend4(t00, t10, t01, t11, fx, fy);
    }
    let f00 = fetch_at(s, xa, ya, k);
    var f10 = f00;
    var f01 = f00;
    if (fx != 0.0) {
        f10 = fetch_at(s, xb, ya, k);
    }
    if (fy != 0.0) {
        f01 = fetch_at(s, xa, yb, k);
    }
    var f11 = f01;
    if (fx != 0.0 && fy != 0.0) {
        f11 = fetch_at(s, xb, yb, k);
    }
    return blend4(f00, f10, f01, f11, fx, fy);
}

// Mip level n of the texture as a setup of its own (raster.cpp, level_setup): its base pointer and buffer width from the table, its size
// (TW and TH shifted by the level, at least one texel), the region of the clamp modes 2 and 3 shifted the same way, never the decoded copy.
fn level_setup(s: Setup, n: u32) -> Setup {
    var l = s;
    let w = data[s.mip_at + n];
    let bp = w & 0x3FFFu;
    let bw = (w >> 14u) & 0x3Fu;
    l.tbp = bp;
    l.tbw = bw;
    l.tf.base = bp * 256u;
    l.tf.per_row = max(1u, (bw * 64u) >> (s.tf.bits & 15u));
    l.tw = select(0u, s.tw - n, s.tw > n);
    l.th = select(0u, s.th - n, s.th > n);
    l.minu = s.minu >> n;
    l.maxu = s.maxu >> n;
    l.minv = s.minv >> n;
    l.maxv = s.maxv >> n;
    l.dec = 0xFFFFFFFFu;
    return l;
}

fn blend_levels(a: u32, b: u32, f: u32) -> u32 {
    let x = vec4<u32>(a & 0xFFu, (a >> 8u) & 0xFFu, (a >> 16u) & 0xFFu, a >> 24u);
    let y = vec4<u32>(b & 0xFFu, (b >> 8u) & 0xFFu, (b >> 16u) & 0xFFu, b >> 24u);
    let o = (x * (16u - f) + y * f) >> vec4<u32>(4u);
    return o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u);
}

// Whether a setup's pixels can read a mip level above 0 (as mip_top_of in gpu.cpp): MXL > 0, a *_MIPMAP_* reduction filter, and with LCM = 1 a
// K above 0. A setup whose mipmap words only give reduction a filter of its own (MMIN 0 or 1, or MXL 0) reads level 0 like any other, and
// sprites keep the sampling of `point` (shade_at): Digital Devil Saga squeezes a 384-line picture into 160 lines with LCM = 1, K = 0, MMAG
// bilinear, MMIN nearest (so always MMAG, level 0); the finer rows of its last line must not blend in texture row 384, memory past the
// picture (a line along the bottom of its movies at 2x and 3x), which the clamp to the sprite's own pixels in shade_at prevents.
fn mip_levels(s: Setup) -> bool {
    if (!HAS_MIP || s.mip == 0u) {
        return false;
    }
    let mxl = (s.mip >> 1u) & 7u;
    let mmin = (s.mip >> 5u) & 7u;
    if (mxl == 0u || mmin < 2u) {
        return false;
    }
    if ((s.mip & 1u) != 0u) {
        return bitcast<i32>(((s.mip >> 16u) & 0xFFFu) << 20u) > 0;
    }
    return true;
}

struct Pick {
    level: u32,
    frac: u32,
    linear: u32,
}

// Keep the level of detail in sixteenths through the choice of filter, level and blend weight (lod.hpp, raster.cpp).
// Sampling stays in one place in plot(): each copy of sample() makes the shader slower to compile (FXC took minutes with six).
fn mip_pick(s: Setup, q: f32) -> Pick {
    var lod = bitcast<i32>(((s.mip >> 16u) & 0xFFFu) << 20u) >> 20u;
    if ((s.mip & 1u) == 0u) {
        let bits = bitcast<u32>(q);
        let l = (s.mip >> 8u) & 3u;
        let exponent = i32((bits >> 23u) & 255u) - 127;
        let steps = tables[T_LOD + ((bits >> 16u) & 127u)];
        lod -= (16i << l) * exponent + i32((steps >> (8u * l)) & 255u);
    }
    if (lod <= 0) {
        return Pick(0u, 0u, (s.mip >> 4u) & 1u);
    }
    let mmin = (s.mip >> 5u) & 7u;
    if (mmin < 2u) {
        return Pick(0u, 0u, mmin & 1u);
    }
    let linear = select(0u, 1u, mmin >= 4u);
    let mxl = (s.mip >> 1u) & 7u;
    let capped = min(u32(lod), 16u * mxl);
    if ((mmin & 1u) == 0u) {
        return Pick((capped + 8u) >> 4u, 0u, linear);
    }
    return Pick(capped >> 4u, capped & 15u, linear);
}

fn blend4(c00: u32, c10: u32, c01: u32, c11: u32, fx: f32, fy: f32) -> u32 {
    let a = vec4<f32>(vec4<u32>(c00 & 0xFFu, (c00 >> 8u) & 0xFFu, (c00 >> 16u) & 0xFFu, c00 >> 24u));
    let b = vec4<f32>(vec4<u32>(c10 & 0xFFu, (c10 >> 8u) & 0xFFu, (c10 >> 16u) & 0xFFu, c10 >> 24u));
    let c = vec4<f32>(vec4<u32>(c01 & 0xFFu, (c01 >> 8u) & 0xFFu, (c01 >> 16u) & 0xFFu, c01 >> 24u));
    let d = vec4<f32>(vec4<u32>(c11 & 0xFFu, (c11 >> 8u) & 0xFFu, (c11 >> 16u) & 0xFFu, c11 >> 24u));
    // As the GS (raster.cpp, sample_with): the position in whole sixteenths, each row mixed across and cut, then the rows mixed and
    // cut again. All values are whole numbers below 4096, so the floats are exact; * 0.0625 rather than / 16, which may be inexact.
    let gx = floor(fx * 16.0);
    let gy = floor(fy * 16.0);
    let top = floor((a * (16.0 - gx) + b * gx) * 0.0625);
    let bottom = floor((c * (16.0 - gx) + d * gx) * 0.0625);
    let o = vec4<u32>(min(floor((top * (16.0 - gy) + bottom * gy) * 0.0625), vec4<f32>(255.0)));
    return o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u);
}

fn read_frame(s: Setup, l: Loc, k: u32) -> u32 {
    let raw = load_at(l, k);
    switch s.fpsm {
        case 0x01u {
            return raw | 0x80000000u;
        }
        case 0x02u, 0x0Au {
            var a = 0u;
            if ((raw & 0x8000u) != 0u) {
                a = 0x80000000u;
            }
            return ((raw & 0x1Fu) << 3u) | (((raw >> 5u) & 0x1Fu) << 11u) | (((raw >> 10u) & 0x1Fu) << 19u) | a;
        }
        default {
            return raw;
        }
    }
}

fn pack16(v: u32) -> u32 {
    var a = 0u;
    if ((v & 0x80000000u) != 0u) {
        a = 0x8000u;
    }
    return ((v >> 3u) & 0x1Fu) | (((v >> 11u) & 0x1Fu) << 5u) | (((v >> 19u) & 0x1Fu) << 10u) | a;
}

fn write_frame(s: Setup, l: Loc, k: u32, c: u32, mask: u32) {
    switch s.fpsm {
        case 0x02u, 0x0Au {
            let old = load_at(l, k);
            var m16 = pack16(mask);
            if ((mask & 0x80000000u) != 0u) {
                m16 = m16 | 0x8000u;
            }
            store_diff(l, k, old, (pack16(c) & ~m16) | (old & m16));
        }
        case 0x01u {
            let l32 = Loc(l.word, 0u, 0xFFFFFFFFu);
            let old = load_at(l32, k);
            let m = mask | 0xFF000000u;
            store(l32, k, (c & ~m) | (old & m));
        }
        default {
            if (l.mask != 0xFFFFFFFFu) {
                let old = load_at(l, k);
                store_diff(l, k, old, (c & ~mask) | (old & mask));
                return;
            }
            var v = c;
            if (mask != 0u) {
                let old = load_at(l, k);
                v = (c & ~mask) | (old & mask);
            }
            store(l, k, v);
        }
    }
}

struct Attr {
    r: f32,
    g: f32,
    b: f32,
    a: f32,
    s: f32,
    t: f32,
    q: f32,
    f: f32,
    z: u32,
}

// The frame and depth places of this thread's pixel for the current set-up (raster, worked out again only when the set-up changes): they
// depend on nothing else, and working them out for every shape cost two table reads, each a trip to memory before the pixel's own.
var<private> pix_fl: Loc;
var<private> pix_zl: Loc;

// A batch whose frame and depth buffer share memory (prm 11, its serial, is not 0; gpu.cpp, flush_batch). The frame and depth formats lay out
// their blocks differently, so one pixel's colour can land in the word that holds another pixel's depth, and the two threads would write it in
// no fixed order (God of War's ship: a different picture every run). Here each thread keeps its pixel's depth to itself: it starts from the
// memory as it was before the batch (the batch copy, which then covers the shared words) and goes on with the depths this pixel's shapes write,
// so the depth test sees exactly what it would see alone. The depth is written to the batch's list in `scratch` (prm 10) instead of to memory,
// and zmerge writes it after all colours: where a word is both, the depth is written last, the same in every run.
var<private> alias_serial: u32 = 0u;
var<private> alias_z: u32 = 0u;
var<private> alias_have = false;
var<private> alias_written = false;

// The depth now at the pixel's depth place: memory, or in a shared batch the thread's own copy.
fn depth_at(k: u32) -> u32 {
    if (alias_serial == 0u) {
        return load_at(pix_zl, k);
    }
    if (!alias_have) {
        alias_have = true;
        if (in_snapshot(pix_zl.word)) {
            alias_z = (scratch[(pix_zl.word - snapshot_lo) * SCALE * SCALE + k] >> pix_zl.shift) & pix_zl.mask;
        } else {
            alias_z = load_at(pix_zl, k);
        }
    }
    return alias_z;
}

// The scissor, the scan mask and the depth test of a pixel, done by shade_at as soon as the shape's depth there is known, before its colour
// and texture coordinates are worked out (plot then skips them). They only read, so doing them first changes nothing drawn; but in the God of
// War fights every covered pixel of a third of the (shape, 8 x 2 group) pairs fails the depth test, and such a group now leaves before the
// attribute sums.
fn early(s: Setup, x: i32, y: i32, k: u32, zin: u32) -> bool {
    if (x < s.scax0 || x > s.scax1 || y < s.scay0 || y > s.scay1) {
        return false;
    }
    let scanmsk = mode(s, 28u, 2u);
    if (scanmsk == 2u && (y & 1) == 0) {
        return false;
    }
    if (scanmsk == 3u && (y & 1) != 0) {
        return false;
    }
    if (has(s, F_ZTE)) {
        let ztst = mode(s, 8u, 2u);
        if (ztst == 0u) {
            return false;
        }
        if (ztst != 1u) {
            let z = min(zin, s.zmax);
            let old = depth_at(k) & s.zmax;
            if ((ztst == 2u && z < old) || (ztst == 3u && z <= old)) {
                return false;
            }
        }
    }
    return true;
}

fn plot(s: Setup, x: i32, y: i32, k: u32, at: Attr) {
    let ux = u32(x);
    let uy = u32(y);
    let z = min(at.z, s.zmax);
    let fl = pix_fl;
    var zl = Loc(0u, 0u, 0u);

    var dst = 0u;
    var have_dst = false;
    if (has(s, F_DATE)) {
        dst = read_frame(s, fl, k);
        have_dst = true;
        if (((dst & 0x80000000u) != 0u) != has(s, F_DATM)) {
            return;
        }
    }

    let zte = has(s, F_ZTE);
    if (zte) {
        zl = pix_zl;
    }

    var r = i32(at.r);
    var g = i32(at.g);
    var b = i32(at.b);
    var a = i32(at.a);
    if (has(s, F_TME)) {
        var u: f32;
        var v: f32;
        var q = 1.0;
        var nu = 0.0;
        var nv = 0.0;
        if (has(s, F_FST)) {
            u = at.s / 16.0;
            v = at.t / 16.0;
        } else {
            q = at.q;
            if (q == 0.0) {
                q = 1.0;
            }
            nu = at.s / q;
            nv = at.t / q;
            u = nu * f32(1u << s.tw);
            v = nv * f32(1u << s.th);
        }
        // One level (two when *_MIPMAP_LINEAR blends): without mipmap words that is level 0 with the setup as it is, as before.
        var base = s;
        var p = Pick(0u, 0u, 0u);
        if (HAS_MIP && s.mip != 0u) {
            p = mip_pick(s, q);
            if (p.linear != 0u) {
                base.flags = base.flags | F_BILINEAR;
            } else {
                base.flags = base.flags & ~F_BILINEAR;
            }
        }
        let levels = select(1u, 2u, p.frac != 0u);
        var t = 0u;
        for (var i = 0u; i < levels; i = i + 1u) {
            let n = p.level + i;
            var l = base;
            var lu = u;
            var lv = v;
            if (n != 0u) {
                l = level_setup(base, n);
                if (has(s, F_FST)) {
                    lu = u / f32(1u << n);
                    lv = v / f32(1u << n);
                } else {
                    lu = nu * f32(1u << l.tw);
                    lv = nv * f32(1u << l.th);
                }
            }
            let c = sample(l, lu, lv, k);
            if (i == 0u) {
                t = c;
            } else {
                t = blend_levels(t, c, p.frac);
            }
        }
        let tr = i32(t & 0xFFu);
        let tg = i32((t >> 8u) & 0xFFu);
        let tb = i32((t >> 16u) & 0xFFu);
        let ta = i32(t >> 24u);
        let tcc = has(s, F_TCC);
        switch mode(s, 20u, 2u) {
            case 0u {
                r = clamp255((tr * r) >> 7u);
                g = clamp255((tg * g) >> 7u);
                b = clamp255((tb * b) >> 7u);
                if (tcc) {
                    a = clamp255((ta * a) >> 7u);
                }
            }
            case 1u {
                r = tr;
                g = tg;
                b = tb;
                if (tcc) {
                    a = ta;
                }
            }
            case 2u {
                r = clamp255(((tr * r) >> 7u) + a);
                g = clamp255(((tg * g) >> 7u) + a);
                b = clamp255(((tb * b) >> 7u) + a);
                if (tcc) {
                    a = clamp255(ta + a);
                }
            }
            default {
                r = clamp255(((tr * r) >> 7u) + a);
                g = clamp255(((tg * g) >> 7u) + a);
                b = clamp255(((tb * b) >> 7u) + a);
                if (tcc) {
                    a = ta;
                }
            }
        }
    }
    if (has(s, F_FGE)) {
        let f = i32(at.f);
        let fr = i32(s.fogcol & 0xFFu);
        let fg = i32((s.fogcol >> 8u) & 0xFFu);
        let fb = i32((s.fogcol >> 16u) & 0xFFu);
        r = (f * r + (255 - f) * fr) >> 8u;
        g = (f * g + (255 - f) * fg) >> 8u;
        b = (f * b + (255 - f) * fb) >> 8u;
    }

    var write_fb = true;
    var write_z = !has(s, F_ZMSK);
    var write_alpha = true;
    soft_cov = 1.0;
    if (has(s, F_ATE)) {
        let av = u32(a);
        var ok = false;
        switch mode(s, 0u, 3u) {
            case 0u {
                ok = false;
            }
            case 1u {
                ok = true;
            }
            case 2u {
                ok = av < s.aref;
            }
            case 3u {
                ok = av <= s.aref;
            }
            case 4u {
                ok = av == s.aref;
            }
            case 5u {
                ok = av >= s.aref;
            }
            case 6u {
                ok = av > s.aref;
                // v0.10.57: the improved shadow: the game's darkening passes where the picture's alpha lifts the vertex's over the
                // reference (any texel of the shape: a hard edge, and a blurred picture only moved it out); here the alpha over the
                // reference is how much of the pixel the shape covers, so the edge fades instead
                if (soft_shadow) {
                    soft_cov = clamp(f32(i32(av) - i32(s.aref)) / 64.0, 0.0, 1.0);
                }
            }
            default {
                ok = av != s.aref;
            }
        }
        if (!ok) {
            switch mode(s, 4u, 2u) {
                case 0u {
                    return;
                }
                case 1u {
                    write_z = false;
                }
                case 2u {
                    write_fb = false;
                }
                default {
                    write_z = false;
                    write_alpha = false;
                }
            }
        }
    }

    if (write_fb) {
        let colclamp = has(s, F_COLCLAMP);
        if (has(s, F_ABE) && (!has(s, F_PABE) || (a & 0x80) != 0)) {
            let ba = mode(s, 12u, 2u);
            let bb = mode(s, 14u, 2u);
            let bc = mode(s, 16u, 2u);
            let bd = mode(s, 18u, 2u);
            // rawdanger-recomp v0.10.19: the frame is read only when the sum takes something from it (Cd as A, B or D, Ad as C); a sum of
            // the source alone, (Cs - 0) * As + 0 and the like, wrote the same with a read of memory for nothing
            if (!have_dst && (ba == 1u || bb == 1u || bc == 1u || bd == 1u)) {
                dst = read_frame(s, fl, k);
            }
            let cd = vec3<i32>(i32(dst & 0xFFu), i32((dst >> 8u) & 0xFFu), i32((dst >> 16u) & 0xFFu));
            let cs = vec3<i32>(r, g, b);
            let ad = i32(dst >> 24u);
            var cc = i32(s.fix);
            if (bc == 0u) {
                cc = a;
            } else if (bc == 1u) {
                cc = ad;
            }
            var av = vec3<i32>(0);
            var bv = vec3<i32>(0);
            var dv = vec3<i32>(0);
            if (ba == 0u) {
                av = cs;
            } else if (ba == 1u) {
                av = cd;
            }
            if (bb == 0u) {
                bv = cs;
            } else if (bb == 1u) {
                bv = cd;
            }
            if (bd == 0u) {
                dv = cs;
            } else if (bd == 1u) {
                dv = cd;
            }
            var o = (((av - bv) * cc) >> vec3<u32>(7u)) + dv;
            if (soft_cov < 1.0) {   // (v0.10.57: the improved shadow's soft edge, above)
                o = cd + vec3<i32>(round(vec3<f32>(o - cd) * soft_cov));
            }
            if (colclamp) {
                o = clamp(o, vec3<i32>(0), vec3<i32>(255));
            } else {
                o = o & vec3<i32>(0xFF);
            }
            r = o.x;
            g = o.y;
            b = o.z;
        } else if (!colclamp) {
            r = r & 0xFF;
            g = g & 0xFF;
            b = b & 0xFF;
        }
        var out_a = u32(a & 0xFF);
        if (has(s, F_FBA)) {
            out_a = out_a | 0x80u;
        }
        var mask = s.fbmsk;
        if (!write_alpha) {
            mask = mask | 0xFF000000u;
        }
        write_frame(s, fl, k, u32(r) | (u32(g) << 8u) | (u32(b) << 16u) | (out_a << 24u), mask);
    }
    if (write_z && zte) {
        // v0.10.32: a screen effect writing depth (F_AO_SCREEN: the hotel's running water) is no solid surface: its state is noted
        if (has(s, F_AO_MARKS) && has(s, F_AO_SCREEN) && k == 0u) {
            ao_screen_note(ao_state(s));
        }
        if (alias_serial != 0u) {
            alias_z = z & zl.mask;
            alias_have = true;
            alias_written = true;
            if (has(s, F_AO_MARKS) && k == 0u) {
                ao_writer_set(zl, ao_state(s));   // (zmerge writes the depth itself later)
            }
        } else {
            store(zl, k, z);
            if (has(s, F_AO_MARKS) && k == 0u) {
                ao_writer_set(zl, ao_state(s));
            }
        }
    }
}

const PRIM_WORDS: u32 = 28u;
const SETUP_WORDS: u32 = 40u;
const MIP_WORDS: u32 = 8u;

fn fat(i: u32) -> f32 {
    return bitcast<f32>(data[i]);
}

fn vertex_attr(p: u32, n: u32) -> vec4<f32> {
    let c = data[p + 12u + n];
    return vec4<f32>(f32(c & 0xFFu), f32((c >> 8u) & 0xFFu), f32((c >> 16u) & 0xFFu), f32(c >> 24u));
}

fn vertex_tex(p: u32, n: u32) -> vec4<f32> {
    return vec4<f32>(fat(p + 15u + n * 3u), fat(p + 16u + n * 3u), fat(p + 17u + n * 3u), f32((data[p + 11u] >> (n * 8u)) & 0xFFu));
}

fn z_at(p: u32, d: f32) -> u32 {
    let z0 = data[p + 24u];
    let step = floor(d);
    if (step >= 0.0) {
        return z0 + u32(min(step, f32(0xFFFFFFFFu - z0)));
    }
    return z0 - u32(min(-step, f32(z0)));
}

fn edge_in(w: f32, inclusive: u32) -> bool {
    return w > 0.0 || (w == 0.0 && inclusive != 0u);
}

// The edge from (ax, ay) to (bx, by) at (qx, qy), positive on its left, always worked out from the lower of its two corners. Two
// triangles that share an edge name its corners in opposite orders, and only the same operations in the same order give exactly
// opposite values there: a shader compiler may fuse a*b - c*d into one fma, and fma(a, b, -cd) is not -fma(c, d, -ab) in the last
// bit. A sample that lies on the shared edge (at 3x every few samples along the diagonal of a full-screen fade, whose vertices sit
// on whole pixels while the samples sit on thirds) then went to both halves (drawn twice, a dark dot in a fade) or to neither (a
// dot of the picture below showing through a black screen). Computed one way for both, it goes to exactly one, by the edge rule.
fn edge_at(ax: f32, ay: f32, bx: f32, by: f32, qx: f32, qy: f32) -> f32 {
    let swap = bx < ax || (bx == ax && by < ay);
    let lx = select(ax, bx, swap);
    let ly = select(ay, by, swap);
    let hx = select(bx, ax, swap);
    let hy = select(by, ay, swap);
    let w = cross2(lx - qx, hy - qy, hx - qx, ly - qy);
    return select(w, -w, swap);
}

fn shade_at(p: u32, s: Setup, x: i32, y: i32, k: u32, px: f32, py: f32) {
    rt_copy = false;
    // word 1: the kind of shape in the low byte, bit 8 when the texture is an upscaled picture the GS drew (gpu.cpp, kUpscaledSource),
    // bit 9 when a nearest triangle reads strictly its own framebuffer pixel (gpu.cpp, kSelfTex)
    let kind = data[p + 1u] & 0xFFu;
    upscaled_source = (data[p + 1u] & 0x100u) != 0u;
    self_tex = (data[p + 1u] & 0x200u) != 0u;
    soft_shadow = (data[p + 1u] & 0x400u) != 0u;   // (v0.10.57: gpu.cpp kSoftShadow)
    var at: Attr;
    sharp_sprite = false;
    switch kind {
        case 0u {
            let x0 = fat(p + 4u);
            let y0 = fat(p + 5u);
            let x1 = fat(p + 6u);
            let y1 = fat(p + 7u);
            let x2 = fat(p + 8u);
            let y2 = fat(p + 9u);
            let inv = fat(p + 10u);
            let s0 = edge_at(x1, y1, x2, y2, px, py) * inv;
            let s1 = edge_at(x2, y2, x0, y0, px, py) * inv;
            let c2 = edge_at(x0, y0, x1, y1, px, py) * inv;
            let inclusive = data[p + 27u];
            // An edge that is exactly horizontal or vertical decides coverage at the console pixel's centre, as a sprite does
            // below: 2D pieces laid side by side for the console's grid (Digital Devil Saga's solar-noise dial is two
            // rectangles, x 27-56.5 and 57-86.5) leave a gap narrower than a pixel that covers no console pixel centre but
            // does cover the finer samples of a scaled picture (a seam). Slanted edges keep the finer samples.
            let cx = f32(x);
            let cy = f32(y);
            // Only for half of an upright rectangle (one horizontal and one vertical edge) at one depth, i.e. a 2D piece: its
            // other half shares the slanted edge and tests it the same way. A triangle with a single straight edge next to other
            // triangles' slanted edges would decide that line differently from its neighbours (specks along the dial's inner
            // fan, drawn untextured), and small 3D triangles often have straight edges by chance on the 1/16-pixel grid (specks
            // in hair). So: textured, one depth, one horizontal and one vertical edge.
            let flat = y0 == y1 || y1 == y2 || y2 == y0;
            let upright = x0 == x1 || x1 == x2 || x2 == x0;
            let level = fat(p + 25u) == 0.0 && fat(p + 26u) == 0.0;
            let rect = SCALE > 1u && flat && upright && level && has(s, F_TME);
            let a0 = rect && (x1 == x2 || y1 == y2);
            let a1 = rect && (x2 == x0 || y2 == y0);
            let a2 = rect && (x0 == x1 || y0 == y1);
            let ce0 = edge_at(x1, y1, x2, y2, cx, cy) * inv;
            let ce1 = edge_at(x2, y2, x0, y0, cx, cy) * inv;
            let ce2 = edge_at(x0, y0, x1, y1, cx, cy) * inv;
            // Such a half covers a sample only when the console pixel's centre lies in the whole rectangle, i.e. the triangle's
            // bounding box (left and top inclusive, as the edge rule): the half's own two straight edges are only two of the
            // rectangle's four. Tested on those two alone, the half below a diagonal took the samples next to its far corner whose
            // pixel centre is in the rectangle to its left or above, while that rectangle took them too (its pixel), and the
            // samples there that neither half wanted stayed empty: every shared edge of a mesh of 2D pieces drew a line, bright
            // where an added glow was drawn twice (Medal of Honor: Vanguard's muzzle flash at 4x, public #114).
            let rx0 = min(x0, min(x1, x2));
            let rx1 = max(x0, max(x1, x2));
            let ry0 = min(y0, min(y1, y2));
            let ry1 = max(y0, max(y1, y2));
            if (rect && (cx < rx0 || cx >= rx1 || cy < ry0 || cy >= ry1)) {
                return;
            }
            // Inside the rectangle the diagonal decides at the sample (the two halves meet there at the finer resolution); a sample
            // outside the rectangle (past its right or bottom edge, in a pixel whose centre is inside) belongs to the half that holds
            // the pixel's centre, as on the console, and takes its colour, texture coordinates and depth from that centre on the axis
            // it is outside on only, not from beyond the shape: past the right edge it keeps its own row, past the bottom edge its own
            // column. Moved to the centre on both, every sample of such a column took the colour of the console pixel's top row, so a
            // detail finer than a console row inside it was lost there: a break in a thin line at 2x and up wherever two 2D pieces
            // leave a gap narrower than a pixel (the top outline of Digital Devil Saga's move-name banner, pieces x 134-243.5,
            // 244-268.5, 269-273.5 and 274-383.5). Both halves see the same rectangle, so each such sample is taken by exactly one of them; a sliver
            // whose straight edge passes a pixel centre does not spread into the rows beyond it (lines along the rain ripples).
            let inside = px >= rx0 && px < rx1 && py >= ry0 && py < ry1;
            let at_s = !rect || inside;
            let in0 = a0 || edge_in(select(ce0, s0, at_s), inclusive & 1u);
            let in1 = a1 || edge_in(select(ce1, s1, at_s), inclusive & 2u);
            let in2 = a2 || edge_in(select(ce2, c2, at_s), inclusive & 4u);
            if (!in0 || !in1 || !in2) {
                return;
            }
            let extended = !at_s;
            var qx = select(px, cx, extended && px >= rx1);
            var qy = select(py, cy, extended && py >= ry1);
            // The finer samples of the last native pixel row and column lie past its corner (x + 1/SCALE ...), where a 2D piece's
            // texture coordinates run on beyond the texels the console reads: the neighbour on the texture sheet (another letter,
            // another icon, the sheet's border) shows as a thin line along the piece's right and bottom edges, filtered or not (lines
            // around text and in menus at 2x and up). As for sprites: the colour, texture coordinates and depth are taken within the
            // native pixels the rectangle covers, so its edges end on its own texels as at native size; inside it nothing changes.
            // Only the last native column and row move (the samples there all take the place of its corner, which the console reads);
            // at 1x `rect` is false. An upscaled picture read back by its own samples (a full-screen effect drawn in strips) is left
            // alone, as for sprites: its samples lie inside the native pixels it covers, and flattening them would make each strip's
            // last column blocky.
            if (rect && EDGE_CLAMP && !upscaled_source) {
                let ax = ceil(rx0);
                let ay = ceil(ry0);
                qx = clamp(qx, ax, max(ax, ceil(rx1) - 1.0));
                qy = clamp(qy, ay, max(ay, ceil(ry1) - 1.0));
            }
            let w0 = cross2(x1 - qx, y2 - qy, x2 - qx, y1 - qy) * inv;
            let w1 = cross2(x2 - qx, y0 - qy, x0 - qx, y2 - qy) * inv;
            let w2 = 1.0 - w0 - w1;
            let tz = z_at(p, sum2(fat(p + 25u), fat(p + 26u), w1, w2));
            if (!early(s, x, y, k, tz)) {
                return;
            }
            // Colour and fog as the first vertex's value plus weighted differences, like the depth: a value that is the same
            // at all vertices (flat shading) comes out exactly instead of a hair below, which truncation would turn into one
            // less (raster.cpp, lerp3).
            let c0 = vertex_attr(p, 0u);
            let c = bary4(c0, vertex_attr(p, 1u), vertex_attr(p, 2u), w1, w2);
            let t0 = vertex_tex(p, 0u);
            let t1 = vertex_tex(p, 1u);
            let t2 = vertex_tex(p, 2u);
            var t = weighted4(t0, t1, t2, w0, w1, w2);
            t.w = bary1(t0.w, t1.w, t2.w, w1, w2);
            at = Attr(c.x, c.y, c.z, c.w, t.x, t.y, t.z, t.w, tz);
        }
        case 1u {
            let x0 = fat(p + 4u);
            let y0 = fat(p + 5u);
            let dx = fat(p + 6u);
            let dy = fat(p + 7u);
            if (SCALE > 1u && (f32(x) < min(x0, x0 + dx) || f32(x) >= max(x0, x0 + dx) || f32(y) < min(y0, y0 + dy) || f32(y) >= max(y0, y0 + dy))) {
                return;
            }
            if (!early(s, x, y, k, data[p + 24u])) {
                return;
            }
            let a = vertex_tex(p, 0u);
            let b = vertex_tex(p, 1u);
            var du = b.x - a.x;
            var dv = b.y - a.y;
            if (has(s, F_FST)) {
                du = du / 16.0;
                dv = dv / 16.0;
            } else {
                var q = b.z;
                if (q == 0.0) {
                    q = 1.0;
                }
                du = du / q * f32(1u << s.tw);
                dv = dv / q * f32(1u << s.th);
            }
            // one texel to one pixel at the PS2's resolution (within 2 %): 2D art drawn at its own size
            sharp_sprite = SHARP != 0u && SCALE > 1u && abs(abs(du) - abs(dx)) <= abs(dx) * 0.02 && abs(abs(dv) - abs(dy)) <= abs(dy) * 0.02;
            // The GS samples a pixel at its top left corner, and 2D art is laid out for that: a sprite from x.5 with texels from u.5
            // puts every pixel on a texel centre. Upscaled, the samples x, x + 1/SCALE ... spread from that corner
            // across the pixel, so half of them fell between two texels and blended them: text was soft and half a pixel off. Each
            // sample stands for its own place in the pixel instead (its centre, less the half pixel the corner is from the middle).
            let centre = select(0.0, 0.5 / f32(SCALE) - 0.5, SCALE > 1u);
            var ux = px + centre;
            var uy = py + centre;
            let is_hd_override = s.dec != 0xFFFFFFFFu && ((s.dec >> 28u) & 7u) > 0u;
            let direct = s.tpsm == 0x00u || s.tpsm == 0x01u || s.tpsm == 0x02u || s.tpsm == 0x0Au || s.tpsm >= 0x30u;
            // (a bilinear read of an upscaled picture is exact one to one by itself: snapped, all its samples would read the same spot)
            let point = has(s, F_TME) && !is_hd_override && (!has(s, F_BILINEAR) || (direct && !upscaled_source)) && !mip_levels(s);
            let near_x = abs(abs(du) - abs(dx)) <= abs(dx) * 0.05;
            let near_y = abs(abs(dv) - abs(dy)) <= abs(dy) * 0.05;
            let exact = abs(du) >= abs(dx) * 0.999 && abs(dv) >= abs(dy) * 0.999;
            rt_copy = SCALE > 1u && has(s, F_TME) && direct && s.dec == 0xFFFFFFFFu && near_x && near_y && !exact;
            // A sprite drawn one texel to one pixel reads at the console pixel's corner, as at native size. A picture shrunk onto
            // the screen does not: snapped, every sample of a pixel read the same spot and the picture came out at the console's
            // resolution in blocks of SCALE x SCALE (Digital Devil Saga's movies, 384 lines squeezed into 160, at 4x). Its
            // samples keep their own places; the clamp below keeps them on the texels the sprite covers.
            if (point && near_x && abs(du) >= abs(dx) * 0.999) {
                ux = f32(x);
            }
            if (point && near_y && abs(dv) >= abs(dy) * 0.999) {
                uy = f32(y);
            }
            let cx = f32(x);
            let cy = f32(y);
            if (SCALE > 1u && (cx < min(x0, x0 + dx) || cx >= max(x0, x0 + dx) || cy < min(y0, y0 + dy) || cy >= max(y0, y0 + dy))) {
                return;
            }
            // Upscaled, the extra samples of the last native pixel row and column sit past it (x + 1/3, x + 2/3 ...), so a bilinear
            // sprite reads up to most of a texel beyond the ones it covers at native size: the neighbour in the texture shows as a
            // line along that edge (button icons cut from a sheet get a dark line under them). Keep the sample within the native
            // pixels the sprite covers: inside it still blends smoothly, at its edges it ends on its own texels as at native size.
            // (An upscaled picture read by its own samples needs no such clamp: they lie inside the native pixels the sprite covers.)
            if (SCALE > 1u && !upscaled_source) {
                let ax = ceil(min(x0, x0 + dx));
                let ay = ceil(min(y0, y0 + dy));
                ux = clamp(ux, ax, max(ax, ceil(max(x0, x0 + dx)) - 1.0));
                uy = clamp(uy, ay, max(ay, ceil(max(y0, y0 + dy)) - 1.0));
            }
            var tx = 0.0;
            var ty = 0.0;
            if (dx != 0.0) {
                tx = (ux - x0) / dx;
            }
            if (dy != 0.0) {
                ty = (uy - y0) / dy;
            }
            let c = vertex_attr(p, 1u);
            at = Attr(c.x, c.y, c.z, c.w, lerp1(a.x, b.x, tx), lerp1(a.y, b.y, ty), b.z, b.w, data[p + 24u]);
        }
        case 2u {
            let x0 = fat(p + 4u);
            let y0 = fat(p + 5u);
            let x1 = fat(p + 6u);
            let y1 = fat(p + 7u);
            let steps = i32(data[p + 8u]);
            let count = max(steps, 1);
            var guess = 0;
            if (abs(x1 - x0) >= abs(y1 - y0)) {
                if (x1 != x0) {
                    guess = i32(round((px - x0) / (x1 - x0) * f32(steps)));
                }
            } else {
                guess = i32(round((py - y0) / (y1 - y0) * f32(steps)));
            }
            var hit = -1;
            for (var k = guess - 1; k <= guess + 1; k = k + 1) {
                if (k < 0 || k >= count || hit >= 0) {
                    continue;
                }
                var t = 0.0;
                if (steps != 0) {
                    t = f32(k) / f32(steps);
                }
                if (i32(round(x0 + (x1 - x0) * t)) == x && i32(round(y0 + (y1 - y0) * t)) == y) {
                    hit = k;
                }
            }
            if (hit < 0) {
                return;
            }
            var t = 0.0;
            if (steps != 0) {
                t = f32(hit) / f32(steps);
            }
            let lz = z_at(p, fat(p + 25u) * t);
            if (!early(s, x, y, k, lz)) {
                return;
            }
            let c0 = vertex_attr(p, 0u);
            let c = lerp4(c0, vertex_attr(p, 1u), t);
            let e0 = vertex_tex(p, 0u);
            let e1 = vertex_tex(p, 1u);
            var tex = weighted2(e0, e1, t);
            tex.w = lerp1(e0.w, e1.w, t);
            at = Attr(c.x, c.y, c.z, c.w, tex.x, tex.y, tex.z, tex.w, lz);
        }
        default {
            if (x != i32(data[p + 4u]) || y != i32(data[p + 5u])) {
                return;
            }
            if (!early(s, x, y, k, data[p + 24u])) {
                return;
            }
            let c = vertex_attr(p, 0u);
            let t = vertex_tex(p, 0u);
            at = Attr(c.x, c.y, c.z, c.w, t.x, t.y, t.z, t.w, data[p + 24u]);
        }
    }
    plot(s, x, y, k, at);
}

@compute @workgroup_size(64)
fn decode(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    if (i >= prm(2u)) {
        return;
    }
    let s = load_setup(prm(0u));
    let x = i & ((1u << s.tw) - 1u);
    // prm(3u) is the starting texel row (0 for full/cached decodes; >= 0 for partial-row picture decodes).
    let y = prm(3u) + (i >> s.tw);
    decoded[prm(1u) + i] = convert(s, load_at(addr(s.tf, x, y), 0u));
}

@compute @workgroup_size(64)
fn snapshot(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    if (i >= prm(1u)) {
        return;
    }
    let run = prm(3u) * SCALE * SCALE;
    let at = (i / run) * prm(2u) * SCALE * SCALE + i % run;
    scratch[at] = atomicLoad(&vram[prm(0u) * SCALE * SCALE + at]);
}

// zmerge: the depths a shared batch kept back (raster, depth_at), written after its colours. prm 0 the batch's setups (its depth format words),
// 1 the list in `scratch` (two words per sample of the batch's box: depth, serial), 2 the batch's serial, 3 / 4 the box's first sample column and row,
// 5 its width and 6 its number of samples. With prm 2 = 0 (before the draw) it only clears the list's serials: a sample no shape reaches keeps
// what an earlier user of `scratch` left there, which must not pass for this batch's serial.
@compute @workgroup_size(64)
fn zmerge(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    if (i >= prm(6u)) {
        return;
    }
    if (prm(2u) == 0u) {
        scratch[prm(1u) + i * 2u + 1u] = 0u;
        return;
    }
    if (scratch[prm(1u) + i * 2u + 1u] != prm(2u)) {
        return;
    }
    let sx = prm(3u) + i % prm(5u);
    let sy = prm(4u) + i / prm(5u);
    store(addr(fmt_at(prm(0u) + 35u), sx / SCALE, sy / SCALE), (sy % SCALE) * SCALE + sx % SCALE, scratch[prm(1u) + i * 2u]);
}

@compute @workgroup_size(64)
fn resolve(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = prm(0u) + gid.x + gid.y * 64u * 1024u;
    if (i >= 1048576u) {
        return;
    }
    scratch[i] = atomicLoad(&vram[i * SCALE * SCALE]);
}

@compute @workgroup_size(TILE, ROWS)
fn raster(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_id) lid: vec3<u32>) {
    let group = wid.x + wid.y * 1024u;
    // with STRIPS or SPLIT the workgroups are the strips, TILE / 2 per tile
    let split = STRIPS || SPLIT;
    let index = select(group, group / (TILE / 2u), split);
    let strip = select(0u, group % (TILE / 2u), split);
    if (index >= prm(3u)) {
        return;
    }
    // per tile: (x | y << 16, start of its list), the next entry's start ends it; with STRIPS: (x | y << 16, start of each strip's list, end of the last)
    let tile = prm(0u) + index * select(2u, TILE / 2u + 2u, STRIPS);
    let origin = data[tile];
    let at = tile + 1u + select(0u, strip, STRIPS);  // SPLIT: every strip walks its tile's one list
    let sx = (origin & 0xFFFFu) * TILE + lid.x;
    let sy = (origin >> 16u) * TILE + strip * 2u + lid.y;
    let x = i32(sx / SCALE);
    let y = i32(sy / SCALE);
    let k = (sy % SCALE) * SCALE + sx % SCALE;
    let px = f32(x) + f32(sx % SCALE) / f32(SCALE);
    let py = f32(y) + f32(sy % SCALE) / f32(SCALE);
    let first = data[at];
    let count = data[at + select(2u, 1u, STRIPS)] - first;
    let lists = prm(4u);
    let prims = prm(1u);
    let setups = prm(2u);
    snapshot_lo = prm(5u);
    snapshot_hi = prm(6u);
    snapshot_stride = max(prm(7u), 1u);
    snapshot_run = prm(8u);
    snapshot_inv = 1.0 / f32(snapshot_stride);
    let mips = prm(9u);
    alias_serial = prm(11u);
    // Every set-up of a batch has the same frame and depth buffer: the batch key (gpu.cpp, cache.key) is FRAME's base, width and format and
    // ZBUF's base and format, the only inputs of a set-up's frame and depth format words (30 to 39, fmt_words). So the pixel's frame and depth
    // places are worked out once here, from the batch's first set-up, instead of on every change of set-up.
    pix_fl = addr(fmt_at(setups + 30u), u32(x), u32(y));
    pix_zl = addr(fmt_at(setups + 35u), u32(x), u32(y));
    // The pixel's place packed as a shape box is (x | y << 16): a box word minus it, or it minus a box word, has its bit 15 or 31 set exactly
    // when that side of the box excludes the pixel (all values are below 2048, a box is never empty, and a borrow out of the low half only
    // happens when the low half already says "outside").
    let xy = u32(x) | (u32(y) << 16u);
    for (var h = first; h < first + count; h = h + 1u) {
        let p = prims + ((data[lists + (h >> 1u)] >> ((h & 1u) * 16u)) & 0xFFFFu) * PRIM_WORDS;
        let lo = data[p + 2u];
        let hi = data[p + 3u];
        if ((((xy - lo) | (hi - xy)) & 0x80008000u) != 0u) {
            continue;
        }
        // The set-up is read again for every shape that reaches the pixel, not kept from the shape before: its words are the same for the whole
        // group of threads and come from the cache, while a set-up kept across the loop (with the index it belongs to) cost the Intel compiler
        // more than the reads (draw program 5 to 6 % faster in the God of War fights).
        let si = data[p];
        var s = load_setup(setups + si * SETUP_WORDS);
        if (HAS_MIP && mips != 0xFFFFFFFFu) {
            s.mip_at = mips + si * MIP_WORDS;
            s.mip = data[s.mip_at];
        }
        shade_at(p, s, x, y, k, px, py);
    }
    if (alias_written) {  // a shared batch (depth_at): the pixel's depth goes to the batch's list, zmerge writes it
        let cx = sx - prm(12u);
        let cy = sy - prm(13u);
        if (cx < prm(14u) && cy < prm(15u)) {
            let at = prm(10u) + (cy * prm(14u) + cx) * 2u;
            scratch[at] = alias_z;
            scratch[at + 1u] = alias_serial;
        }
    }
}

// rawdanger-recomp v0.10.63: a hand lamp's light (gs.cpp handlamp), for every sample: where the sample is in the world, measured from
// the lamp (its place in the window and its depth through the inverse of the game's world-to-screen matrix), how its surface is turned
// (from the depth of its neighbours), and from that a light that falls with the distance, the angle and the surface's turn. prm: 0 the
// frame, 1 its width in pages, 2 3 width height, 4 5 the depth and its format, 6 the kind (0 a flashlight, 1 a lantern), 8..23 the
// inverse matrix (rows), 24..26 forward, 27 the lamp's scale (a flame's flicker), 28..30 its colour, 32..35 strength, reach, width, spill
fn lamp_f(i: u32) -> f32 {
    return bitcast<f32>(prm(i));
}
fn lamp_place(px: f32, py: f32, z: f32) -> vec3<f32> {
    let r = vec4<f32>(lamp_f(8u), lamp_f(9u), lamp_f(10u), lamp_f(11u)) * px + vec4<f32>(lamp_f(12u), lamp_f(13u), lamp_f(14u), lamp_f(15u)) * py +
            vec4<f32>(lamp_f(16u), lamp_f(17u), lamp_f(18u), lamp_f(19u)) * z + vec4<f32>(lamp_f(20u), lamp_f(21u), lamp_f(22u), lamp_f(23u));
    return r.xyz / r.w;
}
fn lamp_z(x: i32, y: i32, k: u32) -> f32 {
    return f32(read_sample(prm(5u), prm(4u), prm(1u), u32(clamp(x, 0, i32(prm(2u)) - 1)), u32(clamp(y, 0, i32(prm(3u)) - 1)), k));
}

// v0.10.71 (asked: "it lit the players in a weird way, exposing the verts lines, making the model look artificial"): the way a surface faces, worked
// out from the depth, is the same all over a triangle, so a lamp drew every triangle of a sleeve. Now these directions are smoothed first, as the
// shading of a model is: phase 0 (prm 40) writes the direction of each game pixel's surface, phase 1 the mean of those within prm 41 metres of it
// ON that surface (a wall behind a shoulder is farther than that, so nothing crosses an outline), phase 2 lights every sample with it
fn lamp_pack(n: vec3<f32>) -> u32 {
    let q = vec3<u32>(clamp(n * 511.0 + 512.0, vec3<f32>(0.0), vec3<f32>(1023.0)));
    return q.x | (q.y << 10u) | (q.z << 20u) | 0x40000000u;
}
fn lamp_unpack(v: u32) -> vec3<f32> {   // (0: none)
    if (v == 0u) { return vec3<f32>(0.0); }
    return (vec3<f32>(f32(v & 1023u), f32((v >> 10u) & 1023u), f32((v >> 20u) & 1023u)) - 512.0) / 511.0;
}
fn lamp_surface(x: i32, y: i32, k: u32, px: f32, py: f32, z: f32, p: vec3<f32>) -> vec3<f32> {
    // across it and down it, on the side whose depth goes on more evenly (not over an edge); turned towards the eye
    let zl = lamp_z(x - 1, y, k);
    let zr = lamp_z(x + 1, y, k);
    let zu = lamp_z(x, y - 1, k);
    let zd = lamp_z(x, y + 1, k);
    let right = abs(zr - z) < abs(zl - z);
    let low = abs(zd - z) < abs(zu - z);
    let sx = select(-1.0, 1.0, right);
    let sy = select(-1.0, 1.0, low);
    let ex = (lamp_place(px + sx, py, select(zl, zr, right)) - p) * sx;
    let ey = (lamp_place(px, py + sy, select(zu, zd, low)) - p) * sy;
    let cr = cross(ex, ey);
    let cl = length(cr);
    if (cl <= 1e-12) { return vec3<f32>(0.0); }
    let nrm = cr / cl;
    let eye = lamp_place(px, py, z * 1.02 + 16.0) - p;   // (depth grows towards the eye)
    return nrm * select(-1.0, 1.0, dot(nrm, eye) > 0.0);
}
// v0.10.72 (asked: "a feature for dynamic shadows based on these lighthins for the whole game"): how much of the lamp a place sees, 0 to 1. The way
// from it to the lamp is walked in 28 steps; where the picture has something in front of a step, by less than such a thing is thick, it stands
// between. What the picture does not show (behind the eye, off the screen's sides) throws no shadow. prm 36..38 the eye, 39 how near the lamp
// nothing counts (0: no shadows), 44..59 the lamp's world to the screen
fn lamp_seen(p: vec3<f32>, x: i32, y: i32, size: f32) -> f32 {
    let far = length(p);
    let first = 0.05 + size * 2.5;
    let last = far - lamp_f(39u);
    if (lamp_f(39u) <= 0.0 || last <= first) { return 1.0; }
    let to = -p / far;
    let eye = vec3<f32>(lamp_f(36u), lamp_f(37u), lamp_f(38u));
    let jitter = fract(52.9829189 * fract(0.06711056 * f32(x) + 0.00583715 * f32(y)));
    var hidden = 0.0;
    for (var i = 0u; i < 28u; i = i + 1u) {
        // (closer steps near the place, where a foot meets its shadow)
        let s = (f32(i) + jitter) / 28.0;
        let d = first + (last - first) * s * (0.35 + 0.65 * s);
        let q = p + to * d;
        let r = vec4<f32>(lamp_f(44u), lamp_f(45u), lamp_f(46u), lamp_f(47u)) * q.x + vec4<f32>(lamp_f(48u), lamp_f(49u), lamp_f(50u), lamp_f(51u)) * q.y +
                vec4<f32>(lamp_f(52u), lamp_f(53u), lamp_f(54u), lamp_f(55u)) * q.z + vec4<f32>(lamp_f(56u), lamp_f(57u), lamp_f(58u), lamp_f(59u));
        let sx = r.x / r.w;
        let sy = r.y / r.w;
        if (dot(q - eye, p - eye) <= 0.0 || sx < 0.0 || sy < 0.0 || sx >= f32(prm(2u)) || sy >= f32(prm(3u))) { break; }
        let zs = lamp_z(i32(sx), i32(sy), 0u);
        if (zs < 64.0) { continue; }
        let there = lamp_place(floor(sx), floor(sy), zs);
        let front = length(q - eye) - length(there - eye);
        let least = 0.03 + 0.012 * length(q - eye) * 0.25 + d * 0.01;
        if (front > least && front < 0.55 + d * 0.05) {
            // the farther the thing stands from the place, the softer its edge
            hidden = max(hidden, smoothstep(least, least * 2.0 + 0.02 + d * 0.02, front) * (1.0 - smoothstep(0.35, 0.55 + d * 0.05, front)));
            if (hidden > 0.98) { break; }
        }
    }
    return 1.0 - hidden;
}
fn lamp_reach() -> f32 {
    return select(5.2 * lamp_f(27u), 26.0, prm(6u) == 0u) * lamp_f(33u);
}
fn lamp_directions(i: u32) {
    let w = prm(2u);
    let h = prm(3u);
    if (i >= w * h) { return; }
    let x = i32(i % w);
    let y = i32(i / w);
    let z = lamp_z(x, y, 0u);
    let out = i + select(0u, w * h, prm(40u) == 1u);
    if (prm(40u) == 1u) { scratch[2u * w * h + i] = 255u; }
    if (z < 64.0) { scratch[out] = 0u; return; }
    let p = lamp_place(f32(x), f32(y), z);
    if (dot(p, p) > lamp_reach() * lamp_reach()) { scratch[out] = 0u; return; }
    if (prm(40u) == 0u) {
        let n = lamp_surface(x, y, 0u, f32(x), f32(y), z, p);
        scratch[out] = select(lamp_pack(n), 0u, dot(n, n) < 0.5);
        return;
    }
    // how many game pixels the smoothing reaches here: a pixel's own size at this depth
    let size = length(lamp_place(f32(x) + 1.0, f32(y), z) - p);
    scratch[2u * w * h + i] = u32(lamp_seen(p, x, y, size) * 255.0 + 0.5);
    let over = lamp_f(41u);
    let far = clamp(over / max(size, 1e-5), 1.0, 22.0);
    var sum = lamp_unpack(scratch[i]);
    for (var t = 1u; t <= 28u; t = t + 1u) {   // a spiral, evenly over the disc
        let a = f32(t) * 2.3999632;
        let d = sqrt(f32(t) / 28.0) * far;
        let qx = x + i32(round(cos(a) * d));
        let qy = y + i32(round(sin(a) * d));
        if (qx < 0 || qy < 0 || qx >= i32(w) || qy >= i32(h)) { continue; }
        let v = scratch[u32(qy) * w + u32(qx)];
        if (v == 0u) { continue; }
        let gap = lamp_place(f32(qx), f32(qy), lamp_z(qx, qy, 0u)) - p;
        sum = sum + lamp_unpack(v) * exp(-1.6 * dot(gap, gap) / (over * over));
    }
    let l = length(sum);
    scratch[out] = select(0u, lamp_pack(sum / max(l, 1e-6)), l > 1e-3);
}

@compute @workgroup_size(64)
fn hand_light(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    if (prm(40u) < 2u) {
        lamp_directions(i);
        return;
    }
    let n = SCALE * SCALE;
    let w = prm(2u);
    if (i >= w * prm(3u) * n) {
        return;
    }
    let k = i % n;
    let x = i32((i / n) % w);
    let y = i32((i / n) / w);
    let z = lamp_z(x, y, k);
    if (z < 64.0) {
        return;   // nothing drawn there
    }
    let px = f32(x) + f32(k % SCALE) / f32(SCALE);
    let py = f32(y) + f32(k / SCALE) / f32(SCALE);
    let p = lamp_place(px, py, z);
    let d = length(p);
    let torch = prm(6u) == 0u;
    let reach = lamp_reach();
    if (d > reach) {
        return;
    }
    let to = p / max(d, 1e-3);
    let along = dot(to, vec3<f32>(lamp_f(24u), lamp_f(25u), lamp_f(26u)));
    // how the surface faces: the smoothed directions of the four game pixels round this sample, those at its own depth counting
    let h = prm(3u);
    let fx = f32(k % SCALE) / f32(SCALE);
    let fy = f32(k / SCALE) / f32(SCALE);
    let size = length(lamp_place(px + 1.0, py, z) - p);
    var turned = vec3<f32>(0.0);
    for (var q = 0u; q < 4u; q = q + 1u) {
        let qx = min(u32(x) + (q & 1u), w - 1u);
        let qy = min(u32(y) + (q >> 1u), h - 1u);
        let v = scratch[w * h + qy * w + qx];
        if (v == 0u) { continue; }
        let gap = length(lamp_place(f32(qx), f32(qy), lamp_z(i32(qx), i32(qy), 0u)) - p);
        turned = turned + lamp_unpack(v) * (select(1.0 - fx, fx, (q & 1u) == 1u) * select(1.0 - fy, fy, q >= 2u) + 0.02) / (1.0 + pow(gap / max(size * 4.0, 0.02), 4.0));
    }
    // v0.10.72: the shadow, from the nine game pixels round the sample that lie at its depth
    var seen = 1.0;
    if (lamp_f(39u) > 0.0) {
        var sum = 0.0;
        var all = 0.0;
        for (var q = 0u; q < 9u; q = q + 1u) {
            let ax = x + i32(q % 3u) - 1;
            let ay = y + i32(q / 3u) - 1;
            if (ax < 0 || ay < 0 || ax >= i32(w) || ay >= i32(h)) { continue; }
            let gap = length(lamp_place(f32(ax), f32(ay), lamp_z(ax, ay, 0u)) - p);
            let off = vec2<f32>(f32(ax) - px, f32(ay) - py);
            let weight = exp(-0.7 * dot(off, off)) / (1.0 + pow(gap / max(size * 4.0, 0.03), 4.0));
            sum = sum + weight * f32(scratch[2u * w * h + u32(ay) * w + u32(ax)]);
            all = all + weight;
        }
        if (all > 1e-4) { seen = sum / (all * 255.0); }
    }
    if (dot(turned, turned) < 1e-6) { turned = lamp_surface(x, y, k, px, py, z, p); }
    // the side that is seen counts (v0.10.69), and the light goes softly round, softer near the lamp (its holder)
    var facing = 0.6;
    let close = 1.0 - smoothstep(0.6, 1.8, d);
    if (dot(turned, turned) > 1e-12) {
        let round = select(0.45, 0.30, torch) + 0.45 * close;
        facing = clamp((-dot(normalize(turned), to) + round) / (1.0 + round), 0.0, 1.0);
        facing = mix(facing, facing * facing * (3.0 - 2.0 * facing), 0.5);
    }
    let edge = 1.0 - smoothstep(0.55, 1.0, d / reach);
    var light = 0.0;
    if (torch) {
        // the beam: a bright middle and a soft rim, wider than the game's 15 degrees; round it, what the lamp's glass scatters
        let wide = lamp_f(34u);
        let angle = acos(clamp(along, -1.0, 1.0)) * 57.29578 / wide;
        let beam = 0.62 * (1.0 - smoothstep(9.0, 21.0, angle)) + 0.38 * exp(-angle * angle / 50.0);
        let spill = 0.16 * lamp_f(35u) * (1.0 - smoothstep(35.0, 95.0, angle)) / (1.0 + d * d * 0.12);
        light = (beam / (1.0 + d * d / 130.0) + spill) * (0.22 + 0.78 * facing) * edge * (1.0 - 0.45 * close);
    } else {
        // a lantern or a flame: all round, a little more ahead; held in the hand, what is nearest does not burn out
        let near = 1.9 * lamp_f(27u);
        light = 1.55 / (1.0 + d * d / (near * near)) * (0.85 + 0.15 * along) * (0.22 + 0.78 * facing) * edge * (1.0 - 0.4 * close);
    }
    light = light * lamp_f(32u) * (0.08 + 0.92 * seen);   // (a little comes round, off what it lights)
    if (light < 0.002) {
        return;
    }
    let fl = locate(0u, prm(0u), prm(1u), u32(x), u32(y));
    let c = load_at(fl, k);
    let col = vec3<f32>(f32(c & 255u), f32((c >> 8u) & 255u), f32((c >> 16u) & 255u));
    let tint = vec3<f32>(lamp_f(28u), lamp_f(29u), lamp_f(30u));
    var o = col;
    if (torch) {
        // the more light, the less of it goes into what is bright already (a white wall in the middle of the beam keeps its picture)
        let lit = col * (1.0 + 7.5 * light) + tint * (0.16 * light);
        let top = max(max(lit.x, lit.y), lit.z);
        let room = max(200.0, max(max(col.x, col.y), col.z));
        o = select(lit, lit * (room + (255.0 - room) * (1.0 - exp(-(top - room) / max(255.0 - room, 1.0)))) / top, top > room);
    } else {
        // the colour already on the surface, lit in the lamp's own colour, and a little of the lamp's light on what is all black
        o = col + col * (tint / max(max(tint.x, tint.y), tint.z)) * (2.4 * light) + tint * (0.75 * light);
    }
    // half a step of noise, so a slow fade over a dark wall shows no rings
    let noise = fract(52.9829189 * fract(0.06711056 * (px * f32(SCALE)) + 0.00583715 * (py * f32(SCALE)))) - 0.5;
    let q = vec3<u32>(clamp(o + vec3<f32>(noise + 0.5), vec3<f32>(0.0), vec3<f32>(255.0)));
    store(fl, k, q.x | (q.y << 8u) | (q.z << 16u) | (c & 0xFF000000u));
}

// rawdanger-recomp v0.10.70: a run of full-screen steps on every pixel (gpu.cpp px): the pictures it touches are loaded once, taken through the
// steps in the game's order and arithmetic, and the changed ones stored once. prm: 0 steps | pictures << 8, 1 2 width height, 4.. each
// picture: its base, its width in pages | format << 8 | written << 16; 12.. each step: kind (0 fill, 1 byte, 2 pixel) | to << 4 | from << 8 |
// to-half << 12 | from-half << 13 | blend << 14 | clamp << 15 | ABCD << 16 | FIX << 24, the write mask, the colour
fn px_pick(k: u32, cs: vec3<i32>, cd: vec3<i32>) -> vec3<i32> {
    if (k == 0u) { return cs; }
    if (k == 1u) { return cd; }
    return vec3<i32>(0);
}
// v0.10.74: a street lamp's cone of light is a volume: laid where its mark (the alpha's top bit) is set, by how deep it is there, and cut
// off in a hard line where it meets the road: a white dome standing on it. How much of the light a marked point keeps: none at such a line, all
// of it a little way in. Only marks missing on the same surface count, so a person before the cone keeps a clean outline.
fn cone_share(x: u32, y: u32, k: u32, w: u32, h: u32, bp: u32, bw: u32, zbp: u32) -> f32 {
    let n = SCALE * SCALE;
    let z = f32(read_sample(0x30u, zbp, bw, x, y, k));
    if (z < 64.0) { return 1.0; }
    let d = 131072.0 / z;
    let reach = clamp(240.0 / d, 3.0, 30.0);
    var inside = 1.0;
    var all = 1.0;
    for (var t = 1u; t <= 24u; t = t + 1u) {
        let a = f32(t) * 2.3999632;
        let r = sqrt(f32(t) / 24.0) * reach;
        let qx = i32(x) + i32(round(cos(a) * r));
        let qy = i32(y) + i32(round(sin(a) * r));
        if (qx < 0 || qy < 0 || qx >= i32(w) || qy >= i32(h)) { continue; }
        let there = 131072.0 / max(f32(read_sample(0x30u, zbp, bw, u32(qx), u32(qy), k)), 1.0);
        if (abs(there - d) > 0.4 + d * 0.12) { continue; }
        all = all + 1.0;
        inside = inside + f32(atomicLoad(&vram[locate(0u, bp, bw, u32(qx), u32(qy)).word * n + k]) >> 31u);
    }
    return smoothstep(0.5, 1.0, inside / all);
}
@compute @workgroup_size(64)
fn pixel_ops(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    let n = SCALE * SCALE;
    let w = prm(1u);
    if (i >= w * prm(2u) * n) { return; }
    let k = i % n;
    let x = (i / n) % w;
    let y = (i / n) / w;
    let steps = prm(0u) & 255u;
    let count = min(prm(0u) >> 8u, 4u);
    var at: array<u32, 4>;
    var was: array<u32, 4>;
    var now: array<u32, 4>;
    for (var s = 0u; s < count; s = s + 1u) {
        let word = locate((prm(5u + 2u * s) >> 8u) & 255u, prm(4u + 2u * s), prm(5u + 2u * s) & 255u, x, y).word * n + k;
        at[s] = word;
        was[s] = atomicLoad(&vram[word]);
        now[s] = was[s];
    }
    for (var o = 0u; o < steps; o = o + 1u) {
        let head = prm(12u + 4u * o);
        let kind = head & 7u;
        let to = (head >> 4u) & 3u;
        let old = now[to];
        if (kind == 1u) {
            let byte = (now[(head >> 8u) & 3u] >> (((head >> 13u) & 1u) * 16u + 8u)) & 255u;
            let shift = ((head >> 12u) & 1u) * 16u + 8u;
            now[to] = (old & ~(255u << shift)) | (byte << shift);
            continue;
        }
        // v0.10.71: its conditions: the alpha's top bit, and the depth there
        if ((head & 128u) != 0u) {
            let mark = select(old, now[(head >> 8u) & 3u], kind == 4u) >> 31u;
            if ((mark == 1u) != ((head & 1024u) != 0u)) { continue; }
        }
        if ((head & 2048u) != 0u) {
            let there = now[(head >> 12u) & 3u];
            let z = prm(select(15u, 14u, kind == 4u) + 4u * o);
            let nearer = select((head & 8u) != 0u, prm(13u + 4u * o) == 3u, kind == 4u);
            if (select(z < there, z <= there, nearer)) { continue; }
        }
        if (kind == 4u) {   // the depth
            now[to] = prm(14u + 4u * o);
            let state = prm(15u + 4u * o);
            if (state != 0u && k == 0u) { ao_writer_set(Loc(at[to] / n, 0u, 0xFFFFFFFFu), state); }
            continue;
        }
        var c = prm(14u + 4u * o);
        if (kind == 2u) {
            let picture = now[(head >> 8u) & 3u];
            c = select(picture, (picture & 0xFFFFFFu) | c, (head & 64u) != 0u);
        } else if (kind == 3u) {
            c = clut[c * CLUT_ENTRIES + (now[(head >> 8u) & 3u] >> 24u)];
        }
        if (kind == 3u && (head & 0x01000000u) != 0u && ((head >> 20u) & 3u) == 0u) {
            let share = cone_share(x, y, k, w, prm(2u), prm(4u + 2u * to), prm(5u + 2u * to) & 255u, prm(15u + 4u * o));
            c = (c & 0xFFFFFFu) | (u32(f32(c >> 24u) * share + 0.5) << 24u);
        }
        if ((head & 16384u) != 0u) {
            let cs = vec3<i32>(i32(c & 255u), i32((c >> 8u) & 255u), i32((c >> 16u) & 255u));
            let cd = vec3<i32>(i32(old & 255u), i32((old >> 8u) & 255u), i32((old >> 16u) & 255u));
            let abcd = (head >> 16u) & 255u;
            let by = (abcd >> 4u) & 3u;
            var f = i32(head >> 24u);
            if (by == 0u) { f = i32(c >> 24u); } else if (by == 1u) { f = i32(old >> 24u); }
            var v = (((px_pick(abcd & 3u, cs, cd) - px_pick((abcd >> 2u) & 3u, cs, cd)) * f) >> vec3<u32>(7u)) + px_pick((abcd >> 6u) & 3u, cs, cd);
            if ((head & 32768u) != 0u) { v = clamp(v, vec3<i32>(0), vec3<i32>(255)); } else { v = v & vec3<i32>(255); }
            c = u32(v.x) | (u32(v.y) << 8u) | (u32(v.z) << 16u) | (c & 0xFF000000u);
        }
        let keep = prm(13u + 4u * o);
        now[to] = (c & ~keep) | (old & keep);
    }
    for (var s = 0u; s < count; s = s + 1u) {
        if (now[s] != was[s]) { atomicStore(&vram[at[s]], now[s]); }
    }
}

// rawdanger-recomp: ambient occlusion (v0.8.2), on the 3D picture before Raw Danger's colour filter. The game's depth is bigger
// nearer, about 1 / distance, which is linear across the screen on a flat surface: so for pairs of points on opposite sides of a
// pixel, their mean depth equals the pixel's on a floor or a wall, and is nearer in a crease, a corner, under a table or at a
// foot on the floor: that is what darkens (not flat surfaces, and not edges of an object far in front). The pairs are as far
// apart as the pixel's depth makes a fixed size in the world. prm: 0 frame, 1 width in pages, 2 3 width height, 4 depth, 5 its
// format, 6 strength (0 ... 256), 7 radius (game pixels where the depth is 65536)
fn ao_depth(x: i32, y: i32, w: u32, h: u32, k: u32) -> f32 {
    let cx = u32(clamp(x, 0, i32(w) - 1));
    let cy = u32(clamp(y, 0, i32(h) - 1));
    let l = locate(prm(5u), prm(4u), prm(1u), cx, cy);
    if (ao_screen_at(l)) {
        return 0.0;   // v0.10.32: a screen effect's depth is no occluder (the pair is skipped)
    }
    return f32((atomicLoad(&vram[l.word * SCALE * SCALE + k]) >> l.shift) & l.mask);
}

@compute @workgroup_size(64)
fn game_ao(@builtin(global_invocation_id) gid: vec3<u32>) {
    // v0.10.3: one run per game pixel, not per sample. The AO is measured at the game's own resolution anyway (its neighbours are
    // game pixels): it is worked out once from the pixel's first sample and laid on all of them (9 times less work at 3x, 16 at
    // 4x: the pass cost as much as the whole frame at high internal resolutions). Each sample still keeps its own sky test and
    // wet look.
    let i = gid.x + gid.y * 64u * 1024u;
    let n = SCALE * SCALE;
    let w = prm(2u);
    let h = prm(3u);
    if (i >= w * h) {
        return;
    }
    let x = i % w;
    let y = i / w;
    let view = prm(63u);   // v0.9.6 debug views (Settings > Debug): 1 the AO alone, 2 the depth
    let fl = locate(0u, prm(0u), prm(1u), x, y);
    let first = f32(read_sample(prm(5u), prm(4u), prm(1u), x, y, 0u));
    var ao = 1.0;
    // v0.10.32: none on a screen effect's depth (the AO's screen-effect marks)
    let screen_fx = ao_screen_at(locate(prm(5u), prm(4u), prm(1u), x, y));
    // v0.10.56 (a recording: "AO is noisy"): two runs. Run 0 works the AO out once per game pixel into the scratch area (word i);
    // run 1 lays it on each sample through a 3 x 3 blur that weighs each neighbour by how near it is to the sample (the samples sit
    // at their own places inside the game pixel, so 3x and 4x get a smooth gradient, not a block per game pixel) and by how alike
    // its depth is (an edge stays sharp: nothing bleeds from a person onto the wall behind). Before, one value per game pixel, laid
    // flat on its 9 or 16 samples, showed the sparse samples as dots along edges and in corners.
    if (prm(61u) == 0u) {
        if (first >= 64.0 && (prm(6u) & 0xFFFFu) > 0u && view != 2u && !screen_fx) {
            ao = ao_factor(x, y, w, h, 0u, first);
        }
        scratch[i] = bitcast<u32>(ao);
        return;
    }
    var nz: array<f32, 9>;
    var na: array<f32, 9>;
    for (var t = 0u; t < 9u; t = t + 1u) {
        let nx = clamp(i32(x) + i32(t % 3u) - 1, 0, i32(w) - 1);
        let ny = clamp(i32(y) + i32(t / 3u) - 1, 0, i32(h) - 1);
        nz[t] = f32(read_sample(prm(5u), prm(4u), prm(1u), u32(nx), u32(ny), 0u));
        na[t] = bitcast<f32>(scratch[u32(ny) * w + u32(nx)]);
    }
    ao = na[4];
    for (var k = 0u; k < n; k = k + 1u) {
        let z0 = f32(read_sample(prm(5u), prm(4u), prm(1u), x, y, k));
        if (z0 >= 64.0 && n >= 1u) {
            let fx = (f32(k % SCALE) + 0.5) / f32(SCALE) - 0.5;
            let fy = (f32(k / SCALE) + 0.5) / f32(SCALE) - 0.5;
            var sum = 0.0;
            var wsum = 0.0;
            for (var t = 0u; t < 9u; t = t + 1u) {
                if (nz[t] < 64.0) {
                    continue;
                }
                let dx = f32(t % 3u) - 1.0 - fx;
                let dy = f32(t / 3u) - 1.0 - fy;
                let wd = exp(-(dx * dx + dy * dy) * 1.5);
                let wz = 1.0 - smoothstep(0.01, 0.05, abs(nz[t] - z0) / z0);
                sum = sum + na[t] * wd * wz;
                wsum = wsum + wd * wz;
            }
            ao = select(na[4], sum / wsum, wsum > 1e-4);
        }
        if (view == 2u) {
            // the distance in metres (131072 / z, docs/GRAPHICS.md) as grey: 1 m white, 60 m and the sky black
            let metres = select(1000.0, 131072.0 / max(z0, 1.0), z0 >= 64.0);
            let g = u32(clamp(1.0 - log2(max(metres, 1.0)) / log2(60.0), 0.0, 1.0) * 255.0);
            store(fl, k, g | (g << 8u) | (g << 16u) | 0x80000000u);
            continue;
        }
        if (z0 < 64.0) {
            if (view == 1u) {
                store(fl, k, 0x80FFFFFFu);
            }
            continue;   // nothing drawn (sky, cleared)
        }
        if (view == 1u && screen_fx) {
            store(fl, k, 0x800000FFu);   // v0.10.32: the AO view shows the screen effects' depth (left out) in red
            continue;
        }
        if (view == 1u) {
            let g = u32(clamp(ao, 0.0, 1.0) * 255.0);
            store(fl, k, g | (g << 8u) | (g << 16u) | 0x80000000u);
            continue;
        }
        let wet = wet_mask(x, y, k, z0);
        if (ao >= 1.0 && wet <= 0.0) {
            continue;
        }
        let c = load_at(fl, k);
        var col = vec3<f32>(f32(c & 255u), f32((c >> 8u) & 255u), f32((c >> 16u) & 255u)) * ao;
        if (wet > 0.0 && (prm(8u) & 0x8000u) != 0u) {
            col = mix(col, vec3<f32>(40.0, 120.0, 255.0), wet * 0.6);   // debug: the capsules shown plainly
        } else if (wet > 0.0) {
            // v0.9.5: wet cloth and hair: water fills the fibres, less light scatters back (darker) and what does is richer in colour
            // v0.10.4: stronger, now that the pass runs after the colour filter (whose dark-end curve used to deepen it two or
            // three times over): a steeper curve (wet cloth darkens its darks most, a highlight stays), richer colour, darker
            let luma = dot(col, vec3<f32>(0.299, 0.587, 0.114));
            let rich = max(vec3<f32>(luma) + (col - vec3<f32>(luma)) * 1.4, vec3<f32>(0.0));
            let curved = pow(rich / 255.0, vec3<f32>(1.25)) * 255.0;
            col = mix(col, curved * 0.6, wet);
        }
        let o = vec3<u32>(clamp(col, vec3<f32>(0.0), vec3<f32>(255.0)));
        store(fl, k, o.x | (o.y << 8u) | (o.z << 16u) | (c & 0xFF000000u));
    }
}

// rawdanger-recomp (v0.9.5): how much of the wet look a pixel gets: inside one of the hero's capsules (prm 9 on, 4 words each:
// x0 y0, x1 y1 in quarter pixels + 4096 pixels, the radius in quarter pixels, the nearest | farthest depth / 256) and at its
// depth, times how wet the hero is (prm 8: 0 ... 256, the count in the high half)
fn wet_mask(x: u32, y: u32, k: u32, z0: f32) -> f32 {
    let amount = f32(prm(8u) & 0x1FFu) / 256.0;
    let count = prm(8u) >> 16u;
    if (amount <= 0.0 || count == 0u) {
        return 0.0;
    }
    let p = vec2<f32>(f32(x) + 0.5, f32(y) + 0.5);
    var best = 0.0;
    for (var n = 0u; n < count && n < 13u; n = n + 1u) {
        let w0 = prm(9u + 4u * n);
        let w1 = prm(10u + 4u * n);
        let a = vec2<f32>(f32(w0 & 0xFFFFu), f32(w0 >> 16u)) * 0.25 - vec2<f32>(4096.0);
        let b = vec2<f32>(f32(w1 & 0xFFFFu), f32(w1 >> 16u)) * 0.25 - vec2<f32>(4096.0);
        let rw = prm(11u + 4u * n);
        let r = f32(rw & 0xFFFFu) * 0.25;
        let share = select(f32(rw >> 24u) / 255.0, 1.0, (rw >> 24u) == 0u);   // v0.10.35: this capsule's share (its thing's wetness)
        let zr = prm(12u + 4u * n);
        let znear = f32(zr & 0xFFFFu) * 256.0;   // the depth grows nearer: the nearest is the biggest
        let zfar = f32(zr >> 16u) * 256.0;
        if (z0 < zfar * 0.97 || z0 > znear * 1.03) {
            continue;
        }
        let ab = b - a;
        let t = clamp(dot(p - a, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
        let d = length(p - (a + ab * t));
        best = max(best, (1.0 - smoothstep(r * 0.75, r, d)) * share);
    }
    return best * amount;
}

// v0.10.74 (a recording: "weird black outlines", the patches of snow on the road; once the flood's water on a floor): every level surface's depth
// grows evenly down the screen from the horizon, whatever its height: depth / (y - horizon) a line. A level sheet a few centimetres over level
// ground is no corner, so that pair is left out; what stands on the ground (a foot, a crate, a wall) has sides, and shades as before.
// prm 6, its high half: the horizon's line, (y + 4096) * 8; 0 none
fn ao_level(x: i32, y: i32, z: f32, w: u32, h: u32, k: u32) -> bool {
    let down = f32(y) + 0.5 - (f32(prm(6u) >> 16u) / 8.0 - 4096.0);
    if (down < 8.0) { return false; }
    let want = z / down;
    let a = ao_depth(x, y + 1, w, h, k) - z;
    let b = z - ao_depth(x, y - 1, w, h, k);
    return min(abs(a - want), abs(b - want)) < want * 0.3 + 1.5;
}
fn ao_factor(x: u32, y: u32, w: u32, h: u32, k: u32, z0: f32) -> f32 {

    // v0.8.9: measured in the world, not in the depth's own steps. The depth grows as the distance shrinks (about 131072 / metres in
    // Raw Danger's maps: the banquet hall's floor at the camera reads 68000, the city across the river 500), so a crease of the depth
    // means little far away (one step of the depth there is half a metre: the dark outlines round the far buildings) and a lot near
    // by (radius 40 pixels near the camera: the dark smears and blotches under people and on table cloths). Now: about half a metre
    // round each point (at most 16 pixels), only creases of 2 to 20 cm, only things less than a metre in front, faded out beyond
    // 20 to 45 metres, and a softer response.
    let dist = 131072.0 / z0;
    let radius = min(f32(prm(7u)) * z0 / 72000.0, 16.0);
    let keep = (1.0 - smoothstep(20.0, 45.0, dist)) * smoothstep(1.5, 3.0, radius);
    if (keep <= 0.0) {
        return 1.0;
    }
    var level = (prm(6u) >> 16u) != 0u && ao_level(i32(x), i32(y), z0, w, h, k);
    if (level) {   // (across: a level surface's depth does not change)
        let side = min(abs(ao_depth(i32(x) + 1, i32(y), w, h, k) - z0), abs(ao_depth(i32(x) - 1, i32(y), w, h, k) - z0));
        level = side < z0 / max(f32(y) + 0.5 - (f32(prm(6u) >> 16u) / 8.0 - 4096.0), 8.0) * 0.3 + 1.5;
    }
    var occluded = 0.0;
    var counted = 0.0;
    // v0.10.36: high quality (prm 62 = 1, Settings > Picture "Ambient occlusion: high"): 24 samples on three rings, the pattern
    // turned a different way at each pixel (interleaved gradient noise), so the rings' steps do not show as bands
    let hq = prm(62u) == 1u;
    let turn = select(0.0, fract(52.9829189 * fract(0.06711056 * f32(x) + 0.00583715 * f32(y))) * 6.2831853, hq);
    let samples = select(16u, 24u, hq);
    for (var s = 0u; s < samples; s = s + 1u) {
        let a = select(f32(s % 8u) * 0.39269908 + f32(s / 8u) * 0.19634954, f32(s % 8u) * 0.78539816 + f32(s / 8u) * 0.26179939 + turn, hq);
        let r = select(radius * select(1.0, 0.5, s >= 8u), radius * (1.0 - f32(s / 8u) * 0.3), hq);
        let dx = i32(round(cos(a) * r));
        let dy = i32(round(sin(a) * r));
        if (dx == 0 && dy == 0) {
            continue;
        }
        let zp = ao_depth(i32(x) + dx, i32(y) + dy, w, h, k);
        let zm = ao_depth(i32(x) - dx, i32(y) - dy, w, h, k);
        if (zp <= 0.0 || zm <= 0.0) {
            continue;
        }
        let crease = ((zp + zm) * 0.5 - z0) / z0 * dist;          // metres (a flat surface: 0, the depth is flat on screen)
        let ahead = dist - 131072.0 / max(zp, zm);                 // metres the nearest of the two is in front
        // v0.10.3: only what is close in front darkens (a person half a metre from a wall left a black halo on it: 0.3 to 1 m before)
        var share = smoothstep(0.02, 0.2, crease) * (1.0 - smoothstep(0.12, 0.4, ahead));
        if (level && share > 0.0) {
            let way = select(-1, 1, zp > zm);
            if (ao_level(i32(x) + dx * way, i32(y) + dy * way, max(zp, zm), w, h, k)) { share = 0.0; }
        }
        occluded = occluded + share;
        counted = counted + 1.0;
    }
    // v0.10.44 (a recording: "AO is not affecting players and NPC"): the people. A body is narrower than the half metre the crease
    // test spans and stands in front of what is behind it, so both sides of a pair were farther and nothing darkened it. A second,
    // one-sided test at a third of the radius: a neighbour 3 to 25 cm in front of the pixel shades it (an arm over the chest, the
    // coat's folds, a collar under the chin, the inside of a bent leg, a hand on a table); 30 cm and more (a person before a wall)
    // still does not, so no halo comes back.
    var near_occ = 0.0;
    var near_n = 0.0;
    let r2 = max(radius * 0.34, 1.5);
    for (var s = 0u; s < 4u; s = s + 1u) {   // (four pairs: each is a direction and its opposite)
        let a = f32(s) * 0.78539816 + 0.3926991;
        let dx = i32(round(cos(a) * r2));
        let dy = i32(round(sin(a) * r2));
        if (dx == 0 && dy == 0) {
            continue;
        }
        // v0.10.53: both sides, as the creases: a floor seen low has every neighbour below a few cm nearer and every one above as
        // much farther, which cancels; a fold, an arm over the chest, a collar does not. Each side less than 30 cm in front.
        let zq = ao_depth(i32(x) + dx, i32(y) + dy, w, h, k);
        let zq2 = ao_depth(i32(x) - dx, i32(y) - dy, w, h, k);
        if (zq <= 0.0 || zq2 <= 0.0) {
            continue;
        }
        let f1 = dist - 131072.0 / zq;
        let f2 = dist - 131072.0 / zq2;
        var share = smoothstep(0.015, 0.08, (f1 + f2) * 0.5) * (1.0 - smoothstep(0.25, 0.35, max(f1, f2)));
        if (level && share > 0.0) {
            let way = select(-1, 1, zq > zq2);
            if (ao_level(i32(x) + dx * way, i32(y) + dy * way, max(zq, zq2), w, h, k)) { share = 0.0; }
        }
        near_occ = near_occ + share;
        near_n = near_n + 1.0;
    }
    // v0.10.53: the crease share first, then the people's: before, the people's share (0 to 0.8) was compared with the creases' sum
    // and divided by the 16 or 24 samples with it, so it gave at most a twentieth of its strength (the bodies stayed unshaded)
    occluded = select(0.0, occluded / counted, counted > 0.0);
    if (near_n > 0.0) {
        occluded = max(occluded, near_occ / near_n * 0.8);
    }
    // v0.10.3: gentler (0.75 and twice the share before): now after the PS2 filter, which no longer steepens it
    return 1.0 - 0.55 * f32(prm(6u) & 0xFFFFu) / 256.0 * keep * smoothstep(0.0, 1.0, clamp(occluded * 1.6, 0.0, 1.0));
}

// rawdanger-recomp (v0.10.36): the picture's effects after the 3D (before the HUD): bloom, depth of field in scenes, the camera's
// motion blur and a colour grade (docs/GRAPHICS.md). Two runs: phase 0 copies each game pixel's colour (its first sample) and
// depth into scratch (base prm 16: colours, then depths); phase 1 gathers its neighbours from there and blends the result into
// every sample of the pixel, so the supersampling's detail stays where an effect leaves it alone.
// prm: 0 frame, 1 width in pages, 2 3 width height, 4 depth, 5 its format, 6 phase, 7 flags (1 bloom, 2 depth of field, 4 motion
// blur, 8 colour grade), 8 bloom strength (0 ... 256), 9 its threshold (0 ... 255), 11 depth of field's largest blur (game
// pixels x 16), 12 13 motion blur in game pixels (float bits), 14 the grade (1 film, 2 cold, 3 warm, 4 bleach bypass, 5 noir),
// 15 its strength (0 ... 256), 16 scratch base, 10 contact shadows' strength (0 ... 256; flag 16)
fn post_rgb(c: u32) -> vec3<f32> {
    return vec3<f32>(f32(c & 255u), f32((c >> 8u) & 255u), f32((c >> 16u) & 255u));
}
fn post_at(x: i32, y: i32, w: u32, h: u32) -> vec3<f32> {
    let cx = u32(clamp(x, 0, i32(w) - 1));
    let cy = u32(clamp(y, 0, i32(h) - 1));
    return post_rgb(scratch[prm(16u) + cy * w + cx]);
}
fn post_z(x: i32, y: i32, w: u32, h: u32) -> f32 {
    let cx = u32(clamp(x, 0, i32(w) - 1));
    let cy = u32(clamp(y, 0, i32(h) - 1));
    return f32(scratch[prm(16u) + w * h + cy * w + cx]);
}
fn post_row(n: u32) -> vec4<f32> {   // (v0.10.74)
    return vec4<f32>(bitcast<f32>(prm(n)), bitcast<f32>(prm(n + 1u)), bitcast<f32>(prm(n + 2u)), bitcast<f32>(prm(n + 3u)));
}
fn post_hero(x: f32, y: f32, metres: f32) -> bool {   // is this point the hero (or what he holds)? In his own eyes: what is within an arm's reach
    let d = bitcast<f32>(prm(52u));
    if (d <= 0.0) { return metres < 1.1; }
    return abs(metres - d) < 0.7 && abs(x - bitcast<f32>(prm(50u))) < bitcast<f32>(prm(53u)) && abs(y - bitcast<f32>(prm(51u))) < bitcast<f32>(prm(54u));
}
fn post_metres(z: f32) -> f32 {
    return select(1000.0, 131072.0 / max(z, 1.0), z >= 64.0);   // the sky and the cleared: far away
}
// v0.10.65 (a recording: "improve rain shader"): rain in the air and on the ground, over the game's own (a few dozen long streaks at a
// tenth's strength). Five shells round the camera, 1.6 to 26 metres away, each with its drops in columns that keep their place in the
// world while the camera turns: a streak is as long as a drop falls in a 26th of a second, thin, behind whatever is nearer than its
// shell. Where a drop meets ground seen within 12 metres a small ring opens for a sixth of a second.
// prm: 20 how hard (0 ... 1), 21 time (s), 22 yaw, 23 pitch (down positive), 24 25 pixels a unit of slope across and down, 26 the wind's
// slant, 27 28 29 the camera's place (y down); all float bits; flag 64
fn rain_hash(a: u32, b: u32, c: u32) -> f32 {
    var v = a * 0x9E3779B1u ^ b * 0x85EBCA77u ^ c * 0xC2B2AE3Du;
    v = (v ^ (v >> 15u)) * 0x2C1B3C6Du;
    v = (v ^ (v >> 12u)) * 0x297A2D39u;
    return f32((v ^ (v >> 15u)) & 0xFFFFFFu) / 16777216.0;
}
fn rain_air(px: f32, py: f32, z: f32) -> f32 {
    let hard = bitcast<f32>(prm(20u));
    let time = bitcast<f32>(prm(21u));
    let pitch = bitcast<f32>(prm(23u));
    let fx = bitcast<f32>(prm(24u));
    let a = (px - f32(prm(2u)) * 0.5) / fx;
    let b = (py - f32(prm(3u)) * 0.5) / bitcast<f32>(prm(25u));
    let ahead = cos(pitch) - b * sin(pitch);
    let down = sin(pitch) + b * cos(pitch);
    let flat_len = max(length(vec2<f32>(a, ahead)), 0.05);
    let turn = bitcast<f32>(prm(22u)) + atan2(a, ahead);
    var kD = array<f32, 5>(1.6, 3.4, 7.0, 14.0, 26.0);
    var kA = array<f32, 5>(0.42, 0.55, 0.58, 0.52, 0.42);
    var out = 0.0;
    for (var l = 0u; l < 5u; l = l + 1u) {
        let dist = kD[l];
        let seen = smoothstep(dist * 0.9, dist * 1.05, z * flat_len);   // (the shell's depth there is dist / flat_len)
        if (seen <= 0.0) {
            continue;
        }
        let count = ceil(6.2831853 * dist / (0.13 + 0.012 * dist));
        let cell_w = 6.2831853 * dist / count;
        let y = down / flat_len * dist;
        let u = (turn / 6.2831853 + 1.0) * count - bitcast<f32>(prm(26u)) * y / cell_w;
        let col = u32(floor(u) + count * 4.0) % u32(count);
        let r0 = rain_hash(col, l, 7u);
        let speed = 7.5 + 2.0 * r0;
        let cell_h = 1.25;
        let v = (y - time * speed) / cell_h + r0 * 13.0;
        let row = u32(i32(floor(v)) + 0x40000000);
        let r1 = rain_hash(col, row, l);
        if (r1 > 0.25 + 0.6 * hard) {
            continue;
        }
        let r2 = rain_hash(row, col, l + 11u);
        let long_ = speed / 26.0 / cell_h * (0.8 + 0.6 * r2);
        let along = (v - floor(v)) / long_;
        if (along >= 1.0) {
            continue;
        }
        let texel = dist / flat_len / (fx * f32(SCALE));                  // metres a drawn pixel there
        let width = max(0.0028, texel * 0.75);
        let off = abs(u - floor(u) - (0.15 + 0.7 * r2)) * cell_w;
        let across = 1.0 - smoothstep(width * 0.35, width, off);
        let thin = clamp(0.0046 / width, 0.34, 1.0);                      // narrower than a pixel: fainter, not wider
        out = out + across * smoothstep(0.0, 0.25, along) * (1.0 - smoothstep(0.55, 1.0, along)) * seen * kA[l] * thin * (0.6 + 0.4 * r1 / 0.85);
    }
    return min(out, 0.7) * (0.45 + 0.55 * hard);
}
// v0.10.66: snow in the same shells: soft flakes that sink a metre or so a second, sway, and drift with the wind
fn snow_air(px: f32, py: f32, z: f32) -> f32 {
    let hard = bitcast<f32>(prm(30u));
    let time = bitcast<f32>(prm(21u));
    let pitch = bitcast<f32>(prm(23u));
    let fx = bitcast<f32>(prm(24u));
    let a = (px - f32(prm(2u)) * 0.5) / fx;
    let b = (py - f32(prm(3u)) * 0.5) / bitcast<f32>(prm(25u));
    let ahead = cos(pitch) - b * sin(pitch);
    let down = sin(pitch) + b * cos(pitch);
    let flat_len = max(length(vec2<f32>(a, ahead)), 0.05);
    let turn = bitcast<f32>(prm(22u)) + atan2(a, ahead);
    var kD = array<f32, 6>(1.3, 2.4, 4.4, 8.0, 14.0, 24.0);
    var out = 0.0;
    for (var l = 0u; l < 6u; l = l + 1u) {
        let dist = kD[l];
        let seen = smoothstep(dist * 0.9, dist * 1.05, z * flat_len);
        if (seen <= 0.0) {
            continue;
        }
        let count = ceil(6.2831853 * dist / (0.20 + 0.026 * dist));
        let cell = 6.2831853 * dist / count;
        let y = down / flat_len * dist;
        let fall = 0.9 + 0.12 * f32(l % 3u);
        let v = (y - time * fall) / cell;
        let row = floor(v);
        // (each row drifts by its own share of the wind: nothing slides as one sheet; whole cells wrap round the ring)
        let drift = bitcast<f32>(prm(26u)) * 6.0 * (0.7 + 0.6 * rain_hash(u32(i32(row) + 0x40000000), l, 3u)) * time * 0.5 / cell;
        let u = (turn / 6.2831853 + 1.0) * count + drift;
        let col = u32(i32(floor(u)) + 0x400000) % u32(count);
        let r1 = rain_hash(col, u32(i32(row) + 0x40000000), l + 40u);
        if (r1 > 0.22 + 0.55 * hard) {
            continue;
        }
        let r2 = rain_hash(u32(i32(row) + 0x40000000), col, l + 50u);
        let r3 = rain_hash(col, l, u32(i32(row) + 0x40000000));
        let sway = 0.16 * sin(time * (0.9 + r2) + r3 * 6.28);
        let off = (vec2<f32>(fract(u), fract(v)) - vec2<f32>(0.34 + 0.32 * r2 + sway, 0.3 + 0.4 * r3)) * cell;
        let texel = dist / flat_len / (fx * f32(SCALE));
        let size = (0.0075 + 0.0130 * r2 * r3);
        let wide = max(size, texel * 0.8);
        let near = 1.0 - smoothstep(select(0.55, 0.1, l < 2u), 1.0, length(off) / (wide * select(1.0, 1.7, l < 2u)));   // (the nearest are out of focus)
        out = max(out, near * seen * select(0.92, 0.55, l < 2u) * clamp(size * size / (wide * wide) * 1.6, 0.25, 1.0));
    }
    return out;
}
fn rain_place(x: i32, y: i32, w: u32, h: u32) -> vec3<f32> {
    let z = post_metres(post_z(x, y, w, h));
    let a = (f32(x) + 0.5 - f32(w) * 0.5) / bitcast<f32>(prm(24u));
    let b = (f32(y) + 0.5 - f32(h) * 0.5) / bitcast<f32>(prm(25u));
    let pitch = bitcast<f32>(prm(23u));
    let yaw = bitcast<f32>(prm(22u));
    let ahead = (cos(pitch) - b * sin(pitch)) * z;
    let down = (sin(pitch) + b * cos(pitch)) * z;
    let side = a * z;
    return vec3<f32>(sin(yaw) * ahead + cos(yaw) * side, down, cos(yaw) * ahead - sin(yaw) * side)
           + vec3<f32>(bitcast<f32>(prm(27u)), bitcast<f32>(prm(28u)), bitcast<f32>(prm(29u)));
}
fn rain_ring(p: vec2<f32>, texel: f32) -> f32 {
    let time = bitcast<f32>(prm(21u));
    let cell = 0.24;
    let c = floor(p / cell);
    let ix = u32(i32(c.x) + 0x100000);
    let iy = u32(i32(c.y) + 0x100000);
    let t = time * 5.5 + rain_hash(ix, iy, 3u) * 9.0;
    let slot = u32(floor(t));
    let age = t - floor(t);
    let r1 = rain_hash(ix, iy, slot + 17u);
    if (r1 > 0.10 + 0.32 * bitcast<f32>(prm(20u))) {
        return 0.0;
    }
    let at = vec2<f32>(0.3 + 0.4 * rain_hash(iy, ix, slot + 5u), 0.3 + 0.4 * rain_hash(ix, slot, iy)) * cell;
    let r = length(p - c * cell - at);
    let radius = 0.008 + 0.052 * age;
    let width = max(0.006, texel);
    return (1.0 - smoothstep(width * 0.4, width, abs(r - radius))) * (1.0 - age) * clamp(0.012 / width, 0.15, 1.0);
}
fn grade(col: vec3<f32>, look: u32) -> vec3<f32> {
    let c = clamp(col / 255.0, vec3<f32>(0.0), vec3<f32>(1.0));
    let luma = dot(c, vec3<f32>(0.299, 0.587, 0.114));
    var o = c;
    if (look == 1u) {          // film: a soft S curve, teal in the shadows, warm in the lights
        let s = c * c * (3.0 - 2.0 * c);
        o = mix(c, s, 0.55);
        o = o + (vec3<f32>(-0.012, 0.004, 0.018) * (1.0 - luma) + vec3<f32>(0.03, 0.012, -0.022) * luma);
    } else if (look == 2u) {   // cold: the disaster's grey morning, less colour, blue shadows
        o = mix(vec3<f32>(luma), c, 0.7);
        o = o * vec3<f32>(0.96, 0.995, 1.05) + vec3<f32>(-0.005, 0.0, 0.012) * (1.0 - luma);
        o = (o - 0.5) * 1.08 + 0.5;
    } else if (look == 3u) {   // warm: late sun, a little more colour
        o = mix(vec3<f32>(luma), c, 1.12) * vec3<f32>(1.07, 1.0, 0.9);
    } else if (look == 4u) {   // bleach bypass: hard contrast, little colour
        let ov = select(1.0 - 2.0 * (1.0 - c) * (1.0 - vec3<f32>(luma)), 2.0 * c * vec3<f32>(luma), c < vec3<f32>(0.5));
        o = mix(c, mix(vec3<f32>(luma), ov, 0.45), 0.8);
    } else if (look == 5u) {   // noir: black and white, deeper blacks
        let g = clamp((luma - 0.5) * 1.25 + 0.5, 0.0, 1.0);
        o = vec3<f32>(g);
    }
    return clamp(o, vec3<f32>(0.0), vec3<f32>(1.0)) * 255.0;
}
@compute @workgroup_size(64)
fn game_post(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    let w = prm(2u);
    let h = prm(3u);
    if (i >= w * h) {
        return;
    }
    let x = i % w;
    let y = i / w;
    let fl = locate(0u, prm(0u), prm(1u), x, y);
    if (prm(6u) == 0u) {
        // v0.10.37: the colours only for the effects that read their neighbours' (bloom, depth of field, motion blur); the depth
        // only for those that read depth (depth of field, contact shadows)
        if ((prm(7u) & 7u) != 0u) {
            scratch[prm(16u) + i] = load_at(fl, 0u);
        }
        if ((prm(7u) & 118u) != 0u) {
            scratch[prm(16u) + w * h + i] = read_sample(prm(5u), prm(4u), prm(1u), x, y, 0u);
        }
        return;
    }
    let flags = prm(7u);
    let xi = i32(x);
    let yi = i32(y);
    // bloom: the bright parts of 16 points round the pixel (two rings, up to 10 game pixels), soft
    var bloom = vec3<f32>(0.0);
    if ((flags & 1u) != 0u) {
        let thr = f32(prm(9u));
        var sum = vec3<f32>(0.0);
        for (var s = 0u; s < 16u; s = s + 1u) {
            let a = f32(s) * 2.39996323;
            let r = 1.5 + f32(s) * 0.55;
            let c = post_at(xi + i32(round(cos(a) * r)), yi + i32(round(sin(a) * r)), w, h);
            let l = dot(c, vec3<f32>(0.299, 0.587, 0.114));
            sum = sum + c * max(l - thr, 0.0) / max(l, 1.0) * (1.0 - f32(s) / 18.0);
        }
        bloom = sum / 9.0 * f32(prm(8u)) / 256.0;
    }
    // depth of field (scenes): sharp at the depth in the middle of the picture, softer before and behind it
    var dof_col = vec3<f32>(0.0);
    var dof_amount = 0.0;
    if ((flags & 2u) != 0u) {
        let cx = i32(w / 2u);
        let cy = i32(h / 2u);
        var fz = 0.0;
        for (var s = 0; s < 5; s = s + 1) {
            fz = max(fz, post_z(cx + (s % 3 - 1) * 24, cy + (s / 3 - 1) * 16, w, h));   // the nearest of five round the middle
        }
        // v0.10.74 (a recording: "depth of field is broken"): while playing the hero is what the lens looks at, not whatever is in the middle of
        // the picture (he went soft as the camera looked past him); the rest goes soft later and less, so the way ahead stays readable
        let playing = bitcast<f32>(prm(55u)) > 0.5;
        let hero_d = bitcast<f32>(prm(52u));
        let focus = select(post_metres(fz), hero_d, playing && hero_d > 0.0);
        let d = post_metres(post_z(xi, yi, w, h));
        let off = abs(1.0 - focus / d);
        dof_amount = select(clamp(off * 1.4 - 0.2, 0.0, 1.0), clamp(off * 1.1 - 0.35, 0.0, 0.8), playing);
        if (dof_amount > 0.0) {
            let rmax = f32(prm(11u)) / 16.0 * dof_amount;
            var sum = post_at(xi, yi, w, h);
            var wsum = 1.0;
            for (var s = 0u; s < 12u; s = s + 1u) {
                let a = f32(s) * 2.39996323;
                let r = rmax * sqrt((f32(s) + 0.5) / 12.0);
                let px = xi + i32(round(cos(a) * r));
                let py = yi + i32(round(sin(a) * r));
                // a sharp thing in front does not bleed into what is behind it: points nearer the focus weigh less
                let pd = post_metres(post_z(px, py, w, h));
                let dw = select(clamp(abs(1.0 - focus / pd) * 1.4, 0.15, 1.0), 0.0, pd < d * 0.8 && abs(1.0 - focus / pd) < 0.25);   // (v0.10.74: none of what is sharp in front)
                sum = sum + post_at(px, py, w, h) * dw;
                wsum = wsum + dw;
            }
            dof_col = sum / wsum;
        }
    }
    // the camera's motion blur. v0.10.74 (a recording: "motion blur is broken": one length for the whole picture, the hero smeared with it and seen twice): each
    // point's own way since the last step, from its depth and the two views, so what is near passes faster, the camera's walk counts as
    // its turn does, and what it circles stands still; the hero stays sharp, and nothing of him is smeared into what is behind him
    var mo_col = vec3<f32>(0.0);
    var mo_amount = 0.0;
    if ((flags & 4u) != 0u) {
        let z = max(post_z(xi, yi, w, h), 1.0);
        let at = vec4<f32>(f32(xi) + bitcast<f32>(prm(48u)), f32(yi) + bitcast<f32>(prm(49u)), z, 1.0);
        let old = at.x * post_row(32u) + at.y * post_row(36u) + at.z * post_row(40u) + post_row(44u);
        var v = select(vec2<f32>(0.0), (at.xy - old.xy / old.w) * bitcast<f32>(prm(12u)), abs(old.w) > 1e-9);
        let most = bitcast<f32>(prm(13u));
        let went = length(v);
        if (went > most) { v = v * (most / went); }
        let len = min(went, most);
        if (len > 0.75 && len < 1e6 && !post_hero(f32(xi), f32(yi), post_metres(z))) {
            mo_amount = smoothstep(0.75, 3.0, len);
            let jitter = fract(52.9829189 * fract(dot(vec2<f32>(f32(x), f32(y)), vec2<f32>(0.06711056, 0.00583715)))) - 0.5;
            let here = post_at(xi, yi, w, h);
            var sum = here;
            for (var s = 0; s < 12; s = s + 1) {
                let t = (f32(s) + 0.5 + jitter) / 12.0 - 0.5;
                let px = xi + i32(round(v.x * t));
                let py = yi + i32(round(v.y * t));
                sum = sum + select(post_at(px, py, w, h), here, post_hero(f32(px), f32(py), post_metres(post_z(px, py, w, h))));
            }
            mo_col = sum / 13.0;
        }
    }
    // contact shadows: a short ray up the screen (the light from above), as far as half a metre at the pixel's distance; a point on
    // it 3 to 40 cm nearer than the pixel is something standing over it (a foot over the floor, a leg by a wall). Only near by.
    var shade = 1.0;
    if ((flags & 16u) != 0u) {
        let z0 = post_z(xi, yi, w, h);
        let d0 = post_metres(z0);
        // v0.10.69 (a recording: "water with black shading"): only on ground, which goes away from the eye up the picture. On an upright
        // face the light from above has nothing to throw, and sheets of water running down a pillar, one over the other, drew
        // dark slanted steps on it. Ground seen from 1.5 m, d metres away, goes back d * d / (1.5 * 400) a line.
        var ground = 0.0;
        if (d0 < 14.0) {
            let up = post_metres(post_z(xi, yi - 2, w, h)) - d0;
            let dn = d0 - post_metres(post_z(xi, yi + 2, w, h));
            let slope = select(dn, up, abs(up) < abs(dn));   // (the side on the same surface)
            ground = smoothstep(0.2, 0.5, slope / max(d0 * d0 / 300.0, 1e-4));
        }
        if (ground > 0.0) {
            let reach = clamp(160.0 / d0, 3.0, 16.0);
            // v0.10.56 (a recording: "contact shadow is noisy"): soft, not on or off: the nearness eased in (2 to 6 cm, it was a
            // hard 3 cm) and three neighbouring columns averaged, so a pixel and the next no longer flip between shaded and not
            var hit = 0.0;
            for (var c = -1; c <= 1; c = c + 1) {
                var col_hit = 0.0;
                for (var s = 1; s <= 8; s = s + 1) {
                    let t = f32(s) / 8.0;
                    let dz = d0 - post_metres(post_z(xi + c, yi - i32(round(reach * t)), w, h));
                    // fades with the distance to what stands over it (no hard edge where the ray stops reaching)
                    // v0.10.59 (a recording: "water shaders with black seams"): a flat surface a few centimetres over another (the flood's water
                    // over the floor, a rug) is no occluder: its edge drew a dark line round the water. Nearer by 6 to 14 cm now (a leg
                    // or a box side gets there within a step of the ray; a raised flat piece stays under it)
                    col_hit = max(col_hit, (1.0 - t) * (1.0 - t) * smoothstep(0.06, 0.14, dz) * (1.0 - smoothstep(0.2, 0.4, dz)));
                }
                hit = hit + col_hit * select(0.25, 0.5, c == 0);
            }
            shade = 1.0 - ground * hit * f32(prm(10u)) / 256.0 * 0.5 * (1.0 - smoothstep(8.0, 14.0, d0));
        }
    }
    // the rain's ground here: its place, and how it runs across the pixel (for the samples between)
    var wet_at = vec3<f32>(0.0);
    var wet_dx = vec3<f32>(0.0);
    var wet_dy = vec3<f32>(0.0);
    var wet_level = 0.0;
    var rain_z = 0.0;
    if ((flags & 64u) != 0u) {
        rain_z = post_metres(post_z(xi, yi, w, h));
        if (rain_z < 12.0 && xi > 0 && yi > 0 && xi < i32(w) - 1 && yi < i32(h) - 1) {
            wet_at = rain_place(xi, yi, w, h);
            let l = wet_at - rain_place(xi - 1, yi, w, h);
            let r = rain_place(xi + 1, yi, w, h) - wet_at;
            let u = wet_at - rain_place(xi, yi - 1, w, h);
            let d = rain_place(xi, yi + 1, w, h) - wet_at;
            wet_dx = select(r, l, dot(l, l) < dot(r, r));   // (the side on the same surface)
            wet_dy = select(d, u, dot(u, u) < dot(d, d));
            let n = cross(wet_dx, wet_dy);
            wet_level = smoothstep(0.86, 0.96, abs(n.y) / max(length(n), 1e-9)) * (1.0 - smoothstep(7.0, 12.0, rain_z));
        }
    }
    // (v0.10.38's hero shadow, flag 32, was here: v0.10.42 draws it in the game's own round shadow's place, gs.cpp heroblob)
    let n = SCALE * SCALE;
    for (var k = 0u; k < n; k = k + 1u) {
        let c = load_at(fl, k);
        var col = post_rgb(c) * shade;
        if (dof_amount > 0.0) {
            col = mix(col, dof_col, dof_amount);
        }
        if (mo_amount > 0.0) {
            col = mix(col, mo_col, mo_amount);
        }
        if ((flags & 64u) != 0u) {
            let ox = (f32(k % SCALE) + 0.5) / f32(SCALE);
            let oy = (f32(k / SCALE) + 0.5) / f32(SCALE);
            if (bitcast<f32>(prm(30u)) > 0.004) {
                let white = snow_air(f32(x) + ox, f32(y) + oy, rain_z);
                col = mix(col, max(col * 0.55 + vec3<f32>(118.0, 124.0, 136.0), col), white);
            }
            var fall = 0.0;
            if (bitcast<f32>(prm(20u)) > 0.004) { fall = rain_air(f32(x) + ox, f32(y) + oy, rain_z); }
            if (wet_level > 0.0 && bitcast<f32>(prm(20u)) > 0.004) {
                let p = wet_at + wet_dx * (ox - 0.5) + wet_dy * (oy - 0.5);
                fall = fall + rain_ring(p.xz, max(length(wet_dx), length(wet_dy) * 0.5) / f32(SCALE)) * wet_level * 0.6;
            }
            // a drop shows what is behind it, a little of the grey sky on top
            col = col + (col * 0.45 + vec3<f32>(62.0, 69.0, 82.0)) * fall;
        }
        col = col + bloom;
        if ((flags & 8u) != 0u) {
            col = mix(col, grade(col, prm(14u)), f32(prm(15u)) / 256.0);
        }
        let o = vec3<u32>(clamp(col, vec3<f32>(0.0), vec3<f32>(255.0)) + 0.5);
        store(fl, k, (c & 0xFF000000u) | o.x | (o.y << 8u) | (o.z << 16u));
    }
}

// rawdanger-recomp (v0.10.5): frame generation (interp.wgsl) needs the depth of the picture on screen, one value per game pixel,
// as it was when the 3D was finished. prm: 0 depth buffer, 1 width in pages, 2 3 width height, 4 its format, 5 the first word
// written in the scratch buffer (copied from there into the snapshot right after)
@compute @workgroup_size(64)
fn interp_depth(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    let w = prm(2u);
    let h = prm(3u);
    if (i >= w * h) {
        return;
    }
    scratch[prm(5u) + i] = read_sample(prm(4u), prm(0u), prm(1u), i % w, i / w, 0u);
}
