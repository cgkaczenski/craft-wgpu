// Depth of field (2026-11-25), a gather bokeh after Wojciech Sterna's
// "Practical Gather-based Bokeh Depth of Field" (GPU Zen), written for the
// game, far field only: the camera focuses on what the crosshair points
// at, never past dof.planes.w blocks (32), and what is well beyond the
// focus softens, so the far turf and the horizon stay soft however far the
// player looks. Nothing nearer than the focus blurs (the near field was
// taken out at the user's asking), and anything nearer than dof.shape.z
// (1.5 blocks: the hand, the held item) is left alone.
//
// On the HDR color after the TAA (wgpuWorld's recordDof), so it blurs the
// TAA's steady picture. Run before the TAA, the blur still moved a little
// with the jitter, and the TAA could not average that inside the blur (its
// history is held to the colours round each pixel, all alike there): far
// pixels pulsed with the jitter's eight frames (the user's snapshots of
// 2026-11-25 04:07-04:08). The depth here is still the jittered frame's,
// so each pixel is judged by the TAA's smoothed nearest depth (judgedCircle).
//
//   fs_focus      1x1: the focus distance, eased toward the depth at the
//                 crosshair (a few reads round it) over about a quarter of
//                 a second, in log distance, so a pull from 2 to 32 blocks
//                 takes as long as one back.
//   fs_prepare    half size: the colour times its far circle of confusion,
//                 the CoC in alpha, each the 2x2's mean.
//   fs_gather     half size: a 48-tap disc (three rings) as wide as the
//                 texel's own CoC, each tap weighted by its own CoC, so an
//                 in-focus thing never bleeds into the blur around it.
//   fs_fill       half size: a 3x3 tent over the blurred texels, filling
//                 the gaps between the taps.
//   fs_composite  full size, blended onto the HDR color, whole where the
//                 blur is 3 pixels wide or more (by the larger of the pixel's
//                 own CoC and the half-size CoC round it; never onto an
//                 in-focus pixel), the blur read bilinear from the four
//                 nearest half-size texels that are blurred.

struct DofUniforms {
    // x near plane, y far plane, z seconds since the last frame, w the
    // farthest focus, in blocks.
    planes: vec4f,
    // x the widest blur in half-size pixels (the gather's outer ring), y the
    // nearest focus, z nearer than this is never blurred, w 1 to snap the
    // focus (no easing: the first frame).
    shape: vec4f,
    // xy the half size, zw the full size, in pixels.
    size: vec4f,
    // x the far sharp range's end as a share of the focus (but at least
    // ramp.y blocks past the focus), z where it is fully blurred, as a
    // multiple of that end, w how long the focus takes (seconds, to about
    // 63%).
    ramp: vec4f,
    // x 1: the blur judged by the TAA's smoothed depth (smoothDepth), 0 by
    // the depth (no TAA: nothing jitters). yzw unused.
    judge: vec4f,
};
@group(0) @binding(0) var<uniform> dof: DofUniforms;
@group(0) @binding(1) var texA: texture_2d<f32>;
@group(0) @binding(2) var depth: texture_depth_2d;
@group(0) @binding(3) var focusTexture: texture_2d<f32>; // 1x1 r32float
@group(0) @binding(4) var linearSampler: sampler;         // linear, clamped
// The TAA's nearest depth round each pixel, smoothed over the jitter's
// frames, as a log of the distance (taa.wgsl's Resolved).
@group(0) @binding(5) var smoothDepth: texture_2d<f32>;

struct PostOutput {
    @builtin(position) position: vec4f,
    @location(0) uv: vec2f,
};

@vertex
fn vs_fullscreen(@builtin(vertex_index) index: u32) -> PostOutput {
    let x = f32((index << 1u) & 2u) * 2.0 - 1.0;
    let y = f32(index & 2u) * 2.0 - 1.0;
    var out: PostOutput;
    out.position = vec4f(x, y, 0.0, 1.0);
    out.uv = vec2f(0.5 + 0.5 * x, 0.5 - 0.5 * y);
    return out;
}

// The distance along the view of a depth (perspectiveRH_ZO's 0..1).
fn viewDistance(d: f32) -> f32 {
    let n = dof.planes.x;
    let f = dof.planes.y;
    return n * f / max(f - d * (f - n), 1e-6);
}

fn depthAt(pixel: vec2i) -> f32 {
    let top = vec2i(dof.size.zw) - 1;
    return textureLoad(depth, clamp(pixel, vec2i(0), top), 0);
}

fn focusNow() -> f32 {
    return textureLoad(focusTexture, vec2i(0), 0).r;
}

// The far circle of confusion, 0..1, of a depth for the focus.
fn farCircle(d: f32, focus: f32) -> f32 {
    if (d >= 1.0) { return 1.0; } // the sky
    return farCircleAt(viewDistance(d), focus);
}

// The same of a distance along the view.
fn farCircleAt(z: f32, focus: f32) -> f32 {
    if (z >= dof.planes.y * 0.999) { return 1.0; } // the sky
    if (z < dof.shape.z) { return 0.0; } // the hand, the held item
    let sharp = max(focus * dof.ramp.x, focus + dof.ramp.y);
    let full = sharp * dof.ramp.z;
    return clamp((z - sharp) / max(full - sharp, 1e-3), 0.0, 1.0);
}

// A pixel's CoC as the blur judges it: by the TAA's smoothed depth (the
// nearest round the pixel, steady under the jitter) while the TAA is on,
// else by the nearest depth in its 3x3. The depth moves with the TAA's
// jitter (under half a pixel), so on an outline against something far
// behind (a hill against the sky) a pixel's own depth flips between the two
// each frame, and it flipped between sharp and blurred: the user's snapshot
// of 2026-11-25 03:27. The nearest in the 3x3 holds an outline still, but
// not a trunk or leaf thinner than a pixel, which the jitter shows every
// other frame (snapshot 05-30-29); the smoothed depth averages that.
fn judgedCircle(pixel: vec2i, focus: f32) -> f32 {
    if (dof.judge.x > 0.5) {
        let top = vec2i(dof.size.zw) - 1;
        let z = exp(textureLoad(smoothDepth, clamp(pixel, vec2i(0), top), 0).r);
        return farCircleAt(z, focus);
    }
    var nearest = 1.0;
    for (var y = -1; y <= 1; y++) {
        for (var x = -1; x <= 1; x++) {
            nearest = min(nearest, depthAt(pixel + vec2i(x, y)));
        }
    }
    return farCircle(nearest, focus);
}

// ---- Focus -----------------------------------------------------------------

@fragment
fn fs_focus(in: PostOutput) -> @location(0) vec4f {
    let centre = vec2i(dof.size.zw * 0.5);
    let spacing = max(i32(dof.size.w / 216.0), 1); // 5 pixels at 1080 lines
    var sum = 0.0;
    var count = 0.0;
    for (var y = -1; y <= 1; y++) {
        for (var x = -1; x <= 1; x++) {
            let d = depthAt(centre + vec2i(x, y) * spacing);
            if (d >= 1.0) { continue; }
            let z = viewDistance(d);
            if (z < dof.shape.z) { continue; }
            sum += log(z);
            count += 1.0;
        }
    }
    // The sky (or nothing but the hand) at the crosshair: the farthest focus.
    let wanted = clamp(select(log(dof.planes.w), sum / max(count, 1.0), count > 0.0),
        log(dof.shape.y), log(dof.planes.w));
    let before = focusNow();
    if (dof.shape.w > 0.5 || before <= 0.0) { return vec4f(exp(wanted), 0.0, 0.0, 1.0); }
    let step = 1.0 - exp(-dof.planes.z / max(dof.ramp.w, 1e-3));
    return vec4f(exp(mix(log(before), wanted, step)), 0.0, 0.0, 1.0);
}

// ---- Half size -------------------------------------------------------------

@fragment
fn fs_prepare(in: PostOutput) -> @location(0) vec4f {
    let full = vec2i(in.position.xy) * 2;
    let top = vec2i(dof.size.zw) - 1;
    let focus = focusNow();
    // The 2x2's mean of colour times CoC, and of CoC: a texel changes
    // smoothly as the picture moves under it. (The first version took the
    // 2x2's smallest CoC, which snapped the blur's outlines to a 2-pixel
    // grid: blocky, and stepping as the camera turned.)
    var sum = vec4f(0.0);
    for (var y = 0; y <= 1; y++) {
        for (var x = 0; x <= 1; x++) {
            let p = clamp(full + vec2i(x, y), vec2i(0), top);
            let coc = select(farCircle(depthAt(p), focus), judgedCircle(p, focus), dof.judge.x > 0.5);
            let colour = max(textureLoad(texA, p, 0).rgb, vec3f(0.0));
            sum += vec4f(colour * coc, coc);
        }
    }
    return sum * 0.25;
}

// Sterna's disc: rings of 8, 16 and 24 taps at radii 2, 4 and 6, each
// angle a 1/8, 1/16 and 1/24 of a turn on from the last.
fn discTap(i: i32) -> vec2f {
    var ring = 3.0;
    var count = 24.0;
    var k = f32(i - 24);
    if (i < 8) { ring = 1.0; count = 8.0; k = f32(i); }
    else if (i < 24) { ring = 2.0; count = 16.0; k = f32(i - 8); }
    let angle = k * 6.2831853 / count;
    return vec2f(cos(angle), sin(angle)) * ring * 2.0;
}

@fragment
fn fs_gather(in: PostOutput) -> @location(0) vec4f {
    let pixel = vec2i(in.position.xy);
    let centre = textureLoad(texA, pixel, 0);
    if (centre.a <= 0.0) { return vec4f(0.0); }
    let uv = in.position.xy / dof.size.xy;
    let texel = 1.0 / dof.size.xy;
    let scale = dof.shape.x * centre.a / 6.0;
    // The colours are stored times their CoC, so the sum over the CoCs is
    // their CoC-weighted mean.
    var sum = centre;
    for (var i = 0; i < 48; i++) {
        sum += textureSampleLevel(texA, linearSampler, uv + discTap(i) * scale * texel, 0.0);
    }
    return vec4f(sum.rgb / max(sum.a, 1e-4), centre.a);
}

@fragment
fn fs_fill(in: PostOutput) -> @location(0) vec4f {
    let pixel = vec2i(in.position.xy);
    let top = vec2i(dof.size.xy) - 1;
    let here = textureLoad(texA, pixel, 0);
    if (here.a <= 0.01) { return here; }
    // A 1-2-1 tent over the blurred texels round it (in-focus ones left
    // out). The first version took the 3x3's largest colour, which grew
    // the sky into a far hill's outline in half-size blocks.
    var sum = vec3f(0.0);
    var weights = 0.0;
    for (var y = -1; y <= 1; y++) {
        for (var x = -1; x <= 1; x++) {
            let t = textureLoad(texA, clamp(pixel + vec2i(x, y), vec2i(0), top), 0);
            let w = f32((2 - abs(x)) * (2 - abs(y))) * select(0.0, 1.0, t.a > 0.01);
            sum += t.rgb * w;
            weights += w;
        }
    }
    return vec4f(sum / max(weights, 1e-4), here.a);
}

// ---- Composite -------------------------------------------------------------

// Premultiplied, blended One / OneMinusSrcAlpha over the sharp HDR color.
@fragment
fn fs_composite(in: PostOutput) -> @location(0) vec4f {
    let pixel = vec2i(in.position.xy);
    let own = judgedCircle(pixel, focusNow());
    if (own <= 0.0) { return vec4f(0.0); }

    // The blur from the four nearest half-size texels, bilinear. An
    // in-focus texel (CoC 0) holds no colour (it was stored times its CoC),
    // so it is left out: let in, it darkened the pixels round a sharp
    // outline against the blur. (The first version also weighted the
    // texels by how alike their CoC was to the pixel's, which kept a far
    // hill's outline against the sky in hard half-size steps that moved
    // with the TAA's jitter: the user's snapshot of 2026-11-25 03:35.)
    let halfPos = in.position.xy * 0.5 - 0.5;
    let base = vec2i(floor(halfPos));
    let f = halfPos - floor(halfPos);
    let top = vec2i(dof.size.xy) - 1;
    var colour = vec3f(0.0);
    var weights = 0.0;
    for (var k = 0; k < 4; k++) {
        let o = vec2i(k & 1, k >> 1u);
        let t = textureLoad(texA, clamp(base + o, vec2i(0), top), 0);
        let bilinear = select(1.0 - f.x, f.x, o.x == 1) * select(1.0 - f.y, f.y, o.y == 1);
        let w = select(0.0, bilinear, t.a > 0.001);
        colour += t.rgb * w;
        weights += w;
    }
    if (weights <= 0.0) { return vec4f(0.0); }
    colour /= weights;
    // The blur is already as wide as each texel's CoC, so it is shown whole
    // once that is 3 full-size pixels or more, fading to the sharp picture
    // below (from 1 pixel: the half size alone softens about that much). The first version blended by the CoC
    // itself: a pixel with CoC 0.3 was 70% the sharp picture, whose block
    // outlines showed through the blur as hard rectangles, with a step
    // wherever the CoC changed. In-focus pixels (CoC 0) are never touched.
    //
    // By the pixel's own CoC alone (from the nearest depth in its 3x3). It
    // was the larger of that and the half-size CoC round it: a surface just
    // past the sharp range (CoC a few hundredths) beside the sky (CoC 1)
    // took the sky's blur whole, so the trees at the crosshair in the
    // user's snapshot 2026-11-25_05-30-29 had their outlines painted over
    // by the sky in some frames and not others, as the focus moved with
    // the leaves in the wind. What is in front covers the blur behind it.
    let pixels = own * dof.shape.x * 2.0;
    let blend = clamp((pixels - 1.0) / 2.0, 0.0, 1.0);
    return vec4f(colour * blend, blend);
}
