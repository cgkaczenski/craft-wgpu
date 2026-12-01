# Optimization roadmap and learning outline

Drafted 2026-11-29 from
[`Sandbox game techniques I found or Invented.txt`](Sandbox%20game%20techniques%20I%20found%20or%20Invented.txt)
(a transcript of another voxel engine's write-up), checked against ourCraft's
code at commit `d6286ca`. It is two things at once:

- **A roadmap.** Items O0 to O17, in the order to build them, grouped into
  tracks (one branch and one session each, as in
  [`next-roadmap.md`](next-roadmap.md)).
- **A learning outline.** Each item says what the technique is, how it works,
  and what ourCraft does today. As each item is built, what was learned goes
  into its **Learnings** block (see "Keeping the learnings" below).

The source's numbers are for its engine, not ours. Where it says "3 to 10
percent", read it as a reason to try, not a promise.

---

## How to read this

Each item is: **what it is → how it works → in ourCraft today → the plan →
done when → learnings**.

| Word | Meaning here |
| --- | --- |
| Chunk | ourCraft's: 16×16 columns, 256 tall (`CHUNK_SIZE`, `CHUNK_HEIGHT` in `include/gameLayer/metrics.h`). The source's are 64×64×64 cubes |
| Face | One square side of a block, as the chunk mesh stores it: 16 bytes (`faceBytes` in `wgpuWorld.cpp`), drawn as one instance of 4 vertices (two triangles) |
| Quad | A rectangle on screen made of triangles. Greedy meshing makes quads bigger than one face |
| Mesh / bake | Turning a chunk's blocks into faces. ourCraft calls it baking (`Chunk::bake`, `chunk.cpp`) |
| LOD | Level of detail. ourCraft has two: full, and half (`chunkLod1`, blocks twice as big) past `lodFullDetailChunks()` |
| Binary mask | One bit per block: solid or not, water or not. 64 blocks in one `uint64_t` |
| Count | Something the game can print without timing: faces, chunks drawn, chunks culled. Needs no OK to measure |
| Timing | Milliseconds. Needs the user's OK first (see "Measuring") |

## Measuring

Two rules from the user hold for every item:

- **Ask before any timed test.** Frame times and GPU pass timings need an OK
  first. Until then, show each item worked with **counts** (faces drawn,
  chunks culled, chunks generated per second of a scripted walk) and one
  short **screenshot run** that shows nothing changed on screen.
- **An optimization must not change the look,** unless the user agrees to the
  change. The check is a screenshot before and after from the same spot
  (`OURCRAFT_SPAWN`, `OURCRAFT_LOOK`, `WGPU_SCREENSHOT_FRAME`), compared by
  eye or by a pixel diff.

When a timing is OK'd, follow `measuring-frame-cost` (memory):
`OURCRAFT_VSYNC=0`, `OURCRAFT_FRAME_CAP=0`, borderless full screen, read the
frame pacing line, not the mean, and state the frame size with every number.

## Keeping the learnings

When a session builds an item, it adds to that item's **Learnings** block,
before the user reviews the work:

- One bullet per thing learned, dated and with the branch:
  `- 2026-12-02, opt-meshing: ...`
- What was **measured** (the count or timing, the spot, the frame size),
  what **surprised** us, what **didn't work** and why, and what the next
  item should know.
- If the plan for a later item changed because of it, edit that item too and
  say so in the bullet.
- Write it as for someone learning the technique: what the code does, which
  function, and why. Not a commit log.

The **Learnings so far** section at the end gathers the ones that matter
beyond their own item, one line each with a link back.

---

## Tracks at a glance

| Track | Branch | Items | Files | Shares |
| --- | --- | --- | --- | --- |
| A | `opt-meshing` | O1 O2 O15 O16 O3 O4 O5 | `chunk.cpp`, `chunkSystem.cpp`, `chunkFaces.wgsl` / `world.wgsl`, the face upload in `wgpuWorld.cpp` | `chunk.cpp` with track 9 (`lod-water`); `chunkFaces.wgsl` with track 5 (`grass-finish`) |
| B | `opt-culling` | O6 O7 O8 | `renderer.cpp` (the culling loop), `wgpuWorld.cpp` (draw records), new compute WGSL | `wgpuWorld.cpp` with most look tracks (different parts) |
| C | `opt-worldgen` | O9 O10 O11 O12 O13 | `worldGenerator.cpp`, `serverChunkStorer.cpp`, `structure.cpp`, `physics.cpp` | `worldGenerator.cpp` with track 11 (`worldgen`) |
| D | `lod-water` (track 9) | O14 | `chunk.cpp`, `chunkSystem.cpp` | Is track 9's "Distant LOD terrain"; do after A |

O0 comes first and is small; it can go on whichever track starts first.
A, B and C touch separate files and can run at once. A before D.

**Recommended order inside the plan:** O0 → O1 → O2 (biggest win the source
names) → O15 (the shadows, agreed with the user on 2026-11-29) → O16 (the
walk's slow frames, traced) → O3 → O6 →
O7 → O8, with track C in parallel. O4, O13 and O14 last.

---

## O0. Counts first

**What.** Before changing how anything is drawn or made, print the numbers
that each later item will move.

**In ourCraft today.** `wgpuWorld.cpp` already prints per-cascade shadow
chunk and face counts (`lastShadowChunks`, `lastShadowFaces`) and has
per-pass GPU timestamps (the grass bench). The culling loop in `renderer.cpp`
sets `Culled` per chunk, and the debug chunk map in `gamePlayLogic.cpp` draws
it. There is no log line for: faces drawn in the main pass, chunks drawn vs
culled vs loaded, chunks baked per frame and how long the frame waited for
them, chunks generated per second on the server.

**The plan.** One stats line (an env var, as the others) with: chunks
loaded / in frustum / drawn; opaque faces drawn; triangles drawn; chunks
baked this frame; chunks generated this second. Wall-clock times for bake
and generation go in too, but are only read with the user's OK.

**Done when.** A scripted run at a fixed spot prints the line, and the
numbers match the chunk map.

**Built (2026-11-29, `opt-meshing`).** Two shutdown lines rather than one
live line. `chunk bakes:` (`printChunkBakeStats`, `chunkSystem.cpp`): chunks
baked on the main thread and on workers, frames that baked, and the bake
step's milliseconds (in all, waiting on workers, uploading, and per baking
frame at 50/90/99% and the slowest). `server chunks:`
(`printChunkGenerationStats`, `serverChunkStorer.cpp`, printed in
`closeServer`): chunks generated and loaded from disk, and the time of each
step. Loaded / visible / drawn chunks and faces were already in the
`WebGPU world last frame:` line, so nothing new there.

**Learnings.**

- 2026-11-29, opt-meshing: the frame wasn't waiting on the workers, it was
  baking. On a scripted walk (a copy of test2, 600 blocks west from
  179,110,-26 in 1800 frames, 1920x1080 borderless full screen, vsync off, no
  cap, the user's saved view distance and 2 bake threads), the bake step took
  a median 1.09 ms of the frames that baked (90% 2.78, 99% 4.66, slowest
  10.6), but only 161 of its 3735 ms were spent waiting. The rest was the
  main thread baking its own one or two chunks a frame (3797 of 8588). So
  O1 had to take the main thread's bakes away, not only the wait.
- 2026-11-29, opt-meshing: the server generates a new chunk in about 8 ms
  (8.5 and 7.9 ms each on two walks, 903 and 883 chunks), on one thread;
  loading one from disk is about 0.45 ms. See O9.
- 2026-11-29, opt-meshing: the `WebGPU world last frame:` draw count isn't a
  check that two runs drew the same world. It includes the shadow cascades,
  whose far one redraws only some frames, so it moves with timing. Compare
  the opaque and transparent face counts of a still, fully loaded scene
  instead. Even those drift by a few faces between two identical runs (5
  opaque and 16 transparent of 733,000 and 39,700 at test2's lawn after 8000
  frames): the world is live (random ticks, flowing water).

---

## Track A: `opt-meshing`

### O1. Bake off the frame (found in the code, not in the source)

**What.** Meshing a chunk on worker threads while frames keep drawing, and
swapping the new mesh in when it is ready.

**In ourCraft today.** `ChunkSystem::update` (`chunkSystem.cpp`) hands up to
`100 + threads` dirty chunks to the bake pool, bakes on the main thread too,
then calls `threadPool.waitForEveryoneToFinish()` before the frame goes on.
So a frame that has chunks to bake waits for all of them. This is the likely
cause of hitches while walking into new land, and it makes every later
meshing cost (O2's greedy pass) land in the frame.

**The plan.** Bake into per-thread results that the main thread picks up on
a later frame (a ready queue). The old mesh stays drawn until the new one is
uploaded. Block edits near the player keep priority so a broken block
disappears in the same frame as today; check this with a scripted break.

**Done when.** The O0 line shows frames no longer wait on bakes (or only for
the edited chunk), and a scripted walk into new land shows no holes or old
meshes left behind.

**Built (2026-11-29, `opt-meshing`).** `asyncBake` in `chunkSystem.cpp`.
The main thread hands out jobs and takes finished ones in; it never bakes,
except the chunks the player edited this frame (`BakeNow`, set by
`markChunkEditedFromBlockPos` in the client's place and break functions:
the block's chunk, and its neighbour for a block on the edge). A job is a
copy: the chunk's whole `ChunkData` and half-detail blocks, and from each
of the eight neighbours only the edge column the bake reads, both levels.
Copying when the job is handed out is what makes it safe: the frame keeps
changing the real chunks (edits, the light system, chunks arriving and
leaving) while a worker bakes the copy. The real chunk's dirty flags are
cleared on hand-out, so anything that dirties it while the job is out makes
it bake again after. Up to two jobs per thread are out at once. A chunk
dropped while its job is out has the job cancelled (`dropChunkAtIndexUnsafe`).
The workers sleep on a condition variable when idle; the old pool's threads
spun. Setting: **Chunk building: alongside** (Rendering page, next to "Chunk
building extra threads"), saved as `asyncChunkBaking`; "in the frame" is the
old path, and so is 0 extra threads. `OURCRAFT_ASYNC_BAKE=0|1` overrides it.

**Learnings.**

- 2026-11-29, opt-meshing: the bake only reaches a neighbour through
  `justGetBlock`, which clamps any outside coordinate to the neighbour's
  edge (x = -2 reads the left chunk's x = 15, like x = -1). So a job needs
  one edge column per side (16 x 256 blocks) and one column per corner, not
  eight whole chunks. That's what keeps the copy cheap: 0.019 ms a job on
  average (181 ms for 9534 jobs).
- 2026-11-29, opt-meshing: the bake step went from a median 1.09 ms to 0.13
  (90% 2.78 to 0.20, 99% 4.66 to 0.27, slowest 10.6 to 0.54) on the same
  walk as O0. What's left is the hand-out copies and uploading the results.
  But the frame itself barely moved: median 16.53 to 16.19 ms, 99% 25.4 to
  24.2, slowest 35.7 to 27.5, and frames that took two refreshes stayed at
  about 19% (337 and 336). Something else, probably the GPU, limits these
  frames. The win is the tail (no more 10 ms bake frames) and spare main
  thread time, not the median. The workers also baked about 10% more
  chunks in the same time (9530 against 8588).
- 2026-11-29, opt-meshing: a still scene ends with the same faces both ways
  (test2's lawn, 8000 frames: 733,352 and 39,682 the old way, 733,371 and
  39,702 the new way, within the drift two old runs show). But the old path
  was still baking at frame 3000 (2998 of 3000 frames had work) while the
  new one had finished by then, with 10% more faces drawn at that point.
  New land fills in faster.
- 2026-11-29, opt-meshing: breaking a block shows on the same frame both
  ways (screenshots of frames 1500 to 1505 after a scripted break change
  identically). Not tried in the game: switching the setting mid-game, and
  a chunk dropped while its job is out (0 cancelled on the walk).
- For O2/O3: greedy meshing's extra bake time now lands on the workers, not
  in the frame. What it costs is how fast new land fills in, so O3 (binary
  greedy) matters less for frame time than the plan assumed.

### O2. Greedy meshing

**What.** Merging neighbouring faces that look the same into one bigger
rectangle, so a flat field of grass tops is a few quads instead of hundreds.
The source measured 25 to 35 percent faster drawing.

**How.** For each of the six face directions, take one slice of the chunk at
a time. In the slice, start at a visible face, grow it along one axis while
the next face matches, then grow that row along the other axis while every
face in the next row matches. Mark the covered faces used. Faces "match" only
if everything the shader reads from them is the same: texture, light level,
ambient occlusion corners, tint. The texture then has to repeat across the
rectangle: the UV goes from 0 to the rectangle's width, and the shader takes
`fract()` of it inside the texture array layer.

**In ourCraft today.** One face per visible block side. A face is 4 `int`s
read per instance (`faceBytes`), with a corner table and UV table in storage
buffers. Several things read faces one block at a time and would break if a
face covered many blocks: the grass blades and turf drawn on top of every
exposed grass block, the grass cells `Renderer` works out from the blocks,
per-face light and AO, water's per-corner heights, the snow cover, the
block-breaking crack.

**The plan.**
1. Merge only faces that are truly the same for the shader (same texture,
   light, AO and tint), so the look does not change. Leave out of merging
   anything with per-block extras (grass tops with blades, water, snow, any
   face with decals).
2. A new face record (or a flag in the existing one) for "w × h blocks",
   the vertex shader stretching the corners and the fragment shader
   repeating the texture. Mipmaps and the texture array need the repeat done
   by hand (`fract` + `textureSampleGrad` so the mip level doesn't jump at
   the seams).
3. A setting (`greedyMeshing`, on by default, off brings back one face per
   block side), per `new-work-is-default`.
4. LOD 1 (half detail) too.

**Ask the user before building:** whether merging may change the look
slightly (smooth light and AO across a merged face are interpolated over the
whole rectangle, not per block), or must stay pixel-identical (merge less).

**Done when.** O0's face count drops (expect most in flat land and walls of
stone), screenshots before/after at three spots (a meadow, a cliff, a cave)
look the same, and breaking a block in a merged face shows the right faces
at once.

**Built (2026-11-29, `opt-meshing`).** The user chose: a slight change is
OK; no merging while the PSX look is on; full and half detail both. A pass
after the bake, `mergeFaces` in `chunk.cpp` (after `arangeData`), so the
per-block bake is untouched. It merges a cube's six faces, full detail
(orientations 0-5) and half detail (82-87), only when the first and third
ints (less y) are equal: shape, texture, colour, light, AO pattern and
flags. Not water, and not a texture that spans several blocks
(`wgpuWorld::textureSlotSpansBlocks`). The size goes in bits that were
free on everything but water: the third int's bits 8-13 and the shape's
13-15, U up to 16 and V up to 32 (a cliff taller than 32 is two faces).
`faceVertex` (`chunkFaces.wgsl`) stretches the corners and the texture
coordinates (`mergedCorner`, working out the UV's direction from the
corner table, as `spannedLayer` does). `fs_main` and `fs_depth` start with
`unmergeFace`, which takes each pixel back to its own block (`blockPos`,
`inBlock`, the UV's fraction), so everything after works per block as
before; the textures are read with `textureSampleGrad` and the derivatives
of the coordinates before that step, so the mip level doesn't jump at each
block's edge. The turf's copy of the grass tops (`setChunkFaces`) splits a
merged top back to one face per block, so the turf is as before. Setting:
**Greedy meshing: on** (Rendering page, after "Chunk building"), saved as
`greedyMeshing`; `OURCRAFT_GREEDY=0|1` overrides it. The Renderer turns it
off while the PSX look is on and rebakes the loaded chunks when that
changes. A `greedy meshing (O2):` line at shutdown gives the faces before
and after.

**Learnings.**

- 2026-11-29, opt-meshing: a quarter fewer faces, not more. test2's still
  scene (179,80,-26 looking west, 1920x1080, after 3000 frames): 733,353
  opaque faces became 547,320 (-25%), and the far shadow cascade's 2.19
  million became 1.61 million (the middle one 783,217 to 581,025). The
  shore, the river and the ledge spots: -23%, -25%, -25%. The shutdown line
  agrees: of 3.67 million faces baked, 75.5% were left.
- 2026-11-29, opt-meshing: the AO pattern is what stops most merges, not
  light. Counting each placed face against the next one along V (a one-off
  count, since removed) at the still scene: 585,003 pairs matched; 530,539
  differed only by AO, 195,992 by texture (different blocks), 148,203 by
  light, 80,235 by the leaf or tuft-above bit, 3023 by the low flags. test2
  is hilly: almost every one-block step puts an AO edge on the faces around
  it. More merging would need AO that isn't part of the face (per corner,
  as the demo does, interpolated over the rectangle), which changes the
  look; ask the user before trying it.
- 2026-11-29, opt-meshing: what didn't need changing. Grass cells
  (`findGrassCells`) read blocks, not faces. The crack decal has its own
  faces. The far tufts stay last (merged faces go first), which
  `setChunkFaces`' tuft count needs. Most per-block work in the fragment
  shader (puddles, snow speckle, point lights, the AO lookup, the water
  caustics' coordinates) reads `blockPos` and `inBlock`, so one function
  at the start of the fragment shader covers all of it. There are no free
  interpolants left (16 locations used), so the fragment shader finds the
  face's axes from the normal and its size isn't known there.
- 2026-11-29, opt-meshing: screenshots match the old path at the four
  spots, apart from moving water, the clock and the FPS text, and a block
  broken in a merged face leaves the same hole on the same frame (frames
  1529-1533 change the same way both ways). With the PSX look forced on
  (`OURCRAFT_PSX=2`) nothing is merged. Not measured: frame time (no timed
  test was asked for).
- 2026-11-29, opt-meshing: the user's two free-play runs in a copy of test2
  (1920x1080, their 60 cap, different routes and lengths, so a hint, not a
  measurement): merged, frames 21.6 ms mean, 18.5 median, 90% 31.0, and 5%
  took three or more refreshes; the old way 23.2, 19.9, 33.8 and 16%. Both
  sit well under the cap, so these scenes are heavier than the scripted
  spot (16.5 ms there); the far shadow cascade (1.68 against 2.26 million
  faces) is O15's question.
- 2026-11-29, opt-meshing (timed in O15, with the user's OK): the still
  scene back to back, the old way then merged, 1920x1080 borderless full
  screen, vsync off, no cap, 3000 frames after 1500: frame median 17.53 to
  16.60 ms, mean 17.62 to 16.67, 99% 20.5 to 19.4; GPU frame 17.16 to
  16.24; the opaque pass 7.78 to 7.16 and shadow 1 2.58 to 2.11. About 5%
  off the frame for 25% fewer faces: the faces' vertices are only part of
  each pass. One run each way.
- 2026-11-29, opt-meshing: merged tops made the grass edge decals flicker
  (the user's bug snapshot: the dark border a grass block lays on the path
  blocks beside it). The decal is a separate transparent face drawn at the
  same height as the top under it. Over a one-block top the two have the
  same corners and the same depth; over a merged top the depth comes from a
  bigger triangle, comes out a hair different, and the two fight: horizontal
  streaks through the border that shimmer as the camera moves. Fix: a top
  that may get a decal (a decal-taking block, not grass, with a grass block
  on any of its 8 sides) is marked while baking (bit 13 of the `y` int,
  `keepApartBit`, cleared before the face is stored) and stays one face a
  block. Checked at the snapshot spot (snapTmp, 70,74,7 looking 123.4/-27.4,
  1920x1080, frames 2400-2407): without the mark the streaks are there,
  with it the border matches the old path, and the frame-to-frame change is
  the same as the old path's (about 600 pixels, the grass swaying). The
  first check, at frame 1500, was useless: the player was still settling
  and the grass block not yet loaded. Wait for a settled frame (2400 here)
  before comparing. The same goes for O3, and for anything else drawn on
  top of a face at the same depth.

- 2026-11-29, from reading `binary_greedy_mesher_demo` (Rust/Bevy, the
  mesher behind Tantan's video; nothing run or measured): its merge key is
  only the block type plus the face's ambient occlusion, and two faces merge
  only if both match. Ours must hold everything the face record carries:
  texture (including a brick's random variation, which is picked per block,
  so varied blocks will merge less), paint colour, the light byte, `aoShape`,
  the water/grass flags and the shape (orientation). Light here is one value
  per face, so open land in full sky light (15) has the same light
  everywhere and merges well; caves and the ground next to torches won't.
- Same reading: the demo has no textures at all (one colour per block type),
  so it doesn't solve the texture repeat. That part of the plan (UV times the
  rectangle's size, `fract`, `textureSampleGrad`) is ours to build, and so is
  `spannedLayer` in `chunkFaces.wgsl`: a texture that spans N x N blocks
  picks its slice from the block's position, so a merged face must pick it
  per pixel from the world position instead, or those blocks stay unmerged.
- Same reading: the demo puts ambient occlusion in the key and then sets it
  per vertex (3 neighbour bits per corner), flipping the quad's diagonal when
  opposite corners differ so the shading doesn't streak. We have a per-face
  `aoShape` pattern instead, so keeping AO in the key (faces with any AO
  rarely merge) keeps our look as it is. A face with no AO is the common
  case in open land.
- Same reading: a demo vertex is one `u32` (position 6 bits x3, AO, normal,
  type). Our face is 16 bytes and has no room for a size: `x` and `z` are
  world block coordinates using the whole int, and the `y` int's 32 bits are
  all taken (y, the bits above it that `chunkFaces.wgsl` reads as `aboveY`,
  the leaf and blade-ground bits, light, flags). The merged width and height
  (1 to 16 across, up to 256 tall: 4 + 8 bits) need either a fifth int (20
  bytes a face, but far fewer faces) or `x` and `z` stored relative to the
  chunk, with the chunk's corner coming from the draw. Decide this first in
  O2.
- Same reading: the demo checks whether a chunk is all one block and skips
  meshing it, and stores such a chunk as a single block. Worth the same
  early exit here for all-air sections once O6 adds sections; today a whole
  column is rarely all one block.

### O3. Binary greedy meshing

**What.** The same result as O2, but found with bit operations on rows of
64 blocks at a time instead of checking blocks one by one, which makes greedy
meshing cheaper than plain meshing. The source links Tantan's video on it.

**How.** Keep one bit per solid block along each axis (a binary mask, see
O12). A face is visible where a block is solid and its neighbour isn't:
`solid & ~(solid >> 1)` gives every visible +x face in a row in one
operation. Then the greedy step works on bits: the run length of a face is
the count of trailing ones (`std::countr_one`), and a row can be merged with
the next when `(rowA & mask) == (rowB & mask)`. Faces that differ in texture
or light are split into one mask per kind.

**In ourCraft today.** Nothing binary in meshing. A chunk is 16 wide (a row
plus its two neighbours' edges is 18 bits: fits a `uint32_t`) and 256 tall
(4 `uint64_t` per column).

**The plan.** (Since O1, bakes run on worker threads, so a slower bake
shows as land filling in later, not as a slower frame. Measure O3 by how
fast a walk fills in.) After O2 works, swap its face search for the binary one, with
O2's result as the check: both must give the same faces. Keep O2's code
until the user says to drop it.

**Done when.** The same faces as O2 (compared in a test), and the bake time
per chunk, if the user OKs a timing, is lower than one face per block side
was before O2.

**Learnings.**

- 2026-11-29, opt-meshing (O2 built): O2 is a pass over the faces after
  the old bake, not a new bake. O3 can replace both with one binary pass
  that finds the visible faces and merges them, keyed as `mergeFaces` keys
  them; O2's output is the check. Since bakes run on workers, O3 makes land
  fill in faster, it doesn't change the frame.
- 2026-11-29, from reading `binary_greedy_mesher_demo` (nothing run): the
  steps, in `src/greedy_mesher_optimized.rs`. (1) One pass over the chunk
  and its one-block border fills `axis_cols[3][34][34]`, a `u64` of solid
  bits per column along each axis. (2) `col & !(col << 1)` and
  `col & !(col >> 1)` give the faces facing each way along that column, and
  the two border bits are dropped. (3) Each face bit goes into a plane: a
  `[u32; 32]` of rows per (direction, slice), bucketed by its merge key.
  (4) `greedy_mesh_binary_plane` takes a row, finds a run with
  `trailing_zeros` and `trailing_ones`, makes a mask of that run, and grows
  into the next rows while `(next & mask) == mask`, clearing the bits it
  used. For us: columns are 256 tall, so (1) and (2) work on 4 `u64` per
  column along y (with the carry between words), and rows along x and z are
  18 bits with the border, a `u32`.
- Same reading: the demo buckets faces with a `HashMap` keyed by AO and
  block type, then a second `HashMap` by slice. Its author notes this is
  slow with many block types. Our key (see O2) has far more values, so use
  a flat list of (key, plane) built per slice and sorted or indexed by key,
  not hash maps.
- Same reading: the demo's note says its border loops (reading the
  neighbours' edges, with an unoptimised lookup per block) take almost as
  long as the inner loop. Ours are already cheap: since O1 the job holds a
  copy of each neighbour's edge column, so reading the border is reading
  plain arrays.
- Same reading: the demo has no level of detail ("not implemented") and
  doesn't guard against stale results: an edited chunk is just queued again
  and whatever finishes is shown. O1's dirty flags (cleared at hand-out, so
  an edit during a bake bakes again) already cover what the demo skips. Its
  chunk snapshots are `Arc` with copy-on-write, so taking one is free; ours
  copy, at 0.019 ms a job, which is small enough not to change.

### O4. One triangle per quad

**What.** Drawing each rectangle with one big triangle instead of two, and
cutting off the parts outside the rectangle. The source measured 3 to 10
percent on top of greedy meshing.

**How.** Take the rectangle's corner, and make a triangle with legs twice
the rectangle's width and height. The triangle covers the whole rectangle
plus two small corners outside it. Those are cut away. The cut is the part
to get right:

- **Clip distances** (`WGPUFeatureName_ClipDistances` is in the vendored
  `webgpu.h`; WGSL `enable clip_distances;`): the rasterizer drops the
  extra corners before the fragment shader runs. This is the cheap way.
- **`discard` in the fragment shader**: works everywhere but on Apple's GPUs
  (tile-based, with hidden surface removal) a `discard` can switch off the
  early depth test for that pipeline, which could cost more than it saves.

**In ourCraft today.** Each face is an instance of 4 vertices (a strip, two
triangles). Saving is one vertex per face, and the long thin triangles
between two triangles are gone (GPUs shade 2×2 pixel groups, so the shared
diagonal is shaded twice).

**The plan.** After O2/O3 (the gain is per quad, so measure it on the
merged mesh). Clip distances only; if the feature is missing, skip the item
rather than use `discard`. A setting to switch back.

**Done when.** Screenshots match O2's. Whether it is faster can only be
known by timing, so ask; if it isn't faster on this Mac, write that down
here and switch it off by default.

**Learnings.** _None yet._

### O5. Fill and copy whole columns

**What.** Writing many blocks with one `std::fill` / `std::copy` instead of
one `setType` per block, by keeping each column's blocks next to each other
in memory. The source measured about 4 times faster block placement.

**In ourCraft today.** Already laid out for it: `ChunkData::blocks` is
`[x][z][y]`, so a column's 256 blocks are contiguous. But the generator
(`worldGenerator.cpp`) sets blocks one at a time (`startPos[y].setType(...)`
in loops over `y`). `Block` is 4 bytes (type and flags, light, colour), so a
fill writes whole `Block` values, not only the type.

**The plan.** In the generator's hot loops (the stone below the surface, the
water fill, air above), replace the per-`y` loops with `std::fill` of a
prepared `Block`. Keep the output identical: a test generates chunks with
the old and new loops from the same seed and compares the bytes. Belongs
with track C (it is `worldGenerator.cpp`), listed here because the source
groups it with meshing.

**Done when.** The byte-for-byte test passes on a few hundred chunks.

**Learnings.** _None yet._

### O15. What the shadows cost (look right after O2; found in the code)

**What.** Finding out how much of the frame the sun's shadow cascades take,
and why, before changing them.

**In ourCraft today.** Three cascades (`wgpuWorld.cpp`, Milestone 13). Each
redraws every loaded chunk's opaque faces that fall in its box. The far
cascade drew about 1.8 to 2.3 million faces in the O1 runs, more than the
main pass, and redraws only on some frames, which may be the frames that
take two refreshes (19% of frames on the O1 walk). Since O2 it is 1.61
million at test2's still scene (2.19 before), redrawn 50 times in 3000
frames there. The `WebGPU world last
frame:` line already gives each cascade's chunks and faces
(`lastShadowChunks`, `lastShadowFaces`), and the grass bench has per-pass
GPU timestamps.

**The plan.** Investigation first, no change without the user. (1) After
O2, read the cascades' face counts again: greedy faces cut them as much as
the main pass. (2) With the user's OK for a timed run, the per-pass GPU
times of the three cascades, and whether the slow frames line up with the
far cascade's redraws. (3) Then propose a change: candidates are spreading
the far cascade's redraw over several frames, drawing it from half-detail
(LOD 1) faces, or culling chunks whose shadow can't reach the view.

**Done when.** The user has the numbers and has picked what (if anything)
to build.

**Built for measuring (2026-11-29, `opt-meshing`).** `OURCRAFT_GPU_TIMING=1`
turns on the grass bench's per-pass GPU timer without the bench (and its
presets), and the shutdown's `WebGPU GPU time` line then has two more
groups, `frame, far shadow redrawn` and `frame, far shadow kept`. A new
shutdown line, `WebGPU far shadow redraws (O15):`, gives the wall-clock
frame times of each redraw's frame and the four after it, against every
other frame.

**Learnings.**

- 2026-11-29, opt-meshing: the far map's redraw isn't what makes frames
  slow. test2's still scene (179,80,-26 looking west, 1920x1080 borderless
  full screen, vsync off, no cap, 3000 frames after 1500, merging on): it
  redraws every 60 frames, and the second frame after each redraw takes
  about 2 ms more (18.7 against 16.6 ms; the redraw's own frame and the
  next don't move: the GPU runs two frames behind). That is 49 frames in
  3000. On the O1 walk (600 blocks west in 1800 frames) it redraws every 8
  blocks, 91 times, and the frames around a redraw are no slower than the
  rest (medians 16.3-16.8 against 16.4 ms, 90% 21.8-23.5 against 22.4).
  The walk's slow frames (19.5% took two refreshes, as in O1) come from
  something else.
- 2026-11-29, opt-meshing: the near two cascades cost far more than the far
  one, every frame. GPU time per pass at the still scene, merged: opaque
  7.16 ms, shadow 1 (the middle cascade, 2048², 581,051 faces) 2.11,
  shadow 0 1.57, AO 1.12, sun 0.88, TAA 0.63, bloom 0.54; shadow 2 is 1.40
  ms but only on a redraw frame (one in 60). The GPU frame is 16.2 ms, so
  shadows 0 and 1 are about a quarter of it. The far cascade's faces (1.61
  million) cost less per face than the middle one's (a 1024² map, most
  faces tiny).
- 2026-11-29, opt-meshing: on the walk the wall-clock frame (17.1 ms mean)
  is about 2 ms over the GPU's (15.1), where the still scene's are within
  0.4 ms (16.7 and 16.2): while land arrives, something besides the GPU
  holds frames up (the uploads, the arena, the server's thread?). That is
  where the walk's two-refresh frames are, not in the shadows. The GPU
  means are of the last 120 readings, so the walk's are of its end.
  **Wrong, found in O16:** traced frame by frame, the slow frames are the
  GPU's (the turf seen from 40 blocks up); the 120-reading mean was of the
  walk's end, past the meadow.
- What could come next (the user picks): the middle cascade drawn less
  often or from fewer faces (2.1 ms every frame); the walk's slow frames
  traced on the CPU side; the far redraw spread over frames (2 ms once a
  second, smallest win).
- 2026-11-29, opt-meshing (the user picked tighter casters): the near
  and middle maps drew chunks whose shadows can't land in view. Two
  reasons. Each cascade's box reached 500 blocks past the receivers on the
  side away from the sun as well as toward it (GL's farPlane), and nothing
  farther from the sun than every receiver can shade one. And each chunk
  was tested as the whole 0-257 column, so with a low-ish sun a column
  hundreds of blocks toward the sun counted for its empty air. Now the
  casters are culled by a second box (`Lighting::shadowCasterBoxes`; the
  maps' own matrices, so their depth and bias, are as before) that ends 8
  blocks past the receivers' sphere on the away side, and by each chunk's
  own height range (`ChunkRange::minY/maxY`, from its opaque faces in
  `setChunkFaces`, with a block's margin, merged side faces' height, half
  detail in pairs, and 3 blocks above any other shape).
  `OURCRAFT_SHADOW_CASTERS=0` brings back the old culling. Faces drawn
  (1920x1080, frame 2400-3000, morning sun at day time 0.357): test2's
  still scene, near map 186,194 to 49,953 (-73%), middle 414,088 to
  359,249 (-13%); test2 looking south at the trees, 190,845 to 46,738 and
  418,723 to 370,546; the bug snapshot spot, 203,377 to 62,422 and 456,872
  to 387,917. A lower sun (0.27) had far fewer to start with: 36,958 to
  24,245 and 343,150 to 336,017. An afternoon sun (0.66, looking south):
  111,705 to 38,765 and 401,281 to 363,283. The far map is unchanged (its
  chunks were already limited by its reach). Not timed yet.
- Same change: the look is the same. Old and new frames at three views
  differ by 351-468 pixels (of 1920x780 below the HUD, by more than
  16/255); two runs of the same build differ by 390. So frames don't repeat
  exactly from run to run, and a single identical pair (0.66) was luck.
  Why the margin is 8 and not smaller: the near map's slice ends at GL's
  0.9985 (about 13.3 blocks with the 0.01 near plane), but `lighting.wgsl`
  reads it out to 16, and in the screen's corners those points are up to
  about 5 blocks outside its sphere.
- 2026-11-29, opt-meshing (timed, with the user's OK): tighter casters
  save little time. test2's still scene, old culling then new, one run
  each, 1920x1080 borderless full screen, vsync off, no cap, day time
  0.357, 3000 frames after 1500: shadow 0 1.17 to 0.92 ms for 186,364 to
  49,953 faces; shadow 1 1.92 to 2.02 ms for 414,260 to 359,426 (within
  noise); GPU frame 15.79 to 15.68; frame median 16.27 to 16.14 ms. So a
  shadow pass's cost isn't its faces: 136,000 fewer faces were 0.25 ms
  (under 2 ns a face), and the middle map's 55,000 fewer didn't show. What
  is left is per pixel of the map (every face runs `fs_depth`, the
  prepass's alpha test, which only leaves and plants need) and, in shadow
  0, the grass blades. That points at option B (a depth-only pipeline
  with no fragment shader for plain blocks) or smaller maps, not at fewer
  faces.
- 2026-11-29, opt-meshing (option B, the user's pick after the timing
  above): block faces whose texture has no clear texel go into the shadow
  maps with no fragment stage. The texture build's `mean` pass
  (`blockTextures.wgsl`) also writes, per layer, whether every level-0
  texel has alpha 255; it is read back once at load (a blocking map, a few
  ms) into `solidSlots`, a slot being solid if every layer it uses is (a
  spanned texture's slices too). `setChunkFaces` puts a chunk's solid faces
  first (orientation 0-5 or 82-87, not water or tall grass, a solid slot)
  and keeps the rest in order after them, so the tufts stay last, and
  `ChunkRange::solidFaces` says how many. Each shadow pass draws those with
  `shadowSolidPipelines` (the same vertex stage, no fragment) and the rest
  as before. Why it can't change the look: depth comes from the vertex
  stage alone, and `fs_depth` only discards where the texture's alpha is 0
  (the mips are rounded averages, so a layer with no clear texel has none
  at any level) or for the grass sprites' dissolve and the cards, which
  aren't block faces. `OURCRAFT_SHADOW_SOLID=0` draws every face with the
  alpha test. At load: 411 of 486 layers are fully opaque. Faces drawn with
  no fragment stage, morning sun, 1920x1080: test2 looking south 41,150 of
  46,738 (near), 322,945 of 370,716 (middle), 1,520,806 of 1,628,429 (far);
  the bug snapshot spot 47,087 of 62,422, 313,013 of 387,927. Frames old
  against new differ by 303 and 389 pixels (noise is 390). Not timed yet.
  Not handled: a texture pack change rebuilds `solidSlots`, but chunks
  already uploaded keep the split they were given until they are baked
  again.
- 2026-11-29, opt-meshing (B timed, with the user's OK): the shadow passes
  got much cheaper and the opaque pass dearer by most of it, so the frame
  hardly moved. test2's still scene, alpha test everywhere then the split,
  one run each, 1920x1080 borderless full screen, vsync off, no cap, day
  time 0.357, 3000 frames after 1500: shadow 0 0.92 to 0.14 ms, shadow 1
  2.03 to 1.01, shadow 2 (on its redraw frames) 1.92 to 1.33, but opaque
  7.42 to 8.99; GPU frame 15.66 to 15.49 (the frames that keep the far map
  15.62 to 15.45); frame median 16.10 to 15.90 ms. Everything else the
  same within 0.03 ms. So about 0.2 ms off the frame, inside one run's
  noise. The per-pass timestamps on this GPU (Apple M6, tile-based) don't
  isolate a pass's cost: a pass with no fragment stage seems to leave part
  of its work (or the wait for it) to the next pass that reads its maps.
  Judge a change by the GPU frame and the frame times, not by one pass.
  The same may hold for the tighter casters above (shadow 0 -0.25 ms,
  frame -0.1).
- Same change, for O6: the chunks' height ranges now exist
  (`ChunkRange::minY/maxY`), used only by the shadow casters. The camera's
  culling still uses whole columns.

### O16. The walk's slow frames (traced after O15, 2026-11-29)

**What.** Finding which frames of the O1 walk take two refreshes, and what
they spend the time on: a trace of every frame, and a CPU profile of the
same walk.

**Built for measuring (2026-11-29, `opt-meshing`).**
`OURCRAFT_FRAME_TRACE=<file.csv>` writes one row per frame when the game
closes (`frameTrace.h`): the frame's wall-clock time, where it was drawn
from (the feet's x, y, z and the debug info's yaw and pitch, so a slow row
can be repeated with `OURCRAFT_SPAWN` and `OURCRAFT_LOOK`; added after the
user's first traced play, which had no way to place its slow stretches),
the main loop's parts
(the wait for the next drawable, server messages, lights, the chunk system
and its uploads, rendering, imgui, present), what happened in it (chunks
received and uploaded, faces uploaded, arena grows, chunks and faces
drawn, turf tops drawn, draw calls), whether the far shadow map was
redrawn, and with `OURCRAFT_GPU_TIMING=1` the GPU's time for the frame and
for each pass group, matched to the frame it measured. Off, each hook is a
check of one flag. The CPU profile is Instruments' Time Profiler run on
the build (`xcrun xctrace record --template 'Time Profiler' --env ...
--launch -- build/ourCraft`), nothing in the game.

**Learnings.**

- 2026-11-29, opt-meshing: the walk's slow frames come from the GPU, and
  from where the camera is, not from moving. The O1 walk (test2 copy,
  179,110,-26 to -421,110,-26 in 1800 frames, looking west 10° down,
  1920x1080 borderless full screen, vsync off, no cap, merging on) holds
  the player at y=110, about 40 blocks over the meadow at its start
  (ground near y=70). 20% of its frames take over 20 ms. In those, the
  wait for the drawable grows (10.2 to 16.7 ms), the GPU's opaque pass
  grows (8.8 to 15.4 ms), and the CPU parts of the frame hardly move. They
  are bunched: 292 of the first 450 walk frames (x 179 to 29, over the
  meadow) and 21 of the other 1350.
- Same run: it is the grass, and mostly the turf. With grass off
  (`OURCRAFT_GRASS=0`) the meadow stretch has no slow frames (opaque 1.6
  ms, frame 8.3). The turf alone (`OURCRAFT_GRASS_DENSITY=0`) goes from 5.3
  ms of opaque on the ground to 16.5 hovering at y=110; the blades alone
  (`OURCRAFT_GRASS_TURF=0`) go from 5.7 to 3.1. From 40 blocks up, almost
  all the ground in view is past the blades' reach (turf from about 30
  blocks out), so the turf's layers (four in every chunk, as `turfFarFrom`
  is 0) cover about two thirds of the screen, each running `fs_turf`'s
  strand walk; and less of the view is close enough for blades.
- Same run, the check: hovering still at 179,110,-26 (the walk with both
  ends the same) costs as much as walking. Opaque 20.9 ms, GPU frame 27.3,
  frame 28.1, against 9.4, 15.8 and 16.8 standing on the ground at the same
  x and z, and 19.0, 25.3 and 25.7 walking from there. What first looked
  like "the turf costs three times as much while moving" was the ground
  against the air: before the walk starts, gravity drops the player to the
  ground; once it starts, it holds them at y=110.
- Same run, the CPU profile: the main thread is on the CPU 5.0 ms a frame
  (5.4 over the meadow, 4.8 after; the difference is more server messages
  and light work while land arrives), out of a 15 to 22 ms frame; the rest
  of the frame it waits on the GPU. Per frame: encoding the passes 2.0 ms
  (`wgpuWorld::render`) and 1.3 (`renderTransparent`), of which about 1.1
  is the full-screen passes (each one a new Metal render encoder, 0.5 ms
  between them); the chunk system 1.2; server messages 0.5; sunlight for
  new chunks 0.4; GPU timing's query resets 0.3 (only with
  `OURCRAFT_GPU_TIMING`). The server thread is on the CPU 21 of 30 seconds,
  6.5 of them generating chunks, and the two bake workers about 2.4 s each:
  neither holds the frame up. Taking the profile didn't change the frame
  times (15.3 and 22.7 ms against 15.3 and 22.4 without it).
- 2026-11-29, opt-meshing (the user's own play in test2Tmp, traced,
  1920x1080 borderless, vsync off, no cap): on foot it is the same story.
  1,766 of 3,720 frames took over 20 ms; in them the GPU frame is 24.3 ms
  against 13.7, the opaque pass 14.9 against 7.6, and the CPU parts no
  more. Frames drawing under 70,000 turf tops were almost never slow (GPU
  frame about 12 ms), over 90,000 mostly were (about 23 ms). The
  transparent pass also grew in stretches (0.7 to 3.8 ms on average in the
  slow frames, up to 5 ms) for no more transparent faces, so something
  transparent covering more of the screen, likely the river: a second cost
  to look at. That trace had no camera, so its slow stretches can't be
  placed; the trace now has one.
- 2026-11-29, opt-meshing (the user's play again, with the camera in the
  trace, same settings): the slow frames are on the hill east of the
  spawn, two costs. Walking around the spawn meadow (y 70-77) frames were
  12-14 ms. Climbing east from about x 200 (y 84 to 110) nearly every
  frame was over 20 ms. (1) The sea seen from the hilltop at 217,83,-63
  looking down 18° (yaw 331): the transparent pass 7.5-8 ms over 300
  frames, 12.5 at worst (GPU frame 27.8), the opaque pass 9-12. Water
  covering a third of the screen costs about as much as the turf. (2) The
  hillside's turf seen from above at 297,108,-8 and 352,105,37: opaque
  17-21.5 ms (24.1 at worst, GPU frame 35.4 looking down 41° at yaw 24),
  turf tops about 110,000. Looking straight down (pitch -58) at the same
  spot the GPU frame was 12.6-14 ms with 40,000 turf tops: the cost is the
  turf across the slope, not the turf at your feet. Screenshots of both
  spots (on a copy of test2Tmp) show the sea filling the middle of the
  screen, and grass from the hilltop to the sea.
- 2026-11-29, opt-meshing (built, the user's pick: fewer turf layers seen
  steeply, cautious line): where the view meets a block's grass from more
  than 35° above (`grass.wgsl`'s `turfSteepSlope`, measured from the eye
  to the top of the tallest layer), `vs_turf` leaves out layers 5 and 1 and
  layers 7 and 3 each walk four layers down (`shell.z` -3). Decided per
  block in the shader: a first try per chunk on the CPU (the chunk's
  highest grass, its farthest corner) caught almost nothing on a slope
  (1,379 of 74,000 tops at the hill spot, 12,666 even at 20°).
  `OURCRAFT_TURF_STEEP=0` kept four layers. **Reverted the same day, the
  user's call after the timing below:** under 2% wasn't worth the branch.
  Timed, standing still, test2Tmp
  copies, 1920x1080 borderless, vsync off, no cap, 1800 frames after 900:
  hovering at 179,110,-26 the GPU frame 27.18 to 26.95 ms (opaque 20.73 to
  20.47); the hill at 352,105,37 looking 41° down 34.81 to 34.25 (opaque
  24.24 to 23.70). Under 2%. Screenshots: the meadow at noise level (648
  pixels changed), the two overlooks about 34,000-46,000 pixels changed,
  the same at full size to the eye.
- Same work, why it saved so little: layers are the turf's cost, but not
  the steep ones. With every far block on two layers (a test edit) the
  hover's opaque pass is 15.46 ms, on one layer 10.55, against 20.73 on
  four: about 2.5 ms a layer. Seen from steeply above, the top layer covers
  nearly every pixel and the depth test throws the layers under it away
  before they are shaded; the layers that cost are on turf seen low, where
  the view goes through one layer's gaps to the next. So the expensive
  turf is the shallow-angle turf an overlook puts across the screen. Every
  far block on two layers saves 5.3 ms hovering but only 0.45 ms on the
  spawn meadow (GPU frame 15.13 to 14.69), and changes the look of all the
  turf (167,000-331,000 pixels at the overlooks, 40,000 on the meadow);
  not built, for the user to judge.
- This corrects O15's third learning: the wall clock over the GPU's mean
  there was the GPU's 120-reading mean being of the walk's end, past the
  meadow, not something besides the GPU.
- What could come next (the user picks; nothing changed yet): (1) the
  turf's cost from above: fewer layers where the view is steep (from above
  the layers stand nearly on each other and the strand walk is short), or
  drawn by its share of the screen; (2) a walk that keeps to the ground
  (the O1 walk at y=110 measures an overlook, which a player on a hill or
  flying does see, but more often than a walker would), keeping the y=110
  walk as the turf's worst case; (3) on the CPU side, fewer full-screen
  passes (merged into one encoder where they share targets), about 1 ms a
  frame, which only matters once the GPU isn't the limit.
- 2026-11-30, optimization: the trace now has the frame's marks on the
  steady clock (`frame start`, `acquired`, `submitted`, `presented`, in ns)
  and the GPU's first and last timestamp (`gpu first tick`, `gpu last
  tick`, OURCRAFT_GPU_TIMING). On Metal the GPU's ticks are nanoseconds on
  the same clock (the least gap from submit to the GPU starting read
  -0.18 ms), so the CPU's frame and the GPU's lie on one timeline. At the
  19:15 snapshot spot (test2, 117,67,118 looking at the sea, 1920x1080,
  vsync, 60 Hz) a good frame waits about 12 ms for the drawable, works
  about 4.5 ms on the CPU, submits, and the GPU (about 14.5 ms) starts
  0.3 ms later and ends about 3.8 ms after the next refresh.
- Same trace: **macOS's own full screen (the window's green button) loses
  frames the game's full screen doesn't.** The same play at the same spot
  took two refreshes in 40.6% of frames in the green button's full screen
  and 0.1% in the game's borderless one, with the same CPU and GPU times.
  Only the drawable's return differs: there it came back every other
  refresh (the log's `macOS: ... Dock shown` marks that state). This is
  F1's finding again, for the green button. The game now opens in its own
  full screen (the saved Full screen setting, on by default; F11 flips it).
- Same session, not a speed matter but found with the trace: the "jitter on
  the horizon while turning" the user reported wasn't frame pacing (it
  looked the same at 0.1% and 40.6%). It was the reflections: SSR marched
  last frame's positions and took last frame's colour at this frame's
  screen position, so every hit was off by that frame's turn. They are now
  looked up by last frame's camera (`ssrLast` in chunkFaces.wgsl,
  Uniforms::lastFrameView; OURCRAFT_SSR_REPROJECT=0 for the old way). In a
  1° a frame scripted turn, the far reflection sat 21 px from the land it
  mirrors before and 7 px after; the cost is a matrix per ray step.
- 2026-11-30, optimization (built, the user's pick: 4 / 2 / 1 layers by
  distance, "Far turf: FULL|LIGHT" in the menu, `grassTurfThin`, LIGHT by
  default; `OURCRAFT_TURF_THIN=0` for FULL): a chunk wholly past 48 blocks
  draws layers 7 and 3 (each walking four down), past 96 layer 7 alone
  (walking to the ground), and both a bottom layer that only fills in the
  turf's colour. Timed hovering at 179,110,-26 looking 90,-10 (test2Tmp
  copy, 1920x1080 borderless, vsync off, no cap, about 2,400 frames after
  300, the wall-clock world frame): FULL 26.2 ms, LIGHT 21.1. Screenshots:
  the overlook's turf matches FULL to the eye, the meadow at 40,71,40 is
  unchanged (it is all near turf).
- Same work, what went wrong on the way: the first LIGHT (18.2 ms) was
  darker and streaked along the block rows. A debug view painting each
  pixel by the layer that drew it showed the dark dashes weren't turf: they
  were the ground and dirt at the near edge of each terrain step, where the
  view passes under the block's lowest drawn layer and reaches the ground.
  That strip is as wide as the lowest layer is high: 1/7 of the turf on
  four layers, 3/7 or all of it when thinned. Longer walks, more walk steps
  (1.5 ms for little), a fill at the walk's end (a block grid) and moving
  the lighting to where the strand was met only helped a little. A bottom
  layer at 1/7 that only fills fixed the look, but drawn as one more layer
  it cost 5 ms (24.4): as much as a walking layer, so a layer's cost is
  mostly the prepass's `discard` (every fragment shaded), not the walk.
  Drawn on its own after the turf (`fs_turfFill`, depth Less, not in the
  prepass, never discarding) it costs about 1.8 ms (21.1 against 19.3
  for the streaky version).
- 2026-12-01, optimization (measured, nothing changed): the opaque pass
  split by turning its parts off (OURCRAFT_GRASS=0 turns off the plants
  and the turf with them; OURCRAFT_GRASS_TURF=0 the turf alone). GPU, ms,
  1920x1080 borderless, vsync off, no cap, clear weather, 1,220 frames
  after 300. Sea spot (217,83,-63 looking 331.3,-18.1): opaque 7.89 =
  chunk faces 2.92 + plants (blades, bush, flowers) 2.61 + turf 2.36;
  frame 21.34, 16.25 with neither. High spot (217,140,-63 looking
  331.3,-35): opaque 14.71 = chunk faces 3.77 + plants 0.80 + turf 10.14;
  frame 29.07, 18.13 with neither. The plants' shadows are small (shadow 2
  0.41 to 0.28 at the sea). So the block faces are a quarter to a fifth of
  the opaque pass, and the turf seen from above is the biggest single cost
  in the frame, even with the Far turf LIGHT tiers (from 77 blocks up,
  every turf top is past 48 blocks: 2 layers or 1 and the fill).
- 2026-12-01, optimization (built, uncommitted): what the turf's 10 ms
  from high up are, each piece taken out on its own (look-changing
  variants, measured only; same setup and spot, opaque ms against 14.70):
  no prepass strand test (every layer kept) 9.78, so the prepass's test
  is about 4.9; no flowers 11.37 (3.3); a one-cell walk 11.82 (2.9); the
  lighting replaced by the bare colour 13.23 (1.5); no fill 14.35
  (0.35). The prepass ran all of `turfStrand` (the walk, the flower
  search and the colour) to answer one yes or no. `fs_turfDepth` now
  calls `turfKept`: the walk without the colour, and the flowers only
  where a head could cover half the pixel (it can't once the pixel's
  half-extents are both at least 1/8 and multiply to more than 1/16,
  which from high up is every pixel). High: opaque 14.70 to 12.75, frame
  29.07 to 27.09. Sea: opaque 7.89 to 7.52, frame 21.34 to 21.08.
  Screenshot diffs can't show it is exact (two runs of the same build
  differ in about 30% of pixels), so it was checked in the shader: a
  debug build kept a layer in the prepass if either test kept it and
  painted the lit pass bright where they disagreed. 0 pixels at the
  high, sea and meadow spots; with the check inverted, every turf pixel
  lit up (blown to white by the tone map, not magenta: look for white).
  What is left of the prepass is the walk (up to 6 cells) and its
  discard; the lit pass still walks and searches for flowers again.
- 2026-12-01, optimization (built, uncommitted): the far turf's walk
  capped (setting Far turf walk: 6|3|2, `OURCRAFT_TURF_FAR_STEPS`), only
  in chunks on two layers or one (past 48 blocks), both passes. Same
  setup, 2,400 frames after 300, one run each, in the order 6, 3, 2. High
  spot opaque 13.81, 13.17, 12.54 (frame 28.52, 27.70, 27.11); sea 8.62,
  8.54, 8.53 (no real change: little turf there is past 48 blocks). These
  6-step numbers are about 1 ms above the same build's earlier runs (12.75
  high, 7.52 sea): readings from different sittings don't compare. Less
  than the one-step walk's 2.9, probably because the steps are
  `ceil(run * 16 / size)` and from high up the run is short and the
  strands big, so many far pixels already took only 2 or 3 (not
  measured). No change
  I could see at the high spot or across the meadow
  (docs/lookCandidates/turfWalk_*.png), and the user, playing both, saw
  none either: 2 is the default.

### O17. What the water costs (the sea from the hill, 2026-11-29)

**What.** Finding why the transparent pass reaches 7.5 to 12.5 ms in play
at the sea (the user's traced play, O16), and what in the water costs.

**Built for measuring (2026-11-29, `optimization`).** `OURCRAFT_SSR=0|1`
sets the reflections (the menu's Screen Space Reflections) and
`OURCRAFT_WATER_PEEL=0|1` the water's peel (the menu's water type: off is
the plain water) for one run, not saved (`renderer.cpp`). The GPU timer
groups now give the water's depth pass and peel pass their own columns
("water depth", "water peel") instead of counting them in "transparent"
(`wgpuWorld.cpp`'s timerGroup).

**Learnings.**

- 2026-11-29, optimization: the water's cost is its reflections. At the sea
  spot (test2 copy, 217,83,-63 looking 331.3,-18.1; 1920x1080 borderless
  full screen, vsync off, no cap, frames 900 to 2700): GPU frame 26.8 ms,
  transparent 10.9. With SSR off: 18.5 and 3.0, so the reflections are
  8.3 ms of the frame. With the peel off: 25.8 (the peel's two passes and
  copies are about 1 ms). Both off: 18.5. The opaque pass (9.4) doesn't
  move with either. A second baseline run gave 26.5, so read about 0.3 ms
  as noise.
- Same spot, what in the SSR: `ssr()` in `chunkFaces.wgsl` marches the
  reflected ray up to 50 steps (`ssrMaxSteps`), each a read of last frame's
  positions (RGBA16Float, full size), then halves back 20 times
  (`ssrBinarySearchSteps`) when it passes behind something, then reads
  last frame's colour: up to 72 reads for each water pixel, at full size.
  A heatmap of the steps (a test edit) shows the middle of the sea marching
  all 50 without a hit (the ray stays over the water further off as it
  closes on the horizon) and the far band running the search after a few.
  Test edits, each timed: 25 march steps saves 1.5 ms, 8 search steps
  2.4 ms, stopping when the ray leaves the screen (the test lets it run
  from -1 to 2) 1.3 ms. Each changes the look: 100,000 to 160,000 pixels
  differ by more than 16/255, against 49,000 between two runs of the
  unchanged game (the water and the time of day move).
- Didn't work: stopping the march where it meets the sky. The positions
  are cleared to 0 where nothing was drawn, and a ray there starts the
  search, which can only walk back and find nothing; stopping there
  instead saved nothing measurable (26.4 against 26.5) and still changed
  the look. So the sky isn't where the reads go.
- What could come next (the user picks; nothing changed yet): (1) the
  water's reflections worked out at half size in a pass of their own and
  stretched back (about a quarter of the reads; softer reflections);
  (2) fewer steps (8 search steps, 2.4 ms, or both trims together), which
  changes what the water mirrors; (3) leave it: the SSR setting already
  turns them off, 8.3 ms at this spot. The user picked (1), for every
  surface with SSR at first.
- 2026-11-29, optimization: the opaque surfaces' reflections cost next to
  nothing, so they stay as they were. Puddles, wet ground and smooth blocks
  throw their rays in the opaque G-buffer pass (`reflectSurface`,
  `reflectPuddle`): with rain and full wetness (`OURCRAFT_WEATHER=rain
  OURCRAFT_WETNESS=1`) the opaque pass is 5.22 ms with SSR against 5.15
  without at the sea spot, 4.99 against 4.91 on the test2 meadow
  (40,71,40); dry, the same to the hundredth. Half size for them would need
  a deferred pass after the opaque one for under 0.1 ms. Agreed with the
  user: water, glass and ice only. (Rain's fog also hides most of the sea:
  its reflections are 0.6 ms in rain.)
- Built (`optimization`): the reflection pass ("world reflection pass",
  `fs_reflect`) draws the final pass's transparent records again into
  half-size targets with a half-size depth of their own: at each texel the
  nearest face that mirrors (water always; glass and ice where
  `surfaceMirrors`, the old `reflectSurface` test) throws the same ray
  `waterColour` or `reflectSurface` would, and keeps what it landed on, how
  much (water's edge fade; 1 for glass) and the face's view depth. Faces
  that throw no ray (leaves' see-through faces, rough glass) discard, so
  the water behind them still gets texels. A face hidden by the scene at
  all four pixels under its texel discards before anything else. The final
  pass's water and glass then read it back (`halfReflection`): the four
  texels around the pixel, bilinear, kept only where the texel's face is
  this one (view depth within 3% + 0.25), else any face's there, else
  nothing (the sky that way, as a ray that finds nothing). The peel pass's
  faces (seen through the nearest water) still throw their own.
  `lightParams.w` is 2 for it. Setting: Settings → Screen Space
  Reflections → "Half size" (`halfSizeReflections`, on by default; off is
  each pixel's own ray, as before); `OURCRAFT_SSR_HALF=0|1` for one run.
- Same work, measured at the sea spot (1920x1080 borderless, vsync off, no
  cap, frames 900 to 2700, `OURCRAFT_DAY_TIME=0.44`): GPU frame 26.48 ms
  with each pixel's own ray, 23.48 at half size: 3.0 ms, not the 6 a
  quarter of the rays promised. The reflection pass is 3.81 ms and the
  transparent pass 3.72 (2.99 with no reflections at all, so the read-back
  costs 0.73). With the pass's rays taken out (a test edit) it is 0.82 ms
  (drawing the faces again and `shade()` at half size), so its rays are
  about 3.0 ms against about 7.7 at full size: a quarter of the rays for 40%
  of the time. The likely reason is that a ray's march runs 1 to 70 reads
  and a GPU thread group waits for its longest ray: at half size a group
  covers four times the screen, so more of its rays are long ones.
- What didn't help much: marching a half-size copy of last frame's view
  depth (`fs_averageDepth` into an R16Float, each texel the 2x2 under it,
  what the old read's linear filter does between texels) instead of the
  full-size positions (RGBA16Float, 8 bytes a texel). Built because a
  quarter of the rays first cost 4.26 ms, as if the cache were the limit;
  it saved 0.45 ms (23.90 to 23.48). Kept: it is cheaper and the look is
  the same to the eye.
- The look: with the clock held and the far land loaded (frame 2600), only
  water pixels differ from full size (72,000 by more than 16/255, against
  10,000 to 49,000 between two runs of one build), the reflections a little
  softer and their sparkle a little coarser. Hold the clock for any
  screenshot comparison between builds of different speed: the world's
  time runs in seconds, so a faster build reaches a frame earlier in the
  day (16:36 against 16:40 at frame 1500), and before frame ~2600 fewer far
  chunks are drawn, which shows as the far hills' outline changing.
- 2026-12-01, optimization (tried, reverted): stopping a rising ray once
  it is above the highest block of the visible chunks (ChunkRange::maxY,
  this frame's and last's, plus 3) saved nothing. GPU frame at the sea spot
  23.23 to 23.19 ms (reflections 4.05 to 4.02), and hovering at
  217,140,-63 looking 331.3,-35 29.65 to 29.66 (1920x1080 borderless,
  vsync off, no cap, 2,400 frames after 300, OURCRAFT_GPU_TIMING). A debug
  view of each ray (hit, steps, cut) shows why: the open sea's long rays
  do hit, on the far shore and the hills at the horizon, after many steps.
  They don't climb past the hills before then, so a height cut never fires
  where the cost is. The cost is the march's length to a real hit, which
  only a march that skips open space (a depth pyramid) or fewer rays can
  cut.
- 2026-12-01, optimization (built, uncommitted, "Rays: HI-Z|STEPS" under
  Screen Space Reflections, OURCRAFT_SSR_HIZ=0|1): the half-size pass's rays
  march a depth pyramid (Hi-Z, hiz.wgsl, ssrHizMarch). Mixed result, GPU at
  1920x1080 borderless, vsync off, no cap, 2,400 frames after 300:
  reflections at the sea spot 3.93 to 3.05 ms (frame 23.15 to 22.19), but
  at the high spot (217,140,-63 looking 331.3,-35) 2.68 to 3.42 ms (frame
  29.59 to 30.24). The fs_reflect pass with no march at all is 1.03 ms, so
  the march is about 3 ms of the sea's 4.
  - The pyramid must not hold the water itself. First built from last
    frame's positions (which have the water surface), a ray skimming off
    open water never cleared a cell: the water just below it in the same
    cell is nearer. Built instead from this frame's depth after the peel
    (opaque plus what is beyond the nearest water, which is drawn later),
    with the hit's colour taken from last frame where the hit point was.
  - Fewer reads did not mean faster. Steps take 12-23 march reads plus 20
    halvings on the open sea; Hi-Z took 24-39 at half size, 12-23 at a
    quarter, and was still slower until capped. Each Hi-Z read depends on
    the last, and each 32 pixels wait for their slowest ray: the few that
    take 40-64 (along the far hills' outline, behind the cliff's overhang)
    set the cost. Capping at 32 reads (a miss after that: the sky shows) is
    what made it win at the sea: 4.42 to 3.20 ms in a short run.
  - Looking steeply down, Steps is cheap (its step grows with |N.V|, up to
    150 blocks, and stops at the first sky pixel) and Hi-Z walks the rays
    to the top of the screen: that is the high spot's loss.
  - Tried, reverted: Hi-Z for shallow rays only, Steps for steep ones, by
    |N.V| (both depth inputs built). Reflections, sea / high spot, clear
    weather: Steps 3.92 / 2.68, Hi-Z alone 3.05 / 3.42; the mix at 0.35 by
    the waves' normal 3.53 / 2.93, by the face's flat normal 3.48 / 2.88,
    at 0.2 flat 3.62 / 2.83. It never beat the better of its two parts at
    either spot: where both marches run in the same 32 pixels they pay for
    both, and |N.V| doesn't predict which march is cheaper (the sea spot's
    near, steeper water was cheaper with Hi-Z too).
  - Look: the open sea nearly the same (a few darker far-hill reflections
    with Hi-Z, whose rays go on over the sky). The pool under the sea
    spot's cliff goes dark (its rays run out under the overhang) where
    Steps showed it bright.
  - Weather is random per run in test2: OURCRAFT_WEATHER=clear for look
    comparisons.

---

## Track B: `opt-culling`

### O6. Tighter boxes for the chunks

**What.** Culling against boxes that fit what is in a chunk, not the whole
column.

**In ourCraft today.** The frustum test in `renderer.cpp` uses a box from
y = 0 to y = 257 for every chunk column. A column that is only visible
because its empty sky is in view is drawn, all 256 blocks of it. Nothing is
culled below the ground either.

**The plan.** Keep, per chunk, the lowest and highest y that has a face
(from the bake), and test against that. Then split each column's draw into
vertical sections (16 tall, say) with their own box and their own range in
the face arena, so looking down a cliff doesn't draw the cave system under
it. The second part changes the arena layout, so agree on it with track A.

**Done when.** O0's "drawn" count drops when looking at the sky or down, the
frame is the same.

**Learnings.**

- 2026-11-29, opt-meshing (from O15): each chunk's lowest and highest y
  are kept in `ChunkRange::minY/maxY` (`setChunkFaces` in `wgpuWorld.cpp`,
  from the opaque faces, merged and half-detail ones included), and the
  shadow casters are culled by them. The camera's culling (`renderer.cpp`)
  doesn't use them yet: that, and the sections, are still this item's.

### O7. Frustum culling on the GPU

**What.** Testing every chunk (or section) against the view in a compute
shader, which writes the draw arguments, so the CPU never loops over chunks.
The source says GPU culling nearly doubled its speed, but that is against no
culling at all.

**In ourCraft today.** Culling is on the CPU, one test per loaded column
(`CheckFrustumVsAABB`), then the CPU builds one indirect record per chunk and
draws them with `multiDrawIndirect`. The CPU loop is cheap at today's
counts; this item matters once O6's sections make the count ×16 and once O8
needs the boxes on the GPU anyway.

**The plan.** A storage buffer of boxes and their draw records. A compute
pass sets `instanceCount` to 0 for each culled record. Later, with
`WGPUNativeFeature_MultiDrawIndirectCount` (in the vendored `wgpu.h`), pack
the visible records together and draw only those. The shadow cascades get
their own pass with their own box (as `lighting.shadowCascades` does today).

**Done when.** The same chunks are drawn as the CPU path (compared by
reading the buffer back in a test run), with a setting to go back to the CPU
path.

**Learnings.** _None yet._

### O8. Hi-Z occlusion culling

**What.** Not drawing chunks that are hidden behind nearer ground or walls.
Frustum culling only knows what is in front of the camera; Hi-Z also knows
what is behind a hill.

**How.** The depth buffer holds, per pixel, how far the nearest surface is.
Make a mip pyramid of it where each level keeps the *farthest* depth of the
four pixels under it. To test a box: project it to the screen, pick the mip
level where the box covers about 2×2 texels, read them, and if the box's
nearest point is farther than all of them, it is hidden. The usual order is
two passes: draw what was visible last frame, build the pyramid from that
depth, test everything else against it, draw what passed. That keeps chunks
from popping in for a frame when you turn.

**In ourCraft today.** None. The source's demo is walking behind a house;
for ourCraft the big case is caves and the land behind hills and mountains.
The G-buffer and depth are already in compute-friendly textures (HBAO reads
depth).

**The plan.** After O7 (it uses the same boxes and records). Main camera
only; shadows keep frustum culling. A setting to switch it off, and a freeze
key (as the source shows) that stops updating the culling so you can walk
around and see what was dropped.

**Done when.** Standing in a valley or behind a hill, O0's drawn count
drops a lot; turning quickly shows no missing chunks in screenshots taken
during a scripted turn (`OURCRAFT_LOOK_TURN`).

**Learnings.** _None yet._

---

## Track C: `opt-worldgen`

### O9. Generation off the server's thread, in parallel

**What.** Generating many chunks at once on worker threads.

**In ourCraft today.** `ServerChunkStorer::getOrCreateChunk`
(`serverChunkStorer.cpp`) loads or generates one chunk at a time, in the
server's thread, then stamps structures. `generateChunk` keeps its noise in
`static` arrays (`cavesNoise` and others), so two calls at once would write
over each other. FastNoiseSIMD objects are shared in `WorldGenerator`.

**The plan.**
1. Make `generateChunk` safe to call from several threads: its buffers per
   thread (`thread_local` or a scratch struct per worker), and check that the
   noise objects are only read.
2. A small pool: the server queues chunk requests, workers generate, the
   server thread takes finished chunks, does structures (O10) and sends them.
3. Same output: chunks generated with 1 thread and with 8 compare
   byte-for-byte.

**Done when.** The byte test passes, and O0's "chunks generated per
second" goes up on a scripted fast walk (`OURCRAFT_WALK`) in a fresh world.

**Learnings.**

- 2026-11-29, opt-meshing (measured in O0): a new chunk takes about 8 ms to
  generate (7.9 to 8.5 ms on two walks), so one thread makes at most about
  120 a second. Loading a saved one takes about 0.45 ms.

### O10. Structures decided from the height map, before the chunks

**What.** Working out where every tree and building goes from the column
data alone, and handing each chunk the pieces of structures that fall in it,
so no chunk has to wait for or write into another.

**How (the source).** A pre-pass makes the height map, biomes and structure
spots for a column. Since the height map says exactly where the ground is,
each structure's position is known before any chunk is generated. Each
structure is cut into per-chunk pieces and the pieces go into a thread-safe
map keyed by chunk; a chunk applies its pieces when it generates.

**In ourCraft today.** Half of this is there. `generateChunk` returns
`StructureToGenerate` requests; `generateStructure` stamps them into the
chunks already loaded and stores the rest as **ghost blocks**, which
`placeGhostBlocksForChunk` applies when the missing chunk comes. That is the
source's "pieces in a map". What differs: the request is made while the
chunk is generated (from its blocks), not from a height map beforehand, and
stamping happens after, in the server thread.

**The plan.** Keep ghost blocks as the map. Make it thread-safe for O9.
Decide structure spots in the per-column part of `generateChunk` (it already
has `interpolateValues` and the height level per column) so stamping needs
only the structure's own data. Trees must land on the same blocks as today,
or the user agrees to a change (existing worlds keep what is saved; new
chunks beside them would differ).

**Done when.** O9's byte test still passes with structures on.

**Learnings.** _None yet._

### O11. Caves from interpolated noise

**What.** Making the 3D cave noise at a coarse grid and filling in between
by trilinear interpolation, which is far cheaper than noise at every block.

**How.** Sample the noise every 4 blocks (a 5 × 65 × 5 grid for a chunk,
with the edges shared) instead of 16 × 256 × 16. Each block's value is the
weighted mix of the 8 grid points around it. About 40 times fewer noise
samples. Caves get smoother at the small scale.

**In ourCraft today.** `cavesNoise` is filled at every block
(`FillNoiseSet` over `CHUNK_SIZE × CHUNK_HEIGHT × CHUNK_SIZE`), then shaped
(power, spline) per block.

**The plan.** Behind a world generator setting so the look can be compared
with the world gen map tool and cave screenshots in a fresh world.
**Ask the user first:** it changes caves in every chunk not yet generated, so
an existing world would get a seam where old chunks meet new ones. Either it
applies to new worlds only (a generator version saved with the world), or
the user accepts the seams.

**Done when.** Side-by-side cave shots the user accepts, and the noise time
per chunk is down (a timing, so with an OK).

**Learnings.** _None yet._

### O12. Binary masks

**What.** One bit per block for "solid", "water" and so on, kept per chunk,
so questions like "is the player in water" or "what does the player bump
into" are a few bit operations.

**In ourCraft today.** Collision (`physics.cpp`) and the underwater check
(`gamePlayLogic.cpp`) read blocks one at a time through the chunk system. Meshing doesn't use
masks either (O3 will).

**The plan.** A solid mask and a water mask per chunk (16 × 16 × 256 bits:
8 KB each), built at generation or load, kept up to date on every block
change (both server and client copies). First user: O3's meshing. Then
collision and the underwater check, if O0 or a profile shows they cost
anything. The source also ray-traces shadows through its mask; ourCraft uses
shadow maps, so that part doesn't apply.

**Done when.** A test that changes random blocks checks the mask against the
blocks after every change.

**Learnings.** _None yet._

### O13. Binary cellular automata caves (experiment)

**What.** The source's own idea, unfinished there: grow caves with
Game-of-Life-like rules run on bit masks, about 10 times faster than its
simplex noise.

**How.** Start from a random bit mask, then a few steps of a rule like "a
block becomes air if 5 or more of its neighbours are air", done for 64
blocks at once with shifts and adds of bits. The result is blobby caves with
no noise calls.

**In ourCraft today.** None.

**The plan.** A trial only, outside the game first: a small program (as the
terrain outline's test programs) that makes a chunk's caves this way and
writes slices as PNGs, for the user to judge the look. Only if the user
likes it does it go into the generator, behind the same new-worlds-only rule
as O11.

**Done when.** The user has seen the slices and decided.

**Learnings.** _None yet._

---

## Track D: in `lod-water` (track 9)

### O14. More LOD levels, out to the far land

**What.** Each LOD level twice the size of the last, with blocks twice as
big, so the far land is drawn with few faces. The source loads its whole
world this way at once.

**In ourCraft today.** Two levels: full and half detail (`chunkLod1`, blocks
2× in every direction), switched per chunk with a one-chunk band of give
(`determineLodLevel`). Past the view distance there is nothing. Track 9
already holds "Distant LOD terrain: a coarse mesh per region past the view
distance".

**The plan.** This is track 9's item; the source adds two ideas to it:
1. Levels at 4×, 8×, 16× (each covering twice the distance of the last),
   meshed with O2/O3 so a far mountain is a handful of quads.
2. Where the coarse data comes from. Either the server sends downsampled
   chunks, or the client makes the far land itself from the seed with the
   generator's height map part only (no caves, no structures). **Ask the
   user** which: the first is exact but costs bandwidth and server time; the
   second is cheap but won't show what players built far away.

Not taking from the source: loading the whole world at once. ourCraft's
world has no edge.

**Done when.** Track 9's own "Done when", plus seams between levels hidden
(skirts or a ring of overlap) in screenshots on a walk.

**Learnings.** _None yet._

---

## Not taking, for now

- **64×64×64 cubic chunks.** The source stacks chunks vertically so the world
  can be taller and columns share a height pre-pass. ourCraft's 16×16×256
  columns are in the save format, the network packets, the light system and
  everything that indexes blocks. O6's vertical sections get most of the
  drawing gain without changing the chunk. Revisit if the world needs to be
  taller than 256.
- **Ray-traced shadows through the solid mask.** ourCraft has cascaded
  shadow maps; see O12.

---

## Learnings so far

One line per learning that matters beyond its own item, newest first, with
the item it came from.

- **A prepass that only needs yes or no shouldn't work out the colour.**
  The turf's prepass ran the lit pass's whole strand search; asking only
  "is anything here" (and skipping flower heads too small to keep a
  pixel) saved 2 ms of 10 from high up, with the same pixels. Check such
  changes in the shader (paint where the old and new answers differ),
  not by diffing screenshots. (O16)
- **The block faces are a fifth to a quarter of the opaque pass; the grass
  is the rest.** Chunk faces 2.9 to 3.8 ms, plants 0.8 to 2.6, the turf
  2.4 at the sea and 10.1 from high up (1920x1080). Meshing and culling
  items (O3 to O8) can only work on the first. (O16)
- **A turf layer's cost is mostly its prepass `discard`, not its walk.** A
  layer that walks nothing cost as much as one that does (5 ms at the
  overlook) until drawn apart with no discard (1.8 ms). Thinning the far
  turf to 2 and 1 layers takes the overlook from 26.2 to 21.1 ms
  (1920x1080). Lowest layers matter at terrain steps: the ground shows as
  high as the lowest layer stands. (O16)
- **The water's cost is its reflections.** SSR is 8.3 ms of a 26.8 ms GPU
  frame at the sea from the hill (1920x1080): up to 72 reads of last
  frame's buffers for each water pixel. The peel is about 1 ms. Fewer steps
  saves 1.5 to 2.4 ms but changes what the water mirrors. Worked out at
  half size (water, glass, ice; on by default) it is 3.0 ms cheaper, not
  the 6 a quarter of the rays suggests: a thread group waits for its
  longest ray, and at half size a group spans more of them. (O17)
- **The turf's layers cost where they are seen low, not from above.** Each
  layer is about 2.5 ms when an overlook fills the screen with turf, but
  seen steeply the depth test already drops the hidden layers; cutting
  those saved under 2%. Only fewer layers everywhere far (5 ms at an
  overlook, 0.45 on the meadow) helps, at a cost to the look. The steep
  cut was reverted. (O16)
- **The O1 walk's slow frames are the turf seen from above.** The walk holds
  the camera 40 blocks over the meadow, where the turf covers most of the
  screen: opaque 21 ms hovering against 9 on the ground, the CPU's part of
  the frame about 5 ms either way. Check where the camera is before
  blaming motion, and read per-frame GPU times, not a mean of the last
  readings. (O16; corrects O15's walk line)

- **On this Mac a pass's GPU timestamp doesn't isolate its cost.** Shadow
  maps drawn with no fragment stage fell from 3.0 to 1.2 ms, the opaque
  pass grew by 1.6, and the frame moved 0.2 ms. Judge by the GPU frame and
  the frame times. (O15)
- **The near shadow map drew four times the casters it needed:** culling
  them by each chunk's real height, and not past the receivers on the side
  away from the sun, cut its faces by about 70% at a morning sun (the
  middle map's by about 13%), with the same look, but saved only 0.25 ms:
  the shadow passes cost per pixel, not per face. (O15, for O6)
- **A merged face can't share its depth with a decal drawn on it.** Grass
  edge decals flickered over merged path tops; tops that may get one now
  stay unmerged. Keep this in mind for O3 and any face drawn on another.
  (O2)
- **Shadows 0 and 1 cost about a quarter of the GPU frame every frame;**
  the far map's redraw adds 2 ms once a second and isn't behind the slow
  frames. (O15)
- **Merging took about 5% off the frame** (17.5 to 16.6 ms at test2's still
  scene). (O2)
- **Merging only identical faces cuts a quarter of the faces** in test2's
  hilly land, and the far shadow cascade as much. The AO pattern blocks
  most of the rest. (O2)
- **The binary greedy demo solves less than our faces need.** It merges by
  block type and AO only, has no textures, no LOD and no stale-result check.
  Ours must also match texture, colour, light and flags, repeat the texture
  by hand, and find room for a size in the 16-byte face. (O2, O3)
- **Frames on this Mac aren't limited by the CPU's chunk work.** Taking all
  bakes off the frame cut the bake step from 1.09 to 0.13 ms (median) but
  the frame only from 16.5 to 16.2 ms at 1920x1080. Look at the GPU next
  (O2's fewer faces, O6 to O8's culling). (O1)
- **Bakes now run on workers,** so bake speed shows as how fast land fills
  in, not as frame time. (O1)
- **A new chunk takes about 8 ms to generate,** on one thread. (O0, for O9)
- **Compare runs by face counts in a still, loaded scene,** not by the last
  frame's draw count, and allow a few faces of drift. (O0)
- **Check how the window got full screen before reading frame pacing.**
  macOS's own full screen (the green button) took two refreshes in 41% of
  frames where the game's borderless one took 0.1%, same work. (O16)
- **A ray march that reads less isn't faster if each read waits on the
  last.** The Hi-Z reflections took fewer reads than the step march and
  were slower until capped: dependent reads, and each 32 pixels wait for
  their slowest ray. Count the worst rays, not the average. (O17)
