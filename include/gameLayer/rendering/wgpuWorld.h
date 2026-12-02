#pragma once
#include <rendering/postModifiers.h>
#include <rendering/shellSettings.h>
#include <unordered_map>

// The WebGPU side of the 3D renderer, beside the OpenGL Renderer. Milestone 5
// started it (depth buffer, camera); milestone 6 draws the chunks' opaque
// faces from one GPU buffer arena; milestone 7 textures them, milestone 9
// adds the transparent faces and water. Later milestones grow it into the
// WgpuRenderer of docs/roadmap.md.
//
// Names no WebGPU types, so renderer.cpp, chunk.cpp and glfwMain.cpp can call
// it without including webgpu.hpp.

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <glm/mat4x4.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

struct Camera;
struct Chunk;

namespace wgpuWorld
{
	// A dropped block item, drawn as a 0.4-scale cube in the world pass
	// (milestone 10a). Must match entities.wgsl's Cube: 64 bytes.
	struct BlockCube
	{
		glm::ivec4 positionInt = {};   // xyz; w unused
		glm::vec4 positionFloat = {};  // xyz the fraction; w the light as baked (sky << 4 | block)
		glm::uvec4 slotsA = {};        // BlocksLoader::gpuIds slots of faces 0-3
		glm::uvec4 slotsB = {};        // faces 4-5 in xy
	};

	// GL's entity geometry, 8 floats a vertex (position, normal, uv), as
	// Renderer builds it for blockEntityshader.vaoCube: the cube's 36 vertices
	// first, then each block model's (blockGeometryForEntities ranges).
	void setBlockCubeGeometry(const std::vector<float> &vertices);

	// One inventory icon (Renderer::renderAllBlocksUiTextures): a range of
	// the entity geometry drawn into a wgpu2d render target.
	struct BlockIcon
	{
		glm::mat4 viewProjection = glm::mat4(1.f); // GL's, -1..1 depth
		glm::uvec4 slotsA = {};                    // faces 0-3
		glm::uvec4 slotsB = {};                    // faces 4-5 in xy
		bool oneTexture = false;                   // every face takes slotsA.x
		uint32_t firstVertex = 0;
		uint32_t vertexCount = 0;
		uint32_t target = 0;                       // wgpu2d::FrameBuffer texture id
	};

	// Draws the icons now, on a command buffer of their own: needs no open
	// frame. Each target is cleared to transparent first. Every target must
	// be `size` pixels square, in the surface's format.
	void renderBlockIcons(const std::vector<BlockIcon> &icons, int size);

	// ---- Models and items (milestone 10b) ------------------------------
	//
	// Meshes are named by ids from newMeshId, which the models and items
	// keep (their `mesh` member) and the draw lists below name.

	// A new mesh id, never 0 and never handed out before.
	unsigned int newMeshId();

	// A mesh's vertices and, if indexed, indices (indexBytes 2 or 4; 0 for
	// none). Models use model.cpp's 36-byte vertex, items 8 floats.
	void setMesh(unsigned int id, const void *vertices, size_t vertexBytes,
		const void *indices, size_t indexCount, unsigned int indexBytes);
	void removeMesh(unsigned int id);

	// One skinned model instance (basicEntity.vert's PerEntityData).
	struct ModelInstance
	{
		unsigned int mesh = 0;         // the model's mesh id
		uint32_t boneBase = 0;         // its first matrix in the frame's bones
		glm::ivec3 positionInt = {};
		glm::vec3 positionFloat = {};
		glm::vec3 color = {1, 1, 1};   // linear tint (a killed creature's red)
		// The light where it stands, as baked: sky light << 4 | block light.
		// entities.wgsl lights it as chunkFaces.wgsl lights a block face, so
		// the time of day and the weather reach it.
		uint32_t light = 0xF0;
		uint32_t textures[4] = {};     // wgpu2d texture ids; 0 draws white
		// The first-person hand: the PSX look keeps its textures in
		// perspective (it would warp right in front of the eye).
		bool firstPerson = false;
	};

	// One item (itemEntityShader's uniforms for one draw).
	struct ItemInstance
	{
		unsigned int mesh = 0;         // the item geometry's mesh id
		uint32_t texture = 0;          // wgpu2d texture id; 0 draws white
		glm::mat4 model = glm::mat4(1.f);
		glm::ivec3 positionInt = {};
		glm::vec3 positionFloat = {};
		uint32_t light = 0xF0;         // the light as baked: sky light << 4 | block light
		bool firstPerson = false;      // the held item: textures kept in perspective in the PSX look
	};

	// The entity pass (Renderer::renderEntities): skinned models (their
	// bone matrices, concatenated), then items. Call after render and
	// before renderTransparent, as GL draws entities between its solid pass
	// and the transparent ones.
	void renderEntities(const std::vector<glm::mat4> &bones, const std::vector<ModelInstance> &models,
		const std::vector<ItemInstance> &items);

	// The transparent passes render prepared (water peel, glass), then the
	// composite: the HDR color onto the screen (WGPU_GBUFFER_VIEW=1-5 shows
	// another attachment instead). Call once after renderEntities; the
	// decal and the gizmo lines draw after it, on the screen.
	void renderTransparent();

	// Milestone G1b: this frame's rain and snow, drawn by renderTransparent
	// after the transparent faces (precipitation.wgsl). Call before it, each
	// frame; intensity 0 (or no columns) draws nothing.
	struct Precipitation
	{
		float intensity = 0;           // the weather's rain, 0..1
		float brightness = 1;          // the light the drops catch (sky light and time of day)
		float wind = 0;                // the rain's lean, blocks sideways per block down
		glm::ivec2 corner = {};        // world block x, z of column (0, 0)
		int size = 0;                  // columns per side
		// Per column, x fastest: x the world y the rain stops at (the top of
		// the highest block that stops it), y 0 none, 1 rain, 2 snow.
		std::vector<glm::vec2> columns;
		// Real particles (weather.wgsl) instead of the sheets: a pool moving
		// in a box around the camera, landing on the columns' tops.
		bool particles = true;
		float density = 0.6f;          // how much of the pool falls at full intensity, 0..1
	};
	void setPrecipitation(const Precipitation &precipitation);

	// The snow that lies on the ground round the camera (snowCover; drawn by
	// snow.wgsl in renderTransparent, before anything transparent). Call
	// before it, each frame.
	struct SnowLayer
	{
		bool draw = false;             // some column has snow
		glm::ivec2 corner = {};        // world block x, z of column (0, 0)
		int columnsAcross = 0;         // columns per side; the mesh leaves the outer ring out
		// Per column, x fastest: x the world y of the top face, y the snow's
		// depth in blocks, z the light above it (sky light << 4 | block light).
		const std::vector<glm::vec4> *columns = nullptr;
		int cellsPerBlock = 8;         // the mesh's
		float reach = 24;              // blocks from the camera to where the snow has thinned to nothing
		// The tracks: trailSize squared bytes, x fastest, spanning
		// trailBlocks blocks and wrapping; and the rows changed since the
		// last call (first, count).
		const uint8_t *trail = nullptr;
		int trailSize = 0;
		int trailBlocks = 0;
		std::vector<glm::ivec2> changedRows;
	};
	void setSnow(const SnowLayer &snow);

	// Grass blades: the cells in view they grow in this frame
	// (chunkFaces.wgsl's vs_blade has the packing: xyz the block they stand
	// in, w the light, the tall grass's texture, whether it is a tuft and
	// its band), sorted into groups: a band of distance (near, middle, far,
	// and the rest of far past the bare tops' hand-over, grassWideTo)
	// times bare top (a clump of short grass) or tuft, group = band * 2 + tuft. A group's cells are
	// drawn together, with as many blades each as its distance needs.
	// Uploaded only when they change. Lighting::grassRadius turns them on.
	constexpr int grassBands = 4;
	constexpr int grassGroups = grassBands * 2;
	// A cell's blades at full density, at any distance, and a blade's
	// segments: a tuft's (by band), and a clump of short grass's
	// (chunkFaces.wgsl's bladeTuftCount, bladeTuftSegments and
	// bladeClumpSegments: keep them alike; the clump's count goes to the
	// shader in its uniforms).
	constexpr float grassTuftBlades = 32.f;
	constexpr uint32_t grassTuftSegments[grassBands] = {4, 3, 2, 2};
	constexpr float grassClumpBlades = 16.f;
	constexpr uint32_t grassClumpSegments = 3;
	// Roadmap G3: the curved blades' counts and segments by band, a tuft's
	// and a bare top's (chunkFaces.wgsl's curvedTuftCount, curvedClumpCount,
	// curvedTuftSegments and curvedClumpSegments: keep them alike). A band
	// draws its first count; the shader thins them toward the next band's,
	// a blade shrinking away at a time, and widens those left.
	constexpr float grassCurvedTuftBlades[grassBands] = {64.f, 48.f, 32.f, 20.f};
	constexpr float grassCurvedClumpBlades[grassBands] = {80.f, 48.f, 24.f, 12.f};
	constexpr uint32_t grassCurvedTuftSegments[grassBands] = {5, 4, 3, 2};
	constexpr uint32_t grassCurvedClumpSegments[grassBands] = {4, 3, 2, 2};
	// Copies of the near card clump across a bare grass top. The outer ones
	// sit on the block's edges, so the next grass block's copy meets them
	// (chunkFaces.wgsl's clumpTiles: keep them alike). A tuft stays one
	// bush, drawn as one instance per cell.
	constexpr uint32_t grassClumpTiles = 16;
	// A tuft group's bush draw starts its instances here, so the shader
	// reads an instance at or past it as a cell, not a cell's copy
	// (chunkFaces.wgsl's tuftInstanceBase: keep them alike). Bare cells'
	// copies stay below it up to 16 million cells.
	constexpr uint32_t grassTuftInstanceBase = 1u << 28;
	// Roadmap P5: far out, a bare top's sixteen copies give way to four
	// wider ones, two by two (chunkFaces.wgsl's wideTiles, wideScale), between
	// grassWideFrom and grassWideTo of the reach, dissolving a texel at a
	// time as the cards do: the sixteen are drawn in the bands that start
	// before grassWideTo, the four in those that end after grassWideFrom.
	// Their draws start their instances at grassWideInstanceBase
	// (chunkFaces.wgsl's wideInstanceBase: keep them alike), so the
	// sixteen copies' instances stay below it up to 4 million cells.
	constexpr uint32_t grassWideTiles = 4;
	constexpr uint32_t grassWideInstanceBase = 1u << 26;
	constexpr float grassWideFrom = 0.62f;
	constexpr float grassWideTo = 0.72f;
	// Where each band of the grass starts, as a share of its reach
	// (renderer.cpp's grassCellsInView sorts the cells by these). The last
	// starts where the bare tops' hand-over ends (grassWideTo), so the
	// cells past it draw four copies alone.
	constexpr float grassBandStart[grassBands] = {0.f, 0.38f, 0.62f, grassWideTo};
	// A band's bit in GrassTechniques' band masks: 1 near, 2 middle, 4 far
	// (both far bands).
	constexpr uint32_t grassBandBit(int band) { return band >= 2 ? 4u : 1u << band; }
	// Roadmap M6: a grass cell's flower slots by band (grass.wgsl's
	// flowerSlots: keep them alike). Each slot is one flower or none, the
	// same in every band out to the grass's reach, so no flower comes or
	// goes, or changes size, as the camera moves.
	constexpr uint32_t grassFlowerSlots[grassBands] = {3, 3, 3, 3};
	constexpr int grassFlowerKindsMax = 4;
	// The near bush's cards thin out with distance (chunkFaces.wgsl's
	// bushCardGone: keep them alike). The cards are sorted largest first
	// (renderer.cpp's sortBushCardsLargestFirst), and the share kept falls
	// from all of them at grassBushKeepStart of the reach to the Grass
	// detail setting's grassDetailKeepFar at grassBushKeepEnd, where the bush starts giving way
	// to the far cards. A card fades out over grassBushKeepSoft of that
	// share, a texel at a time, so no ring is seen where it goes. Each band
	// draws only the cards still kept at its inner edge.
	constexpr float grassBushKeepStart = 0.2f;
	constexpr float grassBushKeepEnd = 0.62f;
	constexpr float grassBushKeepSoft = 0.08f;
	// By the Grass detail setting (ShadingSettings::grassDetail): low,
	// medium, high, ultra. Medium's 32 of 128 cards hold 47% of the bush's
	// area and looked the same as all of them in still shots.
	constexpr float grassDetailKeepFar[4] = {0.15f, 0.25f, 0.5f, 1.f};
	// The far grass cards end here, in blocks, by the Grass detail setting
	// (0: no end of their own), and in any case a chunk before half-detail
	// chunks begin, where they used to vanish at once. They fade out over
	// the last grassFarFadeShare of that.
	constexpr float grassDetailFarCards[4] = {64.f, 128.f, 256.f, 0.f};
	constexpr float grassFarFadeShare = 0.3f;
	struct GrassGroup
	{
		uint32_t firstCell = 0, cells = 0;
		uint32_t bladesPerCell = 0;
		uint32_t segments = 0;
	};
	void setGrassCells(const std::vector<glm::ivec4> &cells, const GrassGroup groups[grassGroups]);

	// The card clump (grassCardBench.glb) drawn up close in place of the
	// grass blades (chunkFaces.wgsl's vs_bush). `firstRow` is its first
	// corner-table row, `quads` how many quads one turn of it is. quads 0
	// leaves the blades.
	void setGrassBush(int firstRow, int quads);
	// Roadmap M0: the low-poly clump (grassLowPolyClump.glb), the same way.
	// GrassTechniques::lowPolyClump draws it in the bush's place.
	void setGrassLowPolyClump(int firstRow, int quads);
	// Roadmap M6: the flowers' kinds (flowerDaisy.glb and on): each one's
	// first corner-table row, its quads (one turn of it) and its height in
	// blocks; up to grassFlowerKindsMax. A kind with no quads ends the list.
	void setGrassFlowers(const int firstRows[], const int quads[], const float heights[], int kinds);
	// Roadmap M7: the far tuft model's first corner-table row and faces
	// (grassBushFar.glb, as the chunks bake it), and the cards pictured from
	// the curved blades (grassFarCards.glb) drawn in those faces' place when
	// GrassTechniques::bladeCards is on. Cards with more faces than the far
	// tuft, or none, leave the old far cards.
	void setGrassFarCardModels(int farFirstRow, int farFaces, int cardsFirstRow, int cardsFaces);

	// The corner table (4 corners x 3 floats per face orientation) and the UV
	// table (4 corners x 2 floats) that Renderer::recreateBlockGeometryData
	// builds for OpenGL's u_vertexData and vertexUV.
	// `atlasUVs` matches `uvData`'s layout (4 corners x 2 floats per row) and
	// is zero except on the grass bushes, where it addresses the rooibos atlas.
	void setBlockGeometry(const std::vector<float> &vertexData, const std::vector<float> &uvData,
		const std::vector<float> &atlasUVs);

	// BlocksLoader::gpuIds, the texture slots a face's texture index picks
	// (4 per block), each a wgpu2d texture id. The world copies those
	// textures into one texture array.
	// `spanned`: BlocksLoader::spannedTextures, the slices of the textures
	// that cover several blocks.
	void setBlockTextures(const std::vector<uint64_t> &slots,
		const std::unordered_map<unsigned int, std::vector<unsigned int>> &spanned);

	// Optimization roadmap O2: whether a face's texture index (a slot of
	// setBlockTextures) is a texture that spans several blocks
	// (chunkFaces.wgsl's spannedLayer picks its slice per block), so its
	// faces aren't merged. False until the textures are set. Safe to call
	// from the bake threads.
	bool textureSlotSpansBlocks(int slot);

	// A chunk's opaque faces, 4 ints each, exactly as Chunk::bake made them
	// for OpenGL. Replaces what the chunk had; an empty vector frees it.
	void setChunkFaces(const Chunk *chunk, const std::vector<int> &faces);

	// A chunk's transparent faces (water, ice, glass, and decals), as
	// Chunk::bake made them: sorted far to near from the player when baked.
	// Replaces what the chunk had; an empty vector frees it.
	void setChunkTransparentFaces(const Chunk *chunk, const std::vector<int> &faces);

	// The chunk is going away: frees its faces and its lights.
	void removeChunk(const Chunk *chunk);

	// The chunk's light blocks (its `lights`, as GL uploads them to the
	// chunk's lightsBuffer): xyz block positions. render gathers the visible
	// chunks' lists into the point lights.
	void setChunkLights(const Chunk *chunk, const std::vector<glm::ivec4> &lights);

	// What lights the world this frame (milestone 12): the values
	// renderFromBakedData computes for defaultShader's uniforms.
	struct Lighting
	{
		glm::vec3 sunDirection = {0, 1, 0};  // toward the sun or moon (mainLightPosition)
		glm::vec3 sunLightColor = {1, 1, 1}; // linear, from the time of day
		glm::vec3 ambientColor = {1, 1, 1};  // linear, from the time of day
		int skyLightIntensity = 15;          // 0-15, the time of day's sky light
		float baseAmbientExtra = 0;          // adaptiveExposure.bonusAmbient
		float exposure = 1;                  // adaptiveExposure.currentExposure
		bool useLights = true;               // the useLights setting
		int maxLights = 40;                  // the maxLights setting
		uint32_t aoTexture = 0;              // ao.png, a wgpu2d texture id
		// Milestone 13: the shadows setting (0 off, 1 hard, 2 soft) and,
		// when on, each cascade's sun matrix as GL builds it: OpenGL clip
		// space (-1..1 deep) from world coordinates. Nearest cascade first.
		int shadows = 0;
		glm::dmat4 shadowCascades[3] = { glm::dmat4(1.0), glm::dmat4(1.0), glm::dmat4(1.0) };
		// O15: each cascade's box for culling its casters, as shadowCascades
		// but ending just past the receivers on the side away from the sun.
		glm::dmat4 shadowCasterBoxes[3] = { glm::dmat4(1.0), glm::dmat4(1.0), glm::dmat4(1.0) };
		// Whether the far cascade's map is drawn again this frame. Renderer
		// keeps it between (its shadows hardly change from frame to frame),
		// and shadowCascades[2] is then the matrix it was drawn with.
		bool farShadowRedraw = true;
		// Where the middle cascade gives way to the far one, in blocks ahead
		// of the camera (lighting.wgsl's sunShadowMaps), and over how many
		// blocks before that the two are mixed.
		float shadowMiddleEnd = 44.f;
		float shadowMiddleBlend = 8.f;

		// Milestone 14: the sky. How much of each of GL's three baked skies
		// (day, twilight, night) the time of day shows (drawBefore's two
		// textures and mix, as weights); the day sky's settings
		// (SkyBoxLoaderAndDrawer::skyConfig: sky color, horizon color, g),
		// which re-bake it when changed; the sun's direction (sunPos, not
		// the main light: the moon is drawn opposite it) and its twilight
		// tint; the sun and moon textures (wgpu2d ids); and the fog.
		glm::vec3 skyWeights = {1, 0, 0};
		// The night grade's brightness of the night (2026-11-26): the night
		// sky drawn this much as bright (its weight in skyWeights stays).
		float nightSkyBrightness = 1.f;
		glm::vec3 daySkyColor = glm::vec3{9, 47, 116} / 255.f;
		glm::vec3 daySkyHorizon = glm::vec3{33, 38, 44} / 255.f;
		float daySkyG = 0.4f;
		glm::vec3 sunPosition = {0, 1, 0};
		float sunTwilight = 0;
		uint32_t sunTexture = 0;
		uint32_t moonTexture = 0;
		float fogDistance = 100;  // GL's u_fogDistance: the view distance less a chunk
		float fogGradient = 16;   // the fogGradient setting; 0 turns the near fog off
		// The horizon fog: how far the world is drawn whole, in blocks (the
		// nearest chunk not drawn yet, eased; never past fogDistance), and
		// where the fog starts, as a share of that.
		float fogReach = 100;
		float horizonFogStart = 0.6f;
		bool underWater = false;  // GL fogs only above water
		// Milestone G1, the weather: how far the sky goes to grey (and the sun
		// and moon fade) and how much darker that grey is, both 0..1; and
		// GL's rainStrength for the near fog, 0..1.
		float overcast = 0;
		float skyDarken = 0;
		float rain = 0;
		// The snow weather, 0..1: snow on the tops of blocks, no wet ground.
		float snow = 0;
		// The weather's fog (WeatherLook::fog): how much (0..1), closing
		// into `weatherFogColour` (linear) by `weatherFogEnd` blocks, the
		// sky too.
		float weatherFog = 0;
		float weatherFogEnd = 40;
		glm::vec3 weatherFogColour = {0.8f, 0.82f, 0.86f};
		// The PSX look (the psxLook setting): the vertices snapped to a
		// 240-line grid, the textures mapped without perspective correction,
		// the picture drawn on that grid in 15-bit colour with the
		// PlayStation's dither. FXAA is skipped while it is on.
		bool psx = false;
		// Roadmap F2: the share of the surface's size the world is drawn
		// at (1, 0.75, 0.5); the tone map (or FXAA) stretches it onto the
		// whole surface by uv, and the HUD and menus stay at full size.
		float renderScale = 1;
		// How far indoors the camera is, 0..1 (from the sky light where it
		// stands, eased over time). Indoors the whiteout is only on what the
		// open sky lights (out of a window or a door), and the PSX look is
		// lighter: a grid twice as fine (so half the wobble) and the
		// textures in perspective.
		float indoors = 0;
		// The light of what the player holds, as a block light level at the
		// player (0-15; 0 for none, a torch 14): heldLight.wgsl.
		int heldLight = 0;
		// The rain on the ground: how wet it is, 0..1 (what the open sky
		// reaches darkens and shines, and puddles fill on the tops of blocks
		// past 0.3), and how hard it rains now, 0..1 (the rings in the
		// puddles).
		float wetness = 0;
		float rainOnGround = 0;
		// For looking at the lighting (Renderer's lightView and the rest):
		// the part of the light shown alone (0 all), the diffuse model (0
		// the game's, 1 Lambert), and a roughness and a metallic for every
		// block face and entity (below 0: their own).
		int lightView = 0;
		int diffuseModel = 0;
		float roughnessOverride = -1;
		float metallicOverride = -1;
		// Grass blades (chunkFaces.wgsl's vs_blade): how far from the camera
		// they reach, in blocks (0: none, the tall-grass sprites whole), how
		// dense, 0..1, and the wind that bends them, 0..1.
		float grassRadius = 0;
		float grassDensity = 1;
		float grassClumps = 1;          // the clumps of short grass between the tufts, 0 (none) to 1
		float wind = 0.35f;
		// Shells (roadmap S0; chunkFaces.wgsl's vs_shell).
		ShellSettings shells;

		// Milestone 15: the post chain's settings (toneMap.frag's uniforms,
		// as the renderer computes them). Lift and gain already mapped
		// (* 0.2 - 0.1 and * 0.4 + 0.8).
		int tonemapper = 0;       // 0 ACES, 1 AgX, 2 ZCAM, 3 Uncharted 2, 4 PBR Neutral
		float saturation = 1;
		float vibrance = 1;
		float gamma = 1;
		float shadowBoost = 0;
		float highlightBoost = 0;
		float vignette = 0.15f;
		glm::vec3 lift = {0, 0, 0};
		glm::vec3 gain = {1, 1, 1};
		bool fxaa = true;
		// Color correction (rendering/colorCorrection.h), before the tone
		// mapper: exposure (multiplied), brightness (added), contrast about
		// a midpoint (each per channel), the white balance as a scale in
		// LMS (all 1: none) and the color filter already * its intensity.
		// Then, after AcerolaFX: sharpening (in the last pass) by distance,
		// sharpenNear (0..2) up to sharpenNearDistance blocks, fading to
		// sharpenFar at sharpenFarDistance; chromatic aberration and film
		// grain (0..1 each, in the tone map).
		glm::vec3 ccExposure = {1, 1, 1};
		glm::vec3 ccBrightness = {0, 0, 0};
		glm::vec3 ccContrast = {1, 1, 1};
		glm::vec3 ccMidpoint = {0.18f, 0.18f, 0.18f};
		glm::vec3 ccBalance = {1, 1, 1};
		glm::vec3 ccFilter = {1, 1, 1};
		float sharpenNear = 0;
		float sharpenFar = 0;
		float sharpenNearDistance = 8;
		float sharpenFarDistance = 40;
		float chromaticAberration = 0;
		float filmGrain = 0;
		// The grain by tone: x shadows, y midtones, z highlights (0..2
		// each), w the specks' size in pixels.
		glm::vec4 grainTone = {0, 1, 0, 1.5f};
		// The look, on the display picture after the tone mapper
		// (colorCorrection.h's grade; colorCorrection::gradeUniforms fills
		// them), identity by default: x color boost (-1..1), y density
		// (0..1), z saturation, w 1 when any of it is not identity; per channel the toe and shoulder
		// (-1..1, contrast already in), lift, gamma's exponent and gain; and
		// the three ranges' hue pushes (zero brightness each), already *
		// their amounts.
		glm::vec4 gradeCurve = {0, 0, 1, 0};
		glm::vec3 gradeToe = {0, 0, 0};
		glm::vec3 gradeShoulder = {0, 0, 0};
		glm::vec3 gradeLift = {0, 0, 0};
		glm::vec3 gradeGamma = {1, 1, 1};
		glm::vec3 gradeGain = {1, 1, 1};
		glm::vec3 gradeShadowTint = {0, 0, 0};
		glm::vec3 gradeMidtoneTint = {0, 0, 0};
		glm::vec3 gradeHighlightTint = {0, 0, 0};
		// The three pop colors, each: xy its hue's direction (cos, sin of
		// the hue angle), z half its width in radians, w the saturation
		// added at its hue (0..2; 0 none).
		glm::vec4 gradePop[3] = {{1, 0, 0.436f, 0}, {1, 0, 0.436f, 0}, {1, 0, 0.436f, 0}};
		// Film: x the print film curve (0..1), y halation (0..1), z
		// halation's reach in pixels at 1080 lines, w the exposed light it
		// starts from.
		glm::vec4 gradeFilm = {0, 0, 10, 0.3f};
		// The hue curves, each its eight points (two vec4s): hue vs hue in
		// radians, hue vs saturation's multiplier, hue vs brightness (in
		// stops, -1..1); and x, y, z 1 where each curve is not flat.
		glm::vec4 hueCurves[6] = {{0, 0, 0, 0}, {0, 0, 0, 0}, {1, 1, 1, 1}, {1, 1, 1, 1}, {0, 0, 0, 0}, {0, 0, 0, 0}};
		glm::vec4 hueCurvesOn = {0, 0, 0, 0};
		// The pop colors and hue curves read each pixel's color without the
		// distance haze, and change it under the haze.
		bool gradeThroughHaze = true;
		// How much leaf blocks' sides catch the sun (ShadingSettings::sunlitLeaves).
		float sunlitLeaves = 0.6f;
		// Milestone G2: the screen effects running this frame
		// (postModifiers::current()); saturation is already in `saturation`.
		postModifiers::PostLook screenEffects;

		// Milestone 16: bloom, when the bloom setting is on and its
		// multiplier above 0, with filterBloomData's and applyBloomData's
		// uniforms as the renderer computes them: the exposure (the
		// adaptive one plus the setting), the threshold (already halved
		// under water) and the multiplier (already / 10000); the lens dirt
		// textures (wgpu2d ids: lens for bloom; hit and water for the tone
		// map's splats, milestone G3, whose strengths are in screenEffects).
		bool bloom = false;
		float bloomExposure = 1;
		float bloomThreshold = 0.005f;
		float bloomMultiplier = 0;
		uint32_t lensDirtTexture = 0;
		float lensDirtGlare = 0;  // how much the lens dirt shows: Renderer::sunGlare
		// The plain sky's glow over the world (ShadingSettings::skyGlowOnWorld):
		// false keeps the sky out of the bloom, so its blue haze no longer
		// washes over what stands in front of it (its own glow stays on it).
		bool skyGlowOnWorld = false;
		uint32_t hitDirtTexture = 0;
		uint32_t waterDirtTexture = 0;

		// Milestone 17: the renderer's ssao switch (GL's HBAO pass) and the
		// view distance its AO fades out at ((squareSize / 2) * 16); the
		// SSR setting (the lit shader's c_SSR).
		bool ssao = true;
		float aoViewDistance = 128;
		bool ssr = true;
		// O17: water's, glass's and ice's reflections worked out at half
		// size in a pass of their own (the setting "Half size"); off, each
		// pixel's own, as before.
		bool ssrHalf = true;
		// O17 (2026-12-01): those half-size rays march last frame's depth
		// as a pyramid (Hi-Z), skipping open space a cell at a time; off,
		// in steps as before. The setting "Rays".
		bool ssrHiz = true;

		// Milestone 18: under water (`underWater` above), GL's shading
		// settings for the darkening (used as GL uses them, unconverted).
		glm::vec3 underWaterColor = glm::vec3(0, 17, 25) / 255.f;
		float underwaterDarkenStrength = 0.94f;
		float underwaterDarkenDistance = 29;
		float fogGradientUnderWater = 1.9f;

		// 18-parity: the animation. `animationTime` is seconds since start
		// (GL's timeGrass, for the sway, the waves and the underwater warp;
		// GL takes it from std::clock, which is wall time only on Windows);
		// `waterMove` GL's u_waterMove (the renderer's waterTimer). The
		// water's textures (wgpu2d ids): waterDUDV, its normal map, caustics.
		float animationTime = 0;
		float waterMove = 0;
		// The waves' clock: seconds, wrapped every waveTimePeriod so the
		// float stays exact; every wave's rate is a whole number of turns in
		// that time (chunkFaces.wgsl's waveRate), so the wrap does not show.
		float waveTime = 0;
		// The rings on the water (waterRipples), two vectors each: its
		// middle from the camera and its age in seconds; then its
		// strength, its life in seconds, its first radius in blocks and 1
		// for a splash.
		glm::vec4 ripples[64] = {};
		int rippleCount = 0;
		uint32_t dudvTexture = 0;
		uint32_t dudvNormalTexture = 0;
		uint32_t causticsTexture = 0;
	};

	constexpr double waveTimePeriod = 1024.0;

	// Records the world's opaque pass for this frame and prepares the
	// transparent ones (renderTransparent records them): clears the
	// G-buffer (GL's fboMain: HDR color, positions with the roughness in
	// their alpha, normals, bloom) and depth, lit by `lighting`, draws the opaque faces of `visibleChunks` (the
	// renderer's frustum-culled list, sorted far to near) and the dropped
	// block cubes into it, then, later, their transparent faces blended back
	// to front. With `depthPrepass` (the renderer's zprepass) the faces go
	// through a depth-only pass first and are shaded where depth is Equal.
	// With `waterPeel` (GL's waterType 1) water shows what is under it
	// through a depth peel; without it, water is plain see-through.
	// `waterColor` is GL's u_waterColor, in linear space. Call inside an open
	// frame, before the 2D layer draws.
	void render(Camera &camera, const std::vector<Chunk *> &visibleChunks,
		const std::vector<BlockCube> &blockCubes, const glm::vec3 &waterColor, bool waterPeel,
		bool depthPrepass, const Lighting &lighting);

	// Milestone 16: the auto exposure's input. The HDR color averaged to
	// one texel (GL's last mip of fboMain.color), linear. A reading takes a
	// few frames to come back; true, with the color, once for each one, so
	// the renderer updates averageLuminosity only when there is a new one,
	// as GL does when its pixel buffer maps.
	bool takeExposureColor(glm::vec3 &color);

	// Milestone 18: how many of the sun's full-size pixels were in front of
	// the sky, a few frames ago: what GL's sunFlareQueries count
	// (GL_SAMPLES_PASSED), for the lens flare.
	int sunVisibleSamples();

	// Milestone 11's debug views of the G-buffer, for ImGui: view `view`
	// (0 to gBufferViewCountTotal() - 1, named by gBufferViewName) as a
	// wgpu2d texture id, or 0 before its first frame. Asking is what makes
	// the next frame draw it, so a closed ImGui header costs nothing. Rows
	// are top first (ImGui's default uvs).
	uint32_t gBufferPreview(int view);
	const char *gBufferViewName(int view);
	int gBufferViewCountTotal();

	// The block-breaking crack over a block's faces (Renderer::renderDecal):
	// `faces` in the chunk face format, `crackFrame` 0-10, `crackTexture` a
	// wgpu2d texture id. Draws at once, after the world, on its depth. Call
	// after render in the same frame (it reuses its camera).
	void renderDecal(const std::vector<int> &faces, int crackFrame, unsigned int crackTexture);

	// Line segments, two camera-relative points each (GyzmosRenderer's cubes
	// and lines). Draws at once, after the world, on its depth.
	void renderLines(const std::vector<glm::vec3> &points);

	// ---- Roadmap G0: the grass bench's measuring -------------------------

	// GPU time per pass, from timestamp queries (the TimestampQuery
	// feature). Off by default; on, each timed frame writes two timestamps
	// per pass. gpuTimingAvailable is false before the first frame and on an
	// adapter without the feature.
	void setGpuTiming(bool on);
	bool gpuTimingAvailable();
	// The passes' times, by group ("shadow 0", "sky", "opaque", "grass",
	// "entities", "transparent", "post", ...: a group's passes summed in a
	// frame), in the order first seen, and "frame": the first timed pass's
	// start to the last's end. A pass's time is what it adds to the frame:
	// from the later of its start and the latest end of the passes recorded
	// before it, to its end (a tiled GPU starts a pass's vertex stage long
	// before the pass before it is done). Over the last `window` readings (at most
	// 120): the mean, the spread (the standard deviation of a reading) and
	// how many there were. The last reading alone in `last`.
	struct GpuPassTime
	{
		const char *name = nullptr;
		double last = 0, mean = 0, spread = 0;
		int samples = 0;
	};
	std::vector<GpuPassTime> gpuPassTimes(int window = 120);
	// Forgets every reading, so the next means are of what is drawn now.
	void resetGpuTimes();
	// A CPU time, in ms, kept with the GPU passes' while timing is on (the
	// same means and spreads, listed under its name). The name must outlive
	// the run (a literal, as these).
	constexpr const char *cpuGrassCells = "cpu grass cells"; // Renderer: the grass cells gathered and sorted
	constexpr const char *cpuWorldRender = "cpu world render"; // wgpuWorld::render, recording the frame
	void addCpuTime(const char *name, double ms);
	// How many readings have come back since the start.
	uint64_t gpuTimingReadings();
	// Nanoseconds per timestamp tick, as checked against the CPU's clock
	// over the run so far (1 is what WebGPU promises).
	double gpuTimestampNsPerTick();

	// The grass (blades, the card bush, shells) in a render pass of its own
	// after the opaque pass, loading what that left, so that its GPU time
	// is read alone. The pass is there even with no grass to draw, so its
	// cost without grass can be read too.
	void setGrassOwnPass(bool on);
	// Roadmap G1: which grass techniques are drawn, each on its own. The
	// bands are bits, 1 near, 2 middle, 4 far (grassBandStart's last two,
	// grassBandBit); in a band
	// with both, the bush and the blades are both drawn. The defaults are
	// the game's: the bush in every band when it is loaded, the blades
	// wherever it is not. The rest are chunkFaces.wgsl's grassSwitch* bits.
	struct GrassTechniques
	{
		uint32_t bushBands = 7;
		int bladeBands = -1;     // -1: wherever the bush is not drawn
		bool groundTint = true;  // the ground under grass in the roots' colour (grassGroundTint)
		bool rootFade = true;    // the cards' feet in the roots' colour (grassRootFade)
		bool groundShade = true; // the dithered shade under the blades (bladeGroundShaded)
		bool tuftJitter = true;  // tufts off the block's middle and wider (sprite and bush alike)
		bool farCards = true;    // the chunks' tall-grass sprites (faceVertex)
		bool farRecolour = true; // the far green sprites brought to the bush's colour (farGrassColour)
		// Roadmap P2: a chunk wholly past the far cards' end (or every chunk,
		// with farCards off) is drawn without its tufts, the last faces of
		// its range, instead of launching them only to collapse them. Off
		// draws them all, for the before-and-after.
		bool trimFarTufts = true;
		// Roadmap P5: a bare top's copies fewer and wider far out
		// (grassWideFrom). Off draws sixteen at every distance.
		bool wideCopies = true;
		// The grass's shadows: the near bush and blades in the nearest
		// cascade, and the chunks' tufts (the far cards, the last faces of
		// a chunk's range) in every cascade. Off, the cascades draw neither.
		bool grassShadows = true;
		// Roadmap F6: the wind on the grass (the blades' gusts and flutter,
		// the near bush's and far cards' waves). Off stands it still and
		// skips the sums.
		bool sway = true;
		// Roadmap G3: the generated blades as curves (a Bezier each), many to
		// a block, grouped in clumps that share a lean and a height, fewer and
		// wider with distance, with a normal rounded across the blade. Only
		// where the blades are drawn (bladeBands).
		bool curvedBlades = false;
		// Roadmap M0: the bush's path draws the low-poly mesh clump
		// (setGrassLowPolyClump) instead of the card clump, when it is loaded.
		bool lowPolyClump = false;
		// Roadmap M1: a generated blade's colour from a dark root to a light
		// tip, a hue of its own per clump, and a share of dry blades, from
		// the sprite's mean colour (grass.wgsl's bladeColour). Off: the
		// sprite's texel, as before.
		bool bladeColour = true;
		// Roadmap M2: the curved blades in kinds drawn in Blender (broad,
		// fine, curling, blunt, spear, seed-head stalk), a mix in each clump
		// (grass.wgsl's bladeShapeTable, generated by
		// tools/blender/blade_profiles.py). Off: every curved blade G3's.
		bool bladeShapes = true;
		// Roadmap M3: the sun through the curved blades (a glow toward the
		// sun, most at the thin tips) and a narrow sheen along each from its
		// rounded normal (grass.wgsl's bladeLight). Off: lit as M2 left them.
		bool bladeLight = true;
		// Roadmap M5: the shade on the ground under the grass follows the
		// curved blades' clumps, darkest under a clump's middle, in whole
		// texels with no pattern (grass.wgsl's bladeGroundShadeOf). Off:
		// the 4x4 dither's checkerboard. Only where groundShade is on.
		bool clumpShade = true;
		// Roadmap M6: flowers and seed heads among the grass (small models
		// from tools/blender/build_flowers.py, grass.wgsl's flowerVertex),
		// a few a block at most, in patches, thinning out with distance.
		// Wherever the grass's cells are drawn (any grass style). Off: none.
		bool flowers = true;
		// Roadmap M7: the far grass (the chunks' tufts past the blades'
		// reach) as cards pictured from the curved blades themselves
		// (tools/blender/build_far_cards.py; chunkFaces.wgsl's faceVertex),
		// with each tuft's own colour, so no change is seen where the
		// blades take over. Only with curvedBlades. Off: the tall-grass
		// sprite on grassBushFar.glb, recoloured (farRecolour).
		bool bladeCards = true;
		// Roadmap M8, the bands: a tuft's curved blades give way to the far
		// cards from bandFrom to bandTo blocks from the camera, a texel at a
		// time, and the tufts' blades are not drawn in the bands that start
		// past bandTo (grassBandStart). In blocks, not shares of the reach:
		// a card's texel (25.6 a block) is about a pixel 30 blocks away at
		// 1920x1080, and nearer it is seen to be coarser than the blades.
		// Never later than the old hand-over (0.62 to 0.95 of the reach), so
		// at reach 24 nothing changes. The bare tops' short grass, which has
		// no card, keeps its blades out to the reach. Only with
		// curvedBlades. Off: blades for every tuft out to the old hand-over.
		bool bands = true;
		float bandFrom = 24.f;
		float bandTo = 29.5f;
		// A cell's curved blades: the nearest band's count at every distance
		// (grass.wgsl's curvedCount, grassSwitchSteadyBlades), so none grows
		// in as the camera comes closer. Off: fewer with distance, the
		// bands' grassCurved* counts, faster but seen as grass growing in
		// front of the player. Only with curvedBlades.
		bool steadyBlades = true;
		// Past the blades' reach, the grass tops painted with what the curved
		// blades look like from afar (grass.wgsl's farPaintColour), out to
		// the view distance, so from up high the grass has no edge. No
		// geometry. Only with curvedBlades.
		bool farPaint = true;
		// The turf: shells on the chunks' grass tops from where the blades
		// give way out to the horizon, as tall as the blades (grass.wgsl's
		// vs_turf). It takes the far cards' place (setGrassTechniques turns
		// farCards off) and the paint's (the ground under it keeps the
		// roots' colour). Only with curvedBlades.
		bool turf = true;
		// Fewer turf layers far off (2026-11-30): four in a chunk nearer
		// than 48 blocks, two to 96, one past (wgpuWorld's turfTier), where
		// the strands are under a pixel. Seen across a slope or a meadow
		// from up high every layer is shaded, about 2.5 ms each (roadmap
		// O16). Off: four everywhere, as before.
		bool turfThin = true;
		// The most strands a far turf layer's walk looks at (2026-12-01): in
		// a chunk on two layers or one (grass.wgsl's turfStepsHere). 6 is
		// the old walk, as near.
		int farTurfSteps = 2;
		// The far cards' thick pictures (32 blades a tuft, not 16) and their
		// colour matched to the curved blades' (2026-12-01; grass.wgsl's
		// bladeCardThick and bladeCardMatched). Off: the old pictures, in
		// their own colour.
		bool farCardThick = true;
		bool farCardMatched = true;
		// The ground under the grass darkened less as the eye is higher above
		// it (2026-12-01; grass.wgsl's groundShadeKept): all of its shade and
		// roots' colour within 3 blocks, none past 12. From up high the
		// blades' area read as a dark circle round the player. Off: darkened
		// from every height, as before.
		bool groundFade = true;
		// Not the grass's own, but here for the bench: the PSX look's cells
		// each the average of the screen pixels under them (post.wgsl's
		// psxCellAverage), Karis-weighted so a bright speck does not light
		// the whole cell. Off: the one pixel in the cell's middle, which
		// shimmers on anything thinner than a cell (the far turf's strands,
		// the far flowers). No change without the PSX look.
		bool psxAverage = true;
		// Also here for the bench: temporal anti-aliasing (taa.wgsl), the
		// projection jittered a fraction of a pixel each frame and each
		// pixel blended with its history, reprojected by the camera's
		// motion and clipped to the colours around it. Skipped with the
		// PSX look (psxAverage does its job there).
		bool taa = true;
		// Also here for the bench: depth of field (dof.wgsl), focused on
		// the crosshair's depth (at most 32 blocks), the far field only,
		// gathered at half size and blended over the HDR color after the
		// TAA; the hand and held item (nearer than 1.5 blocks) never blurred.
		bool dof = true;
	};
	void setGrassTechniques(const GrassTechniques &techniques);
	// The share of the near bush's cards kept in the far band (1 keeps
	// every card everywhere; the Grass detail setting's, or
	// OURCRAFT_GRASS_BUSH_KEEP at the start).
	void setGrassBushKeepFar(float share);
	// The far grass cards (the chunks' tall-grass faces) fade out from
	// `fadeStart` to `gone` blocks from the camera, a texel at a time, and
	// are not drawn past it, in the shadow maps too. `gone` 0 keeps them
	// all (OURCRAFT_GRASS_FAR=start,end overrides it).
	void setGrassFarCards(float fadeStart, float gone);
	// The far cards' current fade, start and end in blocks (setGrassFarCards
	// or OURCRAFT_GRASS_FAR), for the Grass bench's sliders.
	glm::vec2 grassFarCardsFade();

	// Live tuning of the far cards and the tufts' blades they take over from
	// (2026-12-01, the Grass bench's "Far cards" section). The defaults draw
	// what the game draws without it. Biomes: 0 green, 1 dry (yellow), 2
	// snowy, as grass.wgsl's bladeCardBiome.
	struct FarCardTune
	{
		// The far cards' colour, on top of the matched one (Far card colour):
		// brightness and saturation, 1 as it is.
		float brightness[3] = {1.f, 1.f, 1.f};
		float saturation[3] = {1.f, 1.f, 1.f};
		// How much of the sun the far cards take: 1 as a sun-facing blade
		// (farCardNormal, as before), 0 none, only the sky's light.
		float light = 1.f;
		// The hand-over on tall grass, in blocks: where the far cards come
		// in, and where the tufts' blades (and near bush) go. Off: both at
		// once, where they always were (0.62 to 0.95 of the reach, or the
		// Grass bands' 24 to 29.5).
		bool handOver = false;
		float cardsFrom = 30.f, cardsTo = 46.f;
		float bladesFrom = 30.f, bladesTo = 46.f;
		// Each tuft's hand-over moved by up to this many blocks nearer or
		// farther (its own hash), so the cards and blades mix, not a line.
		float spread = 0.f;
		// Where the far cards fade out (they and the turf under them), in
		// blocks. Off: setGrassFarCards's.
		bool fadeOut = false;
		float fadeFrom = 47.f, fadeTo = 67.f;
		// The tufts' blades kept, a share of them, per biome.
		float bladeDensity[3] = {1.f, 1.f, 1.f};
		// Cards drawn a tuft (no more than the model's, farCardsLoaded), and
		// their width and height.
		int cards = 3;
		float width = 1.f, height = 1.f;
	};
	FarCardTune &farCardTune();
	// The crossed cards in the loaded far-card model (grassFarCards.glb).
	int farCardsLoaded();

	// What the grass drew in the last frame: the cells in view (tufts and
	// bare tops), the instances and triangles the vertex stage makes
	// (copies a tuft drops are left out; the counts before the distance cut
	// in the vertex stage), and, while counting is on, its fragments a few
	// frames ago: every fragment the alpha cut leaves (each layer of
	// overdraw), and those on top (where the grass is what is seen). The
	// fragments are counted by drawing the grass again in a pass of its own
	// ("grass count"), so the count costs time there, not in the grass's
	// own passes.
	struct GrassCounts
	{
		uint64_t tuftCells = 0, bareCells = 0;
		uint64_t instances = 0;
		uint64_t triangles = 0;
		uint64_t draws = 0;
		bool fragmentsCounted = false;
		uint32_t fragmentsShaded = 0, fragmentsOnTop = 0;
	};
	GrassCounts grassCounts();

	// The last frame's scene, what the times depend on besides the grass:
	// the chunks drawn and their opaque faces, those of half-detail chunks
	// among them, and the far tufts' faces left out of the draws (roadmap
	// P2; the camera's pass only).
	struct SceneCounts
	{
		uint64_t visibleChunks = 0;
		uint64_t opaqueFaces = 0;
		uint64_t halfDetailFaces = 0;
		uint64_t tuftFacesTrimmed = 0;
		// The sun's cascades, near to far: the faces in their last drawing
		// (the far one is redrawn only now and then).
		uint64_t shadowFaces[3] = {};
		// Roadmap F2: the world's targets, the render scale's share of the
		// surface.
		int worldWidth = 0, worldHeight = 0;
	};
	SceneCounts sceneCounts();
	void setGrassFragmentCounting(bool on);

	// Milestone 20: rebuilds every pipeline from the WGSL files on disk
	// (Renderer::reloadShaders: the R key, or a shading setting that GL
	// recompiles for). All or nothing: if any file fails to compile or a
	// pipeline is rejected, the previous shaders stay. False then, or before
	// the first frame.
	bool reloadShaders();

	// Releases every GPU object. Call before wgpuWindow::shutdown.
	void shutdown();
}
