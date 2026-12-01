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
