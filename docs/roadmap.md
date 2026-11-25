# WebGPU render port roadmap

Port ourCraft's renderer from OpenGL 4.3+ (with bindless textures) to WebGPU
(wgpu-native on Metal), keeping GLFW for windowing, so the game runs on macOS.
Second port after [space-game-wgpu](../../space-game-wgpu); reuse its stack and
its lessons:

- [WebGPU-distribution](https://github.com/eliemichel/WebGPU-distribution) (CMake, fetches wgpu-native)
- [glfw3webgpu](https://github.com/eliemichel/glfw3webgpu) for surface creation
  - [WebGPU-Cpp](https://github.com/eliemichel/WebGPU-Cpp) for the C++ wrapper
- `wgpu2d` from space-game-wgpu for the 2D menu and HUD layer
- [LearnWebGPU](https://eliemichel.github.io/LearnWebGPU/index.html) for the 3D concepts space-game never needed

Line numbers refer to the tree at commit `503d5b3`. Drafted 2026-11-03.

## Why a port, not an OpenGL fix

macOS stops at OpenGL 4.1. The world renderer needs:

| Feature                                                                            | Requires                                  | Where                                               |
| ---------------------------------------------------------------------------------- | ----------------------------------------- | --------------------------------------------------- |
| Bindless textures (`glGetTextureHandleARB`, `sampler2D(handle)` in GLSL)           | `GL_ARB_bindless_texture`, never on Apple | 22 call sites, 7 files; `defaultShader.frag` line 2 |
| Shader storage buffers                                                             | GL 4.3                                    | 53 uses; chunk vertex data, lights, texture handles |
| `glMultiDrawElementsIndirect`                                                      | GL 4.3                                    | Opaque chunk draw, `renderer.cpp:3303`              |
| DSA and immutable storage (`glCreateBuffers`, `glNamedBuffer*`, `glBufferStorage`) | GL 4.4–4.5                                | About 20 uses                                       |
| `#version 430` shaders                                                             | GL 4.3                                    | 27 of 43 shader files                               |

`installAppleGLFallbacks()` (`glfwMain.cpp:405`) stubs these out so the
program runs without crashing. The menus draw; the world compiles to nothing.
Getting OpenGL to work here would mean rewriting the renderer for 4.1 and then
rewriting it again for WebGPU.

## Working rules

Carried over from space-game-wgpu; they worked.

- One milestone per session. Stop and wait after each.
- Explain the concepts and the API shape before writing code. Assume a graphics
  beginner who now knows 2D WebGPU but not 3D.
- Never write wgpu API calls from memory. Read the vendored `webgpu.h`,
  `wgpu.h` and `webgpu.hpp` in this repo's `build/_deps/`.
- When something is broken, list candidate causes before proposing a fix.
- Gameplay, world generation, networking and chunk meshing stay untouched.
  Only the render layer and its GL-touching call sites move.
- Work on a branch (`webgpu-port`). Never commit unless asked.
- Keep the OpenGL path compiling behind the CMake option. It is the only
  reference for what the world should look like (see open question 1).

## Inventory

### Where OpenGL lives

GL calls per file (`gl[A-Z]…(` matches):

| File                                             | Lines | GL calls | What it does                                                                  |
| ------------------------------------------------ | ----- | -------- | ----------------------------------------------------------------------------- |
| `src/gameLayer/rendering/renderer.cpp`           | 6659  | 676      | Everything 3D: chunk passes, entities, shadows, post-processing, FBOs         |
| `src/gameLayer/rendering/skyBoxRenderer.cpp`     | 914   | 130      | Atmosphere, HDR→cubemap, IBL convolution and prefilter, sun                   |
| `src/gameLayer/blocksLoader.cpp`                 | 2482  | 103      | Loads every block texture and makes it bindless                               |
| `src/gameLayer/rendering/shader.cpp`             | 350   | 51       | GLSL compile, uniform and SSBO lookups                                        |
| `src/gameLayer/rendering/model.cpp`              | 1115  | 39       | assimp models, bindless model textures                                        |
| `src/gameLayer/rendering/chunk.cpp`              | 2677  | 34       | Per-chunk transparent buffers                                                 |
| `src/gameLayer/rendering/bigGpuBuffer.cpp`       | 185   | 29       | One arena buffer holding every opaque chunk face                              |
| `src/gameLayer/rendering/sunShadow.cpp`          | 73    | 19       | Cascaded shadow map textures, bindless                                        |
| `src/gameLayer/gameLayer.cpp`                    | 760   | 15       | Texture params at load (93–134), `glClear` and state at frame start (488–492) |
| `src/platform/glfwMain.cpp`                      | 739   | 12       | Context hints (471–479), glad, Apple fallbacks, ImGui GL3 backend             |
| `src/gameLayer/gamePlayLogic.cpp`                | 3318  | 8        | Player skin upload and bindless handle (171–181), `glViewport` (347)          |
| `src/gameLayer/multyPlayer/createConnection.cpp` | 1346  | 7        | Other players' skins, bindless (755–764)                                      |
| `src/gameLayer/profiler.cpp`                     | 407   | 7        | GPU timer queries, debug groups                                               |
| `src/platform/errorReporting.cpp`                | 64    | 6        | GL debug callback                                                             |

Out of scope: `PBRTool/` and `noiseTool/` are separate GL apps. Turn them off
in CMake on the WebGPU path.

### The renderer interface the game calls

From outside `src/gameLayer/rendering/`:

- **Lifecycle.** `renderer.create`, `reloadShaders`, `sunShadow.init`,
  `gyzmosRenderer.create`, `pointDebugRenderer.create`.
- **Assets.** `blocksLoader.loadAllTextures` / `clearAllTextures` /
  `setupAllColors` / `loadAllItemsGeometry`, `modelsManager.loadAllModels` /
  `clearAllModels`, `renderer.recreateBlocksTexturesBuffer`,
  `renderAllBlocksUiTextures` (renders 3D block icons into textures for the UI).
- **World frame.** `renderFromBakedData` (one call, about 1800 lines; it calls
  `renderShadow` and `renderEntities` itself), `renderDecal`,
  `gyzmosRenderer.render`, `pointDebugRenderer.renderCubePoint`.
- **Debug lines.** `gyzmosRenderer.drawLine` (37 sites), `drawCube` (9).
- **2D.** gl2d `renderRectangle`, `renderText`, `renderCircleOutline`,
  `pushCamera` / `popCamera`, `getViewRect`, `getTextSize`. About 150 call
  sites, mostly `UiEngine.cpp`, `renderSettings.cpp`, `mapEngine.cpp`. glui
  (112 sites) is layout math only, as in space-game.

This is the seam. A WebGPU renderer that implements these methods lets the
game code stay as it is.

### How a frame works today

`Renderer::renderFromBakedData` (`renderer.cpp:2598`), in order:

1. Frustum culling and chunk sort (CPU, 2846).
2. Sky box into `fboMain` (2912).
3. **Depth prepass** with `zpassShader`, then the **solid pass** with

   `glDepthFunc(GL_EQUAL)` (3371–3394). Opaque chunks are one
   `glMultiDrawElementsIndirect` (3303).

4. Sun drawn alone, then mask and radial blur for **god rays** (3475–3532).
5. Entities (3561).
6. **Water and transparency** with depth peeling: water-only depth into

   `fboCoppy`, first transparent layer, copy color and depth, last transparent
   layer (3586–3659). Transparent chunks are one `glDrawElementsInstanced` each.

7. **SSR** (3698).
8. **Automatic exposure**: mipmap the HDR color down to 1×1, then

   `glReadPixels` into a PBO and read it a frame later (3755–3790).

9. **Bloom**: filter, downsample chain, Gaussian blur ping-pong, add mips (3843–3999).
10. **Post**: HBAO and apply, apply bloom, underwater warp, tone map, FXAA to

    the default framebuffer (4019–4248).

11. **Lens flare**, gated by sun occlusion queries (`sunFlareQueries[3]`, 3462) (4257).

`renderShadow` (5466) renders three cascades plus a sun shadow separately.

### Render targets

`fboMain` (`renderer.cpp:1737`) has five color attachments plus depth:

| Slot | GL format        | Contents             | WebGPU format                                                                               |
| ---- | ---------------- | -------------------- | ------------------------------------------------------------------------------------------- |
| 0    | `R11F_G11F_B10F` | HDR color            | `rg11b10ufloat`, renderable only with feature `RG11B10UfloatRenderable`; else `rgba16float` |
| 1    | `RGB16F`         | View-space positions | `rgba16float` (no 3-channel targets in WebGPU)                                              |
| 2    | `RGB16UI`        | Normals              | `rgba16uint`                                                                                |
| 3    | `R11F_G11F_B10F` | Bloom input          | as slot 0                                                                                   |
| 4    | `GL_RED`         | Material (roughness) | the alpha of slot 1                                                                         |

Milestone 11 checked this against `maxColorAttachmentBytesPerSample` (32 by
default; wgpu-native v24 does not report the adapter's own): as a render
target `rg11b10ufloat` costs 8 bytes, not the 4 it stores, so GL's five
slots come to 8 + 8 + 8 + 8 + 1 = 33. The roughness moved into slot 1's
alpha, which GL's `RGB16F` never had: four targets, exactly 32. Other targets: `fboCoppy`, two god-ray targets,
`fboLastFrame` and `fboLastFramePositions` (history for SSR), `fboHBAO`,
`fboSkyBox`, two bloom ping-pong targets.

### Chunk geometry

Each visible block face is one 16-byte **instance**: `short` orientation,
`short` texture index, `ivec3` position (`bigGpuBuffer.cpp:5`, divisor 1). The
four corners come from a 4-entry `GL_UNSIGNED_BYTE` index buffer drawn as
`GL_TRIANGLE_FAN`. The vertex shader reads corner offsets and UVs from storage
buffers (`u_vertexData`, `u_vertexUV`) using orientation and `gl_VertexID`.
Camera precision trick: `u_positionInt` + `u_positionFloat`, so positions stay
camera-relative integers. This design maps well onto WebGPU.

### Textures

About 6.6k PNGs under `resources/assets/blocks`, in mixed sizes: 4717 at 64×64,
1417 at 128×128, 296 at 16×16, plus tall animation strips (16×512, 64×256,
128×384, …). Each block has up to four maps (albedo, normal, material,
parallax). Every map gets a bindless handle written into the
`u_textureSamplerers` storage buffer; the fragment shader indexes that buffer
and samples through the handle. Skins, models, shadow cascades and a white
fallback texture use bindless the same way.

## What changes going to WebGPU

Things WebGPU does not have, each with what replaces it:

| OpenGL                                             | WebGPU                                                                                                                                  |
| -------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------- |
| Bindless handles                                   | `texture_2d_array` per size bucket plus an index table, or `binding_array<texture_2d<f32>>` (wgpu-native feature `TextureBindingArray`) |
| `GL_TRIANGLE_FAN`, `GL_UNSIGNED_BYTE` indices      | Triangle strip (4 vertices, reordered) with no index buffer; corner from `vertex_index`                                                 |
| `glMultiDrawElementsIndirect`                      | wgpu-native `MultiDrawIndirect` feature, or a loop of `drawIndirect`; `firstInstance` in indirect args needs `IndirectFirstInstance`    |
| `glGenerateMipmap`                                 | CPU mips at load, or a render-pass mip chain                                                                                            |
| `glReadPixels` into a PBO                          | `copyTextureToBuffer`, then `mapAsync` a frame or two later                                                                             |
| `glBlitFramebuffer`, FBO copy helpers              | `copyTextureToTexture` (same format; depth copies whole subresources only) or a fullscreen pass                                         |
| `glDepthFunc` and blend toggles mid-pass           | Baked into each render pipeline; one pipeline per state combination                                                                     |
| Loose `uniform` variables (dozens per shader)      | Uniform buffer structs with WGSL alignment rules (`vec3` pads to 16)                                                                    |
| GL timer queries, occlusion queries                | Query sets (timestamp needs feature `TimestampQuery`)                                                                                   |
| GLSL 430                                           | WGSL, written by hand; wgpu-native also accepts GLSL through `WGPUShaderModuleGLSLDescriptor`, but not with bindless                    |
| Clip-space depth −1..1, bottom-left texture origin | Depth 0..1, top-left origin                                                                                                             |

The last row needs the most care. Projection matrices need
`GLM_FORCE_DEPTH_ZERO_TO_ONE` (or the `_ZO` glm functions), and every
screen-space shader that rebuilds positions from depth will be quietly wrong
until it is updated. That includes SSR, HBAO, god rays, fog and
`defaultShader.frag:1928`. Decided in milestone 5:

### Conventions (decided in milestone 5)

- **Depth: standard 0..1.** Projection is `glm::perspectiveRH_ZO` from the
  camera's fov and planes; near maps to 0, far to 1. `Depth32Float`, compare
  `Less` (where GL said `GL_LESS`; `GL_LEQUAL` becomes `LessEqual`), cleared
  to 1. Porting a shader that rebuilds a position from depth means dropping
  its `depth * 2.0 - 1.0`: WebGPU's NDC z is the stored depth. Reversed-Z was
  considered and not taken, to keep ported shaders one step from the GL ones.
  `Camera::getProjectionMatrix` stays −1..1, because the OpenGL path and the
  CPU frustum culling use it; the WebGPU renderer builds its own.
- **Clip-space y points up**, as in GL, so projections need no flip and a
  triangle counter-clockwise in GL is counter-clockwise here (`FrontFace::CCW`,
  `CullMode::Back`).
- **Render targets are top-first.** Row 0 of a framebuffer or render target is
  the top of the image in WebGPU and the bottom in GL. A screen-space shader
  turns NDC into a texture coordinate with `uv = (0.5 + 0.5*x, 0.5 - 0.5*y)`
  (GL: `0.5 + 0.5*y`), and `@builtin(position).y` counts down from the top
  (GL's `gl_FragCoord.y` counts up).
- **Sampled textures are not flipped.** In both APIs memory row 0 is v = 0.
  Upload block textures with the rows the GL path uploads (bottom-first after
  `stbi_set_flip_vertically_on_load(true)`), and every mesh UV carries over
  unchanged.
- **Positions are camera-relative.** The CPU subtracts the camera position in
  doubles and the GPU gets small floats, as GL does with `u_positionInt` +
  `u_positionFloat`; the view matrix is `Camera::getViewMatrix` (rotation only).

The feature names above come from space-game-wgpu's vendored headers. Re-check
them against this repo's headers once milestone 1a fetches them.

## Milestones

Each milestone is one session and ends with a visible result. Type follows
space-game: _Learning_ is new graphics concepts, _Game-specific_ is wiring
ourCraft. Phases B–D are where the new 3D concepts are.

### Phase A: a WebGPU app that reaches the world

| #   | Milestone        | Ends with                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | Type          |
| --- | ---------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------- |
| 1a  | Deps and adapter | `RENDERER_WEBGPU` CMake option (default OFF) with WebGPU-distribution, glfw3webgpu and WebGPU-Cpp, wired as in space-game. GL-only tools (`PBRTool`, `noiseTool`) off on that path. Adapter and supported features printed, including the ones in the table above.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         | Mixed         |
| 1b  | Clear color      | Device, surface, resize, sRGB `CAMetalLayer` pin, all lifted from space-game. Window shows a solid color.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | Game-specific |
| 2   | Null GL scaffold | On the WebGPU path, glad's function pointers are filled with generated do-nothing stubs (`tools/genNullGL.py` → `src/platform/nullGLStubs.inl`, overrides in `nullGL.cpp`), so all existing GL code runs as a no-op. ImGui runs input-only. `OURCRAFT_WORLD=<world>` boots straight into a world. Game boots, hosts its server, generates and meshes chunks, and runs its loop with a cleared screen. GL path unchanged.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   | Game-specific |
| 3a  | Menus on wgpu2d  | `wgpu2d` vendored in `thirdparty/wgpu2d` (space-game `71d8666`) and owning the device and frame. A shim `gl2d/gl2d.h` makes `gl2d` an alias for `wgpu2d` for the game and glui; gl2d compatibility in `wgpu2d.h` (gl2d text and fonts, 9-patch, `Camera::follow`, `createFromFileData`, `bind`, zero-filled `readTextureData`). `WGPU_SCREENSHOT_FRAME=N` saves a frame. Title menu and in-world HUD draw.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 | Game-specific |
| 3b  | 2D parity        | Real `readTextureData` (GPU readback, `CopySrc` on sprite textures) so block colours and skins sent over the network are right. Both builds save screenshots (`WGPU_SCREENSHOT_FRAME`; the GL one is taken before ImGui) and `OURCRAFT_INPUT` scripts clicks and keys to reach menus. Compared against GL: title, settings and rendering settings match pixel for pixel except the background photo's mip edges (odd-sized image; Apple's `glGenerateMipmap` filters differently); the in-world HUD matches. Fixed on the way: `createFromBuffer`/`readTextureData` take and return rows bottom-first as gl2d did (item icons were upside down), and quads mirrored by a negative size are culled as under the game's `GL_CULL_FACE` (slider knobs covered the bar's border). The inventory has no GL reference on the Mac (see open question 1); on WebGPU its block icons draw white until milestone 10. | Game-specific |
| 4   | ImGui on WebGPU  | A renderer backend ported from space-game-wgpu (`src/platform/wgpuImgui.cpp`, `resources/shaders/webgpu/imgui.wgsl`) instead of upgrading ImGui: its bundled `imgui_impl_wgpu` targets an older `webgpu.h`, and 1.85 already has every API the backend uses, so the OpenGL path and the game's ImGui code stay as they are. Index buffer with `VtxOffset` as base vertex, scissors in framebuffer pixels, packed `Unorm8x4` color, font atlas as a wgpu2d texture. Debug windows draw and match the GL build pixel for pixel. Multi-viewport stays off on WebGPU (each OS window would need its own surface), and `ImGui::Image` of the renderer's GL framebuffers shows nothing until those are ported.                                                                                                                                                                                                   | Game-specific |

### Phase B: an unlit world you can play

| #         | Milestone                        | Ends with                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     | Type          |
| --------- | -------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------- |
| 5         | First 3D: depth and a camera     | `wgpuWorld` (`src/gameLayer/rendering/wgpuWorld.cpp`, `resources/shaders/webgpu/testCubes.wgsl`), called from `Renderer::renderFromBakedData`: a `Depth32Float` texture sized to the surface, `perspectiveRH_ZO` times the camera's view in a uniform buffer, `CullMode::Back`, and two interpenetrating test cubes near the player built from `vertex_index`. wgpu2d gained `wgpuBeginSurfacePassWithDepth`, a world pass before the 2D one. Checked: face colors show only outside faces; the nearer cube stays in front though drawn first; cube bounds in screenshots match a CPU projection to a pixel, before and after a scripted camera turn (`OURCRAFT_INPUT` gained `move@x,y` and `key@F9`). Conventions are written down above.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   | Learning      |
| 6         | Chunk faces                      | Opaque faces in one growable `wgpu::Buffer` arena (first-fit allocator in faces, doubling with a GPU copy), read with instance step mode; the corner table from `recreateBlockGeometryData` in a read-only storage buffer; a 4-vertex triangle strip per face (corners 0,1,3,2, the fan's winding); one `draw(4, faces, 0, firstFace)` per frustum-visible chunk, near to far. `Chunk::sendDataToOpenGL` and `clearGpuData` feed and free the arena (GL's own `BigGpuBuffer` is switched off, so this is the first arena that runs). Faces shaded by the `vertexColor` table times a flat color hashed from the texture index (`resources/shaders/webgpu/chunkFaces.wgsl`). World shape visible: about 160-260 draws and 250k-440k faces a frame at the start of `test`; culled and unculled renders differ by 11 pixels; shutdown frees every range back to one. No animation, no alpha test (tall grass draws as solid quads), no transparent faces yet. `OURCRAFT_INPUT` gained `quit`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    | Learning      |
| 7         | Block textures without bindless  | One 128×128 `texture_2d_array`, not a binding array: a binding array is capped at `maxSampledTexturesPerShaderStage` (128 here), while the array holds up to `maxTextureArrayLayers` (2048 on the adapter; the device now asks for it, since the default is 256). About 1,600 PNGs on disk, mostly 128×128, some 64×64 and 16×16, and tall 128×256 to 128×1280 strips; the GL shader samples the strips whole, so there is no animation to handle. The loader keeps making wgpu2d textures; nullGL's `getTextureHandle` now carries each texture's id in the handle's low 32 bits, so `BlocksLoader::gpuIds` (4 slots per block) still says which texture each slot shows. `wgpuWorld::setBlockTextures` gives every distinct texture a layer (448 layers for 588 slots in `test`; unloadable slots fall back to slot 0's default) and builds the array on the GPU (`resources/shaders/webgpu/blockTextures.wgsl`): `fill` copies each texture into its layer with a row flip (nearest enlargement, box-averaged reduction), and `downsample` makes mips 1-4 for all layers at once, in about 27 ms. A slot → layer storage buffer replaces `u_textureSamplerers`; the UV table joins the corner table. Sampler nearest, nearest mip, repeat, max LOD 4, as GL; GL's 4× anisotropy is dropped (WebGPU allows it only with linear filters). Alpha-tested cut-outs for grass, flowers and leaves. About 39 MB of GPU memory duplicates the wgpu2d copies, which the UI still uses. GL can't draw the world on this Mac to compare against, so the check is the frame itself: grass sides upright, cut-outs clean, no validation errors. Textured, unlit world.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | Learning      |
| 8         | Indirect draws                   | As GL's `glMultiDrawElementsIndirect`: the frustum-culled list becomes one 16-byte argument record per chunk (4 vertices, its faces, `firstInstance` = its arena range), written to an `Indirect` buffer each frame (one buffer, doubled when outgrown; queue order makes reuse safe), then one `multiDrawIndirect`. wgpu2d now asks the device for `IndirectFirstInstance` and wgpu-native's `MultiDrawIndirect` when the adapter has them; without `IndirectFirstInstance` the world falls back to direct draws. `OURCRAFT_WORLD_DRAWS=direct                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               | indirect      | multi`picks the path, and shutdown prints the average CPU time spent recording the chunk draws. All three give pixel-identical frames. On this Mac the difference is in the noise: ~150 chunks record in 25-30 µs with vsync, and in two uncapped runs each multi took 124-149 µs, direct 145-156 and a loop of`drawIndirect`161-168, against a 13.3 ms frame. Metal has no native multi-draw, so wgpu loops`drawIndirect`underneath; the GPU work is the same. Frame time stayed 13.3 ms (the display's 75 Hz) even with`PresentMode::Immediate`: macOS composites windowed apps at the display rate, so `nextDrawable` waits regardless. (`slow-frames.log` is space-game's log, not a baseline here.) The indirect buffer is the place a later GPU-culling pass would write its arguments. | Learning |
| 9         | Transparency and water           | Transparent faces (water, ice, glass, decals) get a second arena range per chunk (`Chunk::sendDataToOpenGL` → `wgpuWorld::setChunkTransparentFaces`), drawn after the opaque pass far to near (chunks in list order, faces as the baker sorted them). GL's water depth peel, step for step: copy depth → peel depth; a depth-only pass draws LOD-0 water into it (the nearest water surface); the peel pass draws LOD-0 transparent faces beyond that surface onto the frame; color and depth are copied (`copyTextureToTexture`, between passes); the final pass draws every transparent face blended, water reading the copies. Four pipelines replace GL's state toggles: water depth (Less, no color), peel (alpha blend, Less, back culling), final (alpha blend, LessEqual, no culling) and final without peel (`waterType` 0); a WGSL `override` picks the fragment mode. The copies are read with `textureLoad` at the fragment's pixel. Unlit adaptation: water is `u_waterColor` converted to sRGB, mixed with what is under it by a view-angle Fresnel term and darkened with depth; glass alpha rises at grazing angles as in GL. Water's surface sits 0.08 below the block top; the waves and the dudv refraction wait for animation. Leaves were already alpha-tested (milestone 7). wgpu2d gained `wgpuFrameEncoder`/`wgpuFrameTexture` and a load-depth option. Checked in a copy of `test2` (a creative world, reached by flying): pond bed visible through the water, clean edges, no validation errors. Not yet checked in a scene: glass, and the no-peel path. `OURCRAFT_INPUT` gained `hold@W,N`, `key@Space`/`key@LShift` and negative `move@` coordinates; `WGPU_SCREENSHOT_FRAME` takes a list.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      | Mixed         |
| 10a       | Block cubes, decals, debug lines | Done: the world-data half of row 10. Dropped block items are instanced 0.4-scale cubes in the opaque pass (`entities.wgsl`): a 64-byte record each (position, brightness, six face slots into the milestone 7 layer table), the 36 vertices from GL's `vertexDataOriginal`, back faces culled as GL does. GL's `pow(x, 2.2)` ambient on a linear color is just `x` on this world's sRGB output. The block-breaking crack reuses `chunkFaces.wgsl`'s vertex stage with a `zBias` override (half GL's bias, for 0..1 depth) and `fs_decal` (one of crack.png's 10 frames, v flipped: wgpu2d stores images top row first, gl2d bottom first), in a pass of its own after the world, as GL draws it. GyzmosRenderer's cubes (the block-selection outline) and lines become camera-relative line segments: WebGPU has no polygon mode, so each cube triangle's three edges are emitted, which is what GL's `glPolygonMode(GL_LINE)` shows (face diagonals included); lines are 1 px. Checked in copies of `test`: outline, crack frames growing while a block breaks, dropped cubes textured per face. `OURCRAFT_INPUT` gained `hold@Mouse,N` and digit keys.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      | Game-specific |
| 10b       | Models and items                 | Done: players and creatures, the right hand, item entities and the held item. `model.cpp` and `BlocksLoader` now also hand their CPU vertex data to `wgpuWorld::setMesh`, keyed by the GL VAO name (`removeMesh` on cleanup), so the renderer's existing draw lists find their WebGPU meshes. Skinned models read the frame's bones from a storage buffer (`vs_model`, a base bone per instance); each entity's four textures (GL's bindless handles, wgpu2d ids here) form a group-2 bind group, cached per combination; one indexed draw per entity, `firstInstance` picking its record. Items (`vs_item`) carry their model matrix and brightness in a record each. Entity and item UVs are v-flipped like the crack decal. Brightness is GL's linear `v_color` taken to sRGB (`pow(c, 1/2.2)`). The world's `render()` now stops after the opaque pass so entities draw before the transparency passes (`renderTransparent()`), GL's order. Models are drawn without culling, because the hand is mirrored by a negative scale. Checked in copies of `test` and `test2`: the hand in the mage skin, the held sword and apple, a dropped apple the right way up, and a training dummy moved in front of the camera (a debug-only placement, since none stood in view): burlap head, straw arms and post, which only map like that with the right v orientation (the texture's lower half is empty). Not checked: other creatures (none in these worlds), items held in third person, multiplayer skins (`model.cpp` decodes them with stbi's global flip state). The inventory's block icons (`renderAllBlocksUiTextures`) were white: GL draws each block once into a 64x64 texture, and on WebGPU those calls were stubs that left GL names wgpu2d did not know. Each icon is now a `wgpu2d::FrameBuffer` that `wgpuWorld::renderBlockIcons` draws into (`blockIcons.wgsl`), on a command buffer of its own at load time: GL's cameras (ortho, depth remapped to 0..1), the whole entity geometry (cube, stairs, slab, wall, furniture ranges), the per-face texture slots and GL's normal lighting, alpha kept. `wgpuMarkTargetDrawn` (wgpu2d) tells wgpu2d a target drawn by an outside pass needs no first clear, which otherwise also made it read back empty. Checked: blocks, stairs, slabs and walls in the creative tab, and furniture icons read back to a PNG. | Game-specific |
| 10-parity | Playable on Mac                  | Walk, mine, place, open the inventory, join a local server. Screenshots against the reference (open question 1). Phase B is not done until this passes.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       | Game-specific |

### Phase C: lighting

| #   | Milestone                 | Ends with                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     | Type     |
| --- | ------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------- |
| 11  | G-buffer                  | Done. The 3D world draws into off-screen targets instead of the surface: the G-buffer (`rg11b10ufloat` HDR color, `rgba16float` view-space positions with the roughness in their alpha, `rgba16uint` packed normals, `rg11b10ufloat` bloom) and the depth. Four targets, not GL's five: see "Render targets" for the 32-byte budget. wgpu2d requests `RG11B10UfloatRenderable`. Opaque chunks: the depth prepass (`fs_depth`, alpha test, every color target `writeMask` None, GL's `glColorMask(0)`) and the solid pass (`Equal`, no depth writes) in one render pass, the shared vertex output `@invariant`; the renderer's `zprepass` off gives one `Less` pass. Cubes and entities write the G-buffer too (GL's entity shaders write all of fboMain); glass and water blend into the HDR color alone, and the peel copies it rather than the surface. The HDR color holds linear light like GL's: each world shader keeps its unlit math and converts its result with GL's sRGB curve, and the composite (`gbufferView.wgsl`, a fullscreen triangle into wgpu2d's 2D pass) converts back; the crack decal and gizmo lines still draw on the surface after it, as GL draws them after its post. The same shader draws each attachment, the roughness and the depth into small wgpu2d targets for the ImGui "G-buffer" header (client controll window), only while it is open; `WGPU_GBUFFER_VIEW=0-5` puts one on the screen instead. Normals are the face's (GL's cross product for non-cube shapes; entities by the inverse transpose, via cofactors, sign kept for the mirrored hand); normal and material maps are not loaded yet, so the roughness is GL's 0.9 and bloom is 0. Checked against a build of milestone 10b on the same frames: within 2 levels everywhere (`rg11b10` rounding) but for a gizmo line lying in a block face (a depth tie) and a few edge pixels, water and its peel included; prepass off differs by 4 pixels. Transparent faces write no positions or normals yet (SSR, milestone 17).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    | Learning |
| 12  | Sun, ambient, block light | Done. `defaultShader.frag`'s lit path, split three ways: `world.wgsl` (the shared uniforms, now 256 bytes, and the sRGB helpers), `lighting.wgsl` (GL's BRDF: GGX, Smith, Schlick, Oren-Nayar; point lights; the AO shapes from `ao.png`; normal-map rotation; paint) and `chunkFaces.wgsl`, which reads every texture up front (`textureSample` must stay in uniform control flow) and then shades. WGSL has no includes, so wgpu2d's shader loader now expands lines `#include "name.wgsl"`, relative to the including file, each file once. Light levels come from the face data (sky and block nibbles), with GL's ambient formula and `u_baseAmbientExtra`; the sun is GL's `mainLightPosition` with its color. Normal and material maps are the texture array's slots +1 and +2: the roughness now comes from the material map, and emissive texels feed the bloom target. Point lights: each chunk's list goes to `wgpuWorld::setChunkLights` with its faces, and each frame the visible chunks' lights, nearest first up to `maxLights`, fill a storage buffer (`lightParams.y` counts them; the `useLights` setting gives 0). Glass and water are lit the same way in `fs_blend`. The composite applies the exposure, `ACESFitted` and the sRGB curve, as `toneMap.frag` does by default. Entities keep GL's per-entity light factor. No BRDF LUT: GL samples it only under `physicallyAccurateReflections`, a false constant. Auto-exposure is held at GL's starting 1.6 and 0 bonus ambient: GL's luminance readback is a stub on this path, so updating it drifted the exposure to 2.0 (milestone 16 ports the readback and turns the update back on). Deferred: shadows (`shadows` defaults to 0, so shadow = 1; milestone 13), fog (14), SSR (17), underwater, caustics and the animated water normals (18), `showLightLevels`, dither and vignette (15). Pitfall: naga does not rename MSL reserved words, so a struct member called `fragment` fails Metal's compile ("'user' attribute cannot be applied to types"). Checked by eye on `test`, `test2` and `appletest` (sunlit tops brighter than sides, AO in corners, snow not clipped, 9-41 point lights a frame) and in the normal and roughness views; GL's capture on this Mac shows the UI over a black world, so there is no GL frame to diff against.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               | Learning |
| 13  | Shadows                   | Done. GL's three sun cascades (2048, 2048 and 1024 texels, `Depth32Float`), drawn before the opaque pass when the `shadows` setting is on (GL's default is off; `OURCRAFT_SHADOWS=0                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           | 1        | 2`overrides it for test runs). The matrices are renderShadow's: the camera frustum from GL depth -1 to 0.9985, 0.9995 and 0.99994, turned so the sun is +z, made a cube as long as its diagonal, then an orthographic box 500 blocks deeper both ways.`renderer.cpp`'s `sunCascadeMatrix`builds them in double from world coordinates, and`wgpuWorld`folds in the camera position (so the shader keeps camera-relative positions) and remaps depth by z/2 + 1/2, which gives exactly the numbers GL's shader compares, so its biases carry over. One deliberate difference: GL starts its box's running maximum at`-numeric_limits<double>::min()`(about -2e-308, not the most negative double), so its box always reaches back to the world origin on each axis, which spreads the first cascade over hundreds of blocks a few hundred blocks from spawn; here it starts at`lowest()`. Each cascade is a depth-only render pass (no color attachment) with its own pipeline: `vs_shadow`(the face placed by`u.shadowMatrices[shadowCascade]`, an override) and the prepass's `fs_depth`, so leaves and grass cast their cut-outs; back faces culled as GL leaves `GL_CULL_FACE`. Every loaded chunk's opaque faces are culled against each cascade's box, as GL loops over `loadedChunks`, and the records join the frame's indirect buffer. Sampling (`lighting.wgsl`'s `sunShadow`, GL's `shadowCalc2`): the cascade by view depth (16 and 44 blocks), GL's biases, and a comparison sampler (nearest, `LessEqual`, reference z - bias) through `textureSampleCompareLevel`, which needs no derivatives and so is allowed in branches and loops; off the map counts as lit (GL's border of 1; WebGPU has no border color). Hard is one tap; soft is GL's nine Vogel-disk taps turned by interleaved gradient noise, the outer five first, to the power 2.2. The shadow scales the sun term and the sky part of the ambient (up to 5 levels on sun-facing faces), on glass and water as well. A pass may not draw into a texture its bind groups also bind, so the shadow passes bind a copy of the world group with a 1x1 depth in the three map slots, and that stand-in fills them in the main group until shadows are first switched on (36 MB of maps, made then). Pitfall: naga's override pass rejected GL's noise written as a `vec3` constant with swizzles (`ExpressionAlreadyInScope`, failing every face pipeline), so it is written with literals. Checked with a temporary 0.15 day time, rendering the shadow factor alone: the stone pile's far side, houses, trees and grass blades cast where they should, no acne on lit faces, no seam between cascades; `appletest` with soft shadows and water has no validation errors. Frame time stays at the 13.3 ms vsync; recording the draws goes from 40 µs to 144 µs (hard) and 178 µs (soft), mostly the CPU culling of all loaded chunks three times. Not done: GL's shadow preview (`renderShadowIntoTexture`) and the caustics' use of the shadow (milestone 18); GL's own `renderShadow` still runs harmlessly against the null GL when the setting is on. Testing note: in a scripted run the player is sometimes still in the air at the capture frame, and the frame shows only the black sky; check the hand's pose (lower while falling) before blaming the shader. | Learning |
| 14  | Sky                       | Done (`sky.wgsl`). The bake: GL's three skies (day, twilight, night; `createSkyTextures`' settings, the day sky's from `skyConfig`, re-baked when they change) into three 128x128 cubemaps in the HDR format. A cubemap is a 2D texture of six layers, sampled through a `Cube` view and drawn into through a 2D view of each layer: 18 small passes, each a fullscreen triangle whose instance names the sky and face (a direct draw may start at any instance). The bake shader finds each texel's direction by running the cube-face table (shared by OpenGL, Vulkan, Metal and WebGPU) backward, not through GL's `lookAt` capture matrices, whose up vectors make up for OpenGL's bottom-up framebuffers and would turn the side faces over on WebGPU's top-down ones. The scattering is GL's modified O'Neil shader, in which `fCosSun` is forced to 0, so each sky depends only on how high the direction points. Every frame, before the world: `drawBefore`'s two skies and mix (as three weights) times 1.2, drawn by one fullscreen triangle into two targets at once, the HDR color and a screen-sized sky copy (GL's `fboSkyBox`, which GL fills by copying); the opaque pass then loads the color instead of clearing it. GL's turning of each sky about the vertical by `clock()` is left out: a sky that only changes with height looks the same turned. Not made: GL's diffuse convolution and specular prefilter of each sky (and the BRDF LUT, milestone 12): only `physicallyAccurateReflections`, a false constant, would read them. Fog (`chunkFaces.wgsl`'s `computeFog`, GL's): the lit color mixed toward the sky copy at the pixel, by a near haze thinning with height and a hard far edge at the view distance less a chunk; above water only; on opaque faces, glass and water. The sky copy rides in the frame group (group 1, with the peel's copies), which the opaque lit pipelines now bind too. GL divides by the near-fog density, so its setting of 0 ("disables it", by the menu) gives a NaN; here 0 skips the near fog. The sun and moon (`renderSun`, `sun.frag`): quads 4 units out along `sunPos` and opposite it, scaled as GL scales two matrix entries, at the far plane (LessEqual, no depth writes) so terrain hides them, the color added by alpha, the bloom written over, positions and normals masked; drawn at the start of `renderTransparent`, after the entities and before glass and water, as GL does, with the twilight hue shift. Checked with temporary day times of 0.10 and 0.60 (morning sun with its halo cut by a hill's silhouette; night sky with the moon and a purple horizon from the twilight blend) and at noon in `test` and `appletest` (blue sky lightening toward the horizon, distant hills and water fading into it), with no validation errors; frame time unchanged at the 13.3 ms vsync. GL's own sky draw still runs harmlessly against the null GL. Not done: the sun for the god rays and the lens flare (milestone 18). | Learning |

### Phase D: post-processing

| #         | Milestone                                       | Ends with                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             | Type          |
| --------- | ----------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------- |
| 15        | Post chain skeleton                             | Done (`post.wgsl`). The end of GL's frame: the tone mapper (`toneMap.frag`: exposure; `adjustColor`'s saturation, vibrance, shadow and highlight boost, lift and gain, gamma; the five tone mappers, ACES, AgX "punchy", ZCAM with its gamut search, Uncharted 2, PBR Neutral; the sRGB curve but for AgX; the 1/255 gradient-noise dither; the vignette), then FXAA (`fxaa.frag`, 12 search steps). With FXAA on, as by default, the tone mapper writes an intermediate target that FXAA reads onto the surface in wgpu2d's 2D pass; with it off, the tone mapper writes the surface. Each pass is a fullscreen triangle with one bind group (uniforms, source, a linear clamped sampler) and one pipeline per target format. Every read is `textureSampleLevel` (GL's `textureOffset` is its offset argument): FXAA branches and loops on what it reads, where `textureSample`, which takes derivatives, is not allowed. The intermediate target is `rg11b10ufloat` as GL's `fboCoppy` is, so FXAA sees GL's 5-6 mantissa-bit quantization of the tone mapped image (about 1-2 levels in the sky); `rgba8unorm` would be a free improvement after parity. No ping-pong pair yet: this chain's steps all change format, bloom (16) adds into the HDR color by blending, and the first pass that must read and write HDR color is the underwater warp (18), which will add the second texture. The renderer passes the shading settings as GL sets the uniforms (lift _ 0.2 - 0.1, gain _ 0.4 + 0.8). `WGPU_GBUFFER_VIEW=1-5` still replaces the chain with a debug view; `gbufferView.wgsl`'s view 0 remains the simple preview. Checked from one camera by switching the composite per frame (a temporary hack, removed): against milestone 14's composite the center is identical and the corners darken by the vignette GL's formula predicts (109 to 94 at a corner, 133 to 119 at the top center), nothing differs by more than 32; FXAA changes 0.6% of pixels by more than 8 levels, smoothing the hand's stair-stepped edges; the five tone mappers each render a plausible frame. The dither's noise pattern is mirrored vertically against GL's (WebGPU's pixel rows run down). Frame time stays at the 13.3 ms vsync.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     | Learning      |
| 16        | Bloom and auto exposure                         | Done (`bloom.wgsl`). Both run in the composite, on the frame encoder, before the debug views and the tone mapper. **Auto exposure:** GL's `glGenerateMipmap` of the HDR color becomes an `rgba16float` mip chain from half the surface down to 1x1, one render pass per level into a single-mip view (a linear read at a target texel's center averages the 2x2 under it). The 1x1 texel is copied into a 256-byte `MapRead` buffer (a copy row is padded to 256 bytes). A mapped buffer, or one waiting to map, may not be used by a submit, so the copy is recorded in one frame and `wgpuBufferMapAsync` is called at the start of the next `render`, after that frame's submit. `wgpuDevicePoll` (non-blocking) then fires the callback, which only sets a state, and the halves are read and the buffer unmapped. No new copy is recorded while a reading is in flight. On this Mac a reading arrives every frame (398 in 400 frames); GL's pixel buffer gives one every other frame. `wgpuWorld::takeExposureColor` hands each reading to the renderer once, and GL's arithmetic follows: the 1/2.2 power, the luminance and `adaptiveExposure.update`, which runs again (milestone 12 had skipped it). A bright snow scene averages about (1.09, 0.89, 0.72), so the exposure heads toward 1.05; a grass scene reads 0.39 and holds near 1.61. **Bloom:** GL's sequence pass for pass. The filter adds the HDR color's bright pixels into the G-buffer's bloom target (blend One, One). Two `rg11b10ufloat` blur chains follow (GL's `bluredColorBuffer`, mip 0 at half the surface, GL's level count: 5 at 500x500), with a view and a bind group per level. At each level come Call of Duty's 13-tap downsample, the tent copy (divided by 12, as GL's) and a Gaussian each way. The levels are added back up smallest first, and the result with its three lens dirt textures (lens, hit, water; nearest sampled, as gl2d loads them pixelated) is added onto the HDR color. `horizontal`, `firstTime` and `lastBloomChannel` run on the CPU as in GL, which picks each pass's group. Each pass reads one mip and writes another view, so a texture is never read and written in one pass. Differences: WebGPU has no border color, so the blur's reads outside 0..1 return black in the shader (GL also fades the outermost half texel). The SSGR term waits for milestone 18 (it adds 0 while god rays are off). The renderer computes the threshold and multiplier before `render`, from the last frame's luminosity, one frame earlier than GL. GL's apply binds `fboMain.color`, a texture name, as a framebuffer. It only lands on the HDR color because HBAO's pass left that bound (with SSAO off it would draw elsewhere); this port draws on the HDR color always. naga's override pass rejected the Gaussian's weight array (`ExpressionAlreadyInScope`, as milestone 13's noise), so its loop is written out. Checked by switching bloom per frame (a temporary hack, removed). At the default settings it lifts the mean by about 8 levels, a haze. GL's numbers predict the same order: a threshold near 0.005 lets almost everything through, and the tent copies and upsamples gain about 13x over 5 levels. At 100x the multiplier the frame washes out, with the lens dirt's blobs at the edges.                                                                                                                                                                                                                                                                                                                          | Learning      |
| 17        | HBAO and SSR                                    | Done (`hbao.wgsl`, SSR in `chunkFaces.wgsl`). **A parity fix first:** GL's transparent passes draw into all of `fboMain`, with blending on the color target only, the positions, normals and materials written over and the bloom's draw buffer off. WebGPU's had written the HDR color alone, so AO over a lake would have read the lake bed. They now draw into the four G-buffer targets (`ColorTargets::GBufferTransparent`; bloom's write mask off) and `fs_blend` writes what `fs_main` does. **AO:** GL calls it HBAO, but its live code is SSAO (the horizon-based version is commented out). At half the surface's size into `r8unorm` (GL's `fboHBAO`, `GL_RED`) come 20 of 32 hemisphere samples 0.5 blocks around the view-space normal, each projected and counted when the G-buffer's position there is in front of it (bias 0.2, range-checked). The apply is a 4x4 box of that, faded out near the view distance, laid over the HDR color as black with alpha AO x 1.45 (SrcAlpha, OneMinusSrcAlpha). It runs where GL's does, after the bloom's blur and before the bloom is added; `compositeFrame` now records exposure, bloom blur, AO, bloom apply, last frame. Positions are read through the linear sampler, as GL's `GL_LINEAR` targets are (a half-size pixel's center falls between four). The integer normals are loaded at the texel: GL samples its `RGB16UI` normals with an `isampler2D` and `GL_LINEAR`, which the GL spec makes incomplete, and drivers that allow it return the texel. The pass and its apply each get their own bind group, since a pass may not bind the texture it draws into. The 4x4 box's y offsets are negated, as GL's run up the screen. **SSR:** GL's standalone SSR pass is `if(0)`; its reflections live in the lit shader (`c_SSR`, on by default), for faces smoother than 0.45. The port is GL's: reflect the view ray about the mapped normal, jitter it by `hash33` of the position (murmur hash on the float bits, `bitcast` here), step up to 50 times by a length set by how squarely the face is seen, compare against last frame's view-space positions, binary-search 20 steps, fade at the screen's edges, and take last frame's color. Water takes the reflection whole before its peel mix (no-peel water darkens 0.2 instead of 0.4 where it reflects); other faces mix by fresnel and roughness. The ray stays in GL's texture coordinates (v up, so its -1..1 bounds test reads the same) and v is flipped only to sample. Nothing is rebuilt from depth (positions are stored), and the x, y and w rows of the 0..1 projection, now in the world uniforms (528 bytes), equal GL's. **History:** after the bloom apply, the HDR color is drawn into an `rgba8unorm` copy (GL's `fboLastFrame` is RGBA8, so reflections are clamped to 0..1; a texture copy cannot convert formats) and the positions are copied as they are. Both join the frame group (bindings 4-6, with the linear sampler). GL takes the face's view position from last frame's positions at the pixel; this uses the face's own, the same while the camera is still. GL's `textureLod(..., 2)` on that one-mip, non-mipmap texture reads level 0. Checked by switching AO or SSR per frame (a temporary hack, removed). AO darkens 5% of `test`'s pixels by more than 8 levels, at grass bases, between plants and on the held hand. SSR changes a pond in `test` from flat cyan to the dark cobblestone wall behind it, with cyan left where rays miss; elsewhere little is smoother than 0.45. Neither `appletest` nor `test2` has water near its spawn. Frame time stays at the 13.3 ms vsync. | Learning      |
| 18        | God rays, lens flare, underwater, color grading | Done (`godRays.wgsl`, `underwater.wgsl`, `fs_sunRays` in `sky.wgsl`). **God rays** (GL's SSGR, in `renderSun`): right after the sun pass, against the depth as the opaque faces and entities left it, so water does not block them. The sun and moon are drawn again at half size into an `rg11b10ufloat` target (GL's `fboSunForGodRays`), with GL's settings for this copy (twilight at least 0.5, moon at 0.35), as instances 2 and 3 of the sun's draw. The geometry is masked to black from the depth, then a 200-tap radial blur runs toward the sun's screen position, with 20 rays from a sine of the angle. The blur runs in GL's coordinates (v up) so that sine is not mirrored. The bloom apply adds the result as GL's `applyBloomData` does: squared over the sky, linear over geometry. So, as in GL, the rays show only with bloom on. **Lens flare:** GL's flare is drawn by the 2D renderer, which already runs on WebGPU; what was missing is its occlusion query count (`GL_SAMPLES_PASSED` around the sun, its stub returned 0, so no flare). WebGPU's occlusion queries only promise zero or non-zero, so the god rays' sun counts instead. Each half-size fragment of the sun's quad checks the four full-size depth texels under it against the far plane, by hand (a shader that writes memory cannot rely on the depth test having run first), and adds those in front of the sky to a storage-buffer atomic. The atomic is cleared each frame and read back with milestone 16's `mapAsync` scheme, now a shared `serviceReadback`. `wgpuWorld::sunVisibleSamples` feeds GL's flare code its `queryDataForSunFlare`. **Underwater:** in the lit shader, the color darkens toward the underwater color with distance (`computeFogUnderWater`, strength 0.94) before the reflections, as GL. The warp pass follows the bloom apply: a sine wobble of the coordinates (in GL's, v up), a 10% tint, and the sky painted outright. It writes its own texture, which the tone mapper then reads (the ping-pong milestone 15 anticipated). The settings are used as GL uses them, unconverted (world uniforms 560 bytes). Positions and color are both sampled linearly, as GL's are, so a light fringe follows silhouettes against the sky. GL's code shows the same, though there is no GL frame to compare. GL with FXAA on and under water tone maps into `fboMain.color` before its last-frame copy, so its next frame's reflections read tone-mapped color; this keeps the HDR copy. **Color grading:** GL has no LUT. Its grading is `adjustColor` in the tone mapper, ported in milestone 15. Left for 18-parity: caustics and the water's animated normals and distortion (`u_waterMove`, the dudv maps; `caustics.png` is missing from this checkout's resources, but GL falls back to `caustics.jpg`, which is there), and the grass and leaves' sway. Checked with the sun pinned overhead (`dayTime` 0.22) and the camera pitched up, all temporary and removed. 376 counts arrived in 380 frames, the last 28148 pixels, and the flare draws. Dimming the god-ray copy every other frame shows a halo with the 20-spoke modulation around the sun, stronger over the held hand than over the sky. Forcing `underWater` paints the sky the underwater color, fades far terrain into it, and tints and wobbles the near grass. Frame time stays at the 13.3 ms vsync.                                                                                                                                                                                                                                                  | Mixed         |
| 18-parity | Full parity                                     | Same seed, position, time of day and settings against the reference, pass by pass, using the ImGui debug views. **Porting half done:** what milestones 6-18 left out. **Animation:** `defaultShader.vert`'s `calculateVertexPos` is `animatedCorner` in `chunkFaces.wgsl`: water's two travelling waves on its surface corners (all 14 water orientations, GL's 56-entry mask), the leaves' sines on every corner and the grass's top corners pushed along one direction. Normals for every shape but the cube faces and still water come, as in GL, from three animated corners. Every vertex entry point goes through `faceVertex`, so the prepass, the solid and transparent passes and the shadow maps move alike (Equal depth holds; GL's `zpass.vert` animates the same way). The clock is wall seconds since start (`animation.x`; world uniforms now 576 bytes): GL's `std::clock() / 1000` is wall time only on Windows, and on macOS it would run on CPU milliseconds, about 1000 times fast. The underwater warp now uses it too. `animation.y` is GL's `u_waterMove` (the renderer's `waterTimer`). **Water textures:** `waterDUDV.png`, `normal.png` and `caustics.jpg` join group 0 at 13-15 with a linear, mipmapped, repeating sampler (16), as gl2d loads them. They tile by world position, so v is negated to read GL's texel (wgpu2d stores rows top first, gl2d bottom first). The `getDudvCoords` family is ported as is. The reads sit in branches, where `textureSample` is not allowed, so each coordinate carries the screen derivatives of its base (`-blockPos.zx + uv`, taken in `readTexels`) for `textureSampleGrad`, and terrain out of water pays nothing. The water's normal is two reads of `normal.png`, flattened to a fifth. In the final transparent pass, what is under the water is looked up 0.009 off along the dudv map (v's part reversed for v down), unless that lands on something in front of the water. The distorted read is linear, as GL's `fboCoppy` is. Caustics on faces in water (flag bit 1) tint the point lights and the sun, with GL's chromatic offset, and add to bloom where they are brightest. **Fixes:** milestone 16's lens dirt was upside down. It is screen space, where both libraries' row orders put the image's top at the top, so it now reads straight. **Checked:** frames 60 apart differ only along leaf and grass edges. At `test2`'s pond the surface ripples, and switching the caustics off every other frame (a temporary hack, removed) changes only the pond bed, in bands. No validation errors; frame time stays at the 13.3-13.6 ms vsync. The GL build compiles. **Still open:** the comparison half needs a GL frame, which this Mac cannot produce (open question 1).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    | Game-specific |

### After parity

| #   | Milestone     | Notes                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| --- | ------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 19  | Delete OpenGL | Decided: the project becomes WebGPU only (wgpu-native: Direct3D 12 or Vulkan on Windows, Vulkan on Linux, Metal on macOS; the CMake fetch has prebuilt binaries for all three). The last commit that builds the OpenGL renderer is tagged `opengl-final` (`cmake -DRENDERER_WEBGPU=OFF` there), for comparisons on a machine whose GL draws, and for the GLSL that each WebGPU pass was ported from. In steps, each leaving the game buildable and drawing as before: **19a** the build is WebGPU only (no `RENDERER_WEBGPU` option or guards; the vendored GLFW 3.3, gl2d and the OpenGL tools go). **19b** GL leaves the smaller files, and what they took from GL names gets real identifiers: meshes keyed by GL vertex array names, block texture slots by fake bindless handles. **19c** `renderer.cpp`'s GL passes go, keeping what computes the frame's settings. **19d** the null GL scaffold (`nullGL.`_, `nullGLStubs.inl`, `tools/genNullGL.py`), glad, ImGui's OpenGL backend and the GLSL shaders are deleted. **19e** Windows and Linux: CMake and code kept portable, tested later on real machines (expect MSVC and gcc fixes, and naga's HLSL and SPIR-V output to differ from its Metal). **19a done:** the `RENDERER_WEBGPU` option and define are gone, and its guards resolved to the WebGPU side by `unifdef -DRENDERER_WEBGPU=1` (it cannot parse C++14 digit separators, so `gamePlayLogic.cpp`'s two guards were removed by hand). Deleted: `noiseTool/`, `PBRTool/`, `thirdparty/gl2d`, `thirdparty/glfw-3.3.7` and `glfw-3.3.2`. GLFW 3.4, wgpu-native and glfw3webgpu are always fetched. Checked: the title menu matches the earlier capture pixel for pixel, the world draws, and the shader reload works, with no validation errors. The world couldn't be diffed pixel for pixel: the spawn varied from run to run. The server corrected the spawn height only on a tick that found the spawn chunk loaded, and chunks load after a player joins, so it was a race. Fixed after 19a: `loadSpawnChunkAndPlaceSpawn` (`server.cpp`) runs at server startup, before connections are handled. It generates the spawn chunk and the chunks two each way, so neighbouring trees have landed, then runs the same ground-finding, now `correctSpawnHeight`. Four runs of `test` all spawn at (0, 67, 0) with the same view; the camera's starting pitch can still follow the real mouse. **19b done:** GL calls are gone from `blocksLoader.cpp`, `model.cpp`, `chunk.cpp`, `gameLayer.cpp`, `gamePlayLogic.cpp`, `createConnection.cpp`, `renderSettings.cpp`, `UiEngine.cpp` and `glfwMain.cpp` (which now defines `GLFW_INCLUDE_NONE`: the window is a WebGPU surface and needs no GL header). New identifiers: a block or item texture slot (`gpuIds`, `gpuIdsItems`, a model's or skin's texture) is the wgpu2d texture id itself, 0 for none, in place of a bindless handle; a model's or item's mesh comes from `wgpuWorld::newMeshId()`, still in a field named `vao` until 19c. Textures are now freed (`wgpu2d::cleanupTextureId`) where GL deleted them: `clearAllTextures`, `clearAllModels`. The profiler is CPU only (the GL timer queries and `initGPUProfiler` went), and `errorReporting.cpp` (GL debug output only) is deleted. Left for 19c, as renderer machinery: chunks' `vao`, `transparentVao` and `lightsBuffer` (always 0, named only by `renderer.cpp`'s GL passes), `programData.GPUProfiler`, `skyBoxRenderer`, `shader.cpp`, `bigGpuBuffer` and `sunShadow`. Checked: the title menu matches pixel for pixel; `test` draws as before 19b (the same 88 chunks and 193071 opaque faces, with pixels differing only on swaying leaves and grass); `test2` draws its items and models; the shader reload runs the same sequence as milestone 20; no validation errors. One `test` run looked lower, with 52 chunks: the starting pitch followed the real mouse, and the two runs after it matched. A texture-pack reload (`clearAllTexturePacks`, forced once mid-game by a temporary edit) frees and reloads them, and the blocks, the hand and the hotbar draw the same afterwards. **19c done:** `renderer.cpp` (7056 lines to 2846) keeps what a frame computes on the CPU and hands to wgpuWorld: the time-of-day lighting, the frustum culling and chunk sort, the dropped block cubes, the `Lighting` values, the water timer, the entities' bones and instances, the crack decal's faces, the exposure update from the WebGPU reading, the lens flare (wgpu2d), the block geometry tables and the inventory icons. Gone with GL's passes: the shader structs and their uniforms, `FBO`, `QueryObject`, `renderShadow` and its unused frustum helpers (wgpuWorld's cascades come from `sunCascadeMatrix`), the bloom mip setup, the GL light-buffer copy, and `PointDebugRenderer` (GL points only). `renderer.h` keeps `Renderer` (its `ShadingSettings`, which the menus edit, moved up from the default shader: `renderer.shadingSettings`), `AdaptiveExposure` and `GyzmosRenderer` (lines only). Deleted: `shader.`_, `sunShadow.*` (wgpuWorld has its own cascades), `bigGpuBuffer.*` (switched off; `ChunkSystem::gpuBuffer` and the `BigGpuBuffer *` parameters went with it), chunks' `vao`, `transparentVao` and `lightsBuffer`, `ProgramData::GPUProfiler` and `sunRenderer`. `skyBoxRenderer.*` keeps only the sky colors (wgpuWorld re-bakes its skies when they change, so the "Refresh" button went), the sun and moon textures and `calculateSunPosition`. Models' and items' `vao` is now `mesh`. The debug panels lost the GL texture previews (GL names mean nothing to ImGui's WebGPU backend; the G-buffer views stay), and the metallic, roughness, "Sort chunks" and "Render Transparent" controls, which only GL's passes read. One behavior the GL code carried by accident: the icon pass returned early until the GL icon shader existed, which skipped the first call (made while the texture packs load, before `create`). A `created` flag keeps that order; without it the world started up early and `create`'s shader reload ran for real, shifting the reload test by one. Checked: the title menu matches pixel for pixel; `test` draws as before 19b (88 chunks, 193071 opaque faces, at most 0.04% of pixels off by more than 32, on swaying leaves and grass; a first run that started with the mouse elsewhere matched 19b's run with the same view); `test2` matches 19b; the shader reload runs milestone 20's sequence and its frames match 19b's; a forced texture-pack reload redraws all 208 icons and the frame after matches 19b's; no validation errors. **19d done:** nothing calls OpenGL, so its scaffolding is deleted: `nullGL.cpp`, `nullGLStubs.inl`, `nullGL.h` and `tools/genNullGL.py`; `thirdparty/glad` (and its links from the game, glui and the gl2d shim, and the includes in the shim and `shared/blocks.h`); ImGui's OpenGL backend (`imgui_impl_opengl3.`\*; ImGui draws through `wgpuImgui`, with `imgui_impl_glfw` for input); the 43 GLSL files under `resources/shaders/` (the WGSL under `webgpu/` is all that is loaded; the GLSL each pass was ported from is at the `opengl-final` tag); and `ShadingSettings::formatIntoGLSLcode`. `GLFW_INCLUDE_NONE` is now a compile definition of the game target, so no file gets the system GL header through GLFW (on Linux that header need not even be installed); the per-file defines went. Left on purpose: `thirdparty/imgui-docking/imgui/examples/` (vendored, never built, many backends' samples), comments that name the GL behavior a WebGPU pass matches, and the learning outlines' history (each section is tied to its commit). Checked: it builds with no glad on the include path; the title menu matches pixel for pixel; `test` draws 88 chunks and 193071 opaque faces as before (three earlier runs looked toward the horizon because the real mouse was moving; the two after matched); `test2` matches 19b; the shader reload runs milestone 20's sequence with its frames matching 19b's; a forced texture-pack reload redraws the icons, with differences only on swaying leaves and grass. |
| 20  | Hot reload    | Done. `wgpuWorld::reloadShaders`, called from `Renderer::reloadShaders`: GL's `R` key, or a shading setting GL recompiles for (that check also fires once on entering a world). WGSL is baked into pipelines, so a reload rebuilds the pipelines and their layouts and nothing else. The five create functions that mixed the two are split: `create*Resources` (bind group layouts, buffers, samplers, the sky cubes and the bake's group) runs once at startup, and `createPipelineSet` (the eight pipeline functions) runs at startup and on each reload. Bind groups, the arena and the targets are untouched. All or nothing: `forEachReloadable` lists the 42 pipelines and 17 layouts. A reload moves them aside, builds a new set, and keeps the new one only if every pipeline was made; otherwise it releases what it made and puts the old set back. A WGSL error prints with its line (naga's message) and the game keeps drawing. The skies re-bake after a reload, as GL's reload redoes its sky textures. The block icons' and block textures' pipelines run once at load and are not reloaded. A reload takes about 20 ms. Checked by script, editing `post.wgsl` between `R` presses: a red tint appears on reload, a syntax error is reported and the tint stays, and restoring the file brings the normal image back. No other validation errors; the GL build compiles.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |

### Lighting: ideas from Disney's principled BRDF

Ideas; L0 is done. Drafted 2026-11-16 from `~/game-dev/Disney-PBR`
(Acerola's Unity demo: Lambert, Blinn-Phong and Disney's 2012 BRDF with a
sky sample for indirect light) and a read of
[`lighting.wgsl`](../resources/shaders/webgpu/lighting.wgsl). The aim is to
learn the model by building it in WGSL, and to keep only the lobes this game
has a surface for.

**What the game has today.** One function lights everything,
`computePointLightSource`: GGX, Smith and Schlick for the highlight and
`diffuseOrenNayar2` for the rest. The sun, every light block, the entities
(`lightEntity`) and the lying snow (`fs_snow`) all go through it, so a change
there reaches all of them. The ambient light is `albedo * ambient`: the baked
light levels and nothing else. Only the sun and the light blocks make a
highlight; a surface never reflects the sky, except puddles and water, and
faces smoother than 0.45 through SSR.

**What the reference is.** Take the math from Burley's 2012 course notes and
Disney's own `disney.brdf` (both linked in the demo's README), and use the
demo as a readable companion, not as text to port. It has no license file,
and it differs from the reference in places: the clearcoat's `SmithGGX` is
called with its arguments in the wrong order, `AcerolaBRDF.shader`'s sheen
uses the view angle and the specular colour, and its indirect light samples
the skybox along the normal, not the reflected ray.

**A finding in the current diffuse.** `diffuseOrenNayar2` is not Oren-Nayar
as Fujii published it, and GL's was the same (`fDiffuseOrenNayar2` at
`opengl-final`), so it is not a porting slip. Fujii has
`s = L·V - (N·L)(N·V)` and `B = σ·A`; this has `L·N` in place of `L·V` and
`PI` in place of `σ`. The result does not depend on the angle between the
light and the eye at all. It brightens a face the more it is seen edge-on: at
roughness 0.9, a block's top under an overhead sun is 0.79 of Lambert looking
straight down and 3.3 times Lambert looking along it, and summed over every
view direction it sends back 1.6 times the sunlight that arrives (1.8 at
roughness 0.5; L0's `tools/brdfEnergy` prints the table). Distant sunlit ground is bright
because of this. The game's sun strength and exposure were tuned
on top of it.

| #   | Milestone                                                                                  | Depends on | Type          |
| --- | ------------------------------------------------------------------------------------------ | ---------- | ------------- |
| L0  | Lobe views and an energy check (done)                                                      |            | Learning      |
| L1  | Burley diffuse                                                                             | L0         | Learning      |
| L2  | The sky in the ambient light                                                               | L0         | Learning      |
| L3  | A water film on wet ground (clearcoat)                                                     | L2         | Mixed         |
| L4  | A material table per texture                                                               |            | Game-specific |
| L5  | Sheen                                                                                      | L1, L4     | Mixed         |
| L6  | Snow's soft diffuse, and light through leaves                                              | L1         | Mixed         |
| L7  | **Left for later, needs work:** the sun's direction on the grass, and the ambient's weight | L0         | Look, fix     |

#### L0. Lobe views and an energy check

**Disney:** the notes are built on looking at one lobe at a time; the demo
returns `BRDFResults` (diffuse, specular, clearcoat) and has a slider per
parameter (`Material Wizard.cs`).

**Here:** `computePointLightSource` returns its lobes separately; a setting
in the client control panel (and an environment variable, as
`WGPU_GBUFFER_VIEW`) shows one alone: diffuse, specular, ambient, later
coat and sheen. Panel sliders override roughness and metallic on every face
(19c removed GL's, which nothing read). A small standalone program integrates
each diffuse model over the hemisphere and prints the share of light sent
back, for a table of roughness and light angles: the check that found the
1.6 above would be one run.

**Done (2026-11-16).** `lighting.wgsl`'s `computePointLightSource`,
`pointLights` and `sunLight` return a `Lobes` (diffuse, specular), and
`lightShown` gives their sum with the ambient or one part alone. The block
faces, the entities and the lying snow (whose crystals' glints count as
specular) all go through it. The world uniforms gained `lightDebug` (1760
bytes).

- **Views:** "Light shown" in the panel's "Light Stuff", or
  `OURCRAFT_LIGHT_VIEW=1|2|3` (diffuse, specular, ambient). A part is shown
  as it left the surface: no fog, no reflections, no emissive bloom, water
  opaque, and the exposure held where the whole frame had it, so the part is
  as bright on the screen as it is in that frame.
- **Diffuse model:** "Diffuse model", or `OURCRAFT_DIFFUSE=1`, swaps in
  Lambert. L1 adds Burley to the same switch.
- **Overrides:** "roughness for all" and "metallic for all", or
  `OURCRAFT_ROUGHNESS` and `OURCRAFT_METALLIC` (0..1), replace the material
  map's values on block faces and the entities' constants. Water, the wet
  ground and the snow still set their own afterwards.
- **Energy check:** `tools/brdfEnergy`
  (`cmake --build build --target brdfEnergy && build/brdfEnergy`, a few
  seconds). The BRDF's functions copied line for line into C++, summed over
  the hemisphere for eight roughnesses and six light heights. A new model is
  one function and one line in `diffuseModels`.

What the check prints, beyond the finding above:

- The game's diffuse sends back 1.6 to 2.0 times what arrives under a high
  light, most for smooth surfaces, and drops to about 1 for a light 5
  degrees up. Fujii's formula stays between 0.78 and 1.
- It is not the same with the light and the eye swapped (0.91 one way,
  0.27 the other, for one pair of directions), which a real surface is.
  Lambert, Fujii's and the specular lobe are.
- `distributionGGX`'s floor under its denominator (`max(denom, 0.0000001)`)
  cuts off the highlight's peak below a roughness of about 0.11. The
  material map's smoothest (0.09) keeps 60% of its highlight and a puddle
  (0.07) 25%; still water (0.11) keeps 97%. With the floor lowered the same
  sum gives 1.
- The specular lobe keeps 99% at roughness 0.3 and 41% at 0.9: light lost
  between a rough surface's bumps, which this model never returns.

**Checked** in a copy of `test2` (dry land at 179,80,-26 and the pond,
clear, day time 0.2). With the view off the frame matches the commit before
to within what two runs of the same build differ by (1.5% of pixels by more
than 2 levels against 1.4%, on the swaying grass). The diffuse and ambient
views show the ground lit and unlit by the sun as expected. The specular
view of the same ground is black: at the block textures' roughness the
highlight adds nothing visible, so L2 and L3 are what will make it show.
With roughness 0.25 for all, texel-sized glints appear on the ground; at the
sea shore at sunrise the view shows the sun's path on the water alone; on
lying snow it shows only the crystals. Lambert in place of the game's
diffuse changes 61% of that frame's pixels by more than 8 levels, darker.
Metallic 1 leaves the ground lit by the ambient alone, plus glints. No
validation errors. Not checked: the panel's controls themselves (scripted
runs cannot reach ImGui; the environment variables set the same fields).

#### L1. Burley diffuse

**Disney:** `Fd90 = 0.5 + 2·roughness·(L·H)²`, and the diffuse is Lambert
times `mix(1, Fd90, (1-N·L)^5) · mix(1, Fd90, (1-N·V)^5)`. Rough surfaces
brighten when the light and the eye are both low and on the same side; smooth
ones darken at their edges. It can also send back more than arrives (1.03
under an overhead sun at roughness 0.9, 1.3 under one 5 degrees up);
Frostbite's version (Lagarde and de Rousiers, 2014) rescales it and stays
under 0.9.

**Here:** replaces `diffuseOrenNayar2`, behind a setting so the two can be
switched per frame. This changes the look more than any other item: for the
overhead-sun case above, Burley gives 1.0 of Lambert looking down and about
1.2-1.4 looking along the ground, against 0.79 and 3.3 now. In the sun's
diffuse light, near ground gets a quarter brighter and far ground less than
half as bright, so one multiplier cannot match the old frames. Decide by eye whether the bright
distance is wanted. If it is, keep it as a bounded, named term rather than
as the formula's accident.

**Done when:** L0's energy check agrees with those numbers, and noon and low-sun frames of `test` and `test2` are compared side
by side with `sunLight`'s 1.9 retuned.

#### L2. The sky in the ambient light

**Disney-PBR:** its fourth example adds the skybox, blurred by roughness, to
the BRDF. The standard form is the split sum: the sky blurred for the
roughness, looked up along the reflected ray, times a Fresnel term that
depends on roughness and view angle. GL had this and switched it off
(`physicallyAccurateReflections`), and the port never made the prefiltered
skies or the BRDF LUT.

**Here:** the largest gap in the lighting, and what L3 depends on. This
game's skies depend only on how high a direction points (milestone 14), so
the prefiltered sky is a small 2D table, height by roughness, rebuilt when
the time of day or the weather changes: one read, no cube mips. The Fresnel
term can be Karis's analytic fit, with no LUT. The result is scaled by how
much sky reaches the face (`skyUnchanged`, so caves get none) and by the AO.
The diffuse ambient stays the baked levels. SSR, where it finds something,
replaces the sky read as it does for puddles today (`reflectPuddle`'s
`skyToward`, which reads the screen's sky copy and clamps at its edges, can
then use the table).

**Done when:** a gold block, ice and a puddle show the sky's colour at a
shallow angle under an overcast sky, with no sun; a cave shows none.

#### L3. A water film on wet ground (clearcoat)

**Disney:** a second highlight over the base: GTR1 (a longer tail than GGX),
a fixed reflectance of 0.04 and a fixed geometry term. Two parameters, how
much and how glossy.

**Here:** rain now halves the ground's roughness (`shade`: floor 0.46, kept
just above SSR's 0.45), which makes damp stone look like a smoother stone. A
film of water over a rough stone is the two-lobe case the clearcoat exists
for: the base keeps its roughness and its darkened albedo (that part is
right), and the film adds a tight highlight.

- Reflectance 0.02, water's, not Disney's 0.04. The base is scaled by what
  the film lets through, `1 - Fcoat` (Disney omits this; glTF's clearcoat
  and Filament do it).
- The film's normal: the mapped normal when damp, going to the face's own as
  it gets wetter, as a puddle already "lies flat over the block's bumps".
- Damp ground and puddles become one thing: `wet.amount` is how much coat,
  `wet.puddle` takes its gloss to water's. `reflectPuddle` becomes the
  coat's reflection.
- It needs L2. Rain sets the sun to 0.25 and a storm to 0.1
  (`weather.cpp`), so the film's sun highlight is nearly absent while it
  rains; what a wet street shows then is the sky at a shallow angle. The
  sun's glint shows after the rain, while the ground dries.
- The same coat fits the sand and stone in the band along a shore, and ice.

**Done when:** under rain, damp ground reflects the sky looking along it and
not looking down; after rain with the sun out, a sharp glint sits on stone
that still looks rough in the diffuse view.

#### L4. A material table per texture

**Disney:** eleven parameters per material. Here the material map gives
three per texel (roughness, metallic, emission), and every dielectric has a
reflectance of 0.04.

**Here:** a storage buffer beside `textureLayers`, one record per texture
layer: sheen, subsurface, light through, coat, reflectance. Filled from a
text file in `resources` that names blocks; everything defaults to 0 and
0.04. Without it the new lobes can only go on what the shader recognises by
the weather (wet, snowed on), which is why L3 comes first. Reflectance alone
is worth having: water 0.02, ice 0.018, glass 0.04, gems up to 0.17.
Entities get one record per kind in place of `lightEntity`'s constants.

**Done when:** editing the file and reloading changes one block's look.

#### L5. Sheen

**Disney:** `(1 - L·H)^5 · sheen`, tinted toward the base colour, added to
the diffuse. Made for cloth: light scattered back from fibres at the edge.

**Here:** its home is the cloth blocks (`clothBlock`, the wool colours, their
stairs, slabs and walls) and `mossyCobblestone`. On snow it is a trial:
snow's albedo is already near white, and the term is small unless both the
sun and the eye are low, which is a low sun over a snowfield. Judge it in
L0's sheen view before keeping it.

**Done when:** a cloth block's edges lighten against the light and a stone
block's do not.

#### L6. Snow's soft diffuse, and light through leaves

**Disney:** `subsurface` blends the diffuse toward a flatter shape (after
Hanrahan and Krueger). It is not light passing through anything; it only
softens the falloff toward the shadow side. Disney's 2015 extension adds
light through thin surfaces; the demo does not have it.

**Here:** two separate things.

- Snow (the weather's cover in `shade`, `fs_snow`, `snow_block`): a little
  of the flattening, 0.3 or so. More would wash out the tracks, which read by
  their walls' shading. Scale it by `1 - pressed` in `fs_snow`: packed snow
  scatters less, and the tracks keep their contrast.
- Leaves, grass blades and plant sprites: light coming through, which is the
  larger effect. Looking toward the sun, a term of the albedo (shifted
  toward yellow-green) times the sun and its shadow times a power of
  `dot(V, -L)`, the same shape as the water's `through` glow in
  `waterColour`. Grass is lit by an up normal, so the term must come from
  the view, not from the normal.

**Done when:** a canopy seen from below toward a low sun glows and the same
canopy seen with the sun behind the camera does not; footprints in snow are
as easy to see as before.

#### L7. The sun's direction on the grass, and the ambient's weight

> **Left for later: this needs to be worked on.** Found 2026-11-22 after
> the meadow's M3, when the user asked whether the light's direction is
> used at all: the grass looks lit the same from every side. Not started,
> on purpose; the meadow's look milestones come first. Nothing below is
> built.

The sun's direction is used, but for the grass it mostly cancels out.
Three causes, from reading the code (not yet measured):

- **A blade takes the sun on whichever side faces it.** `sunFacing`
  (`chunkFaces.wgsl`) flips a curved blade's normal to the sun's side, then
  tilts it halfway to straight up, so its sunlight depends only on how
  edge-on it stands to the sun, never on whether the eye sees its lit face
  or its shaded one. G3 chose this: with one-sided normals a hard line ran
  across the screen, half the field lit and half not, and it moved with the
  player. The plant sprites, the card bush and the far cards are lit by
  straight up, which knows only how high the sun is.
- **The blades are turned toward the camera** (30-40%), so facing the sun
  and facing away a blade's face lies about along the sunlight both times.
  With the flip, the two views get nearly the same diffuse. M3's glow adds
  light toward the sun; nothing takes light away on the other side.
- **The ambient outweighs the sun.** At full sky light the sun's direct
  term is cut to 0.7 (and to 0.6-1.0 more when the sun is low), and
  `albedo * ambient`, which hardly depends on direction, comes out about
  twice the direct light on a grass blade. That flattens blocks too, a
  little; it is a balance for the whole world, not the grass alone.

**What to do, in two parts:**

1. **The grass's sides** (a grass change; it could also be done as a

   meadow milestone). Drop the flip and light each blade by its real side,
   with a soft wrap rather than a cut: the face seen on the sun's side
   takes the diffuse, the face seen from the far side only what M3 lets
   through. On rounded, curved blades the old hard line should become a
   gradient across the view: brighter looking away from the sun, darker
   with glowing tips looking toward it, as a real field looks. M3 now gives
   the backlit side its look, which G3 didn't have when it chose the flip.

2. **The ambient's weight** (the whole world). The sun against the baked

   ambient, after L1 (the diffuse) and L2 (the sky in the ambient), which
   change the same balance. Only if blocks, not only the grass, look too
   flat.

**First:** confirm the causes with L0's light views (the sun's light alone
on the grass, facing the sun and facing away), one short screenshot run.

**Done when:** the test2 meadow facing the sun and facing away, with the
same sun, read differently (the one dark with glowing tips, the other
brightly lit), with no hard line across the field at any yaw; blocks keep
their look unless part 2 is taken on.

#### Smaller, with L1 or later

- Smith's geometry term: the height-correlated form (the demo's `SmithGGX`)
  or Disney's remap `((1 + roughness) / 2)²` for direct lights, which tames
  the highlight on rough blocks at shallow angles.
- `distributionGGX`'s floor (L0's check): lower it, or raise the smoothest
  roughness to 0.11, so that smooth surfaces and puddles keep their whole
  highlight. A look change: the sun's glint on a puddle would be four times
  as bright.
- Cost: the lobes run once for the sun and once per light block in range
  (9-41 a frame in `test`). Skip a lobe whose amount is 0, and measure with
  the present mode set to Immediate, since the frame time is vsync-capped.

#### Not taking

- **Anisotropy.** It needs a grain direction per block, and nothing here is
  brushed metal. (`normalToRotation` would supply the tangent if a use
  appears: log ends, say.)
- **Specular tint and sheen tint** as parameters: constants in L5 are enough.
- **The tone mappers.** The demo has nine; `post.wgsl` has five, including
  the same ACES fit.
- **Its Blinn-Phong and Lambert shaders**, except Lambert as a comparison
  view in L0.

### Shells: ideas from Acerola's shell texturing

Ideas; nothing is built. Drafted 2026-11-16 from `~/game-dev/Shell-Texturing`
(Acerola's Unity demo, MIT: a furry ball) and a read of the grass blades
(`vs_blade` in
[`chunkFaces.wgsl`](../resources/shaders/webgpu/chunkFaces.wgsl)), the lying
snow ([`snow.wgsl`](../resources/shaders/webgpu/snow.wgsl)) and the creatures
(`vs_model` in [`entities.wgsl`](../resources/shaders/webgpu/entities.wgsl)).
The aim is to learn the technique by building it in WGSL, and to keep it only
where this game has a surface it suits.

**What the demo is.** Two files, `Shell.shader` and `SimpleShell.cs`.

- The mesh is drawn once per shell, each copy pushed out along the normal by
  `length * (i / count)^distanceAttenuation`.
- The fragment stage multiplies the uv by a density and takes the whole part
  as a strand's number. A hash of the number is the strand's height. A pixel
  is discarded when it is farther from the strand's middle than
  `thickness * (height - h)`, where `h` is the shell's own height, 0..1: each
  strand is a cone. Shell 0 is never cut, so the mesh has no holes.
- Light is half Lambert, squared, times `h^attenuation + bias`: dark at the
  roots, standing in for the light the strands block.
- A direction from the CPU moves each shell sideways by `h^curvature`: roots
  fixed, tips moved. The script lets it lag behind the ball's movement and
  fall under gravity at rest.

Three things to do differently, none of them a port's concern: it makes a
GameObject and a draw per shell and sets thirteen uniforms on each every
frame; its seed (`x + 100 * y`) repeats along diagonals once the density
passes 100; and it has no fins, so a shell seen edge on is a stack of lines.

**What WebGPU changes.** These are the parts worth learning here.

- One draw, not one per shell. The shell's number comes from the vertex or
  instance index, as a blade's number does in `vs_blade` (one instance per
  cell, the vertex index says which blade). For ground: one instance per
  top, `6 * shells` vertices, shell `vertexIndex / 6`. For a creature:
  `instances * shells` instances of its mesh, shell `instance % shells`.
- The parameters live in the world uniforms, set once.
- The cost is fill, not triangles: every pixel of a shelled surface runs the
  fragment stage once per layer, and a fragment that may discard is the kind
  Apple's GPUs remove hidden surfaces for least well. The blades already
  have the answer: their own depth prepass with a fragment stage that only
  discards (`fs_bladeDepth`), then the lit pass where the depth is Equal. A
  shell layer's prepass fragment is one hash and one compare, and the
  lighting runs once per pixel. The layers are listed top first.
- The hash is integer math (`bladeHash` is already that), and a texture read
  after a discard needs `textureSampleLevel`, as elsewhere in this file.

**A finding: shells need more layers the farther away they are.** The other
suggestion on the table was real blades near, shells in the middle band,
sprites at the edge. The gap it names is real: a bare grass top has a clump
on 12% to 70% of blocks (`bladeHash`'s `clump.z` against the patch noise) and
the flat texture everywhere else. But that is as true at the player's feet
as in the middle band, and distance works against shells. A ray that drops
one layer's spacing while crossing less than one strand's width cannot slip
between two layers of a strand; past that it can. So the layers needed are
about `height * distance / (strand width * eye height)`. For strands a texel
wide (1/16 of a block), turf 2 texels high and the eye 1.5 blocks up, that
is `1.33 * distance`: 4 layers at 3 blocks, 11 at 8, 18 at 13.6 (where the
blades start to give way to the sprites), 29 at 22 (the blades' reach).

S0 measured it (its tables are below). The direction is right and there is
no sharp line; what too few layers look like depends on the field:

- Strands standing apart come apart into separate discs, and the ground
  shows between them.
- A dense lawn shows no lines at 1080p at any distance. It gets darker with
  distance, because the view reaches down between the layers to the darker
  ones near the roots: at 10 to 14 blocks, 8 layers are 15% darker than 64
  and 16 layers 6%.

So 16 layers are enough for dense turf 2 texels high out to the blades'
whole reach, and the count is not what limits how far the shells go. Two
other things do. Each layer costs fill over every lawn pixel (S0's cost
table). And at 1080p, 13 blocks away, a strand is under 4 pixels wide and
the turf 7 high: there is little left to see. So the shells are still not a
band between the blades and the sprites. They are a layer under the blades
from the feet outward, where they are seen from above and show the most,
fading out by sinking to nothing where the blades give way to the sprites.
Sinking is the fade: layer 0 is the block's own top.

**What fits this game's look.** Strands at the texture's own grain: 16 to a
block, square, each a texel of the top's picture standing up to its own
hashed height, darker toward the root in whole steps. The blades already
take a texel of the sprite each, and the dithers and the PSX snap are at the
same grain. The demo's round cones are for S0 only.

| #   | Milestone                                                     | Depends on   | Type          |
| --- | ------------------------------------------------------------- | ------------ | ------------- |
| S0  | The demo in WGSL, on the grass tops, with a layer view (done) |              | Learning      |
| S1  | Turf: the game's own version                                  | S0           | Mixed         |
| S2  | Moss, cloth and hay: shells off any face                      | S1, L4 helps | Mixed         |
| S3  | A coat for the cat: fur on creatures                          | S0           | Mixed         |
| S4  | Trampled grass                                                | S1           | Game-specific |

#### S0. The demo in WGSL, with a layer view

**Demo:** all of it, as written: extrusion, the cone test, the root shading,
the displacement.

**Here:** a new pipeline pair beside the blades' (prepass and Equal), drawn
over the grass tops near the camera from a cell list made as
`findGrassCells` makes the blades' (flag bit 3 already marks those tops). The
demo's parameters are panel sliders and environment variables: count, length,
density, thickness, the height range, the two exponents, the bias. The
displacement is a fixed direction for now.

- **Layer view:** each pixel coloured by the layer it came from. This shows
  the lines at shallow angles, and is the check on the finding above: walk
  back from a lawn at 8, 16 and 32 layers and note where the lines appear.
- **Cost:** the frame time with the present mode Immediate (the log line is
  vsync-capped), looking down at a lawn that fills the screen, at each count,
  with and without the prepass. That table decides S1's layer count.

**Done when:** a patch of lawn looks like the demo's ball unrolled, the layer
view matches the formula or corrects it, and the cost table is in this file.

**Done (2026-11-16).** `chunkFaces.wgsl`'s "Shells" section: `vs_shell`,
`fs_shell` and `fs_shellDepth`, with the demo's reasoning in its comments.
Three pipelines (`shellPipeline`, `shellEqualPipeline`,
`shellPrepassPipeline`) on the blades' layout and the blades' cell buffer:
one draw, an instance a cell, `6 * (layers - 1)` vertices each, the top layer
first. Nothing new is uploaded. The world uniforms gained five vectors (1840
bytes), filled from `ShellSettings` (`shellSettings.h`). Off unless turned
on, and only with the Grass setting's BLADES, whose cells they stand on.

- **Controls:** "Shells" in the panel, beside the grass sliders, with the
  demo's twelve parameters and a reach. For scripted runs
  `OURCRAFT_SHELLS=<layers>`, `OURCRAFT_SHELL_VIEW=1` and
  `OURCRAFT_SHELL_SET="length=0.25,density=32"` (`ShellSettings`'s names).
  Two more were added for the checks: `OURCRAFT_GRASS_DENSITY=0` leaves the
  lawn bare but for the shells, and `OURCRAFT_PREPASS=0|1` sets the depth
  prepass.
- **Layer view:** each pixel in its layer's colour, four colours taking
  turns, the block's own top black, a white ring every 4 blocks from the
  camera.
- **Not as the demo:** layer 0 is not drawn; it is the block's own top,
  which `shade` gives layer 0's colour. A strand's number is its place in
  the world, hashed, in place of `x + 100 * y`. The light is the game's
  (`shade`), since half Lambert on a flat top is one number for the whole
  lawn; only the roots' darkening is kept. The push is a fixed direction,
  downwind. The demo's hash has a constant longer than 32 bits; what fits
  is used.
- **Values:** the demo's own scene (256 layers, density 366, thickness
  3.53) is set for a ball. On a block's top, 32 layers, 32 strands across,
  thickness 3.5 and length 0.25 give a plush lawn; the defaults here (16,
  16, 2, 0.15) give something closer to scales.

**The layer check.** Standing on a flat lawn in a copy of `test2`
(179,80,-26, looking west, pitch -10, 1920 by 1048), blades off, strands a
texel wide and 2 texels high, shells out to 22 blocks.

Strands standing apart (a quarter of the cells have one), in the layer view:
the share of pixels where the black top shows, by distance. With enough
layers it falls away with distance as the strands hide the ground behind
them. With 8 it stops falling at about 5 blocks, near the 6 the estimate
gives; with 16 it falls slowly; the difference grows steadily and there is
no distance where it starts. Part of it is there from the first block: a
strand only reaches the last layer under its height, so fewer layers make
shorter strands.

| Blocks away | 8 layers | 16   | 32   | 64   |
| ----------- | -------- | ---- | ---- | ---- |
| 3-4         | 0.56     | 0.48 | 0.44 | 0.43 |
| 5-6         | 0.43     | 0.31 | 0.27 | 0.25 |
| 7-8         | 0.45     | 0.26 | 0.19 | 0.17 |
| 10-12       | 0.46     | 0.21 | 0.13 | 0.11 |
| 12-14       | 0.44     | 0.17 | 0.09 | 0.06 |
| 17-21       | 0.22     | 0.08 | 0.02 | 0.01 |

A dense lawn (every cell a strand), lit: the mean green level, and in
brackets the share of pixels more than 24 levels from the 64-layer frame.
Side by side the three frames look alike past 8 blocks; the 8-layer one
shows its steps on the nearest strands.

| Blocks away | 8 layers  | 16        | 64  |
| ----------- | --------- | --------- | --- |
| 3-4         | 127 (8%)  | 133 (2%)  | 138 |
| 6-8         | 140 (28%) | 152 (6%)  | 158 |
| 10-12       | 141 (46%) | 156 (16%) | 165 |
| 12-14       | 143 (51%) | 157 (20%) | 168 |
| 17-21       | 177 (17%) | 180 (8%)  | 183 |

**The cost.** Looking down (pitch -60) at that lawn filling the screen, 1920
by 1048, the same dense strands, shells out to 13 blocks, an M6, the present
mode Immediate for the runs. Under about 100 layers the frame time cannot
show them: without shells it reads 8 to 12 ms from one run to the next. So
the cost is the slope where the GPU is the limit. Two or three runs each,
within 0.7 ms of each other (128 with the prepass was run once, and is
still inside that 8 to 12):

| Layers | Prepass on, ms | Prepass off, ms |
| ------ | -------------- | --------------- |
| 128    | 11.2           | 17.9            |
| 256    | 12.6           | 25.1            |
| 512    | 18.2           | 37.7            |
| 1024   | 28.7           |                 |

That is 0.021 ms a layer with the prepass and 0.05 without: the prepass
makes a layer 2.4 times cheaper. Carried down to the counts in question, an
estimate and not a measurement: 16 layers 0.3 ms (0.8 without the prepass),
32 layers 0.7 ms (1.6), 64 layers 1.3 ms (3.2). The panel's slider stops at
64; `OURCRAFT_SHELLS` takes up to 1024, for timing.

**Checked:** no validation errors in any run. With the blades off, the
frame with the prepass on and the frame with it off differ in 0.16% of
pixels by more than 8 levels, less than two runs of the same (0.27%). It
draws in the PSX look, at night (lit by the game's light, not glowing) and
under the snow weather, where the lying snow covers it. As expected of S0:
the lawn ends in a hard edge at the reach, and nothing is drawn along a
ledge's side. **Not checked:** the panel's controls (scripted runs cannot
reach ImGui; the environment variables set the same fields); the cost at 16
to 64 layers directly; the frame with shells off against the commit before
(by the code nothing is drawn and the top is not recoloured); walking, which
the plan named, was one standing view read by distance.

#### S1. Turf: the game's own version

**Here:** what S0 measured, made to sit under the blades.

- Strands are texels, coloured from the top's own picture; the tops under a
  tuft and under a clump get them too, and `bladeGroundShaded`'s dither
  stays as the shade of the taller grass.
- Height from the patches (`bladePatch`: taller where the blades are lush),
  sinking to nothing toward where the blades give way to the sprites.
- 16 layers (S0: 0.3 ms with the prepass, by its estimate). The roots'
  darkening is what made S0's lawn darker with distance; keep it mild, or
  ease it off with distance.
- Wind: the blades' own gust (`bladeNoise` rolling downwind, `u.grass.y`),
  moving a layer by `h^curvature`. It is worked out from each corner's world
  position, not from the cell, so the tops of neighbouring blocks stay joined.
- Fins: along a top's edge where the neighbour is lower or not grass, a strip
  as high as the turf with the edge row's strands, so a ledge seen from
  below or from the side has a ragged pixel edge and not a stack of lines.
  The demo has none.
- Lit through `shade` as the top is, taking the sun's shadow and casting
  none. Under the snow weather the strands whiten as the top does; where
  snow lies, the snow's mesh covers them by depth, and strands show through
  snow thinner than they are tall.
- With the Grass setting's BLADES, and a slider of its own.

**Done when:** looking down, no bare top texture shows on a lawn; walking,
nothing pops or crawls; the lawn is no darker in the middle distance than
near or far; a ledge's edge is ragged from below; the frame cost is written
here.

#### S2. Moss, cloth and hay: shells off any face

**Demo:** the gravity half of its displacement: at rest the direction is
straight down, so hair on the side of the ball hangs.

**Here:** `mossyCobblestone` and its stairs, slab and wall; `clothBlock` and
its shapes; `hayBalde`. Short: a texel long, 4 to 6 layers.

- A mask from the picture: on mossy cobblestone only the green texels grow
  strands, and the stone between them stays flat. The rule per texture
  (length, which texels) belongs in L4's material table; without L4, a
  switch on the block type.
- On side faces the tips hang down by the demo's term.
- The faces come from a list `Chunk::bake` makes, as the grass cells are
  found, within a short radius.
- Edges: shells pushed out of two faces of a cube leave a notch a strand
  long along the edge between them. At one texel it may read as a bevel.
  If not, push along the corner's averaged normal (the demo's ball has
  smooth normals, so it never meets this).
- L5's sheen and this are two answers to the same surface: decide on cloth
  with both in view.

**Done when:** a mossy cobblestone wall is soft on its green texels and hard
on its grey ones, from the front and looking along it.

#### S3. A coat for the cat: fur on creatures

**Demo:** this is the demo: a mesh, its shells, and hair that streams behind
it as it moves.

**Here:** the cat first (`ModelsManager::cat`); the pig, the goblin and the
zombie are bare-skinned. Any furred animal added later takes it for free.

- `vs_model` after skinning, pushed along the normal;
  `instances * shells` instances in one draw.
- The models are boxes with a normal per face, so shells split open along
  every edge of a box. `model.cpp` needs a second, averaged normal per
  vertex for the push; the lighting keeps the face's.
- Strands at the skin's texel grain. Where fur grows and how long (not the
  eyes, the nose, the paws) is a mask picture beside the skin.
- The direction: gravity, plus the creature's velocity lagging behind as
  the script's `displacementDirection` does, kept per creature on the CPU
  and sent in `Model`.
- A handful of creatures on screen, so the fill is small. Skip the shells
  beyond a distance where the coat is under a pixel.

**Done when:** the cat's outline is soft against the sky, its coat streams
back when it runs and settles when it stops, and its face is bare.

#### S4. Trampled grass

**Here:** the snow's tracks are a picture of the ground from above, 16
texels to a block, stamped under every body (`snowCover.cpp`'s `stamp`).
That is the strands' own grain. A second picture of the same kind for grass:
a strand under a footprint stands lower and leans the way the walker went,
and comes back over a minute or so, as snow fills a track again.

**Done when:** a path walked across a lawn shows, and has gone a few minutes
later.

#### Smaller, or trials

- **Leaves.** Three or four shells off a leaf block's faces, each keeping
  fewer of the picture's texels, for a bushier canopy edge. A trial after
  S2: leaf faces are many and are seen at every distance, and with so few
  layers the sparse case of S0's layer check applies (discs, with gaps).
- **Light through the tips.** L6's term for grass on the turf's top layers,
  looking toward the sun.
- **Clouds.** The weather's clouds are a grey laid over the sky
  (`sky.wgsl`), with no shape. A stack of noise layers at cloud height, each
  cut at a threshold that rises away from the middle layer, is the same
  technique and gives clouds a thickness seen from below. Toward the horizon
  it is seen edge on, so it needs its own look at S0's finding and the fog.
  Not examined further. The Volumes section's V5 is the other way to do
  this, and the likelier one.
- **One layer instead of a stack.** The turf could be drawn with no shells:
  march the view ray through the texel grid inside the top face, as parallax
  occlusion mapping does. No lines at shallow angles and one fragment per
  pixel, but nothing rises past the block's outline. Worth a switch in S1
  for the comparison, since both read the same strand heights.

#### Not taking

- **Shells as a band of their own** between the blades and the sprites.
  The finding above: the bare ground is at the feet too, and that is where
  shells show the most.
- **Snow as shells.** `snowCover` is a heightfield: a depth per column,
  pillow edges, tracks pressed in with a rim, melt. A stack of layers has no
  thickness to walk down into. Where the two meet is S1 (strands through
  thin snow) and S4 (the tracks' machinery).
- **Round cone strands** past S0, and **the demo's lighting**: everything
  here is lit by `computePointLightSource`.
- **A draw or an object per shell**, and counts past 16 or so.

### Grass: closing the gaps between the clumps

Started 2026-11-18 from bug snapshot `2026-11-18_15-57-05` (the
`debug-grass` world, a tuft on every block): the bright checkered grass top
showed between the near bush's clumps, and the regular grid of clumps left
straight lanes of ground. The focus for now is **green grass at noon**; the
list below waits until that looks right.

**What is in.** In
[`chunkFaces.wgsl`](../resources/shaders/webgpu/chunkFaces.wgsl):

- The ground under **green** grass takes the roots' colour
  (`grassRootColour`, a dark olive), keeping its own texels' light and dark
  against the picture's mean (`grassGroundTint`). Under a tuft at every
  distance; on a bare top while the short grass is drawn there. Only where
  the top's picture is green (`pictureGreen`, green over red and blue in the
  mean: the grass top 2.1, the snowy top 0.8, dirt 0.5); yellow grass and
  snow keep their own tops.
- The mean is true: the block texture array now has mips down to 1x1
  (`blockTextureLevels` 8 in `wgpuWorld.cpp`), read by `textureLoad`
  (`pictureMean`). The sampler still stops at level 4, so faces draw as
  before. (The first version read the middle texel of the 8x8 level, 1/64
  of the picture: 1.21 times the mean for the grass top, 0.30 for the snowy
  top.)
- The near bush's and far cards' feet fade to that same colour over the
  bottom `grassRootHeight` (0.32 blocks) (`grassRootFade`), only on the
  plain tuft's sprite (`grassSpriteGreen`, by slot: the snow tuft's picture
  is as green on average as the plain one, so its colour can't tell them
  apart).
- A tuft sits up to 0.1 off the block's middle and 1.0 to 1.25 times as
  wide, each its own way, by one hash: the near bush (`bushVertex`) and the
  far cards (`faceVertex`) alike, so rows aren't straight past the reach and
  a tuft doesn't jump at the hand-off. The short grass's jitter went from
  0.03 to 0.12 (±0.06).
- Not needed: bending the cards' normals up. `sunFacing` already lights
  both kinds of card by an up normal (both carry `plantSpriteFlag`).

Checked at noon in two views: the snapshot's, and `test2` at (179, 70, -26)
looking down, where the yellow grass top shows untinted between the cards.
A review of the first version found the tint on every grass top in every
world (dark green squares under `test2`'s yellow tufts), the false mean and
the far cards' straight rows; all three are fixed above.

**Later:**

- **Distance.** Look at a tuft field from far: the far cards on the tinted
  ground and the hand-off from the near bush. The light band toward the
  horizon in the snapshot's view is the far cards, not ground (the ground
  under them is tinted): the sprite's colour against the card atlas's. It
  is the hardest line in that view now. The near bush keeps a 0.075 shift
  (`clumpModelCentre`) the far cards don't have.
- **Yellow and snow tufts up close.** The near bush and the short grass are
  the green card atlas whatever the cell's sprite, so a yellow lawn turns
  green in a ring at the grass's reach (older than this work). Either a
  yellow and a snowy card atlas, or the atlas tinted toward the sprite's
  mean. Then those tufts get a root colour and a ground tint of their own.
- **Other light.** Night, rain (wet ground and puddles over the tint), and
  point lights on the tinted ground and the faded feet.
- **Short grass on bare tops.** One view (`test2`, looking down) shows no
  lines of ground at block edges with the larger jitter; not looked at
  otherwise.
- **The empty lane.** Before the change a one-block lane ran from under the
  camera to the horizon along -X with no grass in it; after it, bushes
  stand in it. Not explained. What is known: the blocks were always there
  (all 8,408 saved chunks of `debug-grass` are byte for byte the same,
  including those saved two minutes before the snapshot), so it was the
  drawing; and the jitter did not hide it (a neighbour's bush reaches about
  0.7 blocks from its middle, too little to cover a row). The snapshot was
  from the 15:47 build; `wgpuWorld.h` changed at 16:06 and the game was
  rebuilt at 16:10, so the fix may be in that change rather than this one.
- **Tuning.** The root colour is picked by eye, not taken from the card
  atlas; the fade's strength (0.9), the tuft's jitter and width, and the
  green test's 1.15 to 1.6, are constants. The fade's height is 0.32 blocks
  whatever the card's height: short-grass copies are 0.23 to 0.78 blocks
  tall, so the shortest never reach their own colour. Scale it by the
  copy's height. Panel sliders, or the colour measured from the cards'
  lower rows.
- **Any turn, not right angles.** The corner table stores the bush turned
  four ways so the wind stays one direction. A free turn needs the sway
  applied after the turn, in the world's frame.
- **Filler, if gaps remain.** S1's turf under the clumps, or a few short,
  wide cards at the roots. Only after the colour work, since filler of a
  different colour shows as much as the ground did.
- **Cost.** The tint reads the ground picture's 1x1 mip once per ground
  fragment under grass. The mips below 8x8 add about 0.1% to the block array's
  memory. Not timed.

Each of these becomes a switch or a slider in the grass test bench (G1).

### Grass test bench: techniques and their costs

Drafted 2026-11-18; G0 (the bench), G1 (the techniques as switches) and G3 (curved blades, 2026-11-22) are
built. The `debug-grass` world becomes
a lab, not a level: one flat field, fixed camera bookmarks, noon held, the
wind under control, and every grass technique a switch in a panel, so that a
look and its cost can be compared side by side. The aim is to learn what
each technique buys and what it costs, toward grass as convincing as Ghost
of Tsushima's or Breath of the Wild's, worked out from their published
techniques, with this game's own models and pictures. Nothing of either
game's is copied.

**Pixel pictures on realistic shapes.** They can go together: the look of
grass is mostly its shape, light, density and motion, and those survive a
coarse picture. The rule is the blocks' texel density, 16 texels a block
across every model, sampled nearest; a 1024² atlas next to 16-texel dirt
reads as pasted in. Detail goes into the geometry and the light. Lighting
snapped to the texel grid (as `bladeGroundShaded`'s dither is) keeps the two
from clashing. The bench keeps both kinds of picture as a switch, to see it.

**The switches,** each on its own so they can be mixed:

- Geometry: none, the card bush, the generated blades (`vs_blade`), curved
  blades made on the GPU (G3), shells (S0); and per band (near, middle,
  far), which of them.
- Picture: pixel (16 texels a block), the card atlas, none (a colour from
  root to tip).
- Light: the up normal, the blade's own, a mix; rounded blade normals; light
  through the blade (L6); a sheen; darkening by height; the ground tint;
  grass casting shadows; grass shadowing itself.
- Field: density, reach, clumping, colour variation (dry blades), jitter,
  the hand-off distances.
- Wind: off, each blade's own sway, gusts rolling across the field.

| #   | Milestone                                                  | Depends on   | Type     |
| --- | ---------------------------------------------------------- | ------------ | -------- |
| G0  | The bench: GPU timing, bookmarks, presets, a contact sheet |              | Learning |
| G1  | What exists, as switches                                   | G0           | Learning |
| G2  | Pixel blades at the blocks' texel density                  | G1           | Mixed    |
| G3  | Curved blades made on the GPU, clumped                     | G1           | Learning |
| G4  | Colour from root to tip, gusts, light through              | G3, L6 helps | Learning |
| G5  | Bands: a technique per distance                            | G2 or G3     | Mixed    |

#### G0. The bench

**Here:** the measuring, before any technique, or every comparison after it
is a guess.

- **GPU time per pass, in the panel.** There are no GPU timestamps today,
  and the frame time is held to vsync (even with `PresentMode::Immediate`,
  a light scene reads 13.34 ms on this Mac). WebGPU's timestamp queries
  (feature `TimestampQuery`, a query set, `timestampWrites` on a pass,
  resolved and read back with `serviceReadback`). Apple's GPUs time whole
  passes, not draws inside one, and the grass draws share the opaque pass:
  either the grass gets a pass of its own (loading what the pass before
  left) while the bench is on, or its cost is the opaque pass with it less
  without it. Decide by trying the first.
- **Counts:** the grass's triangles, instances and drawn fragments (an
  atomic, as the sun's count is), next to the times.
- **Bookmarks:** a few fixed views on the field (eye height looking level,
  looking down, the horizon), a key or a menu to jump between them, and the
  time of day and the wind held (`OURCRAFT_DAY_TIME`, a still wind).
- **Presets:** every switch saved by name in a file beside the world
  ("Cards", "Pixel blades", "Curved blades", ...), loaded from the panel or
  `OURCRAFT_GRASS_PRESET`.
- **The contact sheet:** a scripted run renders every preset from every
  bookmark into one picture, each tile with its GPU time and counts under
  it.

**Done when:** the card bush's time on and off can be read in the panel and
the difference is steady to a tenth of a millisecond; one command makes a
contact sheet of two presets.

**Built (2026-11-19),** in `grassBench.cpp` and `wgpuWorld.cpp`:

- **The timestamps work here.** The M6 offers `TimestampQuery` through Metal
  (wgpu-native 24.0.3), inside encoders too, and the device now asks for it.
  wgpu-native has no getter for the timestamp period, so the timer checks
  its ticks against the CPU clock after 5 s: 0.998 to 1.001 ticks a
  nanosecond, so a tick is a nanosecond. Every pass of a frame is timed
  (48 at most, 3 readbacks in flight) and grouped by name: shadow 0/1/2,
  sky, opaque, grass, grass count, entities, transparent, snow, weather,
  sun, post, bloom, ao. One-off passes (block textures, icons) are not.
- **What a pass's time means.** The tiled GPU starts a pass's vertex work
  before the pass before it ends, so begin to end overcounts (post read
  15 ms inside a 10 ms frame). A pass's time is what it adds: its end less
  the later of its begin and the latest end before it. The groups then sum
  to "frame", from the first begin to the last end. Each group shows the
  last reading, the mean of the last 120 and the spread; Mark/Reset in the
  panel starts the means over. Timing costs a little itself: a sample shows
  wgpu resetting the queries with a blit at each timed pass's end.
- **Grass in its own pass,** while the bench is on: a "world grass pass"
  after the opaque one, loading every G-buffer target, with the prepass and
  then the colour. The first try worked, so the fallback (opaque with less
  opaque without) is not built. The ground under the grass is then shaded
  in the opaque pass, so a frame with the bench on costs a little more than
  one without.
- **Counts:** grass cells with tufts and bare, bush copies, triangles and
  draws from the CPU; fragments from a separate count pass (no depth
  attachment, colour writes off, two atomics: every fragment the cut lets
  through, and those on top of the scene's depth). Atomics in the colour
  pass would turn off early-Z and change what is timed; the count pass has
  its own group, "grass count", outside "grass".
- **Bookmarks** "Eye level", "Looking down" and "Horizon" on the debug-grass
  field; F7 the next (Shift+F7 back), F8 lets go, or the panel. While the
  bench is on it holds noon, the wind (`grassWindOverride`) and the sway,
  which runs on the animation's clock, not the wind
  (`animationTimeOverride`, 10 s).
- **Presets** "Cards", "Blades", "No grass" and "Shells" are built in; the
  panel saves the current switches by name to `resources/grassBench.txt`
  (not beside the world: worlds are not in git), with the bookmarks and the
  held time. `OURCRAFT_GRASS_PRESET=<name>` applies one at the start,
  `OURCRAFT_GRASS_BOOKMARK=<name or number>` holds a view,
  `OURCRAFT_GRASS_BENCH=1` opens the window.
- **The contact sheet:** `OURCRAFT_GRASS_SHEET=Cards,Blades` (or `all`)
  renders each preset from each bookmark with the HUD hidden, waits for the
  means to settle, writes `grassContactSheet.png` (or
  `OURCRAFT_GRASS_SHEET_OUT`) with each tile's times and counts under it,
  and a `.tsv` of the numbers beside it, then quits.

**Measured (2026-11-19),** at 960×540 (`OURCRAFT_WINDOW=960x540`; the
window is 500×500 without it), from "Eye level", 1500 frames a run, two runs
each, the mean of the last 120 readings:

| Preset   | grass                               | its count pass | opaque     | frame      |
| -------- | ----------------------------------- | -------------- | ---------- | ---------- |
| Cards    | 2.648, 2.608 ms (spread 0.15, 0.17) | 2.30, 2.29     | 0.89, 0.89 | 9.99, 9.83 |
| No grass | 0.015, 0.025 (the empty pass)       | none           | 2.12, 2.09 | 6.36, 6.25 |

The card bush's grass pass reads the same to 0.04 ms from run to run (the
standard error of a mean of 120 readings is about 0.015), which is G0's tenth of a
millisecond; an empty grass pass costs about 0.02 ms. Compare a technique by
its own pass, not by the frame or the passes around it: without the grass
the opaque pass reads more than twice as long, with five times the spread,
most likely the GPU's clock falling when the frame is light (not checked).

The contact sheet of "Cards" and "No grass" (six tiles, 2920×1276) takes
one command and 34 s:

```
OURCRAFT_WORLD=<a copy of debug-grass> OURCRAFT_SPAWN=0,9,0 OURCRAFT_WINDOW=960x540 \
OURCRAFT_GRASS_SHEET="Cards,No grass" OURCRAFT_GRASS_SHEET_OUT=sheet.png ./build/ourCraft
```

Cards: 580 bush copies and 148k triangles at eye level, 3.8 million
fragments through the cut of which 0.29 million end on top; looking down,
60 copies, 15k triangles, 2.1 million fragments (0.37 million on top), the
pass 0.72 ms. Most of the bush's fragments are hidden behind others, which
is what G1 onward can work on. While the sheet runs the HUD, the held item
(now hidden with the UI, like the hand) and the block outline are off.

**Not fill-bound (2026-11-19).** The "Cards" sheet at 480×270, 960×540
and 1920×1080 (two runs each): from eye level the fragments went 0.94, 3.78,
14.7 million and the grass pass 3.15, 2.56, 2.01 ms. The frame reads about
10 ms at every size, so the GPU's clock follows the load and absolute times
stretch; but against passes that only fill pixels (post, the count pass),
whose share of the frame grows with the size, the grass pass's share fell
(30% to 20%). It followed the bush copies instead: at 480×270, eye level
(564 copies) cost 5.8 times looking down (60) for 1.8 times the
fragments. The cause found: a tuft group drew `grassClumpTiles` (16)
instances per cell and `bushVertex` threw away all but the first, so 15 of
16 vertices in a tuft field were wasted, in the shadow, prepass and colour
passes alike. Tuft groups now draw one instance per cell, numbered from
`grassTuftInstanceBase` (`bushInstances` in `wgpuWorld.cpp`). Eye level,
grass pass before and after: 3.15 to 1.61 ms (480×270), 2.56 to 1.17
(960×540), 2.01 to 1.24 (1920×1080); shadow 0 1.85 to 0.73 at 1920×1080.
Looking down (60 copies) is unchanged. The fragment counts and the picture
are the same to the last fragment (`debug-grass` is nearly all tufts; the
bare cells' copies are drawn as before and were not looked at on a lawn).

A note for scripted runs from zsh: `OURCRAFT_INPUT="$frames:quit"` reads
`:q` as a modifier and the run never quits; write `"${frames}:quit"`.

#### G1. What exists, as switches

The card bush, the generated blades, the shells, the ground tint, the root
fade, the jitter and the far cards, each switched on its own and its band
chosen, through G0's presets. Some of these are tied together now (the bush
replaces the blades when it is loaded; the shells need the blades' cells):
untie them.

**Done when:** a contact sheet of each technique alone, with its time,
is in this section.

**Built (2026-11-20).**

- **Untied.** `wgpuWorld::GrassTechniques` (`setGrassTechniques`) holds a
  band mask (1 near, 2 middle, 4 far) for the card bush and one for the
  blades, so the old "the bush replaces the blades when loaded" is now the
  default and nothing more: blade bands -1 mean "wherever the bush is not";
  in a band with both, both are drawn. One rule, `groupDrawsBush` and
  `groupDrawsBlades`, decides it for the shadow cascade, the prepass, the
  colour pass and the counts. The shells only ever needed the cells
  (Renderer's `grassCellsInView`), not the blades' draws, so with both
  masks empty they draw alone. The rest are bits in a new uniform,
  `u.grassSwitches.x` (`grassSwitch*` in `grass.wgsl`): the ground tint, the
  root fade, the dithered shade under the blades, the tuft's jitter (the
  sprite's and the bush's together, so the hand-off still matches), the far
  cards (the chunks' tall-grass sprites) and their recolouring to the
  bush's green. All on is the game.
- **Presets** carry each as a field (`bushBands`, `bladeBands`,
  `groundTint`, `rootFade`, `groundShade`, `tuftJitter`, `farCards`,
  `farRecolour`; the old `bush` field is gone), and the panel has them
  under its switches. New built-ins: "Bare ground" (the cells gathered,
  nothing of the grass drawn: the floor the others are measured from),
  "Only bush", "Only blades", "Only shells", "Only far cards", "Only ground
  tint", "Only ground shade", and "Bush near + blades" (bands chosen).
  The root fade and the jitter have no "only" preset: they change the
  bush's and the sprites' look, not what is drawn. (A preset's name can't
  hold a comma: `OURCRAFT_GRASS_SHEET` splits on them.)
- **The grass's shader code is its own file,** `grass.wgsl`, included by
  `chunkFaces.wgsl` where the code stood (the blades, the bush, the shells
  and their helpers, 770 lines). It is still pasted in, not a module: its
  header lists what it takes from the files around it, which is the list
  below on the shader side. A grass-only project includes the same file,
  so the two stay alike without copying.

**Measured (2026-11-20): each technique alone.** `debug-grass` at
960×540, view 50, LOD 1, medium, reach 22, every tile with the same 2226
chunks and 2.07M faces (the TSV says so, P8). Eye level, the mean of 120
readings in ms:

| Preset                   | grass pass (spread) | shadow 0 | frame | triangles | fragments (on top) |
| ------------------------ | ------------------- | -------- | ----- | --------- | ------------------ |
| Cards (all on, the game) | 0.49 (0.04)         | 0.60     | 9.49  | 78.8k     | 3.13M (294k)       |
| Bare ground              | 0                   | 0.22     | 8.91  | 0         | 0                  |
| Only bush                | 0.56 (0.06)         | 0.45     | 9.27  | 78.8k     | 2.80M (283k)       |
| Only blades              | 0.36 (0.04)         | 0.32     | 9.16  | 68.4k     | 0.52M (228k)       |
| Only shells (16 layers)  | 0.40 (0.07)         | 0.25     | 9.39  | 15.6k     | 0.84M (242k)       |
| Only far cards           | 0                   | 0.29     | 8.94  |           |                    |
| Only ground tint         | 0                   | 0.22     | 8.94  |           |                    |
| Only ground shade        | 0                   | 0.22     | 8.82  |           |                    |
| Bush near + blades       | 0.47 (0.06)         |          | 9.41  | 71.2k     | 2.65M (282k)       |

Looking down (60 cells): bush 0.63, blades 0.33, shells 0.75 ms (1.5M
fragments: the layers fill the screen there).

- **The blades cost two thirds of the bush** at eye level, with a fifth of
  its fragments and about as many triangles, and half of it looking down.
  The bush is what the eye-level look is paid for with.
- **The shells are fill:** cheap in triangles, dearer than either looking
  down.
- **The far cards cost in the shadows, not the grass pass:** shadow 0
  +0.07 and shadow 1 +0.15 ms over bare ground (0.43 against 0.28). Their
  cost in the opaque pass can't be read here: that pass swings with the
  GPU's clock (bare ground 6.39 ms, "Cards" 5.11), as G0 found.
- **The ground tint, the ground shade and the recolour are free** to within
  the frame's noise (0.1 ms).
- **"Cards" times its bush faster than "Only bush"** (0.49 against 0.56,
  more fragments): the clock again, at a scale that matters when two
  techniques are within a tenth of a millisecond.
- **The jitter shows:** with it off, the bush's tufts stand in straight rows
  with lanes between them (the "Only" presets).
- **Shadow 2 isn't comparable tile to tile:** the far cascade is redrawn
  only now and then, so its mean is per redraw (7 to 15 ms) and depends on
  which frames were timed.

The sheet (27 tiles, about 3 minutes):

```
OURCRAFT_WORLD=<a copy of debug-grass> OURCRAFT_SPAWN=0,9,0 OURCRAFT_WINDOW=960x540 \
OURCRAFT_GRASS_SHEET="Cards,Bare ground,Only bush,Only blades,Only shells,Only far cards,Only ground tint,Only ground shade,Bush near + blades" \
OURCRAFT_GRASS_SHEET_OUT=g1.png ./build/ourCraft
```

The move to `grass.wgsl` was checked the same way: the "Cards" tiles
before and after are the same to the byte. That is the parity test the
grass project will use: the same presets and bookmarks in both, pictures
and counts compared. (Since P2 the bench holds the weather too: without
that, two runs can differ everywhere by the world's weather alone.)

**What each technique touches outside the grass code,** the interface a
grass-only project has to provide:

| Technique                        | Uniforms (`world.wgsl`)                                                                                        | Buffers and textures                                                                                                                         | Passes                                                         | From the CPU                                                                                                                                                   |
| -------------------------------- | -------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| All of them                      | `positionInt`, `positionFloat`, `viewProjection`, `grassSwitches`                                              | group 2: the grass cells (`vec4i`: block, light byte, sprite texture index, tuft bit, band)                                                  |                                                                | the cells: `findGrassCells` over chunk blocks (grass on a grass block, bare grass tops), `collectGrassCells`, `grassCellsInView`; the bands (`grassBandStart`) |
| Card bush                        | `bush` (first corner row, quads, far share, atlas), `grass.x` (reach), `grass.w` (clumps), `shadowMatrices[0]` | corner tables (`vertexUV`, `bushAtlasUV`, `vertexColor[6]`, `textureLayers`); the card atlas (albedo, normal, material) through `mixRooibos` | shadow cascade 0, prepass, colour (G-buffer, `fs_main`), count | `grassCardBench.glb` loaded into the corner table (`setGrassBush`), `sortBushCardsLargestFirst`, `bushCardsForBand`, the Grass detail setting's far share      |
| Blades                           | `grass` (reach, wind, density, clumps), `animation` (the clock), `shadowMatrices[0]`                           | `textureLayers`, the block texture array (a texel of the tall-grass sprite)                                                                  | shadow cascade 0, prepass, colour, count                       | per group: blades per cell, segments (`grassTuftSegments`, `grassClumpSegments`)                                                                               |
| Shells                           | `shellShape`, `shellStrands`, `shellPush`, `shellColour`, `shellShade`, `view`                                 | none beyond the cells                                                                                                                        | prepass, colour (own `fs_shell`, but `shade` for light), count | `ShellSettings`                                                                                                                                                |
| Ground tint, ground shade        | `grass`                                                                                                        | the block texture array's last mip (`pictureMean`)                                                                                           | colour, in `shade`                                             | the chunk mesher's flags: bit 3 on a grass top open to the air or under a tuft, and bit 15 of y under a tuft (`chunk.cpp`)                                     |
| Root fade                        |                                                                                                                |                                                                                                                                              | colour, in `shade`                                             |                                                                                                                                                                |
| Far cards                        | `grassFar` (fade start and end)                                                                                | the chunk meshes' tall-grass faces (flag bit 2), the block texture array (`pictureMean` for the recolour)                                    | every shadow cascade, prepass, colour                          | `setGrassFarCards` from the Grass detail setting and `lodFullDetailChunks`                                                                                     |
| Hand-off (sprites to near grass) | `grass.x`                                                                                                      |                                                                                                                                              | `faceVertex` in every pass                                     |                                                                                                                                                                |

And the light: every technique but the shells' own albedo goes through
`fs_main` and `shade` (the sun's cascades, the sky light, point lights,
fog, SSR), so a grass project needs a deferred G-buffer and a `shade` that
takes a `VertexOutput` and `Texels`, or a stand-in for them. The hand-off
is the widest seam: `faceVertex` (chunk faces) dissolves the tall-grass
sprites by `bladeSpriteShare`, and `fs_main` cuts both sides by
`spriteDissolved` and `bladeDissolved`.

#### G2. Pixel blades at the blocks' texel density

Blades shaped as realistic blades (a taper, a bend, a twist) but coloured a
texel at a time from the grass's 16-texel picture, as `vs_blade` takes
one texel now. Their light snapped to the texel grid, as a switch.

**Done when:** at eye height the field reads as grass and as part of the
block world at once; the contact sheet against the card atlas is here.

#### G3. Curved blades made on the GPU, clumped

The technique Sucker Punch described for Ghost of Tsushima (GDC 2021,
"Procedural Grass in Ghost of Tsushima"): each blade a curve (Bézier) made
on the GPU from a seed, many to a block, grouped into clumps that share a
lean and a height; fewer vertices per blade with distance; a normal rounded
across the blade so a flat strip lights as a curved one. In WGSL, made by a
compute pass into a buffer the draw reads, or worked out in the vertex
stage as `vs_blade` does: try both, it is a cost question.

**Done when:** a field of them at eye height, its time against the card
bush at the same density of cover.

**Built (2026-11-22),** as a switch on the generated blades
(`GrassTechniques::curvedBlades`, `grassSwitchCurved` in `grass.wgsl`),
worked out in the vertex stage as `vs_blade` was, on the same cells and
draws:

- Each blade a quadratic Bezier from the root through a point over it to the
  tip. The tip leans and takes the wind, and keeps the blade's length, so a
  blade bent far droops and a long lean arches.
- Clumps: the ground cut around the points of a jittered grid 0.6 blocks
  apart (`bladeClumpAt`). A blade belongs to the nearest point, is pulled
  part of the way to it, and shares its clump's lean, height and shade.
- Many to a block, fewer and wider with distance: per band 64/48/32/20 to a
  tuft and 80/48/24/12 to a bare top (`grassCurved*` in `wgpuWorld.h`,
  `curvedCount`). A band draws its first count, and the shader thins toward
  the next one blade at a time; the last one shrinks rather than popping.
  Segments go 5/4/3/2 (tufts) and 4/3/2/2 (bare tops).
- A normal rounded across the blade. The sun lights it by that normal,
  turned to the sun's side and taken half way to straight up (`sunFacing`).
  Either face takes the sun, so no line runs through the camera as it did
  for the sprites, and blades edge on to the sun are darker.
- The picture stays the sprite's texels (`bladeAlbedo`), so blades keep the
  blocks' texel density.

In the game it is "Grass style: CARDS|CURVED BLADES" in the Grass menu
(since M0 "MESH CLUMPS|CURVED BLADES|CARDS", the clump the default; see M0)
(`grassStyle`, `OURCRAFT_GRASS_STYLE` for test runs): curved blades draw
in every band in place of the card bush. Cards stay the default. In the
bench it is the "Curved blades (G3)" switch, with built-in presets "Curved
blades", "Blades 32" and "Cards 32".

The time, from one contact sheet (test2 meadow and lawn bookmarks, view 50,
LOD 1, reach 32, 1920×1080 at render scale 75%, so the world was drawn at
1440×810): the grass pass is 0.5-0.6 ms at eye level, against 3.2-3.3 ms
for the card bush and 0.4 for the straight blades. Its shadow cascade is
0.7-0.8 ms. Faster than the cards by a wide margin: the bush is
vertex-bound on its many cards, and curved blades are about 195k triangles
against the bush's 1.1M. This was a look run, not a measured comparison.
The baseline before it (the cards at the player's view distance 50 and LOD
5): grass pass 3.5-3.8 ms at reach 32 and 7.0-8.2 at reach 48, frame
10.6-11.4 and 14.4-16.4 ms.

Seen in the contact sheet: on the test2 lawn (a yellow-grass biome) the
blades take the sprite's straw colour, while the cards there are
recoloured to the bush's green (`farGrassColour` is for the cards only).
Looking down, the dithered ground shade shows between the clumps. Both are
for G4 (colour) or a later pass.

#### G4. Colour from root to tip, gusts, light through

The look Breath of the Wild is known for: little or no picture, a colour
running from a dark root to a light tip, large waves of wind rolling over the
field that brighten the blades they bend, and the sun through the blades when
looking toward it (L6). Mostly shader terms on G3's blades.

**Done when:** gusts are seen to travel across the field from a bookmark;
looking toward the sun the tips glow; the time each term adds is here.

#### G5. Bands: a technique per distance

Near, middle and far each take their own technique and density (curved
blades near, cards or pixel blades in the middle, the ground tint and far
cards beyond), and the hand-offs dissolve as `spriteDissolved` does now.

**Done when:** walking, no band's edge is seen; a preset's time is below the
near technique's alone at full reach.

**Started (2026-11-19): the card bush thins with distance.** The bush drew
all 128 cards at every distance, and at reach 48 most copies are in the
outer band, already dissolving into the far cards. Now its cards are sorted
largest first when the model loads (`sortBushCardsLargestFirst`; the
largest 16, 32, 64 and 96 hold 27%, 47%, 74% and 90% of the area), and the
share kept falls from all of them at 0.2 of the reach to 25% (32 cards) at
0.62, where the hand-off to the far cards starts (`grassBushKeep*` in
`wgpuWorld.h`, `bushCardGone` in `chunkFaces.wgsl`). A card past the share
fades out a texel at a time over 8% of it, so there is no ring; each band
draws only the cards not wholly gone at its inner edge (`bushCardsForBand`),
in the shadow, prepass and colour passes alike. `OURCRAFT_GRASS_BUSH_KEEP=1`
keeps every card; the bench has a "Cards 48" preset (the game's reach).

Measured with "Cards 48" on `debug-grass`, two runs each, all cards against
thinned: eye level 2.54/2.45 to 1.51/1.40 ms at 960×540 and 2.69/2.70 to
1.62/1.61 at 1920×1080 (the frame 11.3 to 8.7 ms there); horizon 2.66 to
1.45 at 1920×1080; triangles 581k to 305k; looking down (60 near copies)
unchanged. The fragments on top of the scene are the same (1.18 million),
and full-size shots differ in 0.5% of their pixels on `debug-grass` and
0.6% on `test2`'s plain (scattered tufts and short grass). Not yet looked
at walking.

**The Grass detail setting (2026-11-19)** chooses the far share, its own
setting rather than LOD strength (which is about chunk geometry far out;
grass is vertex work within its reach): low 15%, medium 25% (the default),
high 50%, ultra 100% (`grassDetailKeepFar`). Eye level at 1920×1080 with
"Cards 48", grass pass and triangles: low 1.54 ms, 269k; medium 1.64, 309k;
high 1.90, 411k; ultra 2.75, 589k. Low buys little over medium: by then the
near bands, drawn whole, are most of the cost. `OURCRAFT_GRASS_BUSH_KEEP`
still overrides it, and bug snapshots record it. The hand-off distance stays
fixed: `bladeSpriteShare` is shared with the far cards and the blades, and
moving it belongs with them.

**The far cards fade out (2026-11-19).** The chunks' tall-grass faces were
drawn by every full-detail chunk, out to where half-detail chunks begin (30
chunks, 480 blocks, at LOD strength 1 and view distance 50), and vanished
there at once. Now they fade a texel at a time into the ground's grass tint
over the last 30% of their distance and are collapsed past it, in every
shadow cascade too (`u.grassFar`, `faceVertex`). The distance is the Grass
detail setting's (64, 128, 256 blocks, none at ultra:
`grassDetailFarCards`), never short of 1.4 times the blades' reach, and in
any case a chunk and a half before half-detail chunks (`lodFullDetailChunks`
in `chunkSystem.cpp`). `OURCRAFT_GRASS_FAR=start,end` overrides it (0,0 the
old way).

Measured on `debug-grass` with "Cards 48" at 1920×1080, medium, two runs
each, every card against the fade: at LOD strength 1, eye level opaque
5.95 to 3.50 ms and the frame 13.6 to 11.3; horizon opaque 8.7 to 5.1, the
far cascade 3.45 to 2.77, the frame 16.0 to 12.6. At LOD strength 5 (half
detail from 8 chunks; the cards already ended near 128 blocks) opaque 1.18
to 1.11 at eye level, 1.20 to 1.08 at the horizon. Full-size horizon shots
differ only in the last rows before the horizon, cards a few pixels tall
giving way to the tinted ground. Collapsed cards still cost their vertex
work (the faces are in the chunk meshes); leaving them out of far chunks'
meshes would need those chunks rebaked as the player walks. Seen and not
looked into: a bluish patch at the horizon at LOD 5, there before and after.

#### Not taking

- **Either game's assets or look copied whole.** The techniques are
  published; the models, pictures and colours stay this game's.
- **Grass in the game's settings menu** before the bench has picked what
  works: the bench's panel is for trying, not for players.

### Meadow: better-looking grass after G3

Drafted 2026-11-22, after G3 (curved blades, the "Grass style" setting).
The frame-rate section took the game from under 30 fps to 50-75 at full
screen, and curved blades cost a sixth of the card bush. So the work now is
the look.

**Looks first, performance later** (the user, 2026-11-22). A milestone that
only changes how the grass looks (M1-M5, M9) is checked with screenshots
alone: one short run that takes a picture from the spot in question, with
no timing. Only the milestones that add something new get one reading
each, once they look right: M6 (new models and draws) and M7 (a new
picture for the far grass on every screen). M8 is the one timed test,
where the default grass style is settled against the budget below.

**Budget:** the grass at a reach must cost no more than the card bush did
there, shadows included. The bush's numbers (1920×1080 at render scale 75%,
test2 bookmarks, view 50, LOD 5): grass pass 3.5-3.8 ms at reach 32 and
7.0-8.2 at reach 48; the frame 10.6-11.4 and 14.4-16.4 ms. Curved blades
take 0.5-0.6 ms at reach 32, so there is about 3 ms to spend on looks.

**What is wrong now,** from G3's contact sheet and in the game:

- **Colour.** Blades take the tall-grass sprite's texels: straw on test2's
  yellow-grass lawn, and an even light green with little change from root
  to tip.
- **The ground between clumps.** Looking down, the dithered root shade
  (`bladeGroundShaded`) reads as a checkerboard.
- **One kind of blade.** Every blade is the same strip. A meadow mixes
  broad and thin blades, seed heads, small flowers and dry blades.
- **Light and wind.** No light comes through a blade, and no gusts roll
  across the field (G4).
- **The far grass.** Past the reach the old card look takes over, which no
  longer matches the blades near.

**Why the Blender asset's meshes are not drawn in the game.** The models
and textures in `resources/tmp/grass_medium_01_1k.blend` are a free
asset made for offline rendering (film and architectural stills), where
millions of triangles are fine. One of its clumps, `large_a_LOD0`, is
6,422 triangles for a patch 32 cm across. Covering a block takes about ten
of those, and at reach 48 the game draws about 2,200 grass cells: some 140
million triangles a frame, before the shadow pass. The card bush was cut
from that same file (its `grass_card_bench` object: 128 quads, 256
triangles, textured with pictures of whole clumps that the asset's own
atlas includes for this use), and even that was 2.35 million triangles and
7-8 ms at reach 48. The learning outline's section 19
([`shader-effects-learning-outline.md`](shader-effects-learning-outline.md))
walks through the arithmetic and the modeling techniques that fit a game,
why a block world makes grass harder than a normal game does (19i), and
where models and textures come from and how to adapt them (19j).

**Blender is for what a formula can't make.** The lawn stays the shader's
blades (G3): no memory, LOD by count, about 600 triangles a block near.
Blender makes the flowers, seed heads and small plants (M6), the blade
shapes (M2) and the pictures for far cards (M7), and one low-poly clump to
test against the blades (M0).

| #   | Milestone                                            | Depends on | Type              |
| --- | ---------------------------------------------------- | ---------- | ----------------- |
| M0  | Blender from scripts: budgets, previews, export      |            | Tooling, learning |
| M1  | Colour from root to tip, dry blades (G4, first part) | G3         | Look              |
| M2  | Blade shapes drawn in Blender                        | M0         | Look, learning    |
| M3  | Light through the blades, a sheen (G4, L6)           | M1         | Look              |
| M4  | Gusts that travel (G4)                               | G3         | Look              |
| M5  | The ground between the clumps                        | M1         | Look, fix         |
| M6  | Flowers and seed heads as small models               | M0, M1     | Look, learning    |
| M7  | Far cards made from the near grass                   | M1, M2     | Look, speed       |
| M8  | Bands: curved blades near, cards beyond (G5)         | M7         | Mixed             |
| M9  | Grass that parts where the player walks (S4)         | G3         | Look              |

**Order:** M0 first (each later model starts as a script). Then M1 and M5,
the two faults seen most. Then M2, M3, M4 and M6, then M7 and M8. When M8
holds the budget at reach 48, curved blades become the default style. M9
whenever.

#### M0. Blender from scripts: budgets, previews, export

Scripts under `tools/blender/`, run headless:
`Blender -b <file>.blend --python <script>.py`. Blender 5.3 is the Steam
install,
`~/Library/Application Support/Steam/steamapps/common/Blender/Blender.app/Contents/MacOS/Blender`.
That is how `grass_medium_01_1k.blend` was read on 2026-11-22. The scripts:

- **A budget report per object:** triangles, cards (quads with a cut-out
  picture), vertices after the loader's joins, size in blocks, texels a
  block of each picture, and an estimate of overdraw (an orthographic render
  of the alpha, counting layers).
- **A preview image:** the model next to a 1×1×1 block, from the bench's
  eye-level and looking-down angles, so a change can be judged without
  starting the game.
- **Export to** `.glb` **the way** `model.cpp` **reads it:** Assimp, each card one
  quad (glTF stores triangles and the loader pairs them back into quads),
  the card atlas in the second UV set, one Blender unit a block, Y up (the
  glTF exporter converts Blender's Z up), transforms applied.

A Blender connector can do the same steps live. The user installed one on
2026-11-22: an add-on that starts an MCP server from inside Blender. Its
tools reach Claude Code once the server is added to Claude Code's MCP
configuration (`claude mcp add`, or the settings file), in a session
started after that. Either way the steps end up as a script in the repo, so
a model can be rebuilt and reviewed as a diff.

The first model through it is a test: **a low-poly clump against the curved
blades.** One blade as a strip of 3 or 4 segments, 15 to 30 copies placed
by Geometry Nodes in the spread and lean of the asset's clumps, applied:
100 to 250 triangles. It is built by retopology (copying the look with a
clean mesh), not by decimating the asset's meshes, which breaks thin
blades into shards. Exported as quads (each strip segment is one), it can
go through the card bush's path as a bench preset beside "Curved blades".
The contact sheet's GPU time and a look at the tiles decide whether
meshes have a place in the lawn or only among it (M6).

**The low-poly clump test (2026-11-22).** Built live in Blender through
the connector and kept as scripts in `tools/blender/`:

- `measure_clumps.py` reads the asset's blades (each loose part one
  blade): roots within 1-3 cm of a clump's middle, lean from upright
  15-60 degrees (10th to 90th percentile), the tip's distance from the
  root 0.7-0.9 of the blade's length.
- `build_lowpoly_clump.py` builds the clump from those numbers (a seeded
  Python loop, not Geometry Nodes, so a change reads as a diff): 24 blades,
  each a strip of 4 flat quads (the blade bends between segments, never
  within one, so the loader's coplanar pairing keeps each segment as a
  quad; the tip is a short edge, not a point). The long blades stand in
  the middle, the short ones arch out and down, as in the asset's mid
  clumps. 96 quads, 192 triangles, 1 block tall, about 1.15 wide. Its
  colour is the card atlas, no new picture: each blade's second UV set
  runs up one texel column of a straight blade in `grassCardBench_albedo`
  (columns 773-876, opaque over the rows used), so a blade takes that
  blade's colour from root to tip, and a share of them take a straw one.
  Exported as `resources/assets/models/grassLowPolyClump.glb`. Headless:
  `Blender -b resources/tmp/grass_medium_01_1k.blend/grass_medium_01_1k.blend --python tools/blender/build_lowpoly_clump.py`.
- `check_glb.py` (plain Python) reads a `.glb` as `model.cpp` will: joins
  vertices, pairs triangles by the same rule, and reports quads kept,
  triangles dropped, the size and both UV sets. The clump: 96 quads, none
  dropped; `grassCardBench.glb`: 128.

In the game it is the model slot `grassLowPolyClumpModel`, drawn by the
card bush's path when `GrassTechniques::lowPolyClump` is on: the bench
preset "Clump 32" (preset key `clump = 1`), or the Grass style setting.
The bush shifts each copy by its model's middle; that is now a uniform
(`u.grassSwitches.yz`: the cards' 0.075, 0.002, the clump's 0).

The contact sheet ("Curved blades" against "Clump 32", test2 meadow and
lawn bookmarks, view 50, LOD 1, reach 32; frames 1920×1048, the world
drawn at 1440×786, render scale 75%):

|                                   | Curved blades | Low-poly clump | Card bush (G3's sheet) |
| --------------------------------- | ------------- | -------------- | ---------------------- |
| Grass pass, eye level and horizon | 0.54-0.62 ms  | 1.94-2.32 ms   | 3.2-3.3 ms             |
| Grass pass, looking down          | 0.38-0.48 ms  | 0.99-1.09 ms   |                        |
| Triangles, eye level              | 196-198k      | 807-840k       | 1.1M                   |
| Fragments shaded, eye level       | 1.15-1.32M    | 3.9-4.9M       |                        |
| Frame, eye level and horizon      | 11.1-13.0 ms  | 12.7-15.6 ms   |                        |

(The clump's lawn eye-level tile was flagged "scene moved".)

What the tiles show:

- **At eye level the clump is a mown lawn.** A carpet of fine blades, even
  in height, with no tufts standing out of it. The curved blades' field
  has clumps of different heights and leans and reads as a meadow.
- **Looking down it covers the ground.** No checkerboard of root shade
  shows between clumps, the fault M5 is for. It does that by brute cover:
  three to four times the fragments.
- **One colour for every biome.** The atlas is green, so the yellow-grass
  lawn turns green near and stays straw in the far cards, with a seam
  where they meet.
- **The cost is the copies, not the model.** The bush's path draws a bare
  top as sixteen copies (four wide ones far out) and a tuft as one, so a
  near block is about 3,000 triangles of clump against about 600 of
  curved blades. A copy can only be scaled and turned four ways, and its
  LOD drops whole quads by size (the tips go first); it can't thin its
  blades or drop segments with distance as the shader's blades do.

**Verdict: meshes have no place in the lawn; they belong among it (M6).**
At about four times the curved blades' time (two-thirds of the card
bush's), the clump looks worse where it matters, at eye level, because a
static mesh repeats where the shader varies every blade. The lawn stays
G3's blades. A model earns its triangles where a formula can't make the
shape and where there are few of them: flowers, seed heads, a tall tuft
every few blocks, one per cell at most, never sixteen. Two things to
keep: the atlas column trick (a real blade's colour from root to tip, at
no cost) is a candidate for M1's gradient, and the full cover looking
down sets the bar for M5.

**The clump made the default (2026-11-22, the user's call after the
verdict).** Grass style is now "MESH CLUMPS|CURVED BLADES|CARDS" (Settings,
Rendering, Grass): 0 the clump, 1 curved blades, 2 the card bush. The old
0 was the cards, so a saved 0 loads the clump with no migration, and a
saved 1 stays curved blades. `OURCRAFT_GRASS_STYLE=0|1|2` the same for
test runs. Against the cards it replaces, the clump is the cheaper of the
two (1.9-2.3 ms against 3.2-3.3 at reach 32); curved blades stay the
fastest. The bench's presets are unchanged: "Cards" still draws the cards.

**Curved blades the default again (2026-11-22, after M2).** The user's
rule: whatever is being worked on is the default, with a setting to switch
back, so opening the game shows it. Grass style's default is 1 (curved
blades, with M1's colours and M2's shapes), saved under a new key,
`grassStyleV2`, so a value saved before is left behind. The numbers are
unchanged: 0 the clump, 1 curved blades, 2 the cards.

**Done when:** one command reports `grass_card_bench`'s budget and exports
a test model that the game loads in place of `grassCardBench.glb`, with a
preview image beside it; the low-poly clump has been looked at against the
curved blades on one contact sheet.

#### M1. Colour from root to tip, dry blades

G4's first part. Each blade runs from a dark root (`grassRootColour`) to a
light tip along its height (the vertex stage knows `along`). Each clump
gets its own shift in hue. A share of the blades is dry: a straw colour,
more of them in the patches `bladePatch` marks dry, as the asset's
`dry_diff` texture does for its blades.

The yellow and snowy tufts keep their hue but take the same gradient. The
gradient's colours come from the sprite's mean (`pictureMean`), so biomes
still differ, and the plain green meets the cards' colour (`cardColour`)
where they hand over. The sprite's texel stays as a little noise, not the
whole colour.

**Done when:** the test2 meadow and lawn read as the same family of grass;
no sprite stripes run along a blade; contact sheet: the grass pass within
0.1 ms of G3.

**Built (2026-11-22)** for the generated blades (curved and straight), in
`grass.wgsl`'s `bladeColour`, called from `shade` in `chunkFaces.wgsl`.
On by default (`GrassTechniques::bladeColour`, switch bit 512); the bench
preset "Curved plain" (`bladeColour = 0`) is the G3 look to compare with.
It changes only the Curved blades style: the default style since M0, the
mesh clump, keeps its colour from the card atlas.

- **One texel per blade, not one per height.** The vertex stage already
  picks an opaque texel of the sprite for each blade (`in.uv`). The
  gradient is built from that texel, so the blades of a tuft differ from
  each other but no stripes run along a blade.
- **The plain green tuft:** the roots' colour (`grassRootColour`) at the
  foot, a body halfway between the sprite's green and the cards' colour,
  lighter at the tip (×1.3, 1.45, 1.1). The body eases to `cardColour` as
  the blade gives way to the far cards (`in.blade.z`), so the two meet
  there. With `cardColour` alone near the camera the meadow read as dry
  olive.
- **Yellow and snowy tufts** keep their own texel's colour, from 0.4 of it
  at the root to 1.2 at the tip. Which tuft is green goes by slot
  (`grassSpriteGreen`), passed down in `atlasUV.y` (a blade has no atlas).
- **Each clump** is shifted warmer or cooler (`BladeClump::hue`), and each
  blade a little within it. **Dry blades** are straw from root to tip:
  2% of the blades in the lush patches, 15% in the thin ones.
- **Not the picture's mean:** the sprites' clear texels are light grey
  (0.72), not black, so `pictureMean` divided by its alpha comes out far
  too light. Tried first, it turned the yellow lawn white. `farGrassColour`
  uses it only as a ratio for the green cards, where it holds.

Contact sheet (test2 meadow and lawn bookmarks, view 50, LOD 1, reach 32,
1920×1080 with the world drawn at 1920×1080): the grass pass 0.89-0.91 ms
at eye level against 0.82-0.83 for "Curved plain", 0.48-0.53 against
0.44-0.47 looking down, 0.78-0.82 against 0.71-0.75 at the horizon. That
is 0.05-0.09 ms more, within the 0.1 ms the milestone allowed.

#### M2. Blade shapes drawn in Blender

Not meshes: profiles. In Blender, four to eight blade kinds drawn as
curves: width along the length, how it curls, the shape of the tip, and a
seed-head stalk. A script (M0) samples each at the segment count and writes
a small table (a uniform array or a 1D texture). The vertex stage picks a
kind per blade by hash and by clump. The game's blade stays a strip of 2 to
5 segments, so the cost is a table read.

**Done when:** the field shows several kinds of blade at eye level, in
screenshots (a table read per vertex costs nothing worth timing).

**Built (2026-11-22)** for the curved blades only. On by default
(`GrassTechniques::bladeShapes`, switch bit 1024); the bench preset
"Curved one kind" (`bladeShapes = 0`) is G3's single blade, to compare
with "Curved blades".

- **The curves, in Blender.** `tools/blender/blade_profiles.py` draws six
  kinds in the collection "M2 blade profiles" (live through the connector,
  or headless: `Blender -b --factory-startup --python tools/blender/blade_profiles.py`). Each kind is two Bezier curves: its
  **outline**, half its width along its length (1 = the game's blade
  width), drawn mirrored and wider than life; and its **spine**, how it
  curls seen from the side, with each point's tilt as the twist. Beside
  them, a preview strip of each kind as the game draws it at 5 and 2
  segments. The kinds: broad (wide, long pointed tip), fine (narrow, arched
  more), ribbon (curls over forward and down, half a turn of twist), blunt
  (short, round tip), spear (wide at the root, straight taper, a slight
  back bend) and seed stalk (a thin stem, a seed head from 0.66 up, 1.3
  tall). Their shares: 22, 28, 16, 12, 16 and 6 in 100.
- **The table.** The script samples each kind at 2, 3, 4 and 5 segments
  and writes `resources/shaders/webgpu/grassBladeShapes.wgsl`, a WGSL
  constant array (216 `vec4f`: for each kind, count and level, where the
  level stands along the blade, its half width, the curl ahead and down,
  their slopes for the normal and the twist), included by `grass.wgsl`.
  A level isn't at an even step: for each count a small search
  (dynamic programming over 200 points of the blade) puts the levels where
  a strip straight between them best keeps the outline and the curl, with
  a little weight on even spacing. So the blunt kind's last level is at
  0.94-0.98, a short round cap, and the stalk's 5-segment strip has levels
  at 0.68 and 0.76, either side of where its head swells. The tip is always
  one vertex, a point. The script reports any outline that turns back down
  or crosses the middle (it is read as a width at each height); a small
  overshoot from an automatic handle reads as flat.
- **In** `bladeVertex`**.** Half a clump's blades take the clump's main kind
  (`BladeClump::kind`, picked among all but the stalk), the rest any kind
  by its share, so each clump is a mix with one kind leading. A bare top's
  short grass keeps a quarter of its stalks; tufts keep all of theirs. The
  kind scales the height and replaces G3's taper (`1 - along^1.4`) with the
  table's width; its curl is added on top of the blade's Bezier, the way
  its tip leans (so it follows the clump's lean and the wind), and its
  twist turns the width about the upright, one way or the other per
  blade. The strip is still 2 to 5 segments: the cost is two table reads a
  vertex.
- **Colour (M1).** A stalk is flagged in `atlasUV.y` (+4; the flags are
  read as bits now). `bladeColour` gives its stem the body's colour a
  third of the way to straw, and its head a tan with a little pink
  (`bladeSeedHead`), lighter at the top; a yellow or snowy tuft's head is
  its own texel, warmed.

What the screenshots show (test2Tmp meadow and lawn eye-level bookmarks,
"Curved blades" against "Curved one kind", 1280×720, view 12):

- **The meadow** goes from one blade copied to a mix: broad blades among
  the fine ones, tips curling over, pale seed stalks standing out of the
  tufts.
- **The lawn** reads fuller and less combed: the curling and broad kinds
  break up the even rows of spikes.
- **Still to judge:** close to the camera the broad and spear blades show
  their flat facets, and the stalks' heads read as pale thin blades rather
  than seed heads at this distance. M6's seed-head models may be the
  better place for heads; the stalk kind is then a candidate to drop or
  thin.

#### M3. Light through the blades, a sheen

G4's second part, with L6's light through leaves. Looking toward the sun,
the blades between the eye and the sun glow at the tips, by how thin the
blade is there. A narrow highlight runs along each blade, from its rounded
normal (G3), where a real blade's waxy surface catches the sun.

**Done when:** from a bookmark facing the sun the tips glow and the field
is not flat; looking away from the sun, unchanged.

**Built (2026-11-22)** for the curved blades, in `grass.wgsl`'s
`bladeLight`, added to the lit colour in `shade` (`chunkFaces.wgsl`). On
by default (`GrassTechniques::bladeLight`, switch bit 2048, preset key
`bladeLight`, the bench panel's "Sun through the blades, sheen (M3)");
the bench preset "Curved no light" (`bladeLight = 0`) is M2's look, to
compare with "Curved blades".
Since 2026-11-23 also a menu setting, "Grass sun glow" (Settings,
Rendering, Grass; `grassSunGlow`), and `OURCRAFT_GRASS_SUN_GLOW=0|1` for
test runs, added to test whether M3 is behind the distant blinking (M8's
notes). Bug snapshots now record flowers, far cards and sun glow on a
"Grass:" line.

- **The sun's light** is its own function now, `sunColourAt` in
  `lighting.wgsl` (the colour `sunLight` used: less with little sky
  light, weaker with the sun low), so the glow takes the same light as
  the rest.
- **What the fragment stage gets.** A blade's rounded normal is flat per
  triangle (`out.normal`), which can't make a narrow line. So
  `bladeVertex` also passes it interpolated, with the blade's half width
  at that level (M2's table, or G3's taper), in the shells' place
  (`out.shell`), which a blade doesn't use.
- **Light through the blade:** a wide lobe toward the sun and a brighter
  core about it (`dot(-V, L)` to the 2.5th and 10th), more where the
  sun is behind the blade's face than edge on, scaled by how thin the
  blade is there (`(1 - halfWidth)^1.5`, from 0.08 at the widest) and
  faded out low down, where a blade stands in its clump's shade. Its
  colour is the blade's own hue, lighter and a little more yellow
  (`hue × (1.1, 1, 0.6) × sqrt(luma)`), times the sun's light and
  the shadow term.
- **The sheen:** a narrow Blinn-Phong lobe (exponent 90) on the
  interpolated rounded normal, with a waxy skin's Fresnel (F0 0.04 rising
  to grazing), the sun's colour a quarter of the way to the blade's hue.
  It is gone with the sun behind the eye (`smoothstep(-0.5, 0.2, dot(-V, L))`), so looking away nothing changes. It is faint next to the
  glow: it shows on blades that curl over and on thin edges.
- **Kept out of bloom:** each part is capped in luminance (glow 0.7,
  sheen 0.45), under what the bloom filter takes as bright; no halo shows
  around the field in the screenshots.
- **Weather:** both fade as the sky clouds over, `1 - overcast` (the
  weather's overcast, passed in `u.wet.w`, unused till now): no sun shines
  through a blade under cloud, rain or snow. Before that, snow weather
  (the sun at 0.2) still lit the tips green.

What the screenshots show (test2Tmp at 40,70,40, yaw 264 facing the
sun and 84 away, pitch -10, the sun about 11° up: the bench's day time
0.03 through a temporary `resources/grassBench.txt`, "Curved no light"
against "Curved blades", 1280×720, view 12):

- **Facing the sun** the field goes from a flat dark green to blades
  whose tips and thin edges glow yellow-green against darker bases, most
  toward the sun; 55% of the field's pixels change, the mean rises from
  79 to 86 (of 255). No bloom from the grass.
- **Facing away:** unchanged (1.2% of pixels differ, by 8 of 255 at most:
  run-to-run noise).
- **PSX look** (`OURCRAFT_PSX=2`): the glow survives the dither and
  snapping. **Snow weather:** unchanged against "Curved no light" (the
  mean the same; what differs is the falling snow).
- **Left for later:** the grass otherwise looks lit the same from every
  side; why, and what to do, is the lighting section's L7, which is left
  for later and needs work.
- **Still to judge:** the sheen barely reads at this distance; its
  strength (`bladeSheenStrength`) is the knob if it should show more.
  The broad blades' flat facets (M2's note) still show, lit by the flat
  normal; the glow doesn't hide them.

#### M4. Gusts that travel

G4's third part. Waves of wind roll across the field: a band of stronger
bend moving downwind, and the bent blades turn their lighter backs to the
camera, so the wave is seen as a brighter band. The wind's noise
(`bladeNoise`) is already moving; this makes it read. With the sway
setting off, still nothing moves (F6).

**Done when:** a gust is seen crossing the field from a fixed bookmark, in
a short recording (WGPU_SCREENSHOT_FRAME at several frames).

#### M5. The ground between the clumps

The checkerboard is a 4×4 Bayer dither over the top's texels, set to the
blades' cover (`bladeGroundShaded`). The replacement is a shade that follows
the clumps: darkest under a clump's middle (`bladeClumpAt` already finds
it), fading to the ground's own texture between them, in whole texels so it
stays on the blocks' grid, with no regular pattern. The same for the yellow
and snowy grounds.

**Done when:** looking down on the test2 meadow and lawn, no regular
pattern shows; at eye level the gaps between clumps read as shade, not as
the bright grass top.

**Built (2026-11-22)** in `grass.wgsl`'s `bladeGroundShadeOf`, called from
`shade` in `chunkFaces.wgsl` where the dither's `bladeGroundShaded` was.
On by default (`GrassTechniques::clumpShade`, switch bit 4096, preset key
`clumpShade`, the bench panel's "Ground shade by the clumps (M5)"); the
bench preset "Curved checkerboard" (`clumpShade = 0`) is the dither, to
compare with "Curved blades". It sits under the existing `groundShade`
switch: with that off there is no shade either way.

- **One shade per texel.** The top's texel (16 a block) is found from the
  fragment, and everything is worked out at its middle, so the shade is
  whole texels on the blocks' grid and stays put as the camera moves.
- **By the clumps.** `bladeClumpAt` at the texel's middle gives the
  nearest clump; the shade is darkest within 0.12 of the spacing from its
  middle and fades out by 0.4-0.6 of it (wider for the taller clumps,
  `clump.r.x`, which is what sets a clump's height in `bladeVertex`).
  Each texel moves that edge by its own hash (±0.08) and its darkness by a
  little (±0.03), so the blots are ragged and nothing repeats: the clumps'
  points are a jittered grid already.
- **How dark.** In linear light, times the cover: 0.45 darker between
  clumps (`bladeGroundGap`), so at eye level the gaps read as shade, and
  0.92 under a clump's middle (`bladeGroundUnder`). The dither's 0.5 on
  half its texels had looked strong because each texel was either-or; a
  smooth 0.5 in linear light is only about a fifth darker on the screen,
  so the first try (0.3 and 0.72 of a cover that topped out near 0.6)
  barely showed. The green ground is the roots' colour already, so it
  takes three quarters of that, or it goes black.
- **Litter hides the texture.** Under a clump the ground's own light and
  dark texels give way to its mean (0.6, `bladeGroundFlatten`), and 0.3
  between clumps (`bladeGroundFlattenGap`): the mean is the picture's
  (`pictureMean`), or the roots' colour where the tint took it. From
  above, the yellow top's texture repeats every block; flattened, the
  clumps' shade is the pattern you see.
- **Its own cover** (`bladeGroundClumpCover`), not `bladeGroundCover`'s:
  that one takes its lushness once per block and fades by the block's
  distance, steps the dither hid. A smooth shade showed every block's edge.
  Here the lushness is `bladePatch` at the texel and the fade is the
  texel's own distance. A bare top is covered whole; a tuft's block from
  its middle out to its edge, never under the bare tops' share (0.85), so
  no ring of bright ground shows around a tuft.
- **Any ground.** Green, yellow or snowy, it darkens and flattens toward its
  own colour; nothing is recoloured. The snow weather's cover comes after
  and whitens it as before.

What the screenshots show (test2Tmp at 40,70,40 and 179,70,-26, eye level
pitch -13.5 and looking down pitch -60, sun held at 0.444, 1280×720, view
12; the build before against the build after):

- **Looking down on the lawn** the checkerboard is gone: dark soil, darker
  in ragged blots under the clumps, and no regular pattern. With the blades
  hidden (a temporary preset, `bladeBands = 0`) the ground's mean in the
  same region fell from 128 (the dither) to 112 of 255, with the
  brightest tenth from 158 to 134.
- **Looking down on the meadow** the checkerboard in the corners has become
  a dark olive mottle between the blades.
- **At eye level** the lawn's gaps are brown shade, not the bright straw
  top; the meadow's are dark green.
- **The mesh clump (style 0) and the cards (style 2)** hide nearly all the
  ground at both bookmarks; where it shows, it is the same shade, with no
  seams or patterns.
- **Still to judge:** whether the meadow's ground is too dark looking
  down. The knobs are `bladeGroundGap` and the 0.75 for tinted ground.

#### M6. Flowers and seed heads as small models

Made in Blender (M0), each 10 to 40 triangles: a stem, two or three
crossed petals or a seed head on a card. Each is pictured at the blocks'
16 texels a block, with a few colours. They are scattered among the blades
by the same cells, a few a block at most and mostly in the patches,
instanced the way the bush was (one draw per model per band, the corners
from a table). They are the first real models in the meadow, so they come
with the outline's modeling lessons.

Where to start from: Quaternius's and Kenney's low-poly nature packs
(CC0) are near these budgets already; Sketchfab, itch.io and OpenGameArt
have more, under licences to read one by one. Their pictures still go
through the blocks' 16 texels a block. Poly Haven's and ambientCG's
photoreal assets are for reference and for baking, not to use as they are.
The outline's 19j has the sources and how to adapt them.

**Done when:** a meadow with flowers at eye level, in screenshots; then,
once they look right, one reading on a contact sheet: under 0.3 ms added at
reach 32.

**Built (2026-11-22).** On by default (`GrassTechniques::flowers`, switch
bit 8192, preset key `flowers`, the bench panel's "Flowers and seed heads
(M6)"); in the game Settings, Rendering, Grass, "Grass flowers" (saved as
`grassFlowers`, on by default; `OURCRAFT_GRASS_FLOWERS=0|1` holds it for
test runs). The bench preset "Curved no flowers" (`flowers = 0`) is M5's
look, to compare with "Curved blades". They are drawn wherever the grass's
cells are, whatever the grass style.

- **The models, in Blender.** `tools/blender/build_flowers.py` (live
  through the connector, or headless: `Blender -b --factory-startup --python tools/blender/build_flowers.py`) builds four kinds of crossed
  cards in the collection "M6 flowers", beside a block, and exports
  `resources/assets/models/flowerDaisy.glb`, `flowerButtercup.glb`,
  `flowerBellflower.glb` and `flowerSeedHead.glb`: a daisy (a stem, a flat
  head seen from above and its edge from the side, 5 quads, 10 triangles,
  0.59 tall), a buttercup (a forked stem, two cups, 8 quads), a purple
  bellflower (two spikes of three crossed cards, 6 quads) and a seed head
  (two nodding stalks in two bent segments with thin plumes, 12 quads,
  0.95 tall). Every card has vertices of its own, so `check_glb.py` finds
  every quad kept and none dropped.
- **The pictures** are grids of characters in the script, one per texel,
  painted into `resources/assets/textures/grassFlowers_atlas.png` (64×64,
  15 colours). A card is its picture's size in texels / 16, so every card
  is at the blocks' 16 texels a block. The atlas's alpha also says how a
  texel is coloured (M1's handling, `flowerColour`): 255 its own (petals,
  seeds), 191 foliage, which takes the grass of the tuft it stands in (M1's
  near green, or a yellow or snowy tuft's picture mean) with its own light
  and dark, 153 a dry stem, that grass halfway to straw. The game reads the
  atlas texel for texel (`textureLoad`, binding 25).
- **Drawn as the blades are, one draw per group.** In the game the models
  are block-model slots (`flowerDaisyModel` and on) whose corner rows go to
  the shader in `u.flowerKinds` (first row, quads, height). Each grass
  group (band and bare or tuft) draws its cells once more with `vs_flower`
  (`grass.wgsl`'s `flowerVertex`): a cell has 3 flower slots in every band
  (`grassFlowerSlots`), and each slot is one strip of its kind's quads, six
  vertices a quad, padded to the most quads of any kind (12). That is one
  draw per group instead of the bush's one per quad per band. Empty slots
  collapse in the vertex stage: 216 vertices a cell, most of them thrown
  away, in every cell out to the reach. Shadows in the nearest cascade, the
  depth prepass, the lit pass and the fragment count all draw them.
- **Where.** A slot has a flower by a slower noise than the blades'
  patches (patches of flowers a few blocks across), more in the lush
  patches, a few anywhere: about 0.03 a slot outside a patch and up to 0.4
  in one. Each patch has a main kind (a coarse 7-block grid with wandering
  edges), 60% of its flowers; seed heads are never a patch's main kind, a
  share of 6-20% (more where the grass is thin). On yellow grass only
  buttercups and seed heads, 0.6 as many; on snowy grass a quarter as many,
  seed heads only.
- **Each flower** is turned its own way (any angle, not the corner table's
  four turns), 0.85-1 of its size on a bare top and 1.1-1.3 in a tuft (to
  stand out of it), leans a little, and bends with the blades' gusts at its
  place plus a flutter of its own, more toward its top (`grassSwitchSway`:
  off, it stands still). It is lit as a plant's sprite (the sun as on the
  ground), matte.
- **The grass's reach, full size.** Flowers are drawn out to the grass's
  reach at full size, and toward its edge dissolve a texel of the atlas at
  a time as the blades give way (`bladeSpriteShare`, from 0.62 to 0.95 of
  the reach, by the cell's distance; `spriteDissolved` with the flower's
  `blade.y`). The first build thinned them by band (3, 2, 1 and no slots)
  and shrank each slot's flower away before its band ran out, so none
  popped; but the user saw them grow as the player walked forward, so the
  slots are the same in every band and nothing changes size.
- **The first try had faults**, fixed: seed heads as a patch's main kind
  outnumbered the flowers, and 3-texel plumes read as tan blobs (now 2
  wide); the material map's default (1, 0, 0) is roughness 0.09, which put
  blue and pink sky reflections on the petals.

What the screenshots show (test2Tmp meadow 40,70,40 and lawn 179,70,-26,
yaw 84, pitch -13.5 and -60, sun held at 0.444, clear weather, 1280×720,
view 12; with `OURCRAFT_GRASS_FLOWERS=0` to compare):

- **The meadow at eye level:** white daisies, purple spikes, buttercups and
  a few seed heads among the blades, in patches, with blocks of plain grass
  between; purple dots carry on into the middle distance. Daisies in the
  blades' shade read grey, as white does in shadow.
- **Looking down** the daisies read as daisies (white ray petals, a yellow
  middle) and the buttercups as yellow cups; the crossed side cards show
  as an X over a head.
- **The yellow lawn** has a few buttercups and no daisies; at the lawn
  bookmark looking down there are none in view, as that spot is out of the
  flower patches and its tall tufts hide what there is.
- **After the reach fix** (meadow, pitch -6): flowers at full size into
  the middle distance, purple and white specks across the far meadow.
- **Not seen yet:** a snowy biome (none at the test2 bookmarks); the
  reading the milestone allows (under 0.3 ms at reach 32), which waits for
  the user's go-ahead.

#### M7. Far cards made from the near grass

The card bush's atlas is photographic: the asset's clump pictures at about
470 texels a block (13 to 48 times the blocks' 16, by card), and its green
is not the blades'.
New cards come from the game's own grass: render a patch of curved blades
(M1's colours, M2's shapes) from a few sides, orthographic, with alpha, at
16 to 32 texels a block, into a card atlas. Either in Blender from the M2
profiles, or in the game by a bench mode that draws a patch to a texture.
The far cards (`grassBushFar.glb`) and, if kept, the near bush use it.

**Done when:** walking toward a field, no change in colour or shape is seen
where the blades take over from the cards, in screenshots; then one reading
on a contact sheet, as the far grass is on every screen.

**Built (2026-11-22)** in Blender, as the route quicker to get right: the
blades' code is short enough to copy into Python, and the pictures can be
looked at before the game is started. On by default
(`GrassTechniques::bladeCards`, switch bit 16384, preset key `bladeCards`,
the bench panel's "Far cards from the blades (M7)"); in the game Settings,
Rendering, Grass, "Grass far cards" (OLD|FROM THE BLADES, saved as
`grassFarCards`, on by default; `OURCRAFT_GRASS_FAR_CARDS=0|1` holds it for
test runs). The bench preset "Curved old far cards" (`bladeCards = 0`) is
the old look, to compare with "Curved blades". It only applies with curved
blades: the mesh clump and the card bush keep the old far cards, which
match their own near grass.

- **The pictures.** `tools/blender/build_far_cards.py` (live through the
  connector, or headless: `Blender -b --factory-startup --python tools/blender/build_far_cards.py`) builds a tuft of curved blades as
  `bladeVertex` does: the spot sequence, the pull toward a clump's middle,
  heights, leans and the Bezier, M2's kinds and curl from
  `grassBladeShapes.wgsl` (parsed, so a new table is picked up), and M1's
  colours from each tall-grass sprite's own texels (the `ourcraft` pack's
  `grass.png`, `yellowGrass.png`, `snowGrass.png`), the clump's hue and
  the blade's tint baked in. The colour is worked out four times between
  two of the table's levels, so it follows `bladeColour`'s smoothsteps as
  the fragment stage does. 16 blades a picture, 1.6 times as wide as near
  (the far band keeps 20-32 a tuft, widened by `sqrt(64 / kept)`), seen
  side on by an orthographic camera. Workbench renders the vertex colours
  flat to an EXR (linear, checked exact against a known colour) at 8 times
  the picture's size; each texel is opaque where blades cover more than
  0.35 of it, its colour their mean in linear light, and clear texels take
  the nearest opaque colour, so the mips don't pull in a grey edge.
- **What it writes.** Twelve 32×32 pictures, four tufts each in green,
  yellow and snowy, as block textures:
  `resources/assets/blocks/grassFarCards/<biome><n>.png`
  (`blocksLoader.cpp`'s texture names 147-158). Through the block texture
  array they get the sprites' mips, nearest sampler and PSX handling with
  no new binding. The cards: `resources/assets/models/grassFarCards.glb`,
  three crossed quads 60 degrees apart, 1.25 blocks wide and tall (the
  blades reach 0.83 up and 0.69 out for 98% of their points), so 25.6
  texels a block, square. A contact sheet of the pictures,
  `resources/assets/textures/grassFarCards_sheet.png`, for looking at.
- **Drawn in the far tuft's place, no rebake.** The chunks still bake
  `grassBushFar.glb`'s faces for each tall-grass block. With the switch on,
  `faceVertex` reads each of those faces' corners and UVs from the new
  model's rows instead (`u.grassFar.z` the far tuft's first row,
  `u.grassFar.w` the cards', `u.grassSwitches.w` their faces with their
  backs, from `setGrassFarCardModels`); faces past the cards' six collapse.
  So a preset or the setting switches it at once, and the P2 trimming, the
  fade before half-detail chunks and the shadows are unchanged. Each tuft's
  cards are turned by a hash of the block (`bladeCardTurned`, before the
  sway), each card takes one of its biome's four pictures by a hash
  (`bladeCardSlot`), and a card is marked `blade.w` 1.25 for the fragment
  stage.
- **Lit as a blade.** Taking the sun straight from above, as the sprites
  do, the cards were clearly darker than the blades with an afternoon
  sun: a curved blade takes it by its own normal turned to the sun and
  half way to upright (`sunFacing`). A blade card now takes it the same
  way by its face's normal, so with random turns the field averages what
  the blades do. `farGrassColour` and the root fade leave blade cards
  alone: their colour and dark roots are in the picture.
- **One green, near and far.** M1 eased a green blade's body to
  `cardColour` (the photographic bush's mean) toward the hand-over, only so
  it met the old cards; the far meadow read as a dry olive. With the blade
  cards drawn the body stays the near green to the end (`bladeColour`'s
  ease is 0), and the green pictures are made in it. With the switch off
  the ease is as before.

What the screenshots show (1280×720, view distance 12, sun held at 0.444,
clear weather; test2Tmp lawn and meadow bookmarks, and the same raised 6
blocks and looking down 12 degrees through a temporary
`resources/grassBench.txt`, since at eye level the field past the reach is
a few rows of pixels under the horizon):

- **The yellow lawn, raised.** Old: past the reach a flat rusty-orange
  band of blobs, a different colour from the golden blades. New: tufts of
  the blades' gold carry on to the horizon. Stepped forward 4 blocks at a
  time (four shots) the place where cards become blades isn't found.
- **The meadow, raised, facing the sun.** Old: yellow-olive blobs under
  the trees. New: green tufts with lit tips continuing the near blades;
  three steps forward show no seam. The yellow field beside it matches its
  blades too.
- **At eye level** (a walk west across the lawn, five frames): the far
  band continues the blades where the old one darkened to a brown strip,
  and the green field beyond the river keeps its colour.
- **PSX look** (`OURCRAFT_PSX=2`): the cards sit in its grain, no seams.
- View 12 was enough to show the far grass: the cards end at the Grass
  detail setting's distance or before half-detail chunks, not at the view
  distance.
- **Not seen yet:** a snowy biome (none at the test2 bookmarks; its
  pictures are on the contact sheet); shimmer in motion (stills can't show
  it; the mips are the sprites').
- **Knobs:** blades a picture (`BLADES`, 16: the far field shows a little
  more ground between tufts than the blades near), the width (`WIDEN`),
  the cut-out's threshold (`COVER`), the card size.

The contact sheet, the one reading the milestone allows ("Curved blades"
against "Curved old far cards", test2 meadow and lawn at eye level and
horizon, the looking-down views left out as they show no far grass; frames
1920×1080, view 50, LOD 1, Grass detail medium, reach 32, 120 GPU readings
a tile):

|                               | Old far cards | Blade cards  | Difference |
| ----------------------------- | ------------- | ------------ | ---------- |
| Lawn horizon: opaque pass     | 7.10 ms       | 7.06 ms      | -0.04      |
| Lawn horizon: shadow 2        | 5.19 ms       | 5.36 ms      | +0.18      |
| Lawn horizon: frame           | 12.35 ms      | 12.25 ms     | -0.10      |
| Lawn eye level: opaque pass   | 10.09 ms      | 10.18 ms     | +0.08      |
| Lawn eye level: shadow 2      | 5.48 ms       | 5.52 ms      | +0.04      |
| Lawn eye level: frame         | 15.50 ms      | 15.52 ms     | +0.02      |
| Grass pass (blades), all four | 0.97-1.13 ms  | 0.97-1.12 ms | none       |

- The far cards are chunk faces, so their cost is in the opaque pass and
  the shadow cascades, not the grass pass, which is unchanged.
- **Only the lawn's tiles compare.** Their faces match between the two
  presets (1.86M and 2.75-2.76M opaque, 4.93M and 5.46-5.47M in the far
  cascade). The meadow's don't: the first preset drew 2.07M opaque faces
  and 5.50M in the far cascade against the second's 1.92M and 5.20M, as
  chunks were still coming in at view 50, so its +0.37-0.42 ms frame is
  mostly a bigger scene. Two of the four old-card tiles and one of the new
  were flagged "scene moved".
- So the blade cards cost about what the old ones did: the opaque pass
  within 0.1 ms either way, the far shadow cascade up to 0.2 ms more (the
  cards are bigger, 1.25 blocks a side against 0.9 tall, though there are
  six faces drawn against ten), the frame within the readings' spread.

#### M8. Bands: curved blades near, cards beyond

G5 with M7's cards: curved blades out to 0.38 of the reach, where they
cost most per pixel, M7's cards beyond, dissolving into each other a texel
at a time as the bands do now. Then "Grass style" defaults to curved blades.

**Done when:** walking, no band's edge is seen; at reach 48 the grass costs
less than the card bush alone did (7.0-8.2 ms); one timed check at the
player's full-screen size, asked for first. This is also where the mesh
clump's place as the default (M0: about four times the curved blades'
grass pass) is settled against curved blades.

**Built (2026-11-22).** On by default in the curved style
(`GrassTechniques::bands`, `bandFrom`/`bandTo`; preset keys `bands`,
`bandFrom`, `bandTo`; the bench panel's "Bands: blades near, cards beyond
(M8)" with the two distances as sliders). In the game Settings, Rendering,
Grass, "Grass bands" (ALL BLADES|BLADES NEAR, saved as `grassBands`, on by
default); `OURCRAFT_GRASS_BANDS=0|1` holds it for test runs and
`OURCRAFT_GRASS_BAND_SPLIT=from,to` moves the hand-over (blocks). The
bench presets "Curved all blades" (`bands = 0`) and "Curved all blades
48" are the old layout, to set beside "Curved blades" and "Curved 48";
"Clump 48" is the mesh clump at the same reach. `OURCRAFT_GRASS_REACH`
holds the reach outside the bench, for test runs.

- **What moves.** A tuft's curved blades give way to M7's cards from 24
  to 29.5 blocks, a texel at a time on both sides as before
  (`bladeSpriteShare`, from `u.grassBands`), and the tufts' blade draws
  in the bands that start past the hand-over are skipped on the CPU
  (`groupDrawsBlades`): at reach 48 the two far bands' tufts. The
  hand-over is never later than the old one (0.62 to 0.95 of the reach),
  so at reach 32 it is 20 to 29.5 blocks (the old 20 to 30) and at reach
  24 nothing changes.
- **What stays.** The bare tops' short grass has no card to give way to,
  so it keeps its blades to the old hand-over (`bladeBareShare`); so do
  the ground's tint and M5's shade (under a tuft too: the ground shows
  between the cards' blades as it does between the curved blades') and
  M6's flowers (in a tuft too, standing among the cards). Nearer than 24
  blocks nothing differs from all blades: M1-M3's colours, shapes and
  light, M5's ground and M6's flowers are the same pixels.
- **Why blocks, not 0.38 of the reach.** At 0.26 to 0.38 of reach 48 (12
  to 18 blocks) the cards were plainly coarser than the blades they
  replaced: taller-looking strands, lighter and flatter, and fewer of the
  meadow's flowers showing through them. At 0.38 to 0.5 less so; at 0.5
  to 0.62 (24 to 30 blocks) close to all blades. A card's texel is 1/25.6
  of a block, about a pixel 30 blocks away at 1920x1080: nearer, it is
  bigger than the blades' detail, whatever the reach. So the split is a
  distance. It saves less than 0.38 would have (at reach 48 the far two
  bands' tufts, about a third of the tufts' blade vertices by area and
  count; at reach 32 nothing).
- **What the screenshots show** (1280x720, view 12, sun held at 0.444,
  clear weather, test2Tmp): walking west across the yellow lawn at eye
  level, reach 48, five frames, bands on and off can't be told apart.
  From 6 blocks up (pitch -12), the lawn and the meadow show no edge; set
  beside all blades, the field 30 to 45 blocks out is a shade lighter and
  flatter with bands, where all blades still had some blades among the
  cards: M7's cards are a little lighter than the blades they picture,
  and the bands move that difference from a 15-block blend to a 6-block
  one. Reach 32: the same pictures as all blades.

**The timed test (2026-11-23), the Meadow section's one.** A contact
sheet: "Curved 48" (banded), "Curved all blades 48", "Clump 48" and
"Cards 48", each from the six test2 bookmarks. Frames 1920x1080 full
screen (borderless), the world drawn at 1440x810 (render scale 75%, as
the budget's numbers were), vsync off and no cap, view 50, LOD 5, Grass
detail medium, grass shadows on, clear weather, `countFragments = 0`,
GPU timestamps; no tile flagged "scene moved", and each bookmark's cells
and opaque faces match across the four presets. In ms (eye level and
horizon; meadow / lawn):

|                                                              | Banded curved | All curved  | Mesh clump    | Card bush     |
| ------------------------------------------------------------ | ------------- | ----------- | ------------- | ------------- |
| Grass pass, eye level                                        | 0.92 / 0.92   | 0.99 / 0.98 | 5.07 / 4.67   | 8.24 / 7.37   |
| Grass pass, horizon                                          | 0.81 / 0.87   | 0.88 / 0.92 | 5.10 / 4.58   | 8.29 / 7.16   |
| Shadow 0 (near cascade, the near grass's shadows), eye level | 1.46 / 1.36   | 1.59 / 1.45 | 2.24 / 2.20   | 3.75 / 3.67   |
| Frame, eye level                                             | 8.76 / 8.45   | 9.04 / 8.65 | 13.15 / 12.45 | 16.81 / 15.53 |
| Frame, horizon                                               | 8.34 / 8.14   | 8.64 / 8.35 | 12.82 / 12.07 | 16.38 / 15.04 |
| Triangles (grass), eye level                                 | 527k / 478k   | 572k / 513k | 1.92M / 1.67M | 2.51M / 2.19M |

Looking down (60 or 30 tufts in view) every style is under 1.2 ms of
grass pass and the bands change nothing (no tuft is past 24 blocks).

- **Within budget, by far.** The card bush read 7.2-8.3 ms here, its
  budget's own 7.0-8.2. The banded curved style's grass pass is 0.8-0.9
  ms, a ninth of it; with the near cascade's shadows, 2.2-2.4 ms against
  the bush's 11-12.
- **What the bands buy at this split:** 0.05-0.07 ms of grass pass, 0.07-
  0.13 of shadow 0, 0.2-0.3 ms of frame, 7-8% of the grass's triangles.
  Small, as expected: only the tufts past 30 blocks lose their blades,
  and they had few left. 0.38 of the reach would have saved more, but
  showed (above).
- **The mesh clump** costs 5.5 times the banded blades' grass pass (4.6-
  5.1 ms) and 4 ms more frame. Under the budget too, but it reads as a
  mown lawn (M0), and the blades have had M1-M7's work.
- The opaque pass reads higher with the curved styles (3.2-3.6 ms against
  the bush's 1.4-1.9 with the same faces) and the far cascade too: likely
  the GPU's clock under a lighter load (see the bench's notes); the
  frame, which holds all of it, is the fair comparison.
- **At the player's 75 Hz:** the banded style's frame (8.1-8.8 ms) is well
  under the 13.3 ms of a refresh, the card bush's (15-17 ms) is not.

**Recommendation.** Keep curved blades as the default grass style
(`grassStyleV2` = 1), with the bands on: within budget at reach 48 with
room for M4 and M9, and the best looking. Keep the mesh clump (style 0)
as an option only, not the default. The bands' split could come nearer
if M7's cards are made to match the blades closer up (darker and finer,
or more texels a block); that is where most of the bands' saving would
be, but at 0.9 ms there is no need now.

**Built, rolled back, then brought back (2026-11-23).** The bands were built (on by
default in the curved style, a "Grass bands" setting, bench presets) and
timed, then taken out over the problem below. The whole change is kept
as a patch outside the repo, at
`~/Library/Application Support/Claude/side-session-notes/local_fdb2ad3f-e458-45a5-9c1a-bb63c45f06fb/m8-rolled-back.patch`
(that folder can be cleared, so it may not last). It applies to the M7
commit and also holds the timed test's table and recommendation.

**Open problem: distant blinking.** Seen at bug snapshot
`bugSnapshots/2026-11-23_13-55-53` (test2Tmp, `OURCRAFT_SPAWN=60,79,0 OURCRAFT_LOOK=209.7,-16.1`, 12:57, clear). It shows only once the game
has run a few seconds, standing still:

- The far grass cards blink, as if drawn and then gone.
- In the distance, the shadows of the house and the trees flick between
  two positions, back and forth.
- Close by, nothing blinks.
- **Turning grass sway off stops the far grass blinking.** With sway on it
  comes back. The house and tree shadows still blink with sway off.
- The snapshot's build (Nov 22 22:34) has no bands setting, so the
  problem is likely in M7 as committed, not only in M8.

Tried, none of which fixed it:

1. **Two far shadow maps with a fade.** The far cascade is drawn again

   only now and then (the sun moving 0.2°, every 60 frames, or the player
   moving 8 blocks). It got a second map, and the shadows faded from the
   older map to the newer over 36 frames. Watching a test run, the user saw
   the grass look fixed (that run had sway off) but the house and tree
   shadows still blinked. With sway on in the user's own game, the grass
   blinked again.

2. **The far cards' detail level picked by distance.** The guess was that

   sway shears a far card (its top moves, its foot doesn't). That changes
   which mip level the texture derivatives pick, flipping a card between
   its sharp blades and the next level's filled-in blob. Picking the level
   from distance alone made no measurable difference with sway on.

3. **The shadow grid turned about a point near the player.** The shadow

   maps' light space turned about the world origin, so as the sun moved,
   the texel grid slid across the world by the angle times the player's
   distance from the origin. That is about 0.35 blocks a far redraw at the
   snapshot, roughly half a far-map texel. Pivoting on a 16-block grid near
   the player made no measurable difference either.

What was measured: frames in a row at the snapshot spot, with the sun
moving at the world clock's speed. A test-only `OURCRAFT_DAY_SPEED` let
`OURCRAFT_DAY_TIME` run on from 0.29; it was rolled back too.

- With sway off, the ground at the house's foot gets lighter and darker
  by turns every 3 frames or so, as the sun moves one way. In mean
  brightness over that patch: 100 102 100 101 97 99 98 99 95 94 95 92 90 91
  92 94 90.
- The tree canopies' edges and the ground under the trees change too.
- None of the three changes moved the counts of changing pixels.
- The far map was redrawn 34 times in about 700 frames (about every 20
  frames at the test's frame rate).
- The house is about 25-35 blocks away: cascade 1 or its blend into the
  far cascade (36-44 blocks), not only the far map. So the far map alone is
  likely not the cause.

Still to check:

- Whether the blink keeps time with the far map's redraws or with each
  frame's cascade 1 matrix (`sunCascadeMatrix`, refit every frame as the
  sun turns).
- What sway changes for the far cards besides their shape. They are
  chunk faces, so perhaps their shadow-pass casting or their normals
  (`animatedCorner`, `sunFacing`).
- Whether holding the time (`OURCRAFT_DAY_TIME`) stops it all, which would
  pin it on the sun's movement.

**2026-11-23, rolling back M8 didn't stop it; M3's switch didn't either.**
Two more fixes for the house and tree shadows:

- Another agent's: each cascade's box held on a world point and re-snapped
  only when the camera moved a texel. It didn't work for the user, and was
  taken out (kept as `other-agent-shadow-grid.patch` in this session's
  scratchpad).
- Then the sun the shadow maps are drawn from was held still and moved on
  in steps of 0.25° (`renderer.cpp`, `shadowSun`;
  `OURCRAFT_SHADOW_SUN_STEP=0` for the old every-frame sun). The idea: a
  map's grid of texels turns with the sun, so while it followed the sun
  every frame the grid slid across the world and a shadow's edge rode
  with it and snapped back a texel.

Checked with frames, not timing. `OURCRAFT_DAY_TIME=0.29+` now starts the
clock there and lets the sun move. At the snapshot spot, 121 frames (every
second frame) were saved and each pixel counted when it changed and came
back two frames later. At view 24 (frames 500-740) and view 50 (frames
1500-1740, about 20 s in), with the old sun and the stepped one, **the
house and the ground under the trees didn't flick.** What flicks is:

- the swaying grass
- the undersides of the tree canopies (the leaves wander on sines,
  `animatedCorner`, so their shadow on themselves moves)
- the cobwebs on the roof

The two suns gave the same counts. So the problem wasn't reproduced. Next:
a short screen recording from the user, to see what moves.

**The recording found it: the far shadow map's redraws.** The user's 10 s
recording (`bugSnapshots/2026-11-23_13-55-53/`, view 50, 1724x1080 at 60
fps) was cut into frames with Blender. The house, the trees and the sand
under them changed together on 6 frames, 51 apart (0.85 s; 110, 161, 212,
263, 315, 366), and were still between. A difference picture of one such
frame showed every shadow edge on the house and under the trees moved
one step. That is the far cascade being drawn again: past 44 blocks ahead
(and blended in from 36), every shadow comes from that map. At view 50 it
is about 714 blocks across on 1024 texels, 0.7 blocks a texel, and each
redraw (a sun step, or every 60 frames) turns its grid with the sun, so
every far edge snaps by up to a texel at once. At view 24 the texels are
half that and the house in the test was nearer, which is why the runs
above missed it.

The fix: before each far redraw, the map is copied
(`wgpuWorld.cpp`, `farBeforeTexture`, binding 26, one more 1024 depth
map), and the far shadows fade from the copy to the new map over 0.5 s
(`lighting.wgsl`, `farShadow`; the uniforms `farShadowBefore` and
`farShadowFade`). They slide over instead of jumping. Far pixels sample
both maps only during a fade. `OURCRAFT_FAR_SHADOW_FADE=<seconds>` for
test runs; 0 snaps as before. The stepped shadow sun stays: it keeps
cascades 0 and 1 still between steps.

Checked by frames at the snapshot spot (view 50, 1920x1080, the sun
running, frames 1500-1650; saving every frame slows the game to 6 fps,
but the sun and the fade both run on the clock). Under the trees, the
change at a redraw's 99.5th percentile pixel:

- **Fade off:** about 30 levels in one frame (43 at most).
- **Fade on:** split over two frames, about 20-24 each (25 at most).

At 6 fps the half-second fade is only 3 frames; at 75 fps it is about 37,
so each frame moves by roughly 1/37 of the old jump. The shadows still
shift up to most of a block each redraw, now eased in place of snapped.
If that still shows as a slow wobble, a longer fade (up to the 0.85 s
between redraws) or a 2048 far map would halve it.

**The user still saw it, so it was rolled back.** A `shadow-rollback`
branch in a separate worktree (`../ourCraft-rollback`) was built at 1 day
back (552cd17) and at 11-13 (6cc9edc, before the kept far map). On 11-13
the far shadows of the trees and the house were still jumping against the
swaying grass. Up close, where the blades draw and the near maps shade
them, it didn't happen. So it isn't the grass work or the kept far map:
it's how the far map is read.

**Blended shadow texels.** The shadow sampler compared each tap against
one texel (nearest, as GL's `GL_NEAREST`), so a shadow edge could only
move in whole texels, about 0.7 blocks in the far map at view 50. It is
now linear (`wgpuWorld.cpp`, `ensureShadowResources`): each tap blends
the test of the four texels around it, and an edge moves smoothly as the
sun or the map's grid shifts. `OURCRAFT_SHADOW_FILTER=0` for nearest.
Same runs as above, the 99.5th percentile change under the trees at each
redraw (about 10 between redraws, from the swaying grass):

|                  | Fade off                           | Fade on                            |
| ---------------- | ---------------------------------- | ---------------------------------- |
| Nearest (before) | about 30 in one frame (43 at most) | 20-24 over two frames              |
| Blended          | about 19 in one frame (23 at most) | 12-14 over two frames (15 at most) |

At the small house the largest change went from 88 to 43. The user still
saw it. So the middle cascade now reaches 96 blocks ahead, not 44
(`renderer.cpp`, `middleEnd`; the shader reads it from `u.farShadow.y`,
its blend, 15% of it, from `.z`; `OURCRAFT_SHADOW_MIDDLE_END=44` for the old
reach). The house and the trees nearby are then in a 2048 map at about a
seventh of a block a texel, as the blades' shadows always were. Not yet
checked by a run: the user's game was open.

**It looked better, but near shadows jittered too** (second recording,
`bugSnapshots/2026-11-23_13-55-53/2026-11-23 19-12-23.mov`, a close view of
yellow grass under a tree). Every 51 frames (0.85 s, the 0.25 degree sun
step) the whole patch of sunlit grass 5-15 blocks out changed at once,
twice the usual change; between steps it hardly changed. The user's
reading: each sun step recalculates the shadows, and with the grass
swaying they land somewhere quite different, so they snap instead of
moving smoothly. The cause: the maps' light space turned about the
world's origin, about a hundred blocks off, so a quarter-degree step slid
the near map's grid about 0.4 blocks near the player, many of its texels;
every thin blade shadow landed on other texels at once.

The fix (`renderer.cpp`): the light space turns about `shadowPivot`, a
point near the player (on a 16-block grid, moved once they are 24 blocks
from it), and the near and middle maps follow the sun every frame again;
only the far map keeps the steps and the fade. Near the player the grid
then slides about as little as the shadows themselves move.
`OURCRAFT_SHADOW_PIVOT=0` for the world's origin. Checked at 61,78,-1
(the recording's spot was cut off), the same kind of 150-frame run: the
change per frame in the near grass, the middle grass and the stones stayed
flat (medians 1.0, 0.7, 0.4), with no repeating jump. One frame changed
more, and evenly over the whole picture: the exposure, not a shadow.

**Buildings and trees fixed (the user, 2026-11-23); the far cards not.**
"With sway on, a very noticeable rapid lighting change on the far cards;
sway off reduces it, but it is still there." Tried: the tall-grass sprites
and far cards reading their shadow from the top of their block, as the
blades do (so swaying cards don't shade each other in the middle map).
No measurable difference, so taken out again.

A test clock for this: `OURCRAFT_FIXED_STEP=<seconds>` (`glfwMain.cpp`)
moves the game, the sway (`Lighting::animationTime`) and the far map's
fade on by exactly that much each frame, so frames saved while the game
crawls play like the real frame rate. `OURCRAFT_GRASS_SWAY=0|1` holds the
sway setting for test runs. At the first snapshot spot with a 1/75 s step,
sway on, 150 frames: in the far meadow 0.5% of pixels change by more than
20 levels a frame, 0.04% blink out and back, and the meadow's mean
brightness moves under 0.1 a frame. Not reproduced there. (The bug
snapshot's Time line is the world's clock, not `OURCRAFT_DAY_TIME`.)
Next: a recording and a bug snapshot (Command+F2) of the far cards from
the user, for the spot and settings.

**The far cards lit by the time of day.** The user's recording
(`bugSnapshots/2026-11-23_19-46-04`, sway on, shadows off didn't help, the
old sprite cards don't do it): the flicker is card by card over the middle
and near meadow, the pale tips brightening and dimming from frame to
frame; the meadow's mean brightness holds still. The M7 cards were lit by
their face's normal, from their swaying corners (`animatedCorner`), for
the sun, the edges' coverage (`dotNV`) and the G-buffer normal; the old
sprite cards by straight up. At the user's request (no lighting that
follows the sway until the wind is done properly), a far card's normal is
now one for them all by the time of day (`chunkFaces.wgsl`,
`farCardNormal`): straight up leaned toward the sun's side by 2/pi, the
curved blades' average, so they still match where the blades hand over.
At the snapshot spot with the 75 fps test clock and sway on, the old and
new cards measure the same (the flicker isn't caught by these runs), so
it is for the user to judge.

**Fixed, with grass shadows off (the user, 2026-11-23). Grass shadows
should stay off.** With them on, the swaying grass is drawn into the shadow
maps and the far grass still flickers. "Grass shadows" (F4) is now off by
default (`renderSettings.h`, and the bench presets' default), its hint says
to leave it off, and the menu shows a warning while it is on. What was
learnt is the shader effects outline's section 20.

**M8 can come back without a rewrite.** Its patch (path above) holds only
the bands; the shadow attempts are in its roadmap text alone. Against this
code a three-way apply leaves six conflicts, each just M8's addition beside
another at the same spot (the bands' setting beside "Grass sun glow", its
uniform beside the far shadow ones). Keeping both resolves them; the
uniform block grows to 2064 bytes.

**Brought back (2026-11-23).** At the user's request M8 was merged back
onto the shadow fixes as described just above: the "Grass bands" setting
(on by default, BLADES NEAR), the bench presets and the
`OURCRAFT_GRASS_BANDS`, `OURCRAFT_GRASS_BAND_SPLIT` and
`OURCRAFT_GRASS_REACH` overrides are all in again. Grass shadows stay off.

**Steady blade count (2026-11-24).** The user saw grass growing right in
front of them as they walked. Not M8: G3's curved blades thinned with
distance (`curvedCount`, 64 to 48 to 32 to 20 a tuft, 80 to 12 a bare top,
falling steadily from the camera out), so every cell within about 23
blocks (reach 32) gained blades as the player walked toward it, each
growing up from the ground (`partial`). The straight blades and the
flowers had already been made to keep one count at every distance for
this reason (M6's "the user saw them grow"); the curved blades never were.
Now a cell keeps the nearest band's count at every distance
(`GrassTechniques::steadyBlades`, `grassSwitchSteadyBlades`; the bands
still drop segments). On by default; the "Grass blade count" setting
(STEADY | THIN FAR) switches back, the bench has a "Steady blade count"
flag and a `steady` preset key, and `OURCRAFT_GRASS_STEADY=0|1` holds it
for test runs. It draws more blades in the middle and far bands (the
tufts only out to the M8 hand-over, the bare tops to 0.95 of the reach);
what that costs is not timed yet.

**The far grass painted on the ground (2026-11-24).** From up high the
grass ended in a ring: a bare top's short blades go by 0.95 of the reach
(about 30 blocks at reach 32), past that the grass blocks showed their
plain picture, and the far cards (on tufts only, to 128 blocks at Grass
detail medium) stand upright, so from above they hardly cover the ground.
Now, as the blades give way (`bladeBareShare`), a grass top is painted with
what they look like from afar, out to the view distance, with no geometry
(`grass.wgsl`'s `farPaintShare` and `farPaintColour`, called from
`shade`; `GrassTechniques::farPaint`, switch bit 65536):

- Per texel, on the blocks' grid: the clump standing there
  (`bladeClumpAt`) in a blade's colours body to tip (green tops the plain
  green tuft's, yellow and snowy their picture's), its warmer or cooler
  shift, some dry straw, and between clumps the dark ground under them.
  Where a pixel covers more than about a texel the pattern gives way to its
  mean, which would otherwise shimmer.
- Matched to the blades by measuring: from the bench with a temporary
  "paint everywhere" shader and two presets (paint only, blades only), the
  same views' mean colour. From above a field of blades is far darker than
  its blades' colours (about 0.4 of the paint at first, in linear light,
  with twice the spread), since most of what is seen is blades in the shade
  of others; so each texel sees a blade somewhere from a sunlit tip down
  into the clump, and the whole is scaled down. Green fields read warmer
  than their colours. Last read: lawn from a hill, paint 115,95,54 against
  blades 109,95,60 (sRGB means); meadow looking down 67,72,34 against
  78,81,40.
- Looking across a field the blades' sunlit sides are what is seen: with
  the shade from above alone, the far yellow plain from the hill at
  61,77,-1 read dark as soil against bright blades. The shade gives way as
  the view flattens (`farPaintSteep`, `farPaintFlat`).
- Lit as the far cards are (`farCardNormal`).
- On by default; the "Grass painted far" setting switches it off, the bench
  has a flag, a `farPaint` preset key and a built-in "Curved unpainted",
  and `OURCRAFT_GRASS_FAR_PAINT=0|1` holds it for test runs. New bench
  bookmarks for it: "Meadow from above", "Lawn from above" (50 blocks up)
  and "Lawn from a hill" (20 up). Its cost is not timed; it adds only work
  per pixel of grass top.

Seen (1920x1080, test2Tmp, clear weather held but the HUD says cloudy):
from 50 blocks over the lawn the grass now runs on into the fog with no
ring and no seam where the blades end; from 20 blocks up the hand-over
doesn't show; at eye level on the lawn nothing changes (the far ground is
behind the blades); from the hill the far plains are the near blades' tan.

The user then found the paint among the blade bands didn't look right
beside the blades, and asked for grass with height instead: it now starts
only past them (`farPaintShare` from 0.95 of the reach), and the turf below
takes its place when on.

**The turf: grass as tall as the blades to the horizon (2026-11-24).** The
user wanted more bands past the blades stretching to the horizon, reading
as the same height as the blades, and blending so no band is seen to
change as the player walks. Shells from the chunks' grass tops
(`grass.wgsl`'s `vs_turf`, `turfStrand`, `fs_turf`, `fs_turfDepth`;
`GrassTechniques::turf`, switch bit 131072):

- **What is drawn.** Every grass top open to the air (flag `bladeGroundFlag`,
  full-detail tops and half-detail ones, orientation 2 or 84) is copied
  into its own range when its chunk is baked (`turfChunks`), and drawn
  again as seven layers above the top, up to a tuft blade's height (1.25)
  on a tuft's block and a short blade's (0.6) on a bare one. One indirect
  draw a chunk, past where the turf starts; a chunk wholly past 100 blocks
  draws every other layer (`turfFarFirstVertex`), the even ones having thinned
  out from 64 to 96 blocks a strand at a time, never the top. Every visible
  chunk draws it: at the largest view it runs to the horizon.
- **Strands.** Each layer is cut to strands a texel across on the world's
  grid (so two blocks' strands meet with no seam at the block's edge), as
  tall as a blade there would be: the clumps the blades grow in
  (`bladeClumpAt`), thick in a clump and fewer between, and the patches.
  Their colours root to tip are a blade's, with the same straw and hue
  shifts; lit as the far cards are (`farCardNormal`). Where a pixel covers
  several texels a strand is a square of 2 to 16 of them, so it doesn't
  sparkle.
- **Blending.** The turf comes in strand by strand where the blades leave
  piece by piece, by the same distance: on a bare top as its blades go
  (`bladeBareShare`, 0.62 to 0.95 of the reach), on a tuft as its far card
  goes (`u.grassFar`, faceVertex's texel dissolve). The far cards stay: with
  them off (the first try) the tall tufts from 24 blocks on were turf, and
  the middle distance looked flatter and lighter than the grass. The
  flowers carry on too: each of the blades' flower slots (the same chance,
  kind and height, `turfFlower`) is a head four texels across in the turf,
  coming in as the real flowers go.
- **Matched by measuring.** The same view at the user's snapshot spot
  (60,79,1, 1920x1080) with the blades drawn out to 120 blocks (turf, cards
  and bands off) against the turf drawn from 5 blocks (reach 8, cards off),
  row means across the meadow. The turf came out about 25% lighter near and
  8% lighter and warmer 30 to 50 blocks out: it lacked the shade between
  the blades and their sides. Now it darkens toward its foot
  (`turfDeepShade`) and takes a measured tint (`turfMatch`); 30 to 50
  blocks out it is within about 3% (rows 600 to 680: turf 123-128,
  139-141, 88-99 against blades 118-128, 134-140, 86-104).
- **Seen** (1920x1080, test2Tmp): walking down the snapshot hill, the
  meadow runs on to the horizon with no ring and nothing moving with the
  player; from 50 blocks over the lawn and from 20 up, grass to the fog
  with no ring; along the river's steps each grass block's turf ends in a
  ragged fringe at its edge. The user's picture of a lone grass block in
  the path with a rim of another green (at the snapshot spot): the same
  with turf and paint off. The path is a sixteenth lower, so the grass
  block's side shows its green strip, in the picture's own green, while
  the top is darkened under the blades (`grassGroundTint`,
  `bladeGroundClumpCover`). Not the turf's or the paint's; still open.
- **Cost, not timed.** The HUD read FPS 44 from 50 blocks over the lawn
  (170 thousand turf tops drawn) and 49 from 20 up (179 thousand), against
  60 before; at the snapshot spot 29 thousand. Ways down if a timed run
  says so: fewer layers far out, or the turf only past the far cards.
- On by default with the curved blades; the "Grass turf" setting switches
  it off (then the paint, then bare ground past the blades), the bench has
  a "Turf to the horizon" flag, a `turf` preset key and a built-in "Curved
  no turf", and `OURCRAFT_GRASS_TURF=0|1` holds it for test runs.

**The turf walked down the view (2026-11-24).** The user, hovering at
60.2,78.5,1.25 in test2Tmp and moving back and forth: the turf's bands were
clearly visible, the far turf had artifacts as they moved, and its depth
was off. Seen in the same run (1920x1080): looking across the field each
layer broke into wide dashes and the layers read as separate sheets.
Two causes:

- A strand's size came from the pixel's larger footprint, which across a
  field is its size down the screen, many texels: the strands became
  squares a block wide, dashes on screen. Now the size comes from the
  pixel's size across the screen.
- Edge on, the view crosses the layers far apart (a tuft's layers are 0.18
  apart, so about 1.8 blocks across the ground at 6 degrees): each layer
  showed strands a block or two from the last one's, so no strand was a
  column. Now each layer's texel walks the view down to the next layer
  (`turfStrand`, up to `turfSteps` strands, keeping to the block and half a
  block round it) and takes the first strand tall enough there: columns,
  with the right depth. Looking down the walk is one step, as before.
  With the walk every chunk draws four layers (each walking two down): the
  same look as seven. The flowers' noise is read only where a slot's flower
  could be. Colour measured again as before (rows 600 to 680: turf 122-129,
  142-145, 91-100 against blades 118-128, 134-140, 86-104), `turfMatch`
  lowered for the strands' tips the walk finds. In the user's run, three
  frames in a row moving back show no dashes and nothing jumping.
  Cost, not timed: the HUD read FPS 60 (the cap) at the user's spot and 32
  from 50 blocks over the lawn (44 before the walk, 60 before the turf),
  the same with four layers as seven.

**Far flowers that blinked (2026-11-25).** The user, the same hover back
and forth: the far flowers blinked. Two causes, seen in six frames in a row
flying back (1920x1080):

- A head showed in a pixel only on the layer whose height it reached, so
  as the layer in front of a pixel changed with the view, the head came and
  went. Now each layer finds a head where the view crosses the head's
  height under it (`turfFlower`, along the walk's heading, the cells that
  stretch crosses), so every layer finds the same heads in the same places,
  drawn in front of the strands as the blades' flowers stand out of them.
- A far head is a part of a pixel: it took the whole pixel it fell in. Now
  it mixes in by how much of the pixel it covers (the pixel's box on the
  layer from the screen derivatives, `TurfPixel`), twice that share
  (`turfFlowerStandOut`) to keep them as plain as the blades' flowers.
  Measured in the meadow rows 560 to 640 (flower-coloured pixels still there,
  within a pixel, the next frame): about 65% before, about 77% now, with more
  of them shown. What is left is the turf's own shimmer: strands under a
  pixel wide, with no temporal anti-aliasing in the renderer.

The rim the user saw round a lone grass block in the path was not the
block's side: it is the grass's edge laid on the path beside it
(`Chunk::bake`'s decals, `grassDecal/`), in the picture's own green while
the grass top beside it is darkened under the grass. Now the decals take
the same tint and about the top edge's shade (`grassDecalTint`, flag
`grassDecalFlag` from orientations 88-91), and the patch reads as one.

**The PSX cells averaged (2026-11-25).** Asked about anti-aliasing, blur or
depth of field for the far turf's shimmer, the options were: temporal
anti-aliasing (the real fix, the most work, a risk of ghosting), a blur on
the far grass alone, depth of field (a look, and it hides the shimmer
without taking it away) and, found on the way, the PSX look's cells. That
look draws the picture on a 240-line grid by reading the one 1080p pixel
in each cell's middle (`post.wgsl`'s `psxCellUv`): a cell is 4.5 pixels
across, so that is one sample in about twenty, and a strand or a flower
thinner than a cell is hit or missed as the view moves. The user chose
that first. Now each cell is the average of the pixels under it
(`psxCellAverage`), weighted by 1 / (1 + brightness) so a speck of sun does
not light a cell. It still has the blocky cells and the dither. It is
skipped while a screen effect blurs or moves the picture, because those
effects already read around the cell. It is on by default: the setting
"PSX pixels: ONE SAMPLE|AVERAGED" (`psxAverage`), the bench flag
`psxAverage`, and `OURCRAFT_PSX_AVERAGE=0|1`. Measured with the hover run at
the user's spot with the PSX look forced on (`OURCRAFT_PSX=2`), frames
630-643 at 1920x1080, rows 520-640:

- mean change frame to frame: 10.3 before, 6.7 after
- pixels changing more than 40: 5.9% before, 1.8% after
- pixels changing more than 80: 0.99% before, 0.14% after
- far flower pixels still there the next frame: 81% before, 89% after,
  though fainter, since each flower is a share of its cell

It does nothing with the PSX look off. The user's PSX setting is "in snow",
so in clear weather the 1080p picture shimmers as before (mean change 13.2,
9.3% of pixels changing more than 40, flowers 96% steady on the same run).
That picture needs temporal anti-aliasing.

**Temporal anti-aliasing (2026-11-25).** Built next, for the picture
without the PSX look (`taa.wgsl`):

- **Jitter.** The projection moves by a fraction of a target pixel each
  frame (Halton 2, 3, eight frames), for every pass that draws the world.
- **Resolve.** After the AO is applied and before the bloom is added, the
  resolve blends the HDR color with the history, each pixel taking 0.1 of
  this frame. The history is read where the pixel's surface was last
  frame: the nearest depth in the pixel's 3x3, taken back through the
  unjittered matrices and the camera's step, in doubles. It is read with
  Catmull-Rom, then clipped to the 3x3's mean ±1.25 of its spread, in
  YCoCg. Colours are weighted by 1 / (1 + brightness after the exposure).
- **Copy.** The result goes back onto the HDR color, sharpened by 0.5
  against its four neighbours and kept inside their range so edges get no
  halo. The history itself stays unsharpened.
- **Motion.** Only the camera moves things. Blades in the wind, creatures
  and water have no motion of their own and rely on the clip.

The first version reprojected through the jittered matrix. A still camera
then read its history a different fraction of a pixel away each frame, and
the picture went soft. Reprojecting through the unjittered matrices fixed
that, and the sharpen gave back most of the texture detail.

It is skipped with the PSX look, whose cells are averaged instead. A step
of more than 16 blocks in a frame starts the history again. It is on by
default: the setting "Temporal AA: OFF|ON" (`taa`), the bench flag `taa`
and `OURCRAFT_TAA=0|1`. `OURCRAFT_TAA_BLEND` and `OURCRAFT_TAA_SHARPEN`
tune it.

Measured with the same hover run at 1920x1080, PSX look off, rows 520-640,
frames 630-643, flying back:

|                              | Off   | TAA, sharpen 0.5 | TAA, no sharpen |
| ---------------------------- | ----- | ---------------- | --------------- |
| Mean change frame to frame   | 13.2  | 6.8              | 5.4             |
| Pixels changing more than 40 | 9.3%  | 2.1%             | 1.4%            |
| Pixels changing more than 80 | 1.57% | 0.40%            | 0.21%           |

Far flower pixels stay 97% steady, against 96% without. In the zoomed
crops (trees, the house's corner, the held item, the near blades) nothing
leaves a trail. The far leaves and the far meadow are smoother than
without.

Its cost, timed at the user's spot standing still: full screen 1920x1080,
view 50, no vsync or frame cap, 1500 frames after 3600 of warm-up.

- **GPU timestamps:** the resolve and the copy together take 0.51 ms
  (±0.003).
- **Frame times:** 19.92 and 19.91 ms off, 20.40 and 20.37 ms on. That is
  +0.47 ms, about 2.4% of the frame.

At this load the frame is about 20 ms either way, so about 50 fps on the
75 Hz screen with or without it.

The GPU timer took at most 48 passes a frame. The exposure's and the
bloom's levels used them up before the TAA, so the TAA, part of the AO
and the bloom's last passes went uncounted. It takes 64 now. With
everything counted, the AO reads 0.67 ms (0.35 before) and the bloom 0.50
(0.40). Earlier sheets' "ao" and "bloom" columns were short by that much.

**Still pixels (2026-11-25, snapshot `2026-11-25_04-36-38`).** The user
saw jitter at the crosshair with the depth of field off: the far hill's
steps behind it (51,79,-9, yaw 85.2, pitch -0.7, clear). They pulsed with
the TAA on and held still with it off. A line thinner than a pixel is
missed by every pixel round it in some of the jitter's eight frames; the
clip then dropped it from the history, and it came back with the next
frame that hit it. Now each pixel's G-buffer normal carries a tag in w
(`movesByItself`): grass and leaves in the wind, blades, the bush and
flowers, water, creatures and the held item. The history's alpha keeps the
3x3's nearest depth. Where nothing in the 3x3 is tagged, the surface has
moved under a tenth of a pixel (fading out by half a pixel), and last
frame's depth there matches (2%, plus the 3x3's spread of depths, at most
a quarter), the history is not clipped and takes 0.04 of each frame, so
the eight frames average. A block placed or broken changes the depth and
the clip comes back at once. While rain or snow falls (their streaks are
in the HDR color over untagged surfaces) it is off. `OURCRAFT_TAA_STILL`
sets the share (0: as before).

At the snapshot's spot, still, 1920x1080, depth of field off, eight frames
from frame 3000, the band behind the crosshair (x 900-1040, y 525-560):

|                              | TAA off | TAA before | TAA now |
| ---------------------------- | ------- | ---------- | ------- |
| Mean change frame to frame   | 0.05    | 2.05       | 0.65    |
| Pixels changing more than 10 | 0%      | 2.6%       | 0.02%   |
| Largest change               | 2       | 53         | 18      |

Moving the camera more than half a pixel a frame takes the same path as
before. Not timed: it reads the 3x3's normals and one history texel more.

**Depth of field (2026-11-25).** A gather bokeh after Sterna's "Practical
Gather-based Bokeh Depth of Field" (GPU Zen), written for the game in
`dof.wgsl`. The user chose "autofocus, far always soft" over a fixed far
blur and over a full-range autofocus.

How it works:

- **Focus.** A 1x1 texture eases toward the depth at the crosshair. It
  takes nine reads round it, averaged in log distance, and settles in
  about a quarter of a second. It stays between 2 and 32 blocks, so the far
  turf and the horizon stay soft even when the player looks straight at
  them. The sky at the crosshair counts as 32.
- **Circle of confusion, far field only.** Sharp out to three times the
  focus (and at least 48 blocks past it: 96 blocks at the farthest focus),
  fully blurred at three times that (288 blocks), the sky fully blurred.
  The first version started at 1.5 times the focus (48 blocks) and was
  full at 144; trees 70 to 90 blocks off came out plainly blurred (the
  user's snapshot `2026-11-25_03-36-34`), so it was pushed out and the
  widest blur cut from 10 to 8 pixels at 1080 lines. Nothing nearer than
  the focus blurs: the first version had a near field too (blurred nearer than half the focus), and the user
  had it taken out. Anything nearer than 1.5 blocks (the hand, the held
  item) is left alone.
- **Half-size passes:**
  - prepare: the colour times its CoC, and the CoC, each the 2x2's mean
    (smooth as the picture moves under it).
  - gather: a 48-tap disc, as wide as the texel's own CoC. Each tap is
    weighted by its own CoC, so nothing in focus bleeds into the blur.
  - fill: a 1-2-1 tent over the 3x3's blurred texels, to fill the gaps
    between the taps.
- **Composite.** At full size, blended premultiplied over the HDR color,
  read bilinear from the four nearest half-size texels that are blurred
  (in-focus texels hold no colour and are left out). The blur is shown
  whole where it is 3 pixels wide or more, fading to the sharp picture from
  1 pixel, by the larger of the pixel's own CoC and the half-size CoC round
  it; in-focus pixels are never touched.
- **After the TAA, each pixel judged by the nearest depth in its 3x3.**
  The depth carries the TAA's jitter. The first version ran after the TAA
  on each pixel's own depth: on an outline against something far behind
  (the hill against the sky) the pixel flipped between sharp and blurred
  each frame (snapshot `bugSnapshots/2026-11-25_03-27-27`). It was then
  moved before the TAA, but the blur still moved a little with the jitter
  and the TAA could not average that inside a blur: it holds its history to
  the colours round each pixel, which are all alike there. Far pixels at
  the crosshair pulsed with the jitter's eight frames, about 8 levels up
  and down (snapshots `2026-11-25_04-07-50`, `04-08-03`, `04-08-11`). Now
  it runs after the TAA again, on the TAA's steady picture, and the
  composite takes the nearest depth in the 3x3, which the jitter (under
  half a pixel) does not change: the near side of an outline stays sharp,
  steadily.
- **The outline against the blur (snapshot `2026-11-25_03-35-29`).** Three
  things kept a far hill's outline against the sky jittering after the
  move: the fill took the 3x3's largest colour (the sky grew into the hill
  in half-size blocks), the composite weighted the texels by how alike
  their CoC was to the pixel's (a hard half-size staircase), and it let in
  in-focus texels, which hold black (a dark fringe). All three moved with
  the TAA's jitter. Now the tent fill and plain bilinear blend described
  above.
- **Blocks in the blur (snapshot `2026-11-25_03-55-50`).** Still the far
  hills showed hard rectangles and half-size staircases. Two causes: the
  prepare took each 2x2's smallest CoC (outlines snapped to a 2-pixel grid,
  stepping as the camera turned), and the composite blended by the CoC
  itself, so a pixel with CoC 0.3 was 70% the sharp picture and the blocks'
  outlines showed through, with a step wherever the CoC changed. Now the
  2x2 mean and the blend described above: the far hills are one smooth
  blur.

The widest blur is 8 pixels at 1080 lines (`OURCRAFT_DOF_RADIUS`),
`OURCRAFT_DOF_FOCUS` moves the 32-block cap, and
`OURCRAFT_DOF_RAMP=<share>,<blocks>,<multiple>` (3,48,3) moves the ramp. It is on by default: the
setting "Depth of field: OFF|ON" (`depthOfField`), the bench flag `dof`
and `OURCRAFT_DOF=0|1`.

At the snapshot's spot (0,72,0, yaw 272.8, pitch 13.4, clear, 1920x1080),
eight frames in a row after the far hills had loaded: the mean change frame
to frame is 1.03 with the depth of field and 1.10 without, and in the top
half (the hills and the sky) 0.28 and 0.42. The far mountain is soft and
its outline holds still; the near hill stays sharp. (That was the first
version's ramp.)

With the ramp pushed out and the outline fixes, still camera, 1920x1080:
at `03-35-29`'s spot (yaw 305, pitch 9.9) the far mountain band
(x 0-900, y 520-720) changes 0.99 a frame with the depth of field and 1.03
without; at `03-36-34`'s spot (60,79,1, yaw 243.8) the trees are nearly as
sharp as with it off, and the band they sit in changes 0.18 against 0.18.

After the blocks fix, same frame size: at `03-55-50`'s spot (51,79,-11,
yaw 346.6, pitch 0.8) the horizon band (y 450-650) changes 0.93 a frame
with the depth of field and 1.02 without. Turning steadily 2 pixels a frame
at the screen's middle (`OURCRAFT_LOOK_TURN=0.1486`, each frame compared
with the one before shifted back by the turn, x 760-1160, y 480-620), what
is left changes 1.67 with it and 1.89 without (pixels off by more than 10:
1.03% and 1.76%). The depth of field adds no flicker, still or turning.

That was measured on a world not yet loaded past about 100 blocks. With
the far hills loaded (frames 2985-2996, still, 1920x1080), at
`04-07-50`'s spot (51,79,-11, yaw 0.8, pitch -2.2, the crosshair on the
far ground's edge) the horizon band (y 420-620) changed 1.08 a frame with
the depth of field before the TAA, 0.80 after it, and 1.20 with it off; the
pulsing pixels by the crosshair are gone. At `03-27-27`'s spot (y 300-800)
it changes 0.646 against 0.644 off (more than 25 levels: 0.13% and 0.11%),
and at `04-08-03`'s and `04-08-11`'s 0.79 against 1.09 and 0.59 against
0.92.

**Jitter at the crosshair with it on (snapshot `2026-11-25_05-30-29`).**
The crosshair on a row of trees just past the sharp range (61,79,1, yaw
220.3, pitch 0.3, clear; the focus at its 32-block cap). Two causes, each
measured as the share of pixels round the crosshair (x 880-1040, y
480-600) whose change reverses by more than 10 levels from one frame to
the next, nine frames from 3000 at 1920x1080:

- **The sky's blur over the trees' outlines.** The composite blended by the
  larger of the pixel's CoC and the half-size CoC round it, so a leaf a few
  hundredths past the sharp range beside the sky (CoC 1) took the sky's
  blur whole, in some frames and not others. Now by the pixel's own CoC
  alone: what is in front covers the blur behind it. 3.10% to 1.80%.
- **Trunks and leaves thinner than a pixel.** The nearest depth in the 3x3
  held a thick outline still, but a thin trunk was in the 3x3 every other
  frame of the jitter, and the blur over it went on and off. The TAA's
  resolve now writes a second target, the 3x3's nearest depth smoothed over
  the frames (a log of the distance, carried with the camera's motion, a
  fifth of each frame's; half where something moves by itself). The
  prepare and the composite judge the blur by it while the TAA runs, by the
  depth as before without it. 1.80% to 1.22%; with the depth of field off,
  1.01%. The trees on the left and the far hills on the right are as
  steady as with it off (0.16% and 0.02%, against 0.15% and 0.01%).

**The blur catching up after a quick turn (snapshot `2026-11-25_06-47-23`).**
A flick from yaw 180 to the far hills (54,79,0, yaw 35, pitch 1.8; the
crosshair on the sky) left the hills sharp for about 25 frames before
they blurred. The focus was not it (with the TAA off, the blur was right
on the first frame). It was the smoothed depth. Turning, the world slides
behind the hand, and the ground coming out from behind it carried the
hand's depth (half a block) and then gave it up at a fifth a frame. The
hills had passed behind the hand during the flick. Now nothing is carried
where last frame's nearest depth at that spot was under a quarter of the
surface's own depth then, and a pixel moving 2 to 16 pixels a frame takes
more of this frame's depth, all of it from 16. The horizon's sharpness
(mean green step between neighbours, x 300-1700, y 490-600) on the first
frame after the flick is 0.76, the same as with the TAA off and as when
settled (0.71); it was 1.93. Round the crosshair at the `05-52-05` spot
(60,79,1, yaw 220.8, pitch -10.3, sway on) nothing changed: 0.10% before
and after.

`OURCRAFT_LOOK_FROM="yaw,pitch,frame,frames"` scripts such a flick: the
held view starts there and eases to `OURCRAFT_LOOK`'s over `frames` play
frames from `frame`.

The first version (with the near field) cost 0.87 ms of GPU time and
0.82 ms a frame at the user's spot at 1920x1080. It has two passes fewer
now; not timed again.

#### M9. Grass that parts where the player walks

S4's trampled grass with curved blades: a small buffer of the player's
(and creatures') recent footsteps, read by the vertex stage, bends blades
away from a step and lets them rise again over a few seconds.

**Done when:** walking through a meadow leaves a parted trail that
recovers.

#### Not taking

- **The asset's meshes in the game.** As shown above: 140 million triangles
  a frame at reach 48. They are reference and source for pictures, not
  geometry.
- **Photographic pictures on near blades.** About 30 times the blocks'
  texel density, the same clash the card atlas has. The pictures go through
  the game's 16 texels a block.
- **Geometry Nodes as the game's grass.** The asset scatters its clumps
  with Geometry Nodes in Blender. That is an editor tool; in the game the
  vertex stage plays that part (G3), and Blender only previews it.
- **Decimating the asset's meshes.** Blender's Decimate turns thin blade
  strips into shards. Rebuild (retopology), bake or trace instead.
- **Other block games' resource packs.** Usually copyrighted.

### Performance: what the grass and LOD work left

Drafted 2026-11-19, after the grass optimisations above (the tufts' sixteen
copies, the bush's card budget, the Grass detail setting, the far cards'
fade) and the three LOD fixes (the seam, half-detail light, the height and
tint: `lodSeamOpening`, the light kept in empty half-detail blocks, and
`halfDetailY` in [`chunk.cpp`](../src/gameLayer/rendering/chunk.cpp)).
Most items were seen or measured during that work; P4 and P10 are from
reading the code and are marked so. P8, P1, P2, P3 and P5 are built;
the rest are not. Revised the same day
after a review, which corrected P1's cause, P3's target, P2's method and
P6's fault. What was learnt is worked example 18 in
[`shader-effects-learning-outline.md`](shader-effects-learning-outline.md).

**Order:** P8 first, so every later number says what it depends on; then
G1, and only then P2, and re-measure (P3 waits on that count); P1; the rest
as their numbers say. P8, G1, P2, P3, P1 and P5 are built; P3 found the
half-detail faces were mostly caves and closed them, P1 that half-detail
water's bed was unlit, P5 that the bush's bare tops are most of the grass
pass at the game's reach. LOD strength 1 and view distance 50 are the defaults
(`renderSettings.h`), so P2 is the default settings' win. G1 goes before P2
because the grass is meant to become a project of its own: G1 unties the
techniques, which is where that project's seams are, while P1, P3 and P10
are about chunk LOD and water, which a grass project will not have.

| #   | Milestone                                           | Depends on              | Type            |
| --- | --------------------------------------------------- | ----------------------- | --------------- |
| P1  | Water in half-detail chunks                         |                         | Fix             |
| P2  | Far tufts out of the vertex stage                   | P8                      | Speed           |
| P3  | Fewer half-detail faces, if the count still says so | P2's re-count           | Speed           |
| P4  | Grass cells culled on the GPU (from reading)        | P8's CPU column         | Speed, learning |
| P5  | Bare-top copies by band                             | P8's lawn               | Speed           |
| P6  | The bush's hand-off by Grass detail                 |                         | Speed, look     |
| P7  | Less overdraw on the cards                          | P2, P5; ordered with P4 | Speed           |
| P8  | The bench holds the world's settings                |                         | Bench           |
| P9  | Walking checks                                      |                         | Check           |
| P10 | Grass on a short full-detail range (from reading)   |                         | Fix             |

#### P1. Water in half-detail chunks

**Seen:** `test2` from 110 blocks up at LOD strength 5, against 0: past
where half detail begins (8 chunks) the river is flat and pale, with no
glints, and a one-block stream across the sand is gone altogether.

**Why, from the code:**

- Its surface corners, flow and shore bits are baked at full detail only
  (`lod == 0` in `blockBakeLogicForTransparentBlocks`), so it is a flat lid
  with no waves to catch the sun and no foam.
- The downsample (`chunkLod1`) keeps the commonest type of the eight blocks,
  so a one-wide stream in sand becomes sand.
- **Not the depth peel.** Half-detail water is left out of the peel
  (`c->currentLod != 0` in `wgpuWorld.cpp`'s draw list), but the opaque
  depth is copied into the peel's depth texture every frame, with or
  without a peel, for exactly this water. Tried: with half-detail water put
  in the peel, the same `test2` shot looked the same.

**Options:** keep a cell water when its top layer has water (streams
survive, a block wide at half detail); give half-detail water the waves'
normals and shore bits without the corner heights. Since `halfDetailY`,
half-detail water is drawn a block low too, and should be checked against
the shore.

**Done when:** `test2`'s river and streams at LOD 5 read as at LOD 0 from 110
blocks up and from the ground.

**Built (2026-11-21).** Compared at LOD 0 and LOD 5 from the meadow (P2's
spot) 110 blocks up, and over a lake with ice floes at x 345, z -60, from
110 up and from 45 up looking along the water.

- **The real cause of the dark, flat water: the bed under it was unlit.**
  Made transparent, half-detail water showed a smooth slate-blue bed where
  full detail shows grey gravel. A half-detail block that isn't air took
  its light from `results` in the downsample, which hold the types alone,
  so it was always none; the bed's top face takes its light from the block
  over it, the water. Now water, leaves and glass take their eight blocks'
  brightest light, as an empty half-detail block already did. (Leaves too:
  the ground under far trees was lit by nothing. Compared, the far forest
  looks the same.)
- **The shore's foam:** the shore bits are baked on half-detail water's tops
  too (from the half-detail blocks around), and `shoreFoam` measures in
  blocks over a face two blocks a side (`halfDetailFlag`, flag bit 11).
- **The long waves:** half-detail water's top moves by the same vertex waves
  as full detail's, and sits as far (0.08) under its block's top.
- **The depth:** a half-detail cell is two blocks tall, so a river a block
  deep was drawn two deep. The bake works out how much deeper it is drawn
  than it is, over the cell's four columns, in half blocks, and the shader
  takes that much off the water the ray crosses (`halfDetailExcessShift`).
  It mattered less than the light; kept because it is right.
- **Streams:** a half-detail cell is water when at least two of its four
  columns have water with air over it at their surface. Air, not "not
  solid": the first version counted water under ice, and the lake's ice
  floes, not opaque, all turned to water at half detail.

From 110 up the half-detail river is now the same pale, see-through blue as
LOD 0's, with its foam along the banks; the lake and its ice match too, and
from 45 up. **The stream rule is unproven on** `test2`**:** a scan of its saved
chunks found no one-block stream across sand, only a gully stream, which
the old commonest-block rule already kept, so with and without the rule look
alike there. The view from above doesn't repeat to the byte from run to run
on water (P3), so all of this was judged by eye, at two and three times.

**Not done:** the flow direction at half detail (`test2`'s rivers are still
water, so nothing to see) and half-detail water in the depth peel (tried
before, no difference).

**Far trees popping at the detail switch (2026-11-25, snapshots
`2026-11-25_15-11-12` and `15-11-18`).** Walking back and forth between
54.34,78.50,-3.89 and 59.60,78.50,0.59 (crossing from chunk 3,-1 to 3,0)
swapped the red trees about 8 chunks out between full and half detail on
every crossing. Their caps went from see-through to solid, some floated
over stumps, and hay bales came and went. Two causes, two changes:

- **No give in the switch.** A chunk went to half detail as soon as it was
  more than 8 chunks away (LOD strength 5) and came back as soon as it was
  not. Now a full-detail chunk goes only past 9, and a half-detail one
  comes back only within 8 (`determineLodLevel`, which now takes the
  chunk's current detail). Crossing one chunk edge moves every chunk's
  distance by at most one, so a walk back and forth over it flips nothing.
- **Trees lost at half detail.** Each 2x2x2 cell took its commonest block, so
  a trunk a block wide lost to the leaves round it and to the ground, and a
  bale on the grass lost to the grass. Now a log anywhere in the cell wins,
  then a hay bale (`chunk.cpp`, the "update lod" block). The half-detail
  trees keep their trunks up to the caps.

Judged by eye at 1920x1080 with `OURCRAFT_WALK` between the two spots: the
tree row shows the same detail at both ends, against LOD off. A chunk still
changes detail once when it passes 9 chunks walking away (or 8 walking
back); the half-detail grove is still one merged red mass on trunks.
`OURCRAFT_WALK="x0,y0,z0,x1,y1,z1,frame,frames"` puts the player on the line
between two points from play frame `frame`, `frames` frames a leg, back and
forth, hovering: a walk that repeats frame for frame.

#### P2. Far tufts out of the vertex stage

The far cards now fade out and collapse to a point in `faceVertex`, which
saves their fragments and shadows but not their vertex launches: twelve
faces a tuft, four corners each, in every full-detail chunk.

**Here:** each chunk's opaque faces are already sorted by shape id
(`arangeData`, called from `Chunk::bake`), and the far bush's rows are the
highest of anything baked into a chunk, so the tufts are already the last
faces of each chunk's range. Keep their count per chunk, and assert that
ordering where the count is taken (a model added after `grassBushFar.glb`
would break it). A chunk wholly past the far cards' end (`u.grassFar.y`)
draws `faceCount` less that count, and one across it draws them all; the
shadow cascades take the same shortened draws. No rebaking as the player
walks.

**Measure on both worlds.** On `debug-grass` (a tuft on every grass block)
the opaque pass read 3.5 ms at eye level and 5.1 at the horizon at LOD
strength 1 after the fade; that is the worst case. Time `test2` too, or the
gain will read larger than players will see.

**Done when:** the opaque pass and the faces drawn at LOD 1 are here, before
and after, on `debug-grass` and `test2`, with the picture unchanged.

**Built (2026-11-21).** `setChunkFaces` counts the faces at the end of a
chunk's range with the tuft flag (bit 26 of the face's third int,
`tallGrassFlag`), and checks that no tuft comes before that run: if one
does (a model baked after `grassBushFar.glb`), the chunk keeps all its faces
and the game says so once. `render` draws a chunk without them when its
nearest block corner is more than a block past `u.grassFar.y`, or with the
far cards switched off (G1), in the camera's pass and every cascade alike.
Nothing is rebaked as the player walks. The bench's `trimTufts` field turns
it off; the built-in "Cards untrimmed" is the before.

The TSV gained the half-detail faces, the tuft faces left out, and each
cascade's faces in its last drawing, the numbers the clock can't move.

**Measured** at LOD 1, view 50, medium, reach 22, 960×540, eye level;
`debug-grass` from the built-in bookmark, `test2` from a meadow at chunk
(2, 2) (eye 40.5, 71, 40.5, the same yaw and pitches as the built-ins).
Before → after:

|                        | debug-grass    | test2 meadow     |
| ---------------------- | -------------- | ---------------- |
| opaque faces (camera)  | 2.07M → 567k   | 3.74M → 3.32M    |
| far cascade faces      | 6.93M → 1.63M  | 9.13M → 7.97M    |
| cascades 0 and 1 faces | unchanged      | unchanged        |
| opaque pass            | 5.24 → 2.61 ms | 9.11 → 8.64 ms   |
| far cascade, a redraw  | 7.10 → 2.44 ms | 8.68 → 7.63 ms   |
| frame                  | 9.63 → 8.23 ms | 18.38 → 17.89 ms |

- **The picture is unchanged:** in both worlds the "Cards" tiles of all
  three bookmarks are the "Cards untrimmed" ones to the byte.
- **On** `debug-grass` **the gain is larger than the times say.** The lighter
  frame lowers the GPU's clock: passes the trim doesn't touch read 1.5×
  slower after it (grass 0.50 → 0.77, bloom 0.21 → 0.30, sun 0.26 → 0.40
  ms), as do cascades 0 and 1, whose faces didn't change. Read the faces.
- **On** `test2` **the clock holds** (the untouched passes read the same before
  and after), so its numbers stand as read: half a millisecond of an
  18 ms frame. A real world has far fewer tufts than `debug-grass`: 411k of
  its 3.74M faces, against 1.5M of 2.07M.

**Found on the way: the bench now holds the weather (clear).** The world's
weather is kept in `clock.bin` and moves on from run to run, and with it
every pixel, through the light and the exposure (by up to 17 of 255). The
first sheets compared tiles from different weathers and differed
everywhere; with it held, the same tile from two runs is the same to the
byte again. G1's `grass.wgsl` check passed because its two runs were close
enough in the world's time to share a weather. `OURCRAFT_WEATHER` still
wins over the bench.

#### P3. Fewer half-detail faces, if the count still says so

**Re-counted after P2 (2026-11-21), and the count says so.** The estimate
below was `debug-grass`'s, before P2. Measured now (the TSV's half-detail
faces, at the P2 bookmarks): on `debug-grass` 200k of 567k camera faces are
half detail (35%); on `test2`'s meadow 1.63M of 3.32M (49%). And on `test2`
the far cascade draws 7.97M faces, more than twice the camera's, most of
them the same far chunks: whatever cuts half-detail faces cuts them twice.

At LOD strength 1 and view distance 50 `debug-grass` draws 1.97 million
opaque faces, at LOD 5 353 thousand. Solved together (about 64% of the
visible chunks are half detail at LOD 1, nearly all at LOD 5) they give
about 2,200 faces a full-detail chunk and 100 a half-detail one: half-detail
faces are only about 150 thousand, 7% of the LOD 1 total. The rest are
full-detail faces, mostly tufts, which is P2's target. So first log the
faces drawn by LOD (the "last frame" line has one total), re-count after
P2, and only then choose: greedy meshing of half-detail chunks (merging
coplanar faces of one texture into rectangles: they are far, flat and lit
per face), or a third level, 4×4×4, farther out. Either must keep the LOD
seam fixes (`lodSeamOpening`, `halfDetailY`) working.

**Done when:** the faces by LOD and the opaque and far-cascade times at LOD 1
are here after P2, and, if built, after; the seam still shows nothing from
the ground or from above.

**Found first: most half-detail faces were caves.** Before choosing, a
temporary count in the bake (since removed) took every loaded half-detail
chunk of `test2` at LOD 1 (4,988 chunks, 5.23M faces) and worked out what
each option would leave: greedy meshing 1.85M rectangles (same texture,
light, AO and flags; 1.25M on texture alone), a 4×4×4 level 1.14M faces.
But 4.37M of the 5.23M (83%) had no light at all, sky or block: the walls,
floors and ceilings of caves. A half-detail block is air only when all
eight of its blocks are, so any cave two blocks wide stays open, and was
drawn whole under the hills, out of sight. `debug-grass`, flat and solid,
has none, which is why the estimate above missed them.

**Built (2026-11-21): dark air is solid at half detail.** In `Chunk::bake`
(`darkAir`): a half-detail air block that no light reaches, in every one of
its eight blocks (an empty half-detail block keeps their brightest light),
hides the faces next to it as a solid block would. Where dark air meets lit
air (a cave goes dark about fifteen blocks in from its mouth) it gets a face
of its own (`blockBakeLogicForLodCaps`): in the commonest solid around it,
lit by the open block in front, so a cave seen from afar is closed about as
dark as the walls before it. The LOD seam (`lodSeamOpening`) treats a dark
full-detail block as closed too. Water is never dark air, so the sea floor
stays. `OURCRAFT_LOD_DARK_AIR=0` turns it off.

**Measured** on `test2`'s meadow (P2's bookmarks, view 50, medium,
960×540), eye level, before → after:

|                       | LOD 1          | LOD 5          |
| --------------------- | -------------- | -------------- |
| opaque faces (camera) | 3.32M → 2.07M  | 2.19M → 750k   |
| of them half detail   | 1.63M → 374k   | 2.00M → 561k   |
| far cascade faces     | 7.97M → 5.50M  | 4.71M → 1.70M  |
| opaque pass           | 8.74 → 4.95 ms | 4.80 → 0.79 ms |
| far cascade, a redraw | 7.79 → 5.07 ms | 4.29 → 0.44 ms |
| frame                 | 17.9 → 14.5 ms | 14.5 → 10.7 ms |

Every loaded half-detail chunk together, at LOD 5: 6.28M faces → 1.67M (the
327k unlit ones left are mostly the sea floor). The passes it doesn't touch
read the same before and after (sun 0.26, bloom 0.20 ms), so the clock held
and these times stand as read; only the view from above at LOD 5 shows it
starting to drop. The opaque pass falls further than the faces at LOD 5,
which suggests the caves cost more per face than the surface (they were
drawn behind it, each failing the depth test late); not measured further.

**The picture:** the four meadow views (eye level, horizon, behind, from
180 blocks up) at both strengths. From the ground, under 650 pixels a tile
differ, by at most 17 levels; a second run of the final build matched the
first to the byte there. From above, 51k pixels differ, 43k of them by
under 4 levels, the rest the water's sparkle; but two runs of the same
build differ as much there (48k pixels), so that view doesn't repeat from
run to run (likely the far cascade, redrawn only now and then) and can't be
compared to the byte. Crops at four times show no difference, no hole and
no seam.

**Its limit:** dark air is judged from the light alone. A player inside a
cave whose tunnel runs on, dark, into half detail (16 chunks away at LOD 1,
8 at LOD 5) would see through where it crosses, since dark meets dark there
and no cap is made. Rare in a straight line that long; if it shows, the fix
is to keep a chunk's dark air open while the camera is underground.

**Not built: greedy meshing and a 4×4×4 level.** Counted again with dark
air solid (the same temporary count): the lit half-detail faces, 1.34M at
LOD 1, would go to 0.98M by greedy meshing (27% fewer, and it needs a face
size in the face data and the fragment shader's per-block lookups taught to
span it), or 0.32M by a 4×4×4 level (a coarser look). At LOD 1 half-detail
faces are now 18% of the camera's, at LOD 5 75%: so at LOD 5, the strength
players use, a third level farther out is the next step if the faces need
cutting again.

#### P4. Grass cells culled on the GPU (from reading)

Every frame `grassCellsInView` (`renderer.cpp`) walks every grass cell
within reach, about 7,000 at reach 48 on `debug-grass` and growing with the
square of the reach, tests each against the view and sorts it into the six
groups. Not measured: the bench records GPU pass times only, and the
temporary timer round `wgpuWorld::render` (0.25 to 0.36 ms) did not include
it. P8 adds a CPU column; time it there first. If it matters, a compute pass
can do the cull, the bands and the compaction and write `drawIndirect`
arguments (this Mac has `IndirectFirstInstance` and `MultiDrawIndirect`).
It pairs with G3, where the same pass would make the blades once for the
shadow, prepass and colour passes.

**Done when:** the CPU time of the grass's cells is here at reach 22 and 48,
and, if built, against the compute pass's GPU time.

**Measured (2026-11-19), with P8's CPU column:** "cpu grass cells" on
`debug-grass` at 960×540, the camera held, view 50, LOD 1, medium: 0.010 ms
at reach 22 ("Cards", 519 cells in view at eye level) and 0.026 ms at reach
48 ("Cards 48", 2224), spread 0.001; looking down 0.009 and 0.021. The whole
of `wgpuWorld::render`'s recording is 0.85 to 0.87 ms. With the camera still,
`collectGrassCells` keeps its cells, so this is `grassCellsInView` alone.
Walking adds up to four chunks' `findGrassCells` a frame, not timed here
(P9). At these numbers the CPU cull is not worth moving; the compute pass is
only worth building for G3's blades, made once for every pass.

#### P5. Bare-top copies by band

A bare grass top draws sixteen copies of the bush (`clumpTiles`) in every
band. The card budget thins each copy's cards, but the copies stay sixteen
out to the edge of the reach. `debug-grass` has three bare cells, so the
bench has never measured this; `test2`'s lawns are mostly bare tops. Fewer,
wider copies in the outer band (four, or one), dissolving between as the
cards do.

**Done when:** a `test2` lawn view (P8) shows its time before and after, with
no ring where the copies change.

**Built (2026-11-21).** First P8's third part, so the bench has the lawn
(see P8). Then: between 0.62 and 0.72 of the reach (`grassWideFrom`,
`grassWideTo`) a bare top's sixteen copies give way to four, two by two at
the block's quarters and 1.5 times as wide (`wideScale`), so they overlap
as the sixteen do: half a block apart against a third. The sixteen
dissolve out as the four dissolve in, a texel at a time
(`spriteDissolved`, the share multiplied into the cards' own `gone`). So
that only the cells in the hand-over draw both, the grass has a fourth
band, from 0.72 of the reach (`grassBandStart`): the bands that start
before 0.72 draw the sixteen, those that end after 0.62 the four, from
their own instance base (`grassWideInstanceBase`, 1 << 26). The new band
counts as far for G1's band masks (`grassBandBit`), and its tufts keep the
far band's segments and cards. One wide set, not a single copy: the four
are already 1.5 times as wide, and a single copy three times as wide would
be a different clump.

The bench's `wideCopies` field turns it off; the built-in "Cards 16
copies" and "Cards 48 16 copies" are the before. With it off the tiles are
the build before P5's to the byte (the meadow's three, against the same
preset's tiles from that build), so the fourth band alone changes nothing.

**Measured** on `test2`'s meadow and lawn (the built-in bookmarks: the
lawn at 179.5, 71, -25.5, looking west over a plain of bare tops and
tufts), view 50, LOD 1, medium, 960×540. Grass pass, before → after:

|                                | reach 22       | reach 48 (the game's) |
| ------------------------------ | -------------- | --------------------- |
| meadow, eye level              | 2.02 → 1.56 ms | 10.54 → 8.91 ms       |
| meadow, horizon                | 1.53 → 1.21 ms | 9.78 → 8.04 ms        |
| lawn, eye level                | 1.68 → 1.46 ms | 9.34 → 7.99 ms        |
| lawn, horizon                  | 1.74 → 1.50 ms | 9.17 → 7.28 ms        |
| bush instances, lawn eye level | 4831 → 3415    | 17.5k → 12.6k         |
| bush triangles, lawn eye level | 672k → 565k    | 2.43M → 2.06M         |
| shadow 0, lawn eye level       | 2.14 → 2.10 ms | 3.26 → 3.14 ms        |

Looking down (nothing that far out) reads the same. The passes it doesn't
touch read the same before and after (bloom 0.21, sun 0.25 ms), so the
clock held and the times stand as read. On `debug-grass` (516 tufts, 4
bare tops) the two presets read the same, as they should.

- **No ring.** At reach 48 the tiles' row means agree within half a level
  everywhere (the four take over from 30 to 35 blocks), and crops at three
  times look alike. At reach 22 the differing pixels lie past the hand-over
  (about 3 levels on average in the rows from about 18 blocks out to where
  the bush ends), where the four alone stand, a little wider; crops show
  the same grass.
- **The bush is most of the grass pass at the game's reach:** 8 to 9 ms of
  a 24 to 28 ms frame on this lawn, after P5. Its bare tops' sixteen
  copies inside 0.62 of the reach are what is left; the cards' own
  thinning (`grassBushKeep*`) and the copies could be tuned together
  there, but each change of copies needs a band edge of its own.
- **A bench quirk seen on the way, not P5's:** the first tile of the second
  preset from the meadow's eye level drew 1.92M opaque faces against the
  first preset's 2.07M (both sheets, with the chunks the same), so its
  opaque pass read lower. The grass pass, in its own pass, doesn't depend
  on it.

#### P6. The bush's hand-off by Grass detail

The bush gives way to the far cards from 0.62 to 0.95 of the reach
(`bladeSpriteShare`), fixed, because the blades, the far cards' fade-in and
the ground's dither all share it. `u.grassFar` has two spare components
now; moving the hand-off there lets each level hand off where it should. On
Low it matters most: at reach 48 the far cards fade in from 29.8 to 45.6
blocks and out again from 47.0 to 67.2 (their end, 1.4 times the reach), so
they are whole for only 1.4 blocks.

**Done when:** each Grass detail level's time and look are here, and on Low
the far cards are whole over a stated distance, or not drawn at all.

#### P7. Less overdraw on the cards

Before the vertex fixes the bush drew 3.8 million fragments for 0.29 million
on top (about 13 layers), and the resolution test showed fill was not yet
what cost. With the vertex work cut (P2, P5) it may become so: re-run the
resolution test first. Then: trim each card's quad to its alpha outline
(fewer fragments to discard), and draw near to far inside a band so the
depth prepass rejects more.

**Against P4:** near to far inside a band needs the cells sorted, which the
CPU can do as it walks them, and a GPU compaction pass does not keep. If
both are wanted, P4 wins (it removes per-frame CPU work as the reach grows)
and keeps a coarse order instead: finer distance buckets inside each band,
drawn nearest first.

**Done when:** the resolution test says fill matters, and then the fragment
counts and the pass's time are here before and after.

#### P8. The bench holds the world's settings

A comparison went wrong because the view distance changed between two
builds' runs (131 visible chunks against 296): the bench's presets hold the
grass switches but not the world's settings, which come from the player's
settings file.

- **Presets** set the view distance, LOD strength and `grassDetail` itself.
  `OURCRAFT_GRASS_BUSH_KEEP` overrides only the bush's kept share, not the
  far cards' distance, so it is no stand-in for the setting.
- **The TSV** records those settings, the resolution, the visible chunks and
  the opaque faces (the check that would have caught 131 against 296), and a
  CPU column for P4.
- **Other worlds.** A bookmark is an eye and two angles, with no world, and
  the sheet runs every preset from every bookmark, so a `test2` lawn view
  needs either a world on the bookmark (and the sheet skipping bookmarks in
  other worlds) or a bench file of its own per world.

**Done when:** a sheet's TSV says every setting its times depend on, and a
`test2` lawn sheet runs without `debug-grass`'s bookmarks.

**Built (2026-11-19): the first two parts.** The third (other worlds) is
left until P5 needs the `test2` lawn; G1 runs on `debug-grass`.

**The third part built (2026-11-21), for P5:** a bookmark has a world
(`world = test2` in the file), and the bench uses only the world being
played's: those whose world its folder's name starts with (a copy such as
`test2Tmp` takes `test2`'s), and those with none. `OURCRAFT_GRASS_WORLD`
names the world for a copy named otherwise (`benchTmp` as `debug-grass`);
with no bookmark for the world, every bookmark is used, as before. The
built-ins are the three `debug-grass` views and six `test2` ones: the
meadow at chunk (2, 2) that P2 and P3 measured and a lawn, each at eye
level, looking down and at the horizon.

- **Presets hold the world's settings:** `viewDistance`, `lodStrength` and
  `grassDetail` are preset fields, the game's defaults (50, 1, medium) in
  the built-in presets and in a saved preset without them, -1 for "the
  player's". While the bench is on they are held through
  `settingOverrides()` in `renderSettings.h`, never written to the player's
  settings file. Every reader goes through `viewDistanceInEffect`,
  `lodStrengthInEffect` and `grassDetailInEffect`, with
  `OURCRAFT_VIEW_DISTANCE` and `OURCRAFT_LOD_STRENGTH` still first. This
  also fixed `lodFullDetailChunks`, which took the setting's view distance
  even under `OURCRAFT_VIEW_DISTANCE`. The bench's panel has the three under
  its switches, with what is in effect and the chunks and faces drawn.
- **The TSV** has a column for every preset field as it was in effect for
  the tile (the prepass as it was, an override included), the frame's
  width and height, the visible chunks, the opaque faces, and whether those
  changed while the tile was timed. Each tile's label on the sheet gives the
  view distance, LOD, detail, chunks and faces. CPU times sit with the GPU
  passes' (`wgpuWorld::addCpuTime`, the same means and spreads, in the
  panel's table too): "cpu grass cells" (`collectGrassCells` and
  `grassCellsInView`, for P4) and "cpu world render" (recording the frame in
  `wgpuWorld::render`).
- **The sheet waits for the world.** The TSV showed a fault at once: in
  the first sheet, "Cards / Eye level" drew 1177 chunks and "No grass / Eye
  level" 2226 from the same view, because the fixed start-up wait (360
  frames) is far too short at view distance 50. On `debug-grass` the visible
  chunks settle by about frame 950 and the faces keep growing until about
  frame 3500 (about a minute). A tile is now timed only once the chunks and
  faces have held still for 90 frames (7200 at most, with a warning). A
  preset that changes the view distance or LOD waits the same way. A
  two-preset sheet now takes about 85 s instead of 34. Checked with "Cards
  view 12" (view 12, LOD 3, high) then "Cards": 131 chunks and 120k faces,
  then 2226 chunks and 2.07M faces, the same as a sheet of "Cards" alone.

#### P9. Walking checks

Every change above was checked in still frames. Walk through `debug-grass`
and `test2` at reach 48 for: cards leaving the bush (no ring at 0.2 to 0.62
of the reach); the far cards' fade, at the defaults (LOD 1: 90 to 128
blocks) and at LOD 5 (73 to 104); the half-detail boundary at LOD 5 (no
step, line or colour edge as it moves with the player); and jumping, which
first showed the seam.

**Done when:** a scripted walk (`N:hold@W,frames` with
`WGPU_SCREENSHOT_FRAME` at several frames) at LOD 1 and LOD 5 shows none of
these.

#### P10. Grass on a short full-detail range (from reading)

Grass cells are collected by distance alone, whatever the chunk's LOD, and
the far cards' end is clamped to a chunk and a half before half detail
after it is raised to 1.4 times the reach (`renderer.cpp`). With full
detail at 3 chunks or fewer (LOD 5 at view distance 7 or less) half detail
begins inside the reach: the near bush would stand on half-detail ground
drawn a block low, and the far cards would end at 24 blocks, before the
bush starts handing off at 30, leaving a band with neither. Not seen.

**Here:** limit the reach (or the cells collected) to the full-detail range,
and let the far cards' end never fall inside the bush's hand-off.

**Done when:** LOD 5 at view distance 7 is looked at from the ground and
from above, before and after.

### Frame rate: a steady 75 at full screen

Measured 2026-11-21 on `test5` (a copy), from its spawn, eye (0.5, 68, 0.5),
looking east (yaw 301.5, pitch -8), the heavier of two views there; with the
player's settings: view 50, LOD 5, grass reach 48, Grass detail medium,
shadows, SSR, bloom, CRT and the PSX look on. The main display is 1920×1080
at 75 Hz, so a frame has 13.3 ms. Every number here says its size; the
grass bench's 960×540 is a quarter of these pixels and is no guide to what
the player sees.

**Why the game shows 50 fps at view 50 and at view 16 alike:** vsync (Fifo).
Both read exactly 20.0 ms a frame with it, 16.4 and 14.8 ms without
(Immediate, from the west view). A frame a little over 13.3 ms waits for
the next refresh, so frames alternate one refresh and two: 20 ms, 50 fps,
whatever the frame costs between 13.3 and 26.7 ms. A cut that leaves the
frame over 13.3 ms doesn't change what the player sees; under it, the game
jumps to 75.

**Frame time without vsync** (ms, 1920×1080, after 3600 frames of loading,
`OURCRAFT_TIMING_WARMUP`):

| grass reach               | 48   | 40   | 32   | 24   | no grass |
| ------------------------- | ---- | ---- | ---- | ---- | -------- |
| view 50                   | 17.9 | 15.4 | 13.3 | 11.5 | 7.3      |
| view 50, no grass shadows | 16.5 | 14.3 | 12.4 | 10.9 |          |
| view 16                   | 16.2 | 13.8 | 11.7 | 9.9  | 5.7      |
| view 16, no grass shadows | 14.9 | 12.8 | 10.8 | 9.3  |          |

**The frame's size** (view 50, ms without vsync; 100% a borderless window,
the others ordinary windows of that size, all 16:9):

|          | 100% (1920×1080) | 75% (1440×810) | 50% (960×540) |
| -------- | ---------------- | -------------- | ------------- |
| reach 24 | 11.7             | 9.4            | 7.9           |
| reach 48 | 18.2             | 16.2           | 13.9          |

The bench's GPU passes put the pixels' share at about 1.6 ms; the clock
says 2 ms at 75% and 4 at 50%. Passes the bench doesn't time (the HUD,
the compositor) scale with the pixels too, so the clock is the one to
read.

**Full screen loses frames.** F11's full screen (`glfwSetWindowMonitor`,
1920×1080 at 75 Hz as asked, logged now) read 16.7 to 17.4 ms with vsync
for set-ups that take 11 to 12 ms; the same in a borderless window the
screen's size read 13.49 ms, and in a 1920×1048 window 13.34. Why, not
known; F1 makes F11 the borderless window.

The grass is about half the frame at reach 48 (its pass 6 to 8 ms, its
shadows 2 to 3 more, by the bench). Swaying costs nothing to stop: every
number above was taken with the bench holding the animation's clock, and
the wind's sums run all the same.

**Aim:** 12 ms or less on the heavier view at the player's size, so the
slow frames (walking, loading, denser grass) also fit 13.3. Reach 24 at
view 50, or reach 32 at view 50 with no grass shadows, do from a standing
start; with a render scale of 75% or 50% there is room to spare.

| #   | Milestone                                    | Depends on | Type            |
| --- | -------------------------------------------- | ---------- | --------------- |
| F0  | Frame times, not only their mean             |            | Measure         |
| F1  | Full screen as a borderless window           |            | Fix             |
| F2  | Render scale                                 | F0         | Speed           |
| F3  | Grass reach as a setting                     |            | Speed, settings |
| F4  | Grass shadows as a setting                   |            | Speed, settings |
| F5  | Alternatives to vsync                        | F0, F1     | Choice          |
| F6  | The grass's sway switched off (from reading) |            | Speed?          |

**Order:** F0, then F1 (the largest win, and F5 is tried in it), F3 and F4
(small, and the switches exist), F2, F5, F6. F0 and F1 are built: reach 24
at view 50 now holds 75 at full screen, and reach 48 shows about 56 fps
where it showed 50. F3 and F4 are built: Grass reach (default 32, which
holds 75 standing) and Grass shadows are settings. F5 is built: Vsync
on/off and a frame cap when off, vsync on by default. F2 is built: Render
scale 100/75/50%; at reach 32, 75% gives 10.9 ms (12.8 at 100%), and no
scale brings reach 48 under 13.3. F6 is built: Grass sway as a setting; off saves
0.2 to 0.25 ms. The section is done.

#### F0. Frame times, not only their mean

The shutdown line gives one mean (`frame N ms`). 20 ms can be every frame
at 20 or one at 13.3 and one at 26.7; pacing is what the player feels, and
F5 can only be judged by it. Record each frame's time and give the 50th,
90th and 99th percentiles, and how many frames took longer than one
refresh (13.4 ms here) or two.

**Done when:** the line says them, and the reach 24 and 48 runs above are
read again with them, with vsync and without.

**Built (2026-11-21).** `render` keeps every timed frame's interval, and
the shutdown prints a second line after the mean:

```
WebGPU frame pacing (1500 frames): 50% 13.47 ms, 90% 26.76, 99% 27.45, slowest 40.03;
at 75 Hz (13.33 ms) 520 frames took two refreshes (34.7%), 1 three or more (0.07%)
```

The refresh is the monitor the window is on (`platform::getRefreshRate`).
A frame counts as two refreshes from 1.5 of one and three from 2.5: the
CPU's clock around a vsynced frame wobbles (13.33 ms frames read up to
16), so a cut just over one refresh counted noise. `OURCRAFT_VSYNC=0`
gives Immediate without editing `wgpuContext.cpp`.

**Read again** (test5's spawn looking east, as above; view 50, LOD 5,
medium, 1920×1080 in F1's borderless window; 1500 frames after 3600):

|                                    | mean  | 50%   | 90%   | 99%   | slowest | two refreshes | three+ |
| ---------------------------------- | ----- | ----- | ----- | ----- | ------- | ------------- | ------ |
| reach 24, vsync                    | 13.34 | 13.33 | 13.60 | 14.36 | 15.9    | 0%            | 0%     |
| reach 48, vsync                    | 17.98 | 13.47 | 26.76 | 27.45 | 40.0    | 34.7%         | 0.07%  |
| reach 24, no vsync                 | 11.16 | 11.07 | 11.56 | 13.34 | 18.1    |               |        |
| reach 48, no vsync                 | 17.66 | 17.57 | 18.11 | 20.03 | 26.4    |               |        |
| reach 24, vsync, macOS full screen | 20.00 | 14.41 | 26.87 | 27.30 | 27.6    | 49.9%         | 0%     |

Reach 48 with vsync isn't "one refresh and two in turn": two frames in
three make the refresh, so the mean follows the GPU's 17.7 ms (about 56
fps) and not the 20 ms of strict alternation. That was macOS's full screen
(the last row): exactly every other frame waits a second refresh, which
is the 50 fps the game showed whatever it cost.

#### F1. Full screen as a borderless window

F11 (and `OURCRAFT_FULLSCREEN`) to make an undecorated window the monitor's
size at its origin, as the experiment does (`OURCRAFT_BORDERLESS=1` in
`glfwMain.cpp`), and F11 again to give back the old window; no display
mode change. Check the menu bar and the Dock stay hidden over it (the
window may need a level above them), and that it goes on the monitor the
window is on, not always the primary.

**Done when:** view 50, reach 24 reads 13.33 ms with vsync on at 1920×1080,
F11 there and back works, and nothing of the desktop shows.

**Built (2026-11-21).** F11 (and `OURCRAFT_FULLSCREEN`) now takes the
monitor the window is on (`getCurrentMonitor`, the primary if it's on
none), turns the window's decoration off and puts it at that monitor's
origin at its size (`glfwSetWindowMonitor` with no monitor: no mode
change); F11 again turns the decoration back on and gives the old size and
place back. `OURCRAFT_BORDERLESS` is gone; `OURCRAFT_EXCLUSIVE_FULLSCREEN=1`
keeps the old switch for comparing (F5).

The menu bar and the Dock are windows above every app's, so a borderless
window the screen's size sits under them. `wgpuWindow::hideMenuBarAndDock`
(in `wgpuMetalLayer.mm`) sets the app's presentation options to hide both;
macOS applies them only while the game is the active app, so they come back
on a switch to another app by themselves, with no window level to manage.
A second after each switch the log says what macOS reports:

```
full screen (borderless) on CB242Y at (0, 0): 1920x1080 at 75 Hz
macOS: menu bar hidden, Dock hidden, the app active; window (0, 0) 1920x1080 on a screen (0, 0) 1920x1080
windowed: 960x540 at (80, 80)
macOS: menu bar hidden, Dock shown, the app active; window (80, 460) 960x572 on a screen (0, 0) 1920x1080
```

(This Mac hides the menu bar and the Dock by itself, `_HIHideMenuBar` and
the Dock's autohide, so the menu bar reads hidden in the window too.)

- **Reach 24 at view 50, vsync:** 13.34 ms, no frame over 16 (F0's
  table); macOS's full screen read 20.00 for the same set-up.
- **F11 there and back:** scripted (`900:key@F11;1800:key@F11`), 960×540
  to 1920×1080 at (0, 0) and back to 960×540 at (80, 80) with the title bar.
- **The desktop:** by macOS's own report above, not by a screenshot: the
  screenshot tool has no screen-recording permission here. Worth a look
  by eye, and on the second display (2560×1440 at 60 Hz) once.

#### F2. Render scale

A setting, 100%, 75% or 50%: the world drawn at that share of the
surface's size (`ensureTargets` takes it from `wgpuSurfaceSize`), so the
aspect is always the screen's, and the tone-map pass drawing it onto the
whole surface, sampling by uv as it does already (`psxCellUv`); the HUD and
menus stay at full size. Check what reads sizes in pixels: the vignette
(`textureDimensions(source)`), bloom's levels, SSR, the screen effects'
radii ("pixels at 1080 lines"), FXAA, the frame capture and the bench's
sheet (which should record both sizes).

**The PSX look hides it:** the picture is drawn on a grid of `psxLines`
(240) outdoors, one read per cell, so at 1080 lines a cell is 4.5 pixels
and 50% still gives 2.25. Indoors the grid goes to three times as fine
(720 lines), more than 50% has: look at a room there.

**Done when:** the frame times at each scale are here, at the player's
settings and size, with the picture outdoors and indoors at each.

**Built (2026-11-22).** "Render scale: 100%|75%|50%" on the Rendering
page, after FXAA (`ShadingSettings::renderScale`, saved; `renderScaleShare`;
default 100%). `render` sizes the world's targets at that share of
`wgpuSurfaceSize` and keeps the projection's aspect the surface's; the
tone map and FXAA draw onto the whole surface by uv, as before, and the
HUD and menus stay at full size. Nothing else needed changing: the world
passes read the world's own textures, the screen effects' radii scale by
the source's height (`size.y / 1080`), the vignette and the PSX grid are
in uv, and the frame capture takes the surface (1920×1080 at any scale).
The grass bench's TSV has the world's width and height, and the timing
line says the size the world was drawn at.

Two passes draw straight onto the surface and test the world's depth: the
crack on a block being broken and the block outline. Below 100% that
depth is smaller than the surface, which WebGPU refuses (the first runs
panicked), so they now test a surface-size copy of it, made by a small
pass (`depthUpscale.wgsl`, nearest texel) at most once a frame and only
when one of them draws. At 100% they use the world's depth as before.

`OURCRAFT_RENDER_SCALE=<share>` holds the scale for test runs and
`OURCRAFT_INDOORS=<0..1>` holds the indoors blend (for the PSX grid's
indoor step). Found on the way: `OURCRAFT_VSYNC=1` forced vsync on but
the saved frame cap still applied on top of it; the cap now follows the
forced mode.

**Time** (test5's spawn east, view 50, LOD 5, medium, grass shadows on,
1920×1080 borderless; 1500 frames after 3600, no frame cap; F0's line):

| reach, scale (world size) | no vsync mean | 50%   | 99%   | vsync mean | two refreshes |
| ------------------------- | ------------- | ----- | ----- | ---------- | ------------- |
| 32, 100% (1920×1080)      | 12.81         | 12.69 | 14.91 | 13.34      | 0%            |
| 32, 75% (1440×810)        | 10.91         | 10.85 | 12.80 | 13.34      | 0%            |
| 32, 50% (960×540)         | 10.01         | 9.94  | 11.87 | 13.34      | 0%            |
| 48, 100% (1920×1080)      | 17.47         | 17.37 | 19.30 | 17.62      | 32%           |
| 48, 75% (1440×810)        | 15.61         | 15.55 | 17.54 | 15.84      | 18.7%         |
| 48, 50% (960×540)         | 14.45         | 14.43 | 16.18 | 14.88      | 11.5%         |

At reach 32, 75% takes the frame from 12.8 to 10.9 ms: the 12 ms aim with
room for walking and loading, and the 99th percentile under 13.3. 50% adds
only 0.9 more. At reach 48 the scale saves 1.9 and 3.0 ms but no scale
gets under 13.3: what is left there is the grass's geometry, not its
pixels, so reach and grass shadows (F3, F4) are the levers for it.

**Look** (the same spot, screenshots at 1920×1080):

- PSX look outdoors (240-line grid): 75% and 50% hard to tell from 100%;
  the cells are larger than a scaled pixel at either.
- PSX look indoors (`OURCRAFT_INDOORS=1`, 720-line grid): 75% close to
  100%; 50% visibly blockier, its 540 lines coarser than the grid.
- Plain (no PSX look): 75% a little softer; 50% soft, the thin blades and
  the far grass lose detail.
- Bloom has one level fewer at 50% (one fewer halving fits in 540 lines),
  so its widest glow is smaller; not visible in these pictures.
- The block outline draws in place at 75% and 50%.

The default stays 100%: at reach 32 it already holds 75 with vsync. 75% is
the one to offer for a heavier set-up or a slower machine.

#### F3. Grass reach as a setting

The reach is only a debug slider (4 to 48, `Renderer::grassRadius`, not
saved), always 48. Either a setting of its own or a step of Grass detail
(say 24, 32, 40, 48). From the ground, reach 48, 40, 32 and 24 were hard
to tell apart at the spawn; at 24 the far meadow is a little flatter,
where the far cards take over sooner. The far cards' end and the bush's
hand-off are shares of the reach (P6), so look at Low with each.

**Done when:** each value's time and look are here, and the default is
chosen by them.

**Built (2026-11-21).** A setting of its own, "Grass reach: 24|32|40|48",
in a Grass menu of its own on the Rendering page, with Grass, Grass detail
and Grass shadows, which were in Screen effects before, where nobody would
look for them (`ShadingSettings::grassReach`, saved; `grassReachBlocks`).
The grass bench sets `Renderer::grassRadius` from it every frame while the
bench is off; on, its preset's reach holds as before. The client window's
debug slider only shows the reach now. **The default is 32.** A players'
settings file from before has no `grassReach`, so it takes 32 too.

**Time** (test5's spawn east, view 50, LOD 5, medium, grass shadows on,
1920×1080 borderless, vsync; 1500 frames after 3600; F0's line):

| reach | mean  | 50%   | 90%   | 99%   | two refreshes |
| ----- | ----- | ----- | ----- | ----- | ------------- |
| 24    | 13.34 | 13.33 | 13.60 | 14.36 | 0%            |
| 32    | 13.34 | 13.33 | 13.65 | 15.47 | 0%            |
| 40    | 15.67 | 13.38 | 26.69 | 27.27 | 17.5%         |
| 48    | 17.98 | 13.47 | 26.76 | 27.45 | 34.7%         |

Without vsync (the table above, from exclusive full screen) 32 is 13.3 ms
and 24 is 11.5, so 32 holds 75 standing with no room; walking or loading
may drop frames there, and 24 is the setting with room. On `test2`'s lawn
(the bench's "Lawn horizon", after only 300 frames of loading, so a
rough read) 24 and 32 lost 0.03% and 0.1% of frames, 40 13%, 48 28%.

**Look** (`test2`'s lawn, "Lawn horizon", 1920×1080): 32, 40 and 48 are
hard to tell apart from the ground. At 24 the tall grass ends low enough
that the pale ground beyond the lawn shows through as a ragged band at the
horizon, more at Low; at 32 a hint of it, at 40 none. At test5's spawn a
bank ten blocks off hides the far meadow and all four look the same.

#### F4. Grass shadows as a setting

The bench's `grassShadows` switch (`GrassTechniques::grassShadows`):
off, the nearest cascade draws no bush or blades and every cascade
leaves out the chunks' tufts (the faces P2 trims). It saves 0.6 to
1.4 ms (more at a longer reach). A setting beside Shadows.

**Done when:** it is in the menu and saved, and the ground under grass is
looked at with it off (no shadow from the grass at all).

**Built (2026-11-21).** "Grass shadows: OFF|ON" in the Grass menu (F3),
shown while Shadows is on (`ShadingSettings::grassShadows`, saved, on by
default); the bench passes it to `GrassTechniques::grassShadows` while it
is off, its preset's switch while it is on.
**Since 2026-11-23 off by default, and best left off:** on, the swaying
grass in the shadow maps makes the far grass flicker (M8's notes). The
menu warns while it is on.

**Time** (as F3's table, reach by reach, vsync):

| reach | mean  | 99%   | two refreshes    | without vsync (above), on → off |
| ----- | ----- | ----- | ---------------- | ------------------------------- |
| 24    | 13.34 | 14.33 | 0%               | 11.5 → 10.9                     |
| 32    | 13.35 | 14.36 | 0.07%            | 13.3 → 12.4                     |
| 40    | 14.70 | 27.02 | 10.2% (17.5% on) | 15.4 → 14.3                     |
| 48    | 16.74 | 27.26 | 25.5% (34.7% on) | 17.9 → 16.5                     |

The cascades' faces fall from 42k/231k/1.85M to 32k/177k/1.73M. At 24
and 32 it changes nothing a player sees at 75 Hz from a standing start; it
is room for walking at 32, and a few frames more at 40 and 48.

**Look:** looking down into the lawn ("Lawn looking down", reach 48), off
leaves the dirt between the tufts evenly lit, with none of the blades'
dark streaks across it, and the bush lit the same all through, which reads
flatter. Nothing from the grass darkens the ground at all. At eye level
(test5's spawn) the far bank's grass loses its darker underside and reads
paler.

#### F5. Alternatives to vsync

This Mac's surface offers Fifo and Immediate only (logged at start); no
Mailbox, no FifoRelaxed. So the choices are:

- **Vsync** (Fifo): no tearing, the frame rate in steps of the refresh.
- **Off** (Immediate): every frame shown as soon as it is done, tearing.
- **Off with a cap**: Immediate, and the game waits out the rest of a
  target (75, 60) each frame: still tearing, but even.
- **Variable refresh** (Adaptive Sync): the display waits for the frame,
  so no tearing and no steps. It is the display's and the system's, not
  the game's: macOS shows a "Variable" refresh rate under Displays when the
  display and the Mac support it, and this display reports a fixed 75 Hz
  now. If it can be turned on, try Fifo with it in the borderless window
  (F1) and in true full screen: whether macOS applies it to a window is
  not known.

A setting for the first three; the fourth needs nothing from the game but
a test.

**Done when:** each is tried at the heavier view, with F0's percentiles
and a look for tearing while turning, and the default chosen by them.

**Built (2026-11-21).** On the Rendering page, "Vsync: OFF|ON" and, while
it is off, "Frame cap: NONE|DISPLAY RATE|60" (`ShadingSettings::vsync`,
`frameCap`, saved; vsync on and no cap by default). The game passes them to
the platform every frame (`platform::setVsync`, `setFrameCap`):

- **Vsync** is wgpu2d's `wgpuSetVsync`, Fifo or Immediate (when the
  surface offers it; else it stays Fifo and says so). It reconfigures the
  surface at the start of the next frame: done at once, from the menu in
  the middle of a frame, wgpu panicked (`SurfaceOutput` must be dropped before a new `Surface` is made`), as the frame's drawable was still
  held. The log says which mode each configure chose.
- **The cap** waits in the main loop after the present, to the next tick
  of a steady clock (the last tick plus a period, so frames come evenly
  rather than each waiting a period from wherever it ended; a frame later
  than a whole period starts the clock again): sleeps to 1.5 ms short of
  the tick, then yields. "Display rate" is the window's monitor's refresh
  (`platform::getRefreshRate`). The log says when the cap changes.
- For test runs `OURCRAFT_VSYNC=0/1` and `OURCRAFT_FRAME_CAP=<fps>` hold
  them over the setting.

**Measured** (test5's spawn east, view 50, LOD 5, medium, grass shadows
on, 1920×1080 borderless; 1500 frames after 3600; ms):

|                       | mean  | 50%   | 90%   | 99%   | slowest |
| --------------------- | ----- | ----- | ----- | ----- | ------- |
| reach 32, vsync (F3)  | 13.34 | 13.33 | 13.65 | 15.47 | 16.1    |
| reach 32, off         | 12.75 | 12.63 | 13.19 | 14.70 | 20.8    |
| reach 32, off, cap 75 | 13.33 | 13.31 | 13.91 | 15.19 | 16.7    |
| reach 32, off, cap 60 | 16.67 | 16.69 | 17.18 | 17.67 | 19.1    |
| reach 48, vsync (F0)  | 17.98 | 13.47 | 26.76 | 27.45 | 40.0    |
| reach 48, off         | 17.40 | 17.31 | 17.88 | 19.27 | 25.1    |
| reach 48, off, cap 75 | 17.46 | 17.34 | 18.00 | 19.33 | 26.4    |
| reach 48, off, cap 60 | 17.48 | 17.39 | 18.03 | 19.40 | 26.4    |

- **Off** shows what each frame costs: at reach 48 every frame is
  17.3 ms (about 58 fps) where vsync shows two frames in three at 13.3
  and the third at 26.7. Same frame rate, but even.
- **A cap** only holds when the frame is faster than it: at reach 32 the
  cap at 60 gives 16.67 ms with a 99th of 17.7, steadier than either; at
  reach 48 the frames are slower than both caps, so they do nothing.
- **Default: vsync on.** At the default reach (32) it already holds 75
  standing, with no tearing; off gains 0.6 ms of frame nobody sees.
  Off is the choice for a heavier set-up (reach 40 or 48) where vsync's
  steps show.

**Not checked: tearing.** The frame capture reads the frame before the
display does, so a tear can't show in it, and the screen can't be
recorded from here. Worth a look by eye: vsync off, turning at reach 48.

**Variable refresh** needs nothing from the game. macOS lists both
displays at fixed rates (CB242Y 75.00 Hz, MP275Q 60.00 Hz); if the CB242Y
offers Adaptive Sync it shows as "Variable" under Displays, to be turned
on there and tried with vsync on, in the borderless window.

**Found on the way: a scripted Escape in a world stalls the loop.**
After `key@Escape` (the pause menu) each frame waits about a second in
`nextDrawable` (the drawable isn't given back), windowed or borderless,
and the run crawls; the same with F5 set aside, so it is older. Clicking
through the title screen's menus is fine, so F5's menu was checked there.

#### F6. The grass's sway switched off (from reading)

There is no setting, and stopping the animation's clock (as the bench
does) saves nothing: the wind's sums run all the same. A switch that skips
them in `bladeVertex`, `bushVertex` and the far cards might; it would
also be a choice for players who don't want grass moving.

**Done when:** the frame with and without the sums is here; if under a
tenth of a millisecond, it is a look setting only, or not made.

**Built (2026-11-22).** "Grass sway: OFF|ON" in the Grass menu, on by
default (`ShadingSettings::grassSway`, saved; `GrassTechniques::sway`, bit
128 of the grass switches, `grassSwitchSway`). Off skips the sums, not
only the clock: the blades' gusts and flutter in `bladeVertex`, and the
waves `animatedCorner` gives the near bush and the chunks' grass sprites
(the far cards). Leaves still move. The bench's presets take `sway = 0|1`.

**Time** (test5's spawn east, view 50, LOD 5, medium, grass shadows on,
1920×1080 borderless, no vsync, no cap; 1500 frames after 3600; the bench
holds the animation's clock in both, so only the sums differ):

| reach                     | sway on      | sway off     | saved   |
| ------------------------- | ------------ | ------------ | ------- |
| 32, frame (two runs each) | 12.80, 12.77 | 12.61, 12.54 | 0.2 ms  |
| 48, frame (two runs each) | 17.50, 17.47 | 17.20, 17.26 | 0.25 ms |
| 32, grass pass (GPU)      | 4.26         | 4.00         | 0.25 ms |
| 48, grass pass (GPU)      | 8.08         | 7.65         | 0.4 ms  |

Over the tenth of a millisecond, so a speed setting as well as a look one,
if a small one: about 2% of the frame, against 15% for 75% render scale
(F2) and 1.5 to 2.5 ms for a step of reach (F3). The GPU runs at reach 48
were short (the timing queries' runs ended early; 13 frames timed in one),
so their 0.4 is the least sure number here; the frames agree with 0.25.

**Still far off (2026-11-25, snapshot `2026-11-25_05-52-05`).** With sway
on, the grass keeps all of it out to 0.4 of the grass's reach and none
past 0.6 (19 and 29 blocks at reach 48: `grassSwayShare` in
`chunkFaces.wgsl`), for the blades, the flowers, the far cards and the
chunks' grass sprites. That is ahead of the 0.62 where the blades begin
to give way to the cards, so the hand-over happens with both still.
Leaves still move. Grass past the fade is no longer tagged as moving by
itself in the G-buffer (`grassSways`), so the TAA gathers it as it does
what is still; tagged, a far flower or blade tip thinner than a pixel was
clipped away whenever the jitter missed it. The fade alone measured no
different: it was the tag. At the snapshot's spot (60,79,1, yaw 220.8,
pitch -10.3, clear, depth of field on, the crosshair on the meadow 38
blocks off), sway held on (`OURCRAFT_GRASS_SWAY=1`), nine frames from
3000 at 1920x1080, the share of pixels whose change reverses by more than
10 levels from one frame to the next:

| Area                                    | Before | After |
| --------------------------------------- | ------ | ----- |
| Round the crosshair (x 860-1060, y 470-620) | 2.01%  | 0.11% |
| The meadow band (y 520-700)             | 2.46%  | 0.27% |
| The near grass (y 780-980)              | 2.31%  | 2.39% |

The near grass sways as before (it changes 4.64 between frames 3000 and
3008, 4.84 before).

Also on the way: the title screen has an **Exit** button, under Change
Skin. With F1's borderless full screen there is no title bar to close
the game from.

### Volumes: ideas from Acerola's CS2 smoke

Ideas; nothing is built. Drafted 2026-11-16 from
`~/game-dev/CS2-Smoke-Grenades` (Acerola's Unity demo of Counter-Strike 2's
smoke grenade; no license file, so a companion to read and not text to port)
and a read of the fog (`computeFog` in
[`chunkFaces.wgsl`](../resources/shaders/webgpu/chunkFaces.wgsl)), the god
rays ([`godRays.wgsl`](../resources/shaders/webgpu/godRays.wgsl)), the lying
snow ([`snow.wgsl`](../resources/shaders/webgpu/snow.wgsl)) and how enemies
notice a player (`basicEnemyBehaviour.h`). The aim is to learn volume
rendering by building it in WGSL, and to keep it where this game has
something only a volume can show.

**What the demo is.** Three parts, about 900 lines.

- **The fill** (`Voxelizer.cs`, `Voxelize.compute`). A grid of quarter-unit
  cells. The level's meshes are voxelized into a "solid" grid once (the
  triangle-box test of every cell against every triangle). The smoke's seed
  cell is set to 16. Each pass, an empty cell takes its six neighbours'
  largest value less one; a solid cell beside smoke is set to 1, which stops
  the spread there. After n passes a cell holds 16 less the length of the
  shortest way to it from the seed, going round walls. An ellipsoid caps the
  reach.
- **The march** (`RenderSmoke.compute`). A compute pass over every pixel of a
  full, half or quarter size target. It steps along the view ray until it
  finds a smoke cell, then takes up to 64 steps of 0.05. At each step the
  density is the cell value read with a hand-written trilinear blend, thinned
  toward the fill's front and the ellipsoid's edge, and eaten away by a tiled
  128³ Worley noise that scrolls. Eight more steps toward the light give the
  smoke's own shadow. A phase function (Henyey-Greenstein, Mie or Rayleigh)
  weights the light by angle. Bullet holes are a list of capsule distance
  fields that cut the density.
- **The composite** (`CompositeEffects.shader`). A 9-tap Catmull-Rom
  upsample, a sharpen, and a mix over the frame by the smoke's mask.

**Findings in the demo.** Take the math from a reference (Wrenninge's
_Production Volume Rendering_, or the Frostbite and Nubis course notes) and
read the demo for the shape of the thing.

- The transmittance is `exp(-thickness * accumDensity * extinction)`, where
  `thickness` and `accumDensity` are both running sums of the density along
  the ray. The exponent grows with the square of the way through the smoke.
  Beer-Lambert has one sum: `T *= exp(-sigma * density * step)`.
- The light added at a step is not multiplied by the step's length, so
  halving the step doubles the brightness. The colour also starts at the
  smoke's own colour and not at black, and is clamped to 1.
- The light is always overhead. The shadow march goes straight up and the
  phase function is given the angle to straight up; `_SunDirection` is
  declared and never read.
- The distance to the scene comes from the x components alone
  (`-((origin - sceneWorldPos) / rayDir).x`), which fails as the ray turns
  along z.
- To find the smoke, every pixel steps 0.4 at a time for up to 200 units,
  sky included. A ray against the grid's box gives where it enters and
  leaves in six divisions.
- A pixel that crosses the smoke at the default settings makes about 4600
  buffer reads and 640 noise reads (64 steps, each 8 cell reads plus 8 light
  steps of 8 more). The README's own word for the bullet holes is "not
  performant".

**What WebGPU changes.** These are the parts worth learning here.

- **3D textures.** New to this renderer: `texture_3d<f32>`, a linear
  sampler, and repeat addressing for a noise that tiles. The demo's
  trilinear blend of eight buffer reads becomes one `textureSampleLevel`.
  Inside a march loop it is always `textureSampleLevel`: `textureSample`
  needs uniform control flow, as elsewhere in these shaders.
- **Formats.** `r8unorm`, `rgba8unorm` and `rgba16float` can be filtered;
  `r32float` cannot without the `Float32Filterable` feature. A compute
  shader can write `rgba8unorm` and `rgba16float` storage textures; `r8unorm`
  is not a storage format in core WebGPU. So a noise baked by compute goes
  into `rgba8unorm`, which is a use for the other three channels: four
  frequencies of Worley, mixed in the shader. To check against the vendored
  headers and the validation layer, not taken from memory.
- **No texture read and written in one pass.** The demo's fill writes a
  second buffer and copies it back each pass. Here two textures and two bind
  groups swap, as the bloom's levels do.
- **A fragment pass over the box, not a compute pass over the screen.** Draw
  the grid's box with its front faces culled and no depth test, so only the
  pixels the box covers run, and the camera may be inside it. The pass has
  no depth attachment, so the scene's depth can be bound as
  `texture_depth_2d` and read with `textureLoad`, as the god rays do. The
  output is premultiplied (`One, OneMinusSrcAlpha`) with `1 - T` as alpha.
- **Banding.** Few steps show as rings. The start of each ray is moved by a
  fraction of a step from `bayer4` or the tone mapper's gradient noise. With
  no temporal filter the offset stays visible as a dither, which is this
  game's grain already.
- **Cost** is steps times reads per pixel, at whatever size the target is.
  Measured with the present mode Immediate and the camera inside the smoke,
  where the box covers the screen.

**What this game changes.**

- **The world is the grid.** No voxelizer: a block is solid or not. The
  fill is a breadth-first walk of at most a few thousand blocks on the CPU,
  run again when a block beside the smoke changes, so smoke pours through a
  wall the moment it is broken. Every client runs the same fill from the
  same blocks; the server sends only a seed, a tick and a size.
- **The light is baked.** Every block has a sky level and a block-light
  level (`Block::getSkyLight`, `getLight`). The fill can carry both into the
  grid's spare channels, and the smoke is lit by the faces' own ambient
  formula: orange round a `goblinTorch`, dark in an unlit stair, white
  outdoors. That takes the place of most of the shadow march, which is eight
  ninths of the demo's cost.
- **The look.** Soft bicubic smoke would sit oddly beside dithered foam and
  PSX snap. Opacity in a few bands with dithered edges (as
  `heldLight.wgsl`'s bands), and noise read at 16 texels to a block, is the
  version to try against the smooth one.
- **It can mean something.** `basicEnemyBehaviour.h` gives an enemy a chance
  to notice a player from distance and from the angle to where it looks; a
  read found no test of what stands between them. A smoke's grid on the
  server is such a test.

| #   | Milestone                                       | Depends on | Type          |
| --- | ----------------------------------------------- | ---------- | ------------- |
| V0  | The demo in WGSL: one smoke, with step views    |            | Learning      |
| V1  | The game's smoke: baked light, the game's grain | V0         | Mixed         |
| V2  | Goblins' smoke pots                             | V1         | Game-specific |
| V3  | A window of the world's light as a 3D texture   |            | Mixed         |
| V4  | Mist: fog that lies in the world                | V3         | Mixed         |
| V5  | Clouds                                          | V0         | Mixed         |

#### V0. The demo in WGSL: one smoke, with step views

**Demo:** the fill, the march and the phase functions, with the findings
above corrected and the demo's own shadow march kept for now.

**Here:** a chat command beside `/tp` puts a smoke at the block under the
cursor. No gameplay.

- The fill on the CPU, two cells to a block, into an `r8unorm` 3D texture
  about 32 blocks across, with `writeTexture`.
- The Worley noise baked once by a compute pass (the pattern is
  `blockTextures.wgsl`'s), four frequencies in `rgba8unorm`.
- The box pass after the glass and the water and before the exposure and
  the bloom, onto the HDR colour at full size. The march ends at the scene's
  depth. To look at: whether the water writes depth, and what smoke behind
  glass and under water does.
- **Views:** steps taken per pixel, the transmittance alone, the fill's
  cell values as cubes, a slice of the noise.
- **Cost:** frame time with the camera inside the smoke, at 16, 32 and 64
  steps and at 0, 4 and 8 light steps.

**Done when:** a smoke fills a goblin tower's room, goes round a corner and
out of the door and not through the wall; walking through it shows no rings
and no hard edge at the box; the cost table is in this file.

#### V1. The game's smoke: baked light, the game's grain

**Here:** what V0 measured, made cheap enough to keep and made to look like
this game.

- The grid becomes `rgba8unorm`: density, sky light, block light, and when
  the fill reached the cell. The arrival time lets the shader grow the smoke
  outward and ease each cell in, with no upload per tick.
- Lit from the two light channels as the faces are. For the sun, a march of
  two to four steps toward where it is, only where the sky level is high.
- The fill spends a number of cells and not a number of steps, so a narrow
  stair fills further than an open room. A step up costs less than a step
  sideways, and a step down more: the smoke pools under a ceiling and leaves
  by a hole in the roof. Cells open to the sky thin faster.
- A half size target and an upsample that looks at depth: each full size
  pixel takes, of the four low ones round it, the one nearest its own depth.
  The demo's Catmull-Rom smears smoke over anything standing in front of it.
- The banded, dithered version beside the smooth one, on a switch.
- Mixed toward the sky copy by `computeFog` at its near face, so a far
  smoke fades as the terrain does.
- Up to four at once, each its own grid, drawn far to near. Two that
  overlap blend wrongly; accepted.

**Done when:** a smoke beside a goblin torch is orange on that side; a hole
knocked in the wall lets it out; a goblin in front of it has no halo; the
camera inside it costs under 2 ms at 1080p, or the number is written here
with why.

#### V2. Goblins' smoke pots

**Demo:** the reason the grenade exists: it blocks sight.

**Here:**

- A pot item. A goblin that has noticed a player from a distance throws one
  between them and closes in under it; a goblin tower drops them when
  alarmed. The player can take and throw them too.
- The server keeps each smoke's grid. The chance of being seen is scaled by
  the transmittance along the line from the enemy's eyes to the player, so
  it hides both sides. Hearing is unchanged.
- Arrows are the bullet holes: an arrow's path cuts a capsule that closes
  over a second or two. At most four, each tested against its bounds before
  its distance. A `flamingArrow` lights the smoke from inside for as long as
  it is in it.

**Done when:** a goblin loses a player who steps into smoke and finds them
again when they leave it or make a noise; a goblin's own pot covers its
approach; an arrow leaves a tunnel that the far side shows through.

#### V3. A window of the world's light as a 3D texture

**Here:** V1 gives each smoke its own copy of the light. Fog needs the light
everywhere near the camera: a 3D texture of about 96 by 64 by 96 blocks
(`rgba8unorm`, 2.4 MB): solid or not, sky level, block-light level. It wraps
as the snow's tracks do, so moving the camera uploads only the slab that
came into range, and a chunk's bake updates its part.

Other things could read it once it exists: the weather's particles, the
creatures (lit by one factor each today, as milestone 12 left them), and
anything else drawn in the air.

**Done when:** a view shows a slice of it at the camera's height, right
after a torch is placed and after walking a hundred blocks.

#### V4. Mist: fog that lies in the world

**Here:** `computeFog` is a haze by distance toward the sky copy, the same
in a cave as on a hill, and the god rays are a blur on the screen that only
exists while the sun is in view. Mist is the near field: the first 48 blocks
or so, handing over to `computeFog` beyond.

- **Froxels, not a march per pixel.** A 3D texture laid along the view
  (about 160 by 90 by 64, `rgba16float`). One compute pass writes each
  cell's density and the light scattered in it; a second sums them front to
  back. Every surface then reads its own depth's cell with one sample: the
  opaque faces, the water, the glass and the particles alike, which a march
  that ends at the opaque depth cannot do. Mist is soft, so the coarse grid
  holds. Smoke has edges and keeps its own box.
- **Where it lies:** over water and in hollows at dawn (the weather's column
  map has each column's height and kind), thicker under rain and as the
  whiteout of heavy snow, and low in caves where the sky level is 0.
- **What lights it:** the sky level, so none glows inside a sealed room; the
  block light, so a torch has a halo in it; and with the `shadows` setting
  on, the sun through the cascades, which gives shafts under trees and
  through a window whether or not the sun is on screen. `shadows` is 0 by
  default, so the shafts are the part that may not be seen.

**Done when:** a river at dawn has mist on it that a hill's shadow cuts;
a torch in a wet cave has a halo; glass and water in the mist take it
correctly; there is no seam where `computeFog` takes over; the cost is
written here.

#### V5. Clouds

**Here:** this replaces the Shells section's trial (a stack of noise layers).
A slab between two heights, entered and left by arithmetic; V0's noise with
one coarser frequency for the shapes; a march at quarter size into the sky
copy before the world is drawn. `computeFog` mixes far terrain toward that
copy, so hills fade into the clouds behind them with no further work.
Clouds are far and slow: a sixteenth of the pixels a frame, the rest
carried over, is the usual way to afford them. The weather sets the cover,
in place of the grey laid over the sky. The same cover, read flat where the
sun's ray meets the cloud height, is the clouds' shadow on the ground in
`shade`.

**Done when:** clouds have undersides and lit edges, thicken as rain comes
in, and their shadows cross the ground with them. Not examined further.

#### Smaller, or trials

- **A drift against walls.** The suggestion on the table was a small 3D
  occupancy beside vertical faces, meshed as a skirt or an isosurface. A
  drift banked against a wall is still one height at each point of the
  ground, and `snowBase` already shapes the depth inside a block from its
  neighbours: where a neighbour is a wall, let the depth rise toward it in
  the same quarter circle the pillow edge falls by. Two walls give a corner
  twice as deep, and the weather's wind picks the lee side. That is the
  whole request with no grid, and it is the first thing to try. What a
  height per column cannot hold is a second level (snow under a tree or a
  bridge as well as on it), snow on shapes that are not a block's top
  (fences, slabs, stairs), and snow plastered on a trunk's windward side. A
  second layer in the column map answers the first. An occupancy grid and
  surface nets answer all three, as a meshing technique to learn for itself;
  it shares V1's fill and nothing of the march.
- **A furnace's smoke.** V1's rising fill from a working furnace: a room
  with no chimney fills from the ceiling down.
- **Gas.** The same smoke in another colour with an effect on whoever
  stands in it, for a goblin shaman.
- **Under water.** V4's cells with the underwater colour, and shafts from
  the surface.
- **Wisps, breath, dust, the mist at a river step.** Particles (the
  weather's machinery), not volumes: each is smaller than a grid cell worth
  marching. They gain from V3's light and from fading where they meet the
  scene's depth.

#### Not taking

- **The mesh voxelizer**, and **the fill on the GPU** a pass a tick with a
  copy back.
- **The search for the volume by stepping**, and **a compute pass over the
  whole screen.**
- **The demo's transmittance, its overhead light and its depth from x.**
- **The Catmull-Rom upsample and the sharpen.**
- **A list of holes** tested at every step past a few capsules.
- **A fluid simulation.** Velocity and pressure on a 3D grid is the real
  thing and another project. The fill and a scrolling noise are what a
  smoke that blocks sight needs.
- **A volume per torch** or per small effect.

## Integration approach

space-game swapped gl2d for `wgpu2d` with a namespace alias. That still works
for the 2D layer (milestone 3). It does not work for the 3D renderer.
`renderer.cpp` changes GL state implicitly across thousands of lines, and
WebGPU wants that state declared up front in pipelines. So:

- Until a subsystem is ported, it keeps running on the **null GL scaffold**
  (milestone 2): no context, every GL call a stub. A milestone is done when
  its subsystem draws through WebGPU and no longer needs the scaffold. When
  nothing does, delete `nullGL.*`, `nullGLStubs.inl`, `tools/genNullGL.py`
  and glad.
- Write a new `WgpuRenderer` beside the old one, with the **same public
  methods** listed in the interface section. Pick between them at compile
  time with `RENDERER_WEBGPU`. Game code includes one header and doesn't know
  which it got.
- Port **behavior, not structure**. Each GL pass becomes a WebGPU render pass
  with its own pipelines, created at startup. Don't port GL state toggles one
  for one.
- Translate shaders pass by pass, only as far as the current milestone needs.
  Milestone 6's world shader is tens of lines, not 2292.
- Keep a debug view for every intermediate texture in ImGui. With no working
  reference on this Mac, inspecting each pass is how you find bugs.

## Risks

- **No reference image on macOS.** space-game could be compared side by side.
  Here the GL world never drew on this machine. Answer open question 1 before
  milestone 10-parity.
- **Size.** `src/gameLayer/rendering/` is about 15.7k lines of C++, plus about
  6k lines of GLSL. Expect around twenty sessions, versus about ten for
  space-game.
- **Texture memory.** Albedo alone for 6.6k textures at their native sizes is
  around 170 MB before mips and before normal and material maps. Bucket by
  size, resample, or load only the active texture pack. Decide in milestone 7.
- **Binding-array size.** On the Apple M6 the adapter reports
  `maxSampledTexturesPerShaderStage` 128, and wgpu-native v24's
  `WGPUNativeLimits` has no separate binding-array limit. A
  `binding_array` of thousands of block textures may not fit; texture arrays
  probably will. Check whether the device can request more before choosing in
  milestone 7.
- **Depth convention drift.** See above. A silently wrong screen-space effect
  is the most likely bug in Phases C–D.
- **Attachment byte budget.** Five MRTs with no 3-channel formats may exceed
  `maxColorAttachmentBytesPerSample`. Pack positions or reconstruct them from
  depth if needed.
- ~~**ImGui upgrade.**~~ Avoided in milestone 4: the backend was ported
  from space-game, and ImGui stays at 1.85.
- **Header churn.** Same as space-game: check every call against the vendored
  headers.
- **Multiplayer.** The server (`src/gameLayer/multyPlayer/server.cpp`) runs in
  the same executable and must keep working when the renderer is stubbed.
  `shared/blocks.h:5` includes `glad/glad.h`; remove that in milestone 2 so
  `shared/` has no GL.

## Open questions

1. **Reference renderer.** Is there a Windows or Linux machine with an

   NVIDIA/AMD GPU to run the GL build for reference screenshots? If not, the
   fallback is the YouTube devlogs and README images, which are good enough for
   "roughly right" but not pass-by-pass. (For 2D only, the Mac's OpenGL 4.1
   build is a reference: gl2d's shaders are `#version 330`, so menus and HUD
   draw there. Not the inventory: `renderAllBlocksUiTextures` returns before
   sizing `blockUiTextures` when its 4.3 shader fails, and opening an
   inventory that holds blocks then crashes.)

2. ~~**Share or copy**~~ `wgpu2d`~~**.**~~ Decided in milestone 3a: copied into

   `thirdparty/wgpu2d`, free to diverge (device features, a 3D pass, gl2d
   compatibility). Fixes don't flow back to space-game on their own.

3. **Scope of Phase D.** Some effects (lens flare, color grading, god rays)

   could be deferred indefinitely once the game is playable and lit.

4. **AGENTS.md.** Copy space-game's agent rules into this repo so every

   session picks them up?
