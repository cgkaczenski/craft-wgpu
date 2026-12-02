// Milestones 6-12: chunk faces. The WebGPU counterpart of
// rendering/defaultShader.vert and .frag: positions and albedo (6-8), their
// transparency and water peel (9), the G-buffer (11) and the lighting (12).
//
// One instance per block face, read from the face arena with instance step
// mode: the same 16 bytes Chunk::bake writes for OpenGL (bigGpuBuffer.cpp's
// setupVertexAttributes):
//   bytes 0-1  orientation (short): low 13 bits the corner table row, 0-5
//              cube faces, 6-9 grass, 10-15 leaves, 22-35 water, then
//              models; bits 13-15 flowing water's level (water faces only)
//   bytes 2-3  texture index (short): low 11 bits the texture, high 5 colors
//              (on water, which way it runs: waterFlowWaves)
//   bytes 4-15 block position (ivec3, world blocks); y packs light in bits
//              16-23 and flags in 24-31 (flag bit 0: water)
//
// The four corners come from vertexData, the table Renderer builds in
// recreateBlockGeometryData: 4 corners x 3 floats per orientation. OpenGL
// drew them as a triangle fan of indices 0,1,2,3; WebGPU has no fans, so a
// 4-vertex triangle strip visits them as 0,1,3,2 -- the same quad, the same
// counter-clockwise winding.
//
// Textures (milestone 7): the face's texture index picks a slot of the old
// bindless handle table (4 slots per block: albedo, normal, material,
// parallax). textureLayers maps each slot to a layer of blockTextures, one
// 128x128 texture_2d_array built by blockTextures.wgsl. UVs come from the
// same per-orientation table as GL's u_vertexUV, and need no flip: the array
// stores rows bottom first, as GL did (docs/roadmap.md, "Conventions").
//
// Transparency (milestone 9): water, ice and glass are drawn after the opaque
// faces by four pipelines that share this module (wgpuWorld.cpp has the pass
// order). fs_waterDepth writes the nearest water surface's depth; fs_blend
// draws the transparent faces with alpha blending, in the mode its pipeline's
// `passMode` override sets:
//   0  the peel: only what lies beyond the nearest water surface
//   1  the final pass, water reading the peel (what is under it)
//   2  the final pass without a peel (the game's waterType 0)
//   3  fs_reflect, the half-size reflections, marching ssrRayMarch's steps
//   4  fs_reflect, marching the depth pyramid (ssrHizMarch)
// Group 1 holds the copies the peel reads: depth and color, read texel by
// texel at the fragment's own pixel, as GL samples them at the pixel center.
//
// Decals (milestone 10a): the block-breaking crack. vs_main again, on the
// six faces of the block being broken, with the `zBias` override pulling
// them toward the camera, and fs_decal sampling one frame of crack.png.
//
// G-buffer (milestone 11): the opaque faces are drawn twice into fboMain's
// targets (four here: the roughness rides in the positions' alpha, see
// wgpuWorld.cpp's GBufferSlot). fs_depth is the depth prepass (zpass.frag:
// depth only, the alpha test still cutting leaves); fs_main then runs once
// per visible pixel, with depth compare Equal, writing GBuffer below. Both
// passes must compute the same depth for Equal to hold, hence @invariant on
// the position.
//
// Lighting (milestone 12): lighting.wgsl, GL's lit path. fs_main and
// fs_blend both shade with it, into the HDR target's linear light; the
// composite tone maps it for the screen.
//
// Reflections (milestone 17): GL's SSR, inside the lit shader as there.
// Smooth faces march their reflected ray through last frame's positions
// and take last frame's color where it lands. fs_blend now writes the
// positions and normals too (GL's transparent passes draw into all of
// fboMain but its bloom), so the AO and the next frame's reflections see
// the water's surface, not the lake bed.
//
// Animation (18-parity): defaultShader.vert's grass and leaf sway, in
// animatedCorner, which every vertex entry point goes through (the
// prepass, the solid and transparent passes and the shadow maps move alike);
// and defaultShader.frag's moving water textures: the caustics on what lies
// in water, and the normal of water's sides.
//
// Water (no longer GL's): its surface moves and tilts by a sum of waves
// (waterWaves), and its colour is a mirror of the sky and the world by
// Fresnel's share over what is under it, dimmed by depth (waterColour).
//
// Conventions (docs/roadmap.md): positions camera-relative, depth 0..1.

#include "world.wgsl"
#include "lighting.wgsl"

@group(0) @binding(1) var<storage, read> vertexData: array<f32>;
@group(0) @binding(2) var<storage, read> vertexUV: array<f32>;
@group(0) @binding(3) var<storage, read> textureLayers: array<u32>;
@group(0) @binding(4) var blockTextures: texture_2d_array<f32>;
// Nearest, nearest mip, repeat, max LOD 4: the GL texture parameters, less
// the 4x anisotropy WebGPU only allows with linear filtering.
@group(0) @binding(5) var blockSampler: sampler;
// The grass bushes' second UV set. Far grass stays the face's own
// sprite. The near card clump samples the card atlas with these UVs.
@group(0) @binding(17) var<storage, read> bushAtlasUV: array<f32>;
@group(0) @binding(18) var rooibosAlbedo: texture_2d<f32>;
@group(0) @binding(19) var rooibosNormal: texture_2d<f32>;
@group(0) @binding(20) var rooibosMaterial: texture_2d<f32>;
@group(0) @binding(21) var rooibosSampler: sampler;
// The near card clump (grassCardBench.glb). blade.w 2 samples these instead
// of the rooibos atlas. The sampler is the rooibos one.
@group(0) @binding(22) var cardAlbedo: texture_2d<f32>;
@group(0) @binding(23) var cardNormal: texture_2d<f32>;
@group(0) @binding(24) var cardMaterial: texture_2d<f32>;
// Roadmap M6: the flowers' atlas (grassFlowers_atlas.png, painted by
// tools/blender/build_flowers.py), read texel for texel (textureLoad).
@group(0) @binding(25) var flowerAtlas: texture_2d<f32>;

// 18-parity: the water's textures (GL's u_dudv, u_dudvNormal, u_caustics:
// waterDUDV.png, normal.png, caustics), tiled across the world by the
// block's xz. wgpu2d stores rows top first where gl2d stored them bottom
// first, so waterRead negates v to land on GL's texel (they repeat).
@group(0) @binding(13) var dudvTexture: texture_2d<f32>;
@group(0) @binding(14) var dudvNormalTexture: texture_2d<f32>;
@group(0) @binding(15) var causticsTexture: texture_2d<f32>;
@group(0) @binding(16) var waterSampler: sampler; // linear, mipmapped, repeat

// The frame group: the peel's inputs (transparent passes) and the sky
// behind the world, for the fog (milestone 14; GL's u_skyTexture, read at
// the pixel). Bound for the opaque and transparent lit passes.
@group(1) @binding(0) var peelDepth: texture_depth_2d;
@group(1) @binding(1) var peelColor: texture_2d<f32>;
@group(1) @binding(3) var skyColor: texture_2d<f32>;

// The decal's crack.png: 10 frames side by side (milestone 10a).
@group(1) @binding(2) var crackTexture: texture_2d<f32>;

// Milestone 17, also in the frame group: last frame's HDR color (GL's
// fboLastFrame, RGBA8: clamped to 0..1) and view-space positions
// (fboLastFramePositions), sampled as GL's FBO textures are (linear,
// clamped).
@group(1) @binding(4) var lastFrameColor: texture_2d<f32>;
@group(1) @binding(5) var lastFramePositions: texture_2d<f32>;
@group(1) @binding(6) var lastFrameSampler: sampler;

// O17: the transparent faces' reflections at half size (fs_reflect), for
// the final pass to read (halfReflection). Group 2 of the peel and final
// passes; bindings 1 and 2, as the grass's group 2 has 0.
@group(2) @binding(1) var reflectionColor: texture_2d<f32>;
@group(2) @binding(2) var reflectionDistance: texture_2d<f32>;
// And group 2 of the reflection pass: last frame's view depth at half size
// (in r), what its rays march instead of the positions.
@group(2) @binding(3) var lastHalfDepth: texture_2d<f32>;
// Or, with the Hi-Z march (the reflection pass's passMode 4), this frame's
// depth without the nearest water, as a pyramid (hiz.wgsl).
@group(2) @binding(4) var hizDepth: texture_2d<f32>;

override passMode: u32 = 1u;

// zpass.vert's u_zBias, added to clip z. GL's depth is (z/w + 1)/2 and this
// one is z/w, so half the bias moves the depth by the same amount.
override zBias: f32 = 0.0;

struct FaceInput {
    @location(0) orientationAndTexture: vec2i,
    @location(1) position: vec3i,
};

struct VertexOutput {
    // @invariant: the prepass and the solid pass are different pipelines,
    // and Equal needs them to land on the same depth bit for bit.
    @invariant @builtin(position) position: vec4f,
    @location(0) uv: vec2f,
    // The face's albedo, normal map and material map layers (GL's
    // v_textureSampler, v_normalSampler, v_materialSampler).
    @location(1) @interpolate(flat) layer: u32,
    @location(6) @interpolate(flat) normalLayer: u32,
    @location(7) @interpolate(flat) materialLayer: u32,
    // GL's v_ambientMultiplier: the orientation's fixed darkening.
    @location(2) @interpolate(flat) ambientMultiplier: f32,
    // Camera-relative position, for the view direction.
    @location(3) relative: vec3f,
    @location(4) @interpolate(flat) normal: vec3f,
    // Flag bits: 0 water, 1 in water, 4-7 the AO shape; 8 the top of a cube
    // (not in the face's data: faceVertex sets it), where puddles lie; 16-23
    // on water's surface, the solid blocks around it (shoreFoam).
    @location(5) @interpolate(flat) flags: u32,
    // The block's position and the point within it (GL's fragmentPositionI
    // and fragmentPositionF), for the point lights.
    @location(8) @interpolate(flat) blockPos: vec3i,
    // (Not named `fragment`: a reserved word in Metal Shading Language,
    // which wgpu translates this to without renaming struct members.)
    @location(9) inBlock: vec3f,
    // The baked light byte: sky light high nibble, block light low.
    @location(10) @interpolate(flat) light: u32,
    // The paint (the texture index's high 5 bits), 0 for none.
    @location(11) @interpolate(flat) colors: u32,
    // The PSX look's texture coordinates: the same uv, interpolated straight
    // across the screen, without perspective correction (`linear`), as the
    // PlayStation mapped textures. faceUV picks.
    @location(12) @interpolate(linear) affineUV: vec2f,
    // x: 0 for a block's face; for a grass blade (vs_blade), 1 plus how far
    // up the blade, 0 at the root to 1 at the tip. For a blade, y is its
    // own tint, z how much of it has given way to its sprite, 0..1, and w
    // which blade it is (bladeDissolved); for a face, y is how much of a
    // tall-grass sprite has given way to blades, 0..1 (spriteDissolved).
    @location(13) blade: vec4f,
    // For a shell layer (vs_shell): x its height among the layers, above 0
    // to under 1, y which layer it is, zw the place on the block's top, 0..1
    // each way (the demo's uv). 0 for everything else.
    @location(14) shell: vec4f,
    // Where a grass-bush card sits on the rooibos atlas. 0 for every other face.
    @location(15) atlasUV: vec2f,
};

// The texture coordinates to read with: affine in the PSX look.
fn faceUV(in: VertexOutput) -> vec2f {
    return select(in.uv, in.affineUV, u.psx.w != 0.0);
}

// defaultShader.vert's vertexColor: a fixed darkening per orientation (front,
// back, top, bottom, left, right; grass; leaves).
const vertexColor = array<f32, 16>(
    0.95, 0.85, 1.0, 0.8, 0.85, 0.95,
    0.95, 0.95, 0.95, 0.95,
    0.95, 0.85, 1.0, 0.8, 0.85, 0.95,
);

// defaultShader.vert's normals: the cube faces, in orientation order.
const faceNormals = array<vec3f, 6>(
    vec3f(0.0, 0.0, 1.0), vec3f(0.0, 0.0, -1.0), vec3f(0.0, 1.0, 0.0),
    vec3f(0.0, -1.0, 0.0), vec3f(-1.0, 0.0, 0.0), vec3f(1.0, 0.0, 0.0),
);

// defaultShader.vert's waterMask: which corners of the water orientations
// (22-35) are on the surface, where they drop 0.08 of a block and the waves
// move them.
const waterMask = array<f32, 56>(
    1.0, 1.0, 0.0, 0.0,  0.0, 1.0, 1.0, 0.0,  1.0, 1.0, 1.0, 1.0,
    0.0, 0.0, 0.0, 0.0,  0.0, 1.0, 1.0, 0.0,  1.0, 1.0, 0.0, 0.0,
    1.0, 1.0, 1.0, 1.0,  1.0, 1.0, 1.0, 1.0,  1.0, 1.0, 1.0, 1.0,  1.0, 1.0, 1.0, 1.0,
    0.0, 0.0, 1.0, 1.0,  1.0, 0.0, 0.0, 1.0,  1.0, 0.0, 0.0, 1.0,  0.0, 0.0, 1.0, 1.0,
);

// defaultShader.vert's grassMask: the corners of grass (6-9) that sway,
// its top two.
const grassMask = array<f32, 16>(
    1.0, 1.0, 0.0, 0.0,  0.0, 1.0, 1.0, 0.0,  1.0, 1.0, 0.0, 0.0,  0.0, 0.0, 1.0, 1.0,
);

const stripToCorner = array<u32, 4>(0u, 1u, 3u, 2u);

fn cornerShape(row: i32, corner: u32) -> vec3f {
    let base = u32(row) * 12u + corner * 3u;
    return vec3f(vertexData[base], vertexData[base + 1u], vertexData[base + 2u]);
}

// A textureLayers entry: the layer, and in the top byte how many blocks the
// texture spans (BlocksLoader::spannedTextures; 0 or 1 for one block).
const layerMask = 0x00FFFFFFu;

fn wrapCell(a: i32, n: i32) -> i32 { return ((a % n) + n) % n; }

const topOfCubeFlag = 256u;
// Flag bit 2 (Chunk::bake): a plain tall-grass plant's sprite, which gives
// way to blades near the camera (vs_blade).
const tallGrassFlag = 4u;
// Flag bit 3 (Chunk::bake): ground grass blades stand on, the top of a grass
// block open to the air or of anything under tall grass (bladeGround). Under
// tall grass the position's y also has bit 15, which arrives as
// tuftAboveFlag (past the flags byte, as topOfCubeFlag is).
const bladeGroundFlag = 8u;
const tuftAboveFlag = 512u;
// A plant's crossed sprite (a flower, a cobweb: orientations 6-9) or the
// tall-grass tuft, set here, past the flags byte: it takes the sun as the
// ground does (sunFacing).
const plantSpriteFlag = 1024u;
// A half-detail face (roadmap P1): the LOD1 rows, two blocks a side, its
// inBlock -0.5..1.5. Set here, past the flags byte.
const halfDetailFlag = 2048u;
// Set here, past the flags byte: the grass's edge laid on a block beside a
// grass block (Chunk::bake's decals, orientations 88-91), darkened as the
// grass top beside it is (grassDecalTint).
const grassDecalFlag = 16384u;
// Set by faceVertex (2026-11-25): the face moves by itself (the wind's
// grass and leaves, water's waves, the far tufts), for the G-buffer's
// movesByItself.
const movesFlag = 16777216u;
// A leaf block's face (Chunk::bake sets bit 14 of the position's y; past
// the flags byte): its sides catch the sun as a canopy's do (sunFacing).
const leafFlag = 32768u;
// The same bit on a grass top (bladeGroundFlag, never a leaf) or a far tuft
// (tallGrassFlag): tall grass on 3 or more of the blocks round it
// (Chunk::bake), thick tall grass, as
// tuftNearFlag (2026-12-01; grass.wgsl's turfAmongCards).
const tuftNearFlag = 67108864u;
const grassDecalFirst = 88;
// Half-detail water's surface: how much deeper than it is the water is
// drawn, in half blocks (Chunk::bake), in flag bits 12-13 here.
const halfDetailExcessShift = 12u;
// Chunk.cpp's lod1Parts: the half-detail rows are 82 + the cube face (84 the top).
const halfDetailFirst = 82;
const halfDetailTop = 84;
// Optimization roadmap O2: a merged face (Chunk::bake's mergeFaces), set
// here: it covers several blocks, and unmergeFace takes each pixel back to
// its own block's face.
const mergedFlag = 33554432u;

// A texture across span x span blocks: which of its slices this block's face
// shows. The slices go up the texture array from the bottom row, left to
// right. Which world axes the face's u and v run along (and which way) comes
// from its corners and their UVs, so the next block along shows the next
// slice whichever way the UV table lays the face out. Cube faces only.
fn spannedLayer(entry: u32, orientation: i32, block: vec3i) -> u32 {
    let base = entry & layerMask;
    let span = i32(entry >> 24u);
    if (span < 2 || orientation < 0 || orientation >= 6) { return base; }

    let o = u32(orientation);
    let p0 = cornerShape(orientation, 0u);
    let e1 = cornerShape(orientation, 1u) - p0;
    let e2 = cornerShape(orientation, 2u) - p0;
    let t0 = vec2f(vertexUV[o * 8u], vertexUV[o * 8u + 1u]);
    let d1 = vec2f(vertexUV[o * 8u + 2u], vertexUV[o * 8u + 3u]) - t0;
    let d2 = vec2f(vertexUV[o * 8u + 4u], vertexUV[o * 8u + 5u]) - t0;
    let det = d1.x * d2.y - d2.x * d1.y;
    if (abs(det) < 1e-4) { return base; }
    let alongU = vec3i(round((e1 * d2.y - e2 * d1.y) / det));
    let alongV = vec3i(round((e2 * d1.x - e1 * d2.x) / det));

    let column = wrapCell(dot(block, alongU), span);
    let row = wrapCell(dot(block, alongV), span);
    return base + u32(column + row * span);
}

fn biasUp(a: f32) -> f32 { return (a + 0.75) / 1.75; }
fn biasUp2(a: f32) -> f32 { return ((a + 1.0) / 2.0) / 2.0 + 0.5; }

// How far each flowing-water level (1-7) lowers the water's surface below a
// source's, in blocks.
const waterLevelDrop = 0.11;

// How far a corner of water's surface lies below a source's surface. Each
// corner's height is the average of the water around it (Chunk::bake's
// waterCorners), 4 bits a corner (corner x + 2 z): 0-14 half levels down,
// 15 up at the block's top (water stands over a block beside it). `corner`
// is in the block, about its middle (-0.5 to 0.5).
fn waterCornerDrop(surface: u32, corner: vec3f) -> f32 {
    let k = select(0u, 1u, corner.x > 0.0) + select(0u, 2u, corner.z > 0.0);
    let code = (surface >> (4u * k)) & 0xFu;
    if (code == 15u) { return -0.08; }
    return f32(code) * waterLevelDrop * 0.5;
}

// The tilt of water's surface from its corners: its normal, waves aside.
fn waterSurfaceNormal(surface: u32) -> vec3f {
    let d0 = waterCornerDrop(surface, vec3f(-0.5, 0.5, -0.5));
    let d1 = waterCornerDrop(surface, vec3f(0.5, 0.5, -0.5));
    let d2 = waterCornerDrop(surface, vec3f(-0.5, 0.5, 0.5));
    let d3 = waterCornerDrop(surface, vec3f(0.5, 0.5, 0.5));
    // Heights are minus the drops: rising along x and z by these.
    let riseX = ((d0 + d2) - (d1 + d3)) * 0.5;
    let riseZ = ((d0 + d1) - (d2 + d3)) * 0.5;
    return normalize(vec3f(-riseX, 1.0, -riseZ));
}

// ---- The water's waves ----------------------------------------------------
// The surface as a sum of travelling waves, each a sine sharpened into a
// crest (exp(sin x - 1): narrow tops, wide flat troughs), from 26 blocks
// long to a quarter of a block (after the fbm water of Garrett Gunnell's
// Water repository, itself after GPU Gems' sum of sines). Each wave pushes
// the ones after it along its own direction, toward its crest, which gathers
// the small waves on the fronts of the large ones.
//
// The waves' vectors are whole numbers of turns across 1024 blocks and their
// rates whole numbers of turns in 1024 seconds, so the sea is the same
// every 1024 blocks and seconds: positions and the clock (u.animation.z)
// are wrapped to that and the floats stay exact however far from the origin
// or long the game has run. The rates are deep water's (the square root of
// g times the wave number, longer waves faster), slowed to three quarters.
//
// The long waves are low (blocks' shores are a block high) and the short
// ones as steep as waves get. The first waveVertexCount move the surface's
// corners (animatedCorner); all of them tilt its normal (fs_blend).
const waveCount = 12;
const waveVertexCount = 4;
const waveTile = 1024.0;
const waveVector = array<vec2f, 12>(
    vec2f(0.2208932, 0.1043107),
    vec2f(0.1902136, 0.3190680),
    vec2f(0.5706409, -0.0184078),
    vec2f(0.1533981, 0.8590292),
    vec2f(1.2333206, -0.5215535),
    vec2f(1.3805827, 1.4848934),
    vec2f(2.1659809, -2.1659809),
    vec2f(-1.2026409, 4.4976317),
    vec2f(6.8722339, -1.2149128),
    vec2f(-7.4060592, 7.4060592),
    vec2f(5.3750687, -14.7630311),
    vec2f(-23.1815177, 2.0309906),
);
const waveNumber = array<f32, 12>(0.244284, 0.371464, 0.570938, 0.872618, 1.339066, 2.027540, 3.063160,
    4.655646, 6.978797, 10.473749, 15.711093, 23.270318);
const waveRate = array<f32, 12>(1.1596895, 1.4296701, 1.7732818, 2.1966605, 2.7182140, 3.3440781, 4.1110685,
    5.0682725, 6.2034183, 7.6024088, 9.3081954, 11.3330501);
const waveAmplitude = array<f32, 12>(0.049123, 0.050000, 0.050000, 0.050000, 0.050000, 0.050000, 0.050000,
    0.036515, 0.024359, 0.013796, 0.007818, 0.004486);
// exp(sin x - 1) on average, taken off so the waves leave the water's level
// where it was.
const waveMean = 0.4658;
// How far a wave pushes the ones after it, in its own heights.
const waveDrag = 1.6;

// The wind raises them (u.grass.y: 0.35 in clear weather, 1 in a storm).
fn waveStrength() -> f32 {
    return mix(0.85, 1.9, clamp((u.grass.y - 0.35) / 0.65, 0.0, 1.0));
}

struct Waves {
    height: f32,   // above the still surface, in blocks
    slope: vec2f,  // the height's change along x and z
    lost: f32,     // the slopes' variance of the waves too small to show
};

// The first `count` waves at `p` (a world xz, wrapped to waveTile).
// `footprint` is how much of the world a pixel covers there, in blocks: a
// wave less than four pixels long fades out (it would only flicker) and its
// tilt goes into `lost`, which the surface takes as roughness, so far water
// keeps the sun's glitter as a wide sheen.
fn waterWaves(p: vec2f, count: i32, footprint: f32) -> Waves {
    var w: Waves;
    w.height = 0.0;
    w.slope = vec2f(0.0);
    w.lost = 0.0;
    let strength = waveStrength();
    var q = p;
    for (var i = 0; i < count; i++) {
        let k = waveVector[i];
        let number = waveNumber[i];
        let amplitude = waveAmplitude[i] * strength;
        let shown = 1.0 - smoothstep(0.25, 0.5, footprint * number / (2.0 * PI));
        let x = dot(k, q) - waveRate[i] * u.animation.z;
        let crest = exp(sin(x) - 1.0);
        let change = amplitude * crest * cos(x); // of the height, per radian
        w.height += amplitude * (crest - waveMean) * shown;
        w.slope += k * change * shown;
        let tilt = amplitude * number * 0.3;
        w.lost += tilt * tilt * (1.0 - shown * shown);
        q -= k / number * change * waveDrag;
    }
    return w;
}

// ---- Running water ---------------------------------------------------------
// Water that runs (down the slope of its surface) says which way in its
// face's colour bits (Chunk::bake): 1-8 one of eight directions, and 9 on
// a side where it falls (water over it, or an edge it pours over).

const waterFalling = 9u;

// The direction of a flow code 1-8, along x and z (each -1, 0 or 1).
fn flowDirection(code: u32) -> vec2i {
    let cell = i32(select(code, code - 1u, code <= 4u));
    return vec2i(cell % 3 - 1, cell / 3 - 1);
}

// The waves of running water at `p` (a world xz, wrapped to waveTile): three
// short, steep waves that travel the way it runs, each a little to one side
// of it, over the still water's own (which are halved there). Their vectors
// are whole numbers of turns across the waves' tile whichever of the eight
// ways they are turned, and their rates whole turns in its time, as the
// others' are. Returns the surface's slope.
const flowWaveTurns = array<vec2i, 3>(vec2i(700, 90), vec2i(1100, -170), vec2i(1750, 260));
const flowWaveRates = array<f32, 3>(1600.0, 2304.0, 3392.0);
const flowWaveAmplitude = array<f32, 3>(0.030, 0.018, 0.010);

fn waterFlowWaves(p: vec2f, code: u32, footprint: f32) -> vec2f {
    let d = flowDirection(code);
    // Running along a diagonal the vectors come out longer by the square
    // root of two (they are still whole numbers); the rates go up to match
    // (by 45/32, which keeps them whole) and the heights down.
    let diagonal = d.x != 0 && d.y != 0;
    let stretch = select(1.0, 1.40625, diagonal);
    var slope = vec2f(0.0);
    for (var i = 0; i < 3; i++) {
        let turns = flowWaveTurns[i];
        let k = vec2f(vec2i(turns.x * d.x - turns.y * d.y, turns.x * d.y + turns.y * d.x)) * (2.0 * PI / waveTile);
        let number = length(k);
        let shown = 1.0 - smoothstep(0.25, 0.5, footprint * number / (2.0 * PI));
        let amplitude = flowWaveAmplitude[i] / stretch;
        let x = dot(k, p) - flowWaveRates[i] * stretch * (2.0 * PI / waveTile) * u.animation.z;
        slope += k * (amplitude * exp(sin(x) - 1.0) * cos(x) * shown);
    }
    return slope;
}

// A fall: on a side of water, streaks of foam running down it. How much
// foam at a pixel, 0..1, and the cell of the foam's grid it is in (the
// grid lies on the face: along it and up it).
struct FallFoam {
    amount: f32,
    cell: vec2i,
};

fn fallFoam(in: VertexOutput, footprint: f32) -> FallFoam {
    var f: FallFoam;
    // Along the face: z on a face that looks along x, else x.
    let alongX = abs(in.normal.x) < 0.5;
    let along = select(f32(in.blockPos.z & 1023) + in.inBlock.z, f32(in.blockPos.x & 1023) + in.inBlock.x, alongX);
    let up = f32(in.blockPos.y) + in.inBlock.y;
    f.cell = vec2i(floor(vec2f(along + 0.5, up + 0.5) * f32(foamCells)));
    // The streaks: a noise six cells wide and twenty-four tall, falling
    // three blocks a second, with a finer one over it. (The clock wraps
    // every 1024 seconds; 1024 * 3 * 32 cells is a whole number.)
    let fallen = i32(floor(u.animation.z * 3.0 * f32(foamCells)));
    let streak = vec2i(f.cell.x * 4, f.cell.y + fallen);
    let noise = 0.65 * groundNoise(streak, 24, 31) + 0.35 * groundNoise(vec2i(streak.x * 2, streak.y), 11, 32);
    f.amount = 0.85 * smoothstep(0.5, 0.82, mix(noise, 0.55, smoothstep(0.02, 0.08, footprint)));
    return f;
}

// Running water's surface: streaks of foam drawn out the way it runs (its
// flow code 1-8), a few cells across and many long, carried downstream a
// block and a half a second. On the surface's own grid of foam cells
// (foamCell), so it dithers as the rest of the foam does; along and across
// are whole numbers of cells whichever of the eight ways it runs. How much
// foam at a pixel, 0..1. (The clock wraps every 1024 seconds; 1024 * 1.5 *
// 32 cells is a whole number.)
fn flowFoam(in: VertexOutput, footprint: f32) -> f32 {
    let d = flowDirection(in.colors);
    let cell = foamCell(in);
    let along = cell.x * d.x + cell.y * d.y;
    let across = cell.y * d.x - cell.x * d.y;
    let carried = i32(floor(u.animation.z * 1.5 * f32(foamCells)));
    // Six cells across, thirty-six long, with a finer one over it.
    let streak = vec2i(across * 6, along - carried);
    let noise = 0.65 * groundNoise(streak, 36, 33) + 0.35 * groundNoise(vec2i(streak.x * 2, streak.y), 15, 34);
    return 0.75 * smoothstep(0.54, 0.8, mix(noise, 0.5, smoothstep(0.02, 0.08, footprint)));
}

// A world xz wrapped to the waves' tile.
fn waveCoordinate(p: vec2f) -> vec2f {
    return p - waveTile * floor(p / waveTile);
}

// How much of the wind's sway the grass keeps at a distance (2026-11-25):
// all of it out to 0.4 of the grass's reach, none past 0.6 (19 and 29
// blocks at reach 48), so the far cards, the last blades before they hand
// over to them and the far flowers stand still. Swaying, they moved under a
// pixel a frame, faster than the TAA could follow: it clipped them, and
// what was thinner than a pixel came and went with the jitter (the user's
// snapshot 2026-11-25_05-52-05, the meadow at the crosshair, 38 blocks
// off). Ahead of the 0.62 where the blades begin to give way to the cards,
// so the hand-over happens with both still. `away` is the flat distance
// from the camera, in blocks.
fn grassSwayShare(away: f32) -> f32 {
    return 1.0 - smoothstep(u.grass.x * 0.4, u.grass.x * 0.6, away);
}

// Whether the grass sways at all at that distance: the setting on and
// within grassSwayShare's fade.
fn grassSways(away: f32) -> bool {
    return grassSwitch(grassSwitchSway) && grassSwayShare(away) > 0.0;
}

// The same for the leaves (2026-11-25): all of the sway out to 19 blocks,
// none past 29 (the grass's distances at its default reach of 48, fixed,
// as the leaves don't go with the grass's reach). Swaying far off, they
// moved under a pixel a frame and the TAA, told they moved, dropped its
// history: their see-through holes came and went with the jitter, and
// their swaying shadows flickered over them (the user's snapshot
// 2026-11-25_17-25-37, the trees at the crosshair, 30-60 blocks off).
fn leafSwayShare(away: f32) -> f32 {
    return 1.0 - smoothstep(19.0, 29.0, away);
}

fn leavesSway(away: f32) -> bool {
    return grassSwitch(grassSwitchSway) && leafSwayShare(away) > 0.0;
}

// The flat distance from the camera of a block at `facePosition` (its
// whole-number position, as floats): integers first, so it is exact far
// from the origin.
fn awayOfBlock(facePosition: vec3f) -> f32 {
    return length(vec2f(vec2i(facePosition.xz) - u.positionInt.xz) - u.positionFloat.xz);
}

// defaultShader.vert's calculateVertexPos: a corner of the face within its
// block, moved by the animation (u.animation.x, GL's u_timeGrass) as GL
// moves it. `facePosition` is the block's position, as floats. `surface`
// is water's surface, its corners' heights (waterCornerDrop), 0 for a source.
fn animatedCorner(orientation: i32, corner: u32, facePosition: vec3f, surface: u32, tuft: bool) -> vec3f {
    let t = u.animation.x;
    // Roadmap F6: the grass standing still, its waves not summed.
    let grassStill = !grassSwitch(grassSwitchSway);
    if (tuft) {
        if (grassStill) { return bladeCardTurned(orientation, cornerShape(orientation, corner), facePosition); }
        // The far grass bush (grassBushFar.glb). Its cards are not the crossed
        // sprite's rows, so a corner sways when it is off the ground.
        var shape = bladeCardTurned(orientation, cornerShape(orientation, corner), facePosition);
        let mask = select(0.0, 1.0, shape.y > -0.2);
        let dir = normalize(vec2f(0.5, 1.0));
        let dir2 = normalize(vec2f(0.9, 1.0));
        let speed = 2.0;
        let frequency = 2.5;
        let amplitude = 0.15;
        let offset = biasUp(cos((facePosition.x * dir.x + facePosition.z * dir.y - t * speed) * frequency))
            * amplitude;
        let offset2 = biasUp2(sin((facePosition.x * dir2.x + facePosition.z * dir2.y - t * speed) * frequency))
            * amplitude;
        let keep = mask * grassSwayShare(awayOfBlock(facePosition));
        shape.x += keep * (offset * dir.x + offset2 * dir.x);
        shape.z += keep * (offset * dir.y + offset2 * dir.y);
        return shape;
    }
    if (orientation >= 22 && orientation < 36) {
        // Water: its surface corners down 0.08, then the long waves
        // (GL moved them by two sines).
        var shape = cornerShape(orientation, corner);
        let mask = waterMask[u32(orientation - 22) * 4u + corner];
        let waves = waterWaves(waveCoordinate(facePosition.xz + shape.xz), waveVertexCount, 0.0);
        // Flowing water: its top corners lower, each as the water around it.
        // (The corners are about the block's middle: its top is at 0.5.)
        let top = select(0.0, 1.0, shape.y > 0.0);
        shape.y += mask * (waves.height - 0.08 - top * waterCornerDrop(surface, shape));
        return shape;
    }
    if (orientation >= 10 && orientation < 16) {
        // Leaves: the cube faces' rows, every corner wandering on sines.
        // Still with the grass (the Grass sway setting off) and far off
        // (leafSwayShare), 2026-11-25.
        let leafKeep = leafSwayShare(awayOfBlock(facePosition));
        if (grassStill || leafKeep <= 0.0) { return cornerShape(orientation - 10, corner); }
        var shape = cornerShape(orientation - 10, corner);
        var offset = vec3f(0.0);
        offset.y = 0.01 * sin((t / 0.2) + shape.x + facePosition.x);
        offset.y += 0.04 * sin(t + shape.z + facePosition.z);
        let xz = 0.05 * sin((t / 2.0) + shape.xz + facePosition.xz)
            + 0.02 * cos((t / 3.0) + shape.xz + facePosition.xz);
        offset.y += 0.010 * cos(t + shape.x + facePosition.x);
        offset.y += 0.02 * cos((t / 2.0) + shape.z + facePosition.z);
        offset.x = xz.x;
        offset.z = xz.y;
        return shape + offset * leafKeep;
    }
    if (orientation >= 6 && orientation < 10) {
        if (grassStill) { return cornerShape(orientation, corner); }
        // Grass: the top corners pushed along one direction by two waves.
        var shape = cornerShape(orientation, corner);
        let mask = grassMask[u32(orientation - 6) * 4u + corner];
        let dir = normalize(vec2f(0.5, 1.0));
        let dir2 = normalize(vec2f(0.9, 1.0));
        let speed = 2.0;
        let frequency = 2.5;
        let amplitude = 0.15;
        let offset = biasUp(cos((facePosition.x * dir.x + facePosition.z * dir.y - t * speed) * frequency))
            * amplitude;
        let offset2 = biasUp2(sin((facePosition.x * dir2.x + facePosition.z * dir2.y - t * speed) * frequency))
            * amplitude;
        let keep = mask * grassSwayShare(awayOfBlock(facePosition));
        shape.x += keep * (offset * dir.x + offset2 * dir.x);
        shape.z += keep * (offset * dir.y + offset2 * dir.y);
        return shape;
    }
    return cornerShape(orientation, corner);
}

// O2: where a merged face's corner goes. The face covers size.x by size.y
// of its blocks (half detail: two a side) along U and V, Chunk::bake's
// mergeFaces's axes: x then z on a top or bottom, x or z then y up a side.
// A corner on the far side of U or V moves out by the extra blocks, and its
// texture coordinates go on at the rate they change between this corner
// and the one beside it, so the texture repeats once a block as before.
struct MergedCorner {
    shift: vec3f,
    uv: vec2f,
};
fn mergedCorner(orientation: i32, corner: u32, size: vec2u) -> MergedCorner {
    let half = orientation >= halfDetailFirst;
    let side = select(orientation, orientation - halfDetailFirst, half);
    let unit = select(1.0, 2.0, half);
    let middle = select(0.0, 0.5, half);
    var axisU = vec3f(1.0, 0.0, 0.0);
    var axisV = vec3f(0.0, 1.0, 0.0);
    if (side == 2 || side == 3) { axisV = vec3f(0.0, 0.0, 1.0); }
    if (side == 4 || side == 5) { axisU = vec3f(0.0, 0.0, 1.0); }
    let p = cornerShape(orientation, corner);
    let grow = select(vec2f(0.0), (vec2f(size) - 1.0) * unit,
        vec2f(dot(p, axisU), dot(p, axisV)) > vec2f(middle));
    let o = u32(orientation);
    let t = vec2f(vertexUV[o * 8u + corner * 2u], vertexUV[o * 8u + corner * 2u + 1u]);
    var perU = vec2f(0.0);
    var perV = vec2f(0.0);
    for (var c = 0u; c < 4u; c++) {
        let d = cornerShape(orientation, c) - p;
        let dt = vec2f(vertexUV[o * 8u + c * 2u], vertexUV[o * 8u + c * 2u + 1u]) - t;
        let du = dot(d, axisU);
        let dv = dot(d, axisV);
        if (abs(du) > 0.5 && abs(dv) < 0.01) { perU = dt / du; }
        if (abs(dv) > 0.5 && abs(du) < 0.01) { perV = dt / dv; }
    }
    var out: MergedCorner;
    out.shift = axisU * grow.x + axisV * grow.y;
    out.uv = perU * grow.x + perV * grow.y;
    return out;
}

// O2: a merged face's pixel, as its own block's face: the block, the place
// in it and the texture's coordinates (repeating once a block, so taking
// the fraction). Everything after (the AO, puddles, snow, point lights)
// then works per block as before. The texture's derivatives must come from
// the coordinates before this (readTexels' gradUV), not after: the fraction
// jumps at every block's edge.
fn unmergeFace(face: VertexOutput) -> VertexOutput {
    var f = face;
    if ((f.flags & mergedFlag) == 0u) { return f; }
    let unit = select(1.0, 2.0, (f.flags & halfDetailFlag) != 0u);
    let n = abs(f.normal);
    var across = vec3f(1.0);
    if (n.x >= n.y && n.x >= n.z) { across.x = 0.0; }
    else if (n.y >= n.z) { across.y = 0.0; }
    else { across.z = 0.0; }
    let shift = vec3i(max(floor((f.inBlock + 0.5) / unit), vec3f(0.0)) * across * unit);
    f.blockPos += shift;
    f.inBlock -= vec3f(shift);
    f.uv = fract(f.uv);
    f.affineUV = fract(f.affineUV);
    return f;
}

// One corner of a face, placed by the camera: what every vertex entry point
// starts from.
fn faceVertex(vertexIndex: u32, face: FaceInput, forShadow: bool) -> VertexOutput {
    // The orientation: the corner table has over 5000 rows (the models), so
    // the low 13 bits. The attribute is a signed short: read its 16 bits
    // unsigned.
    let water = (u32(face.position.y >> 24) & 1u) != 0u;
    let orientationBits = u32(face.orientationAndTexture.x) & 0xFFFFu;
    var orientation = i32(orientationBits & 0x1FFFu);
    let textureIndex = u32(face.orientationAndTexture.y) & 0x07FFu;
    var colors = (u32(face.orientationAndTexture.y) & 0xF800u) >> 11u;
    // Water's orientations are all under 128, and its surface's corners
    // (waterCornerDrop) ride above them: shape bits 7-15 hold the low 9
    // bits, the flag byte's bits 2-7 the next 6 and the colour's top bit
    // (its flow code needs 4) the last.
    var surface = 0u;
    if (water) {
        orientation = i32(orientationBits & 0x7Fu);
        surface = (orientationBits >> 7u) | (((u32(face.position.y) >> 26u) & 0x3Fu) << 9u)
            | ((colors >> 4u) << 15u);
        colors = colors & 0xFu;
    }

    // O2: a merged face's size, one less each way, in y's bits 8-13 and the
    // shape's 13-15 (Chunk::bake's mergeFaces; free on everything but water).
    var mergeSize = vec2u(1u);
    if (!water) {
        let m = ((u32(face.position.y) >> 8u) & 0x3Fu) | (((orientationBits >> 13u) & 7u) << 6u);
        mergeSize = vec2u((m & 0xFu) + 1u, (m >> 4u) + 1u);
    }
    let merged = mergeSize.x > 1u || mergeSize.y > 1u;

    // The light and flag bytes ride in y's high bits.
    // y is 0-255. Above it, bit 15 is a flag (tuftAboveFlag); on water's
    // surface bits 8-15 are its shore (shoreFoam), handed on in the flags'
    // bits 16-23.
    let blockPosition = vec3i(face.position.x, face.position.y & 0xFF, face.position.z);
    let light = u32(face.position.y >> 16) & 0xFFu;
    let aboveY = (u32(face.position.y) >> 8u) & 0xFFu;
    // (On water only the flag byte's two low bits are flags.)
    let flagByte = u32(face.position.y >> 24) & select(0xFFu, 0x3u, water);
    let groundTop = (flagByte & (bladeGroundFlag | tallGrassFlag)) != 0u;
    let flags = flagByte
        | select(select(0u, tuftAboveFlag, (aboveY & 0x80u) != 0u)
            | select(0u, select(leafFlag, tuftNearFlag, groundTop), (aboveY & 0x40u) != 0u), aboveY << 16u, water);

    let corner = stripToCorner[vertexIndex];
    let facePosition = vec3f(blockPosition);
    // Tall grass is the tuft model, not orientations 6-9. Flowers and cobwebs
    // still use those rows.
    let tuft = (flags & tallGrassFlag) != 0u;
    // Roadmap M7: the far tuft's faces drawn as the cards pictured from the
    // curved blades (bladeCardFace), a face past theirs not at all.
    var bladeCard = -1;
    if (tuft) {
        bladeCard = bladeCardFace(orientation);
        if (bladeCard >= 0) { orientation = i32(u.grassFar.w) + (orientation - i32(u.grassFar.z)); }
    }
    var shape = animatedCorner(orientation, corner, facePosition, surface, tuft);
    // The Grass bench's card width and height (u.farCardTune[4]), from the
    // ground up.
    if (bladeCard >= 0) {
        let size = u.farCardTune[4].xy;
        shape = vec3f(shape.x * size.x, -0.5 + (shape.y + 0.5) * size.y, shape.z * size.x);
    }
    // The corner before a merged face's stretch, for the normal.
    let flatShape = shape;
    var mergedUV = vec2f(0.0);
    if (merged) {
        let m = mergedCorner(orientation, corner, mergeSize);
        shape += m.shift;
        mergedUV = m.uv;
    }
    // Half-detail water's surface (roadmap P1): the same long waves as
    // full detail's, and as far under the block's top, so it moves and
    // catches the sun the same way where half detail begins.
    if (water && orientation == halfDetailTop) {
        let waves = waterWaves(waveCoordinate(facePosition.xz + shape.xz), waveVertexCount, 0.0);
        shape.y += waves.height - 0.08;
    }
    if (tuft && grassSwitch(grassSwitchTuftJitter) && bladeCard == -1) {
        // Off the block's middle and wider by the same hash as its near bush
        // (bushVertex), so the rows aren't straight past the bush's reach
        // and a tuft doesn't move at the hand-off.
        let vary = bladeHash(blockPosition, 6011u);
        let widen = mix(1.0, 1.25, vary.w);
        shape = vec3f(shape.x * widen, shape.y, shape.z * widen)
            + vec3f((vary.x - 0.5) * 0.2, 0.0, (vary.y - 0.5) * 0.2);
    }

    // A tall-grass sprite where blades grow instead: toward the camera it
    // loses its texels one by one (spriteDissolved) while its tuft's blades
    // come in one by one (vs_blade, by the same distance), so neither is
    // seen to shrink or grow. Wholly gone, it is no more than a point. The
    // same in the nearest of the sun's shadow maps, where the blades cast
    // their own shadows (vs_bladeShadow); in the farther two the sprite
    // stays, and its shadow is the tuft's.
    // Toward the end of that cascade the sprite comes back into it as the
    // blades' shadows go (bladeShadowShare).
    var dissolve = 0.0;
    if ((flags & tallGrassFlag) != 0u && u.grass.x > 0.0 && (!forShadow || shadowCascade == 0u)) {
        let away = length(vec2f(blockPosition.xz - u.positionInt.xz) - u.positionFloat.xz);
        var spriteShare = tuftCardShare(away, blockPosition);
        if (forShadow) { spriteShare = max(spriteShare, 1.0 - bladeShadowShare(away)); }
        dissolve = 1.0 - spriteShare;
        if (dissolve >= 1.0) { shape = vec3f(0.0, -0.5, 0.0); }
    }
    // Far out the cards fade the same way, a texel at a time, into the
    // ground's grass tint, and are not drawn past u.grassFar.y, in every
    // shadow cascade too: before half-detail chunks begin, where they used
    // to vanish all at once (wgpuWorld's setGrassFarCards).
    if (tuft && (!grassSwitch(grassSwitchFarCards) || bladeCard == -2)) { shape = vec3f(0.0, -0.5, 0.0); }
    if (tuft && u.grassFar.y > 0.0) {
        let away = length(vec2f(blockPosition.xz - u.positionInt.xz) - u.positionFloat.xz);
        dissolve = max(dissolve, smoothstep(u.grassFar.x, u.grassFar.y, away));
        if (dissolve >= 1.0) { shape = vec3f(0.0, -0.5, 0.0); }
    }

    // Integer difference first, then the fraction: exact however far the
    // world is from the origin.
    let relative = vec3f(blockPosition - u.positionInt.xyz) - u.positionFloat.xyz + shape;

    var ambientMultiplier = 1.0;
    if (orientation >= 0 && orientation < 16 && !water) { ambientMultiplier = vertexColor[orientation]; }
    else if (tuft) { ambientMultiplier = vertexColor[6]; }

    // defaultShader.vert's normals: the table for cube faces and still
    // water's six, and for every other shape (grass, leaves, flowing water,
    // models) the plane of three of its animated corners, as GL takes it.
    var normal: vec3f;
    if (orientation >= 0 && orientation < 6) { normal = faceNormals[orientation]; }
    // Water's surface tilts as its corners slope (still water's lies flat).
    else if (orientation == 24) { normal = waterSurfaceNormal(surface); }
    else if (orientation >= 22 && orientation < 28) { normal = faceNormals[orientation - 22]; }
    else {
        let p2 = animatedCorner(orientation, (corner + 1u) % 4u, facePosition, surface, tuft);
        let p3 = animatedCorner(orientation, (corner + 2u) % 4u, facePosition, surface, tuft);
        normal = normalize(cross(p3 - p2, flatShape - p2));
    }

    // UVs are indexed by the orientation itself, leaves included
    // (defaultShader.vert's calculateUVs).
    let uvBase = u32(orientation) * 8u + corner * 2u;

    var out: VertexOutput;
    out.position = u.viewProjection * vec4f(relative, 1.0);
    out.position.z += zBias * 0.5;
    // The PSX look's wobble; the prepass, the lit passes and the decal all
    // come through here, so they still land on the same depth.
    out.position = psxSnap(out.position);
    out.uv = vec2f(vertexUV[uvBase], vertexUV[uvBase + 1u]) + mergedUV;
    out.atlasUV = vec2f(bushAtlasUV[uvBase], bushAtlasUV[uvBase + 1u]);
    out.affineUV = out.uv;
    // A block's four slots: albedo, normal map, material map, parallax.
    out.layer = spannedLayer(textureLayers[textureIndex], orientation, blockPosition);
    out.normalLayer = textureLayers[textureIndex + 1u] & layerMask;
    out.materialLayer = textureLayers[textureIndex + 2u] & layerMask;
    out.ambientMultiplier = ambientMultiplier;
    out.relative = relative;
    out.normal = normal;
    out.flags = flags | select(0u, topOfCubeFlag, orientation == 2)
        | select(0u, plantSpriteFlag, tuft || (orientation >= 6 && orientation < 10))
        | select(0u, halfDetailFlag, orientation >= halfDetailFirst && orientation < halfDetailFirst + 6)
        | select(0u, grassDecalFlag, orientation >= grassDecalFirst && orientation < grassDecalFirst + 4)
        | select(0u, movesFlag, water || (orientation >= 10 && orientation < 16 && leavesSway(awayOfBlock(facePosition)))
            || ((tuft || (orientation >= 6 && orientation < 10)) && grassSways(awayOfBlock(facePosition))))
        | select(0u, ((u32(face.position.y) >> 26u) & 3u) << halfDetailExcessShift, water && orientation == halfDetailTop)
        | select(0u, mergedFlag, merged);
    out.blockPos = blockPosition;
    out.inBlock = shape;
    out.light = light;
    out.colors = colors;
    // blade.w 1: a far grass card. It keeps the sprite (mixRooibos). z:
    // whether its feet fade to the roots' colour (grassSpriteGreen).
    out.blade = vec4f(0.0, dissolve, select(0.0, 1.0, tuft && grassSpriteGreen(textureIndex)),
        select(0.0, 1.0, tuft));
    // Roadmap M7: a card pictured from the blades: its tuft's biome's
    // picture (blade.w 1.25, bladeCard).
    if (bladeCard >= 0) {
        let slot = bladeCardSlot(textureIndex, blockPosition, u32(bladeCard));
        out.layer = textureLayers[slot] & layerMask;
        out.normalLayer = textureLayers[slot + 1u] & layerMask;
        out.materialLayer = textureLayers[slot + 2u] & layerMask;
        out.blade.w = bladeCardMark + 0.002 * f32(bladeCardBiome(textureIndex));
    }
    return out;
}

@vertex
fn vs_main(@builtin(vertex_index) vertexIndex: u32, face: FaceInput) -> VertexOutput {
    return faceVertex(vertexIndex, face, false);
}

// The grass blades, the card bush and the shells (roadmap G1: a file of its
// own, for a grass-only project to include too).
#include "grass.wgsl"

// Milestone 13: the sun's shadow maps (renderShadow, zpass.vert with the
// cascade's matrix). The same corner, placed by a cascade's matrix instead
// of the camera's; fs_depth's alpha test lets leaves and grass cast their
// cut-out shapes. Each cascade is its own pipeline, picked by this override.
override shadowCascade: u32 = 0u;

@vertex
fn vs_shadow(@builtin(vertex_index) vertexIndex: u32, face: FaceInput) -> VertexOutput {
    var out = faceVertex(vertexIndex, face, true);
    out.position = u.shadowMatrices[shadowCascade] * vec4f(out.relative, 1.0);
    return out;
}

// Far grass (blade.w 1) keeps the sprite already sampled. The near card
// clump (blade.w 2) samples the card atlas on its own. textureSampleLevel
// keeps those reads out of the derivative path.
struct RooibosTexel {
    albedo: vec4f,
    normalMap: vec3f,
    material: vec3f,
};

fn mixRooibos(in: VertexOutput, albedo: vec4f, normalMap: vec3f, material: vec3f) -> RooibosTexel {
    var r: RooibosTexel;
    r.albedo = albedo;
    r.normalMap = normalMap;
    r.material = material;
    // blade.x is a generated blade, whose w means which blade it is.
    // Far grass (blade.w 1) stays the sprite passed in.
    if (in.blade.x > 0.0 || in.blade.w < 2.0) { return r; }
    // Roadmap M6: a flower (blade.w 3), its atlas's texel; the alpha keeps
    // the texel's kind for flowerColour.
    if (in.blade.w > 2.5) {
        let size = vec2i(textureDimensions(flowerAtlas));
        let texel = clamp(vec2i(floor(in.atlasUV * vec2f(size))), vec2i(0), size - 1);
        r.albedo = textureLoad(flowerAtlas, texel, 0);
        r.normalMap = vec3f(0.5, 0.5, 1.0);
        // Matte (lighting.wgsl's material: roughness (1 - r)^2, so 0.1 is
        // about 0.8; 1 would be 0.09, a mirror that showed the sky as blue
        // and pink spots on the petals).
        r.material = vec3f(0.1, 0.0, 0.0);
        return r;
    }
    if (u.bush.w <= 0.0) { return r; }
    let uv = in.atlasUV;
    r.albedo = textureSampleLevel(cardAlbedo, rooibosSampler, uv, 0.0);
    r.normalMap = textureSampleLevel(cardNormal, rooibosSampler, uv, 0.0).rgb;
    r.material = textureSampleLevel(cardMaterial, rooibosSampler, uv, 0.0).rgb;
    return r;
}

// The depth prepass (zpass.frag): no color, only the alpha test.
@fragment
fn fs_depth(face: VertexOutput) {
    // O2: a merged face's texture read per block, with the derivatives of
    // the coordinates across the whole face.
    let gradUV = faceUV(face);
    let in = unmergeFace(face);
    let sampled = textureSampleGrad(blockTextures, blockSampler, faceUV(in), in.layer, dpdx(gradUV), dpdy(gradUV));
    let albedo = mixRooibos(in, sampled, vec3f(0.5, 0.5, 1.0), vec3f(1.0, 0.0, 0.0)).albedo;
    if (albedo.a <= 0.0 || spriteDissolved(in)) { discard; }
}

fn isWater(in: VertexOutput) -> bool {
    return (in.flags & 1u) != 0u;
}

// ---- 18-parity: the water's moving textures --------------------------------
// defaultShader.frag's getDudvCoords family: GL's coordinates, each the
// base -blockPos.zx + uv scaled (some with v negated), plus an offset that
// moves with u.animation.y (GL's u_waterMove). The reads sit in branches
// (water, faces in water), where textureSample is not allowed, so each
// coordinate carries its screen derivatives for textureSampleGrad: the
// base's, taken in readTexels while the flow is still uniform, scaled as the
// coordinate is (GL's derivatives of the offsets that come from other reads
// are left out).

const waterSpeed = 15.0;

struct WaterCoord {
    p: vec2f,
    dx: vec2f,
    dy: vec2f,
};

fn scaledCoord(c: WaterCoord, p: vec2f, scale: vec2f) -> WaterCoord {
    var r: WaterCoord;
    r.p = p * scale;
    r.dx = c.dx * scale;
    r.dy = c.dy * scale;
    return r;
}

fn dudvCoords(base: WaterCoord, speed: f32) -> WaterCoord {
    let m = u.animation.y * speed;
    return scaledCoord(base, base.p + vec2f(m, m / 2.0), vec2f(1.0 / 20.0));
}

fn dudvCoords3(base: WaterCoord, speed: f32) -> WaterCoord {
    let m = u.animation.y * speed;
    return scaledCoord(base, base.p - vec2f(m, m / 3.0), vec2f(0.1, -0.1));
}

fn dudvCoords5(base: WaterCoord, speed: f32) -> WaterCoord {
    let m = u.animation.y * speed;
    return scaledCoord(base, base.p + vec2f(m, m / 2.0), vec2f(1.0 / 50.0));
}

// GL's texture(t, c.p + shift), with v negated for wgpu2d's row order.
fn waterRead(t: texture_2d<f32>, c: WaterCoord, shift: vec2f) -> vec4f {
    let flip = vec2f(1.0, -1.0);
    return textureSampleGrad(t, waterSampler, (c.p + shift) * flip, c.dx * flip, c.dy * flip);
}

// applyNormalMap's water branch: two reads of normal.png, the first nudging
// the second, flattened to a fifth of its tilt; a texel for applyNormalMap.
fn waterNormalTexel(base: WaterCoord) -> vec3f {
    let first = waterRead(dudvNormalTexture, dudvCoords3(base, waterSpeed / 3.0), vec2f(0.0)).rg;
    let n = waterRead(dudvNormalTexture, dudvCoords5(base, waterSpeed * 2.0), first * 0.04).rgb;
    return vec3f(0.5, 0.5, 1.0) + (vec3f(n.x, n.y, 0.0) - vec3f(0.5, 0.5, 0.0)) * 0.2;
}

// The caustics on a face under water: caustics.png's channels read a little
// apart (chromatic aberration), its coordinates wobbled by two dudv reads.
fn causticsColor(base: WaterCoord) -> vec3f {
    let dudv = waterRead(dudvTexture, dudvCoords(base, waterSpeed * 2.0), vec2f(0.0)).rg
        + waterRead(dudvTexture, dudvCoords5(base, waterSpeed), vec2f(0.0)).rg;
    let c = dudvCoords(base, 5.0);
    var coords = scaledCoord(c, c.p, vec2f(3.0)); // causticsTextureScale
    coords.p += dudv / 10.0;
    let aberration = 0.004;
    let power = 0.8;
    let strength = 1.4;
    return vec3f(
        pow(waterRead(causticsTexture, coords, vec2f(0.0)).r, power),
        pow(waterRead(causticsTexture, coords, vec2f(aberration)).g, power),
        pow(waterRead(causticsTexture, coords, vec2f(aberration * 2.0)).b, power)) * strength;
}

// Every texture the lighting reads, read before anything branches on the
// pixel: textureSample takes derivatives, so it must stay in uniform
// control flow.
struct Texels {
    albedo: vec4f,
    normalMap: vec3f,
    material: vec3f,
    ao: f32,
    water: WaterCoord, // the base of the water's texture coordinates
    footprint: f32,    // how much of the world the pixel covers, in blocks (waterWaves)
};

// `gradUV`: the texture coordinates the derivatives are taken of: faceUV of
// the face before unmergeFace (O2), which runs on across a merged face where
// the per-block ones jump at each block's edge.
fn readTexels(in: VertexOutput, gradUV: vec2f) -> Texels {
    var t: Texels;
    let uv = faceUV(in);
    let dx = dpdx(gradUV);
    let dy = dpdy(gradUV);
    t.albedo = textureSampleGrad(blockTextures, blockSampler, uv, in.layer, dx, dy);
    t.normalMap = textureSampleGrad(blockTextures, blockSampler, uv, in.normalLayer, dx, dy).rgb;
    t.material = textureSampleGrad(blockTextures, blockSampler, uv, in.materialLayer, dx, dy).rgb;
    let rooibos = mixRooibos(in, t.albedo, t.normalMap, t.material);
    t.albedo = rooibos.albedo;
    t.normalMap = rooibos.normalMap;
    t.material = rooibos.material;
    let aoGrad = aoCoordinate(in.flags, gradUV);
    t.ao = textureSampleGrad(aoTexture, aoSampler, aoCoordinate(in.flags, uv), dpdx(aoGrad), dpdy(aoGrad)).r;
    t.water.p = vec2f(-f32(in.blockPos.z), -f32(in.blockPos.x)) + uv;
    t.water.dx = dpdx(t.water.p);
    t.water.dy = dpdy(t.water.p);
    t.footprint = max(length(dpdx(in.relative)), length(dpdy(in.relative)));
    return t;
}

// ---- The rain on the ground -----------------------------------------------
// While it rains (u.wet.x rises, and falls again after), what the open sky
// reaches gets wet: darker and shinier. Past a point puddles fill on the
// tops of blocks, in the low places of a height made of noise, so they grow
// from their middles as it goes on raining and shrink back as it dries. A
// puddle is flat and smooth: it mirrors the sky and what stands around it
// (reflectPuddle), more the shallower the view. While rain falls, rings
// spread on it.
//
// All of it per texel of the world's grid, 16 to a block, as the held light
// is: a puddle's edge runs along texels and its rings are made of them, like
// the pictures on the blocks. In whole numbers, so it is the same however
// far the world is from the origin.

// Three numbers 0..1 for a point of a whole-number grid and a `salt`.
fn groundHash(p: vec2i, salt: i32) -> vec3f {
    var h = bitcast<u32>(p.x) * 0x8da6b343u ^ bitcast<u32>(p.y) * 0xd8163841u ^ bitcast<u32>(salt) * 0xcb1ab31fu;
    h = (h ^ (h >> 15u)) * 0x2c1b3c6du;
    h = (h ^ (h >> 12u)) * 0x297a2d39u;
    h = h ^ (h >> 15u);
    let h2 = (h ^ (h >> 16u)) * 0x7feb352du;
    let h3 = (h2 ^ (h2 >> 15u)) * 0x846ca68bu;
    return vec3f(f32(h >> 8u), f32(h2 >> 8u), f32(h3 >> 8u)) / 16777216.0;
}

// Which cell of `size` texels a texel is in (rounding down, below zero too).
fn groundCell(texel: vec2i, size: i32) -> vec2i {
    return (texel - vec2i(wrapCell(texel.x, size), wrapCell(texel.y, size))) / size;
}

// Smooth noise 0..1 over the world's texels, `period` texels from one of its
// lattice points to the next.
fn groundNoise(texel: vec2i, period: i32, salt: i32) -> f32 {
    let cell = groundCell(texel, period);
    let f = (vec2f(texel - cell * period) + 0.5) / f32(period);
    let s = f * f * (3.0 - 2.0 * f);
    let a = groundHash(cell, salt).x;
    let b = groundHash(cell + vec2i(1, 0), salt).x;
    let c = groundHash(cell + vec2i(0, 1), salt).x;
    let d = groundHash(cell + vec2i(1, 1), salt).x;
    return mix(mix(a, b, s.x), mix(c, d, s.x), s.y);
}

// Puddles start to fill when the ground is this wet.
const puddlesFrom = 0.3;
// The rings: one drop at a time lands somewhere in each cell of this many
// texels, and its ring spreads this many texels before it is gone.
const ringCell = 12;
const ringReach = 7.0;

struct Rings {
    slope: vec2f,  // the rings' tilt of the surface, along x and z
    crest: f32,    // a ring's crest (above 0) or the trough beside it (below), -1..1
};

// The rings the rain makes at a point `local` texels into its cell of
// ringCell texels, from that cell's drop and its eight neighbours'. Each
// cell has its own pace; each drop of a cell lands somewhere else in it,
// and the lighter the rain (u.wet.y), the more of them are skipped.
fn rainRings(cell: vec2i, local: vec2f) -> Rings {
    var r: Rings;
    r.slope = vec2f(0.0);
    r.crest = 0.0;
    let rain = u.wet.y;
    for (var j = -1; j <= 1; j++) {
        for (var i = -1; i <= 1; i++) {
            let c = cell + vec2i(i, j);
            let pace = groundHash(c, 3);
            let clock = u.animation.x / (0.8 + 0.9 * pace.x) + pace.y * 7.0;
            let drop = groundHash(c, 4 + i32(floor(clock)));
            if (drop.z > rain * 0.85) { continue; }
            let t = fract(clock);
            let away = local - (vec2f(f32(i), f32(j)) + drop.xy) * f32(ringCell);
            let distance = length(away);
            // A crest with a trough either side of it, flattening out as
            // it spreads.
            let across = (distance - t * ringReach) / 1.3;
            let ring = exp(-across * across * 0.5) * (1.0 - t);
            r.crest += cos(across * 2.2) * ring;
            r.slope += away / max(distance, 0.001) * sin(across * 2.2) * ring;
        }
    }
    return r;
}

struct WetGround {
    amount: f32,   // how wet the face is, 0..1
    puddle: f32,   // how much of a puddle this texel is, 0..1
    slope: vec2f,  // the rings' tilt of the puddle's surface (rainRings)
    crest: f32,    // a ring's crest or trough (rainRings)
};

fn groundWet(in: VertexOutput, levels: LightLevels, water: bool) -> WetGround {
    var g: WetGround;
    g.amount = 0.0;
    g.puddle = 0.0;
    g.slope = vec2f(0.0);
    g.crest = 0.0;
    // Not under the snow weather's cover, not water or what is under it,
    // and not what faces down.
    let wetness = u.wet.x * (1.0 - u.wet.z);
    if (wetness <= 0.0 || water || (in.flags & 2u) != 0u || in.normal.y < -0.5) { return g; }
    // Where the open sky reaches (the baked sky light, 15 under it and a
    // level less a block sideways), fading out under a roof's edge. The
    // tops of things take the rain whole, their sides some of it.
    let open = clamp(f32(levels.skyUnchanged - 12) / 3.0, 0.0, 1.0);
    g.amount = wetness * open * mix(0.6, 1.0, max(in.normal.y, 0.0));

    if ((in.flags & topOfCubeFlag) == 0u || wetness <= puddlesFrom || open < 1.0) { return g; }
    let texel = in.blockPos.xz * 16 + vec2i(clamp(floor((in.inBlock.xz + 0.5) * 16.0), vec2f(0.0), vec2f(15.0)));
    // The ground's height, for the water to find the low places of:
    // hollows two blocks or so across, with smaller ones in them.
    let height = 0.6 * groundNoise(texel, 34, 1) + 0.4 * groundNoise(texel, 14, 2);
    let level = mix(0.2, 0.37, smoothstep(puddlesFrom, 1.0, wetness));
    let depth = level - height;
    if (depth <= 0.0) { return g; }
    g.puddle = smoothstep(0.0, 0.025, depth);

    if (u.wet.y <= 0.0) { return g; }
    let cell = groundCell(texel, ringCell);
    let rings = rainRings(cell, vec2f(texel - cell * ringCell) + 0.5);
    g.slope = rings.slope;
    g.crest = rings.crest;
    return g;
}

// The normal a face takes the sun by: its own, but straight up for grass (a
// plant's crossed sprite, a blade), as the ground it stands on. The side of
// a sprite that is seen faces the camera, and a blade's normal is made to,
// so by their own normals the sun lit them on one side of a line through
// the camera and not on the other: looking along a sprite's diagonal
// (yaw 45, 135, 225, 315) the line ran up the middle of the screen, half
// the field in the sun and half out of it, and it moved with the player.
fn isGrass(in: VertexOutput) -> bool {
    return in.blade.x > 0.0 || (in.flags & plantSpriteFlag) != 0u;
}

// The far cards' normal (roadmap M7): one for them all, by the time of day
// alone, as the ground's is. Straight up, tilted toward the sun's side by
// what the curved blades turned to it come to on average (a blade's is half
// way between up and its face turned to the sun; over every way a blade
// faces, that leans toward the sun by 2/pi of its horizontal part), so the
// field still matches the blades where they hand over. Their own face's
// normal came from their swaying corners: the sun's light on every card
// changed as it swayed, a rapid flicker over the far meadow (the user,
// 2026-11-23). Lighting that follows the wind is for later, with the wind.
fn farCardNormal() -> vec3f {
    let across = vec2f(u.sunDirection.x, u.sunDirection.z);
    let reach = length(across);
    var lean = vec3f(0.0);
    if (reach > 0.0001) { lean = vec3f(across.x, 0.0, across.y) / reach * (2.0 / PI); }
    return normalize(vec3f(0.0, 1.0, 0.0) + lean);
}

fn sunFacing(in: VertexOutput) -> vec3f {
    // The turf (grass.wgsl's vs_turf) as the far cards: by the time of day.
    if (isTurf(in)) { return farCardNormal(); }
    // Roadmap G3: a curved blade by its own (rounded) normal, turned to the
    // sun's side, as light through the blade lights both of its faces, and
    // half way to straight up: no line through the camera, as either face
    // takes the sun, and the blades edge on to it darker than those facing it.
    // Roadmap M7: a card pictured from the blades is lit as the blades are
    // on average (farCardNormal), so the far field takes the sun as the
    // blades do where they hand over; straight up, it was darker than they
    // are with the sun anywhere but high.
    if (isBladeCard(in)) {
        // The Grass bench's sun taken (u.farCardTune[1].z): 1 farCardNormal,
        // 0 a normal square to the sun (only the sky's light).
        let k = u.farCardTune[1].z;
        if (abs(k - 1.0) < 0.001) { return farCardNormal(); }
        let toSun = normalize(u.sunDirection.xyz);
        let square = vec3f(0.0, 1.0, 0.0) - toSun * toSun.y;
        let none = select(vec3f(0.0, 1.0, 0.0), normalize(square), length(square) > 0.001);
        return normalize(mix(none, farCardNormal(), k));
    }
    if (in.blade.x > 0.0 && grassSwitch(grassSwitchCurved)) {
        let n = normalize(in.normal);
        let toSun = n * select(-1.0, 1.0, dot(n, u.sunDirection.xyz) >= 0.0);
        return normalize(vec3f(0.0, 1.0, 0.0) + toSun);
    }
    if (isGrass(in)) { return vec3f(0.0, 1.0, 0.0); }
    if (isLeafFace(in)) { return leafSunNormal(in.normal); }
    return in.normal;
}

// A leaf block is a clump of leaves facing every way, not a flat wall: the
// sun lights some of the leaves on any side it reaches. So a leaf face
// takes the sun as if it were turned toward it by sunLightColor.w (0..1):
// at 0.6 a side with the sun straight overhead takes half of what the top
// does, where a stone block's side takes none; a side facing the sun stays
// as it is, one facing away stays dark. Its shadows and its ambient
// light's shade (computeAmbient) go by the same, so at noon the sides
// of the trees are not all in shade.
fn isLeafFace(in: VertexOutput) -> bool {
    return (in.flags & leafFlag) != 0u && in.blade.x == 0.0;
}

fn leafSunNormal(n: vec3f) -> vec3f {
    let toward = n + u.sunDirection.xyz * u.sunLightColor.w;
    return select(n, normalize(toward), dot(toward, toward) > 1e-6);
}

// Water's surface between its waves, and its reflectance looking straight
// at it (an index of refraction of 1.33).
const waterRoughness = 0.11;
const waterF0 = 0.02;

// Milestone 18: with the camera under water, a colour darkens toward the
// underwater colour with distance (GL's computeFogUnderWater).
fn underWaterFog(color: vec3f, distance: f32) -> vec3f {
    if (u.fogParams.z == 0.0) { return color; }
    let fog = pow(exp(-pow(distance / u.underWaterParams.x, u.underWaterParams.y)), 4.0);
    let strength = u.underWaterColor.w;
    return mix(u.underWaterColor.rgb, color, vec3f(fog * strength + (1.0 - strength)));
}

// A face lit: what fs_main and fs_blend both start from.
struct Shaded {
    color: vec3f,   // linear light
    alpha: f32,     // the texture's, made more opaque at grazing angles
    normal: vec3f,  // the normal-mapped normal, toward the eye
    roughness: f32,
    bloom: vec3f,   // the emissive light for bloom
    dotNV: f32,
    F0: vec3f,      // the reflectance at normal incidence
    puddle: f32,    // how much of a puddle it is, 0..1 (groundWet)
    crest: f32,     // a puddle's ring's crest (above 0) or trough (below)
    // For water (waterColour): the ambient light, how much of the sun
    // reaches it, the waves' height there and the surface's tilt from its
    // face, in the world.
    ambient: vec3f,
    shadow: f32,
    waveHeight: f32,
    tilt: vec3f,
    ripple: f32,    // how much foam the rings on it make (surfaceRipples)
};

// defaultShader.frag's lit path (u_shaders on), fog aside.
fn shade(in: VertexOutput, t: Texels, frontFacing: bool) -> Shaded {
    let levels = lightLevels(in.light);
    let water = isWater(in);
    let ao = aoFromTexel(in.flags, t.ao);

    // The sun's shadow, with the face's own normal (GL's v_normal) and the
    // distance ahead of the camera that picks the cascade.
    let viewDepth = -(u.view * vec4f(in.relative, 1.0)).z;
    // A grass blade asks from just above its block: its tuft's sprite is
    // still in the shadow maps, to shade the ground, and would shade the
    // blades standing inside it at random.
    var shadowFrom = in.relative;
    if (in.blade.x > 0.0) { shadowFrom.y += 0.55 - in.inBlock.y; }
    let sunNormal = sunFacing(in);
    let shadow = sunShadow(shadowFrom, viewDepth, dot(u.sunDirection.xyz, sunNormal), in.position.xy);

    let ambient = computeAmbient(withHeldLight(levels, in.relative, in.normal), sunNormal, in.ambientMultiplier,
        (in.flags & 2u) != 0u, ao, shadow);

    var m = material(t.material);
    var albedo = toLinear(t.albedo.rgb);
    if (water) {
        // Water mirrors and lets light through; it has no surface colour of
        // its own (waterColour adds what the water under it sends back), so
        // the lights below leave only their glints. Smooth, not metal.
        albedo = vec3f(0.0);
        m.roughness = waterRoughness;
        m.metallic = 0.0;
    }
    // (On water those bits say which way it runs, not a paint.)
    if (!water) { albedo = paintAlbedo(albedo, in.colors); }
    // Far green cards: the sprite, brought to the near cards' colour so the
    // horizon is not a brighter band of a different green.
    if (!water) { albedo = farGrassColour(in, albedo); }
    // Roadmap M1: a generated blade's colour from root to tip, and the near
    // bush in a yellow or snowy tuft that tuft's colour.
    albedo = bladeColour(in, albedo);
    if (!water) { albedo = bushTuftColour(in, albedo); }
    // Roadmap M6: a flower's stems and leaves the grass's colour.
    albedo = flowerColour(in, albedo, t.albedo.a);
    // The ground under grass, recoloured to the roots' colour. Its own
    // texels' light and dark stay: each is scaled by how it stands to the
    // picture's mean (its last mip), so the top still reads as texels.
    var groundTint = grassGroundTint(in);
    if (groundTint > 0.0) {
        let mean = toLinear(pictureMean(in.layer).rgb);
        groundTint *= pictureGreen(mean);
        let luma = vec3f(0.2126, 0.7152, 0.0722);
        let pattern = clamp(dot(albedo, luma) / max(dot(mean, luma), 0.001), 0.6, 1.6);
        albedo = mix(albedo, grassRootColour * pattern, groundTint);
    }
    albedo = grassDecalTint(in, albedo);
    let rootFade = grassRootFade(in);
    if (rootFade > 0.0) { albedo = mix(albedo, grassRootColour, rootFade * 0.9); }
    // The shade under the blades: roadmap M5's, by the clumps, or the
    // dither's whole texels at bladeGroundShade.
    albedo = bladeGroundShadeOf(in, albedo);
    // Past the blades, the grass painted on the ground (farPaintColour).
    let farPaint = farPaintShare(in);
    if (farPaint > 0.0) { albedo = mix(albedo, farPaintColour(in, t.footprint), farPaint); }
    // Under the shells the top is their layer 0: their colour, at the root.
    if (in.shell.x == 0.0 && shellGround(in)) { albedo = u.shellColour.rgb * shellOcclusion(0.0); }

    // The snow weather's cover: the tops of blocks under the open sky (the
    // sky light above them unblocked) whiten as it snows, keeping some of
    // the texture's shading, and go rough and dull.
    if (u.wet.z > 0.0 && !water && in.normal.y > 0.7 && levels.skyUnchanged >= 15) {
        let cover = u.wet.z * 0.9;
        let shading = dot(albedo, vec3f(0.2126, 0.7152, 0.0722));
        // A speckle per texel (16 to a block), so a snowy block still reads
        // as one.
        let texel = floor(faceUV(in) * 16.0) + vec2f(in.blockPos.xz) * 16.0;
        let speckle = fract(sin(dot(texel, vec2f(12.9898, 78.233))) * 43758.5453);
        let snow = vec3f(0.56, 0.58, 0.62) * (0.75 + 1.1 * sqrt(shading)) * (0.9 + 0.2 * speckle);
        albedo = mix(albedo, snow, cover);
        m.roughness = mix(m.roughness, 0.85, cover);
        m.metallic = mix(m.metallic, 0.0, cover);
    }

    // The rain on the ground: wet, it is darker and shinier (though not
    // smooth enough for reflectSurface's reflections); a puddle is darker
    // still, and as smooth as water.
    let wet = groundWet(in, levels, water);
    if (wet.amount > 0.0) {
        albedo *= mix(1.0, 0.62, wet.amount);
        m.roughness = mix(m.roughness, max(m.roughness * 0.5, 0.46), wet.amount);
        albedo *= mix(1.0, 0.7, wet.puddle);
        m.roughness = mix(m.roughness, 0.07, wet.puddle);
        m.metallic = mix(m.metallic, 0.0, wet.puddle);
    }

    // Water's normal is GL's moving normal.png (18-parity), the rest the
    // block's own normal map. A puddle lies flat over the block's bumps,
    // tilted only by its rings.
    var normalTexel = t.normalMap;
    if (water) { normalTexel = waterNormalTexel(t.water); }
    var N = applyNormalMap(in.normal, normalTexel, frontFacing);
    // A far card's light is the time of day's alone, not its sway's.
    if (isBladeCard(in)) { N = farCardNormal(); }
    // The painted far grass is lit as the far cards are.
    if (farPaint > 0.0) { N = normalize(mix(N, farCardNormal(), farPaint)); }
    if (isTurf(in)) { N = farCardNormal(); }
    // Water's surface (a face that looks up) tilts by its waves instead;
    // the ones too small for this pixel roughen it.
    var waveHeight = 0.0;
    var ringCrest = 0.0;
    var rippleFoam = 0.0;
    if (water && in.normal.y > 0.5) {
        let waves = waterWaves(vec2f(in.blockPos.xz & vec2i(1023)) + in.inBlock.xz, waveCount, t.footprint);
        waveHeight = waves.height;
        var slope = waves.slope;
        // Running water: its own waves, travelling the way it runs.
        if (in.colors >= 1u && in.colors <= 8u) {
            slope = slope * 0.5 + waterFlowWaves(vec2f(in.blockPos.xz & vec2i(1023)) + in.inBlock.xz,
                in.colors, t.footprint);
        }
        // The rain's rings, as on the puddles but smooth (the puddles' are
        // made of texels): under the open sky, and near enough to show (a
        // ring is about a quarter of a block from crest to crest).
        let ringsShown = 1.0 - smoothstep(0.25, 0.5, t.footprint / 0.23);
        if (u.wet.y > 0.0 && levels.skyUnchanged >= 15 && ringsShown > 0.0) {
            let within = (in.inBlock.xz + 0.5) * 16.0;
            let texel = in.blockPos.xz * 16 + vec2i(floor(within));
            let cell = groundCell(texel, ringCell);
            let rings = rainRings(cell, vec2f(texel - cell * ringCell) + fract(within));
            slope -= rings.slope * 0.8 * ringsShown;
            ringCrest = rings.crest * ringsShown;
        }
        // The rings round what meets the surface.
        if (u.animation.w > 0.0) {
            let ripples = surfaceRipples(in, t.footprint);
            slope += ripples.slope;
            rippleFoam = ripples.foam;
        }
        N = normalize(in.normal - vec3f(slope.x, 0.0, slope.y) * in.normal.y);
        if (!frontFacing) { N = -N; }
        // GGX's alpha is the roughness squared, and twice the slopes'
        // variance is alpha squared.
        let alpha = waterRoughness * waterRoughness;
        m.roughness = clamp(sqrt(sqrt(alpha * alpha + 2.0 * waves.lost)), waterRoughness, 0.6);
    }
    // A wave's far side can face away from the eye; the eye sees the near
    // side of the next one instead. Turned just into view.
    if (water) {
        let facing = dot(N, -normalize(in.relative));
        if (facing < 0.03) { N = normalize(N - normalize(in.relative) * (0.03 - facing)); }
    }
    if (wet.puddle > 0.0) {
        let surface = normalize(in.normal + vec3f(wet.slope.x, 0.0, wet.slope.y) * 0.35);
        N = normalize(mix(N, surface, wet.puddle));
    }

    // The caustics: light rippling on faces under water (flag bit 1), on
    // the point lights and the sun.
    var caustics = vec3f(1.0);
    var causticsPower = 0.0;
    if ((in.flags & 2u) != 0u) {
        caustics = causticsColor(t.water);
        causticsPower = dot(caustics, vec3f(0.6, 0.3, 0.1)) * shadow;
    }

    let V = -normalize(in.relative);
    var F0 = mix(vec3f(0.04), albedo, m.metallic);
    if (water) { F0 = vec3f(waterF0); }
    F0 = mix(F0, vec3f(0.02), wet.puddle);

    let blockLights = pointLights(levels, in.blockPos, in.inBlock, m.metallic, m.roughness, V, albedo, N, F0, caustics);
    var sunN = N;
    if (isGrass(in)) { sunN = sunNormal; }
    // A leaf face's own texels' bumps, turned toward the sun as the face is.
    if (isLeafFace(in)) { sunN = leafSunNormal(N); }
    let sunLobes = sunLight(levels, m.metallic, m.roughness, V, albedo, sunN, F0, ao, shadow, caustics);
    let sun = lobesTotal(sunLobes);
    let direct = lobesSum(blockLights, sunLobes);
    let color = lobesTotal(direct);

    var s: Shaded;
    s.dotNV = dot(N, V);
    // Milestone 18: under water, the color darkens toward the underwater
    // color with distance (GL's computeFogUnderWater), before the
    // reflections and the water's own mix, as in GL.
    var lit = color + albedo * ambient;
    // Roadmap M3: the sun through a curved blade, and its sheen.
    lit += bladeLight(in, albedo, sunColourAt(levels), shadow);
    // (Water's is done on its whole colour, in waterColour.)
    if (!water) { lit = underWaterFog(lit, length(in.relative)); }
    // One part of the light alone (roadmap L0), as it left the surface.
    if (lobeView()) { lit = lightShown(direct, albedo * ambient); }
    s.alpha = 1.0 - (1.0 - t.albedo.a) * s.dotNV;
    // GL's ambient without its physically accurate reflections (switched
    // off by a constant): the albedo in the ambient light.
    s.color = lit;
    s.normal = N;
    s.roughness = m.roughness;
    s.bloom = m.emissive * 0.12 * albedo;
    // The brightest caustics glow (GL adds this to out_bloom with the sun).
    if (causticsPower > 1.2) { s.bloom += max(sun, vec3f(4.0)) * 0.0008; }
    if (lobeView()) { s.bloom = vec3f(0.0); }
    s.F0 = F0;
    s.puddle = wet.puddle;
    s.crest = wet.crest + ringCrest;
    s.ambient = ambient;
    s.shadow = shadow;
    s.waveHeight = waveHeight;
    s.tilt = N - select(-in.normal, in.normal, frontFacing);
    s.ripple = rippleFoam;
    return s;
}

// ---- Milestone 17: screen-space reflections -----------------------------
// defaultShader.frag's SSR, RayMarch and BinarySearch (after Imanol
// Fotia's Epsilon Engine). Coordinates stay GL's (x * 0.5 + 0.5 with v
// running up), so its bounds and edge tests read the same; lastUv flips v
// for WebGPU's top-first textures when sampling.

const ssrMinRayStep = 1.0;
const ssrMaxSteps = 50;
const ssrBinarySearchSteps = 20;
const ssrMaxRayStep = 150.2;
const ssrMaxRayDelta = 10.0;

fn ssrProject(p: vec3f) -> vec2f {
    let c = u.projection * vec4f(p, 1.0);
    return c.xy / c.w * 0.5 + 0.5;
}

// Where a point of this frame's view space was on last frame's screen
// (GL's coordinates, as ssrProject's), and its depth in last frame's view:
// the textures the rays march are last frame's (2026-11-30).
struct LastPoint {
    coord: vec2f,
    z: f32,
};
fn ssrLast(p: vec3f) -> LastPoint {
    let q = (u.lastFrameView * vec4f(p, 1.0)).xyz;
    let c = u.lastFrameProjection * vec4f(q, 1.0);
    var r: LastPoint;
    r.coord = c.xy / c.w * 0.5 + 0.5;
    r.z = q.z;
    return r;
}

fn lastUv(coord: vec2f) -> vec2f {
    return vec2f(coord.x, 1.0 - coord.y);
}

// The view-space depth last frame had there. GL asks for mip 2 of a texture
// with one mip and a non-mipmap filter, which reads level 0. `depths` is
// the positions (z), or for O17's half-size pass its half-size depth (r):
// ssrDepthChannel picks which.
var<private> ssrDepthChannel = vec4f(0.0, 0.0, 1.0, 0.0);
fn lastDepthAt(depths: texture_2d<f32>, coord: vec2f) -> f32 {
    return dot(textureSampleLevel(depths, lastFrameSampler, lastUv(coord), 0.0), ssrDepthChannel);
}

struct Ray {
    dir: vec3f,
    hit: vec3f,
    dDepth: f32,
};

// Halves the step, toward the surface, 20 times.
fn ssrBinarySearch(depths: texture_2d<f32>, ray: ptr<function, Ray>, oldValue: vec2f) -> vec2f {
    var found = oldValue;
    for (var i = 0; i < ssrBinarySearchSteps; i++) {
        let last = ssrLast((*ray).hit);
        let coord = last.coord;
        let depth = lastDepthAt(depths, coord);
        if (depth < -1000.0) { continue; }
        found = coord;
        (*ray).dDepth = last.z - depth;
        (*ray).dir *= 0.5;
        if ((*ray).dDepth > 0.0) { (*ray).hit += (*ray).dir; } else { (*ray).hit -= (*ray).dir; }
    }
    let coord = ssrLast((*ray).hit).coord;
    if (!(lastDepthAt(depths, coord) < -1000.0)) { found = coord; }
    return found;
}

struct RayHit {
    coord: vec2f,
    hit: bool,
};

// Steps along `dir` (longer the more the surface faces the eye) until the
// ray is behind what last frame drew, then searches back for the surface.
fn ssrRayMarch(depths: texture_2d<f32>, dir: vec3f, start: vec3f, worldNormal: vec3f, viewDir: vec3f) -> RayHit {
    var ray: Ray;
    ray.dir = dir * mix(ssrMinRayStep, ssrMaxRayStep, abs(dot(worldNormal, viewDir)));
    ray.hit = start;
    ray.dDepth = 0.0;
    var result: RayHit;
    result.coord = vec2f(0.0);
    result.hit = false;
    for (var i = 0; i < ssrMaxSteps; i++) {
        ray.hit += ray.dir;
        let last = ssrLast(ray.hit);
        let coord = last.coord;
        if (coord.x > 1.0 || coord.y > 1.0 || coord.x < -1.0 || coord.y < -1.0) { break; }
        let depth = lastDepthAt(depths, coord);
        if (depth > 1000.0) { continue; }
        if (depth < -1000.0) { continue; }
        ray.dDepth = last.z - depth;
        if ((ray.dir.z - ray.dDepth) < ssrMaxRayStep && ray.dDepth <= 0.0) {
            let found = ssrBinarySearch(depths, &ray, coord);
            if (ray.dDepth < -ssrMaxRayDelta) { break; }
            if (lastDepthAt(depths, found) < -10000.0) { break; }
            result.coord = found;
            result.hit = true;
            break;
        }
    }
    return result;
}

// O17's Hi-Z march (2026-12-01), for the half-size reflection pass (passMode
// 4): the same ray as ssrRayMarch's, walked across this frame's screen
// through the depth pyramid (hiz.wgsl), which has everything drawn so far
// but the nearest water. Where the whole stretch of ray over a cell is
// nearer than anything in it, the ray skips the cell and tries one a level
// up; where it is not, a level down; at level 0 it hits where it passes
// behind what is there (by no more than ssrMaxRayDelta), else goes on.
// Nothing drawn is far, so a ray goes on over the sky to the screen's edge
// (ssrRayMarch stopped there). The colour is last frame's, where the hit
// point was on last frame's screen (ssrLast), as ssrRayMarch's is. Level 0
// is a quarter of the screen each way. A ray that has found nothing in 32
// reads finds nothing (the sky shows): each 32 pixels the GPU runs together
// wait for their slowest ray, and the few that took more (along the far
// hills' outline, behind the cliffs) cost the rest as much again.
const hizLevels = 7;
const hizMaxIterations = 32;
const hizStartLevel = 1;
const hizRayLength = 2000.0;

// A point of this frame's view on the pyramid's level 0 (texels, y down),
// its depth (0..1), and one over its distance. All three run straight
// across the screen along a ray.
fn hizScreen(q: vec3f, size0: vec2f) -> vec4f {
    let c = u.projection * vec4f(q, 1.0);
    let ndc = c.xyz / c.w;
    return vec4f(vec2f(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * size0, ndc.z, 1.0 / c.w);
}

// The distance at a depth (0..1), by this frame's projection.
fn hizDistance(depth: f32) -> f32 {
    return u.projection[3][2] / (depth + u.projection[2][2]);
}

fn ssrHizMarch(pyramid: texture_2d<f32>, dir: vec3f, start: vec3f) -> RayHit {
    var result: RayHit;
    result.coord = vec2f(0.0);
    result.hit = false;
    let size0 = vec2f(textureDimensions(peelDepth)) * 0.25;
    let last = vec2i(textureDimensions(pyramid)) - 1;
    // Kept in front of the near plane.
    var rayLength = hizRayLength;
    let nearZ = -u.planes.x * 1.01;
    if (dir.z > 0.0) { rayLength = min(rayLength, (nearZ - start.z) / dir.z); }
    if (rayLength <= 0.0) { return result; }
    let end = start + dir * rayLength;
    let p0 = hizScreen(start, size0);
    let p1 = hizScreen(end, size0);
    let delta = p1.xy - p0.xy;
    // Where the ray leaves the screen.
    var sMax = 1.0;
    if (delta.x > 0.0) { sMax = min(sMax, (size0.x - p0.x) / delta.x); }
    if (delta.x < 0.0) { sMax = min(sMax, -p0.x / delta.x); }
    if (delta.y > 0.0) { sMax = min(sMax, (size0.y - p0.y) / delta.y); }
    if (delta.y < 0.0) { sMax = min(sMax, -p0.y / delta.y); }
    let texelS = 1.0 / max(max(abs(delta.x), abs(delta.y)), 1e-4);
    // Per texel of x and y, the s it takes (huge where the ray runs along
    // the other axis), and which side of a cell it leaves by.
    let perTexel = 1.0 / select(delta, vec2f(1e-6), abs(delta) < vec2f(1e-6));
    let leaving = step(vec2f(0.0), delta);
    // Off the face it leaves: a block along the ray, and two texels.
    let pStart = hizScreen(start + dir, size0);
    var s = max(distance(pStart.xy, p0.xy) / max(distance(p1.xy, p0.xy), 1e-4), 2.0 * texelS);
    var level = hizStartLevel;
    for (var i = 0; i < hizMaxIterations; i++) {
        if (s >= sMax) { break; }
        let p = p0.xy + delta * s;
        let cellSize = f32(1u << u32(level));
        let cell = floor(p / cellSize);
        let toEdges = abs(((cell + leaving) * cellSize - p) * perTexel);
        let sExit = min(s + min(toEdges.x, toEdges.y) + texelS * 0.01, sMax);
        let depthIn = mix(p0.z, p1.z, s);
        let depthOut = mix(p0.z, p1.z, sExit);
        let levelLast = max(last >> vec2u(u32(level)), vec2i(0));
        let surface = textureLoad(pyramid, clamp(vec2i(cell), vec2i(0), levelLast), level).r;
        if (max(depthIn, depthOut) < surface) {
            s = sExit;
            level = min(level + 1, hizLevels - 1);
        } else if (level > 0) {
            level -= 1;
        } else if (hizDistance(min(depthIn, depthOut)) <= hizDistance(surface) + ssrMaxRayDelta) {
            // Where it crosses that depth, within the texel; that point in
            // view space (perspective-correct), and where last frame had it.
            var sHit = s;
            if (abs(p1.z - p0.z) > 1e-12) { sHit = clamp((surface - p0.z) / (p1.z - p0.z), s, sExit); }
            let k = mix(p0.w, p1.w, sHit);
            let hit = mix(start * p0.w, end * p1.w, sHit) / k;
            result.coord = ssrLast(hit).coord;
            result.hit = true;
            break;
        } else {
            s = sExit; // behind what is there: on past it
        }
    }
    return result;
}

// GL's murmurHash33 and hash33: three random floats in 0..1 from a position's bits.
fn murmurHash33(source: vec3u) -> vec3u {
    let M = 0x5bd1e995u;
    var src = source;
    var h = vec3u(1190494759u, 2147483647u, 3559788179u);
    src *= M;
    src ^= src >> vec3u(24u);
    src *= M;
    h *= M;
    h ^= vec3u(src.x);
    h *= M;
    h ^= vec3u(src.y);
    h *= M;
    h ^= vec3u(src.z);
    h ^= h >> vec3u(13u);
    h *= M;
    h ^= h >> vec3u(15u);
    return h;
}

fn hash33(source: vec3f) -> vec3f {
    let h = murmurHash33(bitcast<vec3u>(source));
    return bitcast<vec3f>((h & vec3u(0x007fffffu)) | vec3u(0x3f800000u)) - 1.0;
}

// The ray's jitter, toward the normal's side, larger the rougher.
fn computeJitter(wp: vec3f, viewNormal: vec3f, roughness: f32) -> vec3f {
    var random = hash33(wp);
    if (dot(random, viewNormal) <= 0.0) { random = -random; }
    return (random * 2.0 - 1.0) * (roughness * 0.2);
}

struct Reflection {
    color: vec3f,
    found: bool,
    // 1 where the ray landed well inside the screen, down to 0 at its edge
    // (for water, which fades to the sky there rather than cutting to it).
    amount: f32,
};

// GL's SSR(): the color last frame had where the reflected ray lands, or
// not found (off screen, toward the camera, faded out at the screen's edge).
fn ssr(depths: texture_2d<f32>, viewPos: vec3f, N: vec3f, roughness: f32, wp: vec3f, viewDir: vec3f, viewSpaceNormal: vec3f) -> Reflection {
    var r: Reflection;
    r.color = vec3f(0.0);
    r.found = false;
    r.amount = 0.0;
    let reflected = normalize(reflect(normalize(viewPos), viewSpaceNormal));
    if (reflected.z > 0.0) { return r; }
    let jitter = computeJitter(wp, viewSpaceNormal, roughness);
    let march = ssrRayMarch(depths, normalize((jitter + reflected) * max(ssrMinRayStep, -viewPos.z)), viewPos, N, viewDir);
    return ssrFound(march, reflected);
}

// The same ray marched through the depth pyramid (ssrHizMarch): the
// half-size pass's with the Hi-Z march on.
fn ssrHiz(viewPos: vec3f, roughness: f32, wp: vec3f, viewSpaceNormal: vec3f) -> Reflection {
    var r: Reflection;
    r.color = vec3f(0.0);
    r.found = false;
    r.amount = 0.0;
    let reflected = normalize(reflect(normalize(viewPos), viewSpaceNormal));
    if (reflected.z > 0.0) { return r; }
    let jitter = computeJitter(wp, viewSpaceNormal, roughness);
    return ssrFound(ssrHizMarch(hizDepth, normalize(jitter + reflected), viewPos), reflected);
}

// What a march found: last frame's colour where it landed, faded at the
// screen's edge; or nothing.
fn ssrFound(march: RayHit, reflected: vec3f) -> Reflection {
    var r: Reflection;
    r.color = vec3f(0.0);
    r.found = false;
    r.amount = 0.0;
    if (!march.hit) { return r; }
    let dCoords = smoothstep(vec2f(0.2), vec2f(0.6), abs(vec2f(0.5) - march.coord));
    let screenEdgeFactor = clamp(1.0 - (dCoords.x + dCoords.y), 0.0, 1.0);
    if (screenEdgeFactor * -reflected.z <= 0.001) { return r; }
    r.color = textureSampleLevel(lastFrameColor, lastFrameSampler, lastUv(march.coord), 0.0).rgb;
    r.found = true;
    let inside = min(march.coord, vec2f(1.0) - march.coord);
    r.amount = smoothstep(0.0, 0.08, min(inside.x, inside.y));
    return r;
}

fn fresnelSchlickRoughness(cosTheta: f32, F0: vec3f, roughness: f32) -> vec3f {
    return F0 + (max(vec3f(1.0 - roughness), F0) - F0) * pow(max(1.0 - cosTheta, 0.0), 5.0);
}

// The sky's colour in a direction, from the sky as drawn behind this frame
// (skyColor): where on the screen that direction is, or the nearest edge
// when it is off it. For a mirror that finds nothing else to show.
fn skyToward(direction: vec3f) -> vec3f {
    let clip = u.viewProjection * vec4f(direction, 0.0);
    var uv = vec2f(0.5, 0.0); // behind the camera: the top of the screen
    if (clip.w > 0.0001) { uv = clamp(vec2f(clip.x, -clip.y) / clip.w * 0.5 + 0.5, vec2f(0.0), vec2f(1.0)); }
    let size = vec2f(textureDimensions(skyColor));
    return textureLoad(skyColor, clamp(vec2i(uv * size), vec2i(0), vec2i(size) - 1), 0).rgb;
}

// A puddle's mirror: what the reflected ray lands on (with the SSR setting
// on), or the sky that way. Little of it looking straight down, where the
// ground shows through, and most of it at a shallow angle; a ring's crest
// catches more of it and its trough less, which is what shows the rings
// under a sky that is the same grey all over.
fn reflectPuddle(in: VertexOutput, s: Shaded) -> Reflection {
    var r: Reflection;
    r.found = false;
    r.amount = 0.0;
    let V = -normalize(in.relative);
    var mirrored = skyToward(reflect(-V, s.normal));
    if (u.lightParams.w != 0) {
        let viewPos = (u.view * vec4f(in.relative, 1.0)).xyz;
        let viewSpaceNormal = normalize((u.view * vec4f(s.normal, 0.0)).xyz);
        let found = ssr(lastFramePositions, viewPos, in.normal, s.roughness * s.roughness, in.relative, V, viewSpaceNormal);
        if (found.found) {
            mirrored = found.color;
            r.found = true;
        }
    }
    let shallow = pow(1.0 - clamp(s.dotNV, 0.0, 1.0), 3.0);
    let strength = clamp(0.12 + 0.88 * shallow + clamp(s.crest, -1.0, 1.0) * 0.3, 0.0, 1.0) * s.puddle;
    r.color = mix(s.color, mirrored, strength);
    return r;
}

// defaultShader.frag's "ssr" block, with the SSR setting on, on faces
// smoother than 0.45. GL reads the face's view position from last frame's
// positions at the pixel; this uses the face's own, which is the same
// while the camera is still and right while it moves. The reflection is
// mixed in by the face's fresnel and roughness. (Water has its own:
// waterColour.)
fn reflectSurface(in: VertexOutput, s: Shaded) -> Reflection {
    if (s.puddle > 0.0) { return reflectPuddle(in, s); }
    var r: Reflection;
    r.color = s.color;
    r.found = false;
    r.amount = 0.0;
    if (!surfaceMirrors(s)) { return r; }
    let viewPos = (u.view * vec4f(in.relative, 1.0)).xyz;
    let viewSpaceNormal = normalize((u.view * vec4f(s.normal, 0.0)).xyz);
    let V = -normalize(in.relative);
    let found = ssr(lastFramePositions, viewPos, s.normal, s.roughness * s.roughness, in.relative, V, viewSpaceNormal);
    if (!found.found) { return r; }
    r.found = true;
    r.amount = found.amount;
    r.color = surfaceReflection(s, found.color);
    return r;
}

// Whether reflectSurface throws a ray for a face that is no puddle: with
// the SSR setting on, on faces smoother than 0.45.
fn surfaceMirrors(s: Shaded) -> bool {
    return s.puddle <= 0.0 && u.lightParams.w != 0 && s.roughness < 0.45;
}

// reflectSurface's colour where its ray found something: the face's own
// colour and what the ray landed on, mixed by its fresnel and roughness.
fn surfaceReflection(s: Shaded, found: vec3f) -> vec3f {
    let fresnel = fresnelSchlickRoughness(s.dotNV, s.F0, s.roughness);
    return mix(mix(found, s.color, fresnel), s.color, pow(s.roughness, 0.5));
}

// ---- O17: the transparent faces' reflections at half size ----------------
// With the setting on (lightParams.w 2), the reflection pass draws the
// transparent faces at half size (fs_reflect): at each texel the nearest
// face that mirrors throws its ray, as waterColour and reflectSurface
// would, and keeps what it landed on and the face's view depth. The final
// pass's water and glass then read that (halfReflection) instead of each
// pixel throwing its own: a quarter of the rays. The peel's faces (seen
// through the nearest water) still throw their own.

fn halfReflections() -> bool {
    return u.lightParams.w == 2 && (passMode == 1u || passMode == 2u);
}

struct HalfReflection {
    color: vec3f,
    // How much of it: water's fade at the screen's edge, glass's share of
    // texels that found something; 0 for none.
    amount: f32,
};

// What the half-size pass found for this pixel: the four texels around
// it, each by how near it is (bilinear), kept only where the face the
// texel holds is this one (its view depth within 3% of this pixel's). Where
// none is (a sliver, or water seen through glass), any face's there; where
// no texel has a face, nothing.
fn halfReflection(in: VertexOutput) -> HalfReflection {
    let distance = -(u.view * vec4f(in.relative, 1.0)).z;
    let tolerance = distance * 0.03 + 0.25;
    let last = vec2i(textureDimensions(reflectionColor)) - 1;
    let p = in.position.xy * 0.5 - 0.5;
    let base = vec2i(floor(p));
    let f = p - floor(p);
    var near = vec4f(0.0);
    var nearWeight = 0.0;
    var anyFace = vec4f(0.0);
    var anyFaceWeight = 0.0;
    for (var i = 0; i < 4; i++) {
        let o = vec2i(i & 1, i >> 1);
        let texel = clamp(base + o, vec2i(0), last);
        let faceDistance = textureLoad(reflectionDistance, texel, 0).r;
        if (faceDistance <= 0.0) { continue; }
        let weight = select(1.0 - f.x, f.x, o.x == 1) * select(1.0 - f.y, f.y, o.y == 1) + 0.0001;
        let c = textureLoad(reflectionColor, texel, 0);
        let taken = vec4f(c.rgb * c.a, c.a) * weight;
        anyFace += taken;
        anyFaceWeight += weight;
        if (abs(faceDistance - distance) < tolerance) {
            near += taken;
            nearWeight += weight;
        }
    }
    var sum = near;
    var weight = nearWeight;
    if (nearWeight <= 0.0) {
        sum = anyFace;
        weight = anyFaceWeight;
    }
    var r: HalfReflection;
    r.amount = 0.0;
    r.color = vec3f(0.0);
    if (weight > 0.0 && sum.a > 0.0) {
        r.amount = sum.a / weight;
        r.color = sum.rgb / sum.a;
    }
    return r;
}

struct ReflectionOutput {
    @location(0) color: vec4f, // what the ray landed on; a how much of it (0: nothing)
    @location(1) distance: f32, // the face's view depth (0: no face mirrors here)
};

@fragment
fn fs_reflect(in: VertexOutput, @builtin(front_facing) frontFacing: bool) -> ReflectionOutput {
    // Behind what was drawn at all four pixels under this texel: hidden.
    // (The peel depth holds the scene's depth by now: the final pass's.)
    let pixel = vec2i(in.position.xy) * 2;
    let last = vec2i(textureDimensions(peelDepth)) - 1;
    var scene = 0.0;
    for (var i = 0; i < 4; i++) {
        scene = max(scene, textureLoad(peelDepth, min(pixel + vec2i(i & 1, i >> 1), last), 0));
    }
    if (in.position.z > scene) { discard; }

    let t = readTexels(in, faceUV(in));
    if (t.albedo.a <= 0.0) { discard; }
    let s = shade(in, t, frontFacing);
    let water = isWater(in);
    // A face that throws no ray leaves the texel to what is behind it.
    if (!water && !surfaceMirrors(s)) { discard; }

    let viewPos = (u.view * vec4f(in.relative, 1.0)).xyz;
    let viewSpaceNormal = normalize((u.view * vec4f(s.normal, 0.0)).xyz);
    let V = -normalize(in.relative);
    ssrDepthChannel = vec4f(1.0, 0.0, 0.0, 0.0);
    var out: ReflectionOutput;
    out.color = vec4f(0.0);
    out.distance = max(-viewPos.z, 0.0001);
    // waterColour's ray, or reflectSurface's.
    let N = select(s.normal, select(-in.normal, in.normal, frontFacing), water);
    let roughness = select(s.roughness * s.roughness, waterRoughness * waterRoughness, water);
    var found: Reflection;
    if (passMode == 4u) {
        found = ssrHiz(viewPos, roughness, in.relative, viewSpaceNormal);
    } else {
        found = ssr(lastHalfDepth, viewPos, N, roughness, in.relative, V, viewSpaceNormal);
    }
    if (found.found) { out.color = vec4f(found.color, select(1.0, found.amount, water)); }
    return out;
}

// defaultShader.frag's computeFog (after Sildur's shaders, as GL notes):
// how much of the lit color is left at `dist` blocks from the camera, the
// rest going to the sky behind. A near haze thickening with distance, more
// so low down (airDensity grows with height above 60), and a hard edge at
// u_fogDistance so the world's end fades into the sky (here the horizon fog
// instead, horizonFogAmount). GL's rainStrength was a constant 0 there;
// milestone G1 feeds it from the weather (fogParams.w): rain thins the
// density a little, flattens the height falloff and raises the haze. GL's time-of-day term (tmult) was commented out, its rain end
// kept here: tmult = rainStrength. GL divides by the near fog's density, so
// its setting of 0 ("disables" the near fog, by the menu) makes a NaN; here 0
// skips it.
fn computeFog(distance: f32, fragmentHeight: f32) -> f32 {
    let rain = u.fogParams.w;
    let density = u.fogParams.y * (1.0 - rain * 0.115);
    let airDensity = max(fragmentHeight / 10.0, 6.0);
    let eyeBrightnessSmooth = 120.0;

    var near = 1.0;
    if (density > 0.0) {
        let d = pow(distance * 0.8, 0.85);
        let height = mix(airDensity, 6.0, rain);
        let tmult = rain;
        let haze = (2.625 + rain * 3.4) / exp(-60.0 / 10.0 / density) * exp(-airDensity / density)
            * (1.0 - exp(-pow(d, 2.712) * height / density / (6000.0 - tmult * tmult * 2000.0) / 13.0)) / height;
        near = 1.0 - pow(clamp(haze, 0.0, 1.0), 1.0 - rain * 0.63)
            * clamp((eyeBrightnessSmooth / 255.0 - 2.0 / 16.0) * 4.0, 0.0, 1.0);
    }

    return (1.0 - horizonFogAmount(distance)) * near;
}

// The horizon fog: how much of the world has gone into the sky behind it at
// `distance` blocks, 0..1. A PlayStation's fog, by distance alone, from
// u.horizonFog.y to wholly at u.horizonFog.x, which the renderer keeps short
// of the nearest chunk not drawn yet: a chunk still to come is a hole that
// shows the sky, and the fog is the sky's colour, so it is not seen. GL's
// was a hard edge at u_fogDistance (exp(-(d/fogDistance)^32)), which hid
// nothing on the way.
fn horizonFogAmount(distance: f32) -> f32 {
    let end = u.horizonFog.x;
    let start = min(u.horizonFog.y, end - 1.0);
    let t = clamp((distance - start) / (end - start), 0.0, 1.0);
    // Gentle at first, most of it toward the end.
    return t * t * (3.0 - 2.0 * t);
}

// GL's last step: the color toward the sky behind it, above water; then
// the weather's fog.
fn applyFog(in: VertexOutput, color: vec3f) -> vec3f {
    if (u.fogParams.z != 0.0 || lobeView()) { return color; }
    let sky = textureLoad(skyColor, vec2i(in.position.xy), 0).rgb;
    let fogged = mix(sky, color, computeFog(length(in.relative), f32(in.blockPos.y) + in.inBlock.y));
    return applyWeatherFog(fogged, in.relative, in.normal, lightLevels(in.light).skyUnchanged);
}

// ---- Foam ---------------------------------------------------------------------
// Foam is drawn the way a PlayStation would: white or not at all, a cell at
// a time, on a grid of foamCells cells to a block that lies on the water.
// How much foam there is at a place (0..1) is how many of the cells there
// are white, by an ordered dither: thick foam is solid, thinner a
// checkerboard, thinner still a scatter of single cells. The grid is the
// world's, so the pattern stays on the water as the camera turns. Too far
// away to tell the cells apart, the foam is blended by its amount instead.
//
// Two things make foam: the shore (shoreFoam) and whatever meets the surface
// (surfaceRipples).

// Twice the block textures' texels: a shore's band is a third of a block
// wide, and needs the cells to fade out over.
const foamCells = 32;

// The patches the foam breaks up in, 0..1: two noises a tenth and a
// twentieth of a block across, drifting apart, on a grid 64 to a block
// (groundNoise takes whole numbers). Too far to tell them apart, an even
// half.
fn foamPatches(in: VertexOutput, footprint: f32) -> f32 {
    let fine = in.blockPos.xz * 64 + vec2i(floor((in.inBlock.xz + 0.5) * 64.0));
    let drift = i32(floor(u.animation.x * 7.0));
    let patches = 0.55 * groundNoise(fine + vec2i(drift, drift / 2), 7, 21)
        + 0.45 * groundNoise(fine - vec2i(drift / 2, drift), 3, 22);
    return mix(patches, 0.5, smoothstep(0.02, 0.08, footprint));
}

// The cell of the foam's grid a pixel of water's surface is in.
fn foamCell(in: VertexOutput) -> vec2i {
    return in.blockPos.xz * foamCells + vec2i(floor((in.inBlock.xz + 0.5) * f32(foamCells)));
}

// How much of the pixel is foam, 0..1, where there is `amount` of it and
// the pixel is in `cell` of the foam's grid.
fn foamShown(cell: vec2i, amount: f32, footprint: f32) -> f32 {
    let dithered = select(0.0, 1.0, amount > bayer4(cell));
    let far = smoothstep(0.7 / f32(foamCells), 1.6 / f32(foamCells), footprint);
    return mix(dithered, clamp(amount, 0.0, 1.0), far);
}

// Where water's surface meets a solid block the waves break into foam: a
// band along that side of the water's block, and round a block that only
// touches its corner. Chunk::bake says which of the eight blocks around are
// solid (flag bits 16-23: +z, -z, -x, +x, then the corners -x+z, +x+z, -x-z,
// +x-z). The band is whole against the land and thins from there out, in
// patches that drift; it reaches further while the swell is high there and
// draws back as it falls.

// How far from the land the foam reaches, in blocks, with the swell low and
// high.
const foamReach = vec2f(0.28, 0.6);

// How much foam the shore makes at a pixel of water's surface, 0..1.
fn shoreFoam(in: VertexOutput, waveHeight: f32, footprint: f32) -> f32 {
    let shore = (in.flags >> 16u) & 0xFFu;
    if (shore == 0u || in.normal.y <= 0.5) { return 0.0; }

    // How far the pixel is from the nearest land: from each solid side's
    // edge, and from each solid corner's point. In blocks: a half-detail
    // face is two blocks a side, its middle at inBlock 0.5 (roadmap P1).
    let halfDetail = (in.flags & halfDetailFlag) != 0u;
    let h = select(0.5, 1.0, halfDetail);
    let p = in.inBlock.xz - select(0.0, 0.5, halfDetail);
    var away = 10.0;
    if ((shore & 1u) != 0u) { away = min(away, h - p.y); }
    if ((shore & 2u) != 0u) { away = min(away, h + p.y); }
    if ((shore & 4u) != 0u) { away = min(away, h + p.x); }
    if ((shore & 8u) != 0u) { away = min(away, h - p.x); }
    if ((shore & 16u) != 0u) { away = min(away, length(vec2f(h + p.x, h - p.y))); }
    if ((shore & 32u) != 0u) { away = min(away, length(vec2f(h - p.x, h - p.y))); }
    if ((shore & 64u) != 0u) { away = min(away, length(vec2f(h + p.x, h + p.y))); }
    if ((shore & 128u) != 0u) { away = min(away, length(vec2f(h - p.x, h + p.y))); }

    let swell = clamp(0.5 + waveHeight / (0.12 * waveStrength()), 0.0, 1.0);
    var reach = mix(foamReach.x, foamReach.y, swell);
    // Water one block wide, land on both sides: less, or it is all foam.
    // (A half-detail cell is two wide.)
    if (!halfDetail && ((shore & 3u) == 3u || (shore & 12u) == 12u)) { reach *= 0.45; }
    if (away >= reach) { return 0.0; }

    let inward = 1.0 - away / reach; // 1 at the land, 0 where the band ends
    return clamp(inward * 1.35 - 0.12 + (foamPatches(in, footprint) - 0.5) * 0.5, 0.0, 1.0);
}

// The rings where something meets the surface (u.ripples; waterRipples.cpp
// makes them: a splash going in or coming out, a wake's ring every half
// block behind what moves along the surface). Each is a low ridge of water
// spreading from its middle, slowing and widening as it goes, with a
// smaller one following inside it; a splash also churns its middle for a
// moment. The ridges carry foam, less as they age, and tilt the surface.
struct Ripples {
    foam: f32,    // how much foam, 0..1 and over
    slope: vec2f, // the surface's tilt, along x and z
};

fn surfaceRipples(in: VertexOutput, footprint: f32) -> Ripples {
    var r: Ripples;
    r.foam = 0.0;
    r.slope = vec2f(0.0);
    let count = i32(u.animation.w);
    for (var i = 0; i < count; i++) {
        let place = u.ripples[i * 2];
        let kind = u.ripples[i * 2 + 1];
        let offset = in.relative - place.xyz;
        // Only on the water it is on: not a pool a block up or down.
        if (abs(offset.y) > 0.7) { continue; }
        let age = place.w;
        let radius = kind.z + 1.5 * pow(age, 0.85);
        let width = 0.07 + 0.06 * age;
        let away = length(offset.xz);
        if (away > radius + width * 3.0) { continue; }
        let left = 1.0 - clamp(age / kind.y, 0.0, 1.0);
        let fade = left * left * kind.x;

        let across = (away - radius) / width;
        let ridge = exp(-across * across);
        let across2 = (away - radius * 0.55) / width;
        let ridge2 = 0.5 * exp(-across2 * across2);
        var foam = 1.3 * ridge + ridge2;
        if (kind.w > 0.5) {
            foam += 1.2 * clamp(1.0 - age / 0.7, 0.0, 1.0)
                * (1.0 - smoothstep(kind.z * 0.5, kind.z * 1.3 + 0.6 * age, away));
        }
        r.foam += foam * fade;
        // A ridge 0.03 of a block high at full strength: its height's
        // change outward.
        r.slope += offset.xz / max(away, 0.001) * (-2.0 * (across * ridge + across2 * ridge2)) * (0.03 * fade / width);
    }
    // Ragged, as the shore's foam is; and none where there would only be a
    // cell here and there (so thin, the dither's cells stand in rows).
    if (r.foam > 0.0) { r.foam = max(r.foam * (0.55 + 0.9 * foamPatches(in, footprint)) - 0.16, 0.0) * 1.3; }
    return r;
}

// ---- Water's colour ---------------------------------------------------------
// What a pixel of water sends to the eye, after the "PBR" water of Garrett
// Gunnell's Water repository (its FFTWater.shader) and the references it
// lists:
//
//   the mirror   The share Fresnel gives (2% looking straight down, nearly
//                all of it along the surface; less on rough water, whose
//                slopes face every way): what the reflected ray lands on
//                (the SSR setting) or else the sky that way.
//   through it   The rest: what is under the water (the peel), shifted as
//                the waves bend the light, and dimmed by the water it
//                crosses, red first, then green, then blue (Beer-Lambert:
//                exp(-absorption * distance)). What it takes away it gives
//                back as its own colour, in the light there is (the waterColor
//                setting: the colour of deep water by day).
//   the sun      Its glints (shade's lights, on the waves' normal), and its
//                light coming through the crests of waves toward the eye.
//   the foam     At the shore and round what meets the surface (shoreFoam,
//                surfaceRipples): white in the light there is, dithered
//                (foamShown), over all of the above.
//
// From under water the surface is a window straight up (Snell's window) and
// a mirror of the deep beyond 49 degrees from it, where no light from above
// can get in (total internal reflection).

// How much each block of water takes of red, green and blue.
const waterAbsorption = vec3f(0.26, 0.075, 0.06);

// Fresnel's share for a surface as rough as `alpha` (GGX's), seen at
// `cosine` from its normal (the fit Gunnell's shader uses: rough water
// mirrors less at grazing angles than Schlick's smooth surface).
fn waterFresnel(cosine: f32, alpha: f32) -> f32 {
    let grazing = pow(max(1.0 - cosine, 0.0), 5.0 * exp(-2.69 * alpha)) / (1.0 + 22.7 * pow(alpha, 1.5));
    return clamp(waterF0 + (1.0 - waterF0) * grazing, 0.0, 1.0);
}

fn waterColour(in: VertexOutput, s: Shaded, t: Texels, frontFacing: bool) -> vec4f {
    let pixel = vec2i(in.position.xy);
    let V = -normalize(in.relative);
    let distance = length(in.relative);
    let N = s.normal;
    let cosine = clamp(s.dotNV, 0.0, 1.0);
    let alpha = s.roughness * s.roughness;
    let levels = lightLevels(in.light);
    // How much of the sky is over this water, by the baked sky light: none
    // in a cave.
    let open = clamp(f32(levels.skyUnchanged - 3) / 9.0, 0.0, 1.0);
    // Seen from inside the water (the back of a face).
    let inside = !frontFacing;

    // The mirror's share.
    var fresnel = waterFresnel(cosine, alpha);
    if (inside) {
        // Out of water into air the light bends away from the normal, and
        // past the critical angle none gets through.
        let sine2 = 1.33 * 1.33 * (1.0 - cosine * cosine);
        fresnel = 1.0;
        if (sine2 < 1.0) { fresnel = mix(waterFresnel(sqrt(1.0 - sine2), alpha), 1.0, smoothstep(0.9, 1.0, sine2)); }
    } else {
        // A rain ring's crest catches more of the sky and its trough less,
        // as on the puddles: what shows the rings under an even grey sky.
        fresnel = clamp(fresnel + clamp(s.crest, -1.0, 1.0) * 0.25, 0.0, 1.0);
    }

    // What it mirrors: the sky that way (a ray thrown downward by a wave's
    // far side would meet the next wave and go up after all), dark where no
    // sky is; from inside, the deep. Then what the ray lands on.
    var toward = reflect(-V, N);
    toward.y = abs(toward.y);
    var mirrored = mix(s.ambient * 0.25, skyColourToward(toward), open);
    if (inside) { mirrored = u.underWaterColor.rgb * mix(0.3, 1.0, open); }
    if (halfReflections()) {
        // O17: from the half-size pass.
        let found = halfReflection(in);
        if (found.amount > 0.0) { mirrored = mix(mirrored, found.color, found.amount); }
    } else if (u.lightParams.w != 0) {
        let viewPos = (u.view * vec4f(in.relative, 1.0)).xyz;
        let viewSpaceNormal = normalize((u.view * vec4f(N, 0.0)).xyz);
        let found = ssr(lastFramePositions, viewPos, select(-in.normal, in.normal, frontFacing), waterRoughness * waterRoughness,
            in.relative, V, viewSpaceNormal);
        if (found.found) { mirrored = mix(mirrored, found.color, found.amount); }
    }

    // How much water the eye's ray crosses under this pixel: the peel's
    // depth less the surface's, along the ray.
    let surfaceDepth = linearizeDepth(in.position.z);
    let alongRay = distance / max(surfaceDepth, 0.001);
    var thickness = max(linearizeDepth(textureLoad(peelDepth, pixel, 0)) - surfaceDepth, 0.0) * alongRay;
    // Half detail draws its water deeper than it is (Chunk::bake, roadmap
    // P1): that much less depth, along the ray.
    let excess = f32((in.flags >> halfDetailExcessShift) & 3u) * 0.5;
    if (excess > 0.0) { thickness = max(thickness - excess / max(abs(V.y), 0.05), 0.0); }

    // The water's own light: its colour in the ambient light and some of the
    // sun's; and the sun through the waves, brightest in the crests when
    // looking toward it.
    let L = u.sunDirection.xyz;
    var sun = u.sunLightColor.rgb * s.shadow * open * mix(0.6, 1.0, lowSunStrength());
    if (L.y <= -0.2) { sun = vec3f(0.0); }
    let body = u.waterColor.rgb * (s.ambient + sun * 0.3 * max(L.y, 0.0));
    let crest = clamp(s.waveHeight / (0.06 * waveStrength()), 0.0, 1.0);
    let through = 1.4 * crest * pow(clamp(dot(L, -V), 0.0, 1.0), 4.0) * pow(0.5 - 0.5 * dot(L, N), 3.0)
        + 0.12 * cosine * cosine * max(L.y, 0.0);
    let glow = u.waterColor.rgb * vec3f(1.0, 1.5, 1.2) * sun * through;

    var color: vec3f;
    var opacity = 1.0;
    if (passMode == 1u) {
        // What is under the water, where the waves' tilt bends the ray to:
        // a fifth of the tilt (a quarter, 1 - 1/1.33, would be the whole of
        // it) over the water it crosses, as seen from this far. Where that lands on something in front of
        // the water, the straight lookup is kept.
        let size = vec2f(textureDimensions(peelColor));
        let bend = (u.view * vec4f(s.tilt, 0.0)).xy * 0.2 * min(thickness, 6.0) / max(distance, 0.5);
        let shift = bend * vec2f(u.projection[0][0], -u.projection[1][1]) * 0.5;
        let bentUv = in.position.xy / size + shift;
        let bentPixel = clamp(vec2i(bentUv * size), vec2i(0), vec2i(size) - 1);
        let bentDepth = linearizeDepth(textureLoad(peelDepth, bentPixel, 0));
        var under = textureLoad(peelColor, pixel, 0).rgb;
        if (bentDepth >= surfaceDepth + 0.1) {
            under = textureSampleLevel(peelColor, lastFrameSampler, bentUv, 0.0).rgb;
            thickness = (bentDepth - surfaceDepth) * alongRay;
        }
        if (inside) {
            // Looking out: air beyond the surface, nothing for it to dim.
            color = mix(under, mirrored, fresnel);
        } else {
            let kept = exp(-waterAbsorption * thickness);
            color = mix(under * kept + body * (vec3f(1.0) - kept) + glow, mirrored, fresnel);
        }
    } else {
        // No peel: the water's own colour and the mirror, blended over what
        // is behind by how much of it the water hides.
        let kept = exp(-waterAbsorption * thickness);
        let hidden = 1.0 - dot(kept, vec3f(1.0 / 3.0));
        color = mix(body + glow, mirrored, fresnel);
        opacity = clamp(fresnel + (1.0 - fresnel) * hidden, 0.0, 1.0);
        if (inside) { opacity = max(fresnel, 0.15); color = mirrored; }
    }
    color += s.color;
    // The foam, from above: matt and white, so it takes the ambient light
    // and the sun as the ground does, and hides the mirror and the glints.
    if (!inside) {
        var amount = max(shoreFoam(in, s.waveHeight, t.footprint), s.ripple);
        var cell = foamCell(in);
        // Running water: streaks the way it runs (and no shore, Chunk::bake).
        if (in.colors >= 1u && in.colors <= 8u && in.normal.y > 0.5) {
            amount = max(amount, flowFoam(in, t.footprint));
        }
        // A fall's streaks, on water's sides.
        if (in.colors == waterFalling && abs(in.normal.y) < 0.5) {
            let fall = fallFoam(in, t.footprint);
            amount = fall.amount;
            cell = fall.cell;
        }
        if (amount > 0.0) {
            let foam = foamShown(cell, amount, t.footprint);
            let lit = vec3f(0.86, 0.9, 0.94) * (s.ambient * 1.15 + sun * 0.6 * max(L.y, 0.0));
            color = mix(color, lit, foam);
            opacity = max(opacity, foam);
        }
    }
    return vec4f(applyFog(in, underWaterFog(color, distance)), opacity);
}

// fboMain's targets, in defaultShader.frag's order, GL's fifth (the
// roughness, out_materials) in the positions' alpha.
// The G-buffer normal's w: movesByItself for what moves by itself. The
// faces faceVertex flagged, the blades (vs_blade) and the plants' bush and
// flowers (grass.wgsl's vs_bush and vs_flower: plantSpriteFlag).
fn motionTag(in: VertexOutput) -> u32 {
    // The plants (the bush, the flowers: plantSpriteFlag; the blades) only
    // while the wind still moves them there (grassSways): past that the
    // TAA gathers them as it does what is still. Tagged as moving, a still
    // far flower or blade tip thinner than a pixel was clipped away
    // whenever the jitter missed it.
    let plant = (in.flags & plantSpriteFlag) != 0u || in.blade.x > 0.0;
    let moves = (in.flags & movesFlag) != 0u || (plant && grassSways(length(in.relative.xz)));
    return select(0u, movesByItself, moves);
}

struct GBuffer {
    @location(0) color: vec4f,      // HDR color, linear
    @location(1) position: vec4f,   // xyz view-space position (out_screenSpacePositions), w roughness
    @location(2) normal: vec4u,     // packNormal (out_normals)
    @location(3) bloom: vec4f,      // emissive light for bloom (out_bloom)
};

@fragment
fn fs_main(face: VertexOutput, @builtin(front_facing) frontFacing: bool) -> GBuffer {
    let gradUV = faceUV(face);
    let in = unmergeFace(face);
    var t = readTexels(in, gradUV);
    // GL's alpha test: cut-out leaves, grass and flowers. After the prepass
    // this only matters with the prepass off; with it, Equal has already
    // dropped the cut-out pixels' fragments.
    if (t.albedo.a <= 0.0 || spriteDissolved(in) || bladeDissolved(in)) { discard; }
    if (in.blade.x > 0.0) { t.albedo = bladeAlbedo(in, t.albedo); }

    // A blade's normal already faces the camera, whichever way its strip
    // winds.
    let s = shade(in, t, frontFacing || in.blade.x > 0.0);
    var lit = s.color;
    if (!lobeView()) { lit = reflectSurface(in, s).color; }
    if (in.blade.x > 0.0) { lit *= in.blade.y; }
    var out: GBuffer;
    out.color = vec4f(applyFog(in, lit), 1.0);
    if (u.shellColour.w != 0.0 && shellGround(in)) { out.color = vec4f(shellLayerColour(0u, in.relative), 1.0); }
    out.position = vec4f((u.view * vec4f(in.relative, 1.0)).xyz, s.roughness);
    out.normal = packNormal(s.normal);
    out.normal.w = motionTag(in);
    out.bloom = vec4f(s.bloom, 0.0);
    return out;
}

// Depth back to distance from the camera, for the 0..1 range of
// perspectiveRH_ZO (GL's linearizeDepth, less its 2d-1).
fn linearizeDepth(d: f32) -> f32 {
    let near = u.planes.x;
    let far = u.planes.y;
    return near * far / (far - d * (far - near));
}

// The water depth pass (GL's zpass shader with u_renderOnlyWater): depth only,
// so the depth target ends up holding the nearest water surface.
@fragment
fn fs_waterDepth(in: VertexOutput) {
    if (!isWater(in)) { discard; }
}

// What the transparent passes write: the color, blended; the positions
// (roughness in w) and normals over what was there, as GL's (blending is
// on for its color target only); bloom's target masked (GL turns its draw
// buffer off for these passes), though WebGPU still wants the value.
struct BlendOutput {
    @location(0) color: vec4f,
    @location(1) position: vec4f,
    @location(2) normal: vec4u,
    @location(3) bloom: vec4f,
};

fn blendOutput(in: VertexOutput, s: Shaded, color: vec4f) -> BlendOutput {
    var out: BlendOutput;
    out.color = color;
    out.position = vec4f((u.view * vec4f(in.relative, 1.0)).xyz, s.roughness);
    out.normal = packNormal(s.normal);
    out.normal.w = motionTag(in);
    out.bloom = vec4f(0.0);
    return out;
}

@fragment
fn fs_blend(in: VertexOutput, @builtin(front_facing) frontFacing: bool) -> BlendOutput {
    let t = readTexels(in, faceUV(in));
    let pixel = vec2i(in.position.xy);

    // The peel: GL_GREATER against the nearest water surface, by hand.
    if (passMode == 0u) {
        if (in.position.z <= textureLoad(peelDepth, pixel, 0) + 0.0000001) { discard; }
    }

    if (t.albedo.a <= 0.0) { discard; }

    let s = shade(in, t, frontFacing);

    // One part of the light alone (roadmap L0): glass and ice by their
    // alpha as ever, water opaque (it has no colour of its own, so only the
    // lights' glints on it show, in the specular view).
    if (lobeView()) {
        return blendOutput(in, s, vec4f(s.color, select(s.alpha, 1.0, isWater(in))));
    }

    // Glass and ice: lit, with GL's alpha (more opaque at grazing angles).
    if (!isWater(in)) {
        var lit = s.color;
        if (halfReflections() && surfaceMirrors(s)) {
            // O17: from the half-size pass.
            let found = halfReflection(in);
            lit = mix(s.color, surfaceReflection(s, found.color), found.amount);
        } else {
            lit = reflectSurface(in, s).color;
        }
        return blendOutput(in, s, vec4f(applyFog(in, lit), s.alpha));
    }
    return blendOutput(in, s, waterColour(in, s, t, frontFacing));
}

// The crack (decal.frag): frame planes.z of the strip, opaque where drawn.
// Drawn on the screen after the composite, as GL draws it after its post
// pass, so its color stays as the texture holds it.
// crack.png is a wgpu2d texture, stored top row first, where GL's gl2d
// stored it bottom row first (stbi flip on load): v is flipped to match.
@fragment
fn fs_decal(in: VertexOutput) -> @location(0) vec4f {
    let faceUv = faceUV(in);
    let uv = vec2f((faceUv.x + u.planes.z) / 10.0, 1.0 - faceUv.y);
    let c = textureSample(crackTexture, blockSampler, uv);
    if (c.a < 0.01) { discard; }
    return vec4f(c.rgb, 1.0);
}

// ---- Roadmap G0: the grass's fragments, counted ---------------------------
// The grass drawn again in a pass of its own ("world grass count pass", no
// depth attachment, nothing written to the colour), each fragment the
// prepass's cut leaves adding one to grassFragments[0], and one more to [1]
// if it is on top: its depth no farther than the scene's, which the grass's
// own prepass wrote. So [0] is every layer of grass a pixel has and [1] the
// pixels where the grass is what is seen. Atomics in the colour pass would
// change what is timed there (a fragment stage that writes memory loses the
// early depth test), hence the pass of its own.
@group(3) @binding(0) var countDepth: texture_depth_2d;
@group(3) @binding(1) var<storage, read_write> grassFragments: array<atomic<u32>, 2>;

fn countGrassFragment(in: VertexOutput) {
    atomicAdd(&grassFragments[0], 1u);
    let scene = textureLoad(countDepth, vec2i(in.position.xy), 0);
    if (in.position.z <= scene) { atomicAdd(&grassFragments[1], 1u); }
}

@fragment
fn fs_bushCount(in: VertexOutput) {
    let sampled = textureSample(blockTextures, blockSampler, faceUV(in), in.layer);
    let albedo = mixRooibos(in, sampled, vec3f(0.5, 0.5, 1.0), vec3f(1.0, 0.0, 0.0)).albedo;
    if (albedo.a <= 0.0 || spriteDissolved(in)) { return; }
    countGrassFragment(in);
}

@fragment
fn fs_bladeCount(in: VertexOutput) {
    if (bladeDissolved(in)) { return; }
    countGrassFragment(in);
}

@fragment
fn fs_shellCount(in: VertexOutput) {
    if (shellCut(in)) { return; }
    countGrassFragment(in);
}
