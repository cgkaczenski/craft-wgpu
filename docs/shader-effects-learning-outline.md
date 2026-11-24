# Shader effects learning outline

A table of contents for the _effects_: what each one does to the picture, how
it works, the kinds there are, what they are used for, where this game has
one, and where to read more. The two companion files are organised by
milestone and by API object — [`webgpu-learning-outline.md`](webgpu-learning-outline.md)
for the 2D stack, [`webgpu-3d-learning-outline.md`](webgpu-3d-learning-outline.md)
for the 3D port — and say how each pass was _built_ in WebGPU. This one is
organised by technique and says what the pass is _for_. Where the 3D outline
already walks a pass through (tone mapping in 15, bloom in 16, AO and
reflections in 17, god rays in 18, shadows in 13, fog in 14), this file gives
the idea and points there; nothing is repeated.

Nothing here is API-specific. The shaders named are the fourteen WGSL files
under `resources/shaders/webgpu/`, but every technique reads the same in
GLSL or HLSL, and most of the reading list is written in one of those.

---

## How to read this

Each block is: **what it does → how it works → kinds and uses → in this game
→ read**. "In this game" names the file and function, or says plainly that
the game does not have it. Formulas are for colours in 0..1 unless the text
says linear HDR.

Three kinds of source are worth telling apart, because they answer different
questions:

- **Explainers** teach one technique from nothing: The Book of Shaders,
  LearnOpenGL, Catlike Coding, David Lettier's
  [3D Game Shaders For Beginners](https://lettier.github.io/3d-game-shaders-for-beginners/),
  Acerola's videos. Start with these.
- **Frame breakdowns** take one frame of a shipped game apart, pass by pass:
  [Behind the Pretty Frames](https://mamoniem.com/category/behind-the-pretty-frames/),
  Adrian Courrèges's graphics studies. They show _which_ effects a real game
  runs, in _what order_, at _what resolution_ — the things an explainer
  never tells you. Read them after you know what a bloom pass is.
- **Production source** is how an engine really writes it: Unity's HDRP
  [post-processing shaders](https://github.com/Unity-Technologies/Graphics/tree/ce1905322722287c1420a6d85de14158c1648a84/Packages/com.unity.render-pipelines.high-definition/Runtime/PostProcessing/Shaders).
  Dense, full of platform cases, and the place to look when an explainer's
  version has an artefact and you want to know what the fix is.

The [resource shelf](#resource-shelf) at the end has all three, with a map
of the HDRP folder.

---

## 1. What a shader is, and where an effect can live

**What it is:** A shader is a small program the GPU runs many times at once.
A **vertex shader** runs once per vertex and says where it lands on screen.
A **fragment shader** runs once per covered pixel and says what colour it
is. A **compute shader** runs over a grid of your choosing and writes
buffers or textures directly. Every effect in this file is one of those
three doing something to positions, to colours, or to data.

**The one limit that shapes everything:** a fragment shader knows its own
pixel and nothing about its neighbours. It cannot ask "what colour is the
pixel to my left" of the image it is drawing. It _can_ read any texel of a
**texture made by an earlier pass**. That is the whole reason frames are
built from passes: blur, bloom, edge detection, reflections and upscaling
all need neighbours, so each one draws the scene into a texture first and
then reads it.

**Three places an effect can live:**

1. **In the surface's own shader**, while the surface is drawn. It knows the
   material, the normal, the world position. Lighting, shadows, fog and (in
   this game) reflections live here.
2. **In a geometry pass of its own.** Something extra is drawn into the
   scene or into a side texture: the shadow maps, particles, rain, the sun
   drawn again for god rays.
3. **In a post pass**: one triangle covering the screen, a fragment shader
   that reads the finished image (and often depth, positions or normals)
   and writes a new image. Colour correction, bloom, blur, edge detection,
   dithering, upscaling and overlays live here.

**The building blocks**, which every effect below is made of:

| Block | What it does |
| --- | --- |
| `mix(a, b, t)` | Blend two values. Fog, fades and every "strength" slider |
| `step`, `smoothstep` | Turn a number into a hard or soft mask |
| `dot(c, vec3(0.2126, 0.7152, 0.0722))` | Luma: how bright a linear colour looks. Saturation, edge tests, bloom thresholds |
| A hash or noise function | Repeatable randomness from a position. Dither, grain, rain, variation |
| A kernel | A weighted sum of a pixel's neighbours. Blur, sharpen, edge detection |
| A mip chain | The image at half size, again and again. Wide blurs for cheap, averages |
| Ping-pong | Two textures that take turns as source and target, since a pass cannot read what it writes |
| Linear vs display values | Light adds up in linear; screens want the sRGB curve. Which side of the tone mapper an effect sits on changes what it does |

**In this game:** the frame, in order. The world draws into the G-buffer
(HDR colour, positions, normals, bloom, depth), lit as it is drawn; then
the sky, god rays, transparent faces and rain; then the composite in
`wgpuWorld.cpp`'s `compositeFrame`: exposure average, bloom blur, AO, bloom
apply, the underwater warp, last frame's copy for reflections; then
`post.wgsl`'s `fs_toneMap` (grading, tone map, sRGB, screen effects,
splatter, dither, vignette, PSX colour), FXAA, the 2D UI, and `crt.wgsl`
over everything. The 3D outline's sections 11–18 are that list, one pass at
a time.

**Read:** [The Book of Shaders](https://thebookofshaders.com/) for fragment
shaders from nothing ·
[3D Game Shaders For Beginners](https://lettier.github.io/3d-game-shaders-for-beginners/),
one short page per effect with before and after pictures · LearnOpenGL's
[Framebuffers](https://learnopengl.com/Advanced-OpenGL/Framebuffers), the
chapter where "draw to a texture, then draw the texture" first appears,
with kernels · WebGPU Fundamentals'
[Post Processing](https://webgpufundamentals.org/webgpu/lessons/webgpu-post-processing.html)
· Inigo Quilez's [articles](https://iquilezles.org/articles/) for the maths
behind most tricks · [Shadertoy](https://www.shadertoy.com/) to read and
edit thousands of single-pass effects in the browser

---

## 2. Colour correction

**What it does:** Changes the colours of the finished image without knowing
what is in it. It is where a game gets its mood: warm and washed out, cold
and harsh, bright noon or dim cave. Each control is one line of maths.

**How it works**, control by control:

| Control | What it does | The line |
| --- | --- | --- |
| Exposure | Overall brightness, as a camera would. In linear HDR | `c *= exp2(stops)` |
| White balance | Makes the picture warmer or cooler by scaling channels | `c *= vec3(r, g, b)` |
| Contrast | Pushes values away from a middle grey, or toward it | `c = (c - mid) * k + mid` |
| Brightness | Adds a constant. Lifts blacks, unlike exposure | `c += b` |
| Saturation | Moves each colour away from, or toward, its own grey | `c = mix(vec3(luma), c, s)` |
| Vibrance | Saturation that leaves already-vivid colours alone | saturation masked by how saturated `c` is |
| Lift, gamma, gain | Three sliders for shadows, midtones, highlights | `c = pow(c * gain + lift, 1 / gamma)` |
| Colour filter, tint | Multiplies by a colour, or blends toward it | `c *= tint` |
| Tone mapping | Squeezes unbounded HDR light into 0..1 with a curve | Reinhard `c / (1 + c)`, filmic curves, ACES, AgX |
| Gamma | The display's transfer curve, applied last | the sRGB curve, roughly `pow(c, 1 / 2.2)` |

Three things beginners get wrong:

- **"Gamma" means two things.** The sRGB curve is not a look, it is the
  encoding a screen expects, and it must be applied exactly once. A creative
  gamma slider is a separate power that brightens or darkens midtones.
- **Order and space matter.** Exposure and white balance belong in linear
  light, before the tone mapper, because that is where doubling a number
  doubles the light. Contrast about 0.5 only makes sense on display values,
  after it. The usual order is: exposure → white balance → grading → tone
  map → sRGB → display-space effects → dither.
- **Tone mapping is not optional once the scene is HDR.** Without it,
  anything brighter than 1 clips to flat white. The curve decides how
  highlights roll off and how much colour they keep, which is most of what
  "filmic" means.

**Lookup tables (LUTs):** every control above is a function from a colour to
a colour, so all of them together can be baked into one small 3D texture
(32 or 33 texels a side) and applied with a single read. Artists grade a
screenshot in a paint program, and the same edits applied to a neutral LUT
image become the game's grade. Engines build the LUT on the GPU each frame
from the sliders; HDRP's `LutBuilder3D.compute` is that.

**In this game:** all in `post.wgsl`'s `fs_toneMap`. Exposure is a multiply
by the auto exposure (the 3D outline's 16a explains where the number comes
from). `adjustColor` is saturation, vibrance, shadow and highlight boost,
lift and gain, and gamma, in linear light. `tonemap` picks one of five
curves (ACES, AgX, ZCAM, Uncharted 2, PBR Neutral), `toDisplay` applies the
sRGB curve, and `screenEffects` then does contrast about 0.5, a tint, a fade
to a colour and coloured screen edges on display values. The gameplay
roadmap's G2 presets (hit, low health, poisoned) are curves over time
feeding those controls and the blurs of section 4. There is no LUT; the 3D
outline's 18c says why.

**Read:** Catlike Coding's
[Color Grading](https://catlikecoding.com/unity/tutorials/custom-srp/color-grading/)
builds every control in the table and then the LUT, and its
[HDR](https://catlikecoding.com/unity/tutorials/custom-srp/hdr/) chapter
does tone mapping · [Tone Mapping](https://64.github.io/tonemapping/) by
Matt Taylor compares the curves with plots · John Hable's
[Filmic Tonemapping Operators](http://filmicworlds.com/blog/filmic-tonemapping-operators/)
(the Uncharted 2 curve) · Krzysztof Narkowicz's
[ACES fit](https://knarkowicz.wordpress.com/2016/01/06/aces-filmic-tone-mapping-curve/)
· Khronos's
[PBR Neutral](https://www.khronos.org/news/press/khronos-pbr-neutral-tone-mapper-released-for-true-to-life-color-rendering-of-3d-products)
· John Novak's
[What every coder should know about gamma](https://blog.johnnovak.net/2016/09/21/what-every-coder-should-know-about-gamma/)
· Lettier's [Lookup Table](https://lettier.github.io/3d-game-shaders-for-beginners/lookup-table.html)
and GPU Gems 2's
[chapter 24](https://developer.nvidia.com/gpugems/gpugems2/part-iii-high-quality-rendering/chapter-24-using-lookup-tables-accelerate-color)
for LUTs · [ASC CDL](https://en.wikipedia.org/wiki/ASC_CDL), the film
industry's slope, offset and power, which lift, gamma and gain descend from
· Björn Ottosson's [Oklab](https://bottosson.github.io/posts/oklab/) for a
colour space where "saturation" and "hue" behave · Inigo Quilez's
[palettes](https://iquilezles.org/articles/palettes/)

---

## 3. Quantisation and dithering

**What quantisation does:** Reduces how many different values a pixel may
take. Every image is quantised somewhere: an 8-bit screen has 256 levels a
channel. Done on purpose, with far fewer levels, it is a style.

```wgsl
// n levels per channel
let quantised = floor(c * (n - 1.0) + 0.5) / (n - 1.0);
```

- **Posterisation** is that line with a small `n`: flat bands of colour.
- **Bit depth reduction** is the same with a power of two. The PlayStation
  drew in 15-bit colour, 32 levels a channel.
- **Palette quantisation** replaces each colour with the nearest one from a
  fixed list (the Game Boy's four greens, a 16-colour pixel-art palette).
  Building a good palette _from_ an image is its own problem: median cut,
  k-means, octrees.
- **Positions quantise too.** Snapping vertices to a coarse grid is the
  PlayStation's wobble; drawing at a low resolution quantises where edges
  can be.

**The problem it causes:** banding. A smooth gradient, such as a sky or a
fog bank, becomes visible steps, because many neighbouring pixels round to
the same level and then all jump together. It shows even at 8 bits in dark
scenes.

**What dithering does:** adds a small, deliberate error _before_ rounding,
different at each pixel, so that neighbouring pixels round different ways.
A region that should be 30% between two levels ends up with about 30% of
its pixels on the upper one. The eye averages the neighbourhood and sees
the in-between value. Dithering trades banding for noise, and the kinds
differ in what the noise looks like.

```wgsl
// threshold is in 0..1 and differs per pixel
let dithered = floor(c * (n - 1.0) + threshold) / (n - 1.0);
```

**The kinds:**

| Kind | Where the threshold comes from | Looks like | Notes |
| --- | --- | --- | --- |
| White noise | A hash of the pixel | TV static, clumpy | Simplest. Clumps read as dirt |
| Ordered (Bayer) | A small matrix tiled over the screen, 2×2, 4×4 or 8×8 | A regular crosshatch | The retro look. One table read, stable from frame to frame |
| Blue noise | A precomputed texture whose noise has no low frequencies | Even, fine grain with no pattern | The best looking for the cost. Needs the texture |
| Interleaved gradient noise | One line of arithmetic (Jimenez) | Fine diagonal grain | Nearly blue-noise quality with no texture |
| Error diffusion | Each pixel's rounding error is pushed onto unvisited neighbours (Floyd–Steinberg, Atkinson, Jarvis) | Organic, wormy | Best for stills. Pixels depend on each other in scan order, so it does not suit a fragment shader, and it crawls when anything moves |
| Halftone | Dots that grow with brightness, on a rotated grid | Newsprint | Clustered dots survive printing; a style on screen |
| Temporal | Any of the above with the pattern changed each frame | Shimmering, smooth when averaged | Lets temporal anti-aliasing average the noise away |

The Bayer matrix is built by recursion: start with `[[0, 2], [3, 1]]`, and
each larger one is four copies of the last, scaled by four, plus 0, 2, 3
and 1. Divide by the number of cells to get thresholds.

**Uses**, and only the second is about style:

1. **Removing banding.** Add noise of one output step (1/255) just before
   the image is written at 8 bits. Invisible, and the sky's steps vanish.
   Every engine does this last.
2. **A retro or printed look.** Quantise hard and let the dither pattern
   show: 1-bit (Return of the Obra Dinn), console palettes, the PSX.
3. **Transparency without blending.** Discard a fraction of a surface's
   pixels by threshold ("screen-door" transparency). No sorting, works in a
   G-buffer, and is how distance fade-outs and level-of-detail crossfades
   are often done.
4. **Spreading samples.** Rotate a shadow or ambient-occlusion sampling
   pattern by a per-pixel noise value, so nine taps a pixel look like many
   more after the eye, or a blur, averages neighbours. It is the same
   trade: banding for noise.

**The hard part of the retro look is motion.** A screen-space pattern stays
fixed while the scene slides under it, which reads as a dirty window, and a
1-bit image flickers as surfaces cross thresholds. Lucas Pope's Obra Dinn
devlog is the best account of fighting that.

**In this game:**

- `fs_toneMap` adds `gradientNoise` (interleaved gradient noise) scaled to
  1/255, against banding. Use 1.
- `psxColour` is the PSX look's colour step, use 2: the display value as 8
  bits, the PlayStation's own 4×4 offsets added (−4 to +3), the low three
  bits dropped, leaving 15-bit colour. Indoors it drops two bits and halves
  the dither. It runs last so nothing smooths the steps, and FXAA is
  skipped for the same reason.
- `world.wgsl`'s `psxSnap` quantises vertex positions to the same grid, and
  `psxCellUv` makes the picture one read per cell.
- The soft shadows turn their nine taps by interleaved gradient noise (the
  3D outline's 13c). Use 4.

**Read:** Surma's [Ditherpunk](https://surma.dev/things/ditherpunk/), the
best single article, with every kind side by side · Tanner Helland's
[eleven error-diffusion algorithms](https://tannerhelland.com/2012/12/28/dithering-eleven-algorithms-source-code.html)
· Bart Wronski's three parts:
[simple quantisation](https://bartwronski.com/2016/10/30/dithering-part-one-simple-quantization/),
[golden ratio and blue noise](https://bartwronski.com/2016/10/30/dithering-part-two-golden-ratio-sequence-blue-noise-and-highpass-and-remap/),
[real-world 2D dithering](https://bartwronski.com/2016/10/30/dithering-part-three-real-world-2d-quantization-dithering/)
· Mikkel Gjøl's [Banding in Games](https://loopit.dk/banding_in_games.pdf)
(Playdead, INSIDE): where banding comes from in a whole pipeline and how to
dither each stage · Alan Wolfe's
[What the heck is blue noise](https://blog.demofox.org/2018/01/30/what-the-heck-is-blue-noise/)
and his
[interleaved gradient noise](https://blog.demofox.org/2022/01/01/interleaved-gradient-noise-a-different-kind-of-low-discrepancy-sequence/)
· Christoph Peters's [free blue noise textures](http://momentsingraphics.de/BlueNoise.html)
· Lucas Pope's
[Obra Dinn dithering devlog](https://forums.tigsource.com/index.php?topic=40832.msg1363742#msg1363742)
· psx-spx's [GPU page](https://psx-spx.consoledev.net/graphicsprocessingunitgpu/),
the source of `psxColour`'s table · Acerola's
[Godot-PSX](https://github.com/GarrettGunnell/Godot-PSX), which G1c follows
· Wikipedia's [Ordered dithering](https://en.wikipedia.org/wiki/Ordered_dithering),
[Floyd–Steinberg](https://en.wikipedia.org/wiki/Floyd%E2%80%93Steinberg_dithering),
[Color quantization](https://en.wikipedia.org/wiki/Color_quantization) and
[Halftone](https://en.wikipedia.org/wiki/Halftone) · Lettier's
[Posterization](https://lettier.github.io/3d-game-shaders-for-beginners/posterization.html)
and [Pixelization](https://lettier.github.io/3d-game-shaders-for-beginners/pixelization.html)

---

## 4. Blur: the effect inside the other effects

**What it does:** Replaces each pixel with a weighted average of its
neighbourhood. On its own it is out-of-focus glass. Inside other effects it
is everything: bloom is a blur of the bright parts, depth of field is a
blur that varies with depth, soft shadows blur a yes/no answer, ambient
occlusion is blurred to hide its noise, sharpening and edge detection
subtract a blur from the image.

**How it works:** a **kernel**, a small grid of weights that sum to one.

- **Box:** every weight equal. Cheap, and bright points turn into squares.
- **Gaussian:** a bell curve. The standard, and **separable**: blur
  horizontally into a second texture, then blur that vertically, and a
  9×9 kernel costs 18 reads a pixel instead of 81.
- **The linear-sampling trick:** a bilinear read between two texels returns
  their weighted average for free, so a 9-tap Gaussian fits in 5 reads.
- **Downsample, blur, upsample:** a wide blur at full size is expensive; the
  same blur on a half or quarter size image is cheap and looks the same.
  Chains of half-size images are how every wide blur is made.
- **Kawase and dual filtering:** a few diagonal taps per level on the way
  down and up. Most blur per read; what mobile engines use.
- **Disc and bokeh:** taps spread over a circle, for lens-shaped blur.
- **Radial and directional:** taps along a line toward a point, or along
  the direction of motion. God rays, zoom blur, motion blur.
- **Bilateral:** a blur whose weights also fall with difference in depth or
  colour, so it stops at edges. Used to smooth AO and to upscale
  half-resolution effects without leaking across silhouettes.

**In this game:** `bloom.wgsl`'s `fs_down` (13 taps), `fs_tent` and
`fs_blur` (a separable Gaussian, ping-ponging); `post.wgsl`'s `sceneColor`
(16 taps on a golden-angle disc, each also pulled toward the centre for the
radial blur: G2's blur, radial blur and double vision); `hbao.wgsl`'s 4×4
box over the AO; `godRays.wgsl`'s `fs_radialBlur` (200 taps toward the
sun).

**Read:** Lettier's [Blur](https://lettier.github.io/3d-game-shaders-for-beginners/blur.html)
· Daniel Rákos's
[Efficient Gaussian blur with linear sampling](https://www.rastergrid.com/blog/2010/09/efficient-gaussian-blur-with-linear-sampling/)
· Catlike Coding's [Bloom](https://catlikecoding.com/unity/tutorials/advanced-rendering/bloom/),
whose first half is the downsample-and-upsample blur built step by step ·
Lettier's [Sharpen](https://lettier.github.io/3d-game-shaders-for-beginners/sharpen.html)

---

## 5. Bloom

**What it does:** Makes bright things glow past their edges, as light does
in a real lens or eye. It is what tells the viewer "this is brighter than
the screen can show": a lamp, the sun on water, lava.

**How it works:**

1. **Pick the bright parts.** Keep what is above a threshold (with a soft
   knee so the cut does not pop), or keep everything at a low weight.
2. **Blur them widely**, with a chain of half-size images (4).
3. **Add the levels back up**, smallest first, so the glow has a tight core
   and a wide halo.
4. **Add the result onto the scene**, before tone mapping.

**What makes it good or bad:**

- **It needs HDR.** With colours clamped at 1, a white wall and the sun are
  the same value and both glow. With HDR the sun is 50 and the wall is 0.8.
- **Fireflies.** One very bright pixel flickers into a blinking blob. The
  first downsample weights each sample by `1 / (1 + luma)` (the "Karis
  average") to tame it.
- **The threshold is a tuning knob, not physics.** The physically based
  version drops it: blur the whole image and blend a few percent of it
  back. Subtler and more stable.
- **Lens dirt** multiplies the glow by a smudge texture, so light sources
  seem to catch dust on the lens.

**In this game:** `bloom.wgsl`, walked through in the 3D outline's 16b:
`fs_filter` adds bright pixels to what emissive blocks already wrote,
`fs_down` and `fs_tent` and `fs_blur` build two blur chains, and `fs_apply`
adds the result with three lens dirt textures. The god rays ride in on the
same apply.

**Read:** LearnOpenGL's [Bloom](https://learnopengl.com/Advanced-Lighting/Bloom)
and [Physically Based Bloom](https://learnopengl.com/Guest-Articles/2022/Phys.-Based-Bloom)
· Catlike Coding's [Bloom](https://catlikecoding.com/unity/tutorials/advanced-rendering/bloom/)
· Jorge Jimenez's
[Next Generation Post Processing in Call of Duty: Advanced Warfare](https://www.iryoku.com/next-generation-post-processing-in-call-of-duty-advanced-warfare/),
the source of the 13-tap downsample · Lettier's
[Bloom](https://lettier.github.io/3d-game-shaders-for-beginners/bloom.html)
· HDRP's `BloomPrefilter.compute`, `BloomBlur.compute` and
`BloomUpsample.compute`, the three steps as three files

---

## 6. Fog and volumetric lighting

**What it does:** Makes the air visible. Distant things fade toward a
colour, which gives depth and hides where the world stops being drawn. In
its full form, light itself shows in the air: shafts through a window,
beams under trees, a glow around a lamp in mist.

**How it works**, cheapest first:

1. **Distance fog.** Blend each surface toward a fog colour by how far away
   it is: `mix(fog, c, f)`.
   - Linear: `f = (end - d) / (end - start)`.
   - Exponential: `f = exp(-density * d)`. This is the real law for light
     crossing a uniform medium (Beer–Lambert).
   - Exponential squared: `f = exp(-pow(density * d, 2.0))`. Clear nearby,
     then a wall.
2. **Height fog.** Density falls with altitude, so valleys fill and
   hilltops stand clear. The amount along a view ray has a closed form, so
   it costs no more than distance fog.
3. **A fog colour that depends on direction.** Blend the fog toward the
   sun's colour when looking at the sun, or read it from the sky. A cheap
   way to fake light scattering.
4. **God rays as a post pass.** Draw the light source, mask it by what is
   in front, and blur radially away from its screen position. Convincing
   and cheap, and it stops working the moment the light leaves the screen.
5. **Ray-marched volumetrics.** For each pixel, step along the view ray;
   at each step ask the shadow map "is this point of air lit?", and add a
   little light if so, dimmed by the fog between there and the camera.
   This gives true shafts from any light, on or off screen. It is run at
   half resolution, with each pixel's starting distance dithered (3) and
   the result blurred across depth edges (4), or it costs too much.
6. **Froxel volumes.** A low-resolution 3D texture fitted to the view
   frustum holds fog density and light for each cell; a compute shader
   fills it and accumulates front to back; every surface and particle then
   reads its fog with one lookup. What current engines do.

The two words in the maths: **extinction** (how much light the fog removes
on the way through) and **in-scattering** (how much light the fog sends
toward the eye). A **phase function** says how much scatters in each
direction; Henyey–Greenstein is the usual one, and its forward peak is why
fog glows around the sun.

**In this game:** kinds 1 to 4. `chunkFaces.wgsl`'s `computeFog` and
`applyFog` fade faces by distance and height toward a copy of the sky (the
3D outline's 14b), so the fog colour follows the view direction.
`world.wgsl`'s `applySnowFog` is the snow's whiteout (indoors, only on what
the open sky lights). `computeFogUnderWater` darkens with distance under
water.
`godRays.wgsl` is kind 4 (the 3D outline's 18a). There are no ray-marched
volumetrics; the three shadow cascades they would read already exist.

**Read:** Inigo Quilez's [Better Fog](https://iquilezles.org/articles/fog/):
height fog and sun-tinted fog in a page · Lettier's
[Fog](https://lettier.github.io/3d-game-shaders-for-beginners/fog.html) ·
GPU Gems 3's
[Volumetric Light Scattering as a Post-Process](https://developer.nvidia.com/gpugems/gpugems3/part-ii-light-and-shadows/chapter-13-volumetric-light-scattering-post-process)
(kind 4) · Alexandre Pestana's
[Volumetric Lights](https://www.alexandre-pestana.com/volumetric-lights/)
(kind 5, with the dither and the bilateral upsample) · Bart Wronski's
[Volumetric Fog](https://bartwronski.com/wp-content/uploads/2014/08/bwronski_volumetric_fog_siggraph2014.pdf)
(kind 6, Assassin's Creed IV) and Sébastien Hillaire's Frostbite talk in the
[SIGGRAPH 2015 Advances course](https://advances.realtimerendering.com/s2015/index.html)
· HDRP keeps this outside the post folder, under
[`Runtime/Lighting`](https://github.com/Unity-Technologies/Graphics/tree/ce1905322722287c1420a6d85de14158c1648a84/Packages/com.unity.render-pipelines.high-definition/Runtime/Lighting)
(`VolumetricLighting`, `AtmosphericScattering`)

---

## 7. Edge detection

**What it does:** Finds where the image changes sharply. The output is a
mask, bright on edges and dark elsewhere. Rarely shown by itself; it is the
first step of outlines, anti-aliasing, sharpening and most painterly
filters.

**How it works:** an edge is a large difference between neighbours, so
every detector is a kernel (4) with positive weights on one side and
negative on the other.

| Operator | What it computes | Notes |
| --- | --- | --- |
| Finite difference | This pixel minus the next, each way | Two reads. Noisy |
| Roberts cross | Two diagonal differences | Four reads. Thin lines |
| Sobel | A 3×3 gradient each way, then `length(vec2(gx, gy))` | The default. Also gives the edge's direction |
| Laplacian | The centre minus the average of its neighbours | Direction-free. Amplifies noise |
| Difference of Gaussians | A narrow blur minus a wide one | Picks out one scale of detail. The base of inked and stippled looks (XDoG) |
| Canny | Blur, Sobel, thin to one pixel, keep connected strong edges | Clean single-pixel lines. Several passes |

Sobel's horizontal kernel is `[[-1, 0, 1], [-2, 0, 2], [-1, 0, 1]]`, and
the vertical one is the same turned a quarter.

**What you run it on matters more than which operator:**

- **Colour or luma** finds edges in textures and shadows too, which is
  right for anti-aliasing and wrong for outlines.
- **Depth** finds silhouettes: where one object stops and something far
  behind begins. It misses a crease between two faces at the same depth and
  fires falsely on surfaces seen at a glancing angle.
- **Normals** find creases and corners. It misses a silhouette between
  parallel surfaces.
- **Depth and normals together** are the standard outline. Object or
  material IDs, when there is a buffer of them, give the cleanest of all.

**Uses:** outlines for toon and comic styles · **anti-aliasing**: FXAA
finds luma edges and blurs along them, SMAA finds them and reconstructs
their shape · **sharpening**: add the difference between the image and its
blur back onto the image · **edge-aware filters**: blurs and upscalers that
refuse to cross an edge · **stylisation**: Kuwahara's oil-paint look,
ASCII and hatching.

**In this game:** only inside FXAA. `fs_fxaa` reads the luma of a pixel and
its neighbours, treats a range above `edgeMinThreshold` as an edge, decides
whether it runs horizontally or vertically from second differences, and
blends along it. There are no outlines. The G-buffer already holds
view-space positions and normals, which is everything a depth-and-normal
outline pass reads.

**Read:** Lettier's [Outlining](https://lettier.github.io/3d-game-shaders-for-beginners/outlining.html)
· Roystan's [Outline Shader](https://roystan.net/articles/outline-shader/),
depth and normals together, with the glancing-angle fix · Alexander Ameye's
[5 ways to draw an outline](https://ameye.dev/notes/rendering-outlines/),
which compares post-process edges with the geometric ways · Wikipedia's
[Sobel operator](https://en.wikipedia.org/wiki/Sobel_operator),
[Canny edge detector](https://en.wikipedia.org/wiki/Canny_edge_detector),
[Difference of Gaussians](https://en.wikipedia.org/wiki/Difference_of_Gaussians)
and [Kuwahara filter](https://en.wikipedia.org/wiki/Kuwahara_filter) ·
Winnemöller's [XDoG paper](https://users.cs.northwestern.edu/~sco590/winnemoeller-cag2012.pdf)
· Simon Rodriguez's
[Implementing FXAA](http://blog.simonrodriguez.fr/articles/2016/07/implementing_fxaa.html)
and [SMAA](https://www.iryoku.com/smaa/) for edges put to work

---

## 8. Overlays and blend modes

**What it does:** Puts a second image on top of the frame: a vignette, film
grain, dirt on the lens, scanlines, blood at the screen's edges, rain on
the glass. The effect is in two choices: what the layer is, and the
**blend mode** that combines it with what is underneath.

**The blend modes**, for a base `a` and a layer `b`:

| Mode | Formula | What it is for |
| --- | --- | --- |
| Normal | `mix(a, b, alpha)` | Covering. UI, decals |
| Add | `a + b` | Light. Glows, flares, sparks. Only brightens |
| Multiply | `a * b` | Shade. Vignettes, dirt, shadows. Only darkens |
| Screen | `1 - (1 - a) * (1 - b)` | A soft add that never clips |
| Overlay | `a < 0.5 ? 2ab : 1 - 2(1 - a)(1 - b)` | Multiply in the shadows, screen in the highlights. Adds contrast and texture at once; the classic way to lay grain or a paper texture over a picture |
| Soft light | A gentler overlay | Subtle texture |
| Colour dodge, burn | `a / (1 - b)`, `1 - (1 - a) / b` | Harsh brightening and darkening |

**The common layers:**

- **Vignette:** darker toward the corners. A multiply by a function of the
  distance from the centre.
- **Film grain:** animated noise, usually overlaid so mid-greys take the
  most.
- **Lens dirt:** a smudge texture that shows only where bright light hits
  it, so it is multiplied into the bloom, not laid over the image.
- **Scanlines, masks, CRT:** the picture multiplied by a line pattern and a
  red, green, blue stripe mask, with the image bent as a glass tube bends
  it.
- **Screen-space splats:** blood, mud, raindrops. The good ones are not
  overlays at all: a drop is a small lens, so the shader reads the scene
  from an **offset coordinate** inside the drop. That is refraction, and
  it is the same trick as heat haze and the underwater wobble.

**Where in the chain:** a layer that behaves like light (lens dirt, flares)
goes before the tone mapper, in linear HDR. A layer that behaves like paint
on the screen (grain, vignette, blood, UI) goes after it, on display
values. Anything laid on before FXAA gets smoothed by it; anything after
stays crisp.

**In this game:** `post.wgsl`'s `applyVignette` (a multiply);
`screenEffects`' coloured edges and fade (normal blends by a mask);
`bloodOver` (G3's hit splatter); `rainLens` and `splatLens`, which return
an offset, a shade, a glint and a blur for each pixel, so the drops bend
the picture behind them; `bloom.wgsl`'s `fs_apply` for lens dirt; and
`crt.wgsl`, a whole pass of this section: curvature, scanlines, an aperture
mask, colour fringing and a vignette over the finished frame.

**Read:** Wikipedia's [Blend modes](https://en.wikipedia.org/wiki/Blend_modes)
for every formula · Lettier's
[Film Grain](https://lettier.github.io/3d-game-shaders-for-beginners/film-grain.html)
and [Chromatic Aberration](https://lettier.github.io/3d-game-shaders-for-beginners/chromatic-aberration.html)
· Acerola's [Post-Processing](https://github.com/GarrettGunnell/Post-Processing)
repository has each blend mode as a shader, and his
[CRT-Shader](https://github.com/GarrettGunnell/CRT-Shader) · the libretro
[CRT shader collection](https://github.com/libretro/glsl-shaders/tree/master/crt)
· John Chapman's
[Pseudo Lens Flare](https://john-chapman.github.io/2017/11/05/pseudo-lens-flare.html)
· HDRP's `UberPost.compute` (lens distortion, chromatic aberration, bloom
and vignette in one pass) and `FinalPass.shader` (grain and dither)

---

## 9. Upscaling

**What it does:** Renders the scene with fewer pixels than the screen has
and fills in the rest. Shading cost follows pixel count, so drawing at 70%
of the width and height is about half the work. The whole subject is how to
hide that.

**Spatial upscalers** use one frame:

| Method | How | Result |
| --- | --- | --- |
| Nearest | Each output pixel copies the closest source pixel | Hard blocks. Right for pixel art at whole multiples; at 2.5× some source pixels come out wider than others and shimmer in motion |
| Bilinear | Blend the four closest | Smooth and blurry |
| Sharp bilinear | Nearest inside each source pixel, a blend only across the one-pixel boundary | Crisp pixel art at any scale without shimmer |
| Bicubic, Lanczos | A wider, sharper kernel of 16 or more texels | Sharper than bilinear, with slight ringing |
| Edge-adaptive (FSR 1) | Find the local edge direction (7), stretch the kernel along it, then sharpen | Clean edges from one frame. No new detail |
| Pixel-art scalers (EPX, hqx, xBR) | Pattern rules that guess curves from pixel neighbourhoods | Smooth outlines from sprites |

**Temporal upscalers** use many frames. Each frame the camera is shifted by
a fraction of a pixel, in a repeating pattern, so over several frames every
part of every pixel gets sampled. The pass keeps a full-resolution
**history**, moves it to where things are now using **motion vectors** (a
buffer of how far each pixel moved), and blends about a tenth of the new
frame in. When the history is wrong, because something was uncovered or
changed colour, it must be rejected, usually by clamping it to the range of
colours near the pixel in the new frame; getting that wrong is ghosting.
Temporal anti-aliasing is this at equal resolution. TAAU, FSR 2 and later,
DLSS and XeSS are this to a higher resolution, the last two with a neural
network doing the blending and rejection.

**Sharpening** usually follows, since both kinds soften the image. Contrast
adaptive sharpening (CAS) sharpens less where contrast is already high, so
edges do not ring.

**Dynamic resolution** changes the render size from frame to frame to hold
a frame time, with the upscaler hiding the change.

**In this game:** the world renders at the surface's size, so there is no
upscaler. Three things are related:

- The PSX look draws the picture on a coarse grid _inside_ `fs_toneMap`:
  `psxCellUv` moves each pixel's read to the centre of its grid cell, which
  is a nearest upscale without a smaller texture. It still shades every
  screen pixel, so it is a look and not a saving.
- Block textures magnify with nearest filtering, which is the first row of
  the table applied to textures.
- FXAA is spatial anti-aliasing. For anything temporal the G-buffer has no
  motion vectors; the last frame's colour and positions are kept, for
  reflections (the 3D outline's 17b).

**Read:** Catlike Coding's
[Render Scale](https://catlikecoding.com/unity/tutorials/custom-srp/render-scale/)
(rendering small and scaling up, bicubic included) · AMD's
[FSR 1 source](https://github.com/GPUOpen-Effects/FidelityFX-FSR),
[FSR 2 source](https://github.com/GPUOpen-Effects/FidelityFX-FSR2), whose
documentation explains temporal upscaling stage by stage, and
[CAS](https://github.com/GPUOpen-Effects/FidelityFX-CAS) · Emilio López's
[Temporal AA and the quest for the Holy Trail](https://www.elopezr.com/temporal-aa-and-the-quest-for-the-holy-trail/),
the clearest account of temporal anti-aliasing · Brian Karis's
[High Quality Temporal Supersampling](https://de45xmedrsdbp.cloudfront.net/Resources/files/TemporalAA_small-59732822.pdf)
· Playdead's [temporal reprojection source](https://github.com/playdeadgames/temporal)
· Cole Cecil's
[Scaling pixel art without destroying it](https://colececil.dev/blog/2017/scaling-pixel-art-without-destroying-it/)
and csantosbh's
[Manual texture filtering for pixelated games](https://csantosbh.wordpress.com/2014/01/25/manual-texture-filtering-for-pixelated-games-in-webgl/)
(sharp bilinear) · GPU Gems 2's
[Fast Third-Order Texture Filtering](https://developer.nvidia.com/gpugems/gpugems2/part-iii-high-quality-rendering/chapter-20-fast-third-order-texture-filtering)
(bicubic in four reads) · Wikipedia's
[Pixel-art scaling algorithms](https://en.wikipedia.org/wiki/Pixel-art_scaling_algorithms)
and [Lanczos resampling](https://en.wikipedia.org/wiki/Lanczos_resampling)
· HDRP's `EdgeAdaptiveSpatialUpsampling.compute`,
`ContrastAdaptiveSharpen.compute`, `RTUpscale.hlsl` and
`TemporalAntiAliasing.shader`

---

## 10. Compression as an effect

**What it does:** Makes the picture look as if it had been saved as a bad
JPEG, streamed at a low bit rate or copied from tape. The artefacts of
lossy compression have become a look of their own.

**How JPEG damages an image**, since the effect is that process run on
purpose:

1. **Convert to luma and chroma** (YCbCr): one brightness channel, two
   colour channels.
2. **Subsample the chroma.** Keep colour at half resolution each way
   (4:2:0). The eye barely notices, and colours bleed across sharp edges.
3. **Cut the image into 8×8 blocks** and take each block's **discrete
   cosine transform**: 64 numbers saying how much of each stripe and
   checker pattern the block contains, from flat to finest.
4. **Quantise those numbers** (3), coarsely for the fine patterns. This is
   the only step that throws information away, and the quality setting is
   how coarse.
5. Transform back.

What survives is the look: **blocking** (each 8×8 block quantised on its
own, so their borders show), **ringing** (ripples beside sharp edges, where
the fine patterns that cancelled them were dropped), and **colour bleed**.

**As a shader:** steps 1 to 5 in a post pass. Each pixel finds its block,
and the transform is a sum over the block's 64 texels per coefficient, so a
direct version is expensive; it is done in two passes (forward, then
quantise and inverse), or in compute. A cheap imitation skips the
transform: quantise colour per block, keep chroma at a quarter of the
resolution, and add a little noise at block borders.

**Relatives:**

- **Datamoshing** imitates broken video. Video stores most frames as "move
  these blocks of the previous frame by these vectors", so a lost keyframe
  smears the old picture along the new motion. In a game: keep last
  frame's image and move it by the motion vectors without refreshing it.
- **VHS and analogue:** chroma at very low horizontal resolution and
  shifted sideways, luma noise, a tracking band rolling up the screen.
- **Pixel sorting**, a glitch-art cousin: sort runs of pixels by brightness.

**"Compression" also names three unrelated things**, worth knowing so the
word does not confuse:

- **Dynamic range compression** is tone mapping (2).
- **G-buffer packing** is storing normals, roughness and the like in as few
  bits as will do. The 3D outline's 11a is this game's byte budget.
- **Texture compression** (BC1–7, ASTC, ETC) is a file and memory format
  the GPU decodes as it samples. It is a loading-time matter, not a pass.

**In this game:** nothing of this kind as an effect. The nearest relatives
are `psxColour`'s bit-depth cut, and the `rg11b10ufloat` target between the
tone mapper and FXAA, whose five and six bit mantissas quantise the image
by a level or two (the 3D outline's 15).

**Read:** Wikipedia's [JPEG](https://en.wikipedia.org/wiki/JPEG), whose
worked example follows one block through every step,
[Discrete cosine transform](https://en.wikipedia.org/wiki/Discrete_cosine_transform)
and [Chroma subsampling](https://en.wikipedia.org/wiki/Chroma_subsampling)
· Acerola's [Pixel-Sorting](https://github.com/GarrettGunnell/Pixel-Sorting)
and his [post-processing playlist](https://www.youtube.com/playlist?list=PLUKV95Q13e_Un6ADYZ9NyWJ3W1R2cbCYv)

---

## 11. Particles and iterated function systems

**What particles do:** Draw things that have no surface: sparks, smoke,
dust, rain, debris, magic. Thousands of small pieces, each simple, which
read together as one effect.

**How a particle system works:**

1. **Emit:** make new particles with a position, a velocity, a lifetime and
   some randomness.
2. **Simulate:** each frame, move every particle by its velocity, change
   the velocity by gravity, drag, wind or noise, and age it.
3. **Render:** draw each one, usually as a quad turned toward the camera,
   with size, colour and opacity taken from curves over its age.
4. **Die:** recycle the slot.

**Where the simulation runs:**

- **On the CPU**, a loop over an array each frame. Fine for thousands, and
  particles can touch gameplay (collide with blocks, play a sound).
- **On the GPU**, a compute shader over a storage buffer, drawn with
  instancing straight from that buffer. Millions, and the data never
  crosses back to the CPU.
- **Nowhere.** A **stateless** particle's position is a formula of its seed
  and the time, evaluated in the vertex shader. No buffer to update. Good
  for anything that loops and does not react: rain, snow, embers, stars.

**What makes them look right:**

- **Blending.** Additive for anything that glows, with no sorting needed.
  Alpha blending for smoke and dust, which must be drawn back to front.
- **Soft particles.** Fade a particle where it nears the scene's depth, so
  a smoke quad does not show a hard line where it cuts the ground.
- **Flipbooks.** A sheet of animation frames stepped through over the
  lifetime.
- **Overdraw.** Many big see-through quads fill the same pixels over and
  over. Drawing particles into a quarter-size target and upsampling (9) is
  the standard cure.

**What an iterated function system is:** a handful of simple
transformations (each a scale, a turn and a shift) applied over and over.
Take a point, pick one of the transformations at random, apply it, plot the
result, and repeat a few million times. The points do not wander
everywhere; they settle onto one shape, the system's **attractor**, and
that shape is a fractal: it is made of smaller copies of itself, one for
each transformation. Four transformations give the Barnsley fern, three
give the Sierpinski triangle. This way of drawing one is the **chaos
game**.

**Why it sits next to particles:** an IFS _is_ a particle system whose
physics is "apply a random one of N fixed transformations". On the GPU:
keep a buffer of points, have a compute shader apply a randomly chosen
transformation to each every frame, and draw them as additive points. A
million particles fill in the whole fractal in a few frames, and animating
the transformations' numbers makes it flow.

**Fractal flames** are the elaborate version: non-linear transformations
("variations"), each point coloured by which transformations it went
through, and the image tone mapped by the **logarithm** of how many points
landed on each pixel, since densities span many orders of magnitude.

**In this game:**

- `precipitation.wgsl` is stateless. One sheet per block column around the
  camera, and the drops are drawn _on_ the sheet by a hash of the column
  and the time, not modelled one by one.
- `debris.cpp` (G4) is CPU-simulated: small cubes that fall, bounce, spin
  and shrink, drawn with the dropped-item cube renderer.
- The drops and blood on the screen (G3) are procedural overlays (8).
- There are no GPU-simulated particles and no IFS. The compute passes the
  game does have build mips (the block textures', the 3D outline's 7d),
  which is the same machinery a particle update would use.

**Read:** LearnOpenGL's [Particles](https://learnopengl.com/In-Practice/2D-Game/Particles)
(the CPU loop) · Catlike Coding's
[Particles](https://catlikecoding.com/unity/tutorials/custom-srp/particles/)
(flipbooks, soft particles, distortion) · the WebGPU samples'
[particles](https://webgpu.github.io/webgpu-samples/?sample=particles) and
[compute boids](https://webgpu.github.io/webgpu-samples/?sample=computeBoids),
GPU simulation in this API · WebGPU Fundamentals'
[Compute Shaders](https://webgpufundamentals.org/webgpu/lessons/webgpu-compute-shaders.html)
· GPU Gems 3's
[High-Speed, Off-Screen Particles](https://developer.nvidia.com/gpugems/gpugems3/part-iv-image-effects/chapter-23-high-speed-screen-particles)
· Wikipedia's [Iterated function system](https://en.wikipedia.org/wiki/Iterated_function_system),
[Chaos game](https://en.wikipedia.org/wiki/Chaos_game),
[Barnsley fern](https://en.wikipedia.org/wiki/Barnsley_fern) (the four
transformations, with their numbers) and
[Fractal flame](https://en.wikipedia.org/wiki/Fractal_flame) · Scott
Draves's [The Fractal Flame Algorithm](https://flam3.com/flame_draves.pdf)
· Acerola's
[Iterated-Function-Systems](https://github.com/GarrettGunnell/Iterated-Function-Systems)
("fractal particles")

---

## 12. Avoiding visible tiling

**What the problem is:** One texture repeated across a large surface. The
eye is very good at finding a repeating feature, and from a distance the
repeats line up into a grid. More texture resolution does not help; the
period is the problem.

**The ways out**, roughly cheapest first:

0. **Make the period longer.** One picture drawn across several tiles, each
   tile showing its slice. The repeat is still there, several times
   farther apart.
1. **Vary each tile.** Hash the tile's integer coordinate and use it to
   rotate, mirror or offset the texture in that tile. Free, but the
   texture's edges must match under those changes, or seams show.
2. **Use variants.** Several versions of the texture, chosen per tile by
   the hash. Minecraft's block models do this, with rotations, for grass,
   dirt, sand and stone.
3. **Break it up at a larger scale.** Multiply by a low-frequency noise or
   a second, much larger texture ("macro variation"), so no two repeats
   have the same brightness or tint. Biome tints and height-based colour
   are this.
4. **Blend two scales.** The same texture sampled small and large, mixed by
   distance. Detail up close, no pattern far away.
5. **Blend between offset copies.** Sample the texture at two or three
   different offsets and blend between them by a noise value that changes
   slowly across the surface. No seams, but blending blurs contrast.
6. **Stochastic and hex tiling.** Cut the plane into triangles or hexagons,
   give each a random offset into the texture, and blend at the borders
   with an operator that preserves contrast. Works on any texture with no
   repeat visible at all, for three reads.
7. **Wang tiles.** A small set of tiles whose edges are colour-coded so
   they can be laid out without ever repeating a large pattern.
8. **Cover it.** Decals, edge wear, overlays where two materials meet.

Two traps. **Mip seams:** a random offset per tile makes the texture
coordinate jump at tile borders, the GPU reads that jump as "far away" and
picks a tiny mip, and a line appears; the fix is to take the derivatives
from the unbroken coordinate and pass them in (`textureSampleGrad`, the 3D
outline's "Uniformity decides which sample function"). **Triplanar
mapping** is often named here but solves a different problem: stretching on
surfaces with no good coordinates. A triplanar surface still tiles.

**In this game:** way 0, and less need than in most games: a block face is
one small picture, repetition at block scale is the style, and the world's
shapes break it up. A **spanned texture** covers several blocks each way
(`BlocksLoader::spannedTextures`); `chunkFaces.wgsl`'s `spannedLayer` picks
which slice a face shows from the block's integer position, in the vertex
stage. The same position hashed could pick a rotation or a variant layer
with no new data per face (ways 1 and 2); nothing does yet. The water's
maps tile by world position (the 3D outline's 18-parity).

**Read:** Inigo Quilez's
[Texture repetition](https://iquilezles.org/articles/texturerepetition/):
ways 1, 5 and a variant of 6 in three short shaders, mip fix included ·
Unity's [Procedural Stochastic Texturing](https://unity.com/blog/engine-platform/procedural-stochastic-texturing-in-unity)
and the research behind it, Deliot and Heitz's
[Tiling and Blending](https://eheitzresearch.wordpress.com/738-2/) and
Heitz and Neyret's
[Histogram-Preserving Blending](https://eheitzresearch.wordpress.com/722-2/)
· Morten Mikkelsen's
[Practical Real-Time Hex-Tiling](https://jcgt.org/published/0011/03/05/)
· Wikipedia's [Wang tile](https://en.wikipedia.org/wiki/Wang_tile) ·
Catlike Coding's
[Triplanar Mapping](https://catlikecoding.com/unity/tutorials/advanced-rendering/triplanar-mapping/)
· The Book of Shaders on [random](https://thebookofshaders.com/10/) and
[noise](https://thebookofshaders.com/11/), for the hash everything above
starts from

---

## 13. Reflections

**What it does:** Shows the surroundings in a surface: sky in water, a room
in a polished floor, a highlight sliding over metal. Much of what makes a
material look wet, metallic or smooth is its reflection.

**Two halves.** _What is reflected_: find the colour arriving along the
mirror direction. _How much shows_: **Fresnel** says every surface reflects
more at a glancing angle (water is a window looking down and a mirror
toward the horizon), and **roughness** says how blurred the reflection is.

**Ways to find the reflected colour:**

| Method | How | Good | Bad |
| --- | --- | --- | --- |
| Environment map | Look the direction up in a cubemap of the sky or of the scene captured from one point | Cheap, never fails | Wrong for anything near, unless corrected for the room's shape |
| Planar | Draw the scene a second time, mirrored in the surface | Exact | Only flat surfaces, and a whole extra scene draw for each |
| Screen space (SSR) | March the reflected ray through the depth buffer until it passes behind something, and take the screen's colour there | Reflects the real, moving scene for the cost of a post pass | Only what is on screen. Fades at the screen's edges and has holes behind objects |
| Ray traced | Trace the ray against the real scene | Correct | Needs hardware and a denoiser |

Real games stack them: SSR where it hits, a local cubemap where it misses,
the sky behind that. Rough surfaces read a blurrier mip of the environment
or blur the SSR result.

**In this game:** SSR inside the lit shader, for faces smoother than 0.45
and for water: `chunkFaces.wgsl`'s `ssrRayMarch`, `ssrBinarySearch` and
`reflectSurface`, reading _last frame's_ positions and colour (the 3D
outline's 17b has the march and the history). Other faces mix the
reflection in by Fresnel and roughness, and a missed ray keeps the
surface's own colour: the environment maps a fallback would read are not
built (the 3D outline's 12 and 14 say why). Water has a fallback all the
same, the sky itself worked out from two colours (`skyColourToward`), and
its own Fresnel; section 17 walks through it.

**Read:** David Lettier's
[Screen Space Reflection](https://lettier.github.io/3d-game-shaders-for-beginners/screen-space-reflection.html)
· McGuire and Mara's
[Efficient GPU Screen-Space Ray Tracing](https://jcgt.org/published/0003/04/04/),
the march done properly in pixels · Sébastien Lagarde's
[parallax-corrected cubemaps](https://seblagarde.wordpress.com/2012/09/29/image-based-lighting-approaches-and-parallax-corrected-cubemap/)
· LearnOpenGL's [Specular IBL](https://learnopengl.com/PBR/IBL/Specular-IBL)
for roughness and environment maps · Catlike Coding's
[Looking Through Water](https://catlikecoding.com/unity/tutorials/flow/looking-through-water/)
and GPU Gems'
[Effective Water Simulation from Physical Models](https://developer.nvidia.com/gpugems/gpugems/part-i-natural-effects/chapter-1-effective-water-simulation-physical-models)
· Acerola's [Water](https://github.com/GarrettGunnell/Water)

---

## 14. Shadows

**What it does:** Darkens what the light cannot reach. Shadows are what fix
objects to the ground and say where the light is; a scene without them
looks as if everything floats.

**How a shadow map works:** draw the scene's depth from the light's point
of view into a texture. Then, shading a pixel from the camera, work out
where that point falls in the light's view and compare its distance from
the light with the stored one. Farther than what the light saw means
something is in the way.

**The problems, which are the whole subject:**

- **Acne.** A surface shadows itself in stripes, because the map's texels
  are coarser than the screen's pixels. Fixed with a **bias**, a small
  offset along the light's direction or the surface's normal.
- **Peter-panning.** Too much bias, and the shadow comes loose from the
  object's feet.
- **Resolution.** One map over a whole view is far too coarse near the
  camera. **Cascades** use several maps, small and sharp nearby, large and
  coarse far away.
- **Swimming.** Shadow edges crawl as the camera moves, unless the map
  moves in whole texel steps.
- **Hard, stair-stepped edges.** Averaging the _colour_ of the map does
  nothing useful; the yes-or-no _answers_ have to be averaged.
  **Percentage-closer filtering** takes several comparisons around the
  point and averages them; turning the pattern per pixel (3) hides its
  shape.

**Kinds beyond the basic map:**

| Kind | What it adds |
| --- | --- |
| PCSS | Edges that widen with distance from the caster, as real shadows do. Searches the map for blockers first |
| Variance and exponential maps (VSM, ESM) | Maps that _can_ be blurred like images. Soft for cheap, with light leaking where shadows overlap |
| Cube shadow maps | Six maps around a point light |
| Contact (screen-space) shadows | A short march through the depth buffer toward the light, for the fine detail a map misses |
| Baked light | Light worked out ahead of time and stored. Free at run time, cannot move |
| Ambient occlusion | Not a shadow from any light: a darkening of creases and corners, where less of the sky is visible. SSAO, HBAO and GTAO estimate it from the depth buffer |
| Ray traced | The comparison done against the real geometry |

**In this game:** three layers.

- **Baked light.** Every face carries a sky light and a block light level
  (packed as `sky << 4 | block`), flood-filled through the blocks as
  Minecraft does. This is what makes caves dark and torches work.
- **Sun shadow maps.** Three cascades with a comparison sampler,
  `lighting.wgsl`'s `sunShadow`; soft shadows are nine taps on a disc
  turned by interleaved gradient noise. The 3D outline's 13.
  Keeping them steady as the sun moves, and why grass is left out of them,
  is worked through in 20.
- **Ambient occlusion**, `hbao.wgsl`. The 3D outline's 17a.

**Read:** LearnOpenGL's
[Shadow Mapping](https://learnopengl.com/Advanced-Lighting/Shadows/Shadow-Mapping),
[Point Shadows](https://learnopengl.com/Advanced-Lighting/Shadows/Point-Shadows)
and [Cascaded Shadow Mapping](https://learnopengl.com/Guest-Articles/2021/CSM)
· Microsoft's
[Common Techniques to Improve Shadow Depth Maps](https://learn.microsoft.com/en-us/windows/win32/dxtecharts/common-techniques-to-improve-shadow-depth-maps)
and [Cascaded Shadow Maps](https://learn.microsoft.com/en-us/windows/win32/dxtecharts/cascaded-shadow-maps),
still the best list of every artefact and its fix · Matt Pettineo's
[A Sampling of Shadow Techniques](https://therealmjp.github.io/posts/shadow-maps/),
the filtering kinds compared · NVIDIA's
[Percentage-Closer Soft Shadows](https://developer.download.nvidia.com/shaderlibrary/docs/shadow_PCSS.pdf)
· Bend Studio's
[Screen Space Shadows](https://www.bendstudio.com/blog/inside-bend-screen-space-shadows/)
· LearnOpenGL's [SSAO](https://learnopengl.com/Advanced-Lighting/SSAO) and
Jimenez's
[Practical Real-Time Strategies for Accurate Indirect Occlusion](https://www.activision.com/cdn/research/Practical_Real_Time_Strategies_for_Accurate_Indirect_Occlusion_NEW%20VERSION_COLOR.pdf)
(GTAO)

---

## 15. Other effects worth knowing

Shorter, because each is a variation on a block above.

| Effect | What it does | Built from | In this game | Read |
| --- | --- | --- | --- | --- |
| Anti-aliasing | Smooths stair-stepped edges. MSAA takes extra samples at triangle edges; FXAA and SMAA find edges in the image; TAA averages frames | Edge detection (7), temporal history (9) | FXAA, `fs_fxaa` | Catlike Coding's [FXAA](https://catlikecoding.com/unity/tutorials/advanced-rendering/fxaa/) |
| Sharpening | Makes detail crisper: add back the image minus its blur | Blur (4) | No | Lettier's [Sharpen](https://lettier.github.io/3d-game-shaders-for-beginners/sharpen.html), [CAS](https://github.com/GPUOpen-Effects/FidelityFX-CAS) |
| Depth of field | Blurs what is nearer or farther than the focus distance | A blur radius per pixel from depth, then a disc blur (4) | No | Catlike Coding's [Depth of Field](https://catlikecoding.com/unity/tutorials/advanced-rendering/depth-of-field/), GPU Gems' [survey](https://developer.nvidia.com/gpugems/gpugems/part-iv-image-processing/chapter-23-depth-field-survey-techniques) |
| Motion blur | Smears what moves fast | Motion vectors, a directional blur (4) | No | GPU Gems 3's [chapter 27](https://developer.nvidia.com/gpugems/gpugems3/part-iv-image-effects/chapter-27-motion-blur-post-processing-effect), Lettier's [Motion Blur](https://lettier.github.io/3d-game-shaders-for-beginners/motion-blur.html) |
| Chromatic aberration | Colour fringes toward the screen's edges | The red, green and blue channels read at slightly different coordinates | In `crt.wgsl` (fringing) and the water's caustics | Lettier's [Chromatic Aberration](https://lettier.github.io/3d-game-shaders-for-beginners/chromatic-aberration.html) |
| Refraction and distortion | Bends what is behind glass, water, heat or a raindrop | Reading the scene at an offset coordinate | The underwater warp, what is under the water shifted by its waves' tilt (17), the drops on the lens | Catlike Coding's [Looking Through Water](https://catlikecoding.com/unity/tutorials/flow/looking-through-water/) |
| Lens flare | Ghosts and streaks from a bright light | Sprites along the line through the screen centre, or a flipped and blurred bright pass | The sun's flare (the 3D outline's 18b) | John Chapman's [Pseudo Lens Flare](https://john-chapman.github.io/2017/11/05/pseudo-lens-flare.html) |
| Auto exposure | Adapts brightness over time, as an eye does | The image's average or histogram, read back | Yes (the 3D outline's 16a) | Catlike Coding's [HDR](https://catlikecoding.com/unity/tutorials/custom-srp/hdr/) |
| Ambient occlusion | Darkens creases and contact points | Depth and normals sampled around each pixel | `hbao.wgsl` | LearnOpenGL's [SSAO](https://learnopengl.com/Advanced-Lighting/SSAO) |
| Pixelation | Big square pixels | Snapping the read coordinate to a grid | The PSX look's `psxCellUv` | Lettier's [Pixelization](https://lettier.github.io/3d-game-shaders-for-beginners/pixelization.html) |
| Toon shading | Flat bands of light, inked outlines | Quantised lighting (3), edge detection (7) | No | Roystan's [Outline Shader](https://roystan.net/articles/outline-shader/) |
| Noise | Structured randomness: clouds, terrain, wobble, variation | Hashes blended across a grid (value, gradient, simplex, cellular) | Throughout: rain, drops, dither, the SSR jitter | The Book of Shaders [10](https://thebookofshaders.com/10/) and [11](https://thebookofshaders.com/11/), Jarzynski and Olano's [Hash Functions for GPU Rendering](https://jcgt.org/published/0009/03/02/) |
| Signed distance fields | Shapes as "how far to the surface" functions: crisp text, soft shadows, whole ray-marched scenes | A distance function, marched or thresholded | No | Inigo Quilez's [distance functions](https://iquilezles.org/articles/distfunctions/) |
| Fur and grass shells | Volume from stacked see-through layers | The same mesh drawn many times, pushed out along its normal | For looking at: `vs_shell` in `chunkFaces.wgsl`, on the grass tops (the render roadmap's S0), off unless turned on | Acerola's [Shell-Texturing](https://github.com/GarrettGunnell/Shell-Texturing) |

**The order of a post chain** is itself a topic, because most effects only
make sense on one side of another: depth of field and motion blur before
bloom (so blurred highlights bloom), bloom before tone mapping (it is
light), grading around the tone mapper (2), grain and dither last. Unity's
[post-processing execution order](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@14.0/manual/Post-Processing-Execution-Order.html)
is one engine's answer as a diagram; section 1 has this game's.

---

## 16. Worked example: the held torch's light

One effect built from the blocks above, with what was considered at each
choice. A torch in the hand lights the ground around the player in a few
bands that dim outward, the bands' edges dithered into each other, at night,
in rain and in snow. The code is `heldLight.wgsl` (the bands),
`world.wgsl`'s `heldLightLevel` (where the threshold comes from),
`lighting.wgsl`'s `withHeldLight` (how it joins the rest of the light) and
`precipitation.wgsl`'s `heldLightOnDrop`.

**What kind of light (14).** Three candidates:

- A physically based point light, as the light blocks are: a smooth
  falloff, brighter on surfaces that face it. Rejected: it has no bands to
  begin with, and a light at the viewer makes every visible surface face
  it, so the facing term adds nothing.
- A shadow-mapped light. Not needed: the light is where the eye is, so
  whatever the eye can see, the light can reach. A light at the viewer
  never needs a shadow map.
- **A block light that walks with the player.** Chosen. The game's baked
  light is already a level from 0 to 15 that falls with distance, and a
  level is a band. So the held light is one more block light level, by
  distance alone, and the face takes the brighter of it and its baked one.
  That one `max` gives the rest for free: daylight drowns the torch as it
  drowns a torch block, the warm tint and the per-face shading come from
  the existing ambient code, and nothing new is added to the lit colour.

**Quantisation (3).** The level is the continuous falloff quantised: twelve
blocks' reach in five bands, so levels 14, 11, 8, 6 and 3. Fewer, wider
steps than a torch block's one level a block, because a step has to be a
few blocks wide to read as a band from eye height.

**Dithering (3).** Each choice in the table of kinds was a decision:

- **Which kind.** Ordered, a 4×4 Bayer matrix. White noise looks like
  dirt, error diffusion cannot run in a fragment shader, and blue noise
  needs a texture; a Bayer pattern is also the one that looks like pixel
  art, which suits blocks.
- **Where the pattern lives.** On the world, not the screen. The threshold
  is looked up by the world's texel (16 to a block), so the pattern is
  painted on the ground and stays put when the camera turns. A screen
  pattern would slide over the world like dirt on a window, which is the
  motion problem section 3 warns about.
- **What is dithered.** Only a band's edge. Dithering the whole falloff
  would turn the bands into one smooth, grainy gradient; here 45% of each
  band's width blends into the next and the rest stays flat.
- **Per texel, not per pixel.** The distance is measured to the texel's
  centre, so a band's edge runs along texels as the block's picture does,
  and a texel is never cut in two by a ring.

One trap worth knowing: a block face lies exactly on a texel boundary, so
flooring its position flickers between two texels. The lookup steps half a
texel in from the surface first.

**Fog (6).** Checked against the numbers before writing anything. The near
haze, rain included, removes well under a thousandth of the light inside
twelve blocks, so it needed nothing. The snow's whiteout does matter: by
twelve blocks it has replaced about 40% of the lit colour with the fog's,
which at night is dark, so it swallowed the outer bands. The fix is to
light the fog as well (in-scattering): `world.wgsl`'s `applySnowFog` takes
the fog's colour, inside the torch's reach, as what snow looks like at that
band's light level, when that is brighter than the night's. The fog over a
band is then as bright as the band, and the bands hold through the
whiteout. Beyond the reach the fog is untouched, so the torch puts no veil
over the distance. Ray-marched volumetrics were considered and set aside:
the light is at the eye, so the fog it lights depends only on distance,
which a formula gives without a march.

**Particles (11).** The rain and snow are stateless, drawn on sheets, so
there is no particle to hand a light to; the fragment works out its own
distance and takes the same band. The dither threshold there is the lane's
own random number, so a whole streak falls on one side of an edge instead
of being cut by a pattern.

**Colour (2).** The warm tint is the one the ambient code already gives
block light, applied in linear light before the tone mapper, so auto
exposure and grading treat it as any other light.

Checked in scripted screenshots: clear night with and without the torch,
clear day (no change, as intended), rain at night, snow at night with the
fog lit and unlit and with the PSX look on, and down a pit by day.

---

## 17. Worked example: the water

A second effect built from the blocks above, and one that reaches out of the
shaders: what floats has to know where the surface is. The sea, the rivers
and the ponds are one surface that moves in waves, mirrors the sky, shows
its bed through water that takes the light's red first, foams at the shore
and round whatever goes into it, and holds up what is lighter than it.

The code is `chunkFaces.wgsl` (`waterWaves`, `waterColour`, `shoreFoam`,
`surfaceRipples`, `foamShown`), `waterRipples.cpp` (the rings),
`waterWaves.cpp` (the waves again, on the CPU) and `physics.cpp`'s
`applyBuoyancy`.

**The shape: which waves (12, 15).** Three candidates:

- Scrolling normal maps, which is what GL had: two reads of a texture
  sliding past each other. The surface stays flat, the pattern repeats
  every few blocks, and nothing in it is a wave that goes anywhere.
- **A sum of waves.** Chosen. Each wave is a sine along its own direction,
  moving at its own rate; add a dozen of different lengths and directions
  and the sum looks like water. The slope of a sum is the sum of the
  slopes, so the normal comes from the same loop, exactly, with no
  texture.
- A Fourier transform (Tessendorf's ocean). The same idea with thousands
  of waves, their heights taken from a measured spectrum of the sea and
  summed by an inverse FFT in compute passes each frame. It gives seas
  that never repeat and whitecaps nearly for free. It also wants a dense
  mesh to show its displacement, and this water has one vertex at each
  corner of a block, so most of it would reach only the normals.

Each choice inside the sum was a decision too:

- **The wave's profile.** `exp(sin(x) - 1)`, not `sin(x)`: narrow crests and
  wide flat troughs, which is the shape water has. Its average is taken
  off so the waves leave the water's level where it was.
- **Each wave pushes the next.** After a wave is added, the point the next
  one is worked out at moves a little toward that wave's crest. Small waves
  bunch up on the fronts of large ones, and twelve waves stop looking like
  twelve.
- **How fast.** Deep water's own rule: the rate is the square root of
  gravity times the wave number, so long waves outrun short ones. Slowed to
  three quarters, which reads as calm.
- **How tall.** The long waves are low (a shore is one block high, and a
  wave half a block tall would drown it); the short ones are as steep as
  waves get. The first four move the surface's corners, all twelve tilt its
  normal.
- **No precision problem far from home.** Every wave fits a whole number
  of times into 1024 blocks and turns a whole number of times in 1024
  seconds, so positions and the clock wrap there and the floats stay exact.
  This is the grid of waves an FFT uses, by hand.
- **Waves too small to draw.** A wave shorter than four pixels only
  flickers. It fades out, and its tilt is added to the surface's
  _roughness_ instead: the variance of the slopes that were lost is, up to
  a factor, the roughness squared. So distant water keeps the sun as a
  wide glitter path instead of noise. The same idea as a mip level (9),
  applied to a normal.
- **Wind.** The rain's wind raises every wave, calm to storm.

**The colour (13, 6).** Water has no colour of its own to light. A pixel of
it is three things added:

- **The mirror.** Fresnel's share: 2% looking straight down, nearly all of
  it along the surface, and less on rough water, whose slopes face every
  way. What it shows is the SSR's hit, or else the sky. The sky needed no
  cubemap: this game's sky depends only on how high a direction points, so
  two colours from the CPU, straight up and what the horizon adds, give it
  in any direction (`skyColourToward`).
- **What is under it.** The rest of the light, read from the frame behind
  the water at a coordinate shifted by the waves' tilt (refraction), and
  dimmed by the water it crossed: `exp(-absorption * distance)` for each of
  red, green and blue, with red taken fastest. That is Beer and Lambert's
  law, the same curve as fog (6). What the water takes it gives back as its
  own colour, in the light there is, so deep water is the `waterColor`
  setting by day and dark at night.
- **The sun.** Its glints, from the ordinary specular term on the waves'
  normal, and a little of its light through the crests when looking toward
  it.

From below, the surface is a window straight up and a mirror beyond 49
degrees from it. Light going from water to air bends away from the normal,
and past that angle none gets out (total internal reflection). One branch
on the angle.

**Foam at the shore (3).** Engines usually find the shore by depth: where
the bed is close under the surface, draw foam. Blocks defeat that, because
a bank is a wall and the bed beside it is a whole block down. So the mesher
says where the land is: each water top carries eight bits, one for each
block round it that is solid (`Chunk::bake`), and the shader measures the
distance to the nearest of those edges and corners.

How the foam is drawn went through three versions:

- Blended white with a noisy edge. It read as more sand.
- Thin lines running in toward the shore. Only the blocks next to land
  know where land is, so the lines showed up as stray dashes. Removed.
- **Dithered.** A cell of foam is white or it is not there, by a 4×4 Bayer
  threshold on a grid fixed to the world: solid against the land, then a
  checkerboard, then single cells. The same choices as the torch's light
  (16), with one difference: 32 cells to a block, not 16, because a band a
  third of a block wide needs the cells to fade out over. Too far away to
  tell cells apart, it blends by amount instead.

**Rings where something meets the surface (11).** The split section 11
describes: the state lives on the CPU and the shader is stateless.
`waterRipples.cpp` watches each body (the player, the animals, the dropped
items) and asks one thing of it each frame, whether it is above the water,
across the surface, or under. Going from one to another is a splash; moving
while across it drops a ring every half block, which is a wake; staying in
it drops a faint ring now and then. A ring is five numbers (where, how old,
how strong, how long it lasts, how big it starts), 32 of them in the
uniforms. The shader turns each into a low ridge spreading from its middle,
which tilts the normal and carries foam, through the same dither.

**Running water and falls.** Rivers inland stand above the sea and come
down to it a block at a time (the terrain outline's section 8), and the
player can make water flow, so some water has a direction.

Flowing water's surface slopes: each level is 0.11 of a block lower than
the one before. The mesher gives each corner of a surface the average
height of the water in the four blocks around that corner, as Minecraft
does. Sources weigh ten times as much, an opening of air counts as
nothing, and water with more water over it raises the corner to the
block's top. Neighbouring surfaces share their corners, so the slope runs
on without steps. The four heights (4 bits each) ride in bits of the face
that water doesn't otherwise use, and the vertex shader lowers each corner
by its own (`waterCornerDrop`). Water's corners lie about the block's
middle, -0.5 to 0.5, so its top is at 0.5, not 1.

The water runs down that slope. One of eight directions goes into the bits
a painted block keeps its colour in, and a ninth value marks a side where
the water falls: one with water over it, or an edge with nothing under it.

- **Running water** gets three more waves, short and steep, that travel
  the way it runs (`waterFlowWaves`), over the still water's own at half
  strength. They are whole numbers of turns across the same 1024-block
  tile, whichever of the eight ways they are turned.
- **Running water's surface** has no shore band. Instead, streaks of foam
  are drawn out the way it runs and carried downstream a block and a half
  a second (`flowFoam`). They sit on the surface's own foam grid, so they
  dither like the rest of the foam.
- **A fall's face** gets streaks of foam running down it (`fallFoam`): a
  noise stretched four to one along the drop, sliding three blocks a
  second, through the same dither, on a grid that lies on the face.
- **Where a fall lands** is a shore as far as the foam is concerned. The
  eight shore bits are also set where the block beside the surface has
  water over it.

One rule of the water simulation had to change for the falls to stay
falls. Water that lands on a pool used to run on across its surface, as it
would over ground, so each one-block fall grew a sheet of flowing water
seven blocks long over the reach below. Now water with any water under it
counts as going down (`fluids.cpp`'s `canFlowDown`) and stops there.

**What floats: buoyancy.** Archimedes: a body in water is pushed up by the
weight of the water it moves aside. For a box, per unit of its own mass,
that is

```
push up = gravity × (share of its height under water) ÷ density
```

with density counted against water's. A body rests where the push equals
gravity, so _the share under water is its density_: a dropped item at 0.55
floats a little more than half under, the player at 0.68 floats with 1.22
of 1.8 blocks under and the eyes a quarter block clear. Zombies and goblins
float as the player does, a pig at 0.72, a cat at 0.65. Over 1 it sinks,
slower than it falls in air.

Push it down and it comes back up: the force grows with depth, which makes
it a spring, and a spring alone bobs for ever. The water's drag (against
the velocity, more the deeper in) is what settles it. Both are a few lines
in `applyBuoyancy`, added to the acceleration before the usual step.

The hard part is the one Acerola's _Do Video Games Fake Buoyancy?_ is
about: **the body is on the CPU and the water is on the GPU.** The ways out:

| Way | How | Cost |
| --- | --- | --- |
| Read the water back | Ask the GPU for the height texture under the body, a few frames later | Always late, so forces arrive late and overshoot |
| Work it out again | Run the same wave formula on the CPU | Exact, but only for water simple enough to run twice |
| Fake it | Set the body's place and lean from a plane fitted to a few surface points, smoothed by a spring | Cheapest and easy to direct; cannot capsize or sink |

A sum of twelve waves can be worked out again, which is one more reason it
was chosen over the FFT: `waterWaves.cpp` has the same four vertex waves,
from the same tables, and nothing is read back.

Then the choices:

- **The physics floats on still water; the drawing rides the waves.** The
  physics runs on the server too, and the server has no wave clock and no
  wind. If the force followed the waves, server and client would disagree
  about where every floating thing is. So the force uses the flat surface,
  and the renderer lifts what is floating by the drawn surface's height
  there (`floatingLift`). It is the table's third row in a small way: the
  place comes from the surface, the physics only from still water.
- **The drawn surface, not the formula.** A water face is flat between its
  four corners, so the lift is the four corners' heights blended across
  the block, which is where the pixels are.
- **One sample, not a grid.** The video cuts the body into small boxes and
  samples under each, so one side can ride higher and tip it. Here a
  dropped item is 0.4 of a block and the waves that move the surface are 7
  to 26 blocks long: the tilt across it would be a degree or two. One
  sample and no lean. A boat would need the grid, or the fitted plane.
- **Swimming.** Floating took away walking on the sea bed, so the player
  needed a way down and a way out: the sneak key dives, the jump key swims
  up, and held against a bank it pushes hard enough to climb onto it.
- **Animals and monsters have no keys.** On the ground they jump up a
  block that is in their way; afloat there is no ground to jump from. So
  one that the water has carried against a bank swims up as hard as the
  player does there (`applyBuoyancyAndClimb`), and walks out.
- **Picking up.** A swimmer's feet are more than a block below what floats
  beside them, so reach is measured from the body, feet to chest.

Checked in scripted screenshots and by the position readout: the sea by
day, at sunrise toward the sun, at night and in rain; a river; the surface
from below; shore foam near and far; a wake while wading; a jump into
water; an apple thrown in, which floats where it used to sink; the player
rising from the bed to rest at the surface, diving and coming back,
swimming to a bank and climbing out onto it; standing on the bed in water
one block deep; and goblins spawned on the sea, which float and come
ashore; a river's falls, their streaks and the foam where they land, and
which blocks the mesher marks as running. Not checked: pigs, cats and
zombies on their own (the same code), the running waves in motion, a long
slope of player-made flowing water, and a fall from height into deep
water.

**Read:** GPU Gems'
[Effective Water Simulation from Physical Models](https://developer.nvidia.com/gpugems/gpugems/part-i-natural-effects/chapter-1-effective-water-simulation-physical-models),
the sum of sines · Acerola's [Water](https://github.com/GarrettGunnell/Water):
`Water.shader` for the summed waves, `FFTWater.shader` for the lighting,
`Buoyancy.cs` for the grid of boxes and the fitted plane · Tessendorf's
[Simulating Ocean Water](https://people.computing.clemson.edu/~jtessen/reports/papers_files/coursenotes2004.pdf)
for the FFT · the
[Atlas water talk](https://gpuopen.com/gdc-presentations/2019/gdc-2019-agtd6-interactive-water-simulation-in-atlas.pdf)
for a shipped ocean and its floating ships · Catlike Coding's
[Waves](https://catlikecoding.com/unity/tutorials/flow/waves/) and
[Looking Through Water](https://catlikecoding.com/unity/tutorials/flow/looking-through-water/)
· [Everything has Fresnel](http://filmicworlds.com/blog/everything-has-fresnel/)

---

## 18. Worked example: the grass, and what it costs

A third effect, and the one that taught the most about _cost_: how to find
where a frame's time goes, why the first guess was wrong, and how level of
detail (LOD) is done for grass and for the chunks it stands on without the
player seeing the joins. The plans and the raw measurements are in the
render roadmap ([`roadmap.md`](roadmap.md), "Grass test bench", G0 and G5);
this section is what they taught.

**What the grass is made of.** Four kinds of geometry, each with its own
textures, drawn by distance from the player:

- **The tuft blocks.** Terrain generation places a tall-grass block
  (`BlockTypes::grass`) on top of a grass block. Its 2D picture is the
  tall-grass sprite, [`resources/assets/blocks/grass.png`](../resources/assets/blocks/grass.png)
  (128×128, read at the blocks' 16 texels a block like every block face).
- **The near bush.** Within the grass's reach (`Renderer::grassRadius`, 48
  blocks by default) each tuft is drawn as a low-poly bush,
  [`grassCardBench.glb`](../resources/assets/models/grassCardBench.glb): 128
  _cards_ (a card is one textured quad, alpha-tested so the empty texels are
  cut out). Its second UV set addresses a 1024² card atlas,
  `grassCardBench_albedo.png`, `_normal.png` and `_material.png` in
  [`resources/assets/textures/`](../resources/assets/textures/). Bare grass
  tops get the same bush, sixteen shorter copies per block in a 4×4 grid
  (`clumpTiles`), so the short grass covers the seam to the next block.
- **The far cards.** Past the bush, a tuft is part of its chunk's mesh: the
  far bush [`grassBushFar.glb`](../resources/assets/models/grassBushFar.glb),
  six cards, each given a back by `addCardBacks` in `model.cpp` (the face
  renderer culls back faces), so twelve faces a tuft, painted with the
  sprite.
- **The ground under it.** Grass tops carry two flags from the mesher
  (`Chunk::bake`): "grass ground" and "a tuft above". The shader tints
  flagged ground toward `grassRootColour`, a dark olive (`grassGroundTint`
  in `chunkFaces.wgsl`), so between two cards the eye meets the colour of
  roots, not the block's bright top.

The near bush is drawn from a list of cells, not from the chunk meshes.
Each frame `collectGrassCells` and `grassCellsInView` (`renderer.cpp`) find
the grass cells within reach and in view and sort them into six _groups_:
three distance bands (`grassBandStart`, 0, 0.38 and 0.62 of the reach)
times tuft or bare top. `setGrassCells` (`wgpuWorld.cpp`) uploads them to a
storage buffer only when they change. A draw is then one card of the bush
for every cell in a group: `draw(4, instances, card * 4, first)`, and
`bushVertex` in `chunkFaces.wgsl` builds the corner from `vertex_index`
(which card and corner) and `instance_index` (which cell and copy). That is
GPU instancing with no vertex buffer at all (the 3D outline's 5d and 6a).

**Measure before optimising: the bench.** `grassBench.cpp` and the timer in
`wgpuWorld.cpp` (`GpuPassTime`) time every render pass on the GPU with
WebGPU timestamp queries, hold the camera at bookmarks, the sun at noon and
the wind still, and render a contact sheet of presets ("Cards", "Cards 48",
...) with the times under each tile. Four lessons came out of using it:

- **The frame time lies twice.** The "frame" line is held to the display's
  refresh (vsync), so a light scene reads 13.3 ms however light it is. And
  the GPU's clock follows the load: at 480×270, 960×540 and 1920×1080 the
  frame read about 10 ms each time, every pass stretching to fill it. So
  compare a pass against the passes beside it in the same run (its _share_
  of the frame), not its milliseconds against another run's.
- **A tiled GPU overlaps passes.** On Apple's GPUs the next pass's vertex
  work starts before the last one ends, so begin-to-end overcounts (post
  read 15 ms inside a 10 ms frame). A pass's time is what it _adds_: its
  end less the later of its begin and the end before it.
- **Count as well as time.** The bench counts the grass's instances,
  triangles and fragments, the last in a separate pass with two atomics
  (`fs_bushCount`): every fragment the alpha cut lets through, and those
  that end up on top of the scene. "On top" unchanged is the best proof an
  optimisation did not change the picture; full-size screenshots differed
  in under 1% of their pixels as a second check.
- **Keep the rest of the world still.** One comparison went wrong because
  the view distance changed between two builds' runs (the player's own
  settings file had been edited by playing): 131 visible chunks against
  296. Build A and B back to back with the same settings, and check the
  log's chunk count matches before believing a difference.

**The first guess was wrong: not fill, vertices.** The bush's pass took
2.6 ms with 3.8 million fragments drawn and only 0.29 million on top, about
13 layers of overdraw on alpha-tested cards. That looked like a fill
problem, and alpha test (`discard`) is known to hurt tiled GPUs, which can
otherwise skip hidden fragments before shading them. The test that settles
it is cheap: change only the resolution. Fragments grew 16 times from
480×270 to 1920×1080 (0.94 to 14.7 million) and the grass pass fell, 3.15
to 2.01 ms, while the passes that only fill pixels (post, the count pass)
took a growing share of the frame. A fill-bound pass would have grown with
them. The cost followed the bush copies instead.

**The waste: instances launched only to be thrown away.** Every group drew
sixteen copies per cell, because a bare top needs sixteen, and `bushVertex`
returned at once for copies 1 to 15 of a tuft. The vertex stage still ran
for each: about 8,400 instances (526 cells times 16) where the counts said 571, times 128 cards
times four corners, in the shadow pass, the depth prepass and the colour
pass. Now a tuft group draws one instance per cell, numbered from
`grassTuftInstanceBase` (2²⁸) so the shader can tell a tuft from a copy of
a bare top (`bushInstances` in `wgpuWorld.cpp`). The grass pass at eye
level: 3.15 to 1.61 ms (480×270), 2.56 to 1.17 (960×540), 2.01 to 1.24
(1920×1080), the same fragments to the last one. The lesson is general: a
shader that returns early still costs its launch, and what the CPU counts
is not what the GPU runs.

**A "fix" that measured worse: one draw instead of 128.** Merging the
bush's 128 per-card draws into one indexed triangle list (indices
`card * 4 + {0, 1, 2, 1, 3, 2}`, so the shader's corner numbering stayed and
shared corners could be reused) cut the draw calls a frame from well over a
thousand to a dozen and saved 0.12 ms of CPU. But the grass pass got 0.15 to 0.35 ms
slower, and the saving was fixed while the loss grew with the number of
bushes, so it was reverted. Draw order matters to a GPU: the old loop draws
one card across every bush, then the next card; the merged draw finishes
each bush in turn. Draw calls are cheap on this renderer, and "fewer draws
is faster" is a rule to measure, not assume.

**LOD for an instanced mesh: keep the biggest cards.** At reach 48 most
bushes are in the outer band (a circle's area is mostly near its edge),
drawn with all 128 cards while they fade into far cards anyway. The fix is a
prefix of the mesh:

- **Sort once, by importance.** `sortBushCardsLargestFirst` (`renderer.cpp`)
  sorts the bush's cards by area when the model loads, keeping each card's
  corners, UVs and atlas UVs together. A card's place in the mesh is then
  its rank, and "the first N cards" is the best N. The largest 16, 32, 64
  and 96 hold 27%, 47%, 74% and 90% of the area.
- **Thin smoothly, draw by band.** The share kept falls from all cards at 0.2
  of the reach to the Grass detail setting's share at 0.62
  (`bushCardsKeptShare`, in both C++ and WGSL). A card past the share fades
  out a texel at a time (`bushCardGone`, then `spriteDissolved`: a hash per
  16th of a block against the fade amount, the same dither as section 3), so
  cards leave one by one and no ring shows where they go. Each band draws
  only the cards still visible at its inner edge (`bushCardsForBand`), so
  dropped cards cost nothing, not even a vertex launch.
- **What it bought.** At reach 48, 1920×1080, eye level: 2.7 to 1.6 ms, 581k
  to 305k triangles, the same 1.18 million fragments on top. A dense field
  hides the thinning best; on a sparse lawn the screenshots still differed
  in only 0.6% of their pixels.

This is the same idea as a mip level (9) or the water's waves too small to
draw (17): detail the eye cannot resolve is not computed. It is also the
mesh LOD trick engines use for trees and foliage, done here with one mesh
and a draw count instead of separate meshes per level.

**One setting per kind of cost.** Grass detail is its own setting (Low 15%,
Medium 25%, High 50%, Ultra 100% of the cards kept far out:
`grassDetailKeepFar`), not part of LOD strength. LOD strength cuts chunk
geometry hundreds of blocks out; grass is vertex work within 48 blocks.
They load different hardware and act at different distances, and one
slider meaning both would hide which one a player is trading. Presets that
set every slider at once (Low, Medium, High) are the usual way to keep it
simple without losing control. Low bought little over Medium (1.54 against
1.64 ms): by then the near bands, drawn whole, are most of the cost.

**The far cards: a fade where the mesh cannot be cut.** The far cards are
faces in each chunk's mesh, so the renderer cannot skip them by distance
without rebaking chunks as the player walks. The vertex shader can still
remove them: past a distance it puts all four corners on one point, a
degenerate quad that rasterises nothing (`faceVertex`, the uniform
`grassFar`, set by `setGrassFarCards`). That saves their fragments and their
shadows, not their vertex launches. They fade by the same texel dither into
the tinted ground beneath them, over the last 30% of a distance set by
Grass detail (`grassDetailFarCards`, `grassFarFadeShare`) and always before
half-detail chunks begin (`lodFullDetailChunks` in `chunkSystem.cpp`),
where they used to vanish at once. At LOD strength 1 (full detail out to
480 blocks) the horizon view went from 16.0 to 12.6 ms. Adding the uniform
meant appending a `vec4` to the end of the `Uniforms` struct on both sides:
the C++ struct in `wgpuWorld.cpp` has a `static_assert` on its size, and
`world.wgsl`'s copy must match member for member.

**Chunk LOD and its seams.** Beyond `lodFullDetailChunks` a chunk is baked
at half detail: each 2×2×2 group of blocks becomes one block
(`chunkLod1`, built in `Chunk::bake`), drawn twice the size from its own
corner rows (`lod1Parts`). Grass work exposed three bugs at the join, each a
classic of terrain LOD:

- **A crack.** A half-detail block is solid if _any_ of its eight is, so it
  stood up to a block higher than the full-detail neighbour, and its side
  face was culled against the neighbour's half-detail block, which is solid.
  The one-block opening showed the sky as a thin pink line at dusk. The
  usual cure is a _skirt_ (a strip of wall hung along a LOD tile's edge, as
  in Thatcher Ulrich's chunked LOD); here `lodSeamOpening` draws the side
  face when any of the four full-detail blocks behind it is open, which
  needs no rebaking when the boundary moves.
- **Unlit ground.** A face takes its light from the block in front of it,
  and an empty half-detail block had none (only solid ones copied their
  blocks' light), so every half-detail top was black, turned blue by the
  fog. Empty half-detail blocks now keep the brightest light of their eight.
- **The step and the colour.** "Any of eight" rounds up, so the half-detail
  ground was level with the real ground or a block above it. Drawn a block
  lower (`halfDetailY`), it is level or a block below, and a step _down_
  faces away from a player who is always on the full-detail side. Then the
  colour: half-detail grass tops now carry the same ground flags (the tuft
  flag where two of their four columns have one), so they take the same
  root tint and no edge shows.

The general lesson: a conservative downsample (any solid makes solid)
never makes holes but always biases up, and a LOD join must match in
geometry, light and colour, or the eye finds it.

**How these were seen.** In-game bug snapshots (Cmd+F2: the frame and a
`Repeat:` line of the position and view) reproduced the user's view in a
scripted run; `OURCRAFT_LOD_STRENGTH`, `OURCRAFT_GRASS_BUSH_KEEP` and
`OURCRAFT_GRASS_FAR` turn each change off for an A/B; a temporary bench
bookmark 70 blocks up showed from above what the horizon squeezed into two
rows of pixels. Looking from where the problem is _large_ is often the
whole diagnosis.

**Read.** Sucker Punch's GDC 2021 talk "Procedural Grass in Ghost of
Tsushima" (the roadmap's G3: blades made on the GPU, LOD by distance,
clumps); Thatcher Ulrich, "Rendering Massive Terrains using Chunked Level
of Detail Control" (SIGGRAPH 2002 course notes: chunked LOD and skirts);
Apple's and ARM's GPU best-practice guides on tile-based rendering, for why
`discard` and overdraw cost what they do there.

---

## 19. Worked example: modeling grass a game can afford

Section 18 was about what the grass _costs_. This one is about how grass is
_made_ in a modeling program (Blender here) so that it looks good and still
fits that cost. The plan it serves is the render roadmap's "Meadow" section
(M0 to M9, [`roadmap.md`](roadmap.md)). The example throughout is the asset
the card bush came from, `resources/tmp/grass_medium_01_1k.blend`, read with
Blender's Python on 2026-11-22.

**What the asset is.** A free grass asset built for offline rendering, where
a frame can take minutes and millions of triangles are normal. It holds:
- **17 clump meshes** (tiny, small, mid, large, tall), each at three levels
  of detail (LOD0, LOD1, LOD2). They are kept twice: a plain set, and a copy
  for a Geometry Nodes scatter (a node setup that copies the clumps across a
  surface, an editor tool). The file holds 85,160 triangles in all.
- **One 1024² texture set:** colour, a dry colour, alpha, normal and
  roughness.
- **The `grass_card_bench` object,** added when the game's card bush was
  made.

The biggest clump, `large_a`, is 6,422 triangles at LOD0, 2,301 at LOD1 and
1,011 at LOD2, for a patch 32 by 33 cm and 15 cm tall.

### 19a. Budgets: why the detail can't come along

A game's grass is counted in triangles _a frame_, all the grass in view
added up, and drawn again for each shadow map. The arithmetic for this
game, at reach 48 from the test2 meadow (about 900 tufts and 1,300 bare
tops in view):

| What covers a block | Triangles a block | A frame (about 2,200 cells) |
|---|---|---|
| The asset's `large_a_LOD0`, ten patches | ~64,000 | ~140 million |
| The same at LOD2 | ~10,000 | ~22 million |
| The card bush (128 quads) | 256 a copy (16 copies on a bare top) | 2.35 million: 7-8 ms |
| Curved blades (G3), at reach 32 | about 600 near, fewer with distance | 195,000: 0.5-0.6 ms |

A frame at 75 Hz has 13.3 ms for everything. The asset is not wrong: it
was built for a different budget. What a game takes from it is its
_pictures_ (the blades' outlines, colours and normals) and its _proportions_
(how tall, how wide, how a clump spreads), not its triangles.

**In this game:** `grassCounts()` in `wgpuWorld.cpp` counts the grass's
triangles every frame; the bench's contact sheet prints them under each
tile. Read them before and after any new model.

### 19b. Where the detail lives: geometry, picture or shader

There are three places to put the look of a blade, and each costs in a
different place:
- **Geometry** (vertices) costs per vertex, in every pass that draws the
  grass: the shadow map, the depth prepass and the colour pass. The card
  bush turned out to be bound by this, not by pixels (section 18).
- **Picture** (a cut-out texture on a flat card) costs per pixel, and with
  alpha test (`discard`) it adds overdraw: card behind card, each one
  shaded. One quad can carry ten blades' outlines.
- **Shader** (made from numbers in the vertex stage, as G3's curved blades
  are) costs arithmetic per vertex and no memory. It is cheap when the shape
  can be written as a formula: a curve, a taper, a lean.

Good game grass mixes them. A blade's _shape_ comes from the shader or a
few vertices; its _outline at the tip_ and its _colour_ come from a small
picture; its _roundness_ comes from a normal tilted across it (G3's rounded
normal) rather than from more vertices around it.

### 19c. Cards and impostors

A **card** is one quad with a cut-out picture of grass on it. An
**impostor** is a card whose picture is a render of a detailed model,
usually from several sides. The asset's atlas has five pictures of whole
clumps along its bottom edge, made for this use. The game's card bush puts
those pictures on 128 cards around a block-sized bush. That is why the bush
looked photographic, and why its triangles are few but its overdraw is high
(about 13 layers at eye level, section 18).

Cards are right for _far_ grass, where a blade is under a pixel and only
the overall colour and outline are seen. Up close, the flat card shows when
the camera moves around it (the picture doesn't turn), and the alpha edges
shimmer. The usual answer is a band per distance: blades near, cards beyond
(roadmap G5 and M8).

**Making cards in Blender:**
- Render the high-detail clump orthographically (a camera with no
  perspective) with a transparent background, from the front, the side and
  above.
- Bake the render into an atlas at the game's texel density (19e).
- Place quads in a cross or a star whose UVs map to those pictures.

The colour, the alpha and a normal map can all be rendered this way. Roadmap
M7 does it from the game's own blades, so the far cards match the near ones.

### 19d. A blade for the GPU

A real-time blade is a **strip**: two vertices per level up the blade and
one at the tip, so a blade of _n_ segments is 2_n_ + 1 vertices and 2_n_ − 1
triangles. The choices that matter:
- **Segments by distance.** Five near, two far (G3's
  `grassCurvedTuftSegments`). A curve needs three or more to read as
  curved; past ten blocks two is enough.
- **Count by distance, width to match.** Fewer blades farther out, each a
  little wider, so the cover holds (G3's `curvedCount` and `widen`). The
  last blade shrinks away rather than vanishing.
- **Taper and pivot.** Widest near the root, a point at the tip. The root
  is the pivot: wind and lean bend the blade around it, never move it.
- **Two-sided.** A blade is drawn with culling off and its normal turned
  toward the camera, so one strip serves both faces.
- **Data that rides along.** How far up the blade a vertex is (0 at the
  root, 1 at the tip) drives the bend, the root-to-tip colour and the
  darkening near the ground. In a mesh it is a vertex colour or a UV; in
  G3 it is the `along` the vertex stage computes.

In Blender the same rules apply to a hand-made blade or clump: count the
segments, put the origin at the root, keep the height in a vertex colour or
UV, and check the total with the budget report (roadmap M0).

### 19e. Texel density and the pixel look

**Texel density** is how many texels of a picture cover one unit of the
world. Every block face here is 16 texels a block (a block is 1 m). The card
bush's pictures, measured in Blender from its UVs and its size in the game
(its export scales the 0.31 m clump to one block), are about 470 texels a
block, 13 to 48 times the blocks' density depending on the card. That
mismatch is why a near field of cards read as pasted into the block world
(the render roadmap's "Pixel pictures on realistic shapes").

Two ways to match:
- **Draw at 16 texels a block.** Paint the grass pictures at the blocks'
  density, or let the shader take colour a texel at a time from the sprite
  (`bladeAlbedo`).
- **Downsample the photo.** Scale it to that density and limit its colours
  (section 3's quantising).

Either way, the shape can be smooth while the colour is in blocks: the eye
accepts that, as the curved blades show.

### 19f. Levels of detail: meshes or counts

The asset ships three LODs per clump (6,422, 2,301 and 1,011 triangles for
`large_a`), made by decimation (merging vertices until a target count is
met). That suits a few large objects. For grass, drawn thousands of times
from one description, two cheaper kinds of LOD work better:
- **A prefix of the mesh.** Sort the cards by importance once, then draw
  the first N (the card bush's `sortBushCardsLargestFirst`, section 18).
- **A count and a segment table.** Fewer blades and fewer segments with
  distance (G3).

Both change smoothly with distance, so no level pops in. If a model is made
in Blender for the grass, sort its parts by size before export, so the first
N are always the best N.

### 19g. Getting a model into this game

`model.cpp` loads `.glb` (glTF binary) files through Assimp. What it expects
of a grass model, as the card bush and far cards were exported:
- **Size and orientation.** One Blender unit is a block. The model stands
  on y = 0 and is about a block tall, with its middle over the origin (the
  shader scales it about its foot). Blender is Z up and glTF is Y up; the
  glTF exporter converts, so leave "+Y Up" on.
- **Cards as two triangles.** glTF stores only triangles. The loader pairs
  each two triangles that share an edge back into a quad (`model.cpp`'s
  `Quad` merge, corners a, b, c, d). So a card must be exactly one quad,
  split once along its diagonal: no extra cuts, no n-gons.
- **Two UV sets.** The first maps the tall-grass sprite (the far look); the
  second maps the card atlas (`atlasUvs` in `model.cpp`).
- **Transforms applied** (Ctrl+A in Blender), so what is exported is what
  was modeled.

The far cards (`grassBushFar.glb`) are baked into the chunk meshes, and
`addCardBacks` gives each card a back, so they count double.

### 19h. Working with Claude in Blender

There are two ways to have Claude work on a model:
- **Headless scripts.** Blender runs without a window, opens a `.blend`,
  runs a Python file and quits:
  `Blender -b grass.blend --python report.py`. That is how the numbers in
  this section were read: object names, triangle counts, the materials, the
  card bush's texels per metre. Claude can write and run such scripts from
  the terminal. The roadmap's M0 makes them tools: a budget report, a
  preview render, an export.
- **A live connector.** An add-on that lets Claude drive an open Blender
  (send Python to it, read the scene, take a viewport picture) gives the
  same control while you watch, which suits trying shapes by eye. Such an
  add-on starts an MCP server from inside Blender. Claude Code sees its
  tools only once the server is in Claude Code's MCP configuration
  (`claude mcp add` in a terminal, or the settings file), and only in a
  session started after that. The add-on's own instructions give the
  command to add.

Either way, keep what worked as a script under `tools/blender/`, so a model
can be rebuilt from its source and a change reviewed as a diff. Check each
change with a rendered preview next to a 1×1×1 block, and with the budget
report, before it goes into the game. A model that looks right in Blender
can still be too many triangles, too much overdraw, or the wrong texel
density.

### 19i. Why grass is harder in a block world

Most of what is written about game grass assumes a normal 3D game. A block
world breaks several of its assumptions:
- **Grass everywhere, seen far.** Every grass top can grow grass, often in
  flat fields visible for hundreds of blocks. A normal game scatters grass
  by a painted density map, draws it to perhaps 50 to 100 m, and hides the
  edge behind hills and rocks. Here the edge of the grass's reach is in
  plain view on every plain, so the hand-off to the far look has to be
  invisible (G5, M8).
- **Two art styles at once.** Blocks are pixel art at 16 texels a block.
  Realistic grass is smooth. Every picture has to come down to the
  blocks' grain, or the grass reads as pasted in (19e).
- **The grid shows.** Block edges are straight lines in rows. Grass has to
  cover the seams between blocks without leaving square tiles, and any
  pattern that lines up with the grid is seen at once: the bare tops'
  sixteen copies in a 4×4 grid, or the root shade's Bayer dither (roadmap
  M5).
- **The world changes.** Players break and place blocks at any time, so
  grass can't be placed ahead of time as most games do (they bake a
  placement map with the level). Here it is worked out from the blocks
  every time they change: `collectGrassCells` in `renderer.cpp`, from the
  chunks' grass tops and tufts.
- **Block light.** Light is a level per block (sky and torch), not a light
  map per pixel, and the blocks cast hard shadows. Grass has to take the
  same light as the block it stands in (the blades read their cell's
  `light`), or it glows in caves and goes dark in the open.
- **Odd places.** Grass hangs over one-block ledges. It comes in biome
  variants (plain, yellow, snowy) and in two kinds of block (tufts and bare
  tops). Far out it meets half-detail chunks, whose ground can sit a block
  lower (section 18).

None of these is solved by a better model. They are why most of the grass
work is in the shader and in how cells are chosen, and why a model is
judged by how it sits on the grid and in the block light as much as by
how it looks alone.

### 19j. Where models and textures come from, and how to adapt them

**Sources,** and what each is good for here:

| Source | Licence | Style | Use here |
|---|---|---|---|
| Poly Haven, ambientCG | CC0 (free for any use) | Photoreal, high detail | Reference; pictures to bake into cards; textures to downscale |
| Quaternius, Kenney | CC0 | Low-poly, flat or stylised colours | Plants, flowers, rocks near the game's budgets (M6) |
| Sketchfab | Per model (filter to downloadable, Creative Commons) | Everything | Low-poly foliage; read each licence |
| itch.io, OpenGameArt | Per pack | Much pixel art | Foliage textures and small packs; read each licence |
| Your own | Yours | Matches the game | Pictures at 16 texels a block are small enough to paint |

Resource packs from other block games are usually copyrighted. Don't take
pictures from them.

**Adapting a detailed asset:**
- **Textures: downscale and quantise.** Scale to 16 to 32 texels a block,
  then cut the colours down to a few (section 3) and check them beside a
  block. Do this to the clump pictures before they go on cards.
- **Meshes: don't just decimate.** Blender's Decimate merges vertices until
  a target count is met. On a solid object that works; on thin blade strips
  it leaves broken shards and holes, because a blade one quad wide has
  nothing to merge but its own edges.
- **Bake instead.** Use the detailed mesh as the source of a picture
  (19c): the far cards, or a clump picture for a low-poly card bush.
- **Trace instead.** Use it as reference for shapes: draw a few of its
  blades' curves as the profiles the shader reads (roadmap M2).
- **Rebuild instead (retopology).** Build a clean low-detail mesh that
  copies the look of the detailed one. For grass: make one blade as a strip
  of 3 or 4 segments (19d), then place 15 to 30 copies with Geometry Nodes
  in the detailed clump's spread and lean, and apply it. 100 to 250
  triangles for a clump.

**Mesh or shader, for each job:**
- **The lawn itself:** the shader's blades (G3). No memory, LOD by count,
  about 600 triangles a block near. A low-poly clump lands at about the
  same cost and is less flexible, though worth one test in the bench.
- **Flowers, seed heads, ferns, broad-leaf weeds, fallen leaves, pebbles:**
  meshes, 10 to 40 triangles each, a few per block. They are what a
  formula can't make.
- **Far grass:** cards with baked pictures.

### 19k. A checklist for a grass model

| Check | Target |
|---|---|
| Triangles a block of cover, near | about 1,000 or fewer, fewer with distance |
| Triangles a block, far | 10 to 30 (cards) |
| Overdraw at eye level | under 4 layers where possible (the bush had 13) |
| Texel density | 16 texels a block, or a whole multiple read as 16 |
| Origin | at the root, middle of the footprint; a block tall at most |
| Vertex data | height up the blade (0..1) for bend, colour and darkening |
| LOD | parts sorted largest first, or a count and segment table |
| Export | `.glb`, Y up, transforms applied, each card one quad, two UV sets |
| Check | preview beside a block; the bench's triangle count and GPU time |

**Exercises:**
- **Read a file.** With a headless script (19h), list the clumps in
  `grass_medium_01_1k.blend` with their triangles and footprints. Find the
  clump with the most triangles per square metre of cover, then the one with
  the fewest.
- **Make one card.** Render `tall_a_LOD0` orthographically from the
  front with alpha. Scale the picture to 16 texels a block and put it on
  one quad. Compare it, beside a block, with the mesh it came from.
- **Count a blade.** Model a single blade as a strip of four segments with
  its origin at the root. Count its vertices and triangles, and check them
  against 19d's formula.
- **Find the cost of one more segment.** Change `grassCurvedTuftSegments`'
  first entry from 5 to 8 (and the WGSL copy). Read the triangle count and
  GPU time from one contact sheet tile, and look at the change in the tile.

**Read.**
- The asset's page, Poly Haven's
  [Grass Medium 01](https://polyhaven.com/a/grass_medium_01): how it was
  made and its licence (CC0).
- Kurt Pelzer, "Rendering Countless Blades of Waving Grass", _GPU Gems_,
  chapter 7: cards, clusters and wind on a budget.
- Sucker Punch's GDC 2021 talk "Procedural Grass in Ghost of Tsushima":
  blades from the shader, clumps, LOD by count.
- Jaap van Muijden's GDC 2017 talk "GPU-Based Run-Time Procedural Placement
  in Horizon Zero Dawn": placing vegetation by rules, at runtime.
- Blender's manual on the glTF exporter and its Python API reference: for
  the scripts in 19h.

---

## 20. Worked example: a flicker in the distance

What one bug taught about shadow maps, wind and far grass. Seen on
2026-11-23 in test2Tmp, standing still in a meadow at view 50: far grass
cards blinking, and the shadows of a house and trees jumping. It took a
day, six wrong guesses and three screen recordings. The notes, with every
number, are in [`roadmap.md`](roadmap.md) under M8.

### 20a. Look before you guess

Four of the six wrong guesses came before anyone had looked at a frame of
the problem. What worked:
- **A screen recording from whoever sees it**, cut into frames (Blender's
  sequencer reads a `.mov`), then the change of each region frame by frame.
  The first recording showed the house, trees and sand all changing on the
  same frames, 51 apart: 0.85 s, the far shadow map's redraw. That one
  number named the cause.
- **A difference picture** of one jump (this frame minus the last, red for
  lighter, green for darker): it showed every shadow _edge_ moving, not the
  shadows' shapes.
- **Test frames at the real frame rate.** Saving every frame slows the game
  to 6 fps, which smears anything that happens between frames. A fixed
  clock step (`OURCRAFT_FIXED_STEP`) makes each saved frame one 1/75 s of
  game time, so the frames play as the game does.
- **The right build.** One round was lost because the player tested the
  usual game instead of the rolled-back one. Start the build under test
  yourself, and give a way to tell it apart (here: no flowers).
- **Rolling back answers "since when",** not "why". Going back ten days
  showed the jump was older than all the grass work, which ruled out every
  recent change at once.

### 20b. A shadow map's grid turns with the light

A shadow map is a grid of texels facing the light. When the sun moves, the
grid turns with it, and it turns about the origin of the light's space.
Points far from that origin slide across the grid by the turn times their
distance. With the world's origin 100 blocks away, a quarter of a degree
slides the grid 0.4 blocks under the player: many texels of a fine map.
- **Snapping the map to whole texels** (14's cure for swimming) stops the
  slide when the _camera_ moves. It does nothing for a turning _light_.
- **Holding the sun and moving it in steps** trades a constant crawl for a
  jump at every step. Thin shadows (blades, leaves, a fence) all land on
  other texels at once, and the whole field's shading reshuffles.
- **Turning about a point near the player** is the fix. The light's space is
  built around a pivot near the camera (here on a 16-block grid, moved only
  after 24 blocks). Near the player the grid then slides about as little as
  the shadows themselves move, and the maps can follow the sun every frame.

**In this game:** `renderer.cpp`'s `shadowPivot`, `sunCascadeMatrix` and
`sunSphereMatrix`.

### 20c. Coarse texels step; blending lets them slide

A comparison sampler set to _nearest_ answers yes or no for one texel, so
an edge can only move a whole texel at a time. Set to _linear_, the hardware
compares the four texels around the point and blends the answers
(bilinear PCF), and an edge moves by fractions of a texel. It costs nothing
extra per tap. In the far map, at 0.7 blocks a texel, this was the
difference between a step and a slide.

A map kept between frames and drawn again now and then (the far cascade)
still changes all at once when it is redrawn. Keeping the old map and
fading from it to the new over half a second turns the jump into a dissolve.
The cleaner answer was to need it less: the middle cascade, redrawn every
frame, now reaches 96 blocks instead of 44, so the nearby house and trees
are in a map with a seventh of a block a texel.

**In this game:** `wgpuWorld.cpp`'s shadow sampler (`linearShadows`) and
`farBeforeTexture`; `lighting.wgsl`'s `farShadow`.

### 20d. Light that follows the wind, and what it costs

A far card's light came from its normal, and its normal came from its
swaying corners. So every card's brightness changed as it swayed: a fast,
card-by-card flicker across the far meadow. The old sprite cards were lit
as if facing straight up and never did it. Two cures:
- **Light far grass by the time of day alone,** as the ground is lit. Every
  far card now gets one normal: straight up, leaned toward the sun's side
  by 2/π, the curved blades' average, so the field still matches the blades
  where they hand over (`chunkFaces.wgsl`'s `farCardNormal`).
- **Leave grass out of the shadow maps.** Swaying grass drawn into a map
  that is drawn again every frame makes the shadows on it change every
  frame too. "Grass shadows" is now off by default, and the menu warns
  while it is on.

The rule: anything that moves on its own (wind, water) must not drive
lighting that is sampled coarsely. A sharp shadow or a normal that changes
every frame, read at a few texels a block or from a few pixels of a card,
turns into noise. When the wind is done properly, far lighting can follow
it on purpose: smoothly, and the same for a whole patch.

**Read:** Microsoft's
[Common Techniques to Improve Shadow Depth Maps](https://learn.microsoft.com/en-us/windows/win32/dxtecharts/common-techniques-to-improve-shadow-depth-maps)
(its "moving the light texel-sized increments" is 20b's snapping) · Matt
Pettineo's [A Sampling of Shadow Techniques](https://therealmjp.github.io/posts/shadow-maps/)
(stabilising cascades, and filtered comparisons).

**Exercises:**
- **See the turn.** Run `OURCRAFT_SHADOW_PIVOT=0 OURCRAFT_DAY_TIME=0.29+`
  and watch the grass shadows near the player, then without the pivot
  switch.
- **See the step.** `OURCRAFT_SHADOW_FILTER=0` with
  `OURCRAFT_SHADOW_MIDDLE_END=44`, and watch a tree 60 blocks away as the
  sun moves.
- **See the dissolve.** `OURCRAFT_FAR_SHADOW_FADE=0` against the default,
  on the same tree.

---

## Exercises, smallest first

Not a plan (the plans are [`roadmap.md`](roadmap.md) and
[`gameplay-roadmap.md`](gameplay-roadmap.md)); these are ways to learn each
block by changing a few lines of a shader that already runs. Shaders hot
reload (the 3D outline's 20), so each is edit, save, look.

1. **See banding, then cure it.** In `fs_toneMap`, quantise to 16 levels
   with no dither; then with `gradientNoise`; then with a 4×4 Bayer table.
   Three looks from one line (3).
2. **Swap the dither's kind** in `psxColour`: the PlayStation's table for
   white noise, then for interleaved gradient noise, and watch what the
   pattern does when the camera moves (3).
3. **A palette.** Replace each colour with the nearest of eight fixed ones,
   before and after dithering (3).
4. **A Sobel outline** as a few lines at the top of `fs_toneMap`, first on
   luma, then on the G-buffer's positions (7).
5. **Blend modes.** Lay a noise texture over the frame with multiply,
   screen and overlay in turn (8).
6. **Vary a block face** by a hash of its block position: mirror the
   texture coordinate on half the blocks, and see where seams appear (12).
7. **Count the waves.** Set `waveCount` to 4, then 1, in `chunkFaces.wgsl`
   and see how few it takes before the water reads as a pattern (17).
8. **One colour of water.** Give `waterAbsorption` the same number for red,
   green and blue, and watch the shallows lose their turquoise (17).
9. **Sink it.** Set the dropped item's density above 1 in
   `droppedItemPhysicalSettings` and throw one in; then set its water drag
   to 0 and watch it bob without settling (17).
10. **Fill or vertices?** Run the grass bench's contact sheet ("Cards 48")
    at `OURCRAFT_WINDOW=480x270` and `1920x1080` and compare the grass
    pass's share of the frame against post's. Then do the same with the
    bush thinning off (`OURCRAFT_GRASS_BUSH_KEEP=1`) and see which way the
    shares move (18).
11. **See the cards leave.** Set `bushKeepSoft` in `chunkFaces.wgsl` (and
    `grassBushKeepSoft` in `wgpuWorld.h`) to 0.001 and walk through the
    field: the dither was what hid the cards going (18).
12. **Open the seam again.** Return `y * 2` from `halfDetailY` in
    `chunk.cpp`, run at `OURCRAFT_LOD_STRENGTH=5`, and look for the step
    along where half detail begins, from the ground and from above (18).

---

## Resource shelf

### Start here: explainers

- [The Book of Shaders](https://thebookofshaders.com/). Fragment shaders
  from nothing: shaping functions, colour, shapes, random, noise. Edits
  live in the page.
- [3D Game Shaders For Beginners](https://lettier.github.io/3d-game-shaders-for-beginners/)
  by David Lettier. One page per effect, each with the idea, the code and
  pictures: outlining, fog, blur, bloom, SSAO, motion blur, chromatic
  aberration, reflection, refraction, posterisation, pixelisation, sharpen,
  film grain, lookup tables, gamma, depth of field. The closest thing to
  this file's contents list with full lessons behind it.
- [LearnOpenGL](https://learnopengl.com/). The techniques as most engines,
  and this game's GL ancestor, first learned them.
- [Catlike Coding](https://catlikecoding.com/unity/tutorials/). Unity
  tutorials, but each builds the effect from an empty file and explains
  every line. The Custom SRP series
  ([Post Processing](https://catlikecoding.com/unity/tutorials/custom-srp/post-processing/),
  HDR, Color Grading, Render Scale, Particles) is a renderer's post stack
  built in order.
- [Inigo Quilez's articles](https://iquilezles.org/articles/). The maths:
  fog, noise, distance fields, texture repetition, palettes.
- Acerola's [post-processing playlist](https://www.youtube.com/playlist?list=PLUKV95Q13e_Un6ADYZ9NyWJ3W1R2cbCYv)
  and [channel](https://www.youtube.com/@Acerola_t). Videos that each take
  one effect from the idea to a working shader; most of this file's
  sections have one. The code is in
  [Post-Processing](https://github.com/GarrettGunnell/Post-Processing)
  (fog, bloom, edge detection, colour correction, tone mappers, sharpness,
  blend modes, dithering, palette swapping, Kuwahara, difference of
  Gaussians, the pixel-art upscaler, blur),
  [AcerolaFX](https://github.com/GarrettGunnell/AcerolaFX), and the
  repositories named in sections 3, 8, 10, 11, 13 and 15.
- [Shadertoy](https://www.shadertoy.com/). Thousands of effects with their
  source, to read and to break.

### Frame breakdowns

How shipped games put the pieces together. Read one beside section 1's list
of this game's passes and match them up.

- [Behind the Pretty Frames](https://mamoniem.com/category/behind-the-pretty-frames/)
  by Muhammad A.Moniem. Long captures of whole frames, pass by pass, with
  the render targets shown. Seven so far:
  [God of War](https://mamoniem.com/behind-the-pretty-frames-god-of-war/),
  [Elden Ring](https://mamoniem.com/behind-the-pretty-frames-elden-ring/),
  [Resident Evil](https://mamoniem.com/behind-the-pretty-frames-resident-evil/),
  [Death Stranding](https://mamoniem.com/behind-the-pretty-frames-death-stranding/),
  [Diablo IV](https://mamoniem.com/behind-the-pretty-frames-diablo-iv/),
  [Detroit: Become Human](https://mamoniem.com/behind-the-pretty-frames-detroit-become-human/)
  and [PRAGMATA](https://mamoniem.com/behind-the-pretty-frames-pragmata/).
  The Elden Ring one is a good first read: its frame is cascaded shadows, a
  G-buffer with dithering, decals, SSAO, then a post chain of depth of
  field, colour grading, anti-aliasing, bloom, light shafts, tone mapping
  and a LUT, which is sections 14, 3, 15, 5, 6 and 2 of this file in one
  game.
- Adrian Courrèges's graphics studies:
  [GTA V](https://www.adriancourreges.com/blog/2015/11/02/gta-v-graphics-study/),
  [DOOM (2016)](https://www.adriancourreges.com/blog/2016/09/09/doom-2016-graphics-study/),
  and his [compilation](https://www.adriancourreges.com/blog/2020/12/29/graphics-studies-compilation/)
  of everyone else's. Shorter and more illustrated than the above.
- Emilio López's
  [The Rendering of Rise of the Tomb Raider](https://www.elopezr.com/the-rendering-of-rise-of-the-tomb-raider/).
- Steven Wittens's
  [Teardown Frame Teardown](https://acko.net/blog/teardown-frame-teardown/).
  A voxel game, and so the nearest relative of this one.
- Simon Schreibt's [Render Hell](https://simonschreibt.de/gat/renderhell/),
  for what a draw call costs and why passes are ordered as they are.
- [RenderDoc](https://renderdoc.org/), the tool most of these were made
  with. This game's own version is the pass dump in `wgpuWorld.cpp`
  (`OURCRAFT_PASS_DUMP=N` writes frame N's targets as images, step by
  step).

### Production source: Unity's HDRP

The [post-processing shader folder](https://github.com/Unity-Technologies/Graphics/tree/ce1905322722287c1420a6d85de14158c1648a84/Packages/com.unity.render-pipelines.high-definition/Runtime/PostProcessing/Shaders),
by file. Most are compute shaders; `.hlsl` files are shared code. Read the
matching explainer first, then the file to see what a shipping version adds.

| Files | What they are | Section |
| --- | --- | --- |
| `Exposure.compute`, `HistogramExposure.compute`, `ApplyExposure.compute` | Auto exposure, by average or by histogram | 2, 15 |
| `LutBuilder3D.compute` | Every grading control and the tone mapper baked into a 3D LUT each frame | 2 |
| `UberPost.compute` | One pass applying lens distortion, chromatic aberration, bloom, vignette and the LUT | 2, 8 |
| `FinalPass.shader` | The last pass: film grain, the 8-bit dither, optional FXAA, the final upscale filter | 3, 8, 9 |
| `BloomPrefilter.compute`, `BloomBlur.compute`, `BloomUpsample.compute`, `BloomCommon.hlsl` | Bloom's three steps | 5 |
| `DepthOfField*.compute`, `DoF*.compute` | Two depth of field implementations: circle of confusion, tiles, gather, combine | 15 |
| `MotionBlur*.compute` | Motion blur: velocity preparation, tile maxima, the blur | 15 |
| `FXAA.compute`, `SubpixelMorphologicalAntialiasing.*`, `TemporalAntiAliasing.shader`, `TemporalAntialiasing.hlsl` | The three anti-aliasing families | 7, 9, 15 |
| `EdgeAdaptiveSpatialUpsampling.compute`, `ContrastAdaptiveSharpen.compute`, `PostSharpenPass.compute`, `RTUpscale.hlsl`, `DLSSBiasColorMask.shader` | Upscaling and sharpening | 9 |
| `LensFlareDataDriven.shader`, `LensFlareScreenSpace.shader`, `LensFlareMergeOcclusionDataDriven.compute` | Lens flares, placed by data or found in the image | 15 |
| `PaniniProjection.compute` | Reprojects a wide field of view so the edges stretch less | — |
| `NaNKiller.compute` | Replaces broken pixels (not-a-number, infinity) before a blur spreads them across the screen | — |
| `CompositeWithUIAndOETF.shader` | For HDR displays: combines the UI with the scene and applies the display's transfer curve | 2 |

Fog, volumetrics, reflections and shadows are not post passes in HDRP; they
are next door, under
[`Runtime/Lighting`](https://github.com/Unity-Technologies/Graphics/tree/ce1905322722287c1420a6d85de14158c1648a84/Packages/com.unity.render-pipelines.high-definition/Runtime/Lighting)
(`VolumetricLighting`, `AtmosphericScattering`, `ScreenSpaceLighting`,
`Reflection`, `Shadow`). Unity's manual explains what each effect's settings
mean, starting from
[Post-processing in HDRP](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@14.0/manual/Post-Processing-Main.html).

### Talks, papers and collections

- [Advances in Real-Time Rendering](https://advances.realtimerendering.com/),
  the SIGGRAPH course, every year's slides. Where studios publish:
  volumetric fog (2014, 2015), temporal anti-aliasing (2014), stochastic
  screen-space reflections (2015).
- GPU Gems [1](https://developer.nvidia.com/gpugems/gpugems/contributors),
  [2](https://developer.nvidia.com/gpugems/gpugems2/copyright) and
  [3](https://developer.nvidia.com/gpugems/gpugems3/contributors), free
  online (the chapters are in each page's sidebar). Old, and many chapters
  are still the standard account.
- [Journal of Computer Graphics Techniques](https://jcgt.org/), free,
  short, practical papers with code.
- [Real-Time Rendering](https://www.realtimerendering.com/), the textbook,
  and its site's resource pages.
- Jendrik Illner's [Graphics Programming weekly](https://www.jendrikillner.com/tags/weekly/),
  for finding what was written this year.
- Stephen Hill's [SIGGRAPH and GDC link collections](https://blog.selfshadow.com/publications/).
