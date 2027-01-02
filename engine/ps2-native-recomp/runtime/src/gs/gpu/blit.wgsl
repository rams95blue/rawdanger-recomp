const SHARPNESS: f32 = 0.14;
// Smooth edges: how slanted an edge must be (smaller direction part / larger one) and how far along it the blend may reach.
const EDGE_SLANT: f32 = 0.04;
const EDGE_REACH: f32 = 6.0;

struct Blit {
    width: u32,
    height: u32,
    current: u32,
    previous: u32,
    blend: u32,
    out_width: u32,
    out_height: u32,
    options: u32,
}

@group(0) @binding(0) var<storage, read> pixels: array<u32>;
@group(0) @binding(1) var<uniform> blit: Blit;

// rawdanger-recomp: rain on the lens (host/lens_rain.cpp). Each drop: a = centre x, y (0 ... 1 over the picture), radius (a share
// of the picture's height), opacity; b = the wet trail it left above it (picture heights), how much it is pulled long while it
// runs, a random 0 ... 1 for variety. A drop works like a small lens: it shows the picture behind it flipped and enlarged (the
// view through a water bead), with a darker rim, a light glint and a heavier, rounder bottom when it runs; the trail bends the
// picture a little and catches a thin line of light. mist: heavy rain fogs the lens, mostly towards its edges. Written for this
// project from how water on a lens looks, not from any other effect's code.
struct LensDrop {
    a: vec4<f32>,
    b: vec4<f32>,
}
struct Lens {
    count: u32,
    mist: f32,
    clock: f32,
    ui_count: u32,
    drops: array<LensDrop, 256>,
    ui: array<vec4<f32>, 32>,   // the game's HUD and texts (x0, y0, x1, y1 over the picture): the rain stays under them
    tiles: array<vec4<u32>, 288>,   // v0.10.66: 16 x 9 tiles of the picture, 256 bits each: the drops that reach into it
    more: vec4<f32>,                // v0.10.66: how thick the fine beads lie (0 ... 1), their size, frost (0 ... 1), dust (0 ... 1)
    heat: array<vec4<f32>, 3>,      // hot air: where a fire is (0 ... 1 of the picture), its reach (picture heights), how strong
    feel: vec4<f32>,                // v0.10.68: how wet the HUD is, the snow on it, a fire's warmth
    ice: vec4<f32>,                 // v0.10.69: ice on the HUD, dust on it, how many beads stand on it
    beads: array<vec4<f32>, 64>,    // each: x, y (0 ... 1 of the picture), radius (of its height), its ice * 50 + its seed
}
@group(0) @binding(2) var<uniform> lens: Lens;
@group(0) @binding(3) var<storage, read> hud: array<u32>;   // v0.10.68: two pairs of 640 x 448 pictures: before the game's 2D, after it

struct VertexOut {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
}

@vertex
fn vs(@builtin(vertex_index) i: u32) -> VertexOut {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    var o: VertexOut;
    o.position = vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = vec2<f32>(p.x, 1.0 - p.y);
    return o;
}

// Three ways to enlarge the picture to the window (bit 2 below). Sharp (the default of bit 1 = 0): every PS2 pixel stays a hard square and only
// its border blends, the way an emulator shows it. Soft (bit 1): a plain smooth blend between neighbouring pixels everywhere,
// which is closest to what a TV did to the picture. Sharp (bit 2): see sharp_scene.
// Bits 12-13 are the quick menu's Bilinear filter for the soft and crisp looks: 0 as the look says, 1 off (the nearest pixel),
// 2 smooth, 3 sharp. blit.blend: 0 the picture alone, 1 averaged with the previous field, 2 the picture blended over three lines of itself.
fn sample(base: u32, uv: vec2<f32>) -> vec4<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let t = uv * size;
    let bilin = (blit.options >> 12u) & 3u;
    var p: vec2<f32>;
    if (bilin == 1u) {
        p = floor(t);
    } else if (bilin == 2u) {
        p = t - 0.5;
    } else if (bilin == 3u) {
        let scale = max(floor(vec2<f32>(f32(blit.out_width), f32(blit.out_height)) / size), vec2<f32>(1.0));
        let d = fract(t) - 0.5;
        let region = 0.5 - 0.5 / scale;
        p = floor(t) + (d - clamp(d, -region, region)) * scale;
    } else if ((blit.options & 6u) != 0u) {
        p = t - 0.5;
    } else {
        let scale = max(floor(vec2<f32>(f32(blit.out_width), f32(blit.out_height)) / size), vec2<f32>(1.0));
        let d = fract(t) - 0.5;
        let region = 0.5 - 0.5 / scale;
        p = floor(t) + (d - clamp(d, -region, region)) * scale;
    }
    let origin = floor(p);
    let f = p - origin;
    let x = i32(origin.x);
    let y = i32(origin.y);
    // Precompute the two clamped columns and two clamped row bases once instead of repeating them per tap.
    let max_x = i32(blit.width) - 1;
    let max_y = i32(blit.height) - 1;
    let x0 = u32(clamp(x, 0, max_x));
    let x1 = u32(clamp(x + 1, 0, max_x));
    let r0 = base + u32(clamp(y, 0, max_y)) * blit.width;
    let r1 = base + u32(clamp(y + 1, 0, max_y)) * blit.width;
    let top = mix(unpack4x8unorm(pixels[r0 + x0]), unpack4x8unorm(pixels[r0 + x1]), f.x);
    let bottom = mix(unpack4x8unorm(pixels[r1 + x0]), unpack4x8unorm(pixels[r1 + x1]), f.x);
    return mix(top, bottom, f.y);
}

fn scene(uv: vec2<f32>) -> vec3<f32> {
    var c = sample(blit.current, uv).rgb;
    if (blit.blend == 1u) {
        c = (c + sample(blit.previous, uv).rgb) * 0.5;
    } else if (blit.blend == 2u) {
        let dy = 1.0 / f32(blit.height);
        let c_up = sample(blit.current, vec2<f32>(uv.x, max(uv.y - dy, 0.0))).rgb;
        let c_dn = sample(blit.current, vec2<f32>(uv.x, min(uv.y + dy, 1.0))).rgb;
        c = c_up * 0.25 + c * 0.5 + c_dn * 0.25;
    }
    return c;
}

// Catmull-Rom weights (the cubic that passes through every source pixel and has a little overshoot at edges) for the four source
// pixels at offsets -1, 0, 1, 2 around a position with fraction f. Published in 1974; this is the textbook polynomial.
fn catmull_rom(f: f32) -> vec4<f32> {
    let f2 = f * f;
    let f3 = f2 * f;
    return vec4<f32>(-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1.0, -1.5 * f3 + 2.0 * f2 + 0.5 * f, 0.5 * f3 - 0.5 * f2);
}

// Bilinear weights over the four source columns (or rows) -1, 0, 1, 2 around the pixel at floor(p), for a position u (in pixels
// from floor(p), between -1 and 2).
fn linear_weights(u: f32) -> vec4<f32> {
    let b = floor(u);
    let t = u - b;
    if (b < 0.0) { return vec4<f32>(1.0 - t, t, 0.0, 0.0); }
    if (b < 1.0) { return vec4<f32>(0.0, 1.0 - t, t, 0.0); }
    return vec4<f32>(0.0, 0.0, 1.0 - t, t);
}

fn row4(a: vec3<f32>, b: vec3<f32>, c: vec3<f32>, d: vec3<f32>, w: vec4<f32>) -> vec3<f32> {
    return a * w.x + b * w.y + c * w.z + d * w.w;
}

// Sharp look: a Catmull-Rom cubic enlargement (text and the health bar keep their edges, unlike a plain blend), then a light
// contrast-adaptive sharpening: the pixel is pushed away from the average of its four neighbours on the screen, less where the
// neighbourhood is already near black or white (so that edges do not get halos). Written from the public description of the idea
// (the amount follows how much room there is to the nearest of 0 and 1), not from any source code.
// The 4x4 source pixels around the position are read once (16 reads; the soft look reads 4) into named variables (an array that is
// indexed while running was slower on the Intel chip), and the cubic and the four neighbour blends are all taken from them.
// With `edges` the edge smoothing follows (edge_aa), and the five source pixels its test reads, which always lie in this 4x4 block,
// are taken from these reads: the same values, without reading them again.
fn sharp_scene(uv: vec2<f32>, edges: bool) -> vec3<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let p = uv * size - 0.5;
    let origin = floor(p);
    let f = p - origin;
    let x = i32(origin.x);
    let y = i32(origin.y);
    // Precompute the 4 clamped X indices and 4 clamped Y row bases once instead of 16 times, and hoist the
    // interlace blend branch out of the 16 reads so non-interlaced frames skip 16 uniform branches and
    // interlaced frames coalesce reads per field buffer.
    let max_x = i32(blit.width) - 1;
    let max_y = i32(blit.height) - 1;
    let x0 = u32(clamp(x - 1, 0, max_x));
    let x1 = u32(clamp(x, 0, max_x));
    let x2 = u32(clamp(x + 1, 0, max_x));
    let x3 = u32(clamp(x + 2, 0, max_x));
    let y0 = u32(clamp(y - 1, 0, max_y)) * blit.width;
    let y1 = u32(clamp(y, 0, max_y)) * blit.width;
    let y2 = u32(clamp(y + 1, 0, max_y)) * blit.width;
    let y3 = u32(clamp(y + 2, 0, max_y)) * blit.width;
    let cur = blit.current;
    var t00 = unpack4x8unorm(pixels[cur + y0 + x0]).rgb;
    var t01 = unpack4x8unorm(pixels[cur + y0 + x1]).rgb;
    var t02 = unpack4x8unorm(pixels[cur + y0 + x2]).rgb;
    var t03 = unpack4x8unorm(pixels[cur + y0 + x3]).rgb;
    var t10 = unpack4x8unorm(pixels[cur + y1 + x0]).rgb;
    var t11 = unpack4x8unorm(pixels[cur + y1 + x1]).rgb;
    var t12 = unpack4x8unorm(pixels[cur + y1 + x2]).rgb;
    var t13 = unpack4x8unorm(pixels[cur + y1 + x3]).rgb;
    var t20 = unpack4x8unorm(pixels[cur + y2 + x0]).rgb;
    var t21 = unpack4x8unorm(pixels[cur + y2 + x1]).rgb;
    var t22 = unpack4x8unorm(pixels[cur + y2 + x2]).rgb;
    var t23 = unpack4x8unorm(pixels[cur + y2 + x3]).rgb;
    var t30 = unpack4x8unorm(pixels[cur + y3 + x0]).rgb;
    var t31 = unpack4x8unorm(pixels[cur + y3 + x1]).rgb;
    var t32 = unpack4x8unorm(pixels[cur + y3 + x2]).rgb;
    var t33 = unpack4x8unorm(pixels[cur + y3 + x3]).rgb;
    if (blit.blend == 1u) {
        let prev = blit.previous;
        t00 = (t00 + unpack4x8unorm(pixels[prev + y0 + x0]).rgb) * 0.5;
        t01 = (t01 + unpack4x8unorm(pixels[prev + y0 + x1]).rgb) * 0.5;
        t02 = (t02 + unpack4x8unorm(pixels[prev + y0 + x2]).rgb) * 0.5;
        t03 = (t03 + unpack4x8unorm(pixels[prev + y0 + x3]).rgb) * 0.5;
        t10 = (t10 + unpack4x8unorm(pixels[prev + y1 + x0]).rgb) * 0.5;
        t11 = (t11 + unpack4x8unorm(pixels[prev + y1 + x1]).rgb) * 0.5;
        t12 = (t12 + unpack4x8unorm(pixels[prev + y1 + x2]).rgb) * 0.5;
        t13 = (t13 + unpack4x8unorm(pixels[prev + y1 + x3]).rgb) * 0.5;
        t20 = (t20 + unpack4x8unorm(pixels[prev + y2 + x0]).rgb) * 0.5;
        t21 = (t21 + unpack4x8unorm(pixels[prev + y2 + x1]).rgb) * 0.5;
        t22 = (t22 + unpack4x8unorm(pixels[prev + y2 + x2]).rgb) * 0.5;
        t23 = (t23 + unpack4x8unorm(pixels[prev + y2 + x3]).rgb) * 0.5;
        t30 = (t30 + unpack4x8unorm(pixels[prev + y3 + x0]).rgb) * 0.5;
        t31 = (t31 + unpack4x8unorm(pixels[prev + y3 + x1]).rgb) * 0.5;
        t32 = (t32 + unpack4x8unorm(pixels[prev + y3 + x2]).rgb) * 0.5;
        t33 = (t33 + unpack4x8unorm(pixels[prev + y3 + x3]).rgb) * 0.5;
    } else if (blit.blend == 2u) {
        let u00 = t00; let u01 = t01; let u02 = t02; let u03 = t03;
        let u10 = t10; let u11 = t11; let u12 = t12; let u13 = t13;
        let u20 = t20; let u21 = t21; let u22 = t22; let u23 = t23;
        let u30 = t30; let u31 = t31; let u32 = t32; let u33 = t33;
        t00 = u00 * 0.75 + u10 * 0.25; t01 = u01 * 0.75 + u11 * 0.25; t02 = u02 * 0.75 + u12 * 0.25; t03 = u03 * 0.75 + u13 * 0.25;
        t10 = u00 * 0.25 + u10 * 0.5 + u20 * 0.25; t11 = u01 * 0.25 + u11 * 0.5 + u21 * 0.25; t12 = u02 * 0.25 + u12 * 0.5 + u22 * 0.25; t13 = u03 * 0.25 + u13 * 0.5 + u23 * 0.25;
        t20 = u10 * 0.25 + u20 * 0.5 + u30 * 0.25; t21 = u11 * 0.25 + u21 * 0.5 + u31 * 0.25; t22 = u12 * 0.25 + u22 * 0.5 + u32 * 0.25; t23 = u13 * 0.25 + u23 * 0.5 + u33 * 0.25;
        t30 = u20 * 0.25 + u30 * 0.75; t31 = u21 * 0.25 + u31 * 0.75; t32 = u22 * 0.25 + u32 * 0.75; t33 = u23 * 0.25 + u33 * 0.75;
    }
    // one screen pixel in source pixels (at most one source pixel, so the neighbours stay inside the 4x4 block)
    let d = clamp(size / vec2<f32>(f32(blit.out_width), f32(blit.out_height)), vec2<f32>(0.0), vec2<f32>(0.99));
    let cx = catmull_rom(f.x);
    let cy = catmull_rom(f.y);
    let lx = linear_weights(f.x);
    let ly = linear_weights(f.y);
    let wxm = linear_weights(f.x - d.x);
    let wxp = linear_weights(f.x + d.x);
    let wyn = linear_weights(f.y - d.y);
    let wys = linear_weights(f.y + d.y);
    let c = row4(t00, t01, t02, t03, cx) * cy.x + row4(t10, t11, t12, t13, cx) * cy.y + row4(t20, t21, t22, t23, cx) * cy.z + row4(t30, t31, t32, t33, cx) * cy.w;
    // Share the four horizontal linear blends between the north and south neighbours (identical arithmetic, half the row4s).
    let r0_lx = row4(t00, t01, t02, t03, lx);
    let r1_lx = row4(t10, t11, t12, t13, lx);
    let r2_lx = row4(t20, t21, t22, t23, lx);
    let r3_lx = row4(t30, t31, t32, t33, lx);
    let n = r0_lx * wyn.x + r1_lx * wyn.y + r2_lx * wyn.z + r3_lx * wyn.w;
    let s = r0_lx * wys.x + r1_lx * wys.y + r2_lx * wys.z + r3_lx * wys.w;
    let w = row4(t00, t01, t02, t03, wxm) * ly.x + row4(t10, t11, t12, t13, wxm) * ly.y + row4(t20, t21, t22, t23, wxm) * ly.z + row4(t30, t31, t32, t33, wxm) * ly.w;
    let e = row4(t00, t01, t02, t03, wxp) * ly.x + row4(t10, t11, t12, t13, wxp) * ly.y + row4(t20, t21, t22, t23, wxp) * ly.z + row4(t30, t31, t32, t33, wxp) * ly.w;
    let mn = min(min(min(n, s), min(w, e)), c);
    let mx = max(max(max(n, s), max(w, e)), c);
    let amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3<f32>(0.0001)), vec3<f32>(0.0), vec3<f32>(1.0)));
    let k = -amp * SHARPNESS;
    let sharp = (c + (n + s + w + e) * k) / (1.0 + 4.0 * k);
    if (!edges) { return sharp; }
    // edge_aa's source pixel (the one uv falls in) is the block's (1, 1) or (2, 2) or a mix of the two per axis
    let at = vec2<i32>(floor(uv * size));
    let dx = at.x - x;
    let dy = at.y - y;
    if (dx < 0 || dx > 1 || dy < 0 || dy > 1) { return edge_aa(uv, sharp); }
    let xl = dx == 1;
    let yl = dy == 1;
    // the corners of the 3x3 around it and its middle: block columns dx, dx + 1, dx + 2 and rows dy, dy + 1, dy + 2
    let nw = luma(select(select(t00, t01, xl), select(t10, t11, xl), yl));
    let ne = luma(select(select(t02, t03, xl), select(t12, t13, xl), yl));
    let sw = luma(select(select(t20, t21, xl), select(t30, t31, xl), yl));
    let se = luma(select(select(t22, t23, xl), select(t32, t33, xl), yl));
    let m = luma(select(select(t11, t12, xl), select(t21, t22, xl), yl));
    // (edge_tail reads the plain blend scene(uv) again: the same blend from the block's middle four gave a few window pixels one step
    // apart, PS2_BLIT_CHECK, since the compiler rounds the position's arithmetic differently there)
    return edge_tail(uv, sharp, nw, ne, sw, se, m);
}

fn luma(c: vec3<f32>) -> f32 { return dot(c, vec3<f32>(0.299, 0.587, 0.114)); }

fn edge_aa(uv: vec2<f32>, center: vec3<f32>) -> vec3<f32> {
    // Fast approximate edge AA, evaluated in image space. Flat regions return
    // unchanged, while edge direction controls subpixel reconstruction.
    // The edge test reads the five source pixels around this one (one read each, instead of a smooth
    // blend per neighbour): most of the picture is flat and stops here, so this is what the picture costs.
    let c = vec2<i32>(floor(uv * vec2<f32>(f32(blit.width), f32(blit.height))));
    // Precompute the 3 clamped columns and 3 clamped row bases once, and hoist blit.blend out of the 5 reads.
    let max_x = i32(blit.width) - 1;
    let max_y = i32(blit.height) - 1;
    let xm = u32(clamp(c.x - 1, 0, max_x));
    let x0 = u32(clamp(c.x, 0, max_x));
    let xp = u32(clamp(c.x + 1, 0, max_x));
    let ym = u32(clamp(c.y - 1, 0, max_y)) * blit.width;
    let y0 = u32(clamp(c.y, 0, max_y)) * blit.width;
    let yp = u32(clamp(c.y + 1, 0, max_y)) * blit.width;
    let cur = blit.current;
    var cnw = unpack4x8unorm(pixels[cur + ym + xm]).rgb;
    var cne = unpack4x8unorm(pixels[cur + ym + xp]).rgb;
    var csw = unpack4x8unorm(pixels[cur + yp + xm]).rgb;
    var cse = unpack4x8unorm(pixels[cur + yp + xp]).rgb;
    var cm = unpack4x8unorm(pixels[cur + y0 + x0]).rgb;
    if (blit.blend == 1u) {
        let prev = blit.previous;
        cnw = (cnw + unpack4x8unorm(pixels[prev + ym + xm]).rgb) * 0.5;
        cne = (cne + unpack4x8unorm(pixels[prev + ym + xp]).rgb) * 0.5;
        csw = (csw + unpack4x8unorm(pixels[prev + yp + xm]).rgb) * 0.5;
        cse = (cse + unpack4x8unorm(pixels[prev + yp + xp]).rgb) * 0.5;
        cm = (cm + unpack4x8unorm(pixels[prev + y0 + x0]).rgb) * 0.5;
    }
    let nw = luma(cnw);
    let ne = luma(cne);
    let sw = luma(csw);
    let se = luma(cse);
    let m = luma(cm);
    return edge_tail(uv, center, nw, ne, sw, se, m);
}

// The rest of edge_aa from the brightness of the five source pixels.
fn edge_tail(uv: vec2<f32>, center: vec3<f32>, nw: f32, ne: f32, sw: f32, se: f32, m: f32) -> vec3<f32> {
    let texel_step = 1.0 / vec2<f32>(f32(blit.width), f32(blit.height));
    let low = min(m, min(min(nw, ne), min(sw, se)));
    let high = max(m, max(max(nw, ne), max(sw, se)));
    if (high - low < max(0.0312, high * 0.125)) { return center; }
    var direction = vec2<f32>(-((nw + ne) - (sw + se)), (nw + sw) - (ne + se));
    let reduce = max((nw + ne + sw + se) * 0.03125, 0.0078125);
    // The dotted noise the first version left along hard edges (health bar ends, text) came from here: an edge that is nearly
    // straight up/down or left/right got a direction of up to 8 source pixels, so the blend reached far along the edge and pulled in
    // unrelated dark and bright pixels as dots and ticks. A straight edge has no stairs to smooth, so it is left alone, and the
    // reach along a slanted one is at most EDGE_REACH source pixels.
    let ax = abs(direction.x);
    let ay = abs(direction.y);
    if (min(ax, ay) < max(max(ax, ay) * EDGE_SLANT, reduce)) { return center; }
    direction = clamp(direction / (min(ax, ay) + reduce), vec2<f32>(-EDGE_REACH), vec2<f32>(EDGE_REACH)) * texel_step;
    // The blends along the edge are taken from the plain smooth blend (4 reads each; the cubic would cost 16 each), and what they change
    // against the plain blend at this pixel is added to `center`. For the soft and crisp looks `center` is that blend itself, so the
    // result is the blend along the edge; for Sharp the cubic and the sharpening stay (text stays crisp) and the stairs are smoothed on top.
    let plain = scene(uv);
    let a = 0.5 * (scene(uv - direction / 6.0) + scene(uv + direction / 6.0));
    let b = a * 0.5 + 0.25 * (scene(uv - direction * 0.5) + scene(uv + direction * 0.5));
    let lb = luma(b);
    return center + (select(b, a, lb < low || lb > high) - plain);
}

// rawdanger-recomp: FSR 1 upscale filter (the look with bits 1 and 2 both set). EASU, the edge-adaptive spatial upsampling half of
// AMD FidelityFX Super Resolution 1 (MIT licence, (c) Advanced Micro Devices), written out for this shader: 12 source pixels around the
// position, the local edge direction and length from their brightness, then a Lanczos-like lobe stretched along the edge and
// clamped to the nearest four pixels (no halos). RCAS, FSR's second pass, is left out: it needs the enlarged picture in a texture,
// and the picture is drawn straight to the window here; the enlargement alone already keeps edges clean without the blur of Soft.
fn easu_luma(c: vec3<f32>) -> f32 { return c.b * 0.5 + (c.r * 0.5 + c.g); }

fn easu_set(w: f32, la: f32, lb: f32, lc: f32, ld: f32, le: f32, dir: ptr<function, vec2<f32>>, len: ptr<function, f32>) {
    let dc = ld - lc;
    let cb = lc - lb;
    var lx = max(abs(dc), abs(cb));
    lx = select(1.0 / lx, 0.0, lx <= 0.0);
    let dx = ld - lb;
    lx = clamp(abs(dx) * lx, 0.0, 1.0);
    let ec = le - lc;
    let ca = lc - la;
    var ly = max(abs(ec), abs(ca));
    ly = select(1.0 / ly, 0.0, ly <= 0.0);
    let dy = le - la;
    ly = clamp(abs(dy) * ly, 0.0, 1.0);
    *dir = *dir + vec2<f32>(dx, dy) * w;
    *len = *len + (lx * lx + ly * ly) * w;
}

fn easu_tap(off: vec2<f32>, dir: vec2<f32>, len2: vec2<f32>, lob: f32, clp: f32, c: vec3<f32>, acc: ptr<function, vec4<f32>>) {
    var v = vec2<f32>(off.x * dir.x + off.y * dir.y, off.x * -dir.y + off.y * dir.x) * len2;
    let d2 = min(dot(v, v), clp);
    var wb = 0.4 * d2 - 1.0;
    var wa = lob * d2 - 1.0;
    wb = wb * wb;
    wa = wa * wa;
    wb = 1.5625 * wb - 0.5625;
    let w = wb * wa;
    *acc = *acc + vec4<f32>(c * w, w);
}

// (rawdanger-recomp: the two helpers FSR reads its 12 taps with, lost in the v0.10.28 merge: the windowed present failed to build)
fn texel(base: u32, x: i32, y: i32) -> vec4<f32> {
    let cx = u32(clamp(x, 0, i32(blit.width) - 1));
    let cy = u32(clamp(y, 0, i32(blit.height) - 1));
    return unpack4x8unorm(pixels[base + cy * blit.width + cx]);
}
fn scene_texel(x: i32, y: i32) -> vec3<f32> {
    var c = texel(blit.current, x, y).rgb;
    if (blit.blend != 0u) { c = (c + texel(blit.previous, x, y).rgb) * 0.5; }
    return c;
}

fn fsr_scene(uv: vec2<f32>) -> vec3<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    var pp = uv * size - 0.5;
    let fp = floor(pp);
    pp = pp - fp;
    let x = i32(fp.x);
    let y = i32(fp.y);
    //    b c
    //  e f g h
    //  i j k l
    //    n o
    let b = scene_texel(x, y - 1);
    let c = scene_texel(x + 1, y - 1);
    let e = scene_texel(x - 1, y);
    let f = scene_texel(x, y);
    let g = scene_texel(x + 1, y);
    let h = scene_texel(x + 2, y);
    let i = scene_texel(x - 1, y + 1);
    let j = scene_texel(x, y + 1);
    let k = scene_texel(x + 1, y + 1);
    let l = scene_texel(x + 2, y + 1);
    let n = scene_texel(x, y + 2);
    let o = scene_texel(x + 1, y + 2);
    let bl = easu_luma(b); let cl = easu_luma(c); let el = easu_luma(e); let fl = easu_luma(f);
    let gl = easu_luma(g); let hl = easu_luma(h); let il = easu_luma(i); let jl = easu_luma(j);
    let kl = easu_luma(k); let ll = easu_luma(l); let nl = easu_luma(n); let ol = easu_luma(o);
    var dir = vec2<f32>(0.0);
    var len = 0.0;
    easu_set((1.0 - pp.x) * (1.0 - pp.y), bl, el, fl, gl, jl, &dir, &len);
    easu_set(pp.x * (1.0 - pp.y), cl, fl, gl, hl, kl, &dir, &len);
    easu_set((1.0 - pp.x) * pp.y, fl, il, jl, kl, nl, &dir, &len);
    easu_set(pp.x * pp.y, gl, jl, kl, ll, ol, &dir, &len);
    let dr2 = dot(dir, dir);
    if (dr2 < 1.0 / 32768.0) {
        dir = vec2<f32>(1.0, 0.0);
    } else {
        dir = dir * inverseSqrt(dr2);
    }
    len = len * 0.5;
    len = len * len;
    let stretch = dot(dir, dir) / max(abs(dir.x), abs(dir.y));
    let len2 = vec2<f32>(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    let lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    let clp = 1.0 / lob;
    var acc = vec4<f32>(0.0);
    easu_tap(vec2<f32>(0.0, -1.0) - pp, dir, len2, lob, clp, b, &acc);
    easu_tap(vec2<f32>(1.0, -1.0) - pp, dir, len2, lob, clp, c, &acc);
    easu_tap(vec2<f32>(-1.0, 1.0) - pp, dir, len2, lob, clp, i, &acc);
    easu_tap(vec2<f32>(0.0, 1.0) - pp, dir, len2, lob, clp, j, &acc);
    easu_tap(vec2<f32>(0.0, 0.0) - pp, dir, len2, lob, clp, f, &acc);
    easu_tap(vec2<f32>(-1.0, 0.0) - pp, dir, len2, lob, clp, e, &acc);
    easu_tap(vec2<f32>(1.0, 1.0) - pp, dir, len2, lob, clp, k, &acc);
    easu_tap(vec2<f32>(2.0, 1.0) - pp, dir, len2, lob, clp, l, &acc);
    easu_tap(vec2<f32>(2.0, 0.0) - pp, dir, len2, lob, clp, h, &acc);
    easu_tap(vec2<f32>(1.0, 0.0) - pp, dir, len2, lob, clp, g, &acc);
    easu_tap(vec2<f32>(1.0, 2.0) - pp, dir, len2, lob, clp, o, &acc);
    easu_tap(vec2<f32>(0.0, 2.0) - pp, dir, len2, lob, clp, n, &acc);
    let lo = min(min(f, g), min(j, k));
    let hi = max(max(f, g), max(j, k));
    return min(hi, max(lo, acc.rgb / max(acc.a, 0.0001)));
}

// A plain smooth blend of the four source pixels around p (in source pixels, from the corner of the first).
fn smooth_at(p: vec2<f32>) -> vec3<f32> {
    let origin = floor(p);
    let f = p - origin;
    let x = i32(origin.x);
    let y = i32(origin.y);
    // Precompute the two clamped columns and two clamped row bases once, and hoist blit.blend out of the 4 reads.
    let max_x = i32(blit.width) - 1;
    let max_y = i32(blit.height) - 1;
    let x0 = u32(clamp(x, 0, max_x));
    let x1 = u32(clamp(x + 1, 0, max_x));
    let y0 = u32(clamp(y, 0, max_y)) * blit.width;
    let y1 = u32(clamp(y + 1, 0, max_y)) * blit.width;
    let cur = blit.current;
    var s00 = unpack4x8unorm(pixels[cur + y0 + x0]).rgb;
    var s01 = unpack4x8unorm(pixels[cur + y0 + x1]).rgb;
    var s10 = unpack4x8unorm(pixels[cur + y1 + x0]).rgb;
    var s11 = unpack4x8unorm(pixels[cur + y1 + x1]).rgb;
    if (blit.blend == 1u) {
        let prev = blit.previous;
        s00 = (s00 + unpack4x8unorm(pixels[prev + y0 + x0]).rgb) * 0.5;
        s01 = (s01 + unpack4x8unorm(pixels[prev + y0 + x1]).rgb) * 0.5;
        s10 = (s10 + unpack4x8unorm(pixels[prev + y1 + x0]).rgb) * 0.5;
        s11 = (s11 + unpack4x8unorm(pixels[prev + y1 + x1]).rgb) * 0.5;
    }
    let top = mix(s00, s01, f.x);
    let bottom = mix(s10, s11, f.x);
    return mix(top, bottom, f.y);
}

// A picture bigger than the window (an upscaled one in a smaller window): the looks above enlarge, and reading a few source pixels
// per screen pixel skips the rest, which put jagged steps along thin edges such as text. Here every screen pixel is the average of
// the source area it covers (2 to 6 smooth reads each way), the clean reduction that upscaling is for; it needs no edge smoothing.
fn reduced_scene(uv: vec2<f32>) -> vec3<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let footprint = size / vec2<f32>(f32(blit.out_width), f32(blit.out_height));
    let n = vec2<i32>(clamp(ceil(footprint) + 1.0, vec2<f32>(2.0), vec2<f32>(6.0)));
    let centre = uv * size - 0.5;
    var sum = vec3<f32>(0.0);
    for (var j = 0; j < n.y; j = j + 1) {
        for (var i = 0; i < n.x; i = i + 1) {
            let offset = ((vec2<f32>(f32(i), f32(j)) + 0.5) / vec2<f32>(n) - 0.5) * footprint;
            sum = sum + smooth_at(centre + offset);
        }
    }
    return sum / f32(n.x * n.y);
}

fn lens_mist(uv: vec2<f32>, picture: vec3<f32>, on_ui: bool) -> vec3<f32> {
    // a soft look through fogged glass: the picture spread over a few pixels, a little lifted and cooler, more at the edges.
    // Over the game's HUD and texts only the lift (no spreading): the same brightness as around them, the letters stay sharp.
    let px = vec2<f32>(2.5 / max(f32(blit.out_width), 1.0), 2.5 / max(f32(blit.out_height), 1.0));
    var spread = picture;
    if (!on_ui) {
        spread = (scene(clamp(uv + vec2<f32>(px.x, px.y), vec2<f32>(0.0), vec2<f32>(1.0))) +
                  scene(clamp(uv + vec2<f32>(-px.x, px.y), vec2<f32>(0.0), vec2<f32>(1.0))) +
                  scene(clamp(uv + vec2<f32>(px.x, -px.y), vec2<f32>(0.0), vec2<f32>(1.0))) +
                  scene(clamp(uv + vec2<f32>(-px.x, -px.y), vec2<f32>(0.0), vec2<f32>(1.0)))) * 0.25;
    }
    let edge = smoothstep(0.2, 0.75, length((uv - vec2<f32>(0.5)) * vec2<f32>(1.0, 1.25)));
    let fogged = spread * 0.9 + vec3<f32>(0.05, 0.06, 0.075);
    return mix(picture, fogged, clamp(lens.mist, 0.0, 1.0) * (0.2 + 0.8 * edge) * 0.65);
}

// rawdanger-recomp: contrast-adaptive sharpening (options bits 5-6: 0 off, 1 low, 2 medium, 3 high). The picture against the
// mean of its four neighbours one source pixel away, pushed apart by an amount that shrinks where the neighbourhood already has
// strong contrast (no halos on hard edges, more on soft detail), kept inside the neighbourhood's range. Written for this project.
fn sharpen(uv: vec2<f32>, c: vec3<f32>, level: u32) -> vec3<f32> {
    let px = vec2<f32>(1.0 / max(f32(blit.width), 1.0), 1.0 / max(f32(blit.height), 1.0));
    let n = scene(clamp(uv - vec2<f32>(0.0, px.y), vec2<f32>(0.0), vec2<f32>(1.0)));
    let s = scene(clamp(uv + vec2<f32>(0.0, px.y), vec2<f32>(0.0), vec2<f32>(1.0)));
    let w = scene(clamp(uv - vec2<f32>(px.x, 0.0), vec2<f32>(0.0), vec2<f32>(1.0)));
    let e = scene(clamp(uv + vec2<f32>(px.x, 0.0), vec2<f32>(0.0), vec2<f32>(1.0)));
    let mn = min(c, min(min(n, s), min(w, e)));
    let mx = max(c, max(max(n, s), max(w, e)));
    let room = clamp(min(mn, vec3<f32>(1.0) - mx) / max(mx, vec3<f32>(0.0001)), vec3<f32>(0.0), vec3<f32>(1.0));
    let strength = select(select(1.2, 0.8, level == 2u), 0.45, level == 1u);
    let k = sqrt(room) * strength;
    let detail = c - (n + s + w + e) * 0.25;
    return clamp(c + detail * k, mn, mx);
}

// How much of the game's HUD and texts is at this place (0 ... 1): in their boxes, the pixels that changed while they were drawn; the whole
// box when there is no such pair of pictures (lens.ui_count: bits 0-7 how many boxes, bit 8 a pair, bit 9 which)
fn hud_changed(x: i32, y: i32, at: u32) -> f32 {
    let i = u32(clamp(y, 0, 447)) * 640u + u32(clamp(x, 0, 639));
    let d = abs(unpack4x8unorm(hud[at + i]).rgb - unpack4x8unorm(hud[at + 286720u + i]).rgb);
    return max(d.r, max(d.g, d.b));
}
fn over_ui(uv: vec2<f32>) -> f32 {
    let n = min(lens.ui_count & 255u, 32u);
    for (var i = 0u; i < n; i = i + 1u) {
        let b = lens.ui[i];
        if (uv.x < b.x || uv.y < b.y || uv.x > b.z || uv.y > b.w) { continue; }
        if ((lens.ui_count & 256u) == 0u) { return 1.0; }
        let at = select(0u, 573440u, (lens.ui_count & 512u) != 0u);
        let p = uv * vec2<f32>(640.0, 448.0) - 0.5;
        let o = vec2<i32>(floor(p));
        let f = fract(p);
        // (the most of what is round here, falling off within a game pixel and a half: no hole in a letter, no hard edge)
        var most = 0.0;
        for (var y = -1; y <= 2; y = y + 1) {
            for (var x = -1; x <= 2; x = x + 1) {
                let d = length(vec2<f32>(f32(x), f32(y)) - f);
                if (d < 1.9) { most = max(most, smoothstep(0.012, 0.045, hud_changed(o.x + x, o.y + y, at)) * (1.0 - smoothstep(0.9, 1.9, d))); }
            }
        }
        if (most > 0.3) { return most; }
        // inside a ring or a frame (the wet icon's dark glass, the compass) the change can be too small to see: there is HUD on all four sides
        for (var side = 0; side < 4; side = side + 1) {
            let step_ = select(vec2<i32>(0, 3), vec2<i32>(3, 0), side < 2) * select(1, -1, (side & 1) == 1);
            var met = false;
            for (var k = 1; k <= 18; k = k + 1) {
                if (hud_changed(o.x + step_.x * k, o.y + step_.y * k, at) > 0.05) { met = true; break; }
            }
            if (!met) { return most; }
        }
        return 1.0;
    }
    return 0.0;
}

// v0.10.68 (asked: "The ui should have priority over the shader, always on top, add a little flavor to the ui, they also interact with the
// shader effects"): the game's compass and clothes icon, on top of everything, are out in the weather too: small beads stand on them when
// he is wet, snow lies along their upper edges. Never on the words and windows (only the two bottom corners).
fn ui_weather(uv: vec2<f32>, plain: vec3<f32>) -> vec3<f32> {
    if ((lens.ui_count & 256u) == 0u) { return plain; }
    // (whichever of the 65 compasses he wears, tall or flat: the piece that stands in a bottom corner, however far up it reaches)
    var corner = false;
    for (var i = 0u; i < min(lens.ui_count & 255u, 32u); i = i + 1u) {
        let b = lens.ui[i];
        if (uv.x >= b.x && uv.y >= b.y && uv.x <= b.z && uv.y <= b.w && b.w > 0.90 && (b.x > 0.60 || b.z < 0.30)) { corner = true; }
    }
    if (!corner) { return plain; }
    var c = plain;
    let g = uv * vec2<f32>(640.0, 448.0);
    let light = dot(c, vec3<f32>(0.30, 0.59, 0.11));
    let aspect = f32(blit.out_width) / max(f32(blit.out_height), 1.0);
    let to = vec2<f32>(aspect, 1.0);
    if (lens.ice.y > 0.02) {   // v0.10.69: dust and soot on it
        let g1 = frost_noise(g * 0.09) * 0.6 + frost_noise(g * 0.45) * 0.4;
        c = mix(c, vec3<f32>(0.30, 0.27, 0.24) * (0.35 + 0.9 * light), clamp(lens.ice.y * (0.15 + 0.75 * g1), 0.0, 0.6));
    }
    if (lens.feel.x > 0.02) { c = c * (1.0 - 0.10 * lens.feel.x); }
    if (lens.ice.x > 0.02) {   // v0.10.69: ice: from the rims of the letters and the ring inwards, in short crystals, a glint wandering over them
        let o = vec2<i32>(floor(g));
        let pair = select(0u, 573440u, (lens.ui_count & 512u) != 0u);
        var rim = 0.0;   // how near its edge this place is
        for (var k = 1; k <= 4; k = k + 1) {
            let least = min(min(hud_changed(o.x, o.y - k, pair), hud_changed(o.x, o.y + k, pair)), min(hud_changed(o.x - k, o.y, pair), hud_changed(o.x + k, o.y, pair)));
            if (least < 0.08) { rim = 1.0 - (f32(k) - 1.0) * 0.25; break; }
        }
        let p = uv * to;
        let grain = ice_plates(p * 1.3, 17.0);
        let patch_ = frost_noise(p * 19.0) * 0.6 + frost_noise(p * 47.0) * 0.4;
        let much = clamp(lens.ice.x * 1.30 - 0.70 * patch_ - 0.60 * (1.0 - rim) + 0.75 * (grain - 0.5), 0.0, 1.0);
        let body = smoothstep(0.0, 0.45, much) * (0.25 + 0.60 * grain) * (0.62 + 0.38 * rim);   // (what it says stays to be read)
        let cold = vec3<f32>(0.78, 0.88, 1.0) * (0.34 + 0.52 * light + 0.22 * grain);
        let spark = pow(bead_hash(floor(g * 1.5), 61.0), 40.0) * smoothstep(0.75, 1.0, sin(lens.clock * 0.7 + bead_hash(floor(g * 1.5), 62.0) * 6.28)) * body;
        c = mix(c, cold, clamp(body, 0.0, 0.85)) + vec3<f32>(0.8, 0.9, 1.0) * spark;
    }
    // v0.10.69 (a recording: "dew are way too static on ui elements"): the beads are water with a place and a weight of their own (host/ui_water.cpp):
    // they grow, flow together, run down and off. Each shows the piece behind it, bent
    let n = u32(lens.ice.z);
    if (n > 0u) {
        var w = Water(0.0, vec2<f32>(0.0), 0.0, vec2<f32>(0.0), 0.0);
        for (var i = 0u; i < min(n, 64u); i = i + 1u) {
            let b = lens.beads[i];
            let q = (uv - b.xy) * to;
            if (abs(q.x) > b.z * 1.65 || abs(q.y) > b.z * 1.65) { continue; }
            add_water(&w, q, b.z, fract(b.w), b.xy, 1.0, floor(b.w) / 50.0);
        }
        if (w.height > 0.02) {
            let soft = min(0.08 + 0.0011 * w.height / max(w.size, 1e-6), 0.30);
            let cover = smoothstep(kWaterEdge - soft * 0.5, kWaterEdge + soft * 0.5, w.height);
            if (cover > 0.0) {
                let r = w.size / w.height;
                let ice = w.ice / w.height;
                let dist = clamp(sqrt(max(1.0 - sqrt(min(w.height, 1.0)), 0.0)) * 1.35, 0.0, 1.0);
                let normal = w.lean / max(length(w.lean), 1e-5) * dist;
                let rim = smoothstep(0.45, 1.0, dist);
                var view = scene(clamp(uv - normal / to * r * (0.35 + 0.9 * dist * dist), vec2<f32>(0.002), vec2<f32>(0.998)));
                let lit = max(dot(view, vec3<f32>(0.30, 0.59, 0.11)), light * 0.6) + 0.05;
                view = view * (1.06 - rim * (0.40 - 0.34 * normal.y)) + vec3<f32>(0.75, 0.85, 1.0) * lit * 0.45 * rim * smoothstep(0.2, 1.0, normal.y);
                let up = sqrt(max(0.0, 1.0 - dist * dist));
                let glint = pow(max(dot(vec3<f32>(normal, up), normalize(vec3<f32>(-0.42, -0.58, 0.70))), 0.0), 38.0);
                view = view + vec3<f32>(0.85, 0.92, 1.0) * glint * (0.30 + 0.45 * lit) * (1.0 - 0.5 * ice);
                view = frozen_over(uv * to, view, ice, dist, normal, lit);
                c = mix(c, view, cover);
            }
        }
    }
    if (lens.feel.y > 0.02) {
        let o = vec2<i32>(floor(g));
        let pair = select(0u, 573440u, (lens.ui_count & 512u) != 0u);
        let most = lens.feel.y * (0.5 + 2.1 * frost_noise(vec2<f32>(g.x * 0.31, 3.0)));
        var bare = 9.0;   // how far above this place the piece ends
        // (the letters, the ring and the icon hold it, not the faint shade behind them)
        if (hud_changed(o.x, o.y, pair) > 0.17) {
            for (var k = 1; k <= 3; k = k + 1) {
                if (hud_changed(o.x, o.y - k, pair) < 0.12) { bare = f32(k) - 1.0 + fract(g.y); break; }
            }
        }
        let lies = (1.0 - smoothstep(most - 0.5, most + 0.4, bare)) * smoothstep(0.0, 0.15, lens.feel.y);
        c = mix(c, vec3<f32>(0.80, 0.86, 0.93) * (0.90 + 0.14 * frost_noise(g * 1.3)), lies * 0.85);
    }
    return c;
}

// v0.10.66 (asked: water on the lens in the manner of the rain-drop mods): the drops as one body of water, not as pictures laid over
// each other. Each drop, and each of the fine beads between them, adds to a height at the pixel; where the heights together pass a
// threshold there is water, so drops that touch flow into one outline. The view through it is worked out once, from the middle and
// the slope of what is there: upside down and wide, as a bead of water shows a room, out of focus, dark at its upper rim and light at
// its lower one. Written for this project from how water on glass looks.
const kWaterEdge: f32 = 0.2037;   // a lone drop's height at its own radius: (1 - 1 / 1.35^2)^2
fn bead_hash(p: vec2<f32>, k: f32) -> f32 {
    let q = fract((p + lens.ice.w) * vec2<f32>(0.1031, 0.1030) + k * 0.0973);   // (v0.10.74: lens.ice.w, another pattern each time)
    let d = dot(q, q.yx + vec2<f32>(33.33 + k, 33.33 + k));
    return fract((q.x + d) * (q.y + d) * (1.7 + k));
}
struct Water {
    height: f32,
    middle: vec2<f32>,
    size: f32,
    lean: vec2<f32>,
    ice: f32,       // v0.10.69: how much of it has frozen
}
fn add_water(w: ptr<function, Water>, q: vec2<f32>, r: f32, seed: f32, middle: vec2<f32>, amount: f32, ice: f32) {
    let len = length(q);
    if (len >= r * 1.62) { return; }
    // no drop is a circle: two bulges and three small ones, turned by its seed
    let n = q / max(len, 1e-6);
    let two = vec2<f32>(n.x * n.x - n.y * n.y, 2.0 * n.x * n.y);
    let three = vec2<f32>(two.x * n.x - two.y * n.y, two.x * n.y + two.y * n.x);
    let turn = seed * 43.0;
    let shape = 1.0 + 0.11 * dot(two, vec2<f32>(cos(turn), sin(turn))) + 0.07 * dot(three, vec2<f32>(cos(turn * 1.7), sin(turn * 1.7)));
    let d = len / (r * shape * 1.35);
    if (d >= 1.0) { return; }
    let t = (1.0 - d * d) * (1.0 - d * d) * amount;
    (*w).height = (*w).height + t;
    (*w).middle = (*w).middle + middle * t;
    (*w).size = (*w).size + r * t;
    (*w).lean = (*w).lean + q / r * t;
    (*w).ice = (*w).ice + ice * t;
}
// v0.10.69 (a recording: "improve the water and ice mix shader if both enviroments are met, the water turning into ice then sludge should be
// refined"): a drop that freezes, or an iced one that thaws. The ice stands in from the rim: needles first, then a cloudy body with air
// shut into its middle; between the ice and the water that is left lies slush, loose grains in water, moving a little. `p` a place on the
// glass (picture heights), `view` what the water shows, `ice` 0 ... 1, `dist` 0 the drop's middle ... 1 its rim.
fn frozen_over(p: vec2<f32>, view: vec3<f32>, ice: f32, dist: f32, normal: vec2<f32>, light: f32) -> vec3<f32> {
    if (ice <= 0.01) { return view; }
    let n = normal / max(length(normal), 1e-4);
    let turn = atan2(n.y, n.x);
    let needles = frost_noise(vec2<f32>(turn * 5.5 + p.x * 40.0, dist * 3.0)) * 0.6 + frost_noise(vec2<f32>(turn * 13.0, dist * 5.0 + p.y * 60.0)) * 0.4;
    let grain = frost_noise(p * 310.0) * 0.55 + frost_noise(p * 720.0) * 0.45;
    // how deep in from the rim it has got here (under 0 water, over 1 ice)
    let front = (ice * 1.75 - (1.0 - dist) - 0.38 + (needles - 0.5) * 0.55) / 0.42;
    let solid = smoothstep(0.55, 1.15, front);
    let mush = smoothstep(-0.25, 0.45, front) * (1.0 - solid);
    let air = smoothstep(0.55, 0.0, dist) * (0.5 + 0.5 * grain) * smoothstep(0.6, 1.0, ice);
    let glass = mix(view, vec3<f32>(0.80, 0.89, 1.0) * (0.10 + 0.95 * light), 0.34 + 0.30 * needles + 0.30 * air);
    let edge = pow(clamp(0.5 - 0.5 * n.y * dist - 0.25 * n.x * dist, 0.0, 1.0), 3.0) * smoothstep(0.55, 0.95, dist);
    let iced = glass + vec3<f32>(0.85, 0.93, 1.0) * (edge * 0.22 + smoothstep(0.80, 0.95, needles) * 0.10) * (0.25 + light);
    let grains = smoothstep(0.42, 0.66, grain + 0.22 * front - 0.08);
    let slush = mix(view * 0.94, vec3<f32>(0.74, 0.81, 0.90) * (0.12 + 0.85 * light), grains * 0.62) + vec3<f32>(0.8, 0.9, 1.0) * smoothstep(0.62, 0.72, grain) * (1.0 - smoothstep(0.72, 0.82, grain)) * 0.12 * (0.3 + light);
    return mix(mix(view, slush, mush), iced, solid);
}

// v0.10.66 (asked: "Game have snow environments as well ... improve upon based on the water shader"): snow on the lens. A flake is a clump
// of ice, not of water: white, soft, uneven, lit by the scene round it; it thins from the outside as it melts and leaves its drop.
fn frost_noise(p: vec2<f32>) -> f32 {
    let i = floor(p);
    let f = fract(p);
    let u = f * f * (3.0 - 2.0 * f);
    return mix(mix(bead_hash(i, 31.0), bead_hash(i + vec2<f32>(1.0, 0.0), 31.0), u.x),
               mix(bead_hash(i + vec2<f32>(0.0, 1.0), 31.0), bead_hash(i + vec2<f32>(1.0, 1.0), 31.0), u.x), u.y);
}
fn snow_over(uv: vec2<f32>, c: vec3<f32>, snow: f32) -> vec3<f32> {
    if (snow <= 0.0) { return c; }
    let g = vec2<f32>(0.03, 0.05);   // lit by what is round it, not by what is behind it alone
    let around = (scene(clamp(uv + g, vec2<f32>(0.0), vec2<f32>(1.0))) + scene(clamp(uv - g, vec2<f32>(0.0), vec2<f32>(1.0))) +
                  scene(clamp(uv + vec2<f32>(g.x, -g.y), vec2<f32>(0.0), vec2<f32>(1.0))) + scene(clamp(uv + vec2<f32>(-g.x, g.y), vec2<f32>(0.0), vec2<f32>(1.0)))) * 0.25;
    let light = dot(around, vec3<f32>(0.30, 0.59, 0.11));
    let white = mix(vec3<f32>(0.90, 0.95, 1.0) * light, around, 0.35) * 1.45 + vec3<f32>(0.10, 0.11, 0.13);
    return mix(c, white, snow * 0.92);
}
// v0.10.68 (a recording: "when there is snow mixed with water, the shader on screen should blend those two"): snow that water has got into:
// slush. Grey and see-through instead of white, its grain open, the water in it catching the light; `wet`: how much of it is water here.
fn slush_over(uv: vec2<f32>, dry: vec3<f32>, view: vec3<f32>, snow: f32, wet: f32, normal: vec2<f32>, light: f32) -> vec3<f32> {
    let white = snow_over(uv, dry, snow);
    if (snow <= 0.0 || wet <= 0.0) { return mix(white, view, wet); }
    let grain = frost_noise(uv * vec2<f32>(420.0, 240.0)) * 0.6 + frost_noise(uv * vec2<f32>(900.0, 510.0)) * 0.4;
    let body = clamp(snow * (0.35 + 0.75 * grain), 0.0, 0.85);
    let soaked = mix(view, snow_over(uv, view, 1.0) * vec3<f32>(0.80, 0.85, 0.90), body);
    let shine = pow(clamp(0.5 - 0.5 * normal.y - 0.3 * normal.x + (grain - 0.5) * 0.5, 0.0, 1.0), 6.0) * (0.10 + 0.45 * light) * snow;
    return mix(white, soaked + vec3<f32>(0.85, 0.92, 1.0) * shine, wet);
}
fn flake(q: vec2<f32>, r: f32, seed: f32, ice: f32) -> f32 {
    let len = length(q);
    if (len >= r * 1.5) { return 0.0; }
    let n = q / max(len, 1e-6);
    let a = atan2(n.y, n.x) + seed * 6.28;
    // some still have their six arms, most are clumps
    let arms = select(0.10, 0.34, fract(seed * 7.13) > 0.6) * cos(a * 6.0);
    let clump = 0.20 * sin(a * 2.0 + seed * 31.0) + 0.14 * sin(a * 5.0 + seed * 57.0) + 0.08 * sin(a * 9.0 + seed * 13.0);
    let edge = 1.0 + arms + clump;
    let grain = frost_noise(q / r * 5.5 + vec2<f32>(seed * 91.0, seed * 47.0));
    let d = len / (r * max(edge, 0.35)) + (grain - 0.5) * 0.55 + (1.0 - ice) * 0.55;
    return (1.0 - smoothstep(0.45, 1.0, d)) * (0.72 + 0.28 * grain);
}
// frost from the corners inward. v0.10.68 (a video: v0.10.66's feathers, thin lines of ice, read as the contour lines of a map): a body
// of ice: milky and nearly closed at the rim, what is behind it blurred; its grain is short fibres lying one way in each plate, never lines;
// inwards it breaks up into loose crystals and is gone.
fn frost_fibre(p: vec2<f32>, id: vec2<f32>) -> f32 {
    let turn = bead_hash(id, 35.0) * 3.1416;
    let q = vec2<f32>(p.x * cos(turn) + p.y * sin(turn), p.y * cos(turn) - p.x * sin(turn));
    return frost_noise(q * vec2<f32>(26.0, 120.0) + id * 7.0) * 0.6 + frost_noise(q * vec2<f32>(60.0, 230.0) + id * 3.0) * 0.4;
}
// (v0.10.69: the grain of the ice at a place: that of the two plates nearest, one going over into the other)
fn ice_plates(p: vec2<f32>, many: f32) -> f32 {
    let g = p * many + (vec2<f32>(frost_noise(p * many * 1.5), frost_noise(p * many * 1.5 + vec2<f32>(5.2, 1.3))) - 0.5) * 1.3;
    let id = floor(g);
    var f1 = 9.0;
    var f2 = 9.0;
    var one = vec2<f32>(0.0);
    var two = vec2<f32>(0.0);
    for (var j = -1; j <= 1; j = j + 1) {
        for (var i = -1; i <= 1; i = i + 1) {
            let n = id + vec2<f32>(f32(i), f32(j));
            let d = length(n + vec2<f32>(bead_hash(n, 33.0), bead_hash(n, 34.0)) - g);
            if (d < f1) { f2 = f1; two = one; f1 = d; one = n; } else if (d < f2) { f2 = d; two = n; }
        }
    }
    return mix(frost_fibre(p, one), frost_fibre(p, two), 0.5 * (1.0 - smoothstep(0.0, 0.45, f2 - f1)));
}
fn frost_over(uv: vec2<f32>, c: vec3<f32>, much: f32, aspect: f32, thaw: f32, halo: f32) -> vec3<f32> {
    let p = vec2<f32>((uv.x - 0.5) * aspect, uv.y - 0.5);
    let out = length((uv - vec2<f32>(0.5)) * vec2<f32>(1.0, 1.08)) * 1.42;   // 0 the middle, 1 the corners
    let start = 1.10 - 0.50 * much;
    if (out < start - 0.24 && halo < 0.02) { return c; }
    let big = frost_noise(p * 5.0) * 0.55 + frost_noise(p * 12.0 + 3.7) * 0.30 + frost_noise(p * 27.0 + 9.1) * 0.15;
    // the two plates nearest here, one going over into the other
    let warp = vec2<f32>(frost_noise(p * 9.0), frost_noise(p * 9.0 + vec2<f32>(5.2, 1.3))) - 0.5;
    let g = p * 6.0 + warp * 1.3;
    let id = floor(g);
    var f1 = 9.0;
    var f2 = 9.0;
    var one = vec2<f32>(0.0);
    var two = vec2<f32>(0.0);
    for (var j = -1; j <= 1; j = j + 1) {
        for (var i = -1; i <= 1; i = i + 1) {
            let n = id + vec2<f32>(f32(i), f32(j));
            let d = length(n + vec2<f32>(bead_hash(n, 33.0), bead_hash(n, 34.0)) - g);
            if (d < f1) { f2 = f1; two = one; f1 = d; one = n; } else if (d < f2) { f2 = d; two = n; }
        }
    }
    let grain = mix(frost_fibre(p, one), frost_fibre(p, two), 0.5 * (1.0 - smoothstep(0.0, 0.45, f2 - f1)));
    // v0.10.69: it grows out from frozen drops as well (halo), and running water eats a way through it (thaw), with a hem of slush
    let depth = max((out - start) / 0.34 + (big - 0.5) * 1.15, -0.15) + halo * (0.75 + 0.6 * (big - 0.5)) - thaw * 1.7;   // under 0 none, 1 and over closed
    let closed = smoothstep(0.30, 1.05, depth);
    let loose = smoothstep(0.58, 0.80, grain + (frost_noise(p * 95.0) - 0.5) * 0.35) * smoothstep(-0.10, 0.40, depth);
    let hem = smoothstep(0.04, 0.30, thaw) * (1.0 - smoothstep(0.55, 0.95, thaw));
    let lumps = smoothstep(0.38, 0.62, frost_noise(p * 330.0) * 0.6 + frost_noise(p * 700.0) * 0.4);
    let ice = clamp(max(closed * (0.66 + 0.55 * (grain - 0.35)), loose * 0.55), 0.0, 0.92) * (1.0 - hem * (0.80 - 0.62 * lumps));
    if (ice <= 0.003) { return c; }
    let push = warp * 0.014 * closed / vec2<f32>(aspect, 1.0);
    let r = vec2<f32>(0.010 / aspect, 0.010) * (0.3 + closed);
    let lo = vec2<f32>(0.002);
    let hi = vec2<f32>(0.998);
    let behind = (scene_under(clamp(uv + push + r, lo, hi)) + scene_under(clamp(uv + push - r, lo, hi)) + scene_under(clamp(uv + push + vec2<f32>(r.x, -r.y), lo, hi)) +
                  scene_under(clamp(uv + push + vec2<f32>(-r.x, r.y), lo, hi))) * 0.25;
    let light = dot(behind, vec3<f32>(0.30, 0.59, 0.11));
    let white = mix(behind, vec3<f32>(0.88, 0.94, 1.0) * light, 0.75) * (0.95 + 0.55 * grain) + vec3<f32>(0.10, 0.115, 0.135) * (0.55 + 0.9 * grain);
    return mix(c, mix(white, white * vec3<f32>(0.78, 0.84, 0.90) + vec3<f32>(0.10, 0.11, 0.12) * lumps * light, hem), ice);
}

// v0.10.66 (asked: "check if there is any more environment that works to implement into the shader on screen"): the air over a fire
// shakes what is behind it: narrow at its foot, wider and weaker as it rises; quick small waves going up
fn heat_push(uv: vec2<f32>, to: vec2<f32>) -> vec2<f32> {
    var push = vec2<f32>(0.0);
    for (var i = 0u; i < 3u; i = i + 1u) {
        let h = lens.heat[i];
        if (h.w <= 0.0) { continue; }
        let q = (uv - h.xy) * to / h.z;
        if (q.y > 0.5 || q.y < -3.4 || abs(q.x) > 1.7) { continue; }
        let rise = clamp(-q.y / 3.4, 0.0, 1.0);
        let wide = 0.55 + 1.0 * rise;
        let much = h.w * smoothstep(0.0, 1.0, 1.0 - abs(q.x) / wide) * (1.0 - smoothstep(0.0, 0.5, q.y)) * (1.0 - rise) * smoothstep(-0.2, 0.35, rise + 0.1);
        if (much <= 0.0) { continue; }
        let p = vec2<f32>(q.x * 3.0, q.y * 2.2 + lens.clock * 2.6);
        let n = vec2<f32>(frost_noise(p), frost_noise(p + vec2<f32>(7.3, 2.9))) - 0.5 + (vec2<f32>(frost_noise(p * 2.7 + 4.0), frost_noise(p * 2.7 + 11.0)) - 0.5) * 0.5;
        push = push + n * much * h.z * vec2<f32>(0.055, 0.035);
    }
    return push / to;
}
// the picture as a drop shows it: without the game's 2D, which lies over the water, not behind it (where the picture before it was kept)
fn scene_under(uv: vec2<f32>) -> vec3<f32> {
    let n = min(lens.ui_count & 255u, 32u);
    if ((lens.ui_count & 256u) != 0u) {
        for (var i = 0u; i < n; i = i + 1u) {
            let b = lens.ui[i];
            if (uv.x < b.x || uv.y < b.y || uv.x > b.z || uv.y > b.w) { continue; }
            let at = select(0u, 573440u, (lens.ui_count & 512u) != 0u);
            let o = vec2<u32>(clamp(uv * vec2<f32>(640.0, 448.0), vec2<f32>(0.0), vec2<f32>(639.0, 447.0)));
            return unpack4x8unorm(hud[at + o.y * 640u + o.x]).rgb;
        }
    }
    return scene(uv);
}
// dust and soot settled on the glass: soft specks out of focus and a few smears, dull, lit a little by the picture
fn dust_over(uv: vec2<f32>, c: vec3<f32>, much: f32, to: vec2<f32>, wet: f32) -> vec3<f32> {
    var cover = 0.0;
    for (var l = 0u; l < 3u; l = l + 1u) {
        let cell = select(select(0.030, 0.062, l == 1u), 0.135, l == 2u);
        let at = uv * to / cell + vec2<f32>(f32(l) * 17.3, f32(l) * 5.9);
        let id = floor(at);
        let k = bead_hash(id, 41.0 + f32(l));
        if (k > much * select(select(0.16, 0.13, l == 1u), 0.10, l == 2u)) { continue; }
        let q = at - id - vec2<f32>(0.30) - 0.4 * vec2<f32>(bead_hash(id, 44.0), bead_hash(id, 45.0));
        let big = bead_hash(id, 46.0);
        let r = 0.05 + 0.24 * big * big;
        let d = length(q * vec2<f32>(1.0, 0.75 + 0.5 * k)) / r + (frost_noise(q * 9.0 + id) - 0.5) * 0.7;
        cover = max(cover, (1.0 - smoothstep(0.0, 1.2, d)) * select(0.46, 0.20, l == 2u) * (0.5 + 0.5 * bead_hash(id, 47.0)));
    }
    cover = cover * (1.0 - wet) * min(much * 2.0, 1.0);
    let light = dot(c, vec3<f32>(0.30, 0.59, 0.11));
    let film_ = much * 0.10 * smoothstep(0.25, 0.8, length(uv - vec2<f32>(0.5)));   // a dull veil towards the edges
    return mix(c, vec3<f32>(0.42, 0.38, 0.33) * (0.10 + 0.75 * light), clamp(cover + film_, 0.0, 0.8));
}
fn drops_over(uv: vec2<f32>, picture: vec3<f32>, on_ui: bool) -> vec3<f32> {
    var c = picture;
    let misted = lens.mist > 0.01;
    var snow = 0.0;
    if (on_ui) {   // the drops stay under the game's 2D
        if (misted) { c = lens_mist(uv, c, on_ui); }
        return c;
    }
    let aspect = f32(blit.out_width) / max(f32(blit.out_height), 1.0);
    let to = vec2<f32>(aspect, 1.0);
    if (lens.heat[0].w > 0.0) {
        let push = heat_push(uv, to);
        if (abs(push.x) + abs(push.y) > 0.00002) { c = scene(clamp(uv + push, vec2<f32>(0.0), vec2<f32>(1.0))); }
    }
    var w = Water(0.0, vec2<f32>(0.0), 0.0, vec2<f32>(0.0), 0.0);
    var film = 0.0;       // the wet path a running drop leaves: the fog and the beads are wiped there
    var film_lean = 0.0;
    let tile = min(u32(uv.x * 16.0), 15u) + min(u32(uv.y * 9.0), 8u) * 16u;
    for (var k = 0u; k < 8u; k = k + 1u) {
        var bits = lens.tiles[tile * 2u + k / 4u][k % 4u];
        while (bits != 0u) {
            let i = k * 32u + countTrailingZeros(bits);
            bits = bits & (bits - 1u);
            let d = lens.drops[i].a;
            let e = lens.drops[i].b;
            let r = max(d.z, 0.0001);
            var q = (uv - d.xy) * to;
            let frozen = floor(max(e.z, 0.0) * 0.5) / 50.0;   // v0.10.69: (its seed under 1, on top of twice its ice in fiftieths)
            let seed = max(e.z, 0.0) - 2.0 * floor(max(e.z, 0.0) * 0.5);
            if (e.x < 0.0) {   // a flake (its ice, 1 ... 0, below nought where a drop has its trail), its water coming out under it
                snow = max(snow, flake(q, r, e.z, -e.x) * d.w * smoothstep(0.0, 0.25, -e.x) * mix(0.62, 1.0, smoothstep(0.45, 0.95, -e.x)));
                if (e.x > -0.92) { add_water(&w, q, r * (0.62 + 0.40 * (1.0 - smoothstep(0.45, 0.92, -e.x))), e.z, d.xy, d.w * (1.0 - smoothstep(0.45, 0.92, -e.x)), 0.0); }
                continue;
            }
            if (e.x > 0.002 && q.y < 0.0 && -q.y < e.x) {
                let t = -q.y / e.x;
                // (the path is not a ruler's: it wavers a little, by where it is on the glass)
                let off = q.x + q.y * e.w * aspect + r * 0.35 * sin(uv.y * 61.0 + seed * 20.0) * smoothstep(0.0, 0.12, t);
                let across = off / (r * (0.82 - 0.4 * t));
                let there = d.w * (1.0 - t) * (1.0 - smoothstep(0.55, 1.0, abs(across)));
                if (there > film) { film = there; film_lean = across; }
            }
            // running: a round belly below, drawn out to a neck above, along its path
            q.x = q.x + q.y * e.w * aspect * 0.5;
            if (q.y < 0.0) {
                q.y = q.y / e.y;
                q.x = q.x * (1.0 + (e.y - 1.0) * 0.9 * min(-q.y / r, 1.5));
            }
            add_water(&w, q, r, seed, d.xy, d.w, frozen);
        }
    }
    // the fine beads: two sizes, each in a place of its own for some seconds; none where a drop has just run
    let thick = lens.more.x;
    if (thick > 0.01) {
        for (var l = 0u; l < 2u; l = l + 1u) {
            let cell = select(0.021, 0.040, l == 0u) * lens.more.y;
            // (the grid turned, and each of its rows pushed along by its own amount: no rows or columns to be seen)
            let cs = select(0.8387, 0.4540, l == 0u);
            let sn = select(0.5446, 0.8910, l == 0u);
            var at = vec2<f32>(uv.x * aspect * cs + uv.y * sn, uv.y * cs - uv.x * aspect * sn) / cell;
            let push = bead_hash(vec2<f32>(floor(at.y), f32(l)), 21.0) * 5.0;
            at.x = at.x + push;
            let id = floor(at);
            let r1 = bead_hash(id, 1.0);
            let lasts = 7.0 + 9.0 * r1;
            let age = lens.clock / lasts + bead_hash(id, 2.0) * 7.0;
            let round_ = floor(age);
            let t = fract(age);
            if (bead_hash(id + vec2<f32>(round_ * 3.7, round_), 3.0) < thick * select(0.62, 0.42, l == 0u)) {
                let jitter = vec2<f32>(bead_hash(id, 4.0 + round_ % 5.0), bead_hash(id, 9.0 + round_ % 5.0));
                let middle = id + vec2<f32>(0.38) + 0.24 * jitter;
                let full = 0.10 + 0.17 * bead_hash(id, 14.0) * bead_hash(id, 15.0 + round_ % 3.0) + 0.05 * r1;
                let r = full * cell * smoothstep(0.0, 0.012, t) * (1.0 - 0.8 * smoothstep(0.65, 1.0, t));
                let off = (at - middle) * cell;
                let q = vec2<f32>(off.x * cs - off.y * sn, off.x * sn + off.y * cs);
                add_water(&w, q, max(r, 1e-5), r1, uv - q / to, 1.0 - smoothstep(0.1, 0.4, film), smoothstep(0.12 + 0.5 * r1, 0.40 + 0.5 * r1, lens.more.z));
            }
        }
    }
    if (film > 0.004) {   // a thin sheet of water: the picture a little drawn aside
        let bend = vec2<f32>(film_lean * film * 0.0045 / aspect, -0.003 * film);
        c = scene(clamp(uv + bend, vec2<f32>(0.0), vec2<f32>(1.0))) * (1.0 + 0.05 * film);
    }
    if (misted) { c = mix(lens_mist(uv, c, false), c, clamp(film * 1.3, 0.0, 0.9)); }
    if (lens.more.w > 0.01) { c = dust_over(uv, c, lens.more.w, to, clamp(film * 1.4 + smoothstep(0.05, 0.2, w.height), 0.0, 1.0)); }
    if (lens.more.z > 0.01) {
        let solid = select(0.0, w.ice / max(w.height, 1e-5), w.height > 1e-5);
        let near_ = smoothstep(0.004, 0.20, w.height);
        c = frost_over(uv, c, lens.more.z, aspect, clamp(film * 1.2 + near_ * (1.0 - smoothstep(0.1, 0.5, solid)), 0.0, 1.0), near_ * smoothstep(0.55, 0.95, solid) * min(lens.more.z * 1.6, 1.0));
    }
    if (w.height < 0.02) { return snow_over(uv, c, snow); }
    let soft = min(0.08 + 0.0011 * w.height / max(w.size, 1e-6), 0.30);   // (a pixel or so wide, whatever the size)
    let cover = smoothstep(kWaterEdge - soft * 0.5, kWaterEdge + soft * 0.5, w.height);
    if (cover <= 0.0) { return snow_over(uv, c, snow); }
    let middle = w.middle / w.height;
    let r = w.size / w.height;
    let dist = clamp(sqrt(max(1.0 - sqrt(min(w.height, 1.0)), 0.0)) * 1.35, 0.0, 1.0);   // 0 the middle, 1 the rim
    let lean = w.lean / max(length(w.lean), 1e-5);
    let normal = lean * dist;
    let up = sqrt(max(0.0, 1.0 - dist * dist));
    // through it: the picture round the drop, turned over, more of it the nearer the rim
    let reach = (0.045 + r * 2.6) * (0.55 + 1.15 * dist * dist);
    let at = middle - normal / to * reach;
    let blur = (0.0022 + r * 0.22) / to;
    let lo = vec2<f32>(0.002);
    let hi = vec2<f32>(0.998);
    var view = scene_under(clamp(at, lo, hi)) * 0.28;
    view = view + scene_under(clamp(at + blur * vec2<f32>(0.9, 0.35), lo, hi)) * 0.18;
    view = view + scene_under(clamp(at + blur * vec2<f32>(-0.35, 0.9), lo, hi)) * 0.18;
    view = view + scene_under(clamp(at + blur * vec2<f32>(-0.9, -0.35), lo, hi)) * 0.18;
    view = view + scene_under(clamp(at + blur * vec2<f32>(0.35, -0.9), lo, hi)) * 0.18;
    if (r > 0.006) {   // the colours part at the rim of the bigger ones
        let part = normal / to * r * 0.22 * dist;
        view.r = mix(view.r, scene_under(clamp(at - part, lo, hi)).r, 0.6 * dist);
        view.b = mix(view.b, scene_under(clamp(at + part, lo, hi)).b, 0.6 * dist);
    }
    let rim = smoothstep(0.5, 1.0, dist);
    let light = max(dot(picture, vec3<f32>(0.30, 0.59, 0.11)), 0.06);
    view = view * (1.10 - rim * (0.46 - 0.30 * normal.y));          // dark where the light leaves sideways, the upper rim most
    view = view + vec3<f32>(0.72, 0.80, 0.92) * light * 0.55 * rim * smoothstep(0.35, 1.0, normal.y);   // the sky gathered at the lower rim
    let glint = pow(max(dot(vec3<f32>(normal, up), normalize(vec3<f32>(-0.42, -0.58, 0.70))), 0.0), 60.0);
    view = view + vec3<f32>(0.85, 0.92, 1.0) * glint * (0.16 + 0.5 * light) * smoothstep(0.0025, 0.007, r);
    view = frozen_over(uv * to, view, w.ice / w.height, dist, normal, light);
    return slush_over(uv, c, view, snow, cover, normal, light);
}

// rawdanger-recomp v0.10.72 (a recording: "light banding is normal troughout the game? add a method to smooth it"). The console lights in whole steps of
// 256, so a slow fade over a dark wall is a row of bands. Where a place and four round it differ by no more than such steps they are one fade: their
// mean goes there, three times from near to far, and half a step of noise hides what is left. Anything drawn differs by more and stays.
fn deband(uv: vec2<f32>, picture: vec3<f32>, level: u32) -> vec3<f32> {
    let one = vec2<f32>(f32(blit.height) / f32(max(blit.width, 1u)) / 448.0, 1.0 / 448.0);
    let at = floor(uv * vec2<f32>(f32(blit.out_width), f32(blit.out_height)));
    var c = picture;
    let most = select(2.3, 3.6, level == 2u) / 255.0;
    for (var i = 0u; i < 3u; i = i + 1u) {
        let r = fract(52.9829189 * fract(0.06711056 * (at.x + f32(i) * 47.0) + 0.00583715 * (at.y + f32(i) * 17.0)));
        let far = (3.0 + 7.0 * f32(i)) * (0.55 + 0.9 * r);
        let a = r * 6.2831853;
        let d = vec2<f32>(cos(a), sin(a)) * far;
        let s0 = scene(uv + d * one);
        let s1 = scene(uv - d * one);
        let s2 = scene(uv + vec2<f32>(-d.y, d.x) * one);
        let s3 = scene(uv - vec2<f32>(-d.y, d.x) * one);
        let off = max(max(abs(s0 - picture), abs(s1 - picture)), max(abs(s2 - picture), abs(s3 - picture)));
        if (max(max(off.x, off.y), off.z) > most) { break; }
        c = mix(c, (s0 + s1 + s2 + s3) * 0.25, 0.75);
    }
    let n = fract(52.9829189 * fract(0.06711056 * at.x + 0.00583715 * at.y)) - 0.5;
    return c + vec3<f32>(n / 255.0);
}
@fragment
fn fs(in: VertexOut) -> @location(0) vec4<f32> {
    if ((blit.options & 128u) != 0u) { return vec4<f32>(0.0, 0.0, 0.0, 1.0); }   // rawdanger-recomp: a scene the player does not see
    // Optional overscan crop (bits 8..10 of blit.options: 0=off, 1=3%, 2=5%, 3=7%, 4=10%)
    // trims CRT overscan margins so the active picture fills the viewport edge-to-edge.
    let crop_idx = (blit.options >> 8u) & 7u;
    var crop = 0.0;
    if (crop_idx == 1u) { crop = 0.03; }
    else if (crop_idx == 2u) { crop = 0.05; }
    else if (crop_idx == 3u) { crop = 0.07; }
    else if (crop_idx == 4u) { crop = 0.10; }
    let uv = in.uv * (1.0 - 2.0 * crop) + vec2<f32>(crop, crop);
    var c: vec3<f32>;
    if (blit.width > blit.out_width + blit.out_width / 16u || blit.height > blit.out_height + blit.out_height / 16u) {
        c = reduced_scene(uv);
    } else {
        if ((blit.options & 6u) == 6u) {
            c = fsr_scene(uv);
            if ((blit.options & 1u) != 0u) { c = edge_aa(uv, c); }
        } else if ((blit.options & 4u) != 0u) {
            c = sharp_scene(uv, (blit.options & 1u) != 0u);   // (upstream: the edge smoothing inside the sharp path)
        } else {
            c = scene(uv);
            if ((blit.options & 1u) != 0u) { c = edge_aa(uv, c); }
        }
        let sharpen_level = (blit.options >> 5u) & 3u;   // rawdanger-recomp: bits 5-6
        if (sharpen_level != 0u) { c = sharpen(uv, c, sharpen_level); }
    }
    let bands = (blit.options >> 14u) & 3u;
    if (bands != 0u) { c = deband(uv, c, bands); }
    if (lens.count > 0u || lens.mist > 0.01 || lens.more.x > 0.01 || lens.more.z > 0.01 || lens.more.w > 0.01 || lens.heat[0].w > 0.0 || lens.feel.x > 0.02 || lens.feel.y > 0.02 || lens.feel.z > 0.01 || lens.ice.x > 0.02 || lens.ice.y > 0.02 || lens.ice.z > 0.5) {
        let ui = over_ui(uv);
        if ((lens.ui_count & 1024u) != 0u) { return vec4<f32>(c * 0.3 + vec3<f32>(ui, 0.0, select(0.0, 0.25, ui > 0.0)), 1.0); }   // (PS2_LENS_HUD=2)
        let plain = c;
        if (ui < 0.996) { c = drops_over(uv, plain, false); }
        if (lens.feel.z > 0.01) {   // v0.10.68: a fire he warms himself at: its light from below, unsteady
            let flicker = 0.82 + 0.18 * frost_noise(vec2<f32>(lens.clock * 5.0, 1.0));
            let from_below = smoothstep(0.15, 1.05, uv.y) * 0.75 + 0.25 * smoothstep(0.35, 0.8, length(uv - vec2<f32>(0.5)));
            let lit = smoothstep(0.0, 0.5, lens.feel.z) * flicker * from_below;
            c = c * (1.0 + vec3<f32>(0.42, 0.13, -0.10) * lit) + vec3<f32>(0.050, 0.020, 0.004) * lit;
        }
        if (ui > 0.004) { c = mix(c, ui_weather(uv, drops_over(uv, plain, true)), ui); }
    }
    return vec4<f32>(clamp(c, vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
}
