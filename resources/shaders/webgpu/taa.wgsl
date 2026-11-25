// Temporal anti-aliasing (2026-11-25). The far turf's strands and far
// flowers are thinner than a pixel, so each frame's one sample per pixel
// hits or misses them as the camera moves: they shimmered. wgpuWorld moves
// the projection by a fraction of a pixel each frame (Halton 2, 3 over
// eight frames), and here each pixel is blended with what it showed in the
// frames before, so over a few frames a pixel averages many places within
// it.
//
//   fs_resolve  the HDR color as the world left it, blended with the history
//               (last frame's result, read where this pixel's surface was
//               then), into the other history texture.
//               It also writes the nearest depth round the pixel, smoothed
//               over the frames as the colour is (resolveDepth), for the
//               depth of field.
//   fs_copy     that history back onto the HDR color, for the bloom, the
//               tone mapper and the rest of the chain, sharpened a little:
//               the frames' jitter averages a pixel's width of the picture,
//               which softens the block textures. Only the copy is
//               sharpened, not the history, so it does not build up.
//
// Only the camera moves things here: a pixel's surface is found from the
// depth (the nearest in its 3x3, so an edge moves with what is in front)
// and reprojected with last frame's camera. What moves by itself (blades in
// the wind, creatures, water) has no motion of its own. For those, the
// history is clipped to the colours around the pixel this frame (the
// neighbourhood's mean and spread, in YCoCg), so an old colour that is not
// near the pixel now is dropped instead of left as a ghost.
//
// A still pixel of what does not move by itself (2026-11-25): the clip
// above made thin far things pulse with the jitter's eight frames. A line
// thinner than a pixel (a far hill's step, behind the crosshair in snapshot
// 2026-11-25_04-36-38) is missed by every pixel round it in some frames;
// then the clip dropped it from the history, and it came back with the
// next frame that hit it, so with a still camera it pulsed where the TAA
// off drew it still. Where the surface has not moved on the screen, is not
// tagged as moving by itself (the G-buffer normal's w) in the 3x3, and is
// as far as the history's own depth (its alpha) says it was, nothing but
// the jitter changes it: the history is not clipped there and takes a
// smaller share of each frame, so the eight frames average. A block placed
// or broken changes the depth, and the clip comes back at once.
//
// Colours are blended weighted by 1 / (1 + brightness after the exposure)
// (Karis): about the average of the tone-mapped colours, so one bright
// sample does not stay in a pixel as a flickering speck.

struct TaaUniforms {
    // This frame's NDC (depth 0..1) to last frame's clip space, both
    // without the jitter, camera-relative, with the camera's step between
    // them.
    reproject: mat4x4f,
    // x this frame's share of the blend, y the exposure, z 1 when the
    // history holds an earlier frame, w how far the neighbourhood's spread
    // reaches (in standard deviations).
    params: vec4f,
    // x how much fs_copy sharpens (0 none), yzw unused.
    sharpen: vec4f,
    // x a still pixel's share of the blend (0: still pixels as the rest),
    // y z the camera's near and far planes, w 1 when still pixels may gather
    // (0 while rain or snow falls: their streaks are in the HDR color, over
    // surfaces tagged as still).
    still: vec4f,
};
@group(0) @binding(0) var<uniform> taa: TaaUniforms;
@group(0) @binding(1) var current: texture_2d<f32>;  // the HDR color, or the history for fs_copy
@group(0) @binding(2) var depth: texture_depth_2d;
@group(0) @binding(3) var history: texture_2d<f32>;
@group(0) @binding(4) var historySampler: sampler;   // linear, clamped
@group(0) @binding(5) var normals: texture_2d<u32>;   // packed; w movesByItself
@group(0) @binding(6) var smoothDepth: texture_2d<f32>; // r16float: last frame's resolveDepth

// The resolve's two targets: the history (alpha the nearest depth round the
// pixel, this frame's, along the view) and that depth smoothed over the
// frames, as a log of the distance (2026-11-25). The depth of field judges
// each pixel's blur by it: by the jittered depth, a trunk or leaf thinner
// than a pixel at the edge of the sharp range was in the 3x3 every other
// frame, and the blur over it went on and off with the jitter (the user's
// snapshot 2026-11-25_05-30-29, at the crosshair).
struct Resolved {
    @location(0) colour: vec4f,
    @location(1) depth: f32,
};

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

// A depth (perspectiveRH_ZO, 0..1) as the distance along the view.
fn viewDepth(d: f32) -> f32 {
    let near = taa.still.y;
    let far = taa.still.z;
    return near * far / (far - d * (far - near));
}

fn maxOf(c: vec3f) -> f32 {
    return max(max(c.r, c.g), c.b);
}

// HDR to the blend's space and back: c / (1 + e max(c)), and its inverse.
fn toBlend(c: vec3f) -> vec3f {
    return c / (1.0 + taa.params.y * maxOf(c));
}

fn fromBlend(t: vec3f) -> vec3f {
    return t / max(1.0 - taa.params.y * maxOf(t), 1e-4);
}

fn toYCoCg(c: vec3f) -> vec3f {
    return vec3f(
        0.25 * c.r + 0.5 * c.g + 0.25 * c.b,
        0.5 * c.r - 0.5 * c.b,
        -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);
}

fn fromYCoCg(c: vec3f) -> vec3f {
    return vec3f(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

fn loadBlend(pixel: vec2i, top: vec2i) -> vec3f {
    let c = textureLoad(current, clamp(pixel, vec2i(0), top), 0).rgb;
    return toYCoCg(toBlend(max(c, vec3f(0.0))));
}

// The history at uv by Catmull-Rom, in five bilinear reads (the corners
// left out): bilinear alone softens the picture a little more every frame
// the camera moves.
fn historyCatmullRom(uv: vec2f, size: vec2f) -> vec3f {
    let samplePos = uv * size;
    let texPos1 = floor(samplePos - 0.5) + 0.5;
    let f = samplePos - texPos1;
    let w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    let w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    let w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    let w3 = f * f * (-0.5 + 0.5 * f);
    let w12 = w1 + w2;
    let offset12 = w2 / w12;
    let tc0 = (texPos1 - 1.0) / size;
    let tc3 = (texPos1 + 2.0) / size;
    let tc12 = (texPos1 + offset12) / size;
    var sum = vec3f(0.0);
    let a = w12.x * w0.y;
    sum += textureSampleLevel(history, historySampler, vec2f(tc12.x, tc0.y), 0.0).rgb * a;
    let b = w0.x * w12.y;
    sum += textureSampleLevel(history, historySampler, vec2f(tc0.x, tc12.y), 0.0).rgb * b;
    let c = w12.x * w12.y;
    sum += textureSampleLevel(history, historySampler, vec2f(tc12.x, tc12.y), 0.0).rgb * c;
    let d = w3.x * w12.y;
    sum += textureSampleLevel(history, historySampler, vec2f(tc3.x, tc12.y), 0.0).rgb * d;
    let e = w12.x * w3.y;
    sum += textureSampleLevel(history, historySampler, vec2f(tc12.x, tc3.y), 0.0).rgb * e;
    return max(sum / (a + b + c + d + e), vec3f(0.0));
}

// The history clipped toward the box's middle until it is inside the box
// (Playdead's clip, not a clamp per channel: the colour keeps its hue).
fn clipToBox(colour: vec3f, low: vec3f, high: vec3f) -> vec3f {
    let middle = 0.5 * (high + low);
    let extent = 0.5 * (high - low) + 1e-5;
    let offset = colour - middle;
    let units = abs(offset / extent);
    let most = max(units.x, max(units.y, units.z));
    if (most > 1.0) { return middle + offset / most; }
    return colour;
}

@fragment
fn fs_resolve(in: PostOutput) -> Resolved {
    let size = vec2f(textureDimensions(current));
    let top = vec2i(size) - 1;
    let pixel = vec2i(in.position.xy);

    // The 3x3 around the pixel: its colours' mean and spread, and the
    // nearest depth (an edge's pixels move with what is in front).
    var sum = vec3f(0.0);
    var squares = vec3f(0.0);
    var low = vec3f(1e9);
    var high = vec3f(-1e9);
    var centre = vec3f(0.0);
    var nearest = 1.0;
    var farthest = 0.0;
    var nearestPixel = pixel;
    var moves = 0u;
    for (var y = -1; y <= 1; y++) {
        for (var x = -1; x <= 1; x++) {
            let p = clamp(pixel + vec2i(x, y), vec2i(0), top);
            let c = loadBlend(p, top);
            if (x == 0 && y == 0) { centre = c; }
            sum += c;
            squares += c * c;
            low = min(low, c);
            high = max(high, c);
            let d = textureLoad(depth, p, 0);
            if (d < nearest) { nearest = d; nearestPixel = p; }
            farthest = max(farthest, d);
            moves = max(moves, textureLoad(normals, p, 0).w);
        }
    }
    let now = fromBlend(fromYCoCg(centre));
    // The history's alpha: the nearest depth round the pixel, along the view.
    let depthNow = viewDepth(nearest);
    if (taa.params.z < 0.5) { return Resolved(vec4f(now, depthNow), log(depthNow)); }

    // Where this pixel's surface was last frame.
    let uv = (vec2f(pixel) + 0.5) / size;
    let ndc = vec4f(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, nearest, 1.0);
    let before = taa.reproject * ndc;
    if (before.w <= 0.0) { return Resolved(vec4f(now, depthNow), log(depthNow)); }
    let beforeNdc = before.xy / before.w;
    let beforeUv = vec2f(0.5 + 0.5 * beforeNdc.x, 0.5 - 0.5 * beforeNdc.y);
    if (any(beforeUv < vec2f(0.0)) || any(beforeUv > vec2f(1.0))) { return Resolved(vec4f(now, depthNow), log(depthNow)); }

    // The history, clipped to the neighbourhood's mean +- its spread (and
    // never past its colours' own box).
    let mean = sum / 9.0;
    let spread = sqrt(max(squares / 9.0 - mean * mean, vec3f(0.0)));
    let reach = taa.params.w;
    let boxLow = max(low, mean - reach * spread);
    let boxHigh = min(high, mean + reach * spread);
    let old = toYCoCg(toBlend(historyCatmullRom(beforeUv, size)));
    let moved = length((beforeUv - uv) * size);

    // A still pixel of what does not move by itself: the history unclipped,
    // fading to the clip as the pixel moves from a tenth of a pixel a frame
    // to half. Its depth must match: where this frame's nearest surface was
    // last frame (its depth in last frame's view: before is homogeneous,
    // so z / w) against the history's nearest, within the 3x3's own spread
    // of depths (on ground seen edge on the jitter moves the nearest by up
    // to that, never past a quarter of the depth: the sky in the 3x3 would
    // let anything through) and 2%.
    var trust = 0.0;
    if (taa.still.x > 0.0 && taa.still.w > 0.5 && moves == 0u) {
        let top = vec2i(size) - 1;
        let historyDepth = textureLoad(history, clamp(vec2i(beforeUv * size), vec2i(0), top), 0).a;
        let depthBefore = viewDepth(clamp(before.z / before.w, 0.0, 1.0));
        let tolerance = depthBefore * 0.02 + min(viewDepth(farthest) - depthNow, depthBefore * 0.25);
        let same = abs(historyDepth - depthBefore) <= tolerance;
        trust = select(0.0, 1.0 - smoothstep(0.1, 0.5, moved), same);
    }
    let clipped = mix(clipToBox(old, boxLow, boxHigh), old, trust);

    // A pixel that moved far keeps more of this frame: its history has
    // been resampled more often, and is softer.
    let moving = clamp(taa.params.x + moved * 0.01, taa.params.x, 0.5);
    let share = mix(moving, taa.still.x, trust);
    let blended = mix(clipped, centre, share);

    // The smoothed depth: last frame's, moved by how far this surface's
    // depth changed with the camera, then a fifth of this frame's (half
    // where something in the 3x3 moves by itself). A sub-pixel trunk in
    // every other frame then moves it about a tenth of the way, not all.
    // Not carried (2026-11-25) where last frame had something far nearer
    // at that spot (under a quarter of this surface's depth then): the
    // surface was hidden, and the depth carried was the hider's. Turning,
    // the ground coming out from behind the hand took the hand's depth and
    // stayed sharp under the depth of field for a third of a second. Nor
    // where the pixel moves fast (all of this frame's from 16 pixels a
    // frame): the motion hides the flicker the smoothing is for.
    let pixelBefore = clamp(vec2i(beforeUv * size), vec2i(0), vec2i(size) - 1);
    let surfaceBefore = viewDepth(clamp(before.z / before.w, 0.0, 1.0));
    let hidden = textureLoad(history, pixelBefore, 0).a < surfaceBefore * 0.25;
    let carried = textureLoad(smoothDepth, pixelBefore, 0).r + log(depthNow) - log(surfaceBefore);
    let depthShare = select(max(select(0.2, 0.5, moves != 0u), smoothstep(2.0, 16.0, moved)), 1.0, hidden);
    let smoothed = mix(carried, log(depthNow), depthShare);
    return Resolved(vec4f(fromBlend(fromYCoCg(blended)), depthNow), smoothed);
}

// The pixel less its four neighbours' mean, by taa.sharpen.x, in the
// blend's space, kept between the five's darkest and brightest so an edge
// gets no halo.
@fragment
fn fs_copy(in: PostOutput) -> @location(0) vec4f {
    let top = vec2i(textureDimensions(current)) - 1;
    let pixel = vec2i(in.position.xy);
    let centre = textureLoad(current, pixel, 0).rgb;
    let amount = taa.sharpen.x;
    if (amount <= 0.0) { return vec4f(centre, 1.0); }
    let c = toBlend(centre);
    let n0 = toBlend(textureLoad(current, clamp(pixel + vec2i(-1, 0), vec2i(0), top), 0).rgb);
    let n1 = toBlend(textureLoad(current, clamp(pixel + vec2i(1, 0), vec2i(0), top), 0).rgb);
    let n2 = toBlend(textureLoad(current, clamp(pixel + vec2i(0, -1), vec2i(0), top), 0).rgb);
    let n3 = toBlend(textureLoad(current, clamp(pixel + vec2i(0, 1), vec2i(0), top), 0).rgb);
    let low = min(c, min(min(n0, n1), min(n2, n3)));
    let high = max(c, max(max(n0, n1), max(n2, n3)));
    let sharp = clamp(c + amount * (4.0 * c - n0 - n1 - n2 - n3), low, high);
    return vec4f(fromBlend(sharp), 1.0);
}
