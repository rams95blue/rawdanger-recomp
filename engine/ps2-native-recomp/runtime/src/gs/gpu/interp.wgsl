// rawdanger-recomp (v0.10.5): frame generation, the camera between two game steps.
//
// The game moves and draws its world 20 (or 30) times a second; each picture is shown on 3 (or 2) refreshes of a 60 Hz screen.
// The engine knows, for the picture on screen, its depth (copied when the 3D is finished, one value per game pixel) and the
// game's world-to-screen matrix it was drawn with (exact: the GS's x, y and depth are the matrix's x / w, y / w and z / w, and
// its Q is 1 / w). So each pixel can be moved to where the camera of a moment between two steps would show it: back to the
// world with the inverse of the matrix it was drawn with, then onto the screen with the camera of that moment (one 4 x 4 matrix,
// T, made on the processor). The HUD's boxes stay where they are.
//
// Three passes over the picture's samples: clear the keys; splat (each sample's place in the new picture, the nearest one wins:
// the game's depth is bigger nearer); resolve (the winner writes its colour); fill (a place nobody landed on, behind something
// that moved aside, takes the farthest neighbour's colour). The result is copied back over the picture.

struct Params {
    inv: array<vec4<f32>, 4>,     // the inverse of the matrix the picture was drawn with (rows): (x, y, depth, 1) * inv is the world
    mf: array<vec4<f32>, 4>,      // the camera of the moment shown (rows): (world, 1) * mf is the new place
    size: vec4<u32>,              // width, height (samples), scale, the picture's first word in the scratch buffer
    off: vec4<f32>,               // the scene's window offset (GS pixels, x y), game width, game height
    count: vec4<u32>,             // HUD boxes, the depth snapshot's width (game pixels), the hero's limbs, where the colours taken
                                  // with the depth start in `depth` (v0.10.9; 0: not taken, the HUD boxes kept whole)
    motion: vec4<f32>,            // x: how far the hero is moved along its last step's move (the moment - 1: 0 at the step itself)
    boxes: array<vec4<f32>, 32>,  // the HUD's boxes in game pixels: x0 y0 x1 y1
    limb_a: array<vec4<f32>, 12>, // the hero's limbs in the world: one end and the radius
    limb_b: array<vec4<f32>, 12>, // the other end
    move_a: array<vec4<f32>, 12>, // how far each end moved in the last step
    move_b: array<vec4<f32>, 12>,
    caps: array<vec4<f32>, 12>,   // the same limbs on the screen (game pixels): x0 y0 x1 y1
    caps_z: array<vec4<f32>, 12>, // their radius on the screen, the depth at each end, the limb's number (2: the head)
    prev_inv: array<vec4<f32>, 4>,// v0.10.9: the inverse of the matrix the step before's picture was drawn with
    before: vec4<f32>,            // x: that picture is kept (1) and fills the gaps; y, z: its window offset
    prev_m: array<vec4<f32>, 4>,  // and its matrix
}

@group(0) @binding(0) var<storage, read> picture: array<u32>;
@group(0) @binding(1) var<storage, read_write> work: array<atomic<u32>>;   // keys (n), colours (n), the result (n)
@group(0) @binding(2) var<storage, read> depth: array<u32>;
@group(0) @binding(3) var<uniform> params: Params;
// v0.10.6: the characters and their bones. [0]: how many characters, how many bones; then 64 characters, two each: the middle of its
// bones and a radius round them, then its first bone and how many; then the bones from vec4 129, six each: the parent's place, its
// own, and the four rows of the matrix that takes a point on the bone from the step drawn to the moment shown
@group(0) @binding(4) var<storage, read> bones: array<vec4<f32>>;
// v0.10.9: the step before: its depth (one value per game pixel) and its picture as shown. A place nothing of this picture lands on
// (what was behind something that moved aside) takes what the step before saw there, moved to the moment the same way, when it
// saw the background there; only then is it stretched from beside it. Work: keys (n), colours (n), the result (n), the step
// before's keys (n) and colours (n).
@group(0) @binding(5) var<storage, read> prev_depth: array<u32>;
@group(0) @binding(6) var<storage, read> prev_pic: array<u32>;

// v0.10.8: the things that moved (cars, debris, doors): from vec4 12417, six each: the box's corners in the world (as drawn), then
// the four rows of the matrix that takes a point of it back to where it was a step before. bones[0].z: how many.
const kObjects = 12417u;
fn object_at(p: vec3<f32>) -> i32 {
    let n = min(u32(bones[0].z), 128u);
    var found = -1;
    var smallest = 1e30;
    for (var o = 0u; o < n; o = o + 1u) {
        let lo = bones[kObjects + o * 6u].xyz - vec3<f32>(0.05);
        let hi = bones[kObjects + o * 6u + 1u].xyz + vec3<f32>(0.05);
        if (all(p >= lo) && all(p <= hi)) {
            let size = hi - lo;
            let volume = size.x * size.y * size.z;
            if (volume < smallest) {
                smallest = volume;
                found = i32(o);
            }
        }
    }
    return found;
}

// the bone a world point is on (the nearest segment within 35 cm, of a character whose sphere holds it), -1 if none
fn bone_at(p: vec3<f32>) -> i32 {
    let chars = min(u32(bones[0].x), 64u);
    var best = 0.35;
    var found = -1;
    for (var c = 0u; c < chars; c = c + 1u) {
        let sphere = bones[1u + c * 2u];
        if (distance(p, sphere.xyz) > sphere.w) {
            continue;
        }
        let range = bones[2u + c * 2u];
        let first = u32(range.x);
        let count = u32(range.y);
        for (var b = first; b < first + count; b = b + 1u) {
            let at = 129u + b * 6u;
            let a = bones[at].xyz;
            let ab = bones[at + 1u].xyz - a;
            let t = clamp(dot(p - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
            let d = length(p - (a + ab * t));
            if (d < best) {
                best = d;
                found = i32(b);
            }
        }
    }
    return found;
}

// v0.10.9: is this sample of a HUD box the HUD's? The box is the HUD's draw's rectangle, and most of it is the scene seen
// round an icon or a letter: kept whole, it stood still while the scene moved (a dark or light rectangle). The 3D picture's
// colours were taken with the depth, before the HUD (and before the game's colour filter, the AO, the wet look). The final picture
// differs from them by the filter everywhere; a HUD pixel differs in another way. So: the change at this pixel against the change at
// the scene just left and just right of the box on the same row; like either of them, it is the scene.
fn rgb(c: u32) -> vec3<i32> {
    return vec3<i32>(i32(c & 255u), i32((c >> 8u) & 255u), i32((c >> 16u) & 255u));
}
fn hud_box(gx: f32, gy: f32) -> i32 {
    let n = min(params.count.x, 32u);
    for (var i = 0u; i < n; i = i + 1u) {
        let b = params.boxes[i];
        if (gx >= b.x - 2.0 && gx < b.z + 2.0 && gy >= b.y - 2.0 && gy < b.w + 2.0) {
            return i32(i);
        }
    }
    return -1;
}
fn scene_change(sx: i32, sy: u32) -> vec3<i32> {
    let s = i32(params.size.z);
    let gw = i32(params.count.y);
    let gx = clamp(sx / s, 0, gw - 1);
    let gy = i32(sy) / s;
    let fin = picture[params.size.w + sy * params.size.x + u32(sx)];
    let shot = depth[params.count.w + u32(gy * gw + gx)];
    return rgb(fin) - rgb(shot);
}
fn hud_core(x: u32, y: u32, i: i32) -> bool {
    let here = scene_change(i32(x), y);
    let b = params.boxes[u32(i)];
    let s = f32(params.size.z);
    for (var k = 0; k < 2; k = k + 1) {
        let rx = i32(select(b.z + 5.0, b.x - 5.0, k == 0) * s);
        if (rx < 0 || rx >= i32(params.size.x)) {
            continue;
        }
        let d = abs(here - scene_change(rx, y));
        if (max(d.x, max(d.y, d.z)) <= 20) {
            return false;
        }
    }
    return true;   // unlike both sides (or no side in the picture): the HUD's
}

// 2: the HUD's (stays), 1: right beside it (its soft edge, a see-through backing: neither kept nor moved, filled from the scene
// round it, so no copy of the HUD is dragged along), 0: the scene
fn hud_class(x: u32, y: u32, gx: f32, gy: f32) -> u32 {
    let i = hud_box(gx, gy);
    if (i < 0) {
        return 0u;
    }
    if (params.count.w == 0u) {
        return 2u;
    }
    if (hud_core(x, y, i)) {
        return 2u;
    }
    let s = i32(params.size.z);
    for (var dy = -2; dy <= 2; dy = dy + 1) {
        for (var dx = -2; dx <= 2; dx = dx + 1) {
            let nx = i32(x) + dx * s;
            let ny = i32(y) + dy * s;
            if ((dx == 0 && dy == 0) || nx < 0 || ny < 0 || nx >= i32(params.size.x) || ny >= i32(params.size.y)) {
                continue;
            }
            if (hud_core(u32(nx), u32(ny), i)) {
                return 1u;
            }
        }
    }
    return 0u;
}

// The depth at a game pixel, with thin near things left out: the rain's streaks write their depth one or two pixels wide; a pixel
// whose neighbours two to the left and two to the right are both much farther is taken as what is behind it
fn zat(x: i32, y: i32) -> u32 {
    let gw = i32(params.count.y);
    let gh = i32(params.off.w);
    let cx = clamp(x, 0, gw - 1);
    let cy = clamp(y, 0, gh - 1);
    let z = depth[u32(cy * gw + cx)];
    let zl = depth[u32(cy * gw + clamp(cx - 2, 0, gw - 1))];
    let zr = depth[u32(cy * gw + clamp(cx + 2, 0, gw - 1))];
    let margin = max(z / 4u, 256u);
    if (zl + margin < z && zr + margin < z) {
        return max(zl, zr);
    }
    return z;
}

struct Landing {
    ok: bool,
    bone: i32,    // the bone it moved with, -1 none (the debug view)
    object: i32,  // the thing it moved with, -1 none (the debug view)
    x: i32,       // the top left of the 2 x 2 samples it covers
    y: i32,
    key: u32,
}

// where the sample (x, y) lands, and its key (bigger nearer; the HUD the biggest)
fn land(x: u32, y: u32) -> Landing {
    var r: Landing;
    r.ok = false;
    r.bone = -1;
    r.object = -1;
    let w = params.size.x;
    let h = params.size.y;
    let s = f32(params.size.z);
    let gx = (f32(x) + 0.5) / s;
    let gy = (f32(y) + 0.5) / s;
    let hud = hud_class(x, y, gx, gy);
    if (hud == 1u) {
        return r;
    }
    if (hud == 2u) {
        r.ok = true;
        r.x = i32(x);
        r.y = i32(y);
        r.key = 0xFFFFFFFFu;
        return r;
    }
    let ix = i32(gx);
    let iy = i32(gy);
    let z = zat(ix, iy);
    // a sample of the background right beside something nearer carries some of its colour (its edge is blended, blurred, has a
    // glow): it does not land, the gap it leaves is filled from the background further out (no halo of the near thing)
    let margin = max(z / 4u, 256u);
    for (var k = 0u; k < 4u; k = k + 1u) {
        let dx = select(select(0, 2, k == 1u), -2, k == 0u);
        let dy = select(select(0, 2, k == 3u), -2, k == 2u);
        if (zat(ix + dx, iy + dy) > z + margin) {
            return r;
        }
    }
    // The hero's hair and other see-through parts write no depth: their pixels have the depth of what is behind and would move
    // like the background (a copy of the hair left behind). A pixel on one of the hero's limbs on the screen whose depth is farther
    // than the limb takes the limb's depth: it moves with the hero.
    var zf = f32(z);
    let limbs_on_screen = min(params.count.z, 12u);
    for (var i = 0u; i < limbs_on_screen; i = i + 1u) {
        let c = params.caps[i];
        let a = c.xy;
        let ab = c.zw - a;
        let t = clamp(dot(vec2<f32>(gx, gy) - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
        let d = length(vec2<f32>(gx, gy) - (a + ab * t));
        let zc = mix(params.caps_z[i].y, params.caps_z[i].z, t);
        // only the head's (the hair): elsewhere the hero writes its depth, and the background beside a limb is not the limb
        if (params.caps_z[i].w == 2.0 && d < params.caps_z[i].x * 1.3 && zf < zc * 0.8) {   // (v0.10.9: 1.3, was 1.1: long hair)
            zf = zc;
        }
    }
    let px = gx + params.off.x;
    let py = gy + params.off.y;
    let hw = px * params.inv[0] + py * params.inv[1] + zf * params.inv[2] + params.inv[3];
    var q = vec4<f32>(0.0);
    if (abs(hw.w) < 1e-6 * max(length(hw.xyz), 1e-30)) {
        // v0.10.8: as far as can be (a depth of 0: the sky, a cleared far plane): a direction, turned with the camera only
        q = hw.x * params.mf[0] + hw.y * params.mf[1] + hw.z * params.mf[2] + hw.w * params.mf[3];
    } else {
    var p = hw.xyz / hw.w;
    // v0.10.6: on a character: moved with its bone, turn and all, to the moment shown
    if (u32(bones[0].y) > 0u) {
        let b = bone_at(p);
        r.bone = b;
        if (b >= 0) {
            let at = 129u + u32(b) * 6u;
            p = p.x * bones[at + 2u].xyz + p.y * bones[at + 3u].xyz + p.z * bones[at + 4u].xyz + bones[at + 5u].xyz;
        }
    }
    // without the bones (a game that does not send them): the hero moves with the limb it is on
    let limbs = select(min(params.count.z, 12u), 0u, u32(bones[0].y) > 0u);
    var best = 1e30;
    var moved = vec3<f32>(0.0);
    for (var i = 0u; i < limbs; i = i + 1u) {
        let a = params.limb_a[i].xyz;
        let ab = params.limb_b[i].xyz - a;
        let t = clamp(dot(p - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
        let d = length(p - (a + ab * t));
        if (d < params.limb_a[i].w * 1.6 && d < best) {
            best = d;
            moved = mix(params.move_a[i].xyz, params.move_b[i].xyz, t);
        }
    }
    p = p + moved * params.motion.x;
    // v0.10.8: not on a character: on a thing that moved, back along its move to the moment shown
    if (r.bone < 0 && u32(bones[0].z) > 0u) {
        let o = object_at(p);
        r.object = o;
        if (o >= 0) {
            let at = kObjects + u32(o) * 6u;
            let back = p.x * bones[at + 2u].xyz + p.y * bones[at + 3u].xyz + p.z * bones[at + 4u].xyz + bones[at + 5u].xyz;
            p = p + (back - p) * (-params.motion.x);
        }
    }
    q = p.x * params.mf[0] + p.y * params.mf[1] + p.z * params.mf[2] + params.mf[3];
    }
    if (!(q.w > 1e-6)) {
        return r;
    }
    let nx = (q.x / q.w - params.off.x) * s;
    let ny = (q.y / q.w - params.off.y) * s;
    if (!(nx >= -1.0 && ny >= -1.0 && nx < f32(w) && ny < f32(h))) {
        return r;
    }
    r.ok = true;
    r.x = i32(floor(nx - 0.5));
    r.y = i32(floor(ny - 0.5));
    r.key = (u32(zf) >> 8u) + 1u;
    return r;
}

@compute @workgroup_size(64)
fn clear(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    let n = params.size.x * params.size.y;
    if (i >= n) {
        return;
    }
    atomicStore(&work[i], 0u);
    atomicStore(&work[3u * n + i], 0u);
}

// each sample covers 2 x 2 places where it lands, so a picture stretched by the move has no cracks; the nearest wins each place
@compute @workgroup_size(8, 8)
fn splat(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (gid.x >= params.size.x || gid.y >= params.size.y) {
        return;
    }
    let l = land(gid.x, gid.y);
    if (!l.ok) {
        return;
    }
    let w = i32(params.size.x);
    let h = i32(params.size.y);
    let size = select(2, 1, l.key == 0xFFFFFFFFu);
    for (var dy = 0; dy < size; dy = dy + 1) {
        for (var dx = 0; dx < size; dx = dx + 1) {
            let x = l.x + dx;
            let y = l.y + dy;
            if (x >= 0 && y >= 0 && x < w && y < h) {
                atomicMax(&work[u32(y * w + x)], l.key);
            }
        }
    }
}

@compute @workgroup_size(8, 8)
fn resolve(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (gid.x >= params.size.x || gid.y >= params.size.y) {
        return;
    }
    let l = land(gid.x, gid.y);
    if (!l.ok) {
        return;
    }
    let w = i32(params.size.x);
    let h = i32(params.size.y);
    let n = params.size.x * params.size.y;
    var colour = picture[params.size.w + gid.y * params.size.x + gid.x];
    if (params.motion.y > 0.5) {   // debug: the depth instead of the colour (bright near)
        let g = min(l.key * 2u, 255u);
        colour = g | (g << 8u) | (g << 16u);
    }
    if (params.motion.y < -0.5 && l.key == 0xFFFFFFFFu) {   // debug (v0.10.9): the HUD's pixels kept where they are, green
        let c = rgb(colour);
        let m = vec3<u32>(u32(c.x) / 4u, (u32(c.y) + 255u * 3u) / 4u, u32(c.z) / 4u);
        colour = m.x | (m.y << 8u) | (m.z << 16u);
    }
    let tinted = select(l.bone, l.object + 4096, l.object >= 0);
    if ((params.motion.w > 0.5 && l.bone >= 0) || (params.motion.w < -0.5 && l.object >= 0)) {   // debug: a colour per bone or per thing
        let hsh = u32(tinted) * 2654435761u;
        let tint = vec3<u32>((hsh >> 8u) & 255u, (hsh >> 16u) & 255u, (hsh >> 24u) & 255u);
        let c = vec3<u32>(colour & 255u, (colour >> 8u) & 255u, (colour >> 16u) & 255u);
        let m = (c + tint * 3u) / 4u;
        colour = m.x | (m.y << 8u) | (m.z << 16u);
    }
    let size = select(2, 1, l.key == 0xFFFFFFFFu);
    for (var dy = 0; dy < size; dy = dy + 1) {
        for (var dx = 0; dx < size; dx = dx + 1) {
            let x = l.x + dx;
            let y = l.y + dy;
            if (x >= 0 && y >= 0 && x < w && y < h) {
                let at = u32(y * w + x);
                if (atomicLoad(&work[at]) == l.key) {
                    atomicStore(&work[n + at], colour);
                }
            }
        }
    }
}

// v0.10.9: where a sample of the step before's picture lands at the moment shown: only the still background (nothing on a
// character, a thing that moved, or the HUD), with the step before's own matrix
fn zat_prev(x: i32, y: i32) -> u32 {
    let gw = i32(params.count.y);
    let gh = i32(params.off.w);
    let cx = clamp(x, 0, gw - 1);
    let cy = clamp(y, 0, gh - 1);
    let z = prev_depth[u32(cy * gw + cx)];
    let zl = prev_depth[u32(cy * gw + clamp(cx - 2, 0, gw - 1))];
    let zr = prev_depth[u32(cy * gw + clamp(cx + 2, 0, gw - 1))];
    let margin = max(z / 4u, 256u);
    if (zl + margin < z && zr + margin < z) {
        return max(zl, zr);
    }
    return z;
}
fn land_prev(x: u32, y: u32) -> Landing {
    var r: Landing;
    r.ok = false;
    r.bone = -1;
    r.object = -1;
    if (params.before.x < 0.5) {
        return r;
    }
    let w = params.size.x;
    let h = params.size.y;
    let s = f32(params.size.z);
    let gx = (f32(x) + 0.5) / s;
    let gy = (f32(y) + 0.5) / s;
    if (hud_box(gx, gy) >= 0) {
        return r;
    }
    let ix = i32(gx);
    let iy = i32(gy);
    let z = zat_prev(ix, iy);
    let margin = max(z / 4u, 256u);
    for (var k = 0u; k < 4u; k = k + 1u) {
        let dx = select(select(0, 2, k == 1u), -2, k == 0u);
        let dy = select(select(0, 2, k == 3u), -2, k == 2u);
        if (zat_prev(ix + dx, iy + dy) > z + margin) {
            return r;
        }
    }
    // the hero's hair writes no depth: in the step before's picture it would come back as the wall behind it (a faint copy of the
    // hair in the gap). Nothing round the hero's head as it was in that picture is used.
    let limbs_on_screen = min(params.count.z, 12u);
    for (var i = 0u; i < limbs_on_screen; i = i + 1u) {
        if (params.caps_z[i].w != 2.0) {
            continue;
        }
        let qa = params.limb_a[i].x * params.prev_m[0] + params.limb_a[i].y * params.prev_m[1] + params.limb_a[i].z * params.prev_m[2] + params.prev_m[3];
        let qb = params.limb_b[i].x * params.prev_m[0] + params.limb_b[i].y * params.prev_m[1] + params.limb_b[i].z * params.prev_m[2] + params.prev_m[3];
        if (qa.w > 1e-6 && qb.w > 1e-6) {
            let a = qa.xy / qa.w - params.before.yz;
            let ab = qb.xy / qb.w - params.before.yz - a;
            let t = clamp(dot(vec2<f32>(gx, gy) - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
            if (length(vec2<f32>(gx, gy) - (a + ab * t)) < params.caps_z[i].x * 1.4) {
                return r;
            }
        }
    }
    let px = gx + params.before.y;
    let py = gy + params.before.z;
    let hw = px * params.prev_inv[0] + py * params.prev_inv[1] + f32(z) * params.prev_inv[2] + params.prev_inv[3];
    var q = vec4<f32>(0.0);
    if (abs(hw.w) < 1e-6 * max(length(hw.xyz), 1e-30)) {
        q = hw.x * params.mf[0] + hw.y * params.mf[1] + hw.z * params.mf[2] + hw.w * params.mf[3];
    } else {
        let p = hw.xyz / hw.w;
        if (u32(bones[0].y) > 0u && bone_at(p) >= 0) {
            return r;
        }
        if (u32(bones[0].z) > 0u && object_at(p) >= 0) {
            return r;
        }
        let limbs = select(min(params.count.z, 12u), 0u, u32(bones[0].y) > 0u);
        for (var i = 0u; i < limbs; i = i + 1u) {
            let a = params.limb_a[i].xyz;
            let ab = params.limb_b[i].xyz - a;
            let t = clamp(dot(p - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
            if (length(p - (a + ab * t)) < params.limb_a[i].w * 2.0) {
                return r;
            }
        }
        q = p.x * params.mf[0] + p.y * params.mf[1] + p.z * params.mf[2] + params.mf[3];
    }
    if (!(q.w > 1e-6)) {
        return r;
    }
    let nx = (q.x / q.w - params.off.x) * s;
    let ny = (q.y / q.w - params.off.y) * s;
    if (!(nx >= -1.0 && ny >= -1.0 && nx < f32(w) && ny < f32(h))) {
        return r;
    }
    r.ok = true;
    r.x = i32(floor(nx - 0.5));
    r.y = i32(floor(ny - 0.5));
    r.key = (z >> 8u) + 1u;
    return r;
}

@compute @workgroup_size(8, 8)
fn splat_prev(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (gid.x >= params.size.x || gid.y >= params.size.y) {
        return;
    }
    let l = land_prev(gid.x, gid.y);
    if (!l.ok) {
        return;
    }
    let w = i32(params.size.x);
    let h = i32(params.size.y);
    let n = params.size.x * params.size.y;
    for (var dy = 0; dy < 2; dy = dy + 1) {
        for (var dx = 0; dx < 2; dx = dx + 1) {
            let x = l.x + dx;
            let y = l.y + dy;
            if (x >= 0 && y >= 0 && x < w && y < h) {
                atomicMax(&work[3u * n + u32(y * w + x)], l.key);
            }
        }
    }
}

@compute @workgroup_size(8, 8)
fn resolve_prev(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (gid.x >= params.size.x || gid.y >= params.size.y) {
        return;
    }
    let l = land_prev(gid.x, gid.y);
    if (!l.ok) {
        return;
    }
    let w = i32(params.size.x);
    let h = i32(params.size.y);
    let n = params.size.x * params.size.y;
    let colour = prev_pic[gid.y * params.size.x + gid.x];
    for (var dy = 0; dy < 2; dy = dy + 1) {
        for (var dx = 0; dx < 2; dx = dx + 1) {
            let x = l.x + dx;
            let y = l.y + dy;
            if (x >= 0 && y >= 0 && x < w && y < h) {
                let at = u32(y * w + x);
                if (atomicLoad(&work[3u * n + at]) == l.key) {
                    atomicStore(&work[4u * n + at], colour);
                }
            }
        }
    }
}

// A place nobody landed on: what was behind something that moved aside. The nearest landed place to the left and to the right (up
// to 48 game pixels away; above and below when neither has one), and of those the farthest from the camera: the background,
// stretched over the gap.
@compute @workgroup_size(8, 8)
fn fill(@builtin(global_invocation_id) gid: vec3<u32>) {
    let w = params.size.x;
    let h = params.size.y;
    if (gid.x >= w || gid.y >= h) {
        return;
    }
    let n = w * h;
    let i = gid.y * w + gid.x;
    var colour = 0u;
    if (atomicLoad(&work[i]) != 0u) {
        colour = atomicLoad(&work[n + i]);
    } else if (params.before.x > 0.5 && atomicLoad(&work[3u * n + i]) != 0u) {
        // v0.10.9: what the step before saw here (the background, still); cyan in the gaps view
        colour = atomicLoad(&work[4u * n + i]);
        if (params.motion.z > 0.5) {
            colour = 0x00FFFF00u;
        }
    } else {
        let reach = i32(params.size.z * 48u);
        var best = 0xFFFFFFFFu;
        var found = false;
        let dirs = array<vec2<i32>, 4>(vec2<i32>(-1, 0), vec2<i32>(1, 0), vec2<i32>(0, -1), vec2<i32>(0, 1));
        // left and right first (the camera mostly turns about the up axis: what opens is beside things), up and down only when
        // neither side has anything
        for (var d = 0u; d < 4u; d = d + 1u) {
            if (d == 2u && found) {
                break;
            }
            for (var step = 1; step <= reach; step = step + 1) {
                let x = i32(gid.x) + dirs[d].x * step;
                let y = i32(gid.y) + dirs[d].y * step;
                if (x < 0 || y < 0 || x >= i32(w) || y >= i32(h)) {
                    break;
                }
                let j = u32(y) * w + u32(x);
                let k = atomicLoad(&work[j]);
                if (k != 0u) {
                    // further in than the first landed place: its edge may still carry the near thing's colour (blended edges, the
                    // game's motion blur trailing behind a moving character)
                    let x2 = clamp(x + dirs[d].x * i32(params.size.z) * 6, 0, i32(w) - 1);
                    let y2 = clamp(y + dirs[d].y * i32(params.size.z) * 6, 0, i32(h) - 1);
                    let j2 = u32(y2) * w + u32(x2);
                    let k2 = atomicLoad(&work[j2]);
                    // (v0.10.9: only on the same surface, about as far: past the edge of a wall it would take the sky behind it, a
                    // light block beside the hero's head as the camera turns)
                    let same = k2 != 0u && k2 != 0xFFFFFFFFu && k2 <= k && k2 + (k >> 3u) >= k;
                    let use_j = select(j, j2, same);
                    let use_k = select(k, k2, same);
                    if (use_k != 0xFFFFFFFFu && use_k < best) {
                        best = use_k;
                        colour = atomicLoad(&work[n + use_j]);
                        found = true;
                    }
                    break;
                }
            }
        }
        if (!found) {
            colour = picture[params.size.w + i];
        }
        if (params.motion.z > 0.5) {   // debug: the holes plainly (magenta)
            colour = 0x00FF00FFu;
        }
    }
    atomicStore(&work[2u * n + i], colour);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// v0.10.73: temporal anti-aliasing (gpu.cpp taa). The same moves with the moment being the step before (params.mf is its camera, the bones'
// matrices take a point back a whole step, motion.x is -1): where each pixel was in the picture before. Here `prev_pic` is what was kept: two words
// a pixel (red | green << 16, then blue | age << 16 | thin << 24), and `work` the same for this step, then the picture to show.
// params.motion.y z: how far this picture's 3D was drawn aside (game pixels), .w: the most pictures mixed; before.x: the debug view, .w: something is kept

struct Was { ok: bool, at: vec2<f32>, z: f32 }

// where what stands at game pixel g (of the scene, not of the picture drawn aside), as deep as zi, was a step before
// the hero's hair and other see-through parts write no depth: the head's there, if this is beside or on it (see land). A way to try, not the way:
// most of what is round a head is the background
fn hair_at(g: vec2<f32>, zi: f32) -> f32 {
    var zf = zi;
    let limbs_on_screen = min(params.count.z, 12u);
    for (var i = 0u; i < limbs_on_screen; i = i + 1u) {
        if (params.caps_z[i].w != 2.0) { continue; }
        let c = params.caps[i];
        let ab = c.zw - c.xy;
        let t = clamp(dot(g - c.xy, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
        let zc = mix(params.caps_z[i].y, params.caps_z[i].z, t);
        if (length(g - (c.xy + ab * t)) < params.caps_z[i].x * 1.3 && zf < zc * 0.8) { zf = zc; }
    }
    return zf;
}
fn was_at(g: vec2<f32>, zi: f32) -> Was {
    var r: Was;
    r.ok = false;
    let zf = zi;
    let hw = (g.x + params.off.x) * params.inv[0] + (g.y + params.off.y) * params.inv[1] + zf * params.inv[2] + params.inv[3];
    // (prev_m: here the matrix from this picture's screen to the last one's; what moved adds its own way, a small number, in the world)
    var q = (g.x + params.off.x) * params.prev_m[0] + (g.y + params.off.y) * params.prev_m[1] + zf * params.prev_m[2] + params.prev_m[3];
    if (abs(hw.w) >= 1e-6 * max(length(hw.xyz), 1e-30)) {
        let here = hw.xyz / hw.w;
        var p = here;
        var on_bone = false;
        if (u32(bones[0].y) > 0u) {
            let b = bone_at(p);
            if (b >= 0) {
                let at = 129u + u32(b) * 6u;
                p = p.x * bones[at + 2u].xyz + p.y * bones[at + 3u].xyz + p.z * bones[at + 4u].xyz + bones[at + 5u].xyz;
                on_bone = true;
            }
        }
        if (!on_bone && u32(bones[0].z) > 0u) {
            let o = object_at(p);
            if (o >= 0) {
                let at = kObjects + u32(o) * 6u;
                p = p.x * bones[at + 2u].xyz + p.y * bones[at + 3u].xyz + p.z * bones[at + 4u].xyz + bones[at + 5u].xyz;
            }
        }
        let way = p - here;
        if (dot(way, way) > 1e-9) { q = q + hw.w * (way.x * params.mf[0] + way.y * params.mf[1] + way.z * params.mf[2]); }
    }
    if (!(q.w > 1e-6)) { return r; }
    r.at = q.xy / q.w - params.off.xy;
    r.z = q.z / q.w;
    r.ok = r.at.x > 0.0 && r.at.y > 0.0 && r.at.x < params.off.z && r.at.y < params.off.w;
    return r;
}
fn seen_before(at: vec2<f32>, z: f32) -> bool {   // was something about as deep there? (else it was hidden: nothing of it is kept)
    let gw = i32(params.count.y);
    let gh = i32(params.off.w);
    let give = max(z * 0.10, 512.0);
    for (var dy = -1; dy <= 1; dy = dy + 1) {
        for (var dx = -1; dx <= 1; dx = dx + 1) {
            let d = f32(prev_depth[u32(clamp(i32(at.y) + dy, 0, gh - 1) * gw + clamp(i32(at.x) + dx, 0, gw - 1))]);
            if (abs(d - z) < give) { return true; }
        }
    }
    return false;
}
fn now_at(x: i32, y: i32) -> vec3<f32> {
    let c = picture[params.size.w + u32(clamp(y, 0, i32(params.size.y) - 1)) * params.size.x + u32(clamp(x, 0, i32(params.size.x) - 1))];
    return vec3<f32>(f32(c & 255u), f32((c >> 8u) & 255u), f32((c >> 16u) & 255u)) / 255.0;
}
fn kept_at(x: i32, y: i32) -> vec3<f32> {
    let i = 2u * (u32(clamp(y, 0, i32(params.size.y) - 1)) * params.size.x + u32(clamp(x, 0, i32(params.size.x) - 1)));
    let a = prev_pic[i];
    return vec3<f32>(f32(a & 65535u), f32(a >> 16u), f32(prev_pic[i + 1u] & 65535u)) / 65535.0;
}
fn kept_mark(x: i32, y: i32) -> u32 {
    return prev_pic[2u * (u32(clamp(y, 0, i32(params.size.y) - 1)) * params.size.x + u32(clamp(x, 0, i32(params.size.x) - 1))) + 1u] >> 16u;
}
fn cubic(f: f32) -> vec4<f32> {   // Catmull-Rom: read between pixels without the blur of a plain mean
    return vec4<f32>(((-0.5 * f + 1.0) * f - 0.5) * f, (1.5 * f - 2.5) * f * f + 1.0, ((-1.5 * f + 2.0) * f + 0.5) * f, (0.5 * f - 0.5) * f * f);
}
fn kept_between(p: vec2<f32>) -> vec3<f32> {
    let q = p - 0.5;
    let b = floor(q);
    let f = q - b;
    if (max(abs(f.x - round(f.x)), abs(f.y - round(f.y))) < 0.002) { return kept_at(i32(round(q.x)), i32(round(q.y))); }
    let wx = cubic(f.x);
    let wy = cubic(f.y);
    var sum = vec3<f32>(0.0);
    for (var j = 0; j < 4; j = j + 1) {
        for (var i = 0; i < 4; i = i + 1) { sum = sum + kept_at(i32(b.x) + i - 1, i32(b.y) + j - 1) * (wx[i] * wy[j]); }
    }
    return clamp(sum, vec3<f32>(0.0), vec3<f32>(1.0));
}
fn to_ycc(c: vec3<f32>) -> vec3<f32> { return vec3<f32>(dot(c, vec3<f32>(0.25, 0.5, 0.25)), (c.r - c.b) * 0.5, c.g * 0.5 - (c.r + c.b) * 0.25); }
fn from_ycc(c: vec3<f32>) -> vec3<f32> { let t = c.x - c.z; return vec3<f32>(t + c.y, c.x + c.z, t - c.y); }
fn luma3(c: vec3<f32>) -> f32 { return dot(c, vec3<f32>(0.299, 0.587, 0.114)); }

fn taa_store(i: u32, raw: u32, c: vec3<f32>, shown: vec3<f32>, age: u32, thin: u32) {
    let n = params.size.x * params.size.y;
    let w = vec3<u32>(round(clamp(c, vec3<f32>(0.0), vec3<f32>(1.0)) * 65535.0));
    atomicStore(&work[2u * i], w.x | (w.y << 16u));
    atomicStore(&work[2u * i + 1u], w.z | (min(age, 255u) << 16u) | (min(thin, 255u) << 24u));
    var o = shown;
    if (params.before.x == 3.0) { o = vec3<f32>(f32(raw & 255u), f32((raw >> 8u) & 255u), f32((raw >> 16u) & 255u)) / 255.0; }
    if (params.before.x == 1.0) { o = vec3<f32>(1.0 - f32(age) / params.motion.w, f32(age) / params.motion.w, f32(thin) / 255.0); }
    let b = vec3<u32>(round(clamp(o, vec3<f32>(0.0), vec3<f32>(1.0)) * 255.0));
    atomicStore(&work[2u * n + i], (raw & 0xFF000000u) | b.x | (b.y << 8u) | (b.z << 16u));
}

// is this the game's 2D (a letter, the compass)? By the pictures just before and after it was drawn when they are there (before.y: where), a game pixel more
// all round; else as frame generation tells it
fn flat_at(x: u32, y: u32, g: vec2<f32>) -> bool {
    if (params.before.y < 1.0) { return hud_class(x, y, g.x, g.y) != 0u; }
    if (hud_box(g.x, g.y) < 0) { return false; }
    let gw = i32(params.count.y);
    let gh = i32(params.off.w);
    let at = u32(params.before.y);
    for (var dy = -1; dy <= 1; dy = dy + 1) {
        for (var dx = -1; dx <= 1; dx = dx + 1) {
            let i = at + u32(clamp(i32(g.y) + dy, 0, gh - 1) * gw + clamp(i32(g.x) + dx, 0, gw - 1));
            let d = abs(rgb(depth[i]) - rgb(depth[i + u32(gw * gh)]));
            if (max(d.x, max(d.y, d.z)) > 7) { return true; }
        }
    }
    return false;
}

@compute @workgroup_size(8, 8)
fn taa(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (gid.x >= params.size.x || gid.y >= params.size.y) { return; }
    let x = i32(gid.x);
    let y = i32(gid.y);
    let s = f32(params.size.z);
    let i = gid.y * params.size.x + gid.x;
    let raw = picture[params.size.w + i];
    let c = now_at(x, y);
    let here = vec2<f32>(f32(x) + 0.5, f32(y) + 0.5) / s;
    if (params.before.w < 0.5 || flat_at(gid.x, gid.y, here)) {   // nothing kept (a cut, a new place), or the HUD: as it is
        taa_store(i, raw, c, c, 1u, 0u);
        return;
    }
    let scene = here - params.motion.yz;
    // the moves to try: of what the depth says is here, and of the nearest thing beside it (an edge, whose depth is known by the game pixel only)
    let gx = i32(here.x);
    let gy = i32(here.y);
    let z = zat(gx, gy);
    var zn = z;
    for (var k = 0; k < 4; k = k + 1) {
        zn = max(zn, zat(gx + select(1, -1, (k & 1) == 0), gy + select(1, -1, k < 2)));
    }
    // what is round it now
    var mean = vec3<f32>(0.0);
    var sq = vec3<f32>(0.0);
    for (var dy = -1; dy <= 1; dy = dy + 1) {
        for (var dx = -1; dx <= 1; dx = dx + 1) {
            let v = to_ycc(now_at(x + dx, y + dy));
            mean = mean + v;
            sq = sq + v * v;
        }
    }
    mean = mean / 9.0;
    let dev = sqrt(max(sq / 9.0 - mean * mean, vec3<f32>(0.0)));
    var found = false;
    var off_by = 1e9;
    var kept = vec3<f32>(0.0);
    var clipped = vec3<f32>(0.0);
    var speed = 0.0;
    var mark = 0u;
    var moved = vec2<f32>(0.0);
    let zh = hair_at(scene, f32(z));
    for (var t = 0; t < 3; t = t + 1) {
        var zt = f32(z);
        if (t == 1) {
            if (zn <= z + max(z / 16u, 256u)) { continue; }
            zt = f32(zn);
        }
        if (t == 2) {
            if (zh == f32(z)) { break; }
            zt = zh;
        }
        let w = was_at(scene, zt);
        if (!w.ok || !seen_before(w.at, w.z)) { continue; }
        var m = w.at - scene;
        if (max(abs(m.x), abs(m.y)) * s < 0.01) { m = vec2<f32>(0.0); }
        let p = (here + m) * s;
        let h = kept_between(p);
        let v = length(m) * s;
        // no further from what is round it now than its spread: what is not there any more goes. Still, the spread counts for more: a thin wire that
        // only some of the places inside a pixel meet is not lost
        let box = dev * mix(2.5, 1.15, smoothstep(0.02, 0.8, v)) + 0.003;
        let e = to_ycc(h) - mean;
        let r = abs(e) / box;
        let much = max(r.x, max(r.y, r.z));
        let to = from_ycc(mean + e / max(much, 1.0));
        let d = distance(to, h);
        if (d < off_by) {
            off_by = d;
            kept = h;
            clipped = to;
            speed = v;
            moved = m * s;
            mark = kept_mark(i32(floor(p.x)), i32(floor(p.y)));
            found = true;
        }
    }
    if (!found) {
        taa_store(i, raw, c, c, 1u, 0u);
        return;
    }
    // Rain: a streak is in one picture only, and as one of sixteen it would be gone. Something thin (lighter or darker than both its sides), not in what
    // was kept, and with nothing thin here lately: taken as it is. A wire or a railing comes back at its place step after step, and is known by that
    let l = luma3(c);
    let reach = i32(params.size.z) + 1;
    var thin = false;
    let ways = array<vec2<i32>, 4>(vec2<i32>(1, 0), vec2<i32>(0, 1), vec2<i32>(1, 1), vec2<i32>(1, -1));
    for (var k = 0; k < 4; k = k + 1) {
        let a = l - luma3(now_at(x + ways[k].x * reach, y + ways[k].y * reach));
        let b = l - luma3(now_at(x - ways[k].x * reach, y - ways[k].y * reach));
        if (min(a, b) > 0.03 || max(a, b) < -0.03) { thin = true; }
    }
    let age = min(mark & 255u, u32(params.motion.w));
    var known = mark >> 8u;
    let news = thin && known < 40u && abs(l - luma3(kept)) > 0.025;
    if (thin) { known = min(known + 104u, 255u); } else { known = max(known, 2u) - 2u; }   // (some thirty pictures)
    var share = max(1.0 / f32(age + 1u), 1.0 / mix(params.motion.w, min(params.motion.w, 8.0), smoothstep(1.0, 12.0, speed)));
    if (news) { share = max(share, 0.85); }
    let out = mix(clipped, c, share);
    if (params.before.x == 2.0) {
        taa_store(i, raw, out, clamp(vec3<f32>(0.5 + moved.x * 0.05, 0.5 + moved.y * 0.05, 0.5), vec3<f32>(0.0), vec3<f32>(1.0)), age, known);
        return;
    }
    // shown a little sharper than kept (what is read again and again between pixels softens), more so on the move; no further than what is round it
    let round_ = from_ycc(mean);
    let crisp = (out - round_) * mix(0.10, 0.38, smoothstep(0.05, 1.5, speed));
    let most = vec3<f32>(dev.x + 0.01);
    taa_store(i, raw, out, out + clamp(crisp, -most * 0.5, most * 0.5), select(age + 1u, 1u, news), known);
}
