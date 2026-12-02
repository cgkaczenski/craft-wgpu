# ourCraft

It is the third time I have tried to make Minecraft from scratch.
This time I want to add a lot of harder-to-implement features like transparent blocks, light shadows, and multi-player!

Go check out the videos on [YouTube about it](https://www.youtube.com/watch?v=StNAG_tLEoU&list=PLKUl_fMWLdH-0H-tz0S144g5xXliHOIxC&index=4)!

![image](https://github.com/user-attachments/assets/9f97b795-8f7e-4de0-abca-2945338721ca)

![image](https://github.com/user-attachments/assets/08b148c9-4c80-4cbc-83f1-c1ace1e61e0a)

![image](https://github.com/user-attachments/assets/d02a6717-8b47-4923-880d-1bc8e2574943)

![image](https://github.com/meemknight/ourCraft/assets/36445656/7e57cdc4-6f6c-4cc9-bce5-c8ff9131ab55)

![image](https://github.com/meemknight/ourCraft/assets/36445656/fd5ad17e-1bee-441d-8747-d4df4fdb850c)

![image](https://github.com/meemknight/ourCraft/assets/36445656/3f6c8976-8f63-4259-a1de-3305c4c52467)

## Building

The game renders with WebGPU (wgpu-native): Metal on macOS, Vulkan on Linux,
Direct3D 12 or Vulkan on Windows. It is built and played on macOS; the CMake
is kept portable, but Windows and Linux are not tested yet.

You need:

- CMake 3.16 or newer (CMake 4 works)
- A C++17 compiler: Xcode's command line tools on macOS (`xcode-select --install`),
  Visual Studio 2022 on Windows, gcc or clang on Linux
- git, and an internet connection for the first configure: CMake downloads
  GLFW 3.4, glfw3webgpu and prebuilt wgpu-native v24.0.3.1 into `build/_deps/`.
  Everything else is in `thirdparty/`.

From the repository's root folder:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 8
./build/ourCraft
```

Use `Release`: without a build type, CMake builds with no optimisation and the
game runs far slower. The first build compiles all of `thirdparty/` (assimp,
FastNoise, ImGui and others) and takes a few minutes; after that, only the
second command is needed after a change.

The build copies wgpu-native's library (`libwgpu_native.dylib`, `.so` or `.dll`)
next to the executable. The executable reads `resources/` from this folder by
its full path, so it can be started from anywhere, but it has to stay in this
checkout. Settings are saved in `playerSettings/` and worlds in
`resources/worlds/`.

On Windows, `cmake -S . -B build` makes a Visual Studio solution; build it with
`cmake --build build --config Release`, and the game is
`build\Release\ourCraft.exe`. On Linux, GLFW needs the X11 and Wayland
development packages (on Debian or Ubuntu: `libx11-dev libxrandr-dev
libxinerama-dev libxcursor-dev libxi-dev libwayland-dev libxkbcommon-dev
wayland-protocols`).

### Photo to PSX texture tool

`tools/photo2psx` turns photos into PlayStation-looking block textures, as a
texture pack. It is a Python script with its own requirements; the top of
`photo2psx.py` explains its use.

```bash
cd tools/photo2psx && python3 -m venv .venv && .venv/bin/pip install -r requirements.txt
```

### How the grass is drawn

The grass is drawn in layers, each one handing over to the next as it gets
farther from the camera. The distances are measured across the ground from
the camera. R is the **Grass reach** setting. The blocks column is for
reach 48 with **Grass bands** set to ALL BLADES (the default is BLADES NEAR,
below the table).

| Layer | Distance (R = reach) | At reach 48 | What it is | How it stays fast | Settings |
|---|---|---|---|---|---|
| Ground | everywhere | everywhere | The grass block's own top texture, under everything else. Under the grass it is darkened (shade under the clumps, the roots' colour), less the higher the eye is above it: all within 3 blocks, none past 12. | One face per block, merged by the greedy mesher. | Grass ground from above (DARK or FADED) |
| Curved blades | 0 to 0.62 R, then thinning out to 0.95 R | 0 to 30, gone by 46 | Blades made in the vertex shader on every grass top: tall ones on tall grass (tufts), short ones on bare grass tops. Coloured from root to tip. | Each cell keeps the same blades at every distance, so blades never grow or die back as you move. Past 0.62 R they go a texel at a time, not all at once. | Grass, Grass style, Grass detail, Grass reach, Grass bands, Grass blade count, Grass sway, Grass sun glow, Grass shadows |
| Near bush | full to 0.2 R, thinning to 0.62 R | full to 10, thin by 30 | A clump of crossed cards (128 quads) in each tuft that fills in under the blades. | Cards drop out one by one from 0.2 R, smallest first. | Grass detail |
| Flowers | with the blades | with the blades | Small models (daisy, buttercup, bellflower, seed head) in the grass. | A handful of quads each. | Grass flowers |
| Far cards | appear as a tuft's blades go (0.62 R to 0.95 R), fade from 0.7 G to G, G = max(64, 1.4 R) | 30 to 46 in, 47 to 67 out | Three crossed cards per tall-grass block. Their pictures are the curved blades rendered in Blender (`tools/blender/build_far_cards.py`), four tufts each for green, dry and snowy grass. Their colour is matched to the blades' (green and dry), darker the more they are looked down on, as blades from above are mostly in each other's shade. | Three quads stand for a whole tuft of blades. Same chunk faces as the old sprites, so switching needs no rebake. | Grass far cards, Far card pictures (OLD or THICK), Far card colour (OLD or MATCHED) |
| Turf | from where the blades or cards go, to the view distance | from 30 (short grass) or 47 (tufts) outward | Shell layers over each grass top: thin strands seen from above, taking over when the blades and cards have gone. | 4 of its 7 layers near, 2 plus a fill layer past 48 blocks, 1 plus a fill past 96 (whole chunks). A depth prepass only asks whether a strand is there. Each far layer looks at no more than 2 strands. | Grass turf, Far turf (FULL or LIGHT), Far turf walk (6, 3 or 2) |
| Painted far grass | past the blades, out to the view distance | past 30 | The grass painted onto the grass tops' ground, where the turf doesn't cover it. On by default. | No geometry: a colour on the ground faces. | Grass painted far |

With **Grass bands** set to BLADES NEAR, a tuft's blades hand over to the far
cards earlier, from 24 to 29.5 blocks, and only the short grass keeps its
blades out to 0.95 R. Most of the code is in
`resources/shaders/webgpu/grass.wgsl` and `chunkFaces.wgsl`, with the switches
in `src/gameLayer/grassBench.cpp` and `wgpuWorld.cpp`. The Grass bench panel
(`OURCRAFT_GRASS_BENCH=1`) has a "Far cards" section that tunes the far
cards and the tall grass's blades while the game runs.

Features and todos:

- [ ] Rendering system
  - [ ] Shaders:
    - [x] Animated nice water 😻
  - [x] No visual artifacts on textures
  - [x] PBR pipeline
  - [x] Lights
    - [ ] Lights stored in cube maps
  - [ ] Sky Box reflection
  - [x] SSR
  - [x] HBAO / SSAO
  - [x] HDR, ACES tone mapping
  - [x] Bloom
  - [x] Automatic exposure
  - [x] Lens flare
  - [x] Color grading
  - [x] Fog -(todo improve)
  - [x] Underwater fog -(todo improve)
  - [x] God rays
  - [x] Fake Shadows for all light types (todo improve)
    - [x] Shadows (todo optimize)
    - [x] Cascaded shadow maps
  - [ ] Depth of field (maybe blur far stuff)
  - [ ] Use the same shader for all things in game
- [x] Chunk system

- [ ] Multi player
  - [x] Connection to server and handshake
  - [x] Server can validate moves
  - [x] Server knows player position to optimize chunk logic stuff
  - [x] Undo Stuff On client
  - [ ] Buffering
  - [x] Rubber banding
  - [x] Entities
