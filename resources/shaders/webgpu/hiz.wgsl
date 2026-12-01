// O17's Hi-Z march (2026-12-01): the depth pyramid the half-size
// reflections' rays walk (chunkFaces.wgsl's ssrHizMarch). Built each frame
// after the peel, from the depth as it is then: the opaque world and what
// lies beyond the nearest water, but not that water (drawn in the final
// pass). So a ray off open water skips the water around it a whole cell at
// a time. Each texel holds the nearest depth (the smallest, 0..1) under it;
// nothing drawn is 1, and so is the padding past the screen.
//
// Level 0 is a quarter of the screen each way (the rays are thrown at half
// size; a coarser start takes them fewer reads across open water), padded
// to a multiple of 64 so each level is exactly half the one before
// (wgpuWorld.cpp's hizLevels).

@group(0) @binding(0) var sceneDepth: texture_depth_2d;
@group(0) @binding(1) var finerLevel: texture_2d<f32>;

@vertex
fn vs_fullscreen(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {
    let x = f32((index << 1u) & 2u) * 2.0 - 1.0;
    let y = f32(index & 2u) * 2.0 - 1.0;
    return vec4f(x, y, 0.0, 1.0);
}

// Level 0: the nearest of the 4x4 depth texels under each.
@fragment
fn fs_hizFirst(@builtin(position) position: vec4f) -> @location(0) vec4f {
    let size = vec2i(textureDimensions(sceneDepth));
    let base = vec2i(position.xy) * 4;
    var nearest = 1.0;
    for (var i = 0; i < 16; i++) {
        let p = base + vec2i(i & 3, i >> 2);
        if (p.x >= size.x || p.y >= size.y) { continue; }
        nearest = min(nearest, textureLoad(sceneDepth, p, 0));
    }
    return vec4f(nearest, 0.0, 0.0, 1.0);
}

// Each level after: the nearest of the 2x2 under it, a level finer.
@fragment
fn fs_hizDown(@builtin(position) position: vec4f) -> @location(0) vec4f {
    let base = vec2i(position.xy) * 2;
    var nearest = 1.0;
    for (var i = 0; i < 4; i++) {
        nearest = min(nearest, textureLoad(finerLevel, base + vec2i(i & 1, i >> 1), 0).r);
    }
    return vec4f(nearest, 0.0, 0.0, 1.0);
}
