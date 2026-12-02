// What every world shader shares (milestone 12): the uniforms and the color
// helpers. Included with `#include "world.wgsl"` (wgpu2d's shader loader
// expands it; WGSL itself has no includes). Must match wgpuWorld.cpp's
// Uniforms.

struct Uniforms {
    // perspectiveRH_ZO times Camera::getViewMatrix (rotation only).
    viewProjection: mat4x4f,
    // The camera position split as in Camera::decomposePosition, the
    // u_positionInt / u_positionFloat pair. w unused.
    positionInt: vec4i,
    positionFloat: vec4f,
    // GL's u_waterColor, linear.
    waterColor: vec4f,
    // x near plane, y far plane: to turn depth back into distance. z the
    // crack frame, 0-10, for fs_decal (written when a decal is drawn).
    // w the exposure the composite applies (adaptiveExposure.currentExposure).
    planes: vec4f,
    // Camera::getViewMatrix: camera-relative positions to view space, for
    // the G-buffer's positions (GL's u_view).
    view: mat4x4f,
    // The direction toward the sun (or the moon at night: GL's
    // mainLightPosition); w GL's u_baseAmbientExtra.
    sunDirection: vec4f,
    // GL's u_sunLightColor and u_ambientColor, from the time of day.
    // sunLightColor.w: how much leaf blocks' sides catch the sun (sunFacing).
    sunLightColor: vec4f,
    ambientColor: vec4f,
    // x GL's u_skyLightIntensity (0-15, the time of day's sky light), y the
    // point lights in `lights` (0 with lights off), z the shadows setting
    // (0 off, 1 hard, 2 soft; milestone 13), w 1 when the SSR setting is on
    // (milestone 17; GL's c_SSR).
    lightParams: vec4i,
    // The sun's shadow cascades (GL's u_cascadedShadowMatrix), nearest
    // first: camera-relative positions to each shadow map's clip space,
    // depth 0..1. Valid while lightParams.z is not 0.
    shadowMatrices: array<mat4x4f, 3>,
    // Milestone 14's fog (GL's ShadingSettings): x u_fogDistance, where the
    // far fog closes (the view distance less a chunk), y u_fogCloseGradient
    // (the fogGradient setting; 0 disables the near fog), z 1 underwater
    // (GL fogs only above water), w the weather's rainStrength (0..1;
    // milestone G1).
    fogParams: vec4f,
    // Milestone 17: the camera's projection (perspectiveRH_ZO; GL's
    // u_cameraProjection, whose x, y and w rows are the same), view space
    // to clip space, for the reflections' ray march.
    projection: mat4x4f,
    // Milestone 18, under water (fogParams.z): rgb GL's u_underWaterColor
    // (as GL uses it, unconverted), w u_underwaterDarkenStrength; and x
    // u_underwaterDarkenDistance, y u_fogGradientUnderWater.
    underWaterColor: vec4f,
    underWaterParams: vec4f,
    // 18-parity: x seconds since start (GL's u_timeGrass, on Windows wall
    // time), for the grass and leaves; y GL's u_waterMove (0..20), for the
    // water's textures; z the waves' clock, seconds wrapped every 1024
    // (chunkFaces.wgsl's waterWaves); w how many rings `ripples` holds.
    animation: vec4f,
    // The weather's fog (snow's whiteout, rain's grey): rgb its colour
    // (linear), w how much (0..1); horizonFog.z is where it is whole.
    weatherFog: vec4f,
    // The PSX look: x 1 when on, yz its grid (pixels across and down), w 1
    // to map the textures without perspective (not indoors).
    psx: vec4f,
    // x how far indoors the camera is, 0..1.
    indoors: vec4f,
    // The light of what the player holds (heldLight.wgsl): x its level at
    // the player (0-15; 0 none), y its reach in blocks, z its bands, w how
    // much of a band is dithered into the next.
    heldLight: vec4f,
    // The rain on the ground (chunkFaces.wgsl's groundWet): x how wet it is,
    // 0..1, y how hard it rains now, 0..1 (the rings in the puddles); z how
    // much it snows, 0..1 (snow on the tops, the ground not wet); w how
    // overcast the sky is, 0..1 (the weather's: the sun's light diffused,
    // so nothing glows through the grass, roadmap M3).
    wet: vec4f,
    // Grass blades (chunkFaces.wgsl's vs_blade): x how far from the camera
    // they reach, in blocks (0: off, and the tall-grass sprites stay whole),
    // y the wind, 0..1, z how dense, 0..1, w a clump of short grass's
    // blades next to the camera (0: no clumps).
    grass: vec4f,
    // The low-poly bush drawn in place of the grass blades
    // (chunkFaces.wgsl's vs_bush, grassBushNear.glb). x its first row in the
    // corner table, y how many quads one turn of it is (the other three
    // turns follow, a right angle apart). y 0: no bush, the blades stay.
    // z is unused: far grass stays the sprite. w 1 when the atlas UVs
    // are loaded. The near cards sample their own atlas.
    bush: vec4f,
    // The horizon fog (chunkFaces.wgsl's computeFog): x how far from the
    // camera the world has gone wholly into the sky, in blocks, y where the
    // fog starts. x follows the nearest chunk not drawn yet, so the fog
    // hides it, and draws back to the view distance as the chunks come in
    // (Renderer's horizon fog). z where the weather's fog is whole
    // (weatherFogAmount), in blocks.
    horizonFog: vec4f,
    // The sky as sky.wgsl draws it this frame, the weather's grey in: rgb
    // straight up, and rgb what it gains toward the horizon (skyToward).
    skyZenith: vec4f,
    skyHorizon: vec4f,
    // For looking at the lighting (roadmap L0; lighting.wgsl's Lobes): x the
    // part of the light shown alone (0 all of it, 1 the lights' diffuse, 2
    // their specular, 3 the ambient), y the diffuse model (0 the game's, 1
    // Lambert), z and w a roughness and a metallic for every block face and
    // entity in place of their own (below 0: their own).
    lightDebug: vec4f,
    // Shells (roadmap S0; chunkFaces.wgsl's vs_shell), the demo's
    // parameters. shellShape: x how many layers, the block's own top being
    // layer 0 (0: off), y how far the last stands off the top, in blocks, z
    // the exponent on a layer's height that places it, w how far from the
    // camera they are drawn, in blocks. shellStrands: x strands across a
    // block, y a strand's width at its root, z and w the least and most of
    // a strand's height. shellPush: xyz the direction the layers are pushed
    // in, w the exponent that says how much of it the lower layers take.
    // shellColour: rgb linear, w 1 to colour each pixel by its layer.
    // shellShade: x the exponent on the height that darkens the roots, y
    // what is added to it, z how far the last layer is pushed, in blocks.
    shellShape: vec4f,
    shellStrands: vec4f,
    shellPush: vec4f,
    shellColour: vec4f,
    shellShade: vec4f,
    // The rings on the water where something meets its surface
    // (waterRipples.cpp; chunkFaces.wgsl's surfaceRipples), two vectors
    // each: xyz its middle, from the camera, w its age in seconds; then x
    // its strength, y its life in seconds, z its first radius in blocks, w 1
    // for a splash.
    ripples: array<vec4f, 64>,
    // The far grass cards (chunkFaces.wgsl's faceVertex): x where they start
    // fading, y where they are gone, in blocks from the camera; y 0 keeps
    // them all (wgpuWorld's setGrassFarCards). Roadmap M7: z the far tuft
    // model's first corner row (grassBushFar.glb), w the first row of the
    // cards pictured from the blades drawn in its faces' place
    // (grassFarCards.glb; 0: not loaded); wgpuWorld's setGrassFarCardModels.
    grassFar: vec4f,
    // Roadmap G1: x the grass techniques' switches as bits
    // (chunkFaces.wgsl's grassSwitch*; wgpuWorld's GrassTechniques). yz
    // the bush model's middle (M0). w the blade cards' faces, their backs
    // included (roadmap M7).
    grassSwitches: vec4f,
    // Roadmap M6: the flowers (grass.wgsl's flowerVertex). x the kinds
    // loaded (0 none), y the most quads of any kind (a slot's vertices are
    // six a quad), z the reach's share where they are all gone.
    flowerSetup: vec4f,
    // Each kind: x its first corner row, y its quads, z its height in
    // blocks, w unused (wgpuWorld's setGrassFlowers).
    flowerKinds: array<vec4f, 4>,
    // The far cascade's map before its last redraw, as shadowMatrices
    // (lighting.wgsl's farShadow), and x how far the far shadows have gone
    // from it to the new one, 0..1 (1: the new one alone); y where the
    // middle cascade ends, in blocks ahead (Renderer's middleEnd), z over
    // how many blocks before that it mixes with the far one.
    farShadowBefore: mat4x4f,
    farShadow: vec4f,
    // Roadmap M8, the bands: x where a tuft's curved blades start giving
    // way to the far cards, y where they are gone, as shares of the grass's
    // reach (grass.wgsl's bladeSpriteShare; wgpuWorld's bandShares from
    // GrassTechniques::bandFrom, bandTo in blocks). y 0: the blades reach out to
    // the old hand-over (0.62 to 0.95), as the bare tops' short grass
    // always does (bladeBareShare). wgpuWorld's GrassTechniques::bands.
    grassBands: vec4f,
    // The reflections' rays (chunkFaces.wgsl's ssrLast, 2026-11-30): this
    // frame's view space to last frame's, and last frame's projection as it
    // drew; together where a point was on last frame's screen. Identity and
    // this frame's projection with OURCRAFT_SSR_REPROJECT=0.
    lastFrameView: mat4x4f,
    lastFrameProjection: mat4x4f,
    // The far cards' live tuning (2026-12-01, wgpuWorld's FarCardTune, the
    // Grass bench's Far cards section; grass.wgsl's farCardTune*): [0]
    // green brightness, saturation, dry brightness, saturation; [1] snowy
    // brightness, saturation, the sun taken, the hand-over's spread; [2]
    // where the cards come in and the tufts' blades go (blocks; -1 as
    // before); [3] the tufts' blades kept per biome, w the cards drawn; [4]
    // the cards' width and height.
    farCardTune: array<vec4f, 5>,
};
@group(0) @binding(0) var<uniform> u: Uniforms;

#include "heldLight.wgsl"

// The held light's level (0-15) at a point (from the camera) on a surface
// facing `normal`. Worked out per texel of the world's grid, 16 to a block,
// not per screen pixel: the distance is the texel's centre's, so a band's
// edge runs along texels as the pictures on the blocks do, and the dither's
// threshold is the texel's, so the pattern is painted on the world and
// stays put as the camera turns (a pattern fixed to the screen would slide
// over it like dirt on a window).
fn heldLightLevel(relative: vec3f, normal: vec3f) -> i32 {
    if (u.heldLight.x <= 0.0) { return 0; }
    // Block faces lie on texel boundaries; half a texel in from the surface
    // is inside the texel that shows.
    let texel = floor((u.positionFloat.xyz + relative - normal * (0.5 / 16.0)) * 16.0);
    let centre = (texel + 0.5) / 16.0 - u.positionFloat.xyz;
    // The matrix's two axes are the two the surface runs along.
    let n = abs(normal);
    let t = vec3i(texel);
    var cell = t.xz;
    if (n.x > n.y && n.x >= n.z) { cell = t.zy; } else if (n.z > n.y) { cell = t.xy; }
    let band = heldLightBand(length(centre - heldLightOrigin), u.heldLight, bayer4(cell));
    return i32(heldLightLevelOfBand(band, u.heldLight));
}

// The weather's fog, a PlayStation's: by distance alone, toward one
// colour, from close by to nothing left past u.horizonFog.z blocks (40 in
// snow, 90 in rain, 60 in a storm; the sky goes to the same colour,
// sky.wgsl). Above water only: under water has its own.
fn weatherFogAmount(distance: f32) -> f32 {
    if (u.fogParams.z != 0.0 || u.weatherFog.w <= 0.0) { return 0.0; }
    let end = u.horizonFog.z;
    let start = end * 0.075; // 3 blocks of snow's 40
    let t = clamp((distance - start) / (end - start), 0.0, 1.0);
    // Thick early, as a whiteout is: most of it in the first half.
    return u.weatherFog.w * (1.0 - (1.0 - t) * (1.0 - t));
}

// Indoors the fog is only on what the open sky lights: out of a
// window or a door, not the room's own walls. `skyUnchanged` is the baked
// sky light where the surface is (15 under the open sky, a level less a
// block sideways from there); from outside, everything has it.
//
// The held light lights the fog too. The fog's colour is what snow in the
// open looks like in the light there is (the renderer's weatherFogColour);
// inside the held light's reach it is what snow looks like at the light's
// level in that band, when that is brighter: the same curve and the block
// light's warm tint. So the bands hold their brightness through the
// fog, where a fog that stayed night-dark would swallow the outer ones.
fn applyWeatherFog(color: vec3f, relative: vec3f, normal: vec3f, skyUnchanged: i32) -> vec3f {
    // One part of the light shown alone (u.lightDebug.x) is shown without fog.
    if (u.lightDebug.x != 0.0) { return color; }
    let open = clamp(f32(skyUnchanged - 12) / 3.0, 0.0, 1.0);
    let amount = weatherFogAmount(length(relative)) * max(open, 1.0 - u.indoors.x);
    if (amount <= 0.0) { return color; }
    var fog = u.weatherFog.rgb;
    let held = heldLightLevel(relative, normal);
    if (held > 0) {
        let lit = 0.62 * toLinear1(f32(held) / 15.0 * 0.8 + 0.2);
        fog = max(fog, vec3f(255.0, 237.0, 214.0) / 255.0 * lit * vec3f(0.86, 0.89, 0.94));
    }
    return mix(color, fog, amount);
}

// The sky's colour in a direction, as sky.wgsl draws it (its scatter depends
// only on how high the direction points), the weather's fog in. Without the
// sun and the moon, which are drawn over it.
fn skyColourToward(direction: vec3f) -> vec3f {
    let low = 1.0 - max(direction.y, 0.0);
    let low4 = low * low * low * low;
    let sky = u.skyZenith.rgb + u.skyHorizon.rgb * (low4 * low4 * low4 * low4);
    return mix(sky, u.weatherFog.rgb, u.weatherFog.w);
}

// The PSX look's wobble: the PlayStation drew vertices at whole pixels, so
// at 240 lines they jump as the camera moves. A clip-space position snapped
// to the grid's pixel corners (the grid is u.psx.yz; normalized device
// coordinates span it in 2, hence the half). Points behind the camera are
// left alone: dividing by a w near 0 would throw them across the screen.
fn psxSnap(position: vec4f) -> vec4f {
    if (u.psx.x == 0.0 || position.w <= 0.0) { return position; }
    let half = u.psx.yz * 0.5;
    let ndc = position.xy / position.w;
    return vec4f(round(ndc * half) / half * position.w, position.zw);
}

// GL's linear <-> sRGB (defaultShader.frag's toLinearSRGB, and its inverse).
fn toLinear(c: vec3f) -> vec3f {
    let low = c / 12.92;
    let high = pow((c + 0.055) / 1.055, vec3f(2.4));
    return select(high, low, c < vec3f(0.04045));
}

fn toLinear1(c: f32) -> f32 {
    return toLinear(vec3f(c)).x;
}

fn fromLinear(c: vec3f) -> vec3f {
    let low = c * 12.92;
    let high = 1.055 * pow(c, vec3f(1.0 / 2.4)) - 0.055;
    return select(high, low, c < vec3f(0.0031308));
}

// defaultShader.frag's fromFloatTouShort: [-1, 1] to [0, 65536], clamped to
// 65535 (GL's 65536 for a component of exactly 1 does not fit 16 bits).
fn packNormal(n: vec3f) -> vec4u {
    return vec4u(min(vec3u((n + 1.0) * 0.5 * 65536.0), vec3u(65535u)), 0u);
}

// The packed normal's w (2026-11-25): 1 where the surface moves by itself
// (grass and leaves in the wind, blades, flowers, water, creatures, the
// held item), 0 where only the camera moves it. The TAA (taa.wgsl) lets a
// still pixel of what does not move by itself gather its jitter's frames
// slowly, unclipped; the rest it clips to the colours round it as before.
const movesByItself = 1u;
