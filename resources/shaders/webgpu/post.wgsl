// Milestone 15: the post chain's last two passes (Renderer::renderFromBakedData's
// "tone mapping" and "fxaa"; postProcess/toneMap.frag and fxaa.frag).
//
//   fs_toneMap  the HDR color to display values: exposure, the color
//               correction (AcerolaFX's), GL's color adjustments, the chosen
//               tone mapper, the sRGB curve, the look (the F6 panel's
//               grade), film grain, a dither and the vignette. Into the FXAA input when the last pass runs (GL's
//               fboCoppy, rg11b10ufloat like it), else onto the surface.
//   fs_fxaa     the last pass: FXAA 3.11 as GL has it (Simon Rodriguez's
//               write-up), edges found by luma, then blended along them;
//               then the sharpening (AMD's CAS), stronger or weaker by each
//               pixel's distance from the camera. Onto the surface.
//
// Each is a fullscreen triangle reading `source`. Every read is
// textureSampleLevel: FXAA branches and loops on what it reads, and
// textureSample (which takes derivatives) is only allowed in uniform
// control flow. There is one mip, so level 0 is what GL's texture() reads.

struct PostUniforms {
    // x u_exposure, y u_saturation, z u_vibrance, w u_gamma.
    grade: vec4f,
    // x u_shadowBoost, y u_highlightBoost, z u_vignette, w unused.
    boost: vec4f,
    // rgb u_lift (already * 0.2 - 0.1), u_gain (already * 0.4 + 0.8).
    lift: vec4f,
    gain: vec4f,
    // x u_tonemapper: 0 ACES, 1 AgX, 2 ZCAM, 3 Uncharted 2, 4 PBR Neutral.
    mode: vec4i,
    // Milestone G2, the screen effects (rendering/postModifiers.h), all
    // identity when none runs. Colours are display values, amounts 0..1:
    // the tint keeps the brightness, the fade is the colour itself, the
    // edges colour the screen's edges.
    tint: vec4f,
    fade: vec4f,
    edges: vec4f,
    // x blur radius, y radial blur 0..1, zw the double vision's ghost
    // offset; pixels at 1080 lines.
    scene: vec4f,
    // x contrast around mid grey, y 1: the PSX look's cells each the
    // average of the pixels under them (psxCellAverage), 0 the middle one.
    look: vec4f,
    // Milestone G3, the splats: x blood, y water drops, z rain drops (0..1
    // each), w the animation clock in seconds.
    splat: vec4f,
    // The PSX look: x 1 when on, yz the grid it draws on (pixels across and
    // down; wgpuWorld's psxLines), w how far indoors the camera is.
    psx: vec4f,
    // Color correction (rendering/colorCorrection.h, after AcerolaFX's
    // Color Correct), identity when off, each per channel (rgb): exposure
    // (multiplied), brightness (added), contrast, the linear value it
    // pivots on.
    ccExposure: vec4f,
    ccBrightness: vec4f,
    ccContrast: vec4f,
    ccMidpoint: vec4f,
    // The white balance as a scale in LMS; w 1 when it is not identity.
    balance: vec4f,
    // The color filter, already * its intensity.
    colorFilter: vec4f,
    // x 1: the sharpening runs, y chromatic aberration, z film grain (0..1
    // each); w 1: FXAA in the last pass (which also runs for the
    // sharpening alone).
    finish: vec4f,
    // The sharpening by distance (sharpenStrength): x near strength, y far
    // strength (0..2), z the distance in blocks where the near one starts
    // fading, w where only the far one is left.
    sharpen: vec4f,
    // x the camera's near plane, y its far plane (the depth to distance).
    planes: vec4f,
    // The look after the tone mapper (colorCorrection.h's grade, gradeLook
    // below): x color boost (-1..1), y density (0..1), z saturation, w 1
    // when on.
    gradeCurve: vec4f,
    // Per channel (rgb): the toe and shoulder (-1..1), lift, gamma's
    // exponent, gain.
    gradeToe: vec4f,
    gradeShoulder: vec4f,
    gradeLift: vec4f,
    gradeGamma: vec4f,
    gradeGain: vec4f,
    // Each range's push toward its hue (rgb, zero brightness), already
    // scaled by its amount and so that each range's strongest is alike.
    shadowTint: vec4f,
    midtoneTint: vec4f,
    highlightTint: vec4f,
    // The three pop colors (gradeLook), each: xy its hue's direction (cos,
    // sin of the hue angle, hueDirection's), z half the band of hues it
    // covers in radians, w the saturation added at its hue (0..2).
    gradePop: array<vec4f, 3>,
    // The film grain by tone: x shadows, y midtones, z highlights (0..2
    // each), w the specks' size in pixels.
    grainTone: vec4f,
    // Film (gradeLook): x the print film curve (0..1), y halation (0..1),
    // z halation's reach in pixels at 1080 lines, w the exposed light
    // halation starts from (1 is white).
    film: vec4f,
    // The hue curves (gradeLook's hueCurveAt), each eight points at the
    // hues of hueCurveHues, two vec4s each: [0..1] hue vs hue (radians),
    // [2..3] hue vs saturation (a multiplier), [4..5] hue vs brightness
    // (stops); hueCurvesOn xyz 1 where each is not flat.
    hueCurves: array<vec4f, 6>,
    hueCurvesOn: vec4f,
    // Seeing through the haze (clearColor below): the depth to a camera-
    // relative position, the world's fog terms (world.wgsl's Uniforms:
    // fogParams x its distance, y its density, z under water, w rain;
    // horizonFog x where it is whole, y where it starts), and haze x 1 when
    // on, y the camera's height in the world.
    inverseViewProjection: mat4x4f,
    fogParams: vec4f,
    horizonFog: vec4f,
    haze: vec4f,
};
@group(0) @binding(0) var<uniform> post: PostUniforms;
@group(0) @binding(1) var source: texture_2d<f32>;
@group(0) @binding(2) var sourceSampler: sampler; // linear, clamped (GL's FBO textures)
// The world's depth (perspectiveRH_ZO's 0..1, 1 the sky), at the render
// scale's size; only the sharpening reads it.
@group(0) @binding(3) var sceneDepth: texture_depth_2d;
// The sky behind the world (the sky pass's target, what the world's fog
// goes toward), at the world's size; only seeing through the haze reads it.
@group(0) @binding(4) var skyColor: texture_2d<f32>;
// Milestone G3: the splats' textures, only bound for the tone mapper (FXAA's
// pipeline layout has group 0 alone). Both straight over the screen, v down.
@group(1) @binding(0) var waterDropsTexture: texture_2d<f32>; // waterLensDirt.png: soft round drops
@group(1) @binding(1) var bloodTexture: texture_2d<f32>;      // hitLensDirt.png: red grunge at the edges
@group(1) @binding(2) var splatSampler: sampler;               // linear, clamped

struct PostOutput {
    @builtin(position) position: vec4f,
    @location(0) uv: vec2f,
};

// drawQuads.vert's quad as one triangle; uv 0..1 across the target, v down
// (both the image and the target are top-first).
@vertex
fn vs_fullscreen(@builtin(vertex_index) index: u32) -> PostOutput {
    let x = f32((index << 1u) & 2u) * 2.0 - 1.0;
    let y = f32(index & 2u) * 2.0 - 1.0;
    var out: PostOutput;
    out.position = vec4f(x, y, 0.0, 1.0);
    out.uv = vec2f(0.5 + 0.5 * x, 0.5 - 0.5 * y);
    return out;
}

// ---- Tone mappers (toneMap.frag) ------------------------------------------

// ACES, Stephen Hill's fit (via MJP's BakingLab). GLSL and WGSL both build
// matrices from columns, so the same numbers and the same transposes.
const acesInput = mat3x3f(
    0.59719, 0.35458, 0.04823,
    0.07600, 0.90834, 0.01566,
    0.02840, 0.13383, 0.83777,
);
const acesOutput = mat3x3f(
     1.60475, -0.53108, -0.07367,
    -0.10208,  1.10813, -0.00605,
    -0.00327, -0.07276,  1.07602,
);

fn rrtAndOdtFit(v: vec3f) -> vec3f {
    let a = v * (v + 0.0245786) - 0.000090537;
    let b = v * (0.983729 * v + 0.4329510) + 0.238081;
    return a / b;
}

fn acesFitted(color: vec3f) -> vec3f {
    var c = transpose(acesInput) * color;
    c = rrtAndOdtFit(c);
    c = transpose(acesOutput) * c;
    return clamp(c, vec3f(0.0), vec3f(1.0));
}

// AgX with the "punchy" look (GL's AGX_LOOK 2). Its output is already for
// display: no sRGB curve after it.
fn agx(color: vec3f) -> vec3f {
    var col = mat3x3f(0.842, 0.0423, 0.0424, 0.0784, 0.878, 0.0784, 0.0792, 0.0792, 0.879) * color;
    col = clamp((log2(col) + 12.47393) / 16.5, vec3f(0.0), vec3f(1.0));
    col = 0.5 + 0.5 * sin(((-3.11 * col + 6.42) * col - 0.378) * col - 1.44);
    return mix(vec3f(dot(col, vec3f(0.216, 0.7152, 0.0722))), pow(col, vec3f(1.35)), 1.4);
}

// ZCAM (shadertoy dlGBDD): lightness compressed in a perceptual space, then
// chroma pulled back into the sRGB gamut by a binary search.
const zcamLp = 10000.0;
const zcamM1 = 2610.0 / 16384.0;
const zcamM2 = 1.7 * 2523.0 / 32.0;
const zcamC1 = 107.0 / 128.0;
const zcamC2 = 2413.0 / 128.0;
const zcamC3 = 2392.0 / 128.0;
const zcamW = 140.0;
const zcamB = 1.15;
const zcamG = 0.66;

fn eotfPq(v: vec3f) -> vec3f {
    var x = sign(v) * pow(abs(v), vec3f(1.0 / zcamM2));
    x = sign(x) * pow((abs(x) - zcamC1) / (zcamC2 - zcamC3 * abs(x)), vec3f(1.0 / zcamM1)) * zcamLp;
    return x;
}

fn eotfPqInverse(v: vec3f) -> vec3f {
    var x = v / zcamLp;
    x = sign(x) * pow(abs(x), vec3f(zcamM1));
    x = sign(x) * pow((zcamC1 + zcamC2 * abs(x)) / (1.0 + zcamC3 * abs(x)), vec3f(zcamM2));
    return x;
}

fn xyzToICh(xyzIn: vec3f) -> vec3f {
    var xyz = xyzIn * zcamW;
    let bg = vec2f(zcamB, zcamG);
    xyz = vec3f(bg * xyz.xy - (bg - 1.0) * xyz.zx, xyz.z);
    let xyzToLms = transpose(mat3x3f(
         0.41479,   0.579999, 0.014648,
        -0.20151,   1.12065,  0.0531008,
        -0.0166008, 0.2648,   0.66848));
    var lms = xyzToLms * xyz;
    lms = eotfPqInverse(lms);
    let lmsToIab = transpose(mat3x3f(
        0.0,       1.0,      0.0,
        3.524,    -4.06671,  0.542708,
        0.199076,  1.0968,  -1.29588));
    let iab = lmsToIab * lms;
    let i = eotfPq(vec3f(iab.x)).x / zcamW;
    let c = length(iab.yz);
    let h = atan2(iab.z, iab.y);
    return vec3f(i, c, h);
}

fn iChToXyz(iCh: vec3f) -> vec3f {
    var iab: vec3f;
    iab.x = eotfPqInverse(vec3f(iCh.x * zcamW)).x;
    iab.y = iCh.y * cos(iCh.z);
    iab.z = iCh.y * sin(iCh.z);
    let iabToLms = transpose(mat3x3f(
        1.0, 0.2772,  0.1161,
        1.0, 0.0,     0.0,
        1.0, 0.0426, -0.7538));
    var lms = iabToLms * iab;
    lms = eotfPq(lms);
    let lmsToXyz = transpose(mat3x3f(
         1.92423, -1.00479,  0.03765,
         0.35032,  0.72648, -0.06538,
        -0.09098, -0.31273,  1.52277));
    var xyz = lmsToXyz * lms;
    xyz.x = (xyz.x + (zcamB - 1.0) * xyz.z) / zcamB;
    xyz.y = (xyz.y + (zcamG - 1.0) * xyz.x) / zcamG;
    return xyz / zcamW;
}

const xyzToSrgb = mat3x3f(
     3.2404542, -0.9692660,  0.0556434,
    -1.5371385,  1.8760108, -0.2040259,
    -0.4985314,  0.0415560,  1.0572252);
const srgbToXyz = mat3x3f(
    0.4124564, 0.2126729, 0.0193339,
    0.3575761, 0.7151522, 0.1191920,
    0.1804375, 0.0721750, 0.9503041);

fn inSrgbGamut(iCh: vec3f) -> bool {
    let rgb = xyzToSrgb * iChToXyz(iCh);
    return all(rgb >= vec3f(0.0)) && all(rgb <= vec3f(1.0));
}

fn zcamTonemap(rgb: vec3f) -> vec3f {
    var iCh = xyzToICh(srgbToXyz * rgb);
    let s0 = 0.71;
    let s1 = 1.04;
    let p = 1.40;
    let t0 = 0.01;
    let n = s1 * pow(iCh.x / (iCh.x + s0), p);
    iCh.x = clamp(n * n / (n + t0), 0.0, 1.0);
    if (!inSrgbGamut(iCh)) {
        let c = iCh.y;
        iCh.y -= 0.5 * c;
        // GL's for (float i = 0.25; i >= 1/256; i *= 0.5): seven halvings.
        var stepSize = 0.25;
        for (var k = 0; k < 7; k++) {
            iCh.y += select(-stepSize, stepSize, inSrgbGamut(iCh)) * c;
            stepSize *= 0.5;
        }
    }
    return xyzToSrgb * iChToXyz(iCh);
}

// Uncharted 2 (Hable), as GL scales it.
fn uncharted2(xIn: vec3f) -> vec3f {
    let x = xIn * 0.28;
    let a = 0.28;
    let b = 0.29;
    let c = 0.10;
    let d = 0.2;
    let e = 0.025;
    let f = 0.35;
    return ((x * (a * x + c * b) + d * e) / (x * (a * x + b) + d * f)) - e / f;
}

fn unchartedTonemapping(color: vec3f) -> vec3f {
    return uncharted2(color * 4.7) / uncharted2(vec3f(15.2));
}

// Khronos PBR Neutral.
fn pbrNeutral(colorIn: vec3f) -> vec3f {
    let startCompression = 0.8 - 0.04;
    let desaturation = 0.15;
    var color = colorIn;
    let x = min(color.r, min(color.g, color.b));
    let offset = select(0.04, x - 6.25 * x * x, x < 0.08);
    color -= offset;
    let peak = max(color.r, max(color.g, color.b));
    if (peak < startCompression) { return color; }
    let d = 1.0 - startCompression;
    let newPeak = 1.0 - d * d / (peak + d - startCompression);
    color *= newPeak / peak;
    let g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return mix(color, newPeak * vec3f(1.0), g);
}

fn tonemap(c: vec3f) -> vec3f {
    switch post.mode.x {
        case 1: { return agx(c); }
        case 2: { return zcamTonemap(c); }
        case 3: { return unchartedTonemapping(c); }
        case 4: { return pbrNeutral(c); }
        default: { return acesFitted(c); }
    }
}

fn fromLinearSrgb(c: vec3f) -> vec3f {
    let low = c * 12.92;
    let high = 1.055 * pow(c, vec3f(1.0 / 2.4)) - 0.055;
    return select(high, low, c < vec3f(0.0031308));
}

// GL's toGammaSpace: AgX is already for display, the rest take the curve.
fn toDisplay(c: vec3f) -> vec3f {
    if (post.mode.x == 1) { return c; }
    return fromLinearSrgb(c);
}

// ---- Color correction (AcerolaFX's Color Correct, MIT) ---------------------

// Linear sRGB to LMS cone space and back (rows as HLSL has them, so the
// vector goes on the left).
const linToLms = mat3x3f(
    vec3f(3.90405e-1, 5.49941e-1, 8.92632e-3),
    vec3f(7.08416e-2, 9.63172e-1, 1.35775e-3),
    vec3f(2.31082e-2, 1.28021e-1, 9.36245e-1));
const lmsToLin = mat3x3f(
    vec3f(2.85847e+0, -1.62879e+0, -2.48910e-2),
    vec3f(-2.10182e-1, 1.15820e+0, 3.24281e-4),
    vec3f(-4.18120e-2, -1.18169e-1, 1.06867e+0));

// On the HDR picture, in Acerola's order: exposure, white balance,
// contrast and brightness, the color filter. (The saturation is
// adjustColor's, next.)
fn colorCorrect(colorIn: vec3f) -> vec3f {
    var color = colorIn * post.ccExposure.rgb;
    if (post.balance.w > 0.5) {
        color = max(((color * linToLms) * post.balance.xyz) * lmsToLin, vec3f(0.0));
    }
    let midpoint = post.ccMidpoint.rgb;
    color = max(post.ccContrast.rgb * (color - midpoint) + midpoint + post.ccBrightness.rgb, vec3f(0.0));
    return color * post.colorFilter.rgb;
}

// GL's adjustColor: grading before the tone mapper.
fn adjustColor(colorIn: vec3f) -> vec3f {
    var color = colorIn;
    let saturation = post.grade.y;
    let vibrance = post.grade.z;
    let gamma = post.grade.w;
    let luma = dot(color, vec3f(0.2126, 0.7152, 0.0722));
    color = mix(vec3f(luma), color, saturation);
    let satStrength = 1.0 - smoothstep(0.0, 1.0, max(color.r, max(color.g, color.b)));
    color = mix(color, mix(vec3f(luma), color, vibrance), satStrength);
    let shadowMask = smoothstep(0.0, 0.5, luma);
    let highlightMask = smoothstep(0.5, 1.0, luma);
    color *= mix(vec3f(1.0), vec3f(1.0 + post.boost.x), shadowMask);
    color *= mix(vec3f(1.0), vec3f(1.0 + post.boost.y), highlightMask);
    color = (color + post.lift.rgb) * post.gain.rgb;
    return pow(max(color, vec3f(0.0)), vec3f(gamma));
}

// ---- The look (colorCorrection.h's grade) ----------------------------------
//
// On the display picture (0..1: after the tone mapper and the sRGB curve),
// where a colorist's controls act as they are named: black stays black and
// white stays white unless the control is about them.

// The contrast curve, per channel (each its own toe and shoulder). The toe bends the half below the middle
// of the screen's range (0.5), the shoulder the half above; 0, 0.5 and 1
// stay where they are and the halves meet smoothly at 0.5. The toe at 1
// flattens the curve at black (deep, crushed shadows), at -1 doubles its
// slope there (lifted, open shadows); the shoulder likewise at white.
fn gradeCurve(x: vec3f, toe: vec3f, shoulder: vec3f) -> vec3f {
    let low = x - toe * 4.0 * x * (0.5 - x) * (0.5 - x);
    let high = x + shoulder * 4.0 * (1.0 - x) * (x - 0.5) * (x - 0.5);
    return select(high, low, x < vec3f(0.5));
}

// A color's hue as a direction (HSV's hexagon flattened to a circle): red
// along x, green 120 degrees on, blue 240; its length is the chroma. The
// same as colorCorrection.cpp's hueDirection.
fn hueDirection(c: vec3f) -> vec2f {
    return vec2f(c.r - 0.5 * (c.g + c.b), 0.8660254 * (c.g - c.b));
}

// Halation: on film, bright light goes through the emulsion, bounces off
// the film's base and lights the red (and a little of the green) layer
// again around it, so bright edges get a red-orange fringe. Here: how much
// of the light around the pixel (two rings of 8 reads, at half the reach
// and the reach) is above the threshold once exposed, softly limited,
// less the pixel's own, so the fringe is outside the bright parts only.
// 0 none .. 1.
fn brightness(c: vec3f) -> f32 {
    return max(dot(c * post.grade.x * post.ccExposure.rgb, lumaWeights) - post.film.w, 0.0) / post.film.w;
}

fn halationFringe(uv: vec2f, own: vec3f) -> f32 {
    let size = vec2f(textureDimensions(source));
    let reach = post.film.z * size.y / 1080.0 / size;
    var sum = 0.0;
    for (var i = 0; i < 8; i++) {
        let angle = f32(i) * 0.7853982;
        let inner = vec2f(cos(angle), sin(angle)) * 0.5;
        let outer = vec2f(cos(angle + 0.3926991), sin(angle + 0.3926991));
        sum += 0.6 * brightness(textureSampleLevel(source, sourceSampler, clamp(uv + inner * reach, vec2f(0.0), vec2f(1.0)), 0.0).rgb);
        sum += 0.4 * brightness(textureSampleLevel(source, sourceSampler, clamp(uv + outer * reach, vec2f(0.0), vec2f(1.0)), 0.0).rgb);
    }
    let around = sum / 8.0;
    let ownLight = brightness(own);
    return max(around / (1.0 + around) - ownLight / (1.0 + ownLight), 0.0);
}

// The print film curve: film is printed onto print stock whose three dye
// layers each have their own S-shaped response, red's steepest and
// blue's flattest. Each channel takes its own S-curve about the middle
// (0.5), so contrast goes up, mid grey stays grey, the shadows lean cyan-
// blue and the highlights warm, and black and white stay put.
fn printCurve(x: vec3f) -> vec3f {
    let k = vec3f(4.6, 4.2, 3.4);
    let low = 1.0 / (1.0 + exp(k * 0.5));
    let high = 1.0 / (1.0 + exp(-k * 0.5));
    return (1.0 / (1.0 + exp(-k * (x - 0.5))) - low) / (high - low);
}

// The hue curves: a value at each of eight hues (degrees on hueDirection's
// wheel: red 0, orange 30, yellow 60, green 120, cyan 180, blue 240,
// purple 270, magenta 300) and a Catmull-Rom curve through them, around
// the wheel. The same as colorCorrection.cpp's hueCurveAt.
fn hueCurvePoint(curve: i32, k: i32) -> f32 {
    let w = (k + 8) % 8;
    return post.hueCurves[curve * 2 + w / 4][w % 4];
}

fn hueCurveAt(curve: i32, hue: f32) -> f32 {
    var hues = array<f32, 9>(0.0, 30.0, 60.0, 120.0, 180.0, 240.0, 270.0, 300.0, 360.0);
    var i = 0;
    for (var j = 1; j < 8; j++) { if (hue >= hues[j]) { i = j; } }
    let t = clamp((hue - hues[i]) / (hues[i + 1] - hues[i]), 0.0, 1.0);
    let p0 = hueCurvePoint(curve, i - 1);
    let p1 = hueCurvePoint(curve, i);
    let p2 = hueCurvePoint(curve, i + 1);
    let p3 = hueCurvePoint(curve, i + 2);
    return 0.5 * (2.0 * p1 + (p2 - p0) * t + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t * t
        + (3.0 * p1 - p0 - 3.0 * p2 + p3) * t * t * t);
}

// The look in four parts: the tones (gradeTones: halation, the curve, the
// levels, the range tints), the saturation (gradeSaturation: the
// saturation and the color boost), what acts on some hues alone
// (gradeByHue: the pop colors and the hue curves), and the film's last
// steps (gradeFilmFinish: the print film curve and density).
fn gradeTones(colorIn: vec3f, halation: f32) -> vec3f {
    // Halation happens in the camera, so first: the red-orange fringe on
    // the picture before it is graded.
    var color = clamp(colorIn + vec3f(1.0, 0.3, 0.08) * 0.8 * post.film.y * halation, vec3f(0.0), vec3f(1.0));
    color = gradeCurve(color, post.gradeToe.rgb, post.gradeShoulder.rgb);
    // A colorist's three levels, per channel: gain scales white, lift moves
    // black (white stays), gamma bends what is between (black and white
    // stay).
    color *= post.gradeGain.rgb;
    color += post.gradeLift.rgb * (1.0 - color);
    color = pow(max(color, vec3f(0.0)), post.gradeGamma.rgb);
    // Each range pushed toward its hue by how much of the pixel is in it,
    // shadows (1-L)^2, midtones 2L(1-L), highlights L^2 (together 1), and
    // by its brightness, so black takes none. The pushes have no
    // brightness of their own.
    let luma = clamp(dot(color, lumaWeights), 0.0, 1.0);
    let shadows = (1.0 - luma) * (1.0 - luma);
    let highlights = luma * luma;
    let midtones = 1.0 - shadows - highlights;
    return color + luma * (post.shadowTint.rgb * shadows + post.midtoneTint.rgb * midtones
        + post.highlightTint.rgb * highlights);
}

// The saturation, then the color boost by how dull each pixel's color is
// (HSV's saturation: 0 grey .. 1 a pure color), so at -1 dull colors go
// nearly grey while vivid ones keep most of theirs.
fn gradeSaturation(color: vec3f) -> vec3f {
    var saturation = post.gradeCurve.z;
    let top = max(color.r, max(color.g, color.b));
    let own = select(0.0, (top - min(color.r, min(color.g, color.b))) / top, top > 1e-4);
    saturation *= max(1.0 + post.gradeCurve.x * (1.0 - own), 0.0);
    return mix(vec3f(dot(color, lumaWeights)), color, saturation);
}

fn gradeByHue(colorIn: vec3f) -> vec3f {
    var color = colorIn;
    // Each pop color's hue more saturated by how near the pixel's hue is
    // (fading to none half the band away; where two bands overlap, both
    // add).
    if (post.gradePop[0].w > 0.0 || post.gradePop[1].w > 0.0 || post.gradePop[2].w > 0.0) {
        let hue = hueDirection(color);
        let size = length(hue);
        if (size > 1e-4) {
            var added = 0.0;
            for (var i = 0; i < 3; i++) {
                let pop = post.gradePop[i];
                if (pop.w > 0.0) {
                    let angle = acos(clamp(dot(hue / size, pop.xy), -1.0, 1.0));
                    added += pop.w * (1.0 - smoothstep(0.0, pop.z, angle));
                }
            }
            color = mix(vec3f(dot(color, lumaWeights)), color, 1.0 + added);
        }
    }
    // The hue curves, each read at the pixel's hue before any of them
    // changes it. Hue vs hue turns the color about the grey axis (greys
    // have no hue and stay); hue vs saturation multiplies its saturation;
    // hue vs brightness scales it by 2^(value x how colorful it is), so
    // greys stay.
    if (any(post.hueCurvesOn.xyz > vec3f(0.5))) {
        let direction = hueDirection(color);
        if (length(direction) > 1e-4) {
            var hue = degrees(atan2(direction.y, direction.x));
            if (hue < 0.0) { hue += 360.0; }
            if (post.hueCurvesOn.x > 0.5) {
                let turn = hueCurveAt(0, hue);
                let mean = (color.r + color.g + color.b) / 3.0;
                let d = color - vec3f(mean);
                let across = 0.57735027 * vec3f(d.b - d.g, d.r - d.b, d.g - d.r);
                color = vec3f(mean) + d * cos(turn) + across * sin(turn);
            }
            if (post.hueCurvesOn.y > 0.5) {
                color = mix(vec3f(dot(color, lumaWeights)), color, max(hueCurveAt(1, hue), 0.0));
            }
            if (post.hueCurvesOn.z > 0.5) {
                let high = max(color.r, max(color.g, color.b));
                let colorful = select(0.0, clamp((high - max(min(color.r, min(color.g, color.b)), 0.0)) / high, 0.0, 1.0), high > 1e-4);
                color *= exp2(hueCurveAt(2, hue) * colorful);
            }
        }
    }
    return color;
}

fn gradeFilmFinish(colorIn: vec3f) -> vec3f {
    var color = colorIn;
    // The print film curve last of the tones, as the print is the last
    // step on film (a colorist grades under the print).
    if (post.film.x > 0.0) {
        color = mix(color, printCurve(clamp(color, vec3f(0.0), vec3f(1.0))), post.film.x);
    }
    // Density, as film's dyes: each pixel darkened by its own (HSV)
    // saturation after all of the above, so greys and white stay and a
    // pure color loses up to half its brightness; hue and saturation stay.
    if (post.gradeCurve.y > 0.0) {
        let high = max(color.r, max(color.g, color.b));
        let low = max(min(color.r, min(color.g, color.b)), 0.0);
        let colorful = select(0.0, clamp((high - low) / high, 0.0, 1.0), high > 1e-4);
        color *= 1.0 - 0.5 * post.gradeCurve.y * colorful;
    }
    return clamp(color, vec3f(0.0), vec3f(1.0));
}

// What the haze hides, for the look's hue-picked parts (gradeLook's
// `haze`): the display colors of the pixel as it is without the distance
// haze (clear) and of the sky behind it (sky), and how much of the
// world's color the haze kept (keep, 1 none of the haze); `on` false where
// there is no haze to see through (the sky itself, or seeing through is
// off).
struct Haze {
    clear: vec3f,
    sky: vec3f,
    keep: f32,
    on: bool,
};

// The look. The pop colors and hue curves pick colors by their hue, and
// the distance haze (the world's fog toward the sky's color) moves far
// colors' hue toward the sky's and dulls them, so a far red tree would
// be outside red's band. Seeing through the haze, they are judged on the
// two colors the haze mixes, the world's own (clear) and the sky's, each
// changed as it would be alone, and the changes mixed back as the haze
// mixes the colors: a far red tree's red pops under the haze, and the
// haze itself as the sky beside it does, so the fogged horizon still
// meets the sky without a line. Without haze (keep 1) this is the
// same as changing the pixel itself.
fn gradeLook(colorIn: vec3f, halation: f32, haze: Haze) -> vec3f {
    if (post.gradeCurve.w < 0.5) { return colorIn; }
    var color = gradeSaturation(gradeTones(colorIn, halation));
    if (haze.on) {
        let clear = gradeSaturation(gradeTones(haze.clear, halation));
        let sky = gradeSaturation(gradeTones(haze.sky, halation));
        // The clear color's share of the pixel as it is on the screen
        // (after the tone mapper and the tones, the haze's mix is no
        // longer by `keep` exactly): how far the pixel is from the sky
        // toward the clear color.
        let apart = clear - sky;
        let gap = dot(apart, apart);
        let share = select(haze.keep, clamp(dot(color - sky, apart) / gap, 0.0, 1.0), gap > 1e-5);
        color += share * (gradeByHue(clear) - clear) + (1.0 - share) * (gradeByHue(sky) - sky);
    } else {
        color = gradeByHue(color);
    }
    return gradeFilmFinish(color);
}

// Film grain's noise: soft specks `size` pixels across (value noise on a
// lattice that size), a new pattern every tick; -0.5..0.5, mostly near 0.
fn grainNoise(pixel: vec2f, tick: f32, size: f32) -> f32 {
    let q = pixel / size + vec2f(tick * 17.31, tick * 41.97);
    let i = floor(q);
    let f = fract(q);
    let u = f * f * (3.0 - 2.0 * f);
    let a = hash3(i).x;
    let b = hash3(i + vec2f(1.0, 0.0)).x;
    let c = hash3(i + vec2f(0.0, 1.0)).x;
    let d = hash3(i + vec2f(1.0, 1.0)).x;
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y) - 0.5;
}

// Jorge Jimenez's gradient noise: the dither against banding.
fn gradientNoise(p: vec2f) -> f32 {
    return fract(52.9829189 * fract(dot(p, vec2f(0.06711056, 0.00583715))));
}

// GL's applyVignette. Its uv runs up from the bottom; the mask is the same
// either way (x(1-y) * y(1-x)).
fn applyVignette(color: vec3f, fragCoord: vec2f, intensity: f32) -> vec3f {
    var uv = fragCoord / vec2f(textureDimensions(source));
    uv *= 1.0 - uv.yx;
    var vig = uv.x * uv.y * 15.0;
    vig = pow(vig, mix(0.25, 1.0, intensity));
    return mix(color, color * vig, intensity);
}

// ---- Screen effects (milestone G2) -----------------------------------------

const lumaWeights = vec3f(0.2126, 0.7152, 0.0722);

// One read of the HDR color, with the double vision's ghost half over it.
fn ghostedTap(uv: vec2f, ghost: vec2f) -> vec3f {
    let color = textureSampleLevel(source, sourceSampler, uv, 0.0).rgb;
    if (all(ghost == vec2f(0.0))) { return color; }
    return mix(color, textureSampleLevel(source, sourceSampler, uv + ghost, 0.0).rgb, 0.5);
}

// The HDR color at uv, blurred (by `extraBlur` more pixels too, at 1080
// lines), smeared toward the centre and doubled as the effects ask: 16 taps on a golden-angle disc, each also pulled toward the
// centre by its share of the radial blur.
fn sceneColor(uv: vec2f, extraBlur: f32) -> vec3f {
    let size = vec2f(textureDimensions(source));
    let scale = size.y / 1080.0;
    let ghost = post.scene.zw * scale / size;
    // The effects' blur, and more where a drop on the screen is (G3).
    let radius = (post.scene.x + extraBlur) * scale;
    let radial = post.scene.y;
    if (radius <= 0.0 && radial <= 0.0) { return ghostedTap(uv, ghost); }

    let toCentre = vec2f(0.5) - uv;
    var sum = ghostedTap(uv, ghost);
    for (var i = 0; i < 16; i++) {
        let f = (f32(i) + 0.5) / 16.0;
        let angle = f32(i) * 2.39996;
        let disc = vec2f(cos(angle), sin(angle)) * radius * sqrt(f) / size;
        sum += ghostedTap(uv + disc + toCentre * radial * 0.15 * f, ghost);
    }
    return sum / 17.0;
}

fn screenEffects(colorIn: vec3f, uv: vec2f) -> vec3f {
    var color = (colorIn - 0.5) * post.look.x + 0.5;
    let luma = dot(color, lumaWeights);
    let tintLuma = max(dot(post.tint.rgb, lumaWeights), 1e-3);
    color = mix(color, luma * post.tint.rgb / tintLuma, post.tint.a);
    color = mix(color, post.fade.rgb, post.fade.a);
    // 0 in the middle, 1 at the sides' middles, more in the corners.
    let edge = smoothstep(0.45, 1.25, length((uv - 0.5) * 2.0));
    return mix(color, post.edges.rgb, edge * post.edges.a);
}

// ---- Splats (milestone G3) --------------------------------------------------

// What the drops on the screen do to a pixel: where it reads the picture
// from (a drop is a small lens), how much brighter or darker it is, and a
// glint of light added on top.
struct Lens {
    offset: vec2f,
    shade: f32,
    glint: f32,
    blur: f32, // pixels at 1080 lines: a drop is out of focus
};

fn hash3(p: vec2f) -> vec3f {
    var q = fract(vec3f(p.xyx) * vec3f(0.1031, 0.1030, 0.0973));
    q += dot(q, q.yxz + 33.33);
    return fract((q.xxy + q.yxx) * q.zyx);
}

fn dropMask(uv: vec2f) -> f32 {
    let texel = textureSampleLevel(waterDropsTexture, splatSampler, uv, 0.0);
    // The texture's drops are dim (most about 0.3): up to full inside them.
    return clamp(max(texel.r, max(texel.g, texel.b)) * texel.a * 2.5, 0.0, 1.0);
}

// Coming out of the water: the texture's drops, sliding a little down the
// screen as they dry. The slope of each soft drop bends the picture.
fn waterDropsLens(uv: vec2f) -> Lens {
    var lens = Lens(vec2f(0.0), 1.0, 0.0, 0.0);
    let amount = post.splat.y;
    if (amount <= 0.0) { return lens; }
    let at = uv - vec2f(0.0, (1.0 - amount) * 0.06);
    let step = 4.0 / vec2f(textureDimensions(waterDropsTexture));
    let slope = vec2f(dropMask(at + vec2f(step.x, 0.0)) - dropMask(at - vec2f(step.x, 0.0)),
        dropMask(at + vec2f(0.0, step.y)) - dropMask(at - vec2f(0.0, step.y)));
    let m = dropMask(at);
    lens.offset = -slope * 0.05 * amount;
    // Brighter inside, darker on the rims (where the slope is steep), and a
    // little milky.
    lens.shade = max(1.0 + (0.25 * m - 0.5 * length(slope)) * amount, 0.3);
    lens.glint = 0.06 * m * amount;
    return lens;
}

// The rain on the screen, procedural: drops of water on a lens, so out of
// focus, each a tiny ball lens showing a smaller, flipped and blurred view of
// what is behind it, with a soft dark edge and the light pooled at its
// bottom.
//
//   resting  small drops on a grid of cells, most tiny, a few larger. Each
//            lands (pops to full size), then shrinks as it dries, on its
//            own clock. Not quite round: wobbled by angle, a little heavy
//            at the bottom.
//   running  a few big drops, one per column, that run down the screen in
//            fits and starts (catching, then letting go), wandering
//            sideways, with a trail of droplets behind them.
//
// The harder it rains, the more cells and columns have one. A pixel takes
// the drop that covers it most.

struct Drop {
    cover: f32,     // 0 outside, 1 well inside
    centre: vec2f,  // screen uv
    d: vec2f,       // from the centre, in radii (y down)
    radius: f32,    // in screen heights
};

// A drop at `centre` (screen heights, y down) of `radius`, seen from p.
fn dropAt(p: vec2f, centre: vec2f, radius: f32, wobble: f32, seed: f32) -> Drop {
    var drop: Drop;
    drop.cover = 0.0;
    if (radius <= 0.0) { return drop; }
    var d = (p - centre) / radius;
    // Heavier at the bottom: the lower half reaches a little further.
    d.y *= select(1.0, 0.85, d.y > 0.0);
    let angle = atan2(d.y, d.x);
    let edge = 1.0 + wobble * (0.6 * sin(angle * 2.0 + seed * 6.28) + 0.4 * sin(angle * 3.0 + seed * 17.0));
    let r = length(d) / edge;
    drop.cover = 1.0 - smoothstep(0.5, 1.0, r);
    drop.d = d / edge;
    drop.radius = radius;
    drop.centre = centre;
    return drop;
}

fn better(a: Drop, b: Drop) -> Drop {
    if (b.cover > a.cover) { return b; }
    return a;
}

fn restingDrops(p: vec2f, amount: f32, time: f32) -> Drop {
    var best: Drop;
    best.cover = 0.0;
    for (var layer = 0; layer < 2; layer++) {
        // 26 cells a screen height for the tiny ones, 9 for the larger.
        let cells = select(26.0, 9.0, layer == 1);
        let cell = floor(p * cells);
        let h = hash3(cell + f32(layer) * 57.3);
        let g = hash3(cell * 1.31 + 7.7 + f32(layer) * 3.1);
        let share = select(0.55, 0.18, layer == 1);
        if (g.x > amount * share) { continue; }
        let period = 4.0 + 6.0 * h.z;
        let phase = fract(time / period + h.x);
        // Lands in a twentieth of a second, dries over the rest.
        let size = smoothstep(0.0, 0.01, phase) * sqrt(max(1.0 - phase, 0.0));
        let base = select(0.1 + 0.25 * g.y * g.y, 0.15 + 0.2 * g.y, layer == 1);
        let centre = (cell + vec2f(0.3) + 0.4 * h.xy) / cells;
        best = better(best, dropAt(p, centre, base * size / cells, 0.12, g.z));
    }
    return best;
}

fn runningDrops(p: vec2f, amount: f32, time: f32) -> Drop {
    var best: Drop;
    best.cover = 0.0;
    // Columns a fifth of a screen height wide.
    let columns = 5.0;
    let column = floor(p.x * columns);
    let width = 1.0 / columns;
    let h = hash3(vec2f(column, 3.7));
    let speed = 0.12 + 0.18 * h.y; // screen heights a second, on average
    // Each run is one trip down the screen and a little beyond, and a new
    // run of the column is its own drop (rehashed), so drops come and go.
    let t = time * speed + h.x * 7.0;
    let run = floor(t / 1.4);
    let r = hash3(vec2f(column, run) * 0.37 + 11.0);
    if (r.x > amount * 0.5) { return best; }
    let along = fract(t / 1.4) * 1.4; // 0 above the top, 1.4 below the bottom
    // Catching and letting go: progress that pauses, then hurries.
    let jerk = along - 0.035 * sin(along * 28.0 + r.y * 6.28);
    let y = jerk - 0.2;
    let x = (column + 0.5 + 0.18 * sin(y * 7.0 + r.z * 6.28) + 0.08 * sin(y * 23.0 + r.y * 3.0)) * width;
    let radius = width * (0.13 + 0.09 * r.y);
    best = dropAt(p, vec2f(x, y), radius, 0.08, r.z);

    // The trail: droplets left where it has been, smaller and drier the
    // further back.
    let behind = y - p.y;
    let trailLength = 0.22;
    if (behind > radius && behind < trailLength) {
        let spacing = radius * 1.1;
        let k = floor((behind - radius) / spacing);
        let dy = y - radius - (k + 0.5) * spacing;
        let dx = (column + 0.5 + 0.18 * sin(dy * 7.0 + r.z * 6.28) + 0.08 * sin(dy * 23.0 + r.y * 3.0)) * width;
        let q = hash3(vec2f(k, run) + column * 3.3);
        let fade = 1.0 - (behind / trailLength);
        let size = radius * (0.25 + 0.2 * q.x) * fade * step(0.35, q.y);
        best = better(best, dropAt(p, vec2f(dx + (q.z - 0.5) * radius * 0.6, dy), size, 0.1, q.z));
    }
    return best;
}

fn rainLens(uv: vec2f) -> Lens {
    var lens = Lens(vec2f(0.0), 1.0, 0.0, 0.0);
    let amount = post.splat.z;
    if (amount <= 0.0) { return lens; }
    let size = vec2f(textureDimensions(source));
    let aspect = size.x / size.y;
    let time = post.splat.w;
    // Screen heights, so the drops stay round on any screen.
    let p = vec2f(uv.x * aspect, uv.y);
    let drop = better(restingDrops(p, amount, time), runningDrops(p, amount, time));
    if (drop.cover <= 0.0) { return lens; }

    // The view through it: around its centre, flipped, at a third the size,
    // bending harder toward the edge, where it reaches well outside the drop.
    let r = length(drop.d);
    let centreUv = vec2f(drop.centre.x / aspect, drop.centre.y);
    let reach = 0.35 + 1.6 * r * r * r * r;
    let through = centreUv - drop.d * vec2f(drop.radius / aspect, drop.radius) * reach;
    lens.offset = (through - uv) * drop.cover;
    // A darker ring just inside the edge (light bent away), darkest at the
    // top and fading toward the bottom, where the light gathers instead.
    let ring = smoothstep(0.55, 0.85, r) * (1.0 - smoothstep(0.85, 1.05, r));
    let topDark = clamp(0.6 - 0.55 * drop.d.y, 0.0, 1.0);
    lens.shade = 1.0 - 0.38 * ring * topDark + 0.18 * smoothstep(0.1, 0.75, drop.d.y) * drop.cover;
    lens.blur = 3.0 * drop.cover;
    return lens;
}

fn splatLens(uv: vec2f) -> Lens {
    let water = waterDropsLens(uv);
    let rain = rainLens(uv);
    return Lens(water.offset + rain.offset, water.shade * rain.shade, water.glint + rain.glint,
        water.blur + rain.blur);
}

// Blood from the texture's red, painted over the finished picture, so it
// shows in the dark too. Thicker where the texture is brighter.
fn bloodOver(color: vec3f, uv: vec2f) -> vec3f {
    let amount = post.splat.x;
    if (amount <= 0.0) { return color; }
    let m = textureSampleLevel(bloodTexture, splatSampler, uv, 0.0).r;
    let blood = vec3f(0.32, 0.015, 0.01) * (0.55 + 0.7 * m);
    return mix(color, blood, clamp(m * 1.8, 0.0, 1.0) * amount * 0.9);
}

// ---- The PSX look ----------------------------------------------------------
//
// The world's shaders snap its vertices to the grid and map its textures
// without perspective (world.wgsl's psxSnap, chunkFaces.wgsl's affineUV).
// Here the picture is drawn on that grid, one read per cell, and in the
// PlayStation's 15-bit colour: each display value to 0..255, the GPU's
// 4x4 dither offset added, then the low three bits dropped (psx-spx, "GPU
// Dithering"). Last, after the tone mapper, the sRGB curve and the effects,
// so nothing after it smooths the steps; and FXAA is skipped (wgpuWorld).

// Where a pixel reads from: the centre of its cell of the grid.
fn psxCellUv(uv: vec2f) -> vec2f {
    if (post.psx.x == 0.0) { return uv; }
    let grid = post.psx.yz;
    return (floor(uv * grid) + 0.5) / grid;
}

// A cell's colour as the average of the HDR pixels whose centres are in it
// (2026-11-25), not the one pixel in its middle. A cell is 4.5 pixels at
// 1080 lines, so the middle pixel is one sample in about twenty, and what is
// thinner than a cell (the far turf's strands, a far flower) is hit or
// missed as the camera moves: it shimmered and blinked. The average is that
// many samples for nothing but the reads. Each pixel is weighted by
// 1 / (1 + its brightness after the exposure) (Karis), about the average of
// the tone-mapped pixels, so a speck of sky or sun does not light the whole
// cell. Every pixel of the cell reads the same, so the cell stays flat.
fn psxCellAverage(uv: vec2f) -> vec3f {
    let size = vec2f(textureDimensions(source));
    let grid = post.psx.yz;
    let cell = floor(uv * grid);
    // The pixels whose centres (i + 0.5) are in [cell, cell + 1) / grid.
    let first = vec2i(ceil(cell * size / grid - 0.5));
    let last = vec2i(ceil((cell + 1.0) * size / grid - 0.5)) - 1;
    let top = vec2i(size) - 1;
    var sum = vec3f(0.0);
    var weights = 0.0;
    for (var y = first.y; y <= min(last.y, first.y + 7); y++) {
        for (var x = first.x; x <= min(last.x, first.x + 7); x++) {
            let c = textureLoad(source, clamp(vec2i(x, y), vec2i(0), top), 0).rgb;
            let weight = 1.0 / (1.0 + max(max(c.r, c.g), c.b) * post.grade.x);
            sum += c * weight;
            weights += weight;
        }
    }
    if (weights <= 0.0) { return textureSampleLevel(source, sourceSampler, uv, 0.0).rgb; }
    return sum / weights;
}

fn psxColour(color: vec3f, uv: vec2f) -> vec3f {
    // The GPU's dither offsets, by the cell's place in a 4x4 block (row by
    // row, y then x).
    var dither = array<f32, 16>(
        -4.0,  0.0, -3.0,  1.0,
         2.0, -2.0,  3.0, -1.0,
        -3.0,  1.0, -4.0,  0.0,
         3.0, -1.0,  2.0, -2.0);
    // Indoors (w past halfway) the low two bits only, 18-bit colour, with
    // the dither halved to match: lighter, still stepped.
    let indoors = post.psx.w > 0.5;
    let step = select(8.0, 4.0, indoors);
    let cell = vec2u(floor(uv * post.psx.yz));
    let offset = dither[(cell.y & 3u) * 4u + (cell.x & 3u)] * step / 8.0;
    let eightBit = clamp(round(color * 255.0) + offset, vec3f(0.0), vec3f(255.0));
    return floor(eightBit / step) / (256.0 / step - 1.0);
}

// ---- Seeing through the haze ----------------------------------------------
//
// The world's distance haze, as chunkFaces.wgsl's computeFog and
// horizonFogAmount have it (keep the three alike): how much of a surface's
// own color is left at `distance` blocks and `height` in the world, the
// rest the sky's color behind it (applyFog's mix). The weather's fog is
// not undone (it is white, and hides hues rather than moving them).
fn hazeHorizon(distance: f32) -> f32 {
    let end = post.horizonFog.x;
    let start = min(post.horizonFog.y, end - 1.0);
    let t = clamp((distance - start) / (end - start), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

fn hazeKeep(distance: f32, height: f32) -> f32 {
    let rain = post.fogParams.w;
    let density = post.fogParams.y * (1.0 - rain * 0.115);
    let airDensity = max(height / 10.0, 6.0);
    let eyeBrightnessSmooth = 120.0;
    var near = 1.0;
    if (density > 0.0) {
        let d = pow(distance * 0.8, 0.85);
        let thick = mix(airDensity, 6.0, rain);
        let tmult = rain;
        let haze = (2.625 + rain * 3.4) / exp(-60.0 / 10.0 / density) * exp(-airDensity / density)
            * (1.0 - exp(-pow(d, 2.712) * thick / density / (6000.0 - tmult * tmult * 2000.0) / 13.0)) / thick;
        near = 1.0 - pow(clamp(haze, 0.0, 1.0), 1.0 - rain * 0.63)
            * clamp((eyeBrightnessSmooth / 255.0 - 2.0 / 16.0) * 4.0, 0.0, 1.0);
    }
    return (1.0 - hazeHorizon(distance)) * near;
}

// The HDR color to display values, as fs_toneMap takes the scene: exposure
// (and the lens's shade), the color correction, GL's adjustments, the
// tone mapper, the sRGB curve.
fn toDisplayValues(hdr: vec3f, shade: f32) -> vec3f {
    return toDisplay(tonemap(adjustColor(colorCorrect(hdr * post.grade.x * shade))));
}

// The pixel at uv without the haze, and the sky's color behind it, as
// display values (gradeLook's Haze). The haze mixed the world's color
// toward the sky's by 1 - keep, so the world's own is the sky's plus the
// difference over keep; where the haze kept little (the far fog's edge,
// keep below 0.1), only part of it is undone, so as not to blow up the
// last bits of noise into a color.
fn hazeAt(uv: vec2f, scene: vec3f, shade: f32) -> Haze {
    var haze: Haze;
    haze.keep = 1.0;
    haze.on = false;
    haze.clear = vec3f(0.0);
    haze.sky = vec3f(0.0);
    if (post.haze.x < 0.5) { return haze; }
    let depthSize = vec2i(textureDimensions(sceneDepth));
    let depth = textureLoad(sceneDepth, clamp(vec2i(uv * vec2f(depthSize)), vec2i(0), depthSize - 1), 0);
    // The sky is not behind haze.
    if (depth >= 1.0) { return haze; }
    let clip = post.inverseViewProjection * vec4f(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
    let relative = clip.xyz / clip.w;
    let keep = hazeKeep(length(relative), post.haze.y + relative.y);
    if (keep >= 0.999) { return haze; }
    let skySize = vec2i(textureDimensions(skyColor));
    let sky = textureLoad(skyColor, clamp(vec2i(uv * vec2f(skySize)), vec2i(0), skySize - 1), 0).rgb;
    let clear = max(sky + (scene - sky) / max(keep, 0.1), vec3f(0.0));
    haze.keep = keep;
    haze.on = true;
    haze.clear = toDisplayValues(clear, shade);
    haze.sky = toDisplayValues(sky, shade);
    return haze;
}

@fragment
fn fs_toneMap(in: PostOutput) -> @location(0) vec4f {
    let psx = post.psx.x != 0.0;
    let uv = psxCellUv(in.uv);
    let lens = splatLens(uv);
    // The PSX cells averaged, unless an effect moves or blurs the picture
    // (a drop on the screen, the blur, the double vision): those read
    // around the cell already.
    let effectsStill = all(lens.offset == vec2f(0.0)) && lens.blur <= 0.0 && post.scene.x <= 0.0
        && post.scene.y <= 0.0 && all(post.scene.zw == vec2f(0.0));
    var scene: vec3f;
    if (psx && post.look.y > 0.5 && effectsStill) {
        scene = psxCellAverage(uv);
    } else {
        let sampleUv = clamp(uv + lens.offset, vec2f(0.0), vec2f(1.0));
        scene = sceneColor(sampleUv, lens.blur);
        // Chromatic aberration: red pushed out and blue pulled in, by the
        // square of the distance from the centre (AcerolaFX's falloff
        // squared), in pixels so it is round on a wide screen: at 1, 12
        // pixels at the corners at 1080 lines, none in the middle. Each is
        // spread over three reads along the way, as a lens spreads each
        // colour, so the fringe is soft rather than a copy.
        if (post.finish.y > 0.0) {
            let size = vec2f(textureDimensions(source));
            let fromCentre = (sampleUv - 0.5) * size;
            let reach = dot(fromCentre, fromCentre) / dot(0.5 * size, 0.5 * size);
            let shift = fromCentre / max(length(fromCentre), 1e-3) * reach
                * post.finish.y * 12.0 * size.y / 1080.0 / size;
            var red = 0.0;
            var blue = 0.0;
            for (var k = 1; k <= 3; k++) {
                let along = f32(k) / 3.0;
                red += sceneColor(clamp(sampleUv + shift * along, vec2f(0.0), vec2f(1.0)), lens.blur).r;
                blue += sceneColor(clamp(sampleUv - shift * along, vec2f(0.0), vec2f(1.0)), lens.blur).b;
            }
            scene.r = red / 3.0;
            scene.b = blue / 3.0;
        }
    }
    var color = scene * post.grade.x * lens.shade;
    color = colorCorrect(color);
    color = adjustColor(color);
    color = tonemap(color);
    color = toDisplay(color);
    var halation = 0.0;
    if (post.film.y > 0.0 && !psx) { halation = halationFringe(uv, scene); }
    color = gradeLook(color, halation, hazeAt(uv, scene, lens.shade));
    color = screenEffects(color, uv);
    color = bloodOver(color, uv) + vec3f(lens.glint);
    // Film grain: soft grey specks, a new pattern 24 times a second (film's
    // rate), by tone: the shadows' weight L(1-L)^3 peaks at 0.25, the
    // midtones' 4L(1-L) at 0.5, the highlights' L^3(1-L) at 0.75, each
    // scaled to peak at 1, none on pure black or white. At 1 (midtones
    // alone, the default) a mid grey's specks spread about 0.035 (9 of 255).
    if (post.finish.z > 0.0) {
        let tick = f32(u32(post.splat.w * 24.0) % 64u);
        let luma = clamp(dot(color, lumaWeights), 0.0, 1.0);
        let dark = 1.0 - luma;
        let tone = post.grainTone.x * luma * dark * dark * dark * (256.0 / 27.0)
            + post.grainTone.y * 4.0 * luma * dark
            + post.grainTone.z * luma * luma * luma * dark * (256.0 / 27.0);
        color += vec3f(grainNoise(in.position.xy, tick, max(post.grainTone.w, 1.0)) * post.finish.z * 0.22 * tone);
    }
    // The dither against banding, unless the PSX look's own is coming.
    if (!psx) { color += (1.0 / 255.0) * gradientNoise(in.position.xy) - (0.5 / 255.0); }
    color = clamp(color, vec3f(0.0), vec3f(1.0));
    color = applyVignette(color, uv * vec2f(textureDimensions(source)), post.boost.z);
    if (psx) { color = psxColour(color, in.uv); }
    return vec4f(color, 1.0);
}

// ---- FXAA (fxaa.frag) -----------------------------------------------------

fn lumaSqr(color: vec3f) -> f32 {
    return sqrt(dot(color, vec3f(0.299, 0.587, 0.114)));
}

fn fetch(uv: vec2f) -> vec3f {
    return textureSampleLevel(source, sourceSampler, uv, 0.0).rgb;
}

// GL's quality(i): bigger steps the further the search goes.
fn quality(i: i32) -> f32 {
    if (i < 5) { return 1.0; }
    if (i >= 5 + 8) { return 8.0; }
    var r = array<f32, 8>(1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 6.0, 7.0);
    return r[i - 5];
}

const edgeMinThreshold = 0.028;
const edgeDarkThreshold = 0.125;
const iterations = 12;
const qualityMultiplier = 0.8;
const subpixelQuality = 0.95;

// FXAA's color at uv.
fn fxaaColor(uv: vec2f) -> vec3f {
    let colorCenter = fetch(uv);
    let lumaCenter = lumaSqr(colorCenter);

    // GL's "down" is ivec2(0, -1), toward its bottom row; this image is
    // top-first, so the same offset is one row up. The filter treats both
    // directions alike, so it only mirrors which side is called which.
    let lumaDown = lumaSqr(textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(0, -1)).rgb);
    let lumaUp = lumaSqr(textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(0, 1)).rgb);
    let lumaLeft = lumaSqr(textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(-1, 0)).rgb);
    let lumaRight = lumaSqr(textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(1, 0)).rgb);

    let lumaMin = min(lumaCenter, min(min(lumaDown, lumaUp), min(lumaLeft, lumaRight)));
    let lumaMax = max(lumaCenter, max(max(lumaDown, lumaUp), max(lumaLeft, lumaRight)));
    let lumaRange = lumaMax - lumaMin;

    // Not an edge (or too dark to tell): the pixel as it is.
    if (lumaRange < max(edgeMinThreshold, lumaMax * edgeDarkThreshold)) {
        return colorCenter;
    }

    let lumaDownLeft = lumaSqr(textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(-1, -1)).rgb);
    let lumaUpRight = lumaSqr(textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(1, 1)).rgb);
    let lumaUpLeft = lumaSqr(textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(-1, 1)).rgb);
    let lumaDownRight = lumaSqr(textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(1, -1)).rgb);

    let lumaDownUp = lumaDown + lumaUp;
    let lumaLeftRight = lumaLeft + lumaRight;
    let lumaLeftCorners = lumaDownLeft + lumaUpLeft;
    let lumaDownCorners = lumaDownLeft + lumaDownRight;
    let lumaRightCorners = lumaDownRight + lumaUpRight;
    let lumaUpCorners = lumaUpRight + lumaUpLeft;

    let edgeHorizontal = abs(-2.0 * lumaLeft + lumaLeftCorners) + abs(-2.0 * lumaCenter + lumaDownUp) * 2.0
        + abs(-2.0 * lumaRight + lumaRightCorners);
    let edgeVertical = abs(-2.0 * lumaUp + lumaUpCorners) + abs(-2.0 * lumaCenter + lumaLeftRight) * 2.0
        + abs(-2.0 * lumaDown + lumaDownCorners);
    let isHorizontal = edgeHorizontal >= edgeVertical;

    let luma1 = select(lumaLeft, lumaDown, isHorizontal);
    let luma2 = select(lumaRight, lumaUp, isHorizontal);
    let gradient1 = luma1 - lumaCenter;
    let gradient2 = luma2 - lumaCenter;
    let is1Steepest = abs(gradient1) >= abs(gradient2);
    let gradientScaled = 0.25 * max(abs(gradient1), abs(gradient2));

    let inverseScreenSize = 1.0 / vec2f(textureDimensions(source));
    var stepLength = select(inverseScreenSize.x, inverseScreenSize.y, isHorizontal);
    var lumaLocalAverage = 0.0;
    if (is1Steepest) {
        stepLength = -stepLength;
        lumaLocalAverage = 0.5 * (luma1 + lumaCenter);
    } else {
        lumaLocalAverage = 0.5 * (luma2 + lumaCenter);
    }

    // Half a pixel toward the edge, then search along it both ways.
    var currentUv = uv;
    if (isHorizontal) { currentUv.y += stepLength * 0.5; } else { currentUv.x += stepLength * 0.5; }
    let offset = select(vec2f(0.0, inverseScreenSize.y), vec2f(inverseScreenSize.x, 0.0), isHorizontal);
    var uv1 = currentUv - offset;
    var uv2 = currentUv + offset;

    var lumaEnd1 = lumaSqr(fetch(uv1)) - lumaLocalAverage;
    var lumaEnd2 = lumaSqr(fetch(uv2)) - lumaLocalAverage;
    var reached1 = abs(lumaEnd1) >= gradientScaled;
    var reached2 = abs(lumaEnd2) >= gradientScaled;
    var reachedBoth = reached1 && reached2;
    if (!reached1) { uv1 -= offset; }
    if (!reached2) { uv2 += offset; }

    if (!reachedBoth) {
        for (var i = 0; i < iterations; i++) {
            if (!reached1) { lumaEnd1 = lumaSqr(fetch(uv1)) - lumaLocalAverage; }
            if (!reached2) { lumaEnd2 = lumaSqr(fetch(uv2)) - lumaLocalAverage; }
            reached1 = abs(lumaEnd1) >= gradientScaled;
            reached2 = abs(lumaEnd2) >= gradientScaled;
            reachedBoth = reached1 && reached2;
            if (!reached1) { uv1 -= offset * quality(i) * qualityMultiplier; }
            if (!reached2) { uv2 += offset * quality(i) * qualityMultiplier; }
            if (reachedBoth) { break; }
        }
    }

    let distance1 = select(uv.y - uv1.y, uv.x - uv1.x, isHorizontal);
    let distance2 = select(uv2.y - uv.y, uv2.x - uv.x, isHorizontal);
    let isDirection1 = distance1 < distance2;
    let distanceFinal = min(distance1, distance2);
    let edgeThickness = distance1 + distance2;
    let pixelOffset = -distanceFinal / edgeThickness + 0.5;

    let isLumaCenterSmaller = lumaCenter < lumaLocalAverage;
    let correctVariation = (select(lumaEnd2, lumaEnd1, isDirection1) < 0.0) != isLumaCenterSmaller;
    var finalOffset = select(0.0, pixelOffset, correctVariation);

    // Sub-pixel aliasing: from the 3x3 average against the center.
    let lumaAverage = (1.0 / 12.0) * (2.0 * (lumaDownUp + lumaLeftRight) + lumaLeftCorners + lumaRightCorners);
    let subPixelOffset1 = clamp(abs(lumaAverage - lumaCenter) / lumaRange, 0.0, 1.0);
    let subPixelOffset2 = (-2.0 * subPixelOffset1 + 3.0) * subPixelOffset1 * subPixelOffset1;
    let subPixelOffsetFinal = subPixelOffset2 * subPixelOffset2 * subpixelQuality;
    finalOffset = max(finalOffset, subPixelOffsetFinal);

    var finalUv = uv;
    if (isHorizontal) { finalUv.y += finalOffset * stepLength; } else { finalUv.x += finalOffset * stepLength; }
    return fetch(finalUv);
}

// ---- Sharpening (AcerolaFX's Adaptive sharpness: AMD's CAS, MIT) -----------

// (The offsets must be constants, so each read is written out.)
// Each pixel pushed away from its four neighbours, by less where the 3x3
// around it already has strong contrast (so edges don't ring). `center` is
// the pixel after FXAA; the neighbourhood is read before it. Up to 1 the
// amount is CAS's own (its strongest at 1); past it the difference CAS
// makes is scaled up, to twice at 2 (CAS's weighting still holds it back
// on strong edges).
fn casSharpen(uv: vec2f, center: vec3f, amount: f32) -> vec3f {
    let a = textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(-1, -1)).rgb;
    let b = textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(0, -1)).rgb;
    let c = textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(1, -1)).rgb;
    let d = textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(-1, 0)).rgb;
    let e = textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(0, 0)).rgb;
    let f = textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(1, 0)).rgb;
    let g = textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(-1, 1)).rgb;
    let h = textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(0, 1)).rgb;
    let i = textureSampleLevel(source, sourceSampler, uv, 0.0, vec2i(1, 1)).rgb;
    var minRgb = min(min(min(d, e), min(f, b)), h);
    let minRgb2 = min(min(min(minRgb, a), min(c, g)), i);
    minRgb += minRgb2;
    var maxRgb = max(max(max(d, e), max(f, b)), h);
    let maxRgb2 = max(max(max(maxRgb, a), max(c, g)), i);
    maxRgb += maxRgb2;
    let amp = sqrt(clamp(min(minRgb, vec3f(2.0) - maxRgb) / max(maxRgb, vec3f(1e-5)), vec3f(0.0), vec3f(1.0)));
    // CAS's strongest is -1/5.
    let lobe = min(amount, 1.0);
    let w = amp * (-lobe / mix(8.0, 5.0, lobe));
    let sharpened = ((b + d + f + h) * w + center) / (vec3f(1.0) + 4.0 * w);
    return clamp(center + (sharpened - center) * max(amount, 1.0), vec3f(0.0), vec3f(1.0));
}

// The distance along the view of a depth (perspectiveRH_ZO's 0..1), as
// dof.wgsl's viewDistance.
fn viewDistance(d: f32) -> f32 {
    let n = post.planes.x;
    let f = post.planes.y;
    return n * f / max(f - d * (f - n), 1e-6);
}

// The sharpening's strength at a pixel: the near strength up to
// sharpen.z blocks from the camera, the far one from sharpen.w (and the
// sky), a smoothstep between so no line shows in the world. Judged by the
// nearest depth in the 3x3 around the pixel: the TAA's jitter moves the
// depth under half a pixel each frame, so an outline pixel's own depth
// flips between the near thing and what is behind it, and its strength
// would flicker; the nearest holds it to the near thing's.
// The hand and the held item (nearer than 1.5 blocks, as dof.wgsl takes
// them) get at most handSharpen, fading to the full strength by 2.5 blocks
// (so a wall the player stands against shows no line): their few big texels
// gain nothing, and sharpened hard their flat faces show the TAA's fine
// noise as stripes.
const handSharpen = 0.5;
fn sharpenStrength(uv: vec2f) -> f32 {
    let nearStrength = post.sharpen.x;
    let farStrength = post.sharpen.y;
    if (nearStrength == farStrength && nearStrength <= handSharpen) { return nearStrength; }
    let size = vec2i(textureDimensions(sceneDepth));
    let top = size - 1;
    let centre = clamp(vec2i(uv * vec2f(size)), vec2i(0), top);
    var nearest = 1.0;
    for (var y = -1; y <= 1; y++) {
        for (var x = -1; x <= 1; x++) {
            nearest = min(nearest, textureLoad(sceneDepth, clamp(centre + vec2i(x, y), vec2i(0), top), 0));
        }
    }
    let z = viewDistance(nearest);
    let fade = smoothstep(post.sharpen.z, max(post.sharpen.w, post.sharpen.z + 0.01), z);
    let strength = mix(nearStrength, farStrength, fade);
    return mix(min(strength, handSharpen), strength, smoothstep(1.5, 2.5, z));
}

// The last pass: FXAA when it is on, then the sharpening when that is.
@fragment
fn fs_fxaa(in: PostOutput) -> @location(0) vec4f {
    var color: vec3f;
    if (post.finish.w > 0.5) { color = fxaaColor(in.uv); } else { color = fetch(in.uv); }
    if (post.finish.x > 0.5) {
        let amount = sharpenStrength(in.uv);
        if (amount > 0.0) { color = casSharpen(in.uv, color, amount); }
    }
    return vec4f(color, 1.0);
}
