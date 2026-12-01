# Next: one roadmap, split into branches

Drafted 2026-11-26, after `grass-bench` was fast-forwarded into `main`. It
gathers what is left in [`roadmap.md`](roadmap.md) (render),
[`gameplay-roadmap.md`](gameplay-roadmap.md) (FNV ideas), `todo.txt`,
`hardertodos.md` and `soundsTodo.md`, plus fixes to work already in the game.
The older files keep the long write-ups. Each item here points back to its
write-up by id (L1, M4, P6, G7, ...), so a session reads the details there.

The work is split into **tracks**. Each track is meant to be one branch and
one session. Tracks are grouped so that two of them rarely edit the same
file. Where two tracks share a file, it is named under **Shares**.

## Working in parallel

- **One branch per track,** named as in the track's heading, cut from `main`.
  Merges into `main` happen only when the user asks.
- **Worktrees need the worlds.** `resources/worlds/`, the player settings and
  `build/` are gitignored, so a fresh worktree has none of them. In a new
  worktree, symlink `resources/worlds` to the main checkout's copy (or copy
  just the worlds you test in), and make a separate `build/` there. Track 12's
  first item moves these folders out of `resources/`. Until that lands, use
  the symlink.
- **One game at a time.** Before a run, check that the user's game isn't open,
  and back up the settings right before the run.
- **Look changes get screenshots, not timings.** One short screenshot run from
  the spot in question. Ask before any timed test.
- **New work is the default** when it lands, with a setting to switch back.
- **Bug snapshots** (Cmd+F2, `bugSnapshots/<time>/info.txt`) give the
  `OURCRAFT_WORLD / OURCRAFT_SPAWN / OURCRAFT_LOOK` line to reproduce a view.

## Tracks at a glance

| #  | Branch            | What                                                           | Size   | Kind      |
| -- | ----------------- | -------------------------------------------------------------- | ------ | --------- |
| 1  | `held-items`      | Blocks drawn in the hand; check the held sword                 | Small  | Fix       |
| 2  | `player-save`     | Hotbar and inventory kept per world; full creative tabs        | Medium | Fix       |
| 3  | `grass-cover`     | Placing on grass breaks the blades; dirt regrows in a few ticks | Small  | Fix       |
| 4  | `midground-blur`  | Trees in the middle distance stop going soft                   | Small  | Fix       |
| 5  | `grass-finish`    | The rest of the grass: gusts, trails, hand-off, walking checks | Medium | Look      |
| 6  | `lighting`        | Disney BRDF ideas L1-L7                                        | Large  | Look      |
| 7  | `shells`          | Moss, cloth, hay; fur on the cat                               | Medium | Look      |
| 8  | `volumes`         | Smoke, mist, clouds (V0-V5)                                    | Large  | Look      |
| 9  | `lod-water`       | Half-detail water flow, view distance without reload, far land | Medium | Fix/speed |
| 10 | `weather-impacts` | Lying snow, weather by biome, lightning, decals                | Medium | Gameplay  |
| 11 | `worldgen`        | Rivers into the sea, rivers by height, wider biomes, roads     | Medium | World     |
| 12 | `housekeeping`    | Folders out of resources, server todos, small fixes            | Medium | Cleanup   |
| 13 | `audio`           | Acoustic spaces, location music, missing sounds                | Medium | Gameplay  |
| 14 | `ai-systems`      | Conditions, AI schedules, stealth, loot, needs, perks          | Large  | Gameplay  |

Speed work (greedy meshing, GPU and Hi-Z culling, threaded world gen, more
LOD levels) has its own plan, with its own tracks A to D and a learnings
block per item: [`optimization-roadmap.md`](optimization-roadmap.md). Its
track D is part of track 9 here.

**Start with:** tracks 1 to 4, which fix things already in the game. They are
small and touch separate files, so all four can run at once. Then any of
5 to 13. Track 14 is a chain, best left to a single session.

---

## 1. `held-items`: what the hand holds

**Files:** `src/gameLayer/rendering/renderer.cpp` (the hand, around
`renderHand` and `heldTypeOf`), `resources/shaders/webgpu/entities.wgsl`.
**Shares:** `renderer.cpp` with track 5 (a different part of the file).

- **1a. Held blocks are drawn.** Today only the wood torch is drawn when a
  block is held (`heldModelBlock`). Every other block draws nothing, as in the
  old GL build ("any other held block draws nothing"). Draw a held block as a
  small textured cube in the hand. The dropped-item cubes (`entities.wgsl`,
  roadmap 10a) already draw a block cube with its six face textures. Cross
  meshes (grass, flowers) and slabs, stairs and walls need their own shape, or
  at first a flat picture like the pixel items.
- **1b. Check the held sword.** Snapshot `2026-11-26_17-24-49` says
  `Holding: trainingSword`, but the frame shows a large red checkered shape at
  the right edge and no sword. Find out whether that is the sword's picture
  drawn too close or too big, or the arm with the sword missing.

**Done when:** in creative, cycling the hotbar through a full block, a cross
plant, a slab, the torch, the sword and an apple shows each in the hand, in
screenshots, with the UI on and off (F10).

## 2. `player-save`: the hotbar and inventory kept

**Files:** `src/gameLayer/multyPlayer/enetServerFunction.cpp` (the join, which
fills `playerData.inventory` with a fixed kit every time),
`src/gameLayer/multyPlayer/server.cpp`, the world saver, and
`src/gameLayer/rendering/UiEngine.cpp` (the creative tabs).
**Shares:** `enetServerFunction.cpp` with track 3 and track 12's server todos.

- **2a. The inventory is saved per world,** next to `lastSpot.txt`, and loaded
  on join. The fixed kit (sword, apples, goblin eggs, cloth, logs, ...) is
  given only to a player with no save. This is `hardertodos.md`'s "also save
  player info stuff". Save the selected hotbar slot too. Scripted runs should
  not write it, as with the last spot (`OURCRAFT_SAVE_LAST_SPOT`).
- **2b. Every block and item in the inventory screen.** The Blocks tab walks
  `blockReorder` and the Items tab walks `ItemsStartPoint..lastItem`. Check
  both against the full lists: no id missing and none drawn blank. Watch the
  scroll limits (`currentStartRow`'s clamp) at the last row. Add anything
  added since the tabs were written (the flower models, new blocks).
- **2c.** `hardertodos.md`: "fix camera move when exiting inventory".

**Done when:** a world is left with a changed hotbar and the slot moved, and
joining again shows the same hotbar and slot; both creative tabs scrolled to
the end show every id, in screenshots.

**Built (2026-11-26, branch `player-save`).**

- **2a.** `world/inventory.bin`, beside `lastSpot.txt`, holds the inventory
  (`PlayerInventory::formatIntoData`, plus the three armour slots) and the
  selected hotbar slot. The client sends its slot with each player-data packet
  (`Packer_SendPlayerData::hotbarSlot`), and the join returns it
  (`Packet_ReceiveCIDAndData::hotbarSlot`). It's written whenever the last spot
  is (every 5 s, on leaving, when the server stops), under the same rules:
  never with `OURCRAFT_SPAWN`, never in a scripted run unless
  `OURCRAFT_SAVE_LAST_SPOT=1`. A world with no save, or a run with
  `OURCRAFT_STARTING_KIT=1`, gets the starting kit (`giveStartingKit`).
  Deleting the file brings the kit back. Like the last spot, it's one save
  per world (the first player), not one per player. Also fixed:
  `Item::readFromData` read an item's metadata one byte late.
- **2b.** Checked: `blockReorder` holds all 216 block ids, none twice, and every
  item from `stick` to `lastItem` has a texture file (the three generated spawn
  eggs aside). In screenshots, no block or item is drawn blank. The scroll
  limits now stop exactly at the last row (one row too many before). The
  Blocks tab's hover check no longer reads past `blockReorder`. The grass
  flowers (M6) are drawn decorations, not block ids, so they have no
  inventory cell; making them placeable would mean new blocks with models.
  Test env: `OURCRAFT_CREATIVE_TAB=blocks|items` and
  `OURCRAFT_CREATIVE_ROW=<row>[,<row>...]` (one row per opening).
- **2c.** The first frame after any menu (the inventory, chat, the map, Escape)
  only reads the cursor and doesn't turn the camera, as the first frame of
  play does.

## 3. `grass-cover`: grass under what is placed

**Files:** the server's block placement (`enetServerFunction.cpp` /
`server.cpp`), `src/gameLayer/multyPlayer/tick.cpp`.
**Shares:** placement code with track 2 (different functions).

The curved blades are not blocks. They are drawn on the top of every exposed
`grassBlock` / `yellowGrass`. So a torch placed on a lawn stands inside the
blades, which keep drawing around it. Also, a covered grass block turns to dirt
only on a random tick (`tick.cpp`), and only under blocks that
`stopsGrassFromGrowingIfOnTop`. That test leaves out torches, so a grass block
under a torch never changes.

- **3a. Anything placed breaks the blades.** When any block (a torch, a
  flower, a slab, a full block) is placed on a `grassBlock` or `yellowGrass`,
  the block below turns to `dirt` in the same update. The blades there go at
  once, with the grass break sound and particles. The placed block sits on the
  dirt. The block below has to turn to dirt for this, not just stop drawing
  blades, so the dirt is what shows when the placed block goes.
- **3b. Taking it away shows dirt, which grows back.** When the placed block
  is broken or picked up, the bare dirt shows. It turns back into the grass it
  was, with its blades, after a few ticks: a short timer, not the random tick
  that grass spreads by. Grass that was `yellowGrass` comes back as
  `yellowGrass`. The timer can live on the block (block data) or in a small
  server list of dirt cells waiting to regrow. The list must survive a save.
  Anything placed on the dirt before the timer runs out cancels it.
- **3c. A block placed into a plant replaces it.** Placing a block into a cell
  that holds a plant block (tall grass, a flower, other cross meshes) breaks
  the plant, with its break particles, and places the block.

**Done when:** in screenshots on a lawn, a torch placed in the blades has dirt
under it and no blades through it. Picking the torch up shows dirt, and a few
ticks later the grass and its blades are back. A block placed into tall grass
replaces it.

## 4. `midground-blur`: trees in the middle distance

**Files:** the depth-of-field and fog passes (`wgpuWorld.cpp`,
`resources/shaders/webgpu/post.wgsl` and the DOF shader),
`include/gameLayer/rendering/renderSettings.h` (`depthOfField`).

Snapshot `2026-11-26_17-24-49` (`test2Tmp`, `OURCRAFT_SPAWN=159,69,94
OURCRAFT_LOOK=149.1,3.6`): the cliff and trees across the water, 30 to 80
blocks out, are soft. The focus never goes past 32 blocks ("so the far grass
stays soft"), so anything well past 32 blurs even when the crosshair is on it.
`docs/treeBlurCompare/` (untracked) already holds the comparison: as played,
DOF off, DOF off without horizon fog, DOF off at LOD 2.

- **4a.** Let the focus follow the crosshair out to the view distance, and
  keep the far grass soft some other way (by distance past the far cards, or
  through TAA alone). Or start the blur only past the far cards' end.
- **4b.** If DOF off still looks soft, check the horizon fog's start and the
  half-detail (LOD) trees, as the comparison shots suggest.

**Done when:** the snapshot's view shows sharp trees across the water, the far
grass does not shimmer, and walking toward a tree line doesn't change its
sharpness.

## 5. `grass-finish`: what the grass work left

**Files:** `resources/shaders/webgpu/chunkFaces.wgsl` (blades, cards, turf),
`renderer.cpp` (grass cells), `wgpuWorld.cpp`, `grassBench.cpp`.
**Shares:** `renderer.cpp` with track 1.

From `roadmap.md`'s Meadow, Performance and gap sections:

- **Next: the middle band (the user, 2026-12-01).** Seen from a hill, a band
  of grass partway out looks different from the grass nearer and farther:
  another colour and less dense. Probably there before the turf speed work
  (the user saw it with Far turf walk at 6, the old walk). Bug snapshot
  `bugSnapshots/2026-12-01_17-17-49` (frame.png, info.txt):
  `OURCRAFT_WORLD=test2Tmp OURCRAFT_SPAWN=328,105,81 OURCRAFT_LOOK=177.9,-36.0`,
  grass reach 48, LOD 5, view distance 50. Not looked into yet. Suspects:
  the hand-over from the blades to the turf, and the turf's tiers (four
  layers near, two past 48 blocks: Far turf LIGHT). Toggling Far turf
  FULL|LIGHT and Grass turf OFF|ON at that spot should tell which. Ask
  before changing how either looks.
- **M4.** Gusts that travel: a brighter band of bent blades crossing the field.
  Still nothing moves with sway off (F6).
- **M9 / S4.** Grass that parts where the player and creatures walk, and rises
  again over a few seconds.
- **P6.** The bush's hand-off set per Grass detail level; on Low the far cards
  are whole for only 1.4 blocks.
- **P10.** With full detail at 3 chunks or fewer, limit the grass reach to the
  full-detail range.
- **P9.** Walking checks at LOD 1 and 5: no ring where cards leave the bush,
  no far-card fade seen, no half-detail seam.
- **P7, P4.** Overdraw on the cards and GPU culling of the grass cells. Only
  if a timing says they matter, and only once the user OKs a timed test.
- **Gap tuning** (roadmap "Grass: closing the gaps"): the root fade's height
  scaled by the copy's height, the bush at any turn instead of right angles.
- **G2** (pixel blades at the blocks' texel density) is untried; drop it or
  try it as a style.

**Done when:** each item's own "Done when" in `roadmap.md`, in screenshots.

## 6. `lighting`: Disney's principled BRDF, L1-L7

**Files:** `resources/shaders/webgpu/lighting.wgsl`, `world.wgsl`, the
material files. L0 (lobe views, energy check) is done.

- **L1** Burley diffuse. **L2** the sky in the ambient light. **L3** a water
  film on wet ground under rain. **L4** a material table per texture.
  **L5** sheen (cloth). **L6** snow's soft diffuse and light through leaves.
- **L7** the sun's direction on the grass and the ambient's weight: marked
  "needs work". Coordinate with track 5 if both are open.
- Order as in `roadmap.md`: L1 and L2 first, L4 before L5.

## 7. `shells`: shells off any face

**Files:** `chunkFaces.wgsl`'s Shells section, the creature model pass.
S0 (demo) and S1 (turf, built as the turf past the blades) are done; S4 moved
to track 5 as M9.

- **S2** moss, cloth and hay: shells off any face, by texel (wants L4).
- **S3** a coat for the cat: fur on creatures.

## 8. `volumes`: Acerola's CS2 smoke

**Files:** new compute and raymarch passes in `wgpuWorld.cpp` and new WGSL
files. Nothing is built yet.

- **V0** the demo: one smoke with step views. **V1** the game's smoke: baked
  light, the game's grain. **V2** goblins' smoke pots (also AI: a goblin loses
  the player in smoke; coordinate with track 14). **V3** a window of the
  world's light as a 3D texture. **V4** mist lying in the world. **V5** clouds.

## 9. `lod-water`: chunks, LOD and the far land

**Files:** `src/gameLayer/rendering/chunk.cpp`, `chunkSystem.cpp`,
`renderSettings`.

- **P1 leftover:** flow direction at half detail (rivers still at half detail).
- `todo.txt`: changing the view distance should not reset all chunks.
- `todo.txt`: entities in chunks not yet visible should not be visible.
- `hardertodos.md`: skip baking transparency when a chunk has no transparent
  blocks (count them).
- **Distant LOD terrain** (`gameplay-roadmap.md`, Later): a coarse mesh per
  region past the view distance. Large; last in the track.

## 10. `weather-impacts`: what G1 and G4 left

**Files:** `weather.h/.cpp`, `precipitation`, `impact.cpp`, the server tick.

- **Snow that stays:** snow layers placed while it snows, melted over time.
- **Weather by biome:** per-biome weights for which weather comes, not only
  what falls.
- **A drawn lightning bolt,** not only the flash.
- **Decals per material** (FNV's bullet holes) and **other players' strikes**
  (needs a packet).

## 11. `worldgen`: world generation

**Files:** `src/gameLayer/worldGenerator.cpp`, `shared/biome.cpp`,
`worldGeneratorSettings`. Test with the world gen map tool
(`OURCRAFT_WORLDGEN_MAP`) on a fresh world.

From `todo.txt`:

- Rivers can run into the ocean.
- Rivers at different heights (some at plains height).
- Continentalness noise a little wider, mountains wider; bias toward larger
  biome zones.
- Roads look like the dried riverbeds.

## 12. `housekeeping`: cleanup and the server todos

**Files:** spread out; do the folder move first and alone, since it touches
paths everywhere.

- **12a. Move the worlds and settings folders out of `resources/`**
  (`todo.txt`). This also makes worktrees easier (see "Working in parallel").
- `todo.txt`: move the remaining sprites into the game; shrink model UVs very
  slightly (seams); "load only dimensions".
- `hardertodos.md` server: send only the latest validate event; send a
  joining player all entities; save server state (current entity id); save at
  exit.
- `hardertodos.md`: players pushed by other players; item dropping in
  survival (a rejected drop recreates the inventory).
- `hardertodos.md` rendering leftovers: check against the port and close the
  ones it already fixed (skybox, line drawing, player and zombie rendering).
- `roadmap.md` open question 4: an `AGENTS.md` for this repo.

## 13. `audio`: G5 and the missing sounds

**Files:** `audioEngine*.cpp`, `resources/sounds/`.

- **G5** acoustic spaces (cave, interior, open reverb) and location music.
- `soundsTodo.md`: water in, out, swimming; clay, wood, wool, sandstone and
  small blocks; UI sliders and checkboxes.

## 14. `ai-systems`: the FNV systems chain

**Files:** new gameplay systems, `ai.h`, `goblin`, `zombie`, `loot`.
One session, in order, since each needs the one before:

- **G6** condition evaluator (everything below uses it).
- **G7** AI packages and schedules (uses the time of day). **G8** AI LOD tiers.
  **G9** detection and stealth.
- **G10** leveled lists. **G11** survival needs. **G12** destructible objects
  (uses G4's impact data). **G13** perks, XP and challenges.

---

## Done, for reference

Render: the WebGPU port (1-20, OpenGL removed), L0, S0, S1 (turf), G0, G1,
G3, M0-M3, M5-M8, P1-P3, P5, P8, F0-F6, color grading (F6 panel, presets,
night grade). Gameplay: G1 (day/night, weather, snow, PSX look), G2 (screen
effects), G3 (splatter), G4 (impact data), /tp places, last spot, /time.
