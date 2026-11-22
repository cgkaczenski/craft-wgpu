// Roadmap F2: the world's depth, drawn at the render scale's share of the
// surface, copied up to a surface-size depth for the passes that draw on the
// surface itself with depth testing (the block crack and the block outline).
// Each surface pixel takes the world texel under it (nearest), so an edge
// stays as sharp as the scaled world it is tested against.

@group(0) @binding(0) var worldDepth: texture_depth_2d;

struct UpscaleOutput {
    @builtin(position) position: vec4f,
    @location(0) uv: vec2f,
};

// One triangle over the target; uv 0..1 across it, v down.
@vertex
fn vs_fullscreen(@builtin(vertex_index) index: u32) -> UpscaleOutput {
    let x = f32((index << 1u) & 2u) * 2.0 - 1.0;
    let y = f32(index & 2u) * 2.0 - 1.0;
    var out: UpscaleOutput;
    out.position = vec4f(x, y, 0.0, 1.0);
    out.uv = vec2f(0.5 + 0.5 * x, 0.5 - 0.5 * y);
    return out;
}

@fragment
fn fs_upscale(in: UpscaleOutput) -> @builtin(frag_depth) f32 {
    let size = textureDimensions(worldDepth);
    let texel = min(vec2u(in.uv * vec2f(size)), size - 1u);
    return textureLoad(worldDepth, texel, 0);
}
