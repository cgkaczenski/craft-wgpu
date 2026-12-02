// The grass: the generated blades (vs_blade), the card bush (vs_bush) and
// the shells (vs_shell, fs_shell), with the helpers the chunk faces share
// with them (the hand-off to the tall-grass sprites, the ground tint, the
// root fade, the far cards' colour). Roadmap G1 moved it out of
// chunkFaces.wgsl, which includes it where it stood, so that a grass-only
// project can include the same file.
//
// Not a module of its own yet: it is pasted into chunkFaces.wgsl and uses
// what that file and its includes declare before and after it.
//  - world.wgsl: the Uniforms `u` (grass, bush, grassFar, grassSwitches,
//    shell*, positionInt/positionFloat, viewProjection, view,
//    shadowMatrices, animation), psxSnap, toLinear, fromLinear, packNormal.
//  - chunkFaces.wgsl: VertexOutput, the corner tables (vertexUV,
//    bushAtlasUV, vertexColor, textureLayers, layerMask, stripToCorner),
//    blockTextures and blockSampler, faceUV, the face flags
//    (bladeGroundFlag, tuftAboveFlag, plantSpriteFlag), and for fs_shell:
//    Texels, shade, reflectSurface, applyFog and GBuffer.
//  - lighting.wgsl: lobeView; heldLight.wgsl: bayer4.
//  - Its own bind group 2: the grass's cells (Renderer's grassCellsInView).
// And chunkFaces.wgsl calls back into it: faceVertex (bladeSpriteShare,
// bladeShadowShare, bladeHash, grassSwitch), shade (farGrassColour,
// grassGroundTint, grassRootFade, bladeGroundShadeOf, shellGround) and
// fs_main (spriteDissolved, bladeDissolved). See docs/roadmap.md, G1.

// ---- Grass blades -----------------------------------------------------------
// Real blades of grass near the camera: tufts where tall grass grows (whose
// sprites give way to them here, faceVertex), and short grass on every bare
// grass top. One instance per
// cell, a block the blades stand in (Renderer's grassCellsInView), packed as:
//   xyz  the block, in world blocks (the blades stand on its floor, y - 0.5)
//   w    bits 0-7 the light byte, 8-18 the texture index of the tall
//        grass's sprite (each blade takes a texel of it), 19 a tuft,
//        20-21 its band of distance (0 near, 2 far)
// A cell's blades are one strip, each blade's first and last vertex doubled
// to join it to the next with triangles of no area. A blade is
// bladeBandSegments segments, narrowing to a point; where it stands, its
// height, width, turn, lean and texel come from its cell and number, so it
// is the same every frame.
//
// What makes a field of them read as grass rather than spikes:
//  - Many blades: bladeTuftCount in a tuft, u.grass.w in a clump, spread
//    evenly, and as many at every distance.
//  - Patches: a noise across the world makes the grass taller and greener
//    here, with more clumps; shorter and drier there, with few (bladeNoise).
//  - Colour and light as the sprite's, so the two can't be told apart
//    where one gives way to the other: each blade is one texel of the
//    sprite's own picture, lit with a sprite face's normal, and its colour
//    from root to tip follows the picture's rows (bladeAlbedo).
//  - Wind: gusts of noise rolling downwind, bending a blade more toward its
//    tip, and a flutter of its own.
// It is lit by fs_main like a block's face. Toward the edge of u.grass.x
// the blades thin out a texel-high piece at a time (bladeDissolved) as the
// sprite's texels come back (faceVertex); a clump, which has no sprite,
// thins out there too.

@group(2) @binding(0) var<storage, read> grassCells: array<vec4i>;

// Roadmap G1: each grass technique switched on its own (u.grassSwitches.x,
// wgpuWorld's GrassTechniques). All on is the game.
const grassSwitchGroundTint = 1u;   // grassGroundTint
const grassSwitchRootFade = 2u;     // grassRootFade
const grassSwitchGroundShade = 4u;  // bladeGroundShaded
const grassSwitchTuftJitter = 8u;   // a tuft off its block's middle and wider (faceVertex, bushVertex)
const grassSwitchFarCards = 16u;    // the chunks' tall-grass sprites (faceVertex)
const grassSwitchFarRecolour = 32u; // farGrassColour
const grassSwitchWideCopies = 64u;  // roadmap P5: a bare top's copies fewer and wider far out (bushVertex)
const grassSwitchSway = 128u;       // roadmap F6: the wind on the grass (bladeVertex; animatedCorner's bush and sprites)
const grassSwitchCurved = 256u;     // roadmap G3: the blades as curves, in clumps (bladeVertex, sunFacing)
const grassSwitchBladeColour = 512u; // roadmap M1: the blades' colour root to tip, clump hues, dry blades (bladeColour)
const grassSwitchBladeShapes = 1024u; // roadmap M2: the curved blades' kinds, drawn in Blender (bladeVertex, bladeColour)
const grassSwitchBladeLight = 2048u; // roadmap M3: the sun through the curved blades, and their sheen (bladeVertex, bladeLight)
const grassSwitchClumpShade = 4096u; // roadmap M5: the ground's shade follows the clumps, not a dither (bladeGroundShadeOf)
const grassSwitchFlowers = 8192u;   // roadmap M6: flowers and seed heads among the blades (flowerVertex, flowerColour)
const grassSwitchBladeCards = 16384u; // roadmap M7: the far cards pictured from the curved blades (bladeCardFace, bladeColour, sunFacing)
const grassSwitchSteadyBlades = 32768u; // a cell's curved blades the same at every distance (curvedCount)
const grassSwitchFarPaint = 65536u;  // the far grass painted on the ground past the blades (farPaintShare, farPaintColour)
// (131072 is the turf, wgpuWorld's bits.)
const grassSwitchGroundFade = 262144u; // the ground under the blades darkened less seen from above (groundShadeKept)
fn grassSwitch(bit: u32) -> bool { return (u32(u.grassSwitches.x) & bit) != 0u; }

// Roadmap M2: the blade kinds' table (bladeShapeTable and the rest),
// generated by tools/blender/blade_profiles.py.
#include "grassBladeShapes.wgsl"

// A tuft's blades at most, and its blade's segments in each band; a clump's
// blade's segments (wgpuWorld's grassTuftBlades, grassTuftSegments and
// grassClumpSegments: keep them alike). u.grass.w is a clump's blades at
// most.
const bladeTuftCount = 32.0;
const bladeTuftSegments = array<u32, 4>(4u, 3u, 2u, 2u);
const bladeClumpSegments = 3u;
const bladeHidden = vec4f(0.0, 0.0, 2.0, 1.0); // beyond the far plane: clipped

// Roadmap G3, the curved blades: a cell's blades and a blade's segments by
// band, a tuft's and a bare top's (wgpuWorld's grassCurvedTuftBlades,
// grassCurvedClumpBlades, grassCurvedTuftSegments and
// grassCurvedClumpSegments: keep them alike). A band draws its first count.
const curvedTuftCount = vec4f(64.0, 48.0, 32.0, 20.0);
const curvedClumpCount = vec4f(80.0, 48.0, 24.0, 12.0);
const curvedTuftSegments = array<u32, 4>(5u, 4u, 3u, 2u);
const curvedClumpSegments = array<u32, 4>(4u, 3u, 2u, 2u);

// How many curved blades a cell keeps `away` blocks from the camera.
//   Steady (the default since 2026-11-24, grassSwitchSteadyBlades): the
// nearest band's count at every distance, as the straight blades and the
// flowers keep theirs. A cell never gains a blade as the camera comes
// closer: thinned, the blades it gained grew up out of the ground in front
// of the player, which the user saw as the grass growing.
//   Thinned (the Grass blade count setting's THIN FAR): each band's count
// at its start, falling to the next band's at the next start (wgpuWorld's
// grassBandStart: 0, 0.38, 0.62, 0.72 of the reach), so a cell loses its
// blades one at a time as the camera leaves it, never a band's worth at
// once; the last one shrinks away.
fn curvedCount(away: f32, tuft: bool) -> f32 {
    let c = select(curvedClumpCount, curvedTuftCount, tuft);
    if (grassSwitch(grassSwitchSteadyBlades)) { return c.x; }
    let s = away / max(u.grass.x, 0.001);
    if (s < 0.38) { return mix(c.x, c.y, s / 0.38); }
    if (s < 0.62) { return mix(c.y, c.z, (s - 0.38) / 0.24); }
    if (s < 0.72) { return mix(c.z, c.w, (s - 0.62) / 0.1); }
    return c.w;
}

// The clumps the curved blades grow in, as Ghost of Tsushima's do: the
// ground cut into cells around points of a jittered grid (each blade
// belongs to the nearest point), a clump's blades sharing its lean, its
// height and its shade. The points are this far apart, in blocks, so a
// block holds one or two clumps' worth and they cross the blocks' edges.
const curvedClumpSpacing = 0.6;

struct BladeClump {
    centre: vec2f, // in the world, xz
    r: vec4f,      // its own random numbers, 0..1
    hue: f32,      // roadmap M1: its shift of colour, 0..1 (bladeColour)
    kind: f32,     // roadmap M2: picks its main kind of blade, 0..1 (bladeVertex)
};

fn bladeClumpAt(world: vec2f) -> BladeClump {
    let g = world / curvedClumpSpacing;
    let c = vec2i(floor(g));
    var best = 1e9;
    var id = c;
    var centre = vec2f(0.0);
    for (var dz = -1; dz <= 1; dz++) {
        for (var dx = -1; dx <= 1; dx++) {
            let k = c + vec2i(dx, dz);
            let p = vec2f(k) + 0.1 + 0.8 * vec2f(bladeLattice(k), bladeLattice(k + vec2i(7919, 3301)));
            let d = dot(p - g, p - g);
            if (d < best) {
                best = d;
                id = k;
                centre = p;
            }
        }
    }
    var out: BladeClump;
    out.centre = centre * curvedClumpSpacing;
    out.r = bladeHash(vec3i(id.x, 40503, id.y), 0u);
    let more = bladeHash(vec3i(id.x, 40503, id.y), 1u);
    out.hue = more.x;
    out.kind = more.y;
    return out;
}

fn bladeHash(p: vec3i, i: u32) -> vec4f {
    var h = bitcast<u32>(p.x) * 0x8da6b343u ^ bitcast<u32>(p.y) * 0xcb1ab31fu ^ bitcast<u32>(p.z) * 0xd8163841u
        ^ i * 0x9e3779b9u;
    var r: vec4f;
    for (var k = 0; k < 4; k++) {
        h = (h ^ (h >> 16u)) * 0x7feb352du;
        h = (h ^ (h >> 15u)) * 0x846ca68bu;
        h = h ^ (h >> 16u);
        r[k] = f32(h >> 8u) / 16777216.0;
    }
    return r;
}

// Smooth noise across the world, 0..1: a value at every whole point, eased
// between them.
fn bladeLattice(p: vec2i) -> f32 {
    var h = bitcast<u32>(p.x) * 0x8da6b343u ^ bitcast<u32>(p.y) * 0xd8163841u;
    h = (h ^ (h >> 16u)) * 0x7feb352du;
    h = (h ^ (h >> 15u)) * 0x846ca68bu;
    return f32((h ^ (h >> 16u)) >> 8u) / 16777216.0;
}
fn bladeNoise(p: vec2f) -> f32 {
    let cell = floor(p);
    let f = p - cell;
    let e = f * f * (3.0 - 2.0 * f);
    let c = vec2i(cell);
    return mix(mix(bladeLattice(c), bladeLattice(c + vec2i(1, 0)), e.x),
        mix(bladeLattice(c + vec2i(0, 1)), bladeLattice(c + vec2i(1, 1)), e.x), e.y);
}

// The patches, 0..1 across the world.
fn bladePatch(world: vec2f) -> f32 {
    return 0.65 * bladeNoise(world * 0.19) + 0.35 * bladeNoise(world * 0.53 + vec2f(31.7, 11.3));
}

// Where the blades give way to the tall grass's sprites, toward the edge of
// the reach: how much of the sprite shows `away` blocks from the camera, 0
// to 1. The blades show as much less. Every blade is there at every
// distance short of that: a cell never gains or loses blades as the camera
// moves, which is seen as grass growing and dying back (Renderer's
// grassCellsInView draws the same count in every band).
//   Roadmap M8, the bands: a tuft's blades give way to the far cards
// nearer, from u.grassBands.x to u.grassBands.y of the reach (24 to 29.5
// blocks; the tufts' blades are not drawn in the bands past it,
// wgpuWorld's groupDrawsBlades), so the curved blades are drawn only where
// a card's texel would be seen to be coarser than they are.
// The bare tops' short grass has no card to give way to: it keeps its
// blades out to the old hand-over (bladeBareShare).
fn bladeSpriteShare(away: f32) -> f32 {
    if (u.grassBands.y > 0.0) { return smoothstep(u.grass.x * u.grassBands.x, u.grass.x * u.grassBands.y, away); }
    return bladeBareShare(away);
}
fn bladeBareShare(away: f32) -> f32 {
    return smoothstep(u.grass.x * 0.62, u.grass.x * 0.95, away);
}
// A cell's share: a tuft's (bladeSpriteShare) or a bare top's.
fn bladeCellShare(away: f32, tuft: bool) -> f32 {
    return select(bladeBareShare(away), bladeSpriteShare(away), tuft);
}

// The Grass bench's far-card tuning (2026-12-01, u.farCardTune): a tuft's
// hand-over moved nearer or farther by its own hash (by its column, so its
// blades and its card agree), up to u.farCardTune[1].w blocks.
fn tuftHandOverShift(cell: vec3i) -> f32 {
    let spread = u.farCardTune[1].w;
    if (spread <= 0.0) { return 0.0; }
    return (bladeHash(vec3i(cell.x, 0, cell.z), 6203u).x * 2.0 - 1.0) * spread;
}
// How far a tuft's far card has come in, `away` blocks out: its own
// from-to when tuned (u.farCardTune[2].xy), else as its blades go.
fn tuftCardShare(away: f32, cell: vec3i) -> f32 {
    let t = u.farCardTune[2];
    let a = away + tuftHandOverShift(cell);
    if (t.x < 0.0) { return bladeSpriteShare(a); }
    return smoothstep(t.x, t.y, a);
}
// How far a tuft's blades and near bush have gone: u.farCardTune[2].zw
// when tuned, else as before.
fn tuftBladesGone(away: f32, cell: vec3i) -> f32 {
    let t = u.farCardTune[2];
    let a = away + tuftHandOverShift(cell);
    if (t.z < 0.0) { return bladeSpriteShare(a); }
    return smoothstep(t.z, t.w, a);
}

// A blade giving way to its sprite: whether this piece of it has gone yet.
// A piece is a texel high (16 to a block, the sprite's own grain), and each
// has its own turn, the same on every frame: the blade is not seen to
// shrink or to vanish at once, it thins out as the sprite's texels fill in
// (spriteDissolved). in.blade.z is how much has gone, in.blade.w the blade.
fn bladeDissolved(in: VertexOutput) -> bool {
    if (in.blade.x <= 0.0 || in.blade.z <= 0.0) { return false; }
    let piece = vec2f(floor((in.inBlock.y + 0.5) * 16.0), floor(in.blade.w * 1024.0));
    return fract(sin(dot(piece, vec2f(12.9898, 78.233))) * 43758.5453) < in.blade.z;
}

// A tall-grass sprite giving way to blades: whether this texel of it has
// gone yet. Each texel has its own turn, the same on every frame.
fn spriteDissolved(in: VertexOutput) -> bool {
    if (in.blade.x != 0.0 || in.blade.y <= 0.0) { return false; }
    let texel = floor(faceUV(in) * 16.0) + vec2f(in.blockPos.xz) * 17.0 + f32(in.blockPos.y) * 5.0;
    return fract(sin(dot(texel, vec2f(12.9898, 78.233))) * 43758.5453) < in.blade.y;
}

// The ground under the blades: how much of it their roots and the shade of
// them cover, 0..1, where a tuft stands (most of its block) and where short
// grass does (the whole top, out to where the next block's grass meets it),
// a little more in the lush patches. Shown in whole texels: by the clumps
// (bladeGroundShadeOf, roadmap M5), or as a dither (bladeGroundShaded),
// darker or not, as the held light's bands are.
// How much of the ground's darkening under the grass (its shade and the
// roots' colour) is kept, 1..0, by how high the eye is above this ground
// (2026-12-01, the Grass ground setting). Standing in the grass the ground
// shows between the blades side on, and its shade gives them depth. From
// above it is most of what is seen, and the blades' area read as a dark
// circle round the player, its edge moving with them, against the turf past
// it (the user's video, 30 blocks up over the test2 lawn). All of it up to
// groundFadeFrom blocks above, none past groundFadeTo.
const groundFadeFrom = 3.0;
const groundFadeTo = 12.0;
fn groundShadeKept(in: VertexOutput) -> f32 {
    if (!grassSwitch(grassSwitchGroundFade)) { return 1.0; }
    return 1.0 - smoothstep(groundFadeFrom, groundFadeTo, -in.relative.y);
}

fn bladeGroundCover(in: VertexOutput) -> f32 {
    if (!grassSwitch(grassSwitchGroundShade)) { return 0.0; }
    if ((in.flags & bladeGroundFlag) == 0u || u.grass.x <= 0.0 || u.grass.z <= 0.0) { return 0.0; }
    // The blades' cell: the block above this top.
    let cell = in.blockPos + vec3i(0, 1, 0);
    let cellRelative = vec3f(cell - u.positionInt.xyz) - u.positionFloat.xyz;
    // The bare tops' hand-over under a tuft too: with the bands (roadmap
    // M8) the far cards stand there from nearer, and the ground shows
    // between their blades as it does between the curved blades'.
    let shown = 1.0 - bladeBareShare(length(cellRelative.xz));
    if (shown <= 0.0) { return 0.0; }

    let at = in.inBlock.xz;
    let cellLush = smoothstep(0.25, 0.75, bladePatch(vec2f(cell.xz)));
    var cover = 0.0;
    if ((in.flags & tuftAboveFlag) != 0u) {
        cover = 0.85 * (1.0 - smoothstep(0.12, 0.55, length(at)));
    } else if (u.grass.w > 0.0) {
        // Out to the edges of the top. The corner of the block is where four
        // grass tops meet, so the shade holds there too.
        cover = mix(0.7, 0.88, cellLush) * (1.0 - smoothstep(0.72, 1.05, length(at)));
    }
    return clamp(cover * mix(0.8, 1.0, cellLush), 0.0, 1.0) * shown * min(u.grass.z * 1.5, 1.0)
        * groundShadeKept(in);
}

// Whether this texel of the ground is one of the shaded ones: the cover
// against a 4x4 Bayer matrix laid over the top's own texels (16 a block),
// so the pattern is painted on the ground and stays put as the camera moves.
fn bladeGroundShaded(in: VertexOutput) -> bool {
    let cover = bladeGroundCover(in);
    if (cover <= 0.0) { return false; }
    let texel = vec2i(floor((vec2f(in.blockPos.xz) + in.inBlock.xz + 0.5) * 16.0));
    return bayer4(texel) < cover;
}

// How dark a shaded texel of the ground under the blades is.
const bladeGroundShade = 0.5;

// Roadmap M5's cover, 0..1: like bladeGroundCover, but smooth from block to
// block, where the dither hid the steps. Whole on a bare top (its blades
// cross into the next block's), and under a tuft out to most of its block,
// the bare tops' share at its edge; a little less out of the lush patches
// (bladePatch at the texel, not per block); faded toward the edge of the
// reach by the texel's own distance (`relative`, from the camera).
fn bladeGroundClumpCover(in: VertexOutput, at: vec2f, relative: vec2f) -> f32 {
    if (!grassSwitch(grassSwitchGroundShade)) { return 0.0; }
    if ((in.flags & bladeGroundFlag) == 0u || u.grass.x <= 0.0 || u.grass.z <= 0.0) { return 0.0; }
    // The bare tops' hand-over under a tuft too: with the bands (roadmap
    // M8) the far cards stand there from nearer, and the ground shows
    // between their blades as it does between the curved blades'.
    var shown = 1.0 - bladeBareShare(length(relative));
    // Under the turf, as under the blades, to the horizon.
    if (grassSwitch(grassSwitchTurf) && grassSwitch(grassSwitchCurved)) { shown = 1.0; }
    if (shown <= 0.0) { return 0.0; }
    let bare = select(0.0, 0.85, u.grass.w > 0.0);
    var cover = select(0.0, 1.0, u.grass.w > 0.0);
    if ((in.flags & tuftAboveFlag) != 0u) {
        cover = max(1.0 - smoothstep(0.2, 0.6, length(in.inBlock.xz)), bare);
    }
    let lush = smoothstep(0.25, 0.75, bladePatch(at));
    return cover * mix(0.8, 1.0, lush) * shown * min(u.grass.z * 1.5, 1.0) * groundShadeKept(in);
}

// Roadmap M5: the ground's shade follows the clumps the curved blades grow
// in (bladeClumpAt), where the dither above laid a checkerboard over every
// top. Each texel of the top (16 a block, so it stays on the blocks' grid)
// takes one shade, worked out at its middle: darkest under a clump's middle,
// where its blades stand thickest, lightest between clumps. The clumps'
// points are jittered, and each texel moves the edge a little by a hash of
// its own, so no pattern repeats. How much darker, times the cover
// (bladeGroundClumpCover, which fades it with distance and toward a
// tuft's edge): bladeGroundGap between clumps, so at eye level the gaps still read
// as the shade under grass rather than the bright top, and bladeGroundUnder
// under a clump's middle. The texture's own light and dark give way to its
// mean, as litter and roots hide it: bladeGroundFlatten under a clump,
// bladeGroundFlattenGap between them, so the block's texture repeating
// every block shows less from above. Any ground, green, yellow or snowy,
// darkens its own colour.
const bladeGroundGap = 0.45;
const bladeGroundUnder = 0.92;
const bladeGroundFlatten = 0.6;
const bladeGroundFlattenGap = 0.3;
fn bladeGroundShadeOf(in: VertexOutput, albedo: vec3f) -> vec3f {
    if (!grassSwitch(grassSwitchClumpShade)) { return select(albedo, albedo * bladeGroundShade, bladeGroundShaded(in)); }
    let here = vec2f(in.blockPos.xz) + in.inBlock.xz;
    let texel = vec2i(floor((here + 0.5) * 16.0));
    // The texel's middle in the blades' own frame (a block's middle at its
    // whole coordinates, as bladeVertex places them).
    let at = (vec2f(texel) + 0.5) / 16.0 - 0.5;
    let cover = bladeGroundClumpCover(in, at, in.relative.xz + at - here);
    if (cover <= 0.0) { return albedo; }
    let clump = bladeClumpAt(at);
    let own = bladeHash(vec3i(texel.x, 70001, texel.y), 0u);
    // 0 at the clump's middle; about 0.35-0.7 where its cell meets the next.
    let d = length(at - clump.centre) / curvedClumpSpacing + (own.x - 0.5) * 0.16;
    // Taller clumps (bladeVertex's height, clump.r.x) shade wider.
    let under = 1.0 - smoothstep(0.12, mix(0.4, 0.6, clump.r.x), d);
    // The ground's mean: its picture's, or the roots' colour where the tint
    // has taken it (shade's groundTint).
    let mean = toLinear(pictureMean(in.layer).rgb);
    let tint = grassGroundTint(in) * pictureGreen(mean);
    let groundMean = mix(mean, grassRootColour, tint);
    let flattened = mix(albedo, groundMean, mix(bladeGroundFlattenGap, bladeGroundFlatten, under) * cover);
    // The roots' colour is dark already: three quarters of the shade there,
    // or the green ground goes black.
    let dark = cover * mix(1.0, 0.75, tint) * (mix(bladeGroundGap, bladeGroundUnder, under) + (own.y - 0.5) * 0.06);
    return flattened * (1.0 - clamp(dark, 0.0, 0.94));
}

// ---- The far grass painted on the ground (2026-11-24) ----------------------
// Past the blades' reach a grass top was the block's bare picture, so from up
// high the grass ended in a ring about 30 blocks out (reach 32), and the far
// cards, standing upright, hardly cover the ground seen from above. Instead
// the top is painted with what the curved blades look like from afar, out
// to the view distance, with no geometry: a few hashes a pixel of grass top.
// - Each texel (16 a block, on the blocks' grid, as bladeGroundShadeOf) takes
//   the colour of the clump standing there (bladeClumpAt): a blade's colour
//   between its body and its tip (bladeColour's), lighter or darker as the
//   blades and clumps are, the clump's warmer or cooler shift, a few dry
//   blades' straw (more where the patches are thin). Between the clumps the
//   ground under the blades shows, dark (bladeGroundShadeOf's gaps).
// - Green tops take the plain green tuft's colours; yellow and snowy tops
//   their own picture's mean, as their blades keep their own texel's colour.
// - It comes in as the blades give way (bladeBareShare, the hand-over the
//   bare tops' blades and the ground's shade both use), so the two meet.
// - Where a pixel covers more than a texel or so (the texels' footprint), the
//   pattern gives way to its mean, which would shimmer otherwise.
// Lit as the far cards are (farCardNormal), by the time of day.
// A field of blades is far darker than its blades' colours (measured from
// above at the test2 lawn and meadow, blades only against paint only: about
// 0.4 of it in linear light, and twice the spread), as most of what is seen
// is blades in the shade of others and the ground between them. So each
// texel sees a blade somewhere from its sunlit tip down to deep in the
// clump (farPaintDeep), and farPaintLight brings the whole to the blades'.
const farPaintGapCover = 0.3; // between the clumps, blades lean over the gap
const farPaintDeep = 0.1;     // the darkest a texel deep in the grass is
const farPaintSunlit = 0.35;  // the share of texels that see a tip in the sun
const farPaintLight = 0.5;    // the whole, to the measured blades, looking down
// Looking across a field (the eye low over it) the blades' sunlit sides are
// what is seen, not the shade between them: from the hill at 61,77,-1 the far
// plain read as dark as soil against bright blades. So the shade gives way
// as the view flattens: farPaintLight where the eye looks down at the ground
// more steeply than farPaintSteep (the sine of the angle), none below
// farPaintFlat.
const farPaintSteep = 0.6;
const farPaintFlat = 0.15;
// The green field's blades read warmer than their colours (their tips,
// the dry ones and the seed heads among them): measured the same way.
const farPaintGreenWarm = vec3f(1.3, 0.95, 0.85);
fn farPaintShare(in: VertexOutput) -> f32 {
    if (!grassSwitch(grassSwitchFarPaint) || !grassSwitch(grassSwitchCurved)) { return 0.0; }
    // Under the turf the ground keeps the roots' colour instead.
    if (grassSwitch(grassSwitchTurf)) { return 0.0; }
    if ((in.flags & bladeGroundFlag) == 0u || in.normal.y < 0.5 || u.grass.x <= 0.0 || u.grass.z <= 0.0) { return 0.0; }
    if ((in.flags & tuftAboveFlag) == 0u && u.grass.w <= 0.0) { return 0.0; }
    // Only past the blades' bands (the user, 2026-11-24: painted among the
    // blades it didn't look right): from where the bare tops' blades are
    // gone (0.95 of the reach), over a quarter of the reach.
    let start = u.grass.x * 0.95;
    return smoothstep(start, start + u.grass.x * 0.25, length(in.relative.xz));
}
fn farPaintColour(in: VertexOutput, footprint: f32) -> vec3f {
    let steep = smoothstep(farPaintFlat, farPaintSteep, abs(normalize(in.relative).y));
    let light = mix(1.0, farPaintLight, steep);
    // Looking across, less of the ground between the clumps is seen, and
    // the texels deep in the clumps are fewer.
    let deepest = mix(0.5, farPaintDeep, steep);
    let gapCover = mix(0.75, farPaintGapCover, steep);
    let here = vec2f(in.blockPos.xz) + in.inBlock.xz;
    let texel = vec2i(floor((here + 0.5) * 16.0));
    let at = (vec2f(texel) + 0.5) / 16.0 - 0.5;
    let mean = toLinear(pictureMean(in.layer).rgb);
    let green = pictureGreen(mean);
    let lush = smoothstep(0.25, 0.75, bladePatch(at));

    // The blades' colours, as bladeColour gives them.
    let body = mix(mean, mix(cardColour, grassSpriteMean, 0.5) * farPaintGreenWarm, green);
    let tip = body * mix(vec3f(1.2, 1.2, 1.1), vec3f(1.3, 1.45, 1.1), green);
    let straw = mix(mean * vec3f(1.12, 1.05, 0.85), bladeStraw, green);
    let dryShare = mix(0.15, 0.02, lush);
    // The ground between them: the roots' colour (or the picture's), in the
    // blades' shade.
    let gap = mix(mean, grassRootColour, green) * (1.0 - bladeGroundGap) * mix(1.0, 0.75, green);
    // The pattern's mean (below): a blade halfway up, at the deep shade's
    // mean, over about 0.55 of the ground.
    let deepMean = farPaintSunlit * 0.875 + (1.0 - farPaintSunlit) * mix(deepest, 1.0, 1.0 / 3.0);
    let blades = mix(mix(body, tip, 0.5), straw, dryShare) * deepMean;
    let average = mix(gap, blades, mix(gapCover, 1.0, 0.35)) * mix(0.92, 1.0, lush) * light;
    let detail = 1.0 - smoothstep(1.0 / 16.0, 4.0 / 16.0, footprint);
    if (detail <= 0.0) { return average; }

    let clump = bladeClumpAt(at);
    let own = bladeHash(vec3i(texel.x, 70003, texel.y), 0u);
    let more = bladeHash(vec3i(texel.x, 70013, texel.y), 1u);
    let d = length(at - clump.centre) / curvedClumpSpacing + (own.x - 0.5) * 0.2;
    let stand = 1.0 - smoothstep(0.25, mix(0.5, 0.7, clump.r.x), d);
    var blade = mix(body, tip, own.y) * mix(0.88, 1.12, clump.r.y) * mix(0.93, 1.07, own.z);
    if (own.w < dryShare) { blade = straw * mix(0.9, 1.25, own.y); }
    let shift = (clump.hue - 0.5) * 2.0 + (own.z - 0.5) * 0.5;
    blade = max(blade * vec3f(1.0 + 0.12 * shift, 1.0, 1.0 - 0.2 * shift), vec3f(0.0));
    // How deep in the grass this texel sees: some a tip in the sun
    // (farPaintSunlit), the rest down into the clump's shade, darker the
    // deeper.
    let deep = select(mix(deepest, 1.0, more.x * more.x), mix(0.75, 1.0, more.y), more.z < farPaintSunlit);
    blade *= deep;
    let shown = select(0.0, 1.0, more.w < mix(gapCover, 1.0, stand));
    let patterned = mix(gap, blade, shown) * mix(0.92, 1.0, lush) * light;
    return mix(average, patterned, detail);
}

// The colour grass roots and the ground between them share (linear): a dark
// olive, about the near card clump's own green in its shade. The ground
// under grass takes it (grassGroundTint) and the cards fade to it at their
// foot (grassRootFade), so where the eye sees between two clumps it meets
// what the clumps' roots are, not the grass block's bright top.
const grassRootColour = vec3f(0.040, 0.052, 0.014);
// The colour the near card clump shows (linear): the mean of the texels its
// quads cover on grassCardBench_albedo. Far cards keep the tall-grass
// sprite, which is a brighter green, so the same light draws a bright band
// of them at the horizon. The sprite stays (the card atlas has no mips and
// would shimmer there); farGrassColour scales it onto this colour.
const cardColour = vec3f(0.0992, 0.0988, 0.0315);
// How high up a card, in blocks, it has faded from the root colour to its own.
const grassRootHeight = 0.32;

// How much of the ground's colour gives way to grassRootColour, 0..1: all of
// it under a tuft (whose cards are drawn at every distance, near bush or far
// cards), and on a bare top while the short grass is drawn on it, less as
// that grass gives way to nothing toward the edge of its reach.
// Less seen from above (groundShadeKept).
fn grassGroundTint(in: VertexOutput) -> f32 {
    return grassGroundTintNear(in) * groundShadeKept(in);
}
fn grassGroundTintNear(in: VertexOutput) -> f32 {
    if ((in.flags & bladeGroundFlag) == 0u || !grassSwitch(grassSwitchGroundTint)) { return 0.0; }
    if ((in.flags & tuftAboveFlag) != 0u) { return 1.0; }
    if (u.grass.x <= 0.0 || u.grass.w <= 0.0 || u.grass.z <= 0.0) { return 0.0; }
    // Under the turf, as under the blades, to the horizon.
    if (grassSwitch(grassSwitchTurf) && grassSwitch(grassSwitchCurved)) { return 1.0; }
    let cell = in.blockPos + vec3i(0, 1, 0);
    let cellRelative = vec3f(cell - u.positionInt.xyz) - u.positionFloat.xyz;
    return 1.0 - bladeBareShare(length(cellRelative.xz));
}

// The grass's edge laid on a path or dirt top beside a grass block
// (grassDecalFlag): recoloured and shaded as that grass top is under the
// grass (grassGroundTint, and about what bladeGroundShadeOf leaves at a
// top's edge), or it is a rim of the picture's own green round a darker top.
// Its texels' light and dark kept against its picture's mean.
const grassDecalShade = 0.65;       // bladeGroundShadeOf at a bare top's edge, on average
fn grassDecalTint(in: VertexOutput, albedo: vec3f) -> vec3f {
    if ((in.flags & grassDecalFlag) == 0u || !grassSwitch(grassSwitchGroundTint)) { return albedo; }
    var tint = 1.0;
    if (!(grassSwitch(grassSwitchTurf) && grassSwitch(grassSwitchCurved))) {
        if (u.grass.x <= 0.0 || u.grass.w <= 0.0 || u.grass.z <= 0.0) { return albedo; }
        let cell = in.blockPos + vec3i(0, 1, 0);
        let cellRelative = vec3f(cell - u.positionInt.xyz) - u.positionFloat.xyz;
        tint = 1.0 - bladeBareShare(length(cellRelative.xz));
    }
    let mean = toLinear(pictureMean(in.layer).rgb);
    tint *= pictureGreen(mean) * groundShadeKept(in);
    if (tint <= 0.0) { return albedo; }
    let luma = vec3f(0.2126, 0.7152, 0.0722);
    let pattern = clamp(dot(albedo, luma) / max(dot(mean, luma), 0.001), 0.6, 1.6);
    return mix(albedo, grassRootColour * pattern * grassDecalShade, tint);
}

// A picture's mean colour: its 1x1 mip (wgpuWorld's blockTextureLevels),
// read past the sampler's level clamp. sRGB, as stored. Since M1 that level
// is the mean of the opaque texels (weighted by alpha; blockTextures.wgsl's
// mean), and its alpha the share of the picture that is opaque.
fn pictureMean(layer: u32) -> vec4f {
    let last = i32(textureNumLevels(blockTextures)) - 1;
    return textureLoad(blockTextures, vec2i(0), i32(layer), last);
}

// How green a (linear) mean colour is, 0..1: 1 for the plain grass top
// (green over red and blue about 2.1), 0 for the snowy top (0.8) and dirt
// (0.5). The ground tint is for green grass only; the others keep their own
// colours.
fn pictureGreen(mean: vec3f) -> f32 {
    return smoothstep(1.15, 1.6, mean.g / max(max(mean.r, mean.b), 0.001));
}

// ---- Roadmap M7: far cards pictured from the curved blades ----------------
// tools/blender/build_far_cards.py builds a tuft of curved blades as
// bladeVertex does (M2's kinds, M1's colours: a green blade's near body,
// which bladeColour keeps to the hand-over while they are drawn) and pictures it side
// on, orthographic, at 25.6 texels a block, cut out: bladeCardVariants
// tufts, for the green, yellow and snowy tall grass each. The pictures are
// block textures (blocksLoader.cpp's texturesNames "grassFarCards/...",
// from bladeCardFirst), so they have the sprites' mips and sampler; the
// cards are grassFarCards.glb, drawn in the far tuft model's faces' place
// (u.grassFar.z its first row, u.grassFar.w the cards', u.grassSwitches.w
// their faces with their backs), so no chunk is rebaked to switch.
const bladeCardFirst = 147u;
const bladeCardVariants = 4u;
const bladeCardMark = 1.25; // blade.w of a blade card (a far sprite card is 1)
// The thick set (2026-12-01): the same tufts with 32 blades, not 16, so a
// far clump is as full as the blades near it. u.flowerSetup.w's bits: 1 the
// thick pictures (the Far card pictures setting), 2 their colour matched to
// the blades' (bladeCardColour, the Far card colour setting).
const bladeCardThickFirst = 159u;
const bladeCardThick = 1u;
const bladeCardMatched = 2u;

fn bladeCardOption(bit: u32) -> bool {
    return (u32(u.flowerSetup.w) & bit) != 0u;
}

fn bladeCardsDrawn() -> bool {
    return grassSwitch(grassSwitchBladeCards) && grassSwitch(grassSwitchCurved) && u.grassFar.w > 0.0
        && u.grassSwitches.w > 0.0;
}

// Which of the blade cards' faces a far tuft's face (its corner row) is
// drawn as: its number among them, -2 for a face past theirs (not drawn),
// -1 when the blade cards aren't drawn.
fn bladeCardFace(orientation: i32) -> i32 {
    if (!bladeCardsDrawn()) { return -1; }
    let face = orientation - i32(u.grassFar.z);
    if (face < 0 || face >= i32(u.grassSwitches.w)) { return -2; }
    // The Grass bench's cards a tuft (u.farCardTune[3].w): a card past them
    // (fronts first, then backs) is not drawn.
    let loaded = max(u32(u.grassSwitches.w) / 2u, 1u);
    if (u32(face) % loaded >= u32(max(u.farCardTune[3].w, 1.0))) { return -2; }
    return face;
}

// A blade card's corner (its row among the blade cards') turned about the
// upright by its tuft's own angle, so the tufts' cards don't line up from
// block to block. Any other corner as it is.
fn bladeCardTurned(orientation: i32, shape: vec3f, facePosition: vec3f) -> vec3f {
    let first = i32(u.grassFar.w);
    if (first <= 0 || orientation < first || orientation >= first + i32(u.grassSwitches.w)) { return shape; }
    let a = bladeHash(vec3i(facePosition), 6029u).x * 6.2831853;
    let c = cos(a);
    let s = sin(a);
    return vec3f(shape.x * c - shape.z * s, shape.y, shape.x * s + shape.z * c);
}

// A blade card's texture slot: its tuft's biome (the yellow and snowy tall
// grass by slot, as grassSpriteGreen), and a picture by a hash of the block
// and the card (a card's back, the same card, the same picture).
fn bladeCardSlot(textureIndex: u32, blockPosition: vec3i, face: u32) -> u32 {
    let card = face % max(u32(u.grassSwitches.w) / 2u, 1u);
    var biome = 0u;
    if (textureIndex == 97u * 4u) { biome = 1u; }
    if (textureIndex == 82u * 4u) { biome = 2u; }
    let pick = min(u32(bladeHash(blockPosition, 6131u + card).x * f32(bladeCardVariants)), bladeCardVariants - 1u);
    let first = select(bladeCardFirst, bladeCardThickFirst, bladeCardOption(bladeCardThick));
    return (first + biome * bladeCardVariants + pick) * 4u;
}

// A blade card's biome (0 green, 1 yellow, 2 snowy), as bladeCardSlot picks
// it, carried to the fragment in blade.w's last digits (bladeCardMark +
// 0.002 a biome, inside isBladeCard's 0.01).
fn bladeCardBiome(textureIndex: u32) -> u32 {
    if (textureIndex == 97u * 4u) { return 1u; }
    if (textureIndex == 82u * 4u) { return 2u; }
    return 0u;
}

fn isBladeCard(in: VertexOutput) -> bool {
    return in.blade.x <= 0.0 && abs(in.blade.w - bladeCardMark) < 0.01;
}

// The far cards' colour matched to the curved blades' (2026-12-01, the Far
// card colour setting): the picture (linear) times a factor for its biome,
// measured on screen where the blades and the cards stand at the same
// distance in the same light (the blades drawn out past the cards' reach,
// OURCRAFT_GRASS_REACH=96, against the cards). Measured 2026-12-01 at
// 1920x1080 in test2 (356,76,113, looking 108.3,-12.2, clear, 0.44), the
// thick pictures: the dry cards were much darker than the straw blades
// (screen 134,84,36 against 166,110,52), the green ones a greener,
// brighter green than the olive blades (65,79,3 against 61,65,~). The
// snowy ones weren't measured (no snowy grass near the test spots): as
// they were.
const bladeCardMatchGreen = vec3f(0.9, 0.78, 1.0);
const bladeCardMatchDry = vec3f(1.43, 1.32, 1.2);
const bladeCardMatchSnow = vec3f(1.0, 1.0, 1.0);
const bladeCardAbove = vec3f(0.72, 0.76, 0.85);       // in thick tall grass (tuftNearFlag)
const bladeCardAboveLone = vec3f(0.85, 0.88, 0.95);   // a tuft with one or two round it
const bladeCardSteepFrom = 0.1;
const bladeCardSteepTo = 0.6;

fn bladeCardColour(in: VertexOutput, albedo: vec3f) -> vec3f {
    let biome = u32(round((in.blade.w - bladeCardMark) / 0.002));
    var toBlades = bladeCardMatchGreen;
    if (biome == 1u) { toBlades = bladeCardMatchDry; }
    if (biome == 2u) { toBlades = bladeCardMatchSnow; }
    if (!bladeCardOption(bladeCardMatched)) { toBlades = vec3f(1.0); }
    // The Grass bench's brightness and saturation, biome by biome.
    var look = vec2f(u.farCardTune[1].x, u.farCardTune[1].y);
    if (biome == 0u) { look = u.farCardTune[0].xy; }
    if (biome == 1u) { look = u.farCardTune[0].zw; }
    // Looked down on, a field of blades is mostly blades in each other's
    // shade, the cards' faces lit: darker as the view steepens (the sine
    // of the angle the eye looks down at the card).
    var steep = 0.0;
    if (bladeCardOption(bladeCardMatched) && biome != 2u) {
        steep = smoothstep(bladeCardSteepFrom, bladeCardSteepTo, clamp(-normalize(in.relative).y, 0.0, 1.0));
    }
    let above = select(bladeCardAboveLone, bladeCardAbove, (in.flags & tuftNearFlag) != 0u);
    let c = albedo * toBlades * look.x * mix(vec3f(1.0), above, steep);
    let grey = vec3f(dot(c, vec3f(0.2126, 0.7152, 0.0722)));
    return clamp(mix(grey, c, look.y), vec3f(0.0), vec3f(1.0));
}

// A far green card (blade.w 1, blade.z from grassSpriteGreen) recoloured to
// cardColour, by the ratio of that to the sprite's mean, so the sprite's own
// light and dark stay. Yellow and snow tufts, and a painted one, keep the
// sprite. A generated blade's w is which blade it is, so blade.x stays out.
// A blade card (M7) has its colour in its picture, matched to the blades'
// by bladeCardColour.
fn farGrassColour(in: VertexOutput, albedo: vec3f) -> vec3f {
    if (isBladeCard(in)) { return bladeCardColour(in, albedo); }
    if (!grassSwitch(grassSwitchFarRecolour)) { return albedo; }
    if (in.blade.x > 0.0 || in.blade.w < 0.5 || in.blade.w >= 1.5 || in.blade.z <= 0.0
        || in.colors != 0u) { return albedo; }
    let mean = max(toLinear(pictureMean(in.layer).rgb), vec3f(0.004));
    return albedo * clamp(cardColour / mean, vec3f(0.15), vec3f(8.0));
}

// Roadmap M1: the near bush (blade.w 2: the card clump or the M0 mesh clump,
// both coloured from the card atlas) standing in a yellow or snowy tuft
// (blade.z 0, grassSpriteGreen) takes that tuft's colour: the atlas texel
// scaled by the sprite's mean over the atlas's (cardColour), so its light
// and dark stay. Without it the yellow lawn's clumps were the atlas's green.
fn bushTuftColour(in: VertexOutput, albedo: vec3f) -> vec3f {
    if (!grassSwitch(grassSwitchBladeColour)) { return albedo; }
    if (in.blade.x > 0.0 || in.blade.w < 1.5 || in.blade.w > 2.5 || in.blade.z > 0.5 || in.colors != 0u
        || u.bush.w <= 0.0) { return albedo; }
    let mean = toLinear(pictureMean(in.layer).rgb);
    return albedo * clamp(mean / cardColour, vec3f(0.15), vec3f(8.0));
}

// Roadmap M1: a generated blade's colour (linear), from a dark root to a
// light tip. The sprite's texel at the blade's height used to be the whole
// colour: a light, even green, and stripes where neighbouring blades took
// different texels at the same height. Now each blade is a gradient made
// from one texel of its own (the one bladeVertex picked, in.uv), so the
// blades of a tuft differ from each other but not along their length.
//   The plain green tuft's blades are a green between the sprite's and the
// cards' near the camera (the cards' alone is olive, and a whole field of it
// reads as dry), easing to the cards' colour (cardColour) as they give way
// to the far cards (in.blade.z), so the two meet there; lighter or darker
// by their texel; the roots' colour (grassRootColour) at the foot, so they
// meet the ground under them.
// Yellow and snowy tufts keep their texel's own colour. Each clump is shifted
// a little warmer or cooler; a dry blade is straw from root to tip.
const bladeStraw = vec3f(0.30, 0.235, 0.095);
// Roadmap M2: a seed head's colour (linear), tan with a little pink.
const bladeSeedHead = vec3f(0.24, 0.16, 0.10);
// The plain tall-grass sprite's mean over its opaque texels (grass.png,
// linear), for how light or dark a blade's own texel is.
const grassSpriteMean = vec3f(0.063, 0.150, 0.048);
fn bladeColour(in: VertexOutput, texel: vec3f) -> vec3f {
    if (in.blade.x <= 0.0 || !grassSwitch(grassSwitchBladeColour)) { return texel; }
    let along = clamp(in.blade.x - 1.0, 0.0, 1.0);
    let size = vec2f(textureDimensions(blockTextures).xy);
    let own = toLinear(textureLoad(blockTextures, vec2i(in.uv * size), i32(in.layer), 0).rgb);
    let flags = u32(in.atlasUV.y + 0.5);
    let dry = (flags & 1u) != 0u;
    let green = (flags & 2u) != 0u;
    let stalk = (flags & 4u) != 0u;

    let luma = vec3f(0.2126, 0.7152, 0.0722);
    var body = own;
    var root = own * 0.4;
    var tip = own * vec3f(1.2, 1.2, 1.1);
    if (green) {
        let shade = clamp(dot(own, luma) / dot(grassSpriteMean, luma), 0.8, 1.2);
        // Roadmap M7: with the far cards pictured from the blades, the
        // body stays the near green to the end, as the cards are; the ease
        // to cardColour was to meet the old cards.
        let ease = select(in.blade.z, 0.0, bladeCardsDrawn());
        body = mix(mix(cardColour, grassSpriteMean, 0.5), cardColour, ease) * shade;
        root = grassRootColour;
        tip = body * vec3f(1.3, 1.45, 1.1);
    }
    if (dry) {
        let straw = select(own * vec3f(1.12, 1.05, 0.85), bladeStraw, green);
        body = straw;
        root = straw * 0.45;
        tip = straw * 1.25;
    }
    var colour = mix(root, body, smoothstep(0.0, 0.4, along));
    colour = mix(colour, tip, smoothstep(0.45, 1.0, along));
    // Roadmap M2: a seed-head stalk, its stem gone part of the way to straw
    // and its head (from bladeShapeHeadFrom up) the seeds' tan, lighter at
    // the top. A yellow or snowy tuft's head is its own texel, warmed.
    if (stalk) {
        let straw = select(own * vec3f(1.12, 1.05, 0.85), bladeStraw, green);
        let stem = mix(mix(root, body, smoothstep(0.0, 0.3, along)), straw, 0.35);
        let seeds = select(own * vec3f(1.15, 1.0, 0.75), bladeSeedHead, green);
        let head = mix(seeds * 0.8, seeds * 1.2, smoothstep(bladeShapeHeadFrom, 1.0, along));
        colour = mix(stem, head, smoothstep(bladeShapeHeadFrom - 0.04, bladeShapeHeadFrom + 0.04, along));
    }

    // The clump's shift, warmer (toward yellow) or cooler (toward blue
    // green), and the blade's own a little within it.
    let shift = (in.atlasUV.x - 0.5) * 2.0 + (fract(in.blade.w * 37.0) - 0.5) * 0.5;
    return max(colour * vec3f(1.0 + 0.12 * shift, 1.0, 1.0 - 0.2 * shift), vec3f(0.0));
}

// Roadmap M3: the sun on a curved blade beyond what sunLight gives it
// (which lights a blade by its half-upright sunFacing normal, as the ground
// it stands on). `sun` is the sun's light there (sunColourAt), `shadow` how
// much of it reaches (sunShadow), `albedo` the blade's colour (bladeColour).
// - Light through the blade: looking toward the sun, the blades between
//   the eye and the sun glow in their own colour, deeper and more yellow
//   than they reflect, most where they are thin (the tips; M2's width
//   table, passed in shell.w) and where the sun is behind them. Low down a
//   blade stands in its clump's shade, so the roots barely glow.
// - A sheen: a narrow highlight along each blade from its rounded normal
//   (shell.xyz, smooth across the blade), as a blade's waxy skin catches
//   the sun. Strongest at grazing angles (Fresnel), so mostly toward the
//   sun and across it.
// Looking away from the sun both are nothing. Both are capped well under
// what reads as bright enough for bloom, and fade as the sky clouds over
// (u.wet.w): under cloud, rain or snow the light is diffuse, with no sun
// to shine through a blade.
const bladeGlowStrength = 3.2;
const bladeGlowMax = 0.7;      // the most the glow adds, in luminance
const bladeSheenStrength = 0.9;
const bladeSheenMax = 0.45;    // the most the sheen adds, in luminance
fn bladeLight(in: VertexOutput, albedo: vec3f, sun: vec3f, shadow: f32) -> vec3f {
    if (in.blade.x <= 0.0 || !grassSwitch(grassSwitchCurved) || !grassSwitch(grassSwitchBladeLight)) {
        return vec3f(0.0);
    }
    let clear = 1.0 - clamp(u.wet.w, 0.0, 1.0);
    if (shadow <= 0.0 || clear <= 0.0 || all(sun == vec3f(0.0))) { return vec3f(0.0); }
    let luma = vec3f(0.2126, 0.7152, 0.0722);
    let along = clamp(in.blade.x - 1.0, 0.0, 1.0);
    let L = u.sunDirection.xyz;
    let V = -normalize(in.relative);
    var N = in.shell.xyz;
    N = select(normalize(N), normalize(in.normal), dot(N, N) < 1e-6);
    let forward = max(dot(-V, L), 0.0); // 1 looking straight at the sun

    // Through the blade: a wide glow toward the sun and a brighter core
    // about it, the sun behind the blade (its face toward the eye turned
    // from the sun) more than edge on, and the thin parts most.
    let lobe = 0.45 * pow(forward, 2.5) + 1.0 * pow(forward, 10.0);
    let behind = clamp(0.35 - 0.65 * dot(N, L), 0.0, 1.0);
    let thin = mix(0.08, 1.0, pow(1.0 - clamp(in.shell.w, 0.0, 1.0), 1.5)) * smoothstep(0.05, 0.7, along);
    // A leaf passes on its own colour, deeper: the albedo's hue, lighter
    // and a little more saturated and yellow.
    let hue = albedo / max(dot(albedo, luma), 1e-4);
    let through = clamp(hue * vec3f(1.1, 1.0, 0.6), vec3f(0.0), vec3f(3.0)) * sqrt(max(dot(albedo, luma), 0.0));
    var glow = sun * through * (lobe * behind * thin * bladeGlowStrength);
    glow *= min(1.0, bladeGlowMax / max(dot(glow, luma), 1e-4));

    // The sheen: a narrow lobe on the rounded normal (Blinn-Phong, about
    // GGX at roughness 0.25), a waxy skin's reflectance (F0 0.04) rising
    // to grazing. Nothing with the sun behind the eye.
    let H = normalize(L + V);
    let NdotL = max(dot(N, L), 0.0);
    let NdotH = max(dot(N, H), 0.0);
    let fresnel = 0.04 + 0.96 * pow(1.0 - max(dot(V, H), 0.0), 5.0);
    let notAway = smoothstep(-0.5, 0.2, dot(-V, L));
    let narrow = pow(NdotH, 90.0);
    var sheen = sun * mix(vec3f(1.0), hue * 0.6, 0.25)
        * (narrow * fresnel * NdotL * notAway * smoothstep(0.1, 0.5, along) * bladeSheenStrength);
    sheen *= min(1.0, bladeSheenMax / max(dot(sheen, luma), 1e-4));

    return (glow + sheen) * shadow * clear;
}

// A grass card's foot (the near bush, blade.w 2, or the far cards, w 1):
// how far it has faded to grassRootColour, 1 at the ground.
// Only the plain green tuft's (blade.z, from grassSpriteGreen).
// A blade card (M7) has its blades' dark roots in its picture already.
fn grassRootFade(in: VertexOutput) -> f32 {
    if (in.blade.x > 0.0 || in.blade.w < 1.0 || !grassSwitch(grassSwitchRootFade) || isBladeCard(in)) { return 0.0; }
    return in.blade.z * (1.0 - smoothstep(0.0, grassRootHeight, in.inBlock.y + 0.5));
}

// Whether a tall-grass sprite slot is the plain green one: not the snow or
// yellow grass's (blocksLoader.h's SNOW_GRASS_TEXTURE_INDEX and
// YELLOW_GRASS_TEXTURE_INDEX, four slots each). By slot, not by colour: the
// snow tuft's picture is as green on average as the plain one.
fn grassSpriteGreen(textureIndex: u32) -> bool {
    return textureIndex != 82u * 4u && textureIndex != 97u * 4u;
}

// A blade's colour: the sprite's picture read up the blade's own column, the
// row at the blade's height in the block, so a tuft is dark low down and
// light higher up just where its sprite is, in the same texel-high steps.
// Where that texel is see-through (the blade stands taller than the picture
// there), the blade's own texel, which never is (vs_blade).
fn bladeAlbedo(in: VertexOutput, own: vec4f) -> vec4f {
    // The picture's v runs up, as a sprite's faces map it (0 at its foot).
    let row = (floor(clamp(in.inBlock.y + 0.5, 0.0, 0.999) * 16.0) + 0.5) / 16.0;
    let pick = textureSampleLevel(blockTextures, blockSampler, vec2f(in.uv.x, row), in.layer, 0.0);
    if (pick.a > 0.5) { return pick; }
    return own;
}

@vertex
fn vs_blade(@builtin(vertex_index) vertexIndex: u32, @builtin(instance_index) instance: u32) -> VertexOutput {
    return bladeVertex(vertexIndex, instance, false);
}

// The blades into the nearest cascade of the sun's shadow maps (wgpuWorld's
// bladeShadowPipeline): the same blades, placed by the cascade's matrix, so
// the ground under them and anything beside them takes their shadow. The
// tall-grass sprites give way to them there as on screen (faceVertex), so a
// tuft's shadow is the blades', not the sprite's as well. Not the farther
// cascades: a blade is less than a texel of them. The blades take no
// shadow of their own (shade asks from above their block).
@vertex
fn vs_bladeShadow(@builtin(vertex_index) vertexIndex: u32, @builtin(instance_index) instance: u32) -> VertexOutput {
    var out = bladeVertex(vertexIndex, instance, true);
    if (out.blade.x <= 0.0) { return out; }
    out.position = u.shadowMatrices[0] * vec4f(out.relative, 1.0);
    // Fewer of them toward the cascade's end, piece by piece as they give
    // way to the sprites (bladeDissolved, fs_bladeDepth).
    let cellRelative = vec3f(out.blockPos - u.positionInt.xyz) - u.positionFloat.xyz;
    out.blade.z = max(out.blade.z, 1.0 - bladeShadowShare(length(cellRelative.xz)));
    return out;
}

// One corner of the bush, scaled about the card's foot (y = -0.5) so a
// shorter copy still stands on the ground. Width and height scale apart:
// short grass is widened to cover its share of the block and kept short.
fn bushCorner(row: i32, corner: u32, facePosition: vec3f, scaleXZ: f32, scaleY: f32) -> vec3f {
    let raw = animatedCorner(row, corner, facePosition, 0u, true);
    return vec3f(raw.x * scaleXZ, (raw.y + 0.5) * scaleY - 0.5, raw.z * scaleXZ);
}

// Copies of the near clump across a bare grass top (wgpuWorld's
// grassClumpTiles: keep them alike). The draw passes that many instances
// per bare cell; a tuft group passes one per cell, numbered from
// tuftInstanceBase (wgpuWorld's grassTuftInstanceBase: keep them alike).
// 4x4. The outer copies are centred on the block's edges (±0.5), so the
// copy on the next grass block lands on the same edge and the two overlap
// there. A 3x3 left a thin line of ground on that edge: the clumps sat
// inside the block and only their tips crossed.
// The model's roots sit about (0.075, 0) off its origin. The corner table
// stores the bush turned by right angles, (x, z) -> (z, -x) each time, so
// the shift turns with it. Otherwise three of the four turns sit off their
// square and the edge opens up again.
const clumpTilesAxis = 4u;
const clumpTiles = 16u;
const tuftInstanceBase = 1u << 28u;

// Roadmap P5: far out, the sixteen copies give way to four (wgpuWorld's
// grassWideTiles, grassWideFrom, grassWideTo, grassWideInstanceBase: keep
// them alike), two by two at the quarters of the block, between wideFrom
// and wideTo of the reach. The four are wideScale as wide, so that they
// overlap as the sixteen do (half a block apart against a third); the
// height is the same. The sixteen dissolve out as the four dissolve in, a
// texel at a time (spriteDissolved), as the cards leave.
const wideTiles = 4u;
const wideInstanceBase = 1u << 26u;
const wideFrom = 0.62;
const wideTo = 0.72;
const wideScale = 1.5;

// How far the hand-over to the four copies has gone at `away`, 0..1.
fn wideShare(away: f32) -> f32 {
    if (!grassSwitch(grassSwitchWideCopies)) { return 0.0; }
    return smoothstep(u.grass.x * wideFrom, u.grass.x * wideTo, away);
}

// The near bush's cards thin out with distance (wgpuWorld's grassBushKeep*:
// keep them alike). Its cards are sorted largest first, so a card's place
// is its rank. The share kept falls from all of them at bushKeepStart of
// the reach to u.bush.z at bushKeepEnd; a card whose rank is past that share
// fades out over bushKeepSoft of it, a texel at a time (spriteDissolved),
// so cards leave one by one and no ring shows where they go.
const bushKeepStart = 0.2;
const bushKeepEnd = 0.62;
const bushKeepSoft = 0.08;

fn bushCardsKeptShare(away: f32) -> f32 {
    let t = smoothstep(u.grass.x * bushKeepStart, u.grass.x * bushKeepEnd, away);
    return mix(1.0, u.bush.z, t);
}

// How much of card `quad` of `quads` has gone `away` from the camera, 0..1.
fn bushCardGone(quad: u32, quads: u32, away: f32) -> f32 {
    let rank = (f32(quad) + 0.5) / f32(quads);
    return clamp((rank - bushCardsKeptShare(away)) / bushKeepSoft + 0.5, 0.0, 1.0);
}
// The bush model's middle in its own xz, which each copy is shifted back
// by: (0.075, 0.002) for the card clump, whose cards lean to one side; 0
// for the low-poly clump (roadmap M0), centred on export.
fn clumpModelCentreFor(turn: u32) -> vec2f {
    let c = u.grassSwitches.yz;
    if (turn == 1u) { return vec2f(c.y, -c.x); }
    if (turn == 2u) { return vec2f(-c.x, -c.y); }
    if (turn == 3u) { return vec2f(-c.y, c.x); }
    return c;
}

fn clumpTileOffset(tile: u32, scaleXZ: f32, jitter: vec2f, turn: u32) -> vec2f {
    let tx = f32(tile % clumpTilesAxis);
    let tz = f32(tile / clumpTilesAxis);
    // -0.5, -1/6, 1/6, 0.5. The outer two are the block's edges.
    let grid = (vec2f(tx, tz) - 1.5) / 3.0;
    return grid + jitter - clumpModelCentreFor(turn) * scaleXZ;
}

// The near bush (grassCardBench.glb) in place of the grass blades: one of
// its quads, a 4-vertex strip, placed on the cell. A tall-grass tuft gets
// the whole bush. Short grass gets sixteen copies, the outer ones on the
// block's edges so they overlap the next grass block's and the seam between
// the two is grass, not ground. Its picture is the tuft's
// own sprite (the card UVs), and it gives way to that tuft's far cards by
// the same distance the blades did (spriteDissolved). `forShadow` puts it
// in the nearest cascade, and thins it there as the tuft's shadow takes over.
fn bushVertex(vertexIndex: u32, instance: u32, forShadow: bool) -> VertexOutput {
    var out: VertexOutput;
    out.position = bladeHidden;

    let quads = u32(u.bush.y);
    let quad = vertexIndex / 4u;
    if (quads == 0u || quad >= quads) { return out; }
    let corner = stripToCorner[vertexIndex % 4u];

    // A bare cell, clumpTiles copies: the group's first instance is its
    // first cell times that, so dividing lands back on the cell; or its
    // four wide copies, the same from wideInstanceBase. A tuft group draws
    // one instance per cell from tuftInstanceBase.
    var cellIndex = instance / clumpTiles;
    var tile = instance % clumpTiles;
    var wide = false;
    if (instance >= tuftInstanceBase) {
        cellIndex = instance - tuftInstanceBase;
        tile = 0u;
    } else if (instance >= wideInstanceBase) {
        cellIndex = (instance - wideInstanceBase) / wideTiles;
        tile = (instance - wideInstanceBase) % wideTiles;
        wide = true;
    }
    let cell = grassCells[cellIndex];
    let packed = u32(cell.w);
    let tuft = ((packed >> 19u) & 1u) != 0u;
    // One of the four right-angle turns, the same one every frame. Each copy
    // of a clump takes its own. The centre shift below uses this same turn.
    // (A wide copy's seeds follow the sixteen's.)
    let seedTile = select(tile, clumpTiles + tile, wide);
    let turn = u32(bladeHash(cell.xyz, 17u + seedTile).x * 4.0);
    var scaleXZ = 1.0;
    var scaleY = 1.0;
    var offset = vec2f(0.0);
    if (tuft) {
        if (tile != 0u) { return out; }
        // A little off the block's middle and a little wider, each tuft its
        // own way, so tufts in a row don't leave straight lanes between them.
        var vary = bladeHash(cell.xyz, 6011u);
        if (!grassSwitch(grassSwitchTuftJitter)) { vary = vec4f(0.5, 0.5, 0.5, 0.0); }
        scaleXZ = mix(1.0, 1.25, vary.w);
        offset = (vary.xy - 0.5) * 0.2 - clumpModelCentreFor(turn) * scaleXZ;
    } else {
        if (u.grass.w <= 0.0) { return out; }
        // Height stays short of a tuft. The width is about the model's own:
        // the edge copies, not a bigger scale, are what close the seam.
        let cellLush = smoothstep(0.25, 0.75, bladePatch(vec2f(cell.xz)));
        let vary = bladeHash(cell.xyz, 6007u + seedTile);
        scaleXZ = mix(1.2, 1.35, vary.w);
        scaleY = mix(0.48, 0.74, vary.z) * mix(0.92, 1.05, cellLush);
        if (wide) {
            scaleXZ *= wideScale;
            // -0.25 and 0.25: the next block's copies half a block on.
            let grid = vec2f(f32(tile % 2u), f32(tile / 2u)) - 0.5;
            offset = grid * 0.5 + (vary.xy - 0.5) * 0.12 * wideScale - clumpModelCentreFor(turn) * scaleXZ;
        } else {
            offset = clumpTileOffset(tile, scaleXZ, (vary.xy - 0.5) * 0.12, turn);
        }
    }

    let cellRelative = vec3f(cell.xyz - u.positionInt.xyz) - u.positionFloat.xyz;
    let away = length(cellRelative.xz);
    if (u.grass.x <= 0.0 || away >= u.grass.x) { return out; }
    var gone = max(select(bladeSpriteShare(away), tuftBladesGone(away, cell.xyz), tuft), bushCardGone(quad, quads, away));
    if (forShadow) { gone = max(gone, 1.0 - bladeShadowShare(away)); }
    // Roadmap P5: a bare top's share of the sixteen or the four copies.
    if (!tuft) {
        let handed = wideShare(away);
        let kept = select(1.0 - handed, handed, wide);
        if (kept <= 0.0) { return out; }
        gone = 1.0 - (1.0 - gone) * kept;
    }
    if (gone >= 1.0) { return out; }

    let row = i32(u.bush.x) + i32(turn) * i32(quads) + i32(quad);
    let facePosition = vec3f(cell.xyz);
    let shape = bushCorner(row, corner, facePosition, scaleXZ, scaleY);
    let stood = shape + vec3f(offset.x, 0.0, offset.y);
    let relative = cellRelative + stood;
    let p2 = bushCorner(row, (corner + 1u) % 4u, facePosition, scaleXZ, scaleY);
    let p3 = bushCorner(row, (corner + 2u) % 4u, facePosition, scaleXZ, scaleY);
    let normal = normalize(cross(p3 - p2, shape - p2));

    let textureIndex = (packed >> 8u) & 0x7FFu;
    let uvBase = u32(row) * 8u + corner * 2u;
    let placed = vec4f(relative, 1.0);
    out.position = select(psxSnap(u.viewProjection * placed), u.shadowMatrices[0] * placed, forShadow);
    out.uv = vec2f(vertexUV[uvBase], vertexUV[uvBase + 1u]);
    out.atlasUV = vec2f(bushAtlasUV[uvBase], bushAtlasUV[uvBase + 1u]);
    out.affineUV = out.uv;
    out.layer = textureLayers[textureIndex] & layerMask;
    out.normalLayer = textureLayers[textureIndex + 1u] & layerMask;
    out.materialLayer = textureLayers[textureIndex + 2u] & layerMask;
    out.ambientMultiplier = vertexColor[6];
    out.relative = relative;
    out.normal = normal;
    out.flags = plantSpriteFlag;
    out.blockPos = cell.xyz;
    out.inBlock = stood;
    out.light = packed & 0xFFu;
    out.colors = 0u;
    // A face (blade.x 0), dissolved toward the far bush by spriteDissolved.
    // z: whether its feet fade to the roots' colour (grassSpriteGreen).
    // w 2: mixRooibos samples the card atlas on its own.
    out.blade = vec4f(0.0, gone, select(0.0, 1.0, grassSpriteGreen(textureIndex)), 2.0);
    return out;
}

@vertex
fn vs_bush(@builtin(vertex_index) vertexIndex: u32, @builtin(instance_index) instance: u32) -> VertexOutput {
    return bushVertex(vertexIndex, instance, false);
}

@vertex
fn vs_bushShadow(@builtin(vertex_index) vertexIndex: u32, @builtin(instance_index) instance: u32) -> VertexOutput {
    return bushVertex(vertexIndex, instance, true);
}

// ---- Flowers and seed heads (roadmap M6) ----------------------------------
// Small models made in Blender (tools/blender/build_flowers.py: a daisy, a
// buttercup, a purple bellflower spike and a grass seed head, 5 to 12 cards
// each), scattered among the blades by the same cells. A draw is a group of
// cells (one instance a cell, as vs_blade); each cell has a few slots, and
// each slot's flower is one strip of its kind's quads, six vertices a quad
// (a quad's first and last corner doubled, so the strip's joins have no
// area), padded to the most quads of any kind (u.flowerSetup.y). The
// corners are the models' rows in the corner table (u.flowerKinds), as the
// bush's are.
//  - The same slots in every band out to the grass's reach (flowerSlots;
//    wgpuWorld's grassFlowerSlots: keep them alike), each flower full size
//    at any distance: one that shrank with distance was seen to grow as
//    the player walked toward it. Toward the reach's edge they dissolve a
//    texel at a time as the blades give way (bladeSpriteShare,
//    spriteDissolved).
//  - Where they grow: patches of their own (a slower noise than the
//    blades' bladePatch), thicker in the lush patches; a few anywhere.
//    Each patch has a main kind, the rest mixed; seed heads more in the
//    thin patches. On yellow grass only buttercups and seed heads, fewer;
//    on snowy grass a few seed heads.
//  - Each its own turn, size (about the blocks' 16 texels a block: 0.85 to
//    1 of the model on a bare top, 1.1 to 1.3 in a tuft, to stand out of
//    it), a slight lean, and the blades' wind (grassSwitchSway), bending
//    more toward the top.
// Lit as a plant's sprite (plantSpriteFlag); its colour from the flowers'
// atlas (mixRooibos, blade.w 3), the stems the tuft's grass (flowerColour).
const flowerSlots = array<u32, 4>(3u, 3u, 3u, 3u);
const flowerKindSeedHead = 3u; // build_flowers.py's KINDS order
const flowerKindButtercup = 1u;

fn flowerVertex(vertexIndex: u32, instance: u32, forShadow: bool) -> VertexOutput {
    var out: VertexOutput;
    out.position = bladeHidden;
    let kinds = u32(u.flowerSetup.x);
    let maxQuads = u32(u.flowerSetup.y);
    if (kinds == 0u || maxQuads == 0u || !grassSwitch(grassSwitchFlowers)) { return out; }

    let perSlot = maxQuads * 6u;
    let slot = vertexIndex / perSlot;
    let inSlot = vertexIndex % perSlot;
    let quad = inSlot / 6u;
    let corner = stripToCorner[u32(clamp(i32(inSlot % 6u) - 1, 0, 3))];

    let cell = grassCells[instance];
    let packed = u32(cell.w);
    let band = (packed >> 20u) & 3u;
    let tuft = ((packed >> 19u) & 1u) != 0u;
    if (slot >= flowerSlots[band]) { return out; }
    let textureIndex = (packed >> 8u) & 0x7FFu;
    let snowy = textureIndex == 82u * 4u;
    let yellow = textureIndex == 97u * 4u;

    let h = bladeHash(cell.xyz, 8101u + slot);
    let h2 = bladeHash(cell.xyz, 8209u + slot);
    let spot = (h.xy - 0.5) * 0.86;
    let world = vec2f(cell.xz) + spot;

    // Whether this slot has a flower.
    let field = smoothstep(0.42, 0.78, bladeNoise(world * 0.13 + vec2f(17.3, 5.1)));
    let lush = smoothstep(0.25, 0.75, bladePatch(world));
    var chance = (0.025 + 0.38 * field) * mix(0.45, 1.0, lush);
    if (yellow) { chance *= 0.6; }
    if (snowy) { chance *= 0.25; }
    if (h.z >= chance) { return out; }

    // Its kind: the patch's main flower (by a coarse grid with wandering
    // edges), or any flower; a share of seed heads, more where the grass is
    // thin. (Seed heads as a patch's main kind outnumbered the flowers.)
    let flowerKinds = max(min(kinds, flowerKindSeedHead), 1u);
    let wander = vec2f(bladeNoise(world * 0.21), bladeNoise(world * 0.21 + vec2f(9.7, 3.3))) - 0.5;
    let coarse = vec2i(floor((world + wander * 7.0) / 7.0));
    let main = u32(bladeHash(vec3i(coarse.x, 911, coarse.y), 0u).x * f32(flowerKinds));
    var kind = select(u32(h.w * f32(flowerKinds)), main, h2.x < 0.6);
    if (h2.y < mix(0.2, 0.06, lush)) { kind = flowerKindSeedHead; }
    if (yellow) { kind = select(flowerKindButtercup, flowerKindSeedHead, h.w < 0.55); }
    if (snowy) { kind = flowerKindSeedHead; }
    kind = min(kind, kinds - 1u);
    let shape = u.flowerKinds[kind];
    let quads = u32(shape.y);
    if (quad >= quads) { return out; }

    // Out to the grass's reach, gone toward its edge as the blades are
    // (by the cell's distance, as theirs); in the shadow map, as far as the
    // blades' shadows go.
    let cellRelative = vec3f(cell.xyz - u.positionInt.xyz) - u.positionFloat.xyz;
    let away = length(cellRelative.xz);
    if (u.grass.x <= 0.0 || away >= u.grass.x) { return out; }
    // The bare tops' hand-over, in a tuft too: the flowers stay out to the
    // reach with the bands on (roadmap M8), standing out of the far cards.
    let gone = bladeBareShare(away);
    if (gone >= 1.0) { return out; }
    if (forShadow && bladeShadowShare(away) <= h2.z) { return out; }

    let scale = select(mix(0.85, 1.0, h2.w), mix(1.1, 1.3, h2.w), tuft) * mix(0.9, 1.0, lush);
    let height = max(shape.z, 0.05) * scale;

    // The corner, turned its own way, scaled about its root.
    let row = i32(shape.x) + i32(quad);
    let angle = h2.y * 6.2831853 + h.x * 3.0;
    let c = cos(angle);
    let s = sin(angle);
    let turn = mat2x2f(c, s, -s, c);
    let raw = cornerShape(row, corner);
    let turned = turn * raw.xz;
    var local = vec3f(turned.x, raw.y + 0.5, turned.y) * scale;
    // The quad's normal, from its corners as turned (the wind's bend aside).
    let r1 = cornerShape(row, (corner + 1u) % 4u);
    let r2 = cornerShape(row, (corner + 2u) % 4u);
    let flatN = cross(r2 - r1, raw - r1);
    var normal = vec3f((turn * flatN.xz).x, flatN.y, (turn * flatN.xz).y);
    normal = normalize(normal + vec3f(0.0, 1e-6, 0.0));

    // A slight lean of its own, and the wind: the blades' gusts at its
    // place, a flutter of its own, bending it more toward the top (it keeps
    // about its height: a bent stem droops a little).
    let up = clamp(local.y / max(height, 0.05), 0.0, 1.2);
    let leanAngle = h2.x * 6.2831853;
    var bend = vec2f(cos(leanAngle), sin(leanAngle)) * mix(0.03, 0.18, h.y);
    if (grassSwitch(grassSwitchSway)) {
        let t = u.animation.x;
        let windDirection = normalize(vec2f(1.0, 0.35));
        let gust = 0.7 * bladeNoise(world * 0.09 - windDirection * t * 0.55)
            + 0.3 * bladeNoise(world * 0.31 - windDirection * t * 1.1 + vec2f(5.2, 9.1));
        let sway = min((0.1 + 1.5 * gust * gust) * u.grass.y * 0.45, 0.55)
            + sin(t * (1.8 + h.x * 1.4) + h.y * 6.2831853) * 0.035;
        bend += windDirection * sway * grassSwayShare(away); // still far off
    }
    let shift = bend * height * up * up;
    local += vec3f(shift.x, -0.35 * dot(shift, shift) / max(height, 0.05) * up, shift.y);

    let stood = vec3f(spot.x, -0.5, spot.y) + local;
    let relative = cellRelative + stood;
    let placed = vec4f(relative, 1.0);
    out.position = select(psxSnap(u.viewProjection * placed), u.shadowMatrices[0] * placed, forShadow);
    if (dot(normal, -relative) < 0.0) { normal = -normal; }

    let uvBase = u32(row) * 8u + corner * 2u;
    out.atlasUV = vec2f(bushAtlasUV[uvBase], bushAtlasUV[uvBase + 1u]);
    // The sprite's UVs go unread (mixRooibos reads the atlas); spriteDissolved
    // cuts in 16ths of them, so these are the atlas's 64 texels / 4: it
    // dissolves an atlas texel at a time.
    out.uv = out.atlasUV * 4.0;
    out.affineUV = out.uv;
    out.layer = textureLayers[textureIndex] & layerMask;
    out.normalLayer = textureLayers[textureIndex + 1u] & layerMask;
    out.materialLayer = textureLayers[textureIndex + 2u] & layerMask;
    out.ambientMultiplier = vertexColor[6];
    out.relative = relative;
    out.normal = normal;
    out.flags = plantSpriteFlag;
    out.blockPos = cell.xyz;
    out.inBlock = stood;
    out.light = packed & 0xFFu;
    out.colors = 0u;
    // A face (blade.x 0); y how much has dissolved toward the reach's edge
    // (spriteDissolved); z whether it stands in the plain green grass
    // (grassSpriteGreen, for flowerColour); w 3: a flower, its colour from
    // the flowers' atlas (mixRooibos).
    out.blade = vec4f(0.0, gone, select(0.0, 1.0, grassSpriteGreen(textureIndex)), 3.0);
    return out;
}

@vertex
fn vs_flower(@builtin(vertex_index) vertexIndex: u32, @builtin(instance_index) instance: u32) -> VertexOutput {
    return flowerVertex(vertexIndex, instance, false);
}

@vertex
fn vs_flowerShadow(@builtin(vertex_index) vertexIndex: u32, @builtin(instance_index) instance: u32) -> VertexOutput {
    return flowerVertex(vertexIndex, instance, true);
}

// Roadmap M6: a flower's colour (blade.w 3), by its atlas texel's alpha
// (build_flowers.py): petals and seeds (255) their own; foliage (191) the
// grass it stands in, green as M1's blades near the camera, a yellow or
// snowy tuft's its picture's mean, keeping the texel's light and dark
// against flowerFoliageLuma; a dry stem (153) that, halfway to straw.
// With the blades' colour off (grassSwitchBladeColour), the atlas's green.
const flowerFoliageLuma = 0.1754; // the atlas's stem green, 'g' (84, 128, 48), linear
fn flowerColour(in: VertexOutput, albedo: vec3f, alpha: f32) -> vec3f {
    if (in.blade.x > 0.0 || in.blade.w < 2.5 || alpha > 0.9) { return albedo; }
    if (!grassSwitch(grassSwitchBladeColour)) { return albedo; }
    let luma = vec3f(0.2126, 0.7152, 0.0722);
    let shade = clamp(dot(albedo, luma) / flowerFoliageLuma, 0.6, 1.5);
    var grass = toLinear(pictureMean(in.layer).rgb);
    if (in.blade.z > 0.5) { grass = mix(cardColour, grassSpriteMean, 0.5) * 1.2; }
    var colour = grass * shade;
    if (alpha < 0.7) { colour = mix(colour, bladeStraw, 0.5); }
    return colour;
}

// How much of a tuft's shadow, in the nearest cascade, is its blades' (the
// rest its sprite's), by how far the cell is from the camera: all of it
// near, none by where that cascade starts to mix with the next
// (lighting.wgsl's sunShadow). The next has only the sprites, so the
// ground's shadows are alike where one gives way to the other; with the
// blades' shadows to the end, the ground was darker inside a line some 15
// blocks ahead, and the line moved with the camera.
fn bladeShadowShare(away: f32) -> f32 {
    let end = shadowCascadeEnds.x - shadowCascadeBlend.x;
    return 1.0 - smoothstep(end - 6.0, end - 0.5, away);
}

// `forShadow`: for the sun's shadow map, where a blade keeps its own turn
// (not pulled toward the camera, or every shadow would turn as the player
// walked).
fn bladeVertex(vertexIndex: u32, instance: u32, forShadow: bool) -> VertexOutput {
    var out: VertexOutput;
    out.position = bladeHidden;

    let cell = grassCells[instance];
    let packed = u32(cell.w);
    let light = packed & 0xFFu;
    let textureIndex = (packed >> 8u) & 0x7FFu;
    let tuft = ((packed >> 19u) & 1u) != 0u;
    let band = (packed >> 20u) & 3u;
    let curved = grassSwitch(grassSwitchCurved);
    var segments = select(bladeClumpSegments, bladeTuftSegments[band], tuft);
    if (curved) { segments = select(curvedClumpSegments[band], curvedTuftSegments[band], tuft); }

    // Which blade of the cell, and which vertex of its strip.
    let perBlade = 2u * segments + 3u;
    let number = vertexIndex / perBlade;
    let corner = u32(clamp(i32(vertexIndex % perBlade) - 1, 0, i32(2u * segments)));

    let seed = number + select(0u, 7919u, tuft);
    let r = bladeHash(cell.xyz, seed);
    let r2 = bladeHash(cell.xyz, seed + 977u);
    let cellShift = bladeHash(cell.xyz, select(4099u, 5003u, tuft));

    // Short grass on every bare top (the bush is the same). Its size only
    // varies the height; the blades themselves reach the edges of the block.
    let clump = bladeHash(cell.xyz, 6007u);
    if (!tuft && u.grass.w <= 0.0) { return out; }
    let clumpSize = mix(0.85, 1.0, clump.w);

    // Where in the block it stands: the next point of a sequence that fills
    // its patch evenly however many of them show. A tuft stays about the
    // middle. A clump's blades cover the top, a little past the edge so the
    // next block's meet them.
    let spot = fract(cellShift.xy + f32(number) * vec2f(0.7548776662, 0.5698402910)) - 0.5;
    let jitter = select(spot * mix(1.04, 1.18, r.x),
        spot * (0.7 + 0.25 * r.x), tuft);
    let cellRelative = vec3f(cell.xyz - u.positionInt.xyz) - u.positionFloat.xyz;
    var base = cellRelative + vec3f(jitter.x, -0.5, jitter.y);
    var world = vec2f(cell.xz) + jitter;
    // Roadmap G3: its clump, and pulled part of the way to the clump's
    // middle, so the clumps read as tufts with ground between them.
    var bladeClump: BladeClump;
    if (curved) {
        bladeClump = bladeClumpAt(world);
        let pull = (bladeClump.centre - world) * mix(0.2, 0.45, r.z);
        base += vec3f(pull.x, 0.0, pull.y);
        world += pull;
    }

    let radius = u.grass.x;
    let away = length(base.xz);
    if (radius <= 0.0 || away >= radius) { return out; }

    let lush = smoothstep(0.25, 0.75, bladePatch(world));

    // As many blades at any distance (the density setting's share of them).
    // How much of each has gone to the sprite, by how far the middle of the
    // block is, so it changes as one: wholly gone, no blade.
    let cellAway = length(cellRelative.xz);
    let gone = select(bladeBareShare(cellAway), tuftBladesGone(cellAway, cell.xyz), tuft);
    var count = u.grass.z * select(u.grass.w, bladeTuftCount, tuft);
    // The curved blades thin out with distance instead (curvedCount); the
    // last of them shrinks away rather than going at once, and those left
    // are wider, so the cover holds. A bare top's share follows the
    // clumps' setting (u.grass.w is 16 at full).
    var partial = 1.0;
    var widen = 1.0;
    if (curved) {
        let kept = curvedCount(cellAway, tuft);
        count = u.grass.z * kept * select(u.grass.w / 16.0, 1.0, tuft);
        partial = clamp(count - f32(number), 0.0, 1.0);
        widen = clamp(sqrt(select(curvedClumpCount.x, curvedTuftCount.x, tuft) / max(kept, 1.0)), 1.0, 2.0);
    }
    // The Grass bench's tufts' blades kept, per biome (u.farCardTune[3]).
    if (tuft) { count *= u.farCardTune[3][bladeCardBiome(textureIndex)]; }
    if (f32(number) >= count || gone >= 1.0) { return out; }

    // One texel of the tall grass's picture, its own: the next of a few
    // tries that isn't see-through (none: no blade).
    let layer = textureLayers[textureIndex] & layerMask;
    let pictureSize = vec2f(textureDimensions(blockTextures).xy);
    var texel = vec2f(0.0);
    var found = false;
    for (var k = 0u; k < 6u && !found; k++) {
        let at = (floor(fract(r2.xy + f32(k) * vec2f(0.7548776662, 0.5698402910)) * 16.0) + 0.5) / 16.0;
        if (textureLoad(blockTextures, vec2i(at * pictureSize), i32(layer), 0).a > 0.5) {
            texel = at;
            found = true;
        }
    }
    if (!found) { return out; }

    var height = select(mix(0.16, 0.42, r.w) * clumpSize, mix(0.4, 0.85, r.w), tuft) * mix(0.85, 1.0, lush);
    // Most of a sprite's texel wide (a 16th of a block).
    var width = select(0.042, 0.055, tuft) * mix(0.8, 1.2, r2.x);
    if (curved) {
        // A clump's blades about one height, the clumps taller and shorter
        // than each other; narrower blades, many more of them.
        height = select(mix(0.2, 0.45, r.w), mix(0.45, 0.95, r.w), tuft) * mix(0.7, 1.3, bladeClump.r.x)
            * mix(0.85, 1.0, lush);
        width = select(0.034, 0.042, tuft) * mix(0.8, 1.2, r2.x) * widen;
    }

    // Roadmap M2: its kind of curved blade (grassBladeShapes.wgsl, drawn in
    // Blender): half of a clump's blades are its main kind, the rest any
    // kind by its share, so a clump is a mix with one kind leading. The
    // seed-head stalk is never a clump's main kind, and stands mostly out
    // of the tufts: a bare top's short grass keeps a quarter of its stalks.
    var shape = bladeShapeKinds; // none: G3's plain blade
    var twistWay = 1.0;
    if (curved && grassSwitch(grassSwitchBladeShapes)) {
        let pick = bladeHash(cell.xyz, seed + 2617u);
        var number = pick.y;
        if (pick.x < 0.5) { number = bladeClump.kind * bladeShapeShareSum[bladeShapeStalk - 1u]; }
        shape = 0u;
        for (var k = 0u; k + 1u < bladeShapeKinds; k++) {
            if (number >= bladeShapeShareSum[k]) { shape = k + 1u; }
        }
        if (shape == bladeShapeStalk && !tuft && pick.z < 0.75) { shape = 1u; }
        height *= bladeShapeHeight[shape];
        twistWay = select(-1.0, 1.0, pick.w < 0.5);
    }

    // Its turn: its own, pulled part of the way to facing the camera so
    // fewer are seen edge on.
    let angle = r2.y * 6.2831853;
    var right = vec3f(cos(angle), 0.0, sin(angle));
    let toCamera = normalize(vec2f(-base.x, -base.z) + vec2f(0.0001, 0.0));
    let across = vec3f(-toCamera.y, 0.0, toCamera.x);
    if (dot(right, across) < 0.0) { right = -right; }
    if (!forShadow) { right = normalize(mix(right, across, 0.4)); }

    // Its own lean, and the wind: gusts of noise travelling downwind, and a
    // flutter of its own.
    let t = u.animation.x;
    let leanAngle = r2.z * 6.2831853;
    let lean = vec3f(cos(leanAngle), 0.0, sin(leanAngle)) * mix(0.08, 0.6, r2.w * r2.w);
    var bend = lean;
    if (grassSwitch(grassSwitchSway)) {
        let windDirection = normalize(vec2f(1.0, 0.35));
        let gust = 0.7 * bladeNoise(world * 0.09 - windDirection * t * 0.55)
            + 0.3 * bladeNoise(world * 0.31 - windDirection * t * 1.1 + vec2f(5.2, 9.1));
        let sway = (0.1 + 1.5 * gust * gust) * u.grass.y * 0.6 + sin(t * (2.2 + r.x * 1.5) + r.y * 6.2831853) * 0.03;
        bend += vec3f(windDirection.x, 0.0, windDirection.y) * sway * grassSwayShare(cellAway); // still far off
    }

    // The strip: a pair of corners per level, then the tip. It keeps its
    // width low down and narrows toward the tip, as a blade does.
    let level = min(corner / 2u, segments);
    var along = f32(level) / f32(segments);
    var side = select(-1.0, 1.0, (corner & 1u) == 1u);
    if (level == segments) { side = 0.0; }
    let taper = 1.0 - along * along;
    // Bent along its length, a little shorter the more it bends.
    let rise = height * along * (1.0 - 0.3 * min(dot(bend, bend), 1.0));
    let relative = base + vec3f(0.0, rise, 0.0) + bend * height * along * along
        + right * side * width * 0.5 * taper;

    var position = relative;
    var bladeNormal = vec3f(0.0);
    var bladeWidthHere = 0.0; // a curved blade's half width at this level, 1 its widest (roadmap M3)
    if (curved) {
        // Roadmap G3: a curve from the root to the tip (a quadratic Bezier:
        // the root, a point above it, the tip). The tip leans the clump's
        // way, give or take, and with the wind; it keeps the blade's
        // length, so a blade bent far droops rather than stretching. The
        // middle point stands over the root, so the blade rises before it
        // bends, and a long lean arches.
        let clumpLean = bladeClump.r.z * 6.2831853 + (r2.z - 0.5) * 1.3;
        let dir = vec3f(cos(clumpLean), 0.0, sin(clumpLean));
        var toTip = vec3f(0.0, 1.0, 0.0) + dir * mix(0.15, 0.75, r2.w) * mix(0.6, 1.2, bladeClump.r.w);
        toTip += bend - lean; // the wind, as for the straight blades
        let size = height * partial;
        let tip = normalize(toTip) * size;
        let control = vec3f(tip.x * 0.25, max(tip.y, 0.0) * 0.5 + size * 0.25, tip.z * 0.25);
        // Roadmap M2: its kind's level (where along the blade this level
        // stands: the table puts them where the shape needs them), width,
        // curl and twist. The curl is on top of the curve: ahead (the way
        // the tip leans) and down, in lengths of the blade.
        var halfWidth = 1.0 - pow(along, 1.4);
        var curl = vec4f(0.0); // forward, drop, and their slopes along the blade
        var twist = 0.0;
        if (shape < bladeShapeKinds) {
            let row = (shape * bladeShapeLevels + bladeShapeLevelStart[segments] + level) * 2u;
            let s0 = bladeShapeTable[row];
            let s1 = bladeShapeTable[row + 1u];
            along = s0.x;
            halfWidth = s0.y;
            curl = vec4f(s0.zw, s1.xy);
            twist = s1.z * twistWay;
        }
        let a = along;
        let flat = vec3f(tip.x, 0.0, tip.z);
        let leanWay = select(dir, normalize(flat), dot(flat, flat) > 1e-8);
        let up = vec3f(0.0, 1.0, 0.0);
        let onCurve = 2.0 * a * (1.0 - a) * control + a * a * tip + (leanWay * curl.x - up * curl.y) * size;
        let tangent = normalize(2.0 * (1.0 - a) * control + 2.0 * a * (tip - control)
            + (leanWay * curl.z - up * curl.w) * size + vec3f(0.0, 0.0001, 0.0));
        // Its width across its lean, turned part of the way to face the
        // camera (less than the straight blades: these have a normal of
        // their own to light by).
        var across0 = vec3f(-dir.z, 0.0, dir.x);
        if (dot(across0, across) < 0.0) { across0 = -across0; }
        var widthWay = across0;
        if (!forShadow) { widthWay = normalize(mix(across0, across, 0.3)); }
        if (twist != 0.0) {
            let facing = vec3f(widthWay.z, 0.0, -widthWay.x);
            widthWay = widthWay * cos(twist) + facing * sin(twist);
        }
        position = base + onCurve + widthWay * side * width * 0.5 * halfWidth;
        // The face's normal, toward the camera, and rounded across the
        // blade: tilted toward each edge, so the light runs across a flat
        // strip as across a curved one.
        var n = normalize(cross(widthWay, tangent));
        if (dot(n, -position) < 0.0) { n = -n; }
        bladeNormal = normalize(n + widthWay * side * 0.5);
        bladeWidthHere = halfWidth;
    }

    out.position = psxSnap(u.viewProjection * vec4f(position, 1.0));
    out.uv = texel;
    out.affineUV = texel;
    out.layer = layer;
    out.normalLayer = textureLayers[textureIndex + 1u] & layerMask;
    out.materialLayer = textureLayers[textureIndex + 2u] & layerMask;
    // Lit as the sprite is: its faces' fixed darkening, and the normal of
    // one of its two crossed planes, the side toward the camera (the side of
    // a sprite that is seen). That normal is for the light in the player's
    // hand; the sun takes both as the ground (sunFacing).
    out.ambientMultiplier = vertexColor[6];
    out.relative = position;
    let plane = select(vec3f(0.70710678, 0.0, 0.70710678), vec3f(0.70710678, 0.0, -0.70710678), r.z < 0.5);
    out.normal = plane * select(-1.0, 1.0, dot(plane, base) <= 0.0);
    if (curved) { out.normal = bladeNormal; }
    // Roadmap M3 (bladeLight), in the shells' place, which a blade doesn't
    // use: xyz the rounded normal again, but interpolated (out.normal is
    // flat: one per triangle), so it rolls smoothly from one edge of the
    // blade to the other; w how wide the blade is there, for how much sun
    // gets through.
    if (curved && grassSwitch(grassSwitchBladeLight)) { out.shell = vec4f(bladeNormal, bladeWidthHere); }
    out.flags = 0u;
    out.blockPos = cell.xyz;
    out.inBlock = position - cellRelative;
    out.light = light;
    out.colors = 0u;
    // Its tint, a little lighter or darker than the next; how much of it
    // has gone to its sprite; and which blade it is, for bladeDissolved (in
    // steps, so the fragment stage reads the same number all over it).
    out.blade = vec4f(1.0 + along, mix(0.93, 1.07, r2.w), gone, (floor(r.y * 1024.0) + 0.5) / 1024.0);
    // A curved blade's clump a shade of its own, lighter or darker.
    if (curved) { out.blade.y *= mix(0.88, 1.12, bladeClump.r.y); }
    // Roadmap M1 (bladeColour), in the bush's atlas place, which a blade
    // doesn't use: x its clump's shift of colour (a straight blade's, its
    // cell's); y 1 for a dry blade, plus 2 for the plain green tuft's
    // (grassSpriteGreen: by slot, as the snow tuft's picture is about as
    // green), plus 4 for a seed-head stalk (roadmap M2). More of them dry
    // where the patches are thin; the lush patches have few.
    if (grassSwitch(grassSwitchBladeColour)) {
        let dryChance = mix(0.15, 0.02, lush);
        let dry = bladeHash(cell.xyz, seed + 1931u).x < dryChance;
        out.atlasUV = vec2f(select(clump.x, bladeClump.hue, curved),
            select(0.0, 1.0, dry) + select(0.0, 2.0, grassSpriteGreen(textureIndex))
            + select(0.0, 4.0, shape == bladeShapeStalk));
    }
    return out;
}

// The blades' depth prepass: only the depth, less the pieces of a blade that
// have gone to its sprite.
@fragment
fn fs_bladeDepth(in: VertexOutput) {
    if (bladeDissolved(in)) { discard; }
}

// ---- Shells ---------------------------------------------------------------
// Roadmap S0: Acerola's shell-texturing demo (Shell.shader, SimpleShell.cs),
// on the grass tops near the camera instead of on a ball. For looking at
// the technique: off unless the panel's "Shells" or OURCRAFT_SHELLS turns
// it on.
//
// The idea: a surface is drawn again and again, each copy (a shell, a
// layer) a little farther out along its normal. Every layer is cut full of
// holes, and the holes grow from one layer to the next, so what is left
// standing through the stack is strands: a strand is the same small disc on
// layer after layer, shrinking to nothing at its own height.
//
// What is the demo's, under the demo's names (u.shellShape and the rest):
// where a layer lies (vs_shell: the length and its distance attenuation),
// the push that leaves the roots where they are (the curvature and the
// displacement strength), the strands (shellCut: the density, the noise's
// range, the thickness) and the dark roots (shellOcclusion: the attenuation
// and the bias).
//
// What is different, and why:
//  - One draw. The demo makes an object per layer, each with its own draw
//    and its own copy of every uniform. Here an instance is a cell (the
//    blades' own list, grassCells) and the vertex index says which layer
//    and which corner, as it says which blade in vs_blade. The uniforms are
//    set once.
//  - Layer 0 is not drawn: it is the block's own top, which is there
//    already. The top takes layer 0's colour instead (shellGround, shade).
//    The demo's layer 0 is the ball itself, never cut, for the same reason:
//    no holes to see through.
//  - A strand's number is its place in the world in whole numbers, so the
//    strands of two blocks never repeat. The demo's `x + 100 * y` repeats
//    along diagonals once the density passes 100.
//  - The light. The demo's is half Lambert, squared: on a top, where every
//    layer faces up, that is one number for the whole lawn. So the layers
//    are lit as the top is (shade), and only the roots' darkening is kept.
//  - The cost is the pixels: a lawn that fills the screen is shaded once
//    per layer. With the depth prepass the layers' depth goes down first,
//    with a fragment stage that only cuts the holes (fs_shellDepth), and
//    the light is worked out once a pixel, where the depth is Equal
//    (fs_shell). The layers are drawn top first, so that what is under a
//    strand can fail the depth test.

// The demo's hash, Hugo Elias's: a whole number shuffled to 0..1. (Its last
// constant is written 0x1376312589 there, more than 32 bits hold; this is
// what is left of it.)
fn shellHash(seed: u32) -> f32 {
    var n = seed;
    n = (n << 13u) ^ n;
    n = n * (n * n * 15731u + 0x789221u) + 0x76312589u;
    return f32(n & 0x7fffffffu) / 2147483647.0;
}

// How much light reaches a strand at height `h` (0 the root, 1 the tip of
// the tallest): the demo's stand-in for the shade of the strands around
// it, an exponent that keeps the dark low down and a bias so it isn't black.
fn shellOcclusion(h: f32) -> f32 {
    var occlusion = u.shellShade.y;
    if (h > 0.0) { occlusion += pow(h, u.shellShade.x); }
    return clamp(occlusion, 0.0, 1.0);
}

// Whether this pixel of a layer is one of its holes.
fn shellCut(in: VertexOutput) -> bool {
    // The top's 0..1 stretched over `density` cells each way: a strand a
    // cell. The whole part says which cell, the rest where in it, moved to
    // -1..1 so the cell's middle is 0.
    let density = u.shellStrands.x;
    let newUV = in.shell.zw * density;
    let localUV = fract(newUV) * 2.0 - 1.0;
    let fromCentre = length(localUV);

    // The strand's number, and from it its height: somewhere in the
    // noise's range.
    let tid = in.blockPos.xz * i32(density) + vec2i(floor(newUV));
    let seed = bitcast<u32>(tid.x) * 0x8da6b343u ^ bitcast<u32>(tid.y) * 0xd8163841u;
    let rand = mix(u.shellStrands.z, u.shellStrands.w, shellHash(seed));

    // A strand is a cone: as wide as the thickness at its root, a point at
    // its own height, nothing above. Past the cone's edge is a hole.
    let h = in.shell.x;
    return fromCentre > u.shellStrands.y * (rand - h);
}

// A top the shells stand on (the blades' ground, in the shells' reach): it
// is layer 0, and is coloured as one.
fn shellGround(in: VertexOutput) -> bool {
    if ((in.flags & bladeGroundFlag) == 0u || u.shellShape.x < 2.0) { return false; }
    let cell = in.blockPos + vec3i(0, 1, 0);
    let cellRelative = vec3f(cell - u.positionInt.xyz) - u.positionFloat.xyz;
    return length(cellRelative.xz) < u.shellShape.w;
}

// The layer view (u.shellColour.w): a layer's own colour, four taking
// turns, so two layers next to each other are told apart; the top is black.
// A white ring lies every 4 blocks from the camera, to read distances off.
fn shellLayerColour(layer: u32, relative: vec3f) -> vec3f {
    const colours = array<vec3f, 4>(
        vec3f(0.9, 0.12, 0.1), vec3f(0.9, 0.75, 0.08), vec3f(0.1, 0.7, 0.2), vec3f(0.12, 0.35, 0.95));
    let away = length(relative.xz);
    if (away > 2.0 && abs(fract(away / 4.0 + 0.5) - 0.5) * 4.0 < 0.03) { return vec3f(0.8); }
    if (layer == 0u) { return vec3f(0.0); }
    return colours[layer % 4u] * 0.3;
}

@vertex
fn vs_shell(@builtin(vertex_index) vertexIndex: u32, @builtin(instance_index) instance: u32) -> VertexOutput {
    var out: VertexOutput;
    out.position = bladeHidden;

    let layers = u32(u.shellShape.x);
    if (layers < 2u) { return out; }
    let cell = grassCells[instance];
    let cellRelative = vec3f(cell.xyz - u.positionInt.xyz) - u.positionFloat.xyz;
    if (length(cellRelative.xz) >= u.shellShape.w) { return out; }

    // Six vertices a layer: the four corners of the top as a strip, the
    // first and the last doubled to join it to the next layer with
    // triangles of no area. The top layer first.
    let layer = layers - 1u - vertexIndex / 6u;
    let corner = u32(clamp(i32(vertexIndex % 6u) - 1, 0, 3));
    let at = vec2f(f32(corner & 1u), f32(corner >> 1u));

    // The layer's height among the layers, 0..1, and where that puts it:
    // the exponent crowds the layers toward the top (under 1) or the tips
    // (over 1).
    let h = f32(layer) / f32(layers);
    let height = pow(h, u.shellShape.z);
    var relative = cellRelative + vec3f(at.x - 0.5, -0.5 + u.shellShape.y * height, at.y - 0.5);

    // The push: all of it at the tips, less lower down by the curvature,
    // none at the root. The demo's direction follows the ball about and
    // falls at rest; this one is fixed, downwind.
    let k = pow(height, u.shellPush.w);
    relative += u.shellPush.xyz * k * u.shellShade.z;

    out.position = psxSnap(u.viewProjection * vec4f(relative, 1.0));
    out.uv = at;
    out.affineUV = at;
    out.layer = 0u;
    out.normalLayer = 0u;
    out.materialLayer = 0u;
    out.ambientMultiplier = vertexColor[2];
    out.relative = relative;
    out.normal = vec3f(0.0, 1.0, 0.0);
    out.flags = 0u;
    out.blockPos = cell.xyz;
    out.inBlock = relative - cellRelative;
    out.light = u32(cell.w) & 0xFFu;
    out.colors = 0u;
    out.blade = vec4f(0.0);
    out.shell = vec4f(h, f32(layer), at);
    return out;
}

// The layers' depth prepass: only the holes.
@fragment
fn fs_shellDepth(in: VertexOutput) {
    if (shellCut(in)) { discard; }
}

// A layer lit: the shell's colour, darker toward the root, in the light the
// top would have there. No picture is read: flat, rough, not metal.
@fragment
fn fs_shell(in: VertexOutput) -> GBuffer {
    var t: Texels;
    t.albedo = vec4f(fromLinear(u.shellColour.rgb * shellOcclusion(in.shell.x)), 1.0);
    t.normalMap = vec3f(0.5, 0.5, 1.0);
    t.material = vec3f(0.05, 0.0, 0.0);
    t.ao = 1.0;
    t.water.p = vec2f(0.0);
    t.water.dx = vec2f(0.0);
    t.water.dy = vec2f(0.0);
    t.footprint = max(length(dpdx(in.relative)), length(dpdy(in.relative)));
    // After the prepass Equal has dropped the holes already; this is for
    // the prepass off.
    if (shellCut(in)) { discard; }

    let s = shade(in, t, true);
    var lit = s.color;
    if (!lobeView()) { lit = reflectSurface(in, s).color; }
    var out: GBuffer;
    out.color = vec4f(applyFog(in, lit), 1.0);
    if (u.shellColour.w != 0.0) { out.color = vec4f(shellLayerColour(u32(round(in.shell.y)), in.relative), 1.0); }
    out.position = vec4f((u.view * vec4f(in.relative, 1.0)).xyz, s.roughness);
    out.normal = packNormal(s.normal);
    out.bloom = vec4f(s.bloom, 0.0);
    return out;
}

// ---- Turf: the grass to the horizon (2026-11-24) ---------------------------
// Past the blades the grass used to end (the bare tops' blades go by 0.95 of
// the reach; the tufts' far cards were flat upright pictures). The turf is
// shells, as above, but drawn from the chunks' own grass tops (wgpuWorld's
// turfChunks: every top with bladeGroundFlag, full detail or half), so it
// needs no list of cells and reaches the horizon. A top is drawn again as
// layers up to the blades' height (a tuft's top to a tuft's, a bare top to
// the short grass's), each cut to strands a texel across (16 a block, on the
// world's grid, so the strands of two blocks meet). Seen from afar a few
// layers merge into grass with a ragged top as tall as the blades, which
// hides what is behind it as they do.
// Blending into the blades:
// - It comes in where they go, by the same share (bladeCellShare; on a
//   tuft, where its far card goes): each strand at its own turn, as each
//   piece of a blade or texel of a card leaves at its own, so neither band
//   is seen to end.
// - A strand's height comes from the clumps the blades grow in
//   (bladeClumpAt) and their patches, as a blade's does, and its colours
//   from root to tip are a blade's (bladeColour's), lit as the far cards are
//   (farCardNormal), so the turf stands where the blades stood.
// - The ground under it keeps the roots' colour and the clumps' shade, as
//   under the blades (grassGroundTint, bladeGroundClumpCover).
// Each layer's texel walks the view down to the next layer (turfStrand), so
// seen across the field the strands are columns, not sheets edge on. A
// chunk wholly past turfFarFrom draws every other layer, each walking two
// layers down (wgpuWorld picks by the chunk's distance: firstVertex
// turfFarFirstVertex): the same turf, half the layers. Where a pixel covers
// several texels across the screen the strands are made of more of them (a
// square of 2, 4, 8 or 16 a side), so they don't sparkle.
const grassSwitchTurf = 131072u;
const turfLayers = 7u;               // above the top; layer 0 is the top itself
const turfFarFirstVertex = 64u;      // keep alike with wgpuWorld's turfFarFirstVertex and turfFarFrom
const turfTuftHeight = 1.25;         // the tallest tuft blade (bladeVertex: 0.95 * 1.3)
const turfBareHeight = 0.6;          // the tallest short blade (0.45 * 1.3)
const turfDeepShade = 0.45;          // the light at the turf's foot, to 1 at its top
// Measured (2026-11-24, test2's meadow at 1920x1080): the turf 30 to 50
// blocks out against the curved blades drawn that far, row by row; the
// turf's tips seen edge on came out warmer and lighter, the more so once
// the walk (turfStrand) found the strands' tips across the field.
const turfMatch = vec3f(0.69, 0.72, 0.86);

fn isTurf(in: VertexOutput) -> bool { return in.shell.z < -0.5 && in.blade.x == 0.0; }

// How far the turf has come in `away` blocks out: on a bare top as far as
// its blades have gone; on a tuft as far as the far card standing for its
// blades has gone (faceVertex dissolves it texel by texel, u.grassFar.x to
// .y), or its blades where there are no cards.
fn turfShare(away: f32, tuft: bool) -> f32 {
    if (!grassSwitch(grassSwitchTurf) || !grassSwitch(grassSwitchCurved) || u.grass.x <= 0.0) { return 0.0; }
    if (tuft && grassSwitch(grassSwitchFarCards) && u.grassFar.y > 0.0) {
        return smoothstep(u.grassFar.x, u.grassFar.y, away);
    }
    return bladeCellShare(away, tuft);
}

@vertex
fn vs_turf(@builtin(vertex_index) vertexIndex: u32, face: FaceInput) -> VertexOutput {
    // Six vertices a layer, as vs_shell's, the top layer first: near, the
    // seven layers; far (from turfFarFirstVertex), every other one of them;
    // farther (from twice it, Far turf light) layers 7 and 3; farthest
    // (three times) layer 7 alone (2026-11-30). `stride`: the layers each
    // one stands for, which its walk goes down (turfWalk's slab).
    let tier = min(vertexIndex / turfFarFirstVertex, 4u);
    let index = vertexIndex - tier * turfFarFirstVertex;
    let step = index / 6u;
    let strides = array<u32, 5>(1u, 2u, 4u, turfLayers, turfLayers);
    let stride = strides[tier];
    var layer = turfLayers - min(stride * step, turfLayers);
    var mark = -f32(stride);
    // Four times turfFarFirstVertex: the fill under two layers or one, layer
    // 1 again (turfStrand's turfFillMark), drawn on its own (fs_turfFill).
    if (tier == 4u) {
        layer = select(0u, 1u, step == 0u);
        mark = turfFillMark;
    }
    let corner = u32(clamp(i32(index % 6u) - 1, 0, 3));
    var out = faceVertex(corner, face, false);
    let hidden = bladeHidden;
    if ((out.flags & bladeGroundFlag) == 0u || layer == 0u || layer > turfLayers) { out.position = hidden; return out; }
    let tuft = (out.flags & tuftAboveFlag) != 0u;
    let away = length(vec2f(out.blockPos.xz - u.positionInt.xz) - u.positionFloat.xz);
    let share = turfShare(away, tuft);
    if (share <= 0.0) { out.position = hidden; return out; }

    let h = f32(layer) / f32(turfLayers);
    let lift = h * select(turfBareHeight, turfTuftHeight, tuft);
    out.relative.y += lift;
    out.inBlock.y += lift;
    out.position = psxSnap(u.viewProjection * vec4f(out.relative, 1.0));
    out.normal = vec3f(0.0, 1.0, 0.0);
    // Not the ground: shade leaves a strand's colour alone.
    out.flags = out.flags & (tuftAboveFlag | halfDetailFlag | tuftNearFlag);
    out.blade = vec4f(0.0);
    // z: minus the layers it stands for: -1 a near chunk's layer, -2 a far
    // one's (every other layer drawn), -4 and -7 the Far turf light's, and
    // turfFillMark its bottom layer.
    out.shell = vec4f(h, f32(layer), mark, share);
    return out;
}

// The strand at a cell of the turf's grid (`size` texels a side): x its
// height as a share of the layers' height (0: none there), yzw what its
// colour takes (turfStrandColour). Of the clumps the cheaper of two nearby
// lookups (turfStrand's `near` and `far`), whichever has its centre nearer.
struct TurfCell {
    s: f32,
    r: vec4f,
    clump: BladeClump,
    lush: f32,
}
fn turfCell(cellCoord: vec2f, size: f32, a: BladeClump, b: BladeClump, lush: f32, tuft: bool, share: f32,
        tallest: f32) -> TurfCell {
    var out: TurfCell;
    out.s = 0.0;
    let at = (cellCoord + 0.5) * size / 16.0 - 0.5;
    let r = bladeHash(vec3i(i32(cellCoord.x), 70021 + i32(size), i32(cellCoord.y)), 3u);
    let da = length(at - a.centre);
    let db = length(at - b.centre);
    var clump = a;
    if (db < da) { clump = b; }
    // Thick in a clump, fewer between; and only as far as the blades have
    // gone (`share`).
    let d = min(da, db) / curvedClumpSpacing;
    let stand = 1.0 - smoothstep(0.25, mix(0.5, 0.7, clump.r.x), d);
    // Kept with no strand too, for the Far turf light's bottom layer (turfStrand).
    out.r = r;
    out.clump = clump;
    out.lush = lush;
    if (r.y > mix(0.45, 0.95, stand) || r.z >= share) { return out; }
    // As tall as a blade there would be (bladeVertex's heights), as a share
    // of the layers' height.
    out.s = select(mix(0.2, 0.45, r.x), mix(0.45, 0.95, r.x), tuft) * mix(0.7, 1.3, clump.r.x)
        * mix(0.85, 1.0, lush) / tallest;
    return out;
}

// A layer's texel: the colour (linear) in rgb of the first strand the view
// meets going down from this layer to the next one drawn under it (one
// layer's height near, two in a far chunk: in.shell.z), with a 1; a 0 where
// it meets none. Looking down that is the strand at the texel; looking
// across the field the way down is long, and walking it makes each strand
// a column, where the layers alone were sheets seen edge on, the strands on
// each a block or two from the last one's. The walk keeps to the block and
// half a block round it (the next block may not be grass); what it leaves
// the layers under catch. `footprint`: a pixel's size across the screen,
// which picks the strands' size (a texel, or a square of 2 to 16 where a
// pixel covers more); its size down the screen is the walk's to cover.
const turfSteps = 6u;                // the most strands a layer's walk looks at
// The most a layer's walk looks at here: turfSteps near; in a chunk on two
// layers or one (Far turf light, past 48 blocks) the Far turf walk setting
// (u.flowerSetup.z: 6, 3 or 2; 2026-12-01). From high up every turf top is
// there, and the walk was about 3 ms of the turf's 10, run in the prepass
// and again in the lit pass. Fewer steps spread over the same run, so a
// strand between two of them is passed over: the turf a little thinner.
fn turfStepsHere(in: VertexOutput) -> f32 {
    let far = u.flowerSetup.z;
    return select(f32(turfSteps), clamp(far, 1.0, f32(turfSteps)), in.shell.z < -3.5 && far > 0.5);
}
const turfWalkMargin = 0.5;          // blocks round the block the walk may go
const turfThinMargin = 6.0;          // the same, in a chunk on two layers or one (2026-11-30)
const turfFillMark = -8.0;           // shell.z of a thinned chunk's bottom layer (turfStrand)
// A pixel of a turf layer on the ground: its middle, and half its size along
// x and z (from the screen derivatives of where it lies on the layer).
struct TurfPixel {
    at: vec2f,
    extent: vec2f,
}
fn turfPixel(in: VertexOutput) -> TurfPixel {
    let dx = dpdx(in.inBlock.xz);
    let dy = dpdy(in.inBlock.xz);
    var p: TurfPixel;
    p.at = vec2f(in.blockPos.xz) + in.inBlock.xz;
    p.extent = 0.5 * (abs(dx) + abs(dy));
    return p;
}

// The way down from a layer to the next one drawn under it: across the
// ground `run` blocks along `heading`, losing `fall` of the height share a
// block (0 looking up or straight down: no walk), `slab` the share between
// the two layers.
struct TurfWalk {
    run: f32,
    heading: vec2f,
    fall: f32,
    slab: f32,
}
fn turfWalk(in: VertexOutput, h: f32, tallest: f32) -> TurfWalk {
    var w: TurfWalk;
    let view = normalize(in.relative);
    let flat = length(view.xz);
    w.slab = max(-in.shell.z, 1.0) / f32(turfLayers);
    w.run = 0.0;
    w.heading = vec2f(0.0);
    w.fall = 0.0;
    if (view.y < -1e-4 && flat > 1e-4) {
        w.heading = view.xz / flat;
        w.fall = -view.y / flat / tallest;
        w.run = min(h, w.slab) / w.fall;
        // Out of the block and the margin round it. A chunk on two layers
        // or one (Far turf light) walks on past it (turfThinMargin): its
        // layers are too few to catch at the next block what the walk
        // leaves, and so far off the next block is nearly always grass.
        let p = in.inBlock.xz;
        let edge = 0.5 + select(turfWalkMargin, turfThinMargin, in.shell.z < -3.5);
        let outX = select((edge - p.x) / w.heading.x, (-edge - p.x) / w.heading.x, w.heading.x < 0.0);
        let outZ = select((edge - p.y) / w.heading.y, (-edge - p.y) / w.heading.y, w.heading.y < 0.0);
        if (abs(w.heading.x) > 1e-4) { w.run = min(w.run, outX); }
        if (abs(w.heading.y) > 1e-4) { w.run = min(w.run, outZ); }
        w.run = max(w.run, 0.0);
    }
    return w;
}

fn turfStrand(in: VertexOutput, footprint: f32, pixel: TurfPixel) -> vec4f {
    let tuft = (in.flags & tuftAboveFlag) != 0u;
    let tallest = select(turfBareHeight, turfTuftHeight, tuft);
    let here = vec2f(in.blockPos.xz) + in.inBlock.xz;
    let size = clamp(exp2(round(log2(max(footprint * 16.0, 1.0)))), 1.0, 16.0);
    let h = in.shell.x;
    let mean = toLinear(pictureMean(in.layer).rgb);
    let green = pictureGreen(mean);
    // Far turf light (2026-11-30): a thinned chunk's bottom layer (layer 1,
    // shell.z turfFillMark) walks nothing: it is the turf's colour at every
    // texel, the cell's strand as met about halfway up. It catches what the
    // layers above let through, which there would be the ground (a dark
    // band past 48 blocks), and keeps the strip of ground the view reaches
    // at a step's edge under the lowest layer as narrow as the four
    // layers' (it is as wide as that layer is high: one seventh).
    if (in.shell.z < turfFillMark + 0.5) {
        let coord = floor((here + 0.5) * 16.0 / size);
        let clump = bladeClumpAt(here);
        let lush = smoothstep(0.25, 0.75, bladePatch(here));
        var cell = turfCell(coord, size, clump, clump, lush, tuft, in.shell.w, tallest);
        cell.s = max(cell.s, 0.6);
        return vec4f(turfStrandColour(cell, coord, size, 0.45, mean, green), 1.0);
    }
    let walk = turfWalk(in, h, tallest);

    // The first strand the walk meets, and in front of it a flower's head
    // if the view crosses one under this layer (where it crosses the head's
    // height), as the blades' flowers stand out of them. A head mixes in by
    // how much of the pixel it covers; with no strand behind it, it is drawn
    // where it covers most of it.
    let strand = turfStrandMet(in, walk, here, size, h, tallest, tuft, mean, green);
    let flower = turfFlower(in, walk, pixel, h, tallest, tuft, green < 0.5);
    let flowerFirst = flower.cover > 0.0;
    if (strand.a >= 0.0) {
        // a: 1 and how far along the walk it was met (blocks), for
        // turfMetAt.
        return vec4f(select(strand.rgb, mix(strand.rgb, flower.colour, flower.cover), flowerFirst), 1.0 + strand.a);
    }
    if (flowerFirst && flower.cover >= 0.5) { return vec4f(flower.colour, 1.0); }
    return vec4f(0.0);
}

// The walk itself (turfStrand's): the colour of the first strand met, and
// how far along the walk (blocks), or -1 in `a` for none.
fn turfStrandMet(in: VertexOutput, walk: TurfWalk, here: vec2f, size: f32, h: f32, tallest: f32, tuft: bool,
        mean: vec3f, green: f32) -> vec4f {
    let run = walk.run;
    let heading = walk.heading;
    let steps = u32(clamp(ceil(run * 16.0 / size), 1.0, turfStepsHere(in)));
    let a = bladeClumpAt(here);
    var b = a;
    if (run > 0.25 * curvedClumpSpacing) { b = bladeClumpAt(here + heading * run); }
    let lush = smoothstep(0.25, 0.75, bladePatch(here + heading * run * 0.5));
    for (var i = 0u; i < steps; i++) {
        let along = run * f32(i) / f32(steps);
        let at = here + heading * along;
        let height = h - along * walk.fall;
        let cell = turfCell(floor((at + 0.5) * 16.0 / size), size, a, b, lush, tuft, in.shell.w, tallest);
        if (cell.s >= height) {
            return vec4f(turfStrandColour(cell, floor((at + 0.5) * 16.0 / size), size, height, mean, green), along);
        }
    }
    return vec4f(0.0, 0.0, 0.0, -1.0);
}

// A strand's colour where the view meets it, `height` up the layers: a
// blade's colours root to tip (bladeColour's), by how far up the strand.
fn turfStrandColour(cell: TurfCell, cellCoord: vec2f, size: f32, height: f32, mean: vec3f, green: f32) -> vec3f {
    let more = bladeHash(vec3i(i32(cellCoord.x), 70031 + i32(size), i32(cellCoord.y)), 4u);
    let body = mix(mean, mix(cardColour, grassSpriteMean, 0.5), green);
    let root = mix(mean * 0.4, grassRootColour, green);
    let tip = body * mix(vec3f(1.2, 1.2, 1.1), vec3f(1.3, 1.45, 1.1), green);
    let along = clamp(height / max(cell.s, 0.001), 0.0, 1.0);
    var colour = mix(root, body, smoothstep(0.0, 0.4, along));
    colour = mix(colour, tip, smoothstep(0.45, 1.0, along));
    if (more.x < mix(0.15, 0.02, cell.lush)) {
        let straw = mix(mean * vec3f(1.12, 1.05, 0.85), bladeStraw, green);
        colour = mix(straw * 0.45, straw * 1.25, along);
    }
    let shift = (cell.clump.hue - 0.5) * 2.0 + (more.y - 0.5) * 0.5;
    colour *= vec3f(1.0 + 0.12 * shift, 1.0, 1.0 - 0.2 * shift) * mix(0.88, 1.12, cell.clump.r.y)
        * mix(0.93, 1.07, more.z);
    // Deeper in the turf less of the sky reaches: the blades' own sides and
    // the shade between them, which the turf's layers, all facing up
    // (farCardNormal), would otherwise lose, and it would look lighter than
    // the blades it carries on from.
    colour *= mix(turfDeepShade, 1.0, height) * turfMatch;
    return max(colour, vec3f(0.0));
}

// The flowers among the blades (flowerVertex) carried on in the turf: the
// same slots of each cell (the block above the top), the same chance, kind
// and height, and each comes in as the blades' flowers go (bladeBareShare,
// as they do), so the meadow keeps its flowers past them. A head is four
// texels across (a daisy's spread), met where the view crosses its height
// (TurfWalk's heading, from every layer above it), so it is in the same
// place whichever layer is in front; `cover` is how much of the pixel it covers (TurfPixel),
// which the caller mixes in. The patches' noise is the cell's middle's, near
// enough to the flower's own spot.
const turfFlowerStandOut = 2.0;
const turfFlowerColours = array<vec3f, 4>(
    vec3f(0.74, 0.72, 0.58),   // daisy: build_flowers.py's petal white, a little of its centre
    vec3f(0.80, 0.51, 0.02),   // buttercup: its yellow
    vec3f(0.20, 0.08, 0.49),   // bellflower: its purple
    vec3f(0.51, 0.37, 0.16));  // seed head: its tan seeds
struct TurfFlowerHit {
    colour: vec3f,
    cover: f32,   // how much of the pixel the head covers, 0 none
    along: f32,   // where along the walk the view crosses it (blocks)
}
fn turfFlower(in: VertexOutput, walk: TurfWalk, pixel: TurfPixel, h: f32, tallest: f32, tuft: bool,
        yellow: bool) -> TurfFlowerHit {
    var hit: TurfFlowerHit;
    hit.cover = 0.0;
    let kinds = u32(u.flowerSetup.x);
    if (kinds == 0u || !grassSwitch(grassSwitchFlowers)) { return hit; }
    let share = bladeBareShare(length(in.relative.xz));
    if (share <= 0.0) { return hit; }
    let headRadius = 2.0 / 16.0;
    // The pixel on the layer, as a box round its middle (to half a block).
    let ext = min(pixel.extent, vec2f(0.5));
    let reach = max(ext.x, ext.y) + headRadius;
    // Where on the view's way down the heads can be: between the lowest
    // and the highest a flower stands (u.flowerKinds' heights, scaled as
    // below), under this layer. Every layer looks along the same way, so
    // whichever is in front finds the same heads in the same places.
    var lowest = 1e9;
    var highest = 0.0;
    for (var k = 0u; k < min(kinds, 4u); k++) {
        lowest = min(lowest, u.flowerKinds[k].z * 0.85 * 0.9);
        highest = max(highest, u.flowerKinds[k].z * select(1.0, 1.3, tuft));
    }
    lowest /= tallest;
    highest /= tallest;
    if (lowest > h) { return hit; }
    var near = 0.0;
    var far = 0.0;
    if (walk.fall > 0.0) {
        near = max(h - highest, 0.0) / walk.fall;
        far = min((h - lowest) / walk.fall, near + 3.0);
    }
    let start = pixel.at + walk.heading * near;
    let end = pixel.at + walk.heading * far;
    // The cells that stretch crosses: its first block, its middle's, its last.
    let blocks = array<vec2f, 3>(floor(start + 0.5), floor(0.5 * (start + end) + 0.5), floor(end + 0.5));
    for (var c = 0u; c < 3u; c++) {
        let block = blocks[c];
        if (c == 1u && all(block == blocks[0])) { continue; }
        if (c == 2u && (all(block == blocks[0]) || all(block == blocks[1]))) { continue; }
        let cell = vec3i(i32(block.x), in.blockPos.y + 1, i32(block.y));
        let centre = vec2f(cell.xz);
        // The patches' noise only once a slot could hold a flower near the
        // walk (most have none: the slots' spots are checked first).
        var chance = -1.0;
        var lush = 0.0;
        for (var slot = 0u; slot < 3u; slot++) {
            let r = bladeHash(cell, 8101u + slot);
            if (r.z >= 0.405) { continue; } // the most chance there is, below
            let world = centre + (r.xy - 0.5) * 0.86;
            // Near that stretch at all?
            let toward = clamp(dot(world - start, walk.heading), 0.0, far - near);
            if (length(world - (start + walk.heading * toward)) >= reach) { continue; }
            if (chance < 0.0) {
                let field = smoothstep(0.42, 0.78, bladeNoise(centre * 0.13 + vec2f(17.3, 5.1)));
                lush = smoothstep(0.25, 0.75, bladePatch(centre));
                chance = (0.025 + 0.38 * field) * mix(0.45, 1.0, lush);
                if (yellow) { chance *= 0.6; }
            }
            if (r.z >= chance) { continue; }
            if (bladeHash(cell, 8311u + slot).x >= share) { continue; }
            let r2 = bladeHash(cell, 8209u + slot);
            let flowerKinds = max(min(kinds, flowerKindSeedHead), 1u);
            let wander = vec2f(bladeNoise(world * 0.21), bladeNoise(world * 0.21 + vec2f(9.7, 3.3))) - 0.5;
            let coarse = vec2i(floor((world + wander * 7.0) / 7.0));
            let main = u32(bladeHash(vec3i(coarse.x, 911, coarse.y), 0u).x * f32(flowerKinds));
            var kind = select(u32(r.w * f32(flowerKinds)), main, r2.x < 0.6);
            if (r2.y < mix(0.2, 0.06, lush)) { kind = flowerKindSeedHead; }
            if (yellow) { kind = select(flowerKindButtercup, flowerKindSeedHead, r.w < 0.55); }
            kind = min(kind, kinds - 1u);
            let scale = select(mix(0.85, 1.0, r2.w), mix(1.1, 1.3, r2.w), tuft) * mix(0.9, 1.0, lush);
            let top = max(u.flowerKinds[kind].z, 0.05) * scale / tallest;
            // Where the view crosses the head's height, under this layer.
            if (top > h) { continue; }
            var along = 0.0;
            if (walk.fall > 0.0) { along = (h - top) / walk.fall; }
            let at = pixel.at + walk.heading * along;
            // How much of the pixel the head covers: a far head is a part
            // of one pixel, not all of whichever pixel it falls in.
            let overlap = max(min(at + ext, world + headRadius) - max(at - ext, world - headRadius), vec2f(0.0));
            // Twice its share (turfFlowerStandOut): the blades' heads stand
            // out more than their size, catching the light.
            let cover = clamp(turfFlowerStandOut * overlap.x * overlap.y / max(4.0 * ext.x * ext.y, 1e-6), 0.0, 1.0);
            if (cover <= 0.0 || (hit.cover > 0.0 && along >= hit.along)) { continue; }
            hit.colour = turfFlowerColours[min(kind, 3u)];
            hit.cover = cover;
            hit.along = along;
        }
    }
    return hit;
}

@fragment
fn fs_turfDepth(in: VertexOutput) {
    if (!turfKept(in)) { discard; }
}

// The prepass's question alone (2026-12-01): does turfStrand find anything
// at this texel? The same answer, for less: a strand met keeps it whatever
// the flowers do, and no colour is worked out. Where no strand is met, only
// a flower head covering half the pixel or more keeps it (turfStrand), and
// a head (headRadius 2/16, counted twice: turfFlowerStandOut) can't once
// the pixel's half-extents, held to half a block as turfFlower holds them,
// are both at least 1/8 and multiply to more than 1/16: then the flowers
// aren't looked for at all. From high up that is every pixel. The strand
// walk and the flower search were each about 3 ms of the turf's 10 from
// 77 blocks up, run in the prepass and again in the lit pass.
fn turfKept(in: VertexOutput) -> bool {
    let tuft = (in.flags & tuftAboveFlag) != 0u;
    let tallest = select(turfBareHeight, turfTuftHeight, tuft);
    let here = vec2f(in.blockPos.xz) + in.inBlock.xz;
    let footprint = min(length(dpdx(in.relative)), length(dpdy(in.relative)));
    let pixel = turfPixel(in);
    let size = clamp(exp2(round(log2(max(footprint * 16.0, 1.0)))), 1.0, 16.0);
    let h = in.shell.x;
    if (in.shell.z < turfFillMark + 0.5) { return true; }
    let walk = turfWalk(in, h, tallest);
    if (turfStrandFound(in, walk, here, size, h, tallest, tuft)) { return true; }
    let ext = min(pixel.extent, vec2f(0.5));
    if (ext.x >= 0.125 && ext.y >= 0.125 && ext.x * ext.y > 0.0625) { return false; }
    let mean = toLinear(pictureMean(in.layer).rgb);
    return turfFlower(in, walk, pixel, h, tallest, tuft, pictureGreen(mean) < 0.5).cover >= 0.5;
}

// turfStrandMet's walk, only whether it meets a strand.
fn turfStrandFound(in: VertexOutput, walk: TurfWalk, here: vec2f, size: f32, h: f32, tallest: f32,
        tuft: bool) -> bool {
    let run = walk.run;
    let heading = walk.heading;
    let steps = u32(clamp(ceil(run * 16.0 / size), 1.0, turfStepsHere(in)));
    let a = bladeClumpAt(here);
    var b = a;
    if (run > 0.25 * curvedClumpSpacing) { b = bladeClumpAt(here + heading * run); }
    let lush = smoothstep(0.25, 0.75, bladePatch(here + heading * run * 0.5));
    for (var i = 0u; i < steps; i++) {
        let along = run * f32(i) / f32(steps);
        let at = here + heading * along;
        let height = h - along * walk.fall;
        let cell = turfCell(floor((at + 0.5) * 16.0 / size), size, a, b, lush, tuft, in.shell.w, tallest);
        if (cell.s >= height) { return true; }
    }
    return false;
}

// Far turf light (2026-11-30): in a chunk on two layers or one, where the
// view met the strand (`along` blocks across the ground from where it
// entered the layer, on down the view), for the lighting and the positions
// the AO and the reflections read. Its walk goes up to several blocks, and
// the layer's own place there darkened the far turf in streaks along the
// block rows (the AO saw a step at every block). Nearer chunks keep the
// layer's place, as before: their walks are a block or so.
fn turfMetAt(in: VertexOutput, along: f32) -> VertexOutput {
    var out = in;
    if (in.shell.z < -3.5) {
        let view = normalize(in.relative);
        out.relative = in.relative + view * (along / max(length(view.xz), 1e-4));
    }
    return out;
}

@fragment
fn fs_turf(input: VertexOutput) -> GBuffer {
    let strand = turfStrand(input, min(length(dpdx(input.relative)), length(dpdy(input.relative))), turfPixel(input));
    if (strand.a < 0.5) { discard; }
    return turfLit(input, strand);
}

// Far turf light (2026-11-30): the fill under a thinned chunk's layers, on
// its own after them (depth Less, not in the prepass). It never discards, so
// what lies behind the layers' strands is skipped before it is shaded; drawn
// as one more layer of the prepass it cost about as much as a walking one.
@fragment
fn fs_turfFill(input: VertexOutput) -> GBuffer {
    let strand = turfStrand(input, min(length(dpdx(input.relative)), length(dpdy(input.relative))), turfPixel(input));
    return turfLit(input, strand);
}

// The turf among and past the far cards, to the curved blades drawn there
// instead (2026-12-01, with the far cards' colour matched; measured at
// 1920x1080 in test2, row by row and by piece in a tinted run):
// Both only on a top with tall grass on 3 or more of the 8 blocks round it
// (tuftNearFlag, a tuft or a bare top); round one or two it matched.
// - Looked down on (30 blocks up over the lawn), such a top's turf came
//   out about 1.13 of the
//   blades on screen where the cards stood thick: the tall blades lean over
//   the tops round them and shade them. Where the tall grass was sparse it
//   matched. So green tops' turf there is darkened as the view steepens
//   (as the cards are, bladeCardColour), among the cards only (fading out
//   as they do, u.grassFar). Dry blades looked down on are light straw:
//   no change.
// - Seen across the field (the eye low over it), past the cards the turf on
//   and beside tall grass was darker than the tall blades drawn there
//   instead (dry about 0.75 on screen, green 0.8), which stand over the
//   short grass round them and are what is seen. Where the cards stand
//   they do that, and it matched. So it is brightened from about where the
//   cards start to fade (u.grassFar.x, 6 blocks either side) and past
//   them, only while the view is that flat.
// A snowy top's turf is left as it was (not measured).
const turfAboveGreen = vec3f(0.82, 0.85, 0.75);
const turfOnTuftFlatGreen = vec3f(1.4, 1.3, 1.4);
const turfOnTuftFlatDry = vec3f(1.8, 1.7, 1.7);
const turfFlatFrom = 0.05;   // the sine of the view's angle down: all of it below
const turfFlatTo = 0.25;     // none above
fn turfAmongCards(in: VertexOutput) -> vec3f {
    if (!bladeCardOption(bladeCardMatched) || !bladeCardsDrawn()) { return vec3f(1.0); }
    if ((in.flags & tuftNearFlag) == 0u) { return vec3f(1.0); }
    let mean = toLinear(pictureMean(in.layer).rgb);
    if (mean.b > 0.3) { return vec3f(1.0); }
    let green = pictureGreen(mean);
    let sine = clamp(-normalize(in.relative).y, 0.0, 1.0);
    let band = 1.0 - smoothstep(u.grassFar.x, u.grassFar.y, length(in.relative.xz));
    let steep = smoothstep(bladeCardSteepFrom, bladeCardSteepTo, sine);
    var f = mix(vec3f(1.0), turfAboveGreen, steep * band * green);
    let flat = mix(turfOnTuftFlatDry, turfOnTuftFlatGreen, green);
    let past = smoothstep(u.grassFar.x - 6.0, u.grassFar.x + 6.0, length(in.relative.xz));
    f *= mix(vec3f(1.0), flat, past * (1.0 - smoothstep(turfFlatFrom, turfFlatTo, sine)));
    return f;
}

fn turfLit(input: VertexOutput, strand: vec4f) -> GBuffer {
    let footprint = max(length(dpdx(input.relative)), length(dpdy(input.relative)));
    let in = turfMetAt(input, strand.a - 1.0);
    var t: Texels;
    t.albedo = vec4f(fromLinear(clamp(strand.rgb * turfAmongCards(input), vec3f(0.0), vec3f(1.0))), 1.0);
    t.normalMap = vec3f(0.5, 0.5, 1.0);
    t.material = vec3f(0.05, 0.0, 0.0);
    t.ao = 1.0;
    t.water.p = vec2f(0.0);
    t.water.dx = vec2f(0.0);
    t.water.dy = vec2f(0.0);
    t.footprint = footprint;
    let s = shade(in, t, true);
    var lit = s.color;
    if (!lobeView()) { lit = reflectSurface(in, s).color; }
    var out: GBuffer;
    out.color = vec4f(applyFog(in, lit), 1.0);
    out.position = vec4f((u.view * vec4f(in.relative, 1.0)).xyz, s.roughness);
    out.normal = packNormal(s.normal);
    out.bloom = vec4f(s.bloom, 0.0);
    return out;
}
