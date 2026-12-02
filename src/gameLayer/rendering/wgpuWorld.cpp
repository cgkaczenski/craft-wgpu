
// The WebGPU world renderer. See include/gameLayer/rendering/wgpuWorld.h.
//
// Milestone 5 brought the depth texture, the 0..1 projection and the world
// pass that runs before the 2D layer. Milestone 6 adds the chunks:
//   - a face arena: one vertex buffer holding every chunk's opaque faces, a
//     contiguous range per chunk, read with instance step mode (one instance
//     per face) -- BigGpuBuffer's idea, which the GL path has switched off;
//   - the corner table as a read-only storage buffer the vertex shader
//     indexes, as OpenGL's u_vertexData;
//   - one draw per visible chunk, with firstInstance pointing at its range.
// Milestone 7 textures them without bindless:
//   - the UV table beside the corner table, both storage buffers;
//   - one 128x128 texture_2d_array, a layer per distinct block texture, filled
//     and mipmapped by blockTextures.wgsl from the loader's wgpu2d textures;
//   - a slot -> layer table, the loader's texture slots to array layers.
// Milestone 8 draws the visible chunks with indirect draws, as GL's
// glMultiDrawElementsIndirect: one 16-byte argument record per chunk, built
// from the culled list and written to an indirect buffer each frame, then one
// multiDrawIndirect (or a loop of drawIndirect). OURCRAFT_WORLD_DRAWS=
// direct|indirect|multi picks the path, for comparing them.
// Milestone 9 adds the transparent faces (water, ice, glass) and GL's water
// depth peel, after the opaque pass:
//   copy depth -> peel depth; water-only depth pass into the peel depth (it
//   now holds the nearest water surface); peel pass: transparent faces beyond
//   that surface; copy color and depth; final pass: every transparent face,
//   blended, water reading the copies (what is under it, and how deep).
// Transparent faces live in the same arena, a second range per chunk.
// Milestone 10a adds the dropped block items (instanced cubes in the opaque
// pass), the block-breaking crack decal and GyzmosRenderer's lines (the
// block-selection outline), each in a pass of its own after the world.

#include <frameTrace.h>
#include "rendering/wgpuWorld.h"
#include "rendering/camera.h"
#include "chunk.h"
#include "rendering/frustumCulling.h"
#include "gameLayer.h" // platform::getRefreshRate, for the frame pacing line

#include <render/wgpuFrame.h>
#include <render/wgpu2d.h>
#include <render/wgpuContext.h> // the frame capture, for the pass dump's final image
#include <webgpu/webgpu.hpp>
#include <stb_image_write/stb_image_write.h>
#include <stb_image/stb_image.h>

#include <glm/glm.hpp>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <atomic>
#include <array>
#include <chrono>
#include <initializer_list>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <sstream>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <map>
#include <unordered_map>

using namespace wgpu;
using namespace render; // wgpu2d's device, queue and frame

namespace wgpuWorld
{

namespace
{
	// O2: which texture slots span several blocks (textureSlotSpansBlocks).
	std::atomic<const std::vector<uint8_t> *> spannedSlots{nullptr};
	// O15: which texture slots are fully opaque in every layer they use
	// (buildBlockTextures, read back once at load), so a block face with one
	// can go into the shadow maps without the alpha test.
	std::atomic<const std::vector<uint8_t> *> solidSlots{nullptr};
	// Must match the WGSL Uniforms struct in world.wgsl, member for member:
	// every member is 16-byte aligned, so there is no padding.
	struct Uniforms
	{
		glm::mat4 viewProjection;
		glm::ivec4 positionInt;
		glm::vec4 positionFloat;
		glm::vec4 waterColor;    // rgb, linear (GL's u_waterColor)
		glm::vec4 planes;        // x near, y far, z crack frame, w exposure
		glm::mat4 view;          // Camera::getViewMatrix, for G-buffer positions
		glm::vec4 sunDirection;  // xyz toward the sun or moon; w GL's u_baseAmbientExtra
		glm::vec4 sunLightColor; // rgb, w how much leaves' sides catch the sun
		glm::vec4 ambientColor;  // rgb
		glm::ivec4 lightParams;  // x sky light intensity, y point lights, z shadows setting, w SSR
		glm::mat4 shadowMatrices[3]; // camera-relative to each cascade's clip space, 0..1 deep
		glm::vec4 fogParams;         // x fog distance, y near fog gradient, z underwater, w rain (G1)
		glm::mat4 projection;        // view to clip space, for the reflections (milestone 17)
		glm::vec4 underWaterColor;   // rgb the color, w darken strength (milestone 18)
		glm::vec4 underWaterParams;  // x darken distance, y fog gradient under water
		glm::vec4 animation;         // x seconds (GL's u_timeGrass), y GL's u_waterMove (18-parity)
		glm::vec4 weatherFog;        // rgb the weather's fog's colour (linear), w how much
		glm::vec4 psx;               // x 1 for the PSX look, yz its grid (pixels across and down), w 1 to warp the textures
		glm::vec4 indoors;           // x how far indoors the camera is, 0..1 (the weather's fog)
		glm::vec4 heldLight;         // the held light: x its level (0 none), y reach, z bands, w dithered share
		glm::vec4 wet;               // x how wet the ground is, y how hard it rains now (the puddles' rings)
		glm::vec4 grass;             // x the blades' reach (0 off), y the wind, z the density, w a clump's blades (vs_blade)
		glm::vec4 bush;              // x the near bush's first corner row, y its quads (vs_bush); y 0 keeps the blades. z the share of its cards kept in the far band (bushCardGone; far grass stays the sprite). w 1 when the atlas UVs are loaded
		glm::vec4 horizonFog;        // x where the world has gone into the sky, y where the fog starts (blocks)
		glm::vec4 skyZenith;         // rgb the sky straight up, as sky.wgsl draws it (the water mirrors it)
		glm::vec4 skyHorizon;        // rgb what the sky gains toward the horizon
		glm::vec4 lightDebug;        // x the part of the light shown alone, y the diffuse model, zw roughness and metallic for all (below 0: their own)
		glm::vec4 shellShape;        // shells (vs_shell): x layers (0 off), y length, z distance attenuation, w reach
		glm::vec4 shellStrands;      // x density, y thickness, z and w the least and most of a strand's height
		glm::vec4 shellPush;         // xyz the direction the layers are pushed, w the curvature
		glm::vec4 shellColour;       // rgb linear, w 1 for the layer view
		glm::vec4 shellShade;        // x the occlusion's attenuation, y its bias, z the push's strength
		glm::vec4 ripples[64];       // the rings on the water, two each (Lighting's ripples); animation.w how many
		glm::vec4 grassFar;          // the far grass cards (faceVertex): x where they start fading, y where they are gone, in blocks; y 0 keeps them all; z the far tuft's first row, w the blade cards' (M7, 0 none)
		glm::vec4 grassSwitches;     // roadmap G1: x the grass techniques' switches as bits (chunkFaces.wgsl's grassSwitch*); yz the bush model's middle (M0); w the blade cards' faces (M7)
		glm::vec4 flowerSetup;       // roadmap M6: x the flower kinds loaded (0 none), y the most quads of any kind; z the far turf walk's most steps (O16); w the far cards' options as bits
		glm::vec4 flowerKinds[4];    // roadmap M6: each kind's x first corner row, y quads, z height in blocks
		glm::mat4 farShadowBefore;   // the far cascade's map before its last redraw, as shadowMatrices (farShadow)
		glm::vec4 farShadow;         // x how far the far shadows are from that map to the new one, 0..1 (1: the new one alone); y where the middle cascade ends, z its blend (blocks)
		glm::vec4 grassBands;        // roadmap M8: x, y where a tuft's blades start and finish giving way to the far cards, shares of the reach (y 0: the old 0.62 to 0.95)
		glm::mat4 lastFrameView;       // this frame's view space to last frame's (the reflections' rays, 2026-11-30)
		glm::mat4 lastFrameProjection; // last frame's projection, as it drew (its jitter too)
		glm::vec4 farCardTune[5];    // FarCardTune (2026-12-01): world.wgsl's farCardTune
	};
	static_assert(sizeof(Uniforms) == 2272, "uniform layout must match world.wgsl");

	// The PSX look's lines down the screen: the PlayStation's usual 240.
	constexpr float psxLines = 240.f;

	// Milestone 17: hbao.wgsl's HbaoUniforms.
	struct HbaoUniforms
	{
		glm::mat4 view;       // world normals to view space
		glm::mat4 projection; // view to clip space
		glm::vec4 params;     // x the view distance the AO fades out at, y z the horizon fog's end and start
		glm::vec4 fog;        // x how much of the weather's fog, y where it is whole
	};
	static_assert(sizeof(HbaoUniforms) == 160, "must match hbao.wgsl's HbaoUniforms");

	// taa.wgsl's TaaUniforms (2026-11-25).
	struct TaaUniforms
	{
		glm::mat4 reproject; // this frame's NDC to last frame's clip space, both unjittered
		glm::vec4 params;    // x this frame's share, y exposure, z 1: history valid, w the clip's reach
		glm::vec4 sharpen;   // x how much the copy sharpens
		glm::vec4 still;     // x a still pixel's share (0 off), y z near and far planes, w 1: still pixels may gather
	};
	static_assert(sizeof(TaaUniforms) == 112, "must match taa.wgsl's TaaUniforms");

	// dof.wgsl's DofUniforms (2026-11-25).
	struct DofUniforms
	{
		glm::vec4 planes; // near, far, seconds since the last frame, farthest focus
		glm::vec4 shape;  // widest blur (half-size px), nearest focus, never blurred nearer than, 1: snap the focus
		glm::vec4 size;   // half size, full size
		glm::vec4 ramp;   // far sharp to (share of the focus), at least so many blocks past it, fully blurred at (times that), the focus's time (s)
		glm::vec4 judge;  // x 1: the blur judged by the TAA's smoothed depth
	};
	static_assert(sizeof(DofUniforms) == 80, "must match dof.wgsl's DofUniforms");

	// Milestone 14: sky.wgsl's SkyUniforms and BakeParams.
	struct SkyUniforms
	{
		glm::mat4 inverseViewProjection; // a pixel back to its direction
		glm::vec4 weights;               // day, twilight, night
		glm::mat4 sunMatrix;             // SunRenderer's, GL clip space
		glm::mat4 moonMatrix;
		glm::vec4 sunParams;             // x twilight, y color multiplier
		glm::vec4 moonParams;
		glm::vec4 raySunParams;          // the same for the god rays' copies (milestone 18)
		glm::vec4 rayMoonParams;
		glm::vec4 weather;               // x overcast, y how much darker the grey (milestone G1)
		glm::vec4 weatherFog;            // rgb the weather's fog's colour, w how much: the sky goes to it
	};
	static_assert(sizeof(SkyUniforms) == 304, "must match sky.wgsl's SkyUniforms");

	// Milestone G1b: precipitation.wgsl's PrecipitationUniforms.
	struct PrecipitationUniforms
	{
		glm::mat4 viewProjection; // rotation only, as the world's
		glm::vec4 origin;         // xz column (0, 0) from the camera, y camera height, w reach
		glm::ivec4 corner;        // xy column (0, 0)'s world block, z columns per side
		glm::vec4 params;         // x intensity, y seconds, z brightness, w wind
		glm::vec4 held;           // the held light, as Uniforms::heldLight
	};
	static_assert(sizeof(PrecipitationUniforms) == 128, "must match precipitation.wgsl");

	// The snow on the ground: snow.wgsl's SnowUniforms.
	struct SnowUniforms
	{
		glm::ivec4 corner; // xy column (0, 0)'s world block, z columns per side, w cells to a block
		glm::vec4 params;  // x where the snow has thinned to nothing, y the tracks' blocks, z their texels
	};
	static_assert(sizeof(SnowUniforms) == 32, "must match snow.wgsl");

	// Weather particles: weather.wgsl's WeatherUniforms.
	struct WeatherUniforms
	{
		glm::mat4 viewProjection; // rotation only, as the world's
		glm::vec4 camera;         // xyz the camera from the anchor, w the frame's seconds
		glm::vec4 shift;          // xyz the anchor's step, w 1 to scatter the pool
		glm::vec4 box;            // x half width, y reach up and down, z drawn, w pool size
		glm::ivec4 corner;        // xy column (0, 0) from the anchor, z columns per side, w frame
		glm::vec4 params;         // x intensity, y seconds, z brightness, w the anchor's world y
		glm::vec4 wind;           // x the rain's lean
		glm::vec4 held;           // the held light, as Uniforms::heldLight
		glm::vec4 psx;            // x 1 in the PSX look, y the quads drawn per particle
		glm::vec4 pixels;         // xy pixels across and down, zw the projection's x and y scale
	};
	static_assert(sizeof(WeatherUniforms) == 208, "must match weather.wgsl");

	// The pool: weather.wgsl's Particle is two vec4s.
	constexpr uint32_t weatherPoolSize = 16384;
	// Quads per particle: the drop, flake or crown, and a landed raindrop's
	// three droplets.
	constexpr uint32_t weatherQuadsPerParticle = 4;
	constexpr uint64_t weatherParticleBytes = 32;

	// Milestone 18: godRays.wgsl's RayUniforms and underwater.wgsl's WarpUniforms.
	struct RayUniforms
	{
		glm::vec4 center; // xy the sun on screen, GL's texture coordinates
	};
	struct WarpUniforms
	{
		glm::vec4 color;  // rgb the underwater color
		glm::vec4 params; // x time
	};

	struct SkyBakeParams
	{
		glm::vec4 lightPos;
		glm::vec4 color1;
		glm::vec4 color2;
		glm::vec4 groundColor; // w: g
		glm::uvec4 flags;      // x: use the ground color
	};
	static_assert(sizeof(SkyBakeParams) == 80, "must match sky.wgsl's BakeParams");

	// Milestone 15: post.wgsl's PostUniforms.
	struct PostUniforms
	{
		glm::vec4 grade; // exposure, saturation, vibrance, gamma
		glm::vec4 boost; // shadow boost, highlight boost, vignette
		glm::vec4 lift;
		glm::vec4 gain;
		glm::ivec4 mode; // x tone mapper
		// Milestone G2, the screen effects (postModifiers::PostLook).
		glm::vec4 tint;   // rgb, amount
		glm::vec4 fade;   // rgb, amount
		glm::vec4 edges;  // rgb, amount
		glm::vec4 scene;  // blur px, radial blur, double vision offset px (xy)
		glm::vec4 look;   // x contrast, y 1: the PSX cells averaged
		// Milestone G3, the splats: blood, water drops, rain drops, time.
		glm::vec4 splat;
		// The PSX look: x 1 on, yz the grid it draws on (pixels across and down), w how far indoors.
		glm::vec4 psx;
		// Color correction (rendering/colorCorrection.h), identity when off.
		// Per channel (rgb): exposure, brightness, contrast, contrast's midpoint.
		glm::vec4 ccExposure;
		glm::vec4 ccBrightness;
		glm::vec4 ccContrast;
		glm::vec4 ccMidpoint;
		glm::vec4 balance; // the white balance's LMS scale, w 1 when not identity
		glm::vec4 colorFilter; // the color filter, already * its intensity
		// x 1: the sharpening runs, chromatic aberration, film grain (0..1
		// each), w 1: FXAA (the last pass runs for FXAA or the sharpening).
		glm::vec4 finish;
		// The sharpening by distance: near and far strength (0..2), the
		// distances (blocks) where the near one starts fading and only the
		// far one is left.
		glm::vec4 sharpen;
		// The camera's near and far planes (the depth to distance), zw unused.
		glm::vec4 planes;
		// The look after the tone mapper (colorCorrection.h's grade).
		glm::vec4 gradeCurve;  // x color boost, y density, z saturation, w 1: on
		glm::vec4 gradeToe;    // rgb per channel
		glm::vec4 gradeShoulder;
		glm::vec4 gradeLift;
		glm::vec4 gradeGamma;  // gamma's exponent
		glm::vec4 gradeGain;
		glm::vec4 shadowTint;  // rgb each range's hue push (zero brightness)
		glm::vec4 midtoneTint;
		glm::vec4 highlightTint;
		glm::vec4 gradePop[3]; // the pop colors: hue direction (xy), half width (radians), saturation added
		glm::vec4 grainTone;   // the grain by tone: shadows, midtones, highlights, size in pixels
		glm::vec4 film;        // the print film curve, halation, its reach (pixels at 1080 lines), its threshold
		glm::vec4 hueCurves[6]; // hue vs hue (radians), vs saturation, vs brightness (stops): 8 points each
		glm::vec4 hueCurvesOn; // xyz 1 where each curve is not flat
		// Seeing through the haze (gradeLook's clearColor): the depth to a
		// camera-relative position, the world's fog terms (Uniforms'), and
		// x 1 when on, y the camera's height in the world.
		glm::mat4 inverseViewProjection;
		glm::vec4 fogParams;
		glm::vec4 horizonFog;
		glm::vec4 haze;
	};
	static_assert(sizeof(PostUniforms) == 784, "must match post.wgsl's PostUniforms");

	// Milestone 16: bloom.wgsl's BloomUniforms.
	struct BloomUniforms
	{
		glm::vec4 params; // exposure, threshold, multiplier, lens dirt glare
		// x 1: the plain sky kept out of the glow (Lighting::skyGlowOnWorld
		// off), y the sky's own glow put back onto the sky alone (the blur's
		// gain over a wide even area).
		glm::vec4 sky;
	};
	static_assert(sizeof(BloomUniforms) == 32, "must match bloom.wgsl's BloomUniforms");

	// GL's three skies, each a cubemap of 128x128 faces.
	enum SkyKind { DaySky, TwilightSky, NightSky, SkyKinds };
	constexpr uint32_t skyCubeSize = 128;

	// Milestone 13: the sun's shadow cascades, GL's SunShadow sizes, nearest
	// first.
	constexpr int shadowCascades = 3;
	constexpr uint32_t shadowMapSizes[shadowCascades] = { 2048, 2048, 1024 };

	// One face: short orientation, short texture, ivec3 position.
	constexpr uint64_t faceBytes = 4 * sizeof(int);

	// The depth convention: 0..1, near at 0, Less (docs/roadmap.md).
	constexpr TextureFormat depthFormat = TextureFormat::Depth32Float;
	constexpr float depthClear = 1.0f;
	// O17's Hi-Z march: the depth pyramid's levels (chunkFaces.wgsl's
	// hizLevels): its top cells are 64 level-0 texels (256 pixels).
	constexpr int hizLevels = 7;

	// Milestone 11: fboMain's targets (docs/roadmap.md, "Render targets"),
	// in defaultShader.frag's output order, less one. WebGPU limits what a
	// pixel's color attachments may cost together (maxColorAttachmentBytes-
	// PerSample, 32 by default), and as a render target rg11b10ufloat costs
	// 8 bytes, not the 4 it stores: GL's five (8 + 8 + 8 + 8 + 1) come to
	// 33. GL's positions are RGB16F with no alpha, and here they are rgba16f,
	// so the roughness (GL's fifth target, an r8) rides in their alpha: four
	// targets, exactly 32. HDR color and bloom are rg11b10ufloat when the
	// device can render to it, else rgba16float (also 8 bytes).
	enum GBufferSlot { GColor, GPosition, GNormal, GBloom, GBufferSlots };
	const char *const gBufferSlotNames[GBufferSlots] =
		{ "world HDR color", "world positions and roughness", "world normals", "world bloom" };

	// The debug views (gbufferView.wgsl's `view`): the four targets, the
	// roughness (the positions' alpha) and the depth. The view shader's
	// bindings: the four targets, the depth, the uniforms.
	constexpr int gBufferViewCount = 6;
	constexpr int viewBindings = GBufferSlots + 2;
	const char *const gBufferViewLabels[gBufferViewCount] =
		{ "HDR color", "View-space position", "Normal", "Bloom", "Roughness", "Depth" };
	constexpr int previewWidth = 320; // the views' targets; height follows the aspect

	// The arena starts at a million faces (16 MiB) and doubles when full.
	constexpr uint64_t initialArenaFaces = 1u << 20;

	// What one indirect draw reads from the buffer: drawIndirect's four
	// u32s, in this order (WebGPU spec, GPURenderPassEncoder.drawIndirect).
	struct DrawArgs
	{
		uint32_t vertexCount;
		uint32_t instanceCount;
		uint32_t firstVertex;
		uint32_t firstInstance; // nonzero needs IndirectFirstInstance
	};
	static_assert(sizeof(DrawArgs) == 16, "indirect draw arguments are four u32s");

	// How the visible chunks are drawn.
	enum class DrawMode
	{
		Direct,   // one draw() per chunk, arguments in the call (milestone 6)
		Indirect, // one drawIndirect() per chunk, arguments from the buffer
		Multi,    // one multiDrawIndirect() for all of them
	};

	const char *drawModeName(DrawMode mode)
	{
		switch (mode)
		{
			case DrawMode::Direct: return "direct";
			case DrawMode::Indirect: return "indirect";
			case DrawMode::Multi: return "multi";
		}
		return "?";
	}

	// Frames skipped before timing starts: chunks are still loading then.
	// OURCRAFT_TIMING_WARMUP=<frames> sets it (at view 50 the world loads
	// for some thousands of frames, baking as it goes).
	const uint64_t timingWarmupFrames = []()
	{
		const char *env = std::getenv("OURCRAFT_TIMING_WARMUP");
		const long long n = env ? std::atoll(env) : 0;
		return n > 0 ? (uint64_t)n : (uint64_t)300;
	}();

	// A model or item mesh: vertices, and indices when indexed.
	struct Mesh
	{
		Buffer vertices = nullptr;
		Buffer indices = nullptr;
		IndexFormat indexFormat = IndexFormat::Undefined;
		uint32_t count = 0; // indices if indexed, else vertices
	};

	// What entities.wgsl's Model and Item read; 48 and 96 bytes.
	struct ModelGpu
	{
		glm::ivec4 positionInt;  // w: first bone
		glm::vec4 positionFloat; // w: 1 for the first-person hand
		glm::vec4 colorAndLight; // rgb: linear tint; w: the packed light
	};
	static_assert(sizeof(ModelGpu) == 48, "must match entities.wgsl's Model");

	struct ItemGpu
	{
		glm::mat4 model;
		glm::ivec4 positionInt;  // w: 1 for the held item
		glm::vec4 positionFloat; // w: the light as baked (sky << 4 | block)
	};
	static_assert(sizeof(ItemGpu) == 96, "must match entities.wgsl's Item");

	struct ChunkRange
	{
		uint32_t firstFace = 0;
		uint32_t faceCount = 0;
		// Roadmap P2: the tufts (the far grass cards) at the end of the
		// range, which a chunk past their end draws without.
		uint32_t tuftFaces = 0;
		// O15: the faces at the start of the range that the shadow maps
		// draw with no fragment stage (setChunkFaces puts them first): block
		// faces whose texture has no clear texel, so the alpha test can't
		// discard any of them.
		uint32_t solidFaces = 0;
		// O15: the lowest and highest y its faces reach, with a block's
		// margin (setChunkFaces), for culling the shadow casters by what is
		// in the column rather than the whole of it. Only the opaque ranges
		// (w.chunks) set them.
		float minY = 0;
		float maxY = CHUNK_HEIGHT + 1;
	};

	struct World
	{
		bool initialized = false;
		bool failed = false; // creation failed once; don't retry every frame

		RenderPipeline pipeline = nullptr;
		PipelineLayout pipelineLayout = nullptr;
		BindGroupLayout bindGroupLayout = nullptr;

		// Transparency: the water depth pass, the peel, and the final pass with
		// and without the peel's information (GL's waterType 1 and 0).
		RenderPipeline waterDepthPipeline = nullptr;
		RenderPipeline peelPipeline = nullptr;
		RenderPipeline finalPeelPipeline = nullptr;
		RenderPipeline finalPlainPipeline = nullptr;
		PipelineLayout transparentPipelineLayout = nullptr;
		BindGroupLayout peelBindGroupLayout = nullptr;
		BindGroup peelBindGroup = nullptr; // the two copies below; remade with them

		// O17: the transparent surfaces' reflections at half size. The
		// reflection pass draws the transparent faces into these (each
		// texel the nearest water or glass face's reflection and its view
		// depth); the peel and final passes read them as group 2.
		RenderPipeline reflectionPipeline = nullptr;
		PipelineLayout blendPipelineLayout = nullptr; // groups 0, 1 and the reflections
		BindGroupLayout reflectionBindGroupLayout = nullptr;
		BindGroup reflectionBindGroup = nullptr;
		Texture reflectionColorTexture = nullptr; // rgb what is mirrored, a how much (0 none)
		Texture reflectionDistanceTexture = nullptr; // the face's view depth, 0 where none
		Texture reflectionDepthTexture = nullptr; // the half-size depth the pass tests against
		TextureView reflectionColorView = nullptr;
		TextureView reflectionDistanceView = nullptr;
		TextureView reflectionDepthView = nullptr;
		int reflectionWidth = 0, reflectionHeight = 0;
		bool frameHalfReflections = false; // this frame's setting (lightParams.w 2)
		// Last frame's view depth at half size, what the reflection pass's
		// rays march (group 2 of that pass): a quarter of the texels, 2
		// bytes each, against the positions' 8.
		RenderPipeline lastHalfDepthPipeline = nullptr;
		BindGroup positionSourceGroup = nullptr; // the positions, read by it
		Texture lastHalfDepthTexture = nullptr;
		TextureView lastHalfDepthView = nullptr;
		BindGroupLayout reflectionSourceBindGroupLayout = nullptr;
		BindGroup reflectionSourceBindGroup = nullptr;
		PipelineLayout reflectionPipelineLayout = nullptr;
		// O17's Hi-Z march (2026-12-01): the reflection pass with passMode 4,
		// its rays walking this frame's depth (after the peel: without the
		// nearest water) as a pyramid of nearest depths (hiz.wgsl; binding
		// 4 of its group 2) instead of last frame's half-size depth. Level
		// 0 is a quarter of the screen each way, padded to a multiple of 64
		// (far past the screen) so that each level is exactly half the last.
		RenderPipeline reflectionHizPipeline = nullptr;
		RenderPipeline hizFirstPipeline = nullptr;
		RenderPipeline hizDownPipeline = nullptr;
		PipelineLayout hizPipelineLayout = nullptr;
		BindGroupLayout hizBindGroupLayout = nullptr; // the depth, a finer level
		Texture hizTexture = nullptr;
		std::vector<TextureView> hizViews; // one a level, to draw into
		std::vector<BindGroup> hizGroups;  // one a level's pass each
		TextureView hizAllView = nullptr;  // every level, for the rays
		bool frameHizReflections = false;  // this frame's setting

		// Milestone 10a: dropped block cubes, the crack decal, gizmo lines.
		RenderPipeline cubePipeline = nullptr;
		RenderPipeline decalPipeline = nullptr;
		RenderPipeline linePipeline = nullptr;
		PipelineLayout cubePipelineLayout = nullptr;
		PipelineLayout decalPipelineLayout = nullptr;
		BindGroupLayout cubeBindGroupLayout = nullptr;
		BindGroupLayout decalBindGroupLayout = nullptr;

		// The entity geometry, 8 floats a vertex: the cube's 36, then the
		// block models' (setBlockCubeGeometry).
		std::vector<float> cubeGeometry;
		bool cubeGeometryDirty = false;
		Buffer cubeVertexBuffer = nullptr;
		Buffer cubeInstanceBuffer = nullptr;
		uint64_t cubeInstanceCapacity = 0; // in cubes
		BindGroup cubeBindGroup = nullptr;  // the two buffers above

		Buffer decalFaceBuffer = nullptr;
		BindGroup decalBindGroup = nullptr;
		uint32_t decalTextureId = 0;        // the texture decalBindGroup names

		// Milestone 10b: the inventory's block icons, drawn into wgpu2d
		// targets (renderBlockIcons). Made on first use.
		RenderPipeline iconPipeline = nullptr;

		// Milestone 11: the G-buffer and what reads it. `pipeline` is the
		// solid pass after the prepass (Equal, no depth writes).
		TextureFormat hdrFormat = TextureFormat::RGBA16Float;
		RenderPipeline prepassPipeline = nullptr;   // depth only, every target masked
		RenderPipeline solidLessPipeline = nullptr; // the solid pass with the prepass off
		// Grass blades (chunkFaces.wgsl's vs_blade): drawn in the opaque pass
		// after the chunks, from setGrassCells' cells.
		BindGroupLayout grassBindGroupLayout = nullptr;
		PipelineLayout bladePipelineLayout = nullptr;
		RenderPipeline bladePipeline = nullptr;        // lit, depth Less, on its own
		// With the depth prepass on: the blades' depth first, with the
		// chunks', then lit where the depth is Equal. Blades overlap each
		// other many times over, and this way a pixel is lit once (and the
		// ground under them not at all).
		RenderPipeline bladePrepassPipeline = nullptr;
		RenderPipeline bladeEqualPipeline = nullptr;
		// The blades into the nearest shadow cascade (vs_bladeShadow).
		RenderPipeline bladeShadowPipeline = nullptr;
		// The low-poly bush in place of a tuft's blades (vs_bush).
		RenderPipeline bushPipeline = nullptr;
		RenderPipeline bushPrepassPipeline = nullptr;
		RenderPipeline bushEqualPipeline = nullptr;
		RenderPipeline bushShadowPipeline = nullptr;
		int bushFirst = 0;
		uint32_t bushQuads = 0;
		// Roadmap M0: the two models the bush's path can draw, the card
		// clump (setGrassBush) and the low-poly clump (setGrassLowPolyClump).
		// pickBushModel puts the one in use into bushFirst and bushLoadedQuads.
		int cardFirst = 0, clumpFirst = 0;
		uint32_t cardQuads = 0, clumpQuads = 0;
		bool clumpInUse = false;
		// Roadmap M6: the flowers among the grass (vs_flower), one strip of
		// grassFlowerSlots[band] flowers a cell, each its kind's quads
		// padded to flowerMaxQuads (setGrassFlowers).
		RenderPipeline flowerPipeline = nullptr;
		RenderPipeline flowerPrepassPipeline = nullptr;
		RenderPipeline flowerEqualPipeline = nullptr;
		RenderPipeline flowerShadowPipeline = nullptr;
		RenderPipeline flowerCountPipeline = nullptr;
		int flowerKinds = 0;
		uint32_t flowerMaxQuads = 0;
		glm::vec4 flowerKindData[grassFlowerKindsMax] = {};
		// Shells (roadmap S0; vs_shell): layers over the same cells, with
		// the blades' layout. Lit on its own, or depth first and lit where
		// it is Equal, as the blades are.
		RenderPipeline shellPipeline = nullptr;
		RenderPipeline shellEqualPipeline = nullptr;
		RenderPipeline shellPrepassPipeline = nullptr;
		// The turf (grass.wgsl's vs_turf): shells on the chunks' grass tops,
		// to the horizon, from turfChunks.
		RenderPipeline turfPipeline = nullptr;
		RenderPipeline turfEqualPipeline = nullptr;
		RenderPipeline turfPrepassPipeline = nullptr;
		RenderPipeline turfFillPipeline = nullptr; // fs_turfFill, the Far turf light's bottom layer
		uint32_t shellLayers = 0;       // this frame's, 0: none
		Buffer grassCellBuffer = nullptr;
		uint64_t grassCellCapacity = 0; // in cells
		BindGroup grassBindGroup = nullptr;
		uint32_t grassCells = 0;
		std::vector<glm::ivec4> grassCellsUploaded; // what the buffer holds
		GrassGroup grassGroupsNow[grassGroups] = {};
		float grassRadius = 0;          // this frame's reach, 0: no blades
		float grassDensityNow = 1;      // this frame's grass density and clumps, 0..1 (roadmap G3's counts)
		float grassClumpsNow = 1;
		Texture gBufferTextures[GBufferSlots] = {};
		TextureView gBufferViews[GBufferSlots] = {};
		TextureView depthSampleView = nullptr;      // the depth, for the depth view
		BindGroupLayout viewBindGroupLayout = nullptr;
		PipelineLayout viewPipelineLayout = nullptr;
		BindGroup viewBindGroup = nullptr;          // the targets above; remade with them
		RenderPipeline viewPipelines[gBufferViewCount] = {};
		bool frameRendered = false;  // render drew the G-buffer; renderTransparent composites it
		int compositeView = 0;       // WGPU_GBUFFER_VIEW: which view the composite shows
		wgpu2d::FrameBuffer previews[gBufferViewCount];
		uint32_t previewsWanted = 0; // bits: views asked for since the last frame
		uint32_t previewsDrawn = 0;  // bits: views with a frame drawn in them

		// Milestone 12: the point lights and the AO texture (group 0's 6-8).
		std::unordered_map<const Chunk *, std::vector<glm::ivec4>> chunkLights;
		std::vector<glm::ivec4> frameLights; // this frame's, gathered
		Buffer lightBuffer = nullptr;
		uint64_t lightCapacity = 0;          // in lights
		uint32_t aoTextureId = 0;            // the wgpu2d texture bound at 7
		Sampler aoSampler = nullptr;
		TextureView boundAoView = nullptr;   // what the bind group names (not owned)

		// 18-parity: the water's textures (GL's u_dudv, u_dudvNormal and
		// u_caustics; wgpu2d ids) at 13-15, and their sampler at 16.
		uint32_t waterTextureIds[3] = {};
		Sampler waterSampler = nullptr;
		TextureView boundWaterViews[3] = {};

		// Milestone 13: the sun's shadow maps, made the first frame shadows
		// are on. A 1x1 depth stands in for them in the bind group until
		// then, and always in `shadowPassBindGroup`, the copy the shadow
		// passes bind: a pass may not draw into a texture it also binds.
		bool shadowsWanted = false;          // render's setting, for updateResources
		Texture shadowTextures[shadowCascades] = {};
		TextureView shadowViews[shadowCascades] = {};
		Texture blankDepthTexture = nullptr;
		TextureView blankDepthView = nullptr;
		Sampler shadowSampler = nullptr;     // comparison, nearest
		TextureView boundShadowViews[shadowCascades] = {}; // not owned
		BindGroup shadowPassBindGroup = nullptr;
		RenderPipeline shadowPipelines[shadowCascades] = {};
		// O15: the same with no fragment stage, for each range's solidFaces.
		RenderPipeline shadowSolidPipelines[shadowCascades] = {};
		uint64_t lastShadowFaces[shadowCascades] = {};
		uint64_t lastShadowSolidFaces[shadowCascades] = {}; // O15: of those, drawn with no fragment stage
		// The far cascade's map holds what Lighting::shadowCascades[2] drew
		// (false until drawn, and once the maps are new or shadows were off).
		bool farShadowValid = false;
		uint64_t farShadowDraws = 0, farShadowFrames = 0;
		// The far map's fade (farShadowFadeSeconds): its texels are most
		// of a block wide at view 50, and each redraw turns its grid with
		// the sun, so every far shadow edge snapped by up to a texel at
		// once, about once a second (house and tree shadows jumping).
		// Before a redraw the old map is copied here, and the far shadows
		// go from it to the new map over the fade instead.
		Texture farBeforeTexture = nullptr;
		TextureView farBeforeView = nullptr;
		TextureView boundFarBeforeView = nullptr; // not owned
		glm::dmat4 farDrawnMatrix = glm::dmat4(1.0); // Lighting::shadowCascades[2] the far map holds
		glm::dmat4 farBeforeMatrix = glm::dmat4(1.0); // and the copy's
		bool farBeforeCopy = false;  // copy the far map before drawing it this frame
		bool farFading = false;
		float farFadeStart = 0.f; // Lighting::animationTime
		uint32_t lastShadowChunks[shadowCascades] = {};

		// Milestone 14: the sky (sky.wgsl). The three baked skies, each a
		// 2D texture of six layers: one Cube view to sample it, and a 2D
		// view of each layer to draw that face.
		Texture skyCubes[SkyKinds] = {};
		TextureView skyCubeViews[SkyKinds] = {};
		TextureView skyFaceViews[SkyKinds][6] = {};
		bool skyBaked = false;
		glm::vec3 bakedDayColor = {}, bakedDayHorizon = {};
		float bakedDayG = -1;
		Buffer skyBakeBuffer = nullptr;
		Buffer skyUniformBuffer = nullptr;
		BindGroupLayout skyBakeBindGroupLayout = nullptr;
		BindGroupLayout skyBindGroupLayout = nullptr;
		PipelineLayout skyBakePipelineLayout = nullptr;
		PipelineLayout skyPipelineLayout = nullptr;
		RenderPipeline skyBakePipeline = nullptr;
		RenderPipeline skyPipeline = nullptr;
		RenderPipeline sunPipeline = nullptr;
		BindGroup skyBakeBindGroup = nullptr;
		BindGroup skyBindGroup = nullptr;
		Sampler skySampler = nullptr;
		TextureView boundSunView = nullptr;  // what skyBindGroup names (not owned)
		TextureView boundMoonView = nullptr;
		bool sunDrawable = false;            // both textures loaded
		bool sunPending = false;             // render drew the sky; renderTransparent adds the sun
		// The sky behind the world, the size of the surface (GL's
		// fboSkyBox): what the fog mixes toward.
		Texture skyTexture = nullptr;
		TextureView skyView = nullptr;

		// Milestone 15: the post chain (post.wgsl). The tone mapper reads
		// the HDR color; with FXAA on it writes the FXAA input (GL's
		// fboCoppy, in its rg11b10ufloat), which FXAA reads onto the
		// surface, else it writes the surface itself.
		BindGroupLayout postBindGroupLayout = nullptr;
		PipelineLayout postPipelineLayout = nullptr;
		// Milestone G3: the tone mapper's second group, the splats' textures
		// (the water drops and the hit's blood: dirtTextures[2] and [1]) and
		// their sampler, remade when a texture changes.
		BindGroupLayout splatBindGroupLayout = nullptr;
		PipelineLayout toneMapPipelineLayout = nullptr;
		BindGroup splatGroup = nullptr;
		TextureView boundSplatViews[2] = {}; // what splatGroup names (not owned)
		RenderPipeline toneMapToTexturePipeline = nullptr;
		RenderPipeline toneMapToSurfacePipeline = nullptr;
		RenderPipeline fxaaPipeline = nullptr;
		Buffer postUniformBuffer = nullptr;
		Sampler postSampler = nullptr;
		Texture fxaaInputTexture = nullptr; // the surface's size; remade with the targets
		TextureView fxaaInputView = nullptr;
		BindGroup toneMapBindGroup = nullptr;   // reads the HDR color
		BindGroup fxaaBindGroup = nullptr;      // reads the FXAA input
		bool fxaa = true;                       // this frame's setting

		// Milestone 16: bloom and the auto exposure (bloom.wgsl). Every
		// pass reads one mip through one of these groups (uniforms, the
		// view, the sampler); the apply's group adds the lens dirt.
		BindGroupLayout bloomBindGroupLayout = nullptr;
		BindGroupLayout bloomApplyBindGroupLayout = nullptr;
		PipelineLayout bloomPipelineLayout = nullptr;
		PipelineLayout bloomApplyPipelineLayout = nullptr;
		RenderPipeline bloomFilterPipeline = nullptr;  // into the G-buffer's bloom, added
		RenderPipeline bloomDownPipeline = nullptr;
		RenderPipeline bloomTentPipeline = nullptr;    // the copy at each level
		RenderPipeline bloomUpPipeline = nullptr;      // the same, added onto the level above
		RenderPipeline bloomBlurPipelines[2] = {};     // vertical, horizontal (GL's u_horizontal)
		RenderPipeline bloomApplyPipeline = nullptr;   // onto the HDR color, added
		RenderPipeline exposurePipeline = nullptr;     // one level of the average
		Buffer bloomUniformBuffer = nullptr;
		Sampler dirtSampler = nullptr;                 // nearest: gl2d loads the dirt pixelated
		Texture blackTexture = nullptr;                // a missing dirt texture adds nothing
		TextureView blackView = nullptr;
		bool bloom = false;                            // this frame's setting
		uint32_t dirtTextures[3] = {};                 // lens (bloom's), hit, water (G3's splats): wgpu2d ids
		// Sized with the targets: GL's bluredColorBuffer[2], mip 0 half the
		// surface, bloomMips + 1 levels (GL's currentMips), a view and a
		// group per level; the groups reading the HDR color and the
		// G-buffer's bloom; and the apply's group, remade when its views
		// change (it reads whichever buffer the sequence ends in).
		int bloomMips = 0;
		Texture blurTextures[2] = {};
		std::vector<TextureView> blurViews[2];
		std::vector<BindGroup> blurGroups[2];
		BindGroup colorSourceGroup = nullptr;
		BindGroup bloomSourceGroup = nullptr;
		BindGroup bloomApplyGroup = nullptr;
		TextureView boundApplyViews[5] = {};           // what bloomApplyGroup names (not owned)
		// The filter's group, in the apply's layout (2026-11-26): the HDR
		// color as its source, with the depth and the sky's own copy, so the
		// plain sky can be kept out of the glow.
		BindGroup bloomFilterGroup = nullptr;
		TextureView boundFilterViews[5] = {};
		// The exposure's average: rgba16float, level 0 half the surface,
		// down to 1x1 (GL's glGenerateMipmap of fboMain.color), then that
		// texel copied into a mappable buffer and read a few frames later.
		Texture exposureTexture = nullptr;
		std::vector<TextureView> exposureViews;
		std::vector<BindGroup> exposureGroups;     // each reading its level
		Buffer exposureReadBuffer = nullptr;
		enum class Readback { Idle, Copied, Mapping, Mapped };
		Readback exposureState = Readback::Idle;
		glm::vec3 exposureColor = {0, 0, 0};
		bool exposureFresh = false;                // a reading takeExposureColor has not given out
		uint32_t exposureReadings = 0;             // for the shutdown line
		int bloomLast = -1;                        // the blur buffer this frame's bloom ended in

		// Milestone 17: the ambient occlusion (hbao.wgsl) and the
		// reflections' history. The AO pass and its apply each have their
		// own group: a pass may not read the texture it draws into, even
		// through a binding its shader leaves alone.
		BindGroupLayout hbaoBindGroupLayout = nullptr;      // uniforms, positions, normals, sampler
		BindGroupLayout hbaoApplyBindGroupLayout = nullptr; // uniforms, positions, the AO, sampler
		PipelineLayout hbaoPipelineLayout = nullptr;
		PipelineLayout hbaoApplyPipelineLayout = nullptr;
		RenderPipeline hbaoPipeline = nullptr;
		RenderPipeline hbaoApplyPipeline = nullptr;   // black over the HDR color, by the AO's alpha
		Buffer hbaoUniformBuffer = nullptr;
		bool ssao = true;                             // this frame's setting
		Texture hbaoTexture = nullptr;                // half the surface, r8unorm (GL's fboHBAO, GL_RED)
		TextureView hbaoView = nullptr;
		BindGroup hbaoBindGroup = nullptr;
		BindGroup hbaoApplyBindGroup = nullptr;
		// Last frame's HDR color (GL's fboLastFrame, RGBA8: drawn, since a
		// copy cannot convert formats) and positions (copied), the size of
		// the surface; the frame group reads them.
		RenderPipeline lastColorPipeline = nullptr;
		Texture lastColorTexture = nullptr;
		TextureView lastColorView = nullptr;
		Texture lastPositionsTexture = nullptr;
		TextureView lastPositionsView = nullptr;

		// Temporal anti-aliasing (taa.wgsl, 2026-11-25): two histories the
		// size of the targets, rgba16float, in turn: the resolve reads one
		// and draws the other, the copy puts that onto the HDR color.
		BindGroupLayout taaBindGroupLayout = nullptr;     // uniforms, HDR color, depth, history, sampler
		BindGroupLayout taaCopyBindGroupLayout = nullptr; // the history
		PipelineLayout taaPipelineLayout = nullptr;
		PipelineLayout taaCopyPipelineLayout = nullptr;
		RenderPipeline taaResolvePipeline = nullptr;
		RenderPipeline taaCopyPipeline = nullptr;
		Buffer taaUniformBuffer = nullptr;
		Texture taaHistory[2] = {};
		// The resolve's second target: the nearest depth round each pixel,
		// smoothed over the frames (log distance), for the depth of field.
		Texture taaDepth[2] = {};
		TextureView taaDepthViews[2] = {};
		TextureView taaHistoryViews[2] = {};
		BindGroup taaResolveGroups[2] = {}; // [i] reads history i (draws 1 - i)
		BindGroup taaCopyGroups[2] = {};    // [i] reads history i
		int taaLatest = 0;                  // the history holding the last result
		bool taaActive = false;             // this frame: jittered, and resolved in the composite
		bool taaHistoryValid = false;       // the latest history is a frame of this camera
		bool precipitationFalling = false;  // setPrecipitation's last call had rain or snow (the TAA's still pixels)
		uint32_t taaFrame = 0;
		glm::dmat4 taaPreviousViewProjection = glm::dmat4(1.0); // unjittered
		glm::dvec3 taaPreviousCamera = {};
		// Last frame's camera as it drew, for the reflections' rays
		// (Uniforms::lastFrameView, lastFrameProjection).
		glm::dmat4 ssrPreviousView = glm::dmat4(1.0);
		glm::mat4 ssrPreviousProjection = glm::mat4(1.f);
		glm::dvec3 ssrPreviousCamera = {};
		bool ssrPreviousValid = false;

		// Depth of field (dof.wgsl, 2026-11-25, far field only): the focus
		// (1x1, two in turn), the half-size far field and its passes'
		// groups, one per focus texture read ([f] reads focus f).
		enum DofTexture { DofFarColor, DofFarBlur, DofFarFill, DofTextures };
		enum DofPass { DofFocus, DofPrepare, DofGather, DofFill, DofComposite, DofPasses };
		BindGroupLayout dofBindGroupLayout = nullptr;
		PipelineLayout dofPipelineLayout = nullptr;
		RenderPipeline dofPipelines[DofPasses] = {};
		Buffer dofUniformBuffer = nullptr;
		Texture dofTextures[DofTextures] = {};
		TextureView dofViews[DofTextures] = {};
		Texture dofFocus[2] = {};
		TextureView dofFocusViews[2] = {};
		BindGroup dofGroups[DofPasses][2][2] = {}; // [pass][focus f][the TAA's smoothed depth s]
		int dofFocusLatest = 0;       // the focus texture holding the last focus
		bool dofActive = false;       // this frame
		bool dofFocusValid = false;   // the latest focus is this camera's
		std::chrono::steady_clock::time_point dofLastFrame = {};

		// Milestone 18: the god rays (sky.wgsl's fs_sunRays, godRays.wgsl),
		// the flare's count of visible sun pixels, and the underwater warp
		// (underwater.wgsl).
		BindGroupLayout sunCountBindGroupLayout = nullptr; // the scene depth, the counter
		PipelineLayout sunRaysPipelineLayout = nullptr;    // the sky's group, then that one
		RenderPipeline sunRaysPipeline = nullptr;
		BindGroupLayout rayMaskBindGroupLayout = nullptr;  // the scene depth
		BindGroupLayout rayBlurBindGroupLayout = nullptr;  // uniforms, the masked sun, sampler
		PipelineLayout rayMaskPipelineLayout = nullptr;
		PipelineLayout rayBlurPipelineLayout = nullptr;
		RenderPipeline rayMaskPipeline = nullptr;
		RenderPipeline rayBlurPipeline = nullptr;
		Buffer rayUniformBuffer = nullptr;
		Buffer sunCountBuffer = nullptr;   // an atomic, cleared each frame
		Buffer sunReadBuffer = nullptr;    // its copy, mapped
		Readback sunReadState = Readback::Idle;
		uint32_t sunSamples = 0;           // the latest count, full-size pixels
		uint32_t sunReadings = 0;          // for the shutdown line
		BindGroupLayout warpBindGroupLayout = nullptr;
		PipelineLayout warpPipelineLayout = nullptr;
		RenderPipeline warpPipeline = nullptr;
		Buffer warpUniformBuffer = nullptr;
		bool underWater = false;           // this frame's camera
		// Sized with the targets: the half-size sun and its blur (GL's
		// fboSunForGodRays and ...Second, R11F_G11F_B10F), the warp's
		// output, and their groups.
		Texture sunRaysTexture = nullptr;
		TextureView sunRaysView = nullptr;
		Texture sunRaysBlurTexture = nullptr;
		TextureView sunRaysBlurView = nullptr;
		Texture warpTexture = nullptr;
		TextureView warpView = nullptr;
		BindGroup sunCountBindGroup = nullptr;
		BindGroup rayMaskBindGroup = nullptr;
		BindGroup rayBlurBindGroup = nullptr;
		BindGroup warpBindGroup = nullptr;
		BindGroup toneMapWarpBindGroup = nullptr; // the tone mapper reading the warp

		Buffer lineBuffer = nullptr;
		uint64_t lineCapacity = 0;          // in points

		// Milestone G1b: rain and snow (precipitation.wgsl), from
		// setPrecipitation, drawn by renderTransparent with render's camera.
		BindGroupLayout precipitationBindGroupLayout = nullptr;
		PipelineLayout precipitationPipelineLayout = nullptr;
		RenderPipeline precipitationPipeline = nullptr;
		Buffer precipitationUniformBuffer = nullptr;
		Buffer precipitationColumnBuffer = nullptr;
		uint64_t precipitationColumnCapacity = 0; // in columns
		BindGroup precipitationBindGroup = nullptr;
		bool precipitationPending = false;
		uint32_t precipitationColumns = 0;
		// The snow on the ground (snow.wgsl), from setSnow, drawn by
		// renderTransparent before anything transparent.
		BindGroupLayout snowBindGroupLayout = nullptr;
		PipelineLayout snowPipelineLayout = nullptr;
		RenderPipeline snowPipeline = nullptr;
		Buffer snowUniformBuffer = nullptr;
		Buffer snowColumnBuffer = nullptr;
		uint64_t snowColumnCapacity = 0;   // in columns
		Texture snowTrailTexture = nullptr;
		TextureView snowTrailView = nullptr;
		int snowTrailSize = 0;
		Sampler snowSampler = nullptr;
		BindGroup snowBindGroup = nullptr;
		bool snowPending = false;
		uint32_t snowRows = 0;             // strips
		uint32_t snowStripVertices = 0;
		// Weather particles (weather.wgsl): the pool, simulated and drawn by
		// recordPrecipitation when setPrecipitation asks for particles.
		BindGroupLayout weatherComputeBindGroupLayout = nullptr;
		BindGroupLayout weatherDrawBindGroupLayout = nullptr;
		PipelineLayout weatherComputePipelineLayout = nullptr;
		PipelineLayout weatherDrawPipelineLayout = nullptr;
		ComputePipeline weatherComputePipeline = nullptr;
		RenderPipeline weatherDrawPipeline = nullptr;
		Buffer weatherUniformBuffer = nullptr;
		Buffer weatherParticleBuffer = nullptr;
		BindGroup weatherComputeBindGroup = nullptr; // names the column buffer: remade when it grows
		BindGroup weatherDrawBindGroup = nullptr;
		bool weatherPending = false;
		uint32_t weatherDrawn = 0;
		bool weatherScattered = false;   // the pool has been scattered at least once
		glm::dvec3 weatherAnchor = {};   // the whole block the particles are relative to
		std::chrono::steady_clock::time_point weatherLastStep = {};
		int weatherFrame = 0;
		// This frame's PSX grid, surface size and projection scale (render's).
		glm::vec4 framePsx = {};
		glm::vec2 frameSurface = {1, 1};
		glm::vec2 frameProjectionScale = {1, 1};
		glm::mat4 frameViewProjection = glm::mat4(1.f); // render's
		glm::dvec3 frameCameraPosition = {};
		glm::vec4 frameHeldLight = {}; // this frame's Uniforms::heldLight, for the rain

		// render's transparent passes, waiting for renderTransparent.
		bool pendingTransparent = false;
		struct
		{
			DrawMode mode = DrawMode::Direct;
			bool waterPeel = false;
			uint32_t peelFirst = 0, peelCount = 0, finalFirst = 0, finalCount = 0;
			int width = 0, height = 0;
		} pending;

		// Milestone 10b: meshes by id (newMeshId), the model and item pipelines, and
		// the frame's bones and instances.
		std::unordered_map<unsigned int, Mesh> meshes;
		RenderPipeline modelPipeline = nullptr;
		RenderPipeline itemPipeline = nullptr;
		PipelineLayout entityPipelineLayout = nullptr;
		BindGroupLayout entityBindGroupLayout = nullptr;   // group 1: bones, models, items
		BindGroupLayout textureBindGroupLayout = nullptr;  // group 2: four textures
		Buffer boneBuffer = nullptr;
		uint64_t boneCapacity = 0;
		Buffer modelBuffer = nullptr;
		uint64_t modelCapacity = 0;
		Buffer itemBuffer = nullptr;
		uint64_t itemCapacity = 0;
		BindGroup entityBindGroup = nullptr;
		Texture whiteTexture = nullptr;      // stands in for a missing texture
		TextureView whiteView = nullptr;
		std::map<std::array<uint32_t, 4>, BindGroup> textureGroups;
		uint32_t lastModelDraws = 0;
		uint32_t lastItemDraws = 0;
		BindGroup bindGroup = nullptr; // everything below; remade when any of it changes
		Buffer uniformBuffer = nullptr;

		// The corner table: kept on the CPU until it can be uploaded, and
		// uploaded again whenever the renderer rebuilds it.
		std::vector<float> blockGeometry;
		bool blockGeometryDirty = false;
		Buffer blockGeometryBuffer = nullptr;
		std::vector<float> blockUVs; // 4 corners x 2 floats per orientation
		Buffer blockUVBuffer = nullptr;
		std::vector<float> blockAtlasUVs; // the rooibos atlas UVs, same layout as blockUVs
		Buffer blockAtlasUVBuffer = nullptr;
		bool bushAtlas = false;
		Texture rooibosAlbedo = nullptr;
		TextureView rooibosAlbedoView = nullptr;
		Texture rooibosNormal = nullptr;
		TextureView rooibosNormalView = nullptr;
		Texture rooibosMaterial = nullptr;
		TextureView rooibosMaterialView = nullptr;
		Sampler rooibosSampler = nullptr;
		// The near card clump (grassCardBench), sampled when a bush vertex's
		// blade.w is 2. Same sampler as the rooibos atlas.
		Texture cardAlbedo = nullptr;
		TextureView cardAlbedoView = nullptr;
		Texture cardNormal = nullptr;
		TextureView cardNormalView = nullptr;
		Texture cardMaterial = nullptr;
		TextureView cardMaterialView = nullptr;
		// Roadmap M6: the flowers' atlas (binding 25), read texel for texel.
		Texture flowerAtlas = nullptr;
		TextureView flowerAtlasView = nullptr;

		// The loader's texture slots (BlocksLoader::gpuIds) and what is built
		// from them: the texture array, its view, the slot -> layer table.
		std::vector<uint64_t> textureSlots;
		std::unordered_map<unsigned int, std::vector<unsigned int>> spannedTextures;
		bool texturesDirty = false;
		Texture textureArray = nullptr;
		TextureView textureArrayView = nullptr;
		Buffer textureLayerBuffer = nullptr;
		Sampler sampler = nullptr;
		ComputePipeline fillPipeline = nullptr;
		ComputePipeline downsamplePipeline = nullptr;
		// The last level: each picture's alpha-weighted mean (blockTextures.wgsl's mean).
		ComputePipeline meanPipeline = nullptr;

		// The face arena and its allocator, in faces. `freeRanges` maps the
		// first face of each free range to its length, kept merged.
		Buffer arena = nullptr;
		uint64_t arenaFaces = 0;
		std::map<uint32_t, uint32_t> freeRanges;
		std::unordered_map<const Chunk *, ChunkRange> chunks;
		std::unordered_map<const Chunk *, ChunkRange> transparentChunks;
		// The turf: each chunk's grass tops (bladeGroundFlag, full detail or
		// half), copied into ranges of their own in the same arena.
		std::unordered_map<const Chunk *, ChunkRange> turfChunks;
		std::vector<DrawArgs> turfFillArgs; // this frame's fill draws (Far turf light), reused
		uint64_t facesInUse = 0;

		Texture depthTexture = nullptr;
		TextureView depthView = nullptr;

		// The peel's copies, the size of the surface: GL's fboCoppy.
		Texture peelDepthTexture = nullptr;
		TextureView peelDepthView = nullptr;
		Texture peelColorTexture = nullptr;
		TextureView peelColorView = nullptr;
		int depthWidth = 0;
		int depthHeight = 0;

		// Roadmap F2: with the render scale under 100% the world's depth is
		// smaller than the surface, so the passes that draw on the surface
		// with depth testing (the crack, the outline) get a surface-size copy,
		// filled at most once a frame. Made on first use; the pipeline is not
		// one of the reloadable ones.
		Texture surfaceDepthTexture = nullptr;
		TextureView surfaceDepthView = nullptr;
		int surfaceDepthWidth = 0;
		int surfaceDepthHeight = 0;
		bool surfaceDepthFilled = false;
		bool surfaceDepthFailed = false;
		BindGroupLayout depthUpscaleBindGroupLayout = nullptr;
		PipelineLayout depthUpscalePipelineLayout = nullptr;
		RenderPipeline depthUpscalePipeline = nullptr;
		BindGroup depthUpscaleBindGroup = nullptr;
		TextureView depthUpscaleSource = nullptr; // the view the bind group was made for

		bool firstRenderReported = false;

		// Indirect draws: this frame's argument records, and the buffer they
		// are written to (capacity in records, doubled when outgrown).
		DrawMode drawMode = DrawMode::Direct;
		std::vector<DrawArgs> drawArgs;
		Buffer indirectBuffer = nullptr;
		uint64_t indirectCapacity = 0;

		// Timing, after the warm-up: CPU time recording the chunk draws
		// (argument upload, draw calls, pass.end, where wgpu encodes the
		// pass), and the interval between frames.
		uint64_t renderedFrames = 0;
		uint64_t timedFrames = 0;
		double recordMsTotal = 0;
		double frameMsTotal = 0;
		std::chrono::steady_clock::time_point lastFrameStart = {};
		// Roadmap F0: every timed frame's interval, for the percentiles and
		// the frames that missed a refresh (a mean hides the pacing).
		std::vector<float> frameMs;
		// O15: per timed frame (as frameMs), whether the far shadow map was
		// redrawn in it.
		std::vector<uint8_t> frameFarRedraw;
		bool farRedrawThisFrame = false;

		// The last frame's numbers, printed at shutdown.
		uint32_t lastDrawCalls = 0;
		uint64_t lastFacesDrawn = 0;
		uint64_t lastHalfDetailFaces = 0;
		uint64_t lastTuftFacesTrimmed = 0;
		uint64_t lastTurfFaces = 0; // the turf's grass tops drawn in the last frame
		uint64_t chunksWithTuftsOutOfOrder = 0; // roadmap P2: drawn whole, see setChunkFaces
		uint64_t lastTransparentFacesDrawn = 0;
		size_t lastVisibleChunks = 0;

		// Roadmap G0, the grass bench: GPU time per pass. Each timed pass
		// takes two timestamps of the query set (its start and end, through
		// the pass's timestampWrites: Apple's GPUs time whole passes only).
		// At the end of the frame the set is resolved and copied into one
		// of a ring of mappable buffers, read a few frames later
		// (serviceReadback); a frame is timed only when a buffer of the ring
		// is free. The ticks are nanoseconds on Metal; timerTicksPerNs
		// checks that against the CPU's clock.
		static constexpr uint32_t timerPasses = 96;   // a frame's timed passes, at most (48 ran out before the TAA, after the bloom's levels; the depth of field adds 7)
		static constexpr uint32_t timerRing = 3;
		struct TimerFrame
		{
			const char *names[timerPasses] = {};      // each pass's group (static strings)
			uint32_t count = 0;
			std::chrono::steady_clock::time_point cpuTime = {};
			bool farRedraw = false;                   // O15: the far shadow map was redrawn this frame
			uint64_t traceFrame = 0;                  // O16: frameTrace's frame it was recorded in
		};
		bool timerWanted = false;                     // setGpuTiming
		QuerySet timerSet = nullptr;
		Buffer timerResolveBuffer = nullptr;
		Buffer timerReadBuffers[timerRing] = {};
		Readback timerStates[timerRing] = {Readback::Idle, Readback::Idle, Readback::Idle};
		TimerFrame timerInFlight[timerRing];
		TimerFrame timerNow;                          // the frame being recorded
		int timerSlot = -1;                           // its ring buffer, -1: this frame is not timed
		WGPURenderPassTimestampWrites timerWrites[timerPasses] = {};
		WGPUComputePassTimestampWrites timerComputeWrites[timerPasses] = {};
		// The readings, by group, in the order first seen: the last 120
		// frames' milliseconds each (a group's passes summed in a frame).
		struct TimerStat { const char *name = nullptr; std::vector<double> ms; size_t next = 0; double last = 0; };
		std::vector<TimerStat> timerStats;
		uint64_t timerReadings = 0;
		// The clock check: the first reading's first tick and CPU time,
		// against the latest's.
		bool timerBaseSet = false;
		uint64_t timerBaseTick = 0, timerLastTick = 0;
		std::chrono::steady_clock::time_point timerBaseCpu = {}, timerLastCpu = {};
		double timerNsPerTick = 1.0;

		// The grass in a render pass of its own (setGrassOwnPass), loading
		// what the opaque pass left, so its draws are timed alone.
		bool grassOwnPass = false;
		// Roadmap G1: which grass techniques are drawn (setGrassTechniques).
		// bushLoadedQuads is setGrassBush's.
		GrassTechniques techniques;
		uint32_t bushLoadedQuads = 0;
		// The share of the bush's cards kept in the far band
		// (setGrassBushKeepFar, bushCardsForBand).
		float bushKeepFar = grassDetailKeepFar[1];
		// The far grass cards' fade (setGrassFarCards), in blocks.
		glm::vec2 grassFar = glm::vec2(0.f);
		// Roadmap M7 (setGrassFarCardModels): the far tuft's first row, and
		// the blade cards' first row and faces (0: not loaded).
		int farTuftFirst = 0;
		int bladeCardsFirst = 0;
		int bladeCardsFaces = 0;
		// The grass's counts (grassCounts): this frame's draws, on the CPU,
		// and its fragments, counted on the GPU by a pass of its own
		// (fs_*Count: an atomic per fragment the cut leaves, and another
		// for those on top of the depth) and read back as the sun's are.
		GrassCounts grassCountsNow;
		bool fragmentCountWanted = false;
		BindGroupLayout countBindGroupLayout = nullptr;
		PipelineLayout countPipelineLayout = nullptr;
		RenderPipeline bushCountPipeline = nullptr;
		RenderPipeline bladeCountPipeline = nullptr;
		RenderPipeline shellCountPipeline = nullptr;
		Buffer countBuffer = nullptr;      // two atomics, cleared each counted frame
		Buffer countReadBuffer = nullptr;
		Readback countState = Readback::Idle;
		BindGroup countBindGroup = nullptr;
		TextureView countBoundDepth = nullptr;
		uint32_t countShaded = 0, countOnTop = 0;
		uint64_t countReadings = 0;
	};

	World w;

	// Defined with the bloom (milestone 16), used by the targets.
	bool ensureBloomTargets(int width, int height);
	void releaseBloomTargets();
	BindGroup bloomGroup(TextureView view, const char *label);
	bool ensureHbaoTargets(int width, int height);
	bool ensureRayTargets(int width, int height);
	bool ensureTaaTargets(int width, int height);
	bool ensureDofTargets(int width, int height);
	void fullscreenPassTargets(CommandEncoder encoder, std::initializer_list<TextureView> targets,
		RenderPipeline pipeline, BindGroup group, const char *label, bool load = false);
	void releaseDofTargets();
	BindGroupLayoutEntry textureEntry(uint32_t binding, TextureSampleType type);
	BindGroupLayoutEntry emptyEntry(uint32_t binding);
	BindGroupLayout makeLayout(const char *label, const BindGroupLayoutEntry *entries, uint32_t count);

	// ---- The face arena -------------------------------------------------

	void freeRange(uint32_t first, uint32_t count)
	{
		if (count == 0) { return; }
		auto it = w.freeRanges.emplace(first, count).first;

		// Merge with the range after, then with the range before.
		auto next = std::next(it);
		if (next != w.freeRanges.end() && it->first + it->second == next->first)
		{
			it->second += next->second;
			w.freeRanges.erase(next);
		}
		if (it != w.freeRanges.begin())
		{
			auto prev = std::prev(it);
			if (prev->first + prev->second == it->first)
			{
				prev->second += it->second;
				w.freeRanges.erase(it);
			}
		}
	}

	// First fit. Returns false when no free range is long enough.
	bool allocateRange(uint32_t count, uint32_t &first)
	{
		for (auto it = w.freeRanges.begin(); it != w.freeRanges.end(); ++it)
		{
			if (it->second < count) { continue; }
			first = it->first;
			const uint32_t rest = it->second - count;
			w.freeRanges.erase(it);
			if (rest) { w.freeRanges.emplace(first + count, rest); }
			return true;
		}
		return false;
	}

	// A buffer cannot be resized. Growing means a bigger one, a GPU copy of
	// the old contents (submitted at once, so it lands before any later
	// writeBuffer), and the new space added to the free list. Chunks keep
	// their offsets, so nothing else changes.
	bool growArena(uint64_t neededFaces)
	{
		frameTrace::count(frameTrace::arenaGrows);
		Limits limits = Default;
		wgpuDevice().getLimits(&limits);
		const uint64_t maxFaces = limits.maxBufferSize / faceBytes;

		uint64_t newFaces = w.arenaFaces ? w.arenaFaces : initialArenaFaces;
		while (newFaces < neededFaces) { newFaces *= 2; }
		newFaces = std::min(newFaces, maxFaces);
		if (newFaces <= w.arenaFaces || newFaces < neededFaces)
		{
			std::cerr << "WebGPU world: face arena cannot grow past " << w.arenaFaces
				<< " faces (maxBufferSize " << limits.maxBufferSize << ")\n";
			return false;
		}

		ErrorScope scope("world face arena");

		BufferDescriptor desc = Default;
		desc.label = StringView("world face arena");
		desc.usage = BufferUsage::Vertex | BufferUsage::CopyDst | BufferUsage::CopySrc;
		desc.size = newFaces * faceBytes;
		desc.mappedAtCreation = false;
		Buffer bigger = wgpuDevice().createBuffer(desc);
		if (!bigger || scope.failed()) { return false; }

		if (w.arena)
		{
			CommandEncoderDescriptor encoderDesc = Default;
			encoderDesc.label = StringView("world face arena growth");
			CommandEncoder encoder = wgpuDevice().createCommandEncoder(encoderDesc);
			encoder.copyBufferToBuffer(w.arena, 0, bigger, 0, w.arenaFaces * faceBytes);
			CommandBufferDescriptor commandDesc = Default;
			CommandBuffer commands = encoder.finish(commandDesc);
			wgpuQueue().submit(1, &commands);
			commands.release();
			encoder.release();
			w.arena.release();
		}

		freeRange((uint32_t)w.arenaFaces, (uint32_t)(newFaces - w.arenaFaces));
		w.arena = bigger;
		w.arenaFaces = newFaces;
		std::cout << "WebGPU world face arena: " << newFaces << " faces ("
			<< (newFaces * faceBytes) / (1024 * 1024) << " MiB)\n";
		return true;
	}

	// ---- Pipeline and per-frame resources ----------------------------------

	bool createLayoutAndUniforms()
	{
		ErrorScope scope("world bind group layout");

		constexpr uint32_t worldBindings = 27;
		BindGroupLayoutEntry entries[worldBindings];
		entries[0] = Default;
		entries[0].binding = 0;
		entries[0].visibility = ShaderStage::Vertex | ShaderStage::Fragment;
		entries[0].buffer.type = BufferBindingType::Uniform;
		entries[0].buffer.hasDynamicOffset = false;
		entries[0].buffer.minBindingSize = sizeof(Uniforms);
		entries[0].sampler.type = SamplerBindingType::BindingNotUsed;
		entries[0].texture.sampleType = TextureSampleType::BindingNotUsed;
		entries[0].storageTexture.access = StorageTextureAccess::BindingNotUsed;

		// 1-3: the corner, UV and slot -> layer tables, read by the vertex stage.
		for (uint32_t i = 1; i <= 3; i++)
		{
			entries[i] = entries[0];
			entries[i].binding = i;
			entries[i].buffer.type = BufferBindingType::ReadOnlyStorage;
			entries[i].buffer.minBindingSize = 0;
		}

		// 4: the block texture array; 5: its sampler. Fragment stage; the
		// textures the vertex stage too (vs_blade picks a blade's texel).
		entries[4] = entries[0];
		entries[4].binding = 4;
		entries[4].visibility = ShaderStage::Fragment | ShaderStage::Vertex;
		entries[4].buffer.type = BufferBindingType::BindingNotUsed;
		entries[4].buffer.minBindingSize = 0;
		entries[4].texture.sampleType = TextureSampleType::Float;
		entries[4].texture.viewDimension = TextureViewDimension::_2DArray;
		entries[4].texture.multisampled = false;

		entries[5] = entries[0];
		entries[5].binding = 5;
		entries[5].visibility = ShaderStage::Fragment;
		entries[5].buffer.type = BufferBindingType::BindingNotUsed;
		entries[5].buffer.minBindingSize = 0;
		entries[5].sampler.type = SamplerBindingType::Filtering;

		// 6: the point lights; 7: the AO texture; 8: its sampler (milestone
		// 12, lighting.wgsl). Fragment stage.
		entries[6] = entries[0];
		entries[6].binding = 6;
		entries[6].visibility = ShaderStage::Fragment;
		entries[6].buffer.type = BufferBindingType::ReadOnlyStorage;
		entries[6].buffer.minBindingSize = 0;

		entries[7] = entries[4];
		entries[7].binding = 7;
		entries[7].texture.viewDimension = TextureViewDimension::_2D;

		entries[8] = entries[5];
		entries[8].binding = 8;

		// 9-11: the sun's shadow maps, read as depth; 12: the comparison
		// sampler (milestone 13, lighting.wgsl). Fragment stage.
		for (uint32_t i = 9; i <= 11; i++)
		{
			entries[i] = entries[7];
			entries[i].binding = i;
			entries[i].texture.sampleType = TextureSampleType::Depth;
		}
		entries[12] = entries[5];
		entries[12].binding = 12;
		entries[12].sampler.type = SamplerBindingType::Comparison;

		// 13-15: the water's dudv, normal and caustics textures; 16: their
		// sampler (18-parity, chunkFaces.wgsl). Fragment stage.
		for (uint32_t i = 13; i <= 15; i++)
		{
			entries[i] = entries[7];
			entries[i].binding = i;
		}
		entries[16] = entries[5];
		entries[16].binding = 16;

		// 17: the grass bushes' second UV set. 18-20: the rooibos atlas's
		// albedo, normal and material. 21: its sampler. Far grass stays the
		// sprite in the block texture array. 22-24: the near card clump.
		entries[17] = entries[1];
		entries[17].binding = 17;
		entries[17].visibility = ShaderStage::Vertex;
		entries[18] = entries[7];
		entries[18].binding = 18;
		entries[19] = entries[18];
		entries[19].binding = 19;
		entries[20] = entries[18];
		entries[20].binding = 20;
		entries[21] = entries[5];
		entries[21].binding = 21;
		entries[22] = entries[7];
		entries[22].binding = 22;
		entries[23] = entries[18];
		entries[23].binding = 23;
		entries[24] = entries[18];
		entries[24].binding = 24;
		// 25: the flowers' atlas (roadmap M6), read with textureLoad.
		entries[25] = entries[18];
		entries[25].binding = 25;
		// 26: the far shadow map before its last redraw (farBeforeTexture).
		entries[26] = entries[11];
		entries[26].binding = 26;

		BindGroupLayoutDescriptor layoutDesc = Default;
		layoutDesc.label = StringView("world bind group layout");
		layoutDesc.entryCount = worldBindings;
		layoutDesc.entries = entries;
		w.bindGroupLayout = wgpuDevice().createBindGroupLayout(layoutDesc);
		if (!w.bindGroupLayout) { return false; }

		// Group 1 of the transparent pipelines: the peel's depth and color
		// copies, read with textureLoad (no sampler).
		BindGroupLayoutEntry peelEntries[6];
		for (uint32_t i = 0; i < 6; i++)
		{
			peelEntries[i] = Default;
			peelEntries[i].binding = i;
			peelEntries[i].visibility = ShaderStage::Fragment;
			peelEntries[i].buffer.type = BufferBindingType::BindingNotUsed;
			peelEntries[i].sampler.type = SamplerBindingType::BindingNotUsed;
			peelEntries[i].storageTexture.access = StorageTextureAccess::BindingNotUsed;
			peelEntries[i].texture.viewDimension = TextureViewDimension::_2D;
			peelEntries[i].texture.multisampled = false;
		}
		peelEntries[0].texture.sampleType = TextureSampleType::Depth;
		peelEntries[1].texture.sampleType = TextureSampleType::Float;
		// 3: the sky behind the world, for the fog (milestone 14). Binding 2
		// is the decal's crack texture, in the decal's own group 1.
		peelEntries[2].binding = 3;
		peelEntries[2].texture.sampleType = TextureSampleType::Float;
		// 4, 5, 6: last frame's color and positions and their sampler, for
		// the reflections (milestone 17).
		peelEntries[3].binding = 4;
		peelEntries[3].texture.sampleType = TextureSampleType::Float;
		peelEntries[4].binding = 5;
		peelEntries[4].texture.sampleType = TextureSampleType::Float;
		peelEntries[5].binding = 6;
		peelEntries[5].texture.sampleType = TextureSampleType::BindingNotUsed;
		peelEntries[5].texture.viewDimension = TextureViewDimension::Undefined;
		peelEntries[5].sampler.type = SamplerBindingType::Filtering;

		BindGroupLayoutDescriptor peelLayoutDesc = Default;
		peelLayoutDesc.label = StringView("world frame bind group layout");
		peelLayoutDesc.entryCount = 6;
		peelLayoutDesc.entries = peelEntries;
		w.peelBindGroupLayout = wgpuDevice().createBindGroupLayout(peelLayoutDesc);
		if (!w.peelBindGroupLayout) { return false; }

		// O17: group 2 of the peel and final passes, the half-size
		// reflections (chunkFaces.wgsl's reflectionColor and
		// reflectionDistance, bindings 1 and 2: the grass's group 2 has 0),
		// read with textureLoad.
		BindGroupLayoutEntry reflectionEntries[2];
		for (uint32_t i = 0; i < 2; i++)
		{
			reflectionEntries[i] = Default;
			reflectionEntries[i].binding = i + 1;
			reflectionEntries[i].visibility = ShaderStage::Fragment;
			reflectionEntries[i].buffer.type = BufferBindingType::BindingNotUsed;
			reflectionEntries[i].sampler.type = SamplerBindingType::BindingNotUsed;
			reflectionEntries[i].storageTexture.access = StorageTextureAccess::BindingNotUsed;
			reflectionEntries[i].texture.viewDimension = TextureViewDimension::_2D;
			reflectionEntries[i].texture.multisampled = false;
			reflectionEntries[i].texture.sampleType = TextureSampleType::UnfilterableFloat;
		}
		BindGroupLayoutDescriptor reflectionLayoutDesc = Default;
		reflectionLayoutDesc.label = StringView("world reflection bind group layout");
		reflectionLayoutDesc.entryCount = 2;
		reflectionLayoutDesc.entries = reflectionEntries;
		w.reflectionBindGroupLayout = wgpuDevice().createBindGroupLayout(reflectionLayoutDesc);
		if (!w.reflectionBindGroupLayout) { return false; }
		// And group 2 of the reflection pass: last frame's half-size depth
		// (binding 3, lastHalfDepth), sampled as the positions are.
		// And binding 4: the Hi-Z march's pyramid, read with textureLoad.
		BindGroupLayoutEntry reflectionSourceEntries[2] = { reflectionEntries[0], reflectionEntries[0] };
		reflectionSourceEntries[0].binding = 3;
		reflectionSourceEntries[0].texture.sampleType = TextureSampleType::Float;
		reflectionSourceEntries[1].binding = 4;
		reflectionLayoutDesc.label = StringView("world reflection source bind group layout");
		reflectionLayoutDesc.entryCount = 2;
		reflectionLayoutDesc.entries = reflectionSourceEntries;
		w.reflectionSourceBindGroupLayout = wgpuDevice().createBindGroupLayout(reflectionLayoutDesc);
		if (!w.reflectionSourceBindGroupLayout) { return false; }

		// Group 1 of the cube pipeline: the cube's vertices and the cubes.
		BindGroupLayoutEntry cubeEntries[2];
		for (uint32_t i = 0; i < 2; i++)
		{
			cubeEntries[i] = Default;
			cubeEntries[i].binding = i;
			cubeEntries[i].visibility = ShaderStage::Vertex;
			cubeEntries[i].buffer.type = BufferBindingType::ReadOnlyStorage;
			cubeEntries[i].buffer.hasDynamicOffset = false;
			cubeEntries[i].buffer.minBindingSize = 0;
			cubeEntries[i].sampler.type = SamplerBindingType::BindingNotUsed;
			cubeEntries[i].texture.sampleType = TextureSampleType::BindingNotUsed;
			cubeEntries[i].storageTexture.access = StorageTextureAccess::BindingNotUsed;
		}
		BindGroupLayoutDescriptor cubeLayoutDesc = Default;
		cubeLayoutDesc.label = StringView("world cube bind group layout");
		cubeLayoutDesc.entryCount = 2;
		cubeLayoutDesc.entries = cubeEntries;
		w.cubeBindGroupLayout = wgpuDevice().createBindGroupLayout(cubeLayoutDesc);
		if (!w.cubeBindGroupLayout) { return false; }

		// Group 1 of the decal pipeline: the crack texture, at binding 2
		// (chunkFaces.wgsl's group 1 also declares the peel's 0 and 1).
		BindGroupLayoutEntry decalEntry = Default;
		decalEntry.binding = 2;
		decalEntry.visibility = ShaderStage::Fragment;
		decalEntry.buffer.type = BufferBindingType::BindingNotUsed;
		decalEntry.sampler.type = SamplerBindingType::BindingNotUsed;
		decalEntry.storageTexture.access = StorageTextureAccess::BindingNotUsed;
		decalEntry.texture.sampleType = TextureSampleType::Float;
		decalEntry.texture.viewDimension = TextureViewDimension::_2D;
		decalEntry.texture.multisampled = false;
		BindGroupLayoutDescriptor decalLayoutDesc = Default;
		decalLayoutDesc.label = StringView("world decal bind group layout");
		decalLayoutDesc.entryCount = 1;
		decalLayoutDesc.entries = &decalEntry;
		w.decalBindGroupLayout = wgpuDevice().createBindGroupLayout(decalLayoutDesc);
		if (!w.decalBindGroupLayout) { return false; }

		// Group 1 of the model and item pipelines: the frame's bones,
		// models and items, read by the vertex stage.
		BindGroupLayoutEntry entityEntries[3];
		for (uint32_t i = 0; i < 3; i++)
		{
			entityEntries[i] = cubeEntries[0];
			entityEntries[i].binding = i;
		}
		BindGroupLayoutDescriptor entityLayoutDesc = Default;
		entityLayoutDesc.label = StringView("world entity bind group layout");
		entityLayoutDesc.entryCount = 3;
		entityLayoutDesc.entries = entityEntries;
		w.entityBindGroupLayout = wgpuDevice().createBindGroupLayout(entityLayoutDesc);
		if (!w.entityBindGroupLayout) { return false; }

		// Group 2: an entity's four textures (GL's textureSampler0-3).
		BindGroupLayoutEntry textureEntries[4];
		for (uint32_t i = 0; i < 4; i++)
		{
			textureEntries[i] = decalEntry;
			textureEntries[i].binding = i;
		}
		BindGroupLayoutDescriptor textureLayoutDesc = Default;
		textureLayoutDesc.label = StringView("world entity texture bind group layout");
		textureLayoutDesc.entryCount = 4;
		textureLayoutDesc.entries = textureEntries;
		w.textureBindGroupLayout = wgpuDevice().createBindGroupLayout(textureLayoutDesc);
		if (!w.textureBindGroupLayout) { return false; }

		// The G-buffer views' group (gbufferView.wgsl): every attachment,
		// loaded rather than sampled (no filtering: the normals are integers,
		// and the rest is shown texel for texel), and the uniforms.
		BindGroupLayoutEntry viewEntries[viewBindings];
		for (uint32_t i = 0; i < (uint32_t)viewBindings; i++)
		{
			viewEntries[i] = Default;
			viewEntries[i].binding = i;
			viewEntries[i].visibility = ShaderStage::Fragment;
			viewEntries[i].buffer.type = BufferBindingType::BindingNotUsed;
			viewEntries[i].sampler.type = SamplerBindingType::BindingNotUsed;
			viewEntries[i].storageTexture.access = StorageTextureAccess::BindingNotUsed;
			viewEntries[i].texture.sampleType = TextureSampleType::UnfilterableFloat;
			viewEntries[i].texture.viewDimension = TextureViewDimension::_2D;
			viewEntries[i].texture.multisampled = false;
		}
		viewEntries[GNormal].texture.sampleType = TextureSampleType::Uint;
		viewEntries[GBufferSlots].texture.sampleType = TextureSampleType::Depth;
		viewEntries[GBufferSlots + 1].texture.sampleType = TextureSampleType::BindingNotUsed;
		viewEntries[GBufferSlots + 1].buffer.type = BufferBindingType::Uniform;
		viewEntries[GBufferSlots + 1].buffer.hasDynamicOffset = false;
		viewEntries[GBufferSlots + 1].buffer.minBindingSize = 0;
		BindGroupLayoutDescriptor viewLayoutDesc = Default;
		viewLayoutDesc.label = StringView("world G-buffer view bind group layout");
		viewLayoutDesc.entryCount = viewBindings;
		viewLayoutDesc.entries = viewEntries;
		w.viewBindGroupLayout = wgpuDevice().createBindGroupLayout(viewLayoutDesc);
		if (!w.viewBindGroupLayout) { return false; }

		BufferDescriptor bufferDesc = Default;
		bufferDesc.label = StringView("world uniforms");
		bufferDesc.usage = BufferUsage::Uniform | BufferUsage::CopyDst;
		bufferDesc.size = sizeof(Uniforms);
		bufferDesc.mappedAtCreation = false;
		w.uniformBuffer = wgpuDevice().createBuffer(bufferDesc);
		return (bool)w.uniformBuffer && !scope.failed();
	}

	TextureFormat gBufferFormat(int slot)
	{
		switch (slot)
		{
			case GPosition: return TextureFormat::RGBA16Float; // xyz position, w roughness
			case GNormal: return TextureFormat::RGBA16Uint;
			default: return w.hdrFormat; // color, bloom
		}
	}

	// Which color attachments a pipeline draws into; a pipeline must name
	// the formats of the pass it is used in, slot for slot.
	enum class ColorTargets
	{
		None,          // depth only (the water depth pass)
		GBuffer,       // the G-buffer's four
		GBufferMasked, // the four, nothing written: the prepass (glColorMask 0)
		Hdr,           // the HDR color alone: the sky bake and sky passes
		GBufferTransparent, // the four, the color blended, bloom masked: the transparent passes
		Surface,       // the screen, after the composite: decal, lines
		HdrMasked,     // the HDR color, nothing written: the grass count pass (roadmap G0)
		Reflection,    // O17: the half-size reflection's color and distance
	};

	uint32_t colorTargets(ColorTargets kind, const BlendState *blend, ColorTargetState (&out)[GBufferSlots])
	{
		for (ColorTargetState &t : out)
		{
			t = Default;
			t.blend = nullptr;
			t.writeMask = ColorWriteMask::All;
		}
		switch (kind)
		{
			case ColorTargets::None: return 0;
			case ColorTargets::GBuffer:
			case ColorTargets::GBufferMasked:
				for (int i = 0; i < GBufferSlots; i++)
				{
					out[i].format = gBufferFormat(i);
					if (kind == ColorTargets::GBufferMasked) { out[i].writeMask = ColorWriteMask::None; }
				}
				return GBufferSlots;
			case ColorTargets::Hdr:
				out[0].format = w.hdrFormat;
				out[0].blend = blend;
				return 1;
			case ColorTargets::GBufferTransparent:
				// GL's transparent passes: blending on the color target only,
				// the positions and normals written over, the bloom's draw
				// buffer off (milestone 17 needs the positions and normals).
				for (int i = 0; i < GBufferSlots; i++) { out[i].format = gBufferFormat(i); }
				out[GColor].blend = blend;
				out[GBloom].writeMask = ColorWriteMask::None;
				return GBufferSlots;
			case ColorTargets::Surface:
				out[0].format = wgpuSurfaceFormat();
				out[0].blend = blend;
				return 1;
			case ColorTargets::HdrMasked:
				out[0].format = gBufferFormat(GColor);
				out[0].writeMask = ColorWriteMask::None;
				return 1;
			case ColorTargets::Reflection:
				out[0].format = TextureFormat::RGBA16Float;
				out[1].format = TextureFormat::R32Float;
				return 2;
		}
		return 0;
	}

	// One pipeline of the chunk face module. What GL switches between draws
	// (depth function, blending, culling, color writes) is fixed here, so
	// each combination the passes need is its own pipeline.
	struct FacePipelineDesc
	{
		const char *label = "";
		PipelineLayout layout = nullptr;
		const char *fragmentEntry = "fs_main";
		ColorTargets targets = ColorTargets::GBuffer;
		bool blend = false;       // GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA
		bool depthWrite = true;
		CompareFunction depthCompare = CompareFunction::Less;
		CullMode cull = CullMode::Back;
		int passMode = -1;        // the WGSL `passMode` override, -1 to leave it
		float zBias = 0.f;        // the WGSL `zBias` override (vertex stage)
		const char *vertexEntry = "vs_main";
		int shadowCascade = -1;   // the WGSL `shadowCascade` override, -1 to leave it
		bool faceBuffer = true;   // false: no face arena (vs_blade reads its own storage)
		bool depth = true;        // false: no depth attachment (the grass count pass)
	};

	RenderPipeline createFacePipeline(ShaderModule module, const FacePipelineDesc &p)
	{
		// The face as the vertex stage sees it. Instance step mode: the GPU
		// moves to the next 16 bytes once per instance, not once per vertex,
		// so all four corners of a face read the same face.
		VertexAttribute attributes[2];
		attributes[0] = Default;
		attributes[0].shaderLocation = 0;               // orientation, texture
		attributes[0].format = VertexFormat::Sint16x2;
		attributes[0].offset = 0;
		attributes[1] = Default;
		attributes[1].shaderLocation = 1;               // block position (+ light, flags)
		attributes[1].format = VertexFormat::Sint32x3;
		attributes[1].offset = sizeof(int);

		VertexBufferLayout faceLayout = Default;
		faceLayout.arrayStride = faceBytes;
		faceLayout.stepMode = VertexStepMode::Instance;
		faceLayout.attributeCount = 2;
		faceLayout.attributes = attributes;

		RenderPipelineDescriptor desc = Default;
		desc.label = StringView(p.label);
		desc.layout = p.layout;
		desc.vertex.module = module;
		desc.vertex.entryPoint = StringView(p.vertexEntry);
		ConstantEntry vertexConstants[2];
		uint32_t vertexConstantCount = 0;
		if (p.zBias != 0.f)
		{
			vertexConstants[vertexConstantCount] = Default;
			vertexConstants[vertexConstantCount].key = StringView("zBias");
			vertexConstants[vertexConstantCount].value = (double)p.zBias;
			vertexConstantCount++;
		}
		if (p.shadowCascade >= 0)
		{
			vertexConstants[vertexConstantCount] = Default;
			vertexConstants[vertexConstantCount].key = StringView("shadowCascade");
			vertexConstants[vertexConstantCount].value = (double)p.shadowCascade;
			vertexConstantCount++;
		}
		desc.vertex.constantCount = vertexConstantCount;
		desc.vertex.constants = vertexConstantCount ? vertexConstants : nullptr;
		desc.vertex.bufferCount = p.faceBuffer ? 1 : 0;
		desc.vertex.buffers = p.faceBuffer ? &faceLayout : nullptr;

		// A strip per instance: 4 vertices make the face's two triangles.
		// Strips never join across instances.
		desc.primitive.topology = PrimitiveTopology::TriangleStrip;
		desc.primitive.stripIndexFormat = IndexFormat::Undefined; // no index buffer
		desc.primitive.frontFace = FrontFace::CCW;
		desc.primitive.cullMode = p.cull;
		desc.primitive.unclippedDepth = false;

		// Depth writes stay on for every pass but the solid pass after a
		// prepass (where Equal could only write what is already there).
		DepthStencilState depth = Default;
		depth.format = depthFormat;
		depth.depthWriteEnabled = p.depthWrite ? OptionalBool::True : OptionalBool::False;
		depth.depthCompare = p.depthCompare;
		depth.stencilFront.compare = CompareFunction::Always;
		depth.stencilFront.failOp = StencilOperation::Keep;
		depth.stencilFront.depthFailOp = StencilOperation::Keep;
		depth.stencilFront.passOp = StencilOperation::Keep;
		depth.stencilBack = depth.stencilFront;
		depth.stencilReadMask = 0;
		depth.stencilWriteMask = 0;
		depth.depthBias = 0;
		depth.depthBiasSlopeScale = 0.f;
		depth.depthBiasClamp = 0.f;
		desc.depthStencil = p.depth ? &depth : nullptr;

		BlendState blend = Default;
		blend.color.operation = BlendOperation::Add;
		blend.color.srcFactor = BlendFactor::SrcAlpha;
		blend.color.dstFactor = BlendFactor::OneMinusSrcAlpha;
		blend.alpha = blend.color; // glBlendFunci sets both

		ColorTargetState targets[GBufferSlots];
		const uint32_t targetCount = colorTargets(p.targets, p.blend ? &blend : nullptr, targets);

		ConstantEntry constant = Default;
		constant.key = StringView("passMode");
		constant.value = (double)p.passMode;

		// O15: no fragment entry, no fragment stage (depth only).
		FragmentState fragment = Default;
		fragment.module = module;
		fragment.entryPoint = StringView(p.fragmentEntry ? p.fragmentEntry : "");
		fragment.constantCount = p.passMode >= 0 ? 1 : 0;
		fragment.constants = p.passMode >= 0 ? &constant : nullptr;
		fragment.targetCount = targetCount;
		fragment.targets = targetCount ? targets : nullptr;
		desc.fragment = p.fragmentEntry ? &fragment : nullptr;

		desc.multisample.count = 1;
		desc.multisample.mask = 0xFFFFFFFFu;
		desc.multisample.alphaToCoverageEnabled = false;

		return wgpuDevice().createRenderPipeline(desc);
	}

	PipelineLayout createPipelineLayout(const char *label, BindGroupLayout *groups, uint32_t count)
	{
		WGPUBindGroupLayout layouts[4] = {};
		for (uint32_t i = 0; i < count && i < 4; i++) { layouts[i] = groups[i]; }
		PipelineLayoutDescriptor layoutDesc = Default;
		layoutDesc.label = StringView(label);
		layoutDesc.bindGroupLayoutCount = count;
		layoutDesc.bindGroupLayouts = layouts;
		return wgpuDevice().createPipelineLayout(layoutDesc);
	}

	// A group's instances for one of the bush's quads (chunkFaces.wgsl's
	// bushVertex): clumpTiles copies of each bare cell, or one instance per
	// tuft, from grassTuftInstanceBase. Tufts used to take clumpTiles copies
	// too and throw all but the first away in the vertex stage: 15 of every
	// 16 vertices in a tuft field, in the shadow, prepass and colour passes.
	struct BushInstances { uint32_t count = 0, first = 0; };

	// The share of the bush's cards kept `away` from the camera (as
	// chunkFaces.wgsl's bushCardsKeptShare), and from it the cards a band
	// draws: those not wholly gone at its inner edge, half a block nearer
	// for the cells right on it. The rest would only be hidden by the
	// vertex stage.
	float bushCardsKeptShare(float away)
	{
		const float a = w.grassRadius * grassBushKeepStart, b = w.grassRadius * grassBushKeepEnd;
		const float t = glm::clamp((away - a) / std::max(b - a, 0.001f), 0.f, 1.f);
		return glm::mix(1.f, w.bushKeepFar, t * t * (3.f - 2.f * t));
	}
	uint32_t bushCardsForBand(int band)
	{
		const float inner = std::max(w.grassRadius * grassBandStart[band] - 0.5f, 0.f);
		const float share = bushCardsKeptShare(inner) + 0.5f * grassBushKeepSoft;
		return std::min(w.bushQuads, (uint32_t)std::ceil(share * (float)w.bushQuads));
	}
	// Roadmap G1: what a group of the grass draws, by its band.
	bool groupDrawsBush(int g)
	{
		return w.bushQuads && (w.techniques.bushBands & grassBandBit(g / 2));
	}
	// A group's blades a cell and segments a blade: the renderer's, or the
	// curved blades' by band (roadmap G3, grassCurved*).
	struct BladeShape
	{
		uint32_t blades = 0, segments = 0;
		uint32_t vertices() const { return (2 * segments + 3) * blades; }
	};
	BladeShape bladeShape(int g)
	{
		const GrassGroup &group = w.grassGroupsNow[g];
		if (!w.techniques.curvedBlades) { return {group.bladesPerCell, group.segments}; }
		const int band = g / 2;
		const bool tuft = g % 2;
		// Steady blades: every band draws the nearest band's count (the
		// shader's curvedCount keeps them all); the segments still fall.
		const int countBand = w.techniques.steadyBlades ? 0 : band;
		const float most = tuft ? grassCurvedTuftBlades[countBand] : grassCurvedClumpBlades[countBand] * w.grassClumpsNow;
		return {(uint32_t)std::ceil(most * w.grassDensityNow),
			tuft ? grassCurvedTuftSegments[band] : grassCurvedClumpSegments[band]};
	}
	// Roadmap M6: a group's flowers, one strip of grassFlowerSlots[band]
	// slots a cell, each slot its kind's quads padded to the most of any
	// kind, six vertices a quad (grass.wgsl's flowerVertex).
	bool groupDrawsFlowers(int g)
	{
		return w.techniques.flowers && w.flowerKinds > 0 && w.flowerMaxQuads > 0 && grassFlowerSlots[g / 2] > 0;
	}
	uint32_t flowerVertices(int g) { return grassFlowerSlots[g / 2] * w.flowerMaxQuads * 6; }
	// Roadmap M8: the bands are on, so a tuft's curved blades have all given
	// way to the far cards by GrassTechniques::bandTo blocks. Where, as
	// shares of the reach: never later than the old hand-over (grass.wgsl's
	// bladeBareShare, 0.62 to 0.95).
	bool bandsOn()
	{
		const GrassTechniques &t = w.techniques;
		return t.curvedBlades && t.bands && t.bandTo > t.bandFrom && t.bandTo > 0.f && w.grassRadius > 0.f;
	}
	glm::vec2 bandShares()
	{
		const GrassTechniques &t = w.techniques;
		return {std::min(t.bandFrom / w.grassRadius, 0.62f), std::min(t.bandTo / w.grassRadius, 0.95f)};
	}
	// The turf (grass.wgsl's vs_turf): on with the curved blades, and where
	// it starts, the nearest of where a bare top's blades, a tuft's far card
	// or (no cards) a tuft's blades start giving way (turfShare). turfFarFirstVertex and turfFarFrom: keep
	// alike with grass.wgsl's.
	constexpr uint32_t turfFarFirstVertex = 64;
	// 0: every chunk draws every other layer, each walking two down
	// (turfStrand); with the walk the seven looked no different.
	constexpr double turfFarFrom = 0.0;
	// GrassTechniques::turfThin (2026-11-30): a chunk wholly past
	// turfTwoFrom draws two layers (7 and 3, each walking four down), wholly
	// past turfOneFrom one (7, walking to the top); both then a bottom layer
	// (1) that only fills in the turf's colour, drawn after all the turf on
	// its own (fs_turfFill: in the prepass it cost as much as a walking
	// layer). vs_turf tells them by firstVertex: turfFarFirstVertex times 1
	// (four layers), 2 (two), 3 (one), 4 (the fill); keep alike with
	// grass.wgsl's.
	constexpr double turfTwoFrom = 48.0;
	constexpr double turfOneFrom = 96.0;
	bool turfOn()
	{
		return w.techniques.turf && w.techniques.curvedBlades && w.grassRadius > 0.f && w.turfPrepassPipeline;
	}
	double turfStart()
	{
		const double bare = 0.62 * w.grassRadius;
		// A tuft's turf comes in as its far card goes (u.grassFar), past
		// the bare tops' start.
		if (w.techniques.farCards && w.grassFar.y > 0.f) { return bare; }
		return bandsOn() ? std::min(bare, (double)(bandShares().x * w.grassRadius)) : bare;
	}
	bool groupDrawsBlades(int g)
	{
		if (!bladeShape(g).blades) { return false; }
		// A tuft group whose band starts where its blades are gone: none
		// of them would be more than collapsed by the vertex stage.
		if (g % 2 && bandsOn() && grassBandStart[g / 2] >= bandShares().y - 1e-4f) { return false; }
		if (w.techniques.bladeBands < 0) { return !groupDrawsBush(g); }
		return (uint32_t)w.techniques.bladeBands & grassBandBit(g / 2);
	}
	// A group's bush draws, each card's: a tuft group's one, a bare
	// group's sixteen copies and (roadmap P5) four wide ones, each where
	// its band reaches its distances (grassWideFrom, grassWideTo). Returns
	// how many of `out` it filled.
	int bushInstances(int g, BushInstances out[2])
	{
		const GrassGroup &group = w.grassGroupsNow[g];
		const int band = g / 2;
		if (g % 2) { out[0] = {group.cells, grassTuftInstanceBase + group.firstCell}; return 1; }
		const bool lastBand = band + 1 >= grassBands;
		const float start = grassBandStart[band], end = lastBand ? 2.f : grassBandStart[band + 1];
		const bool wide = w.techniques.wideCopies;
		int n = 0;
		if (!wide || start < grassWideTo)
		{
			out[n++] = {group.cells * grassClumpTiles, group.firstCell * grassClumpTiles};
		}
		if (wide && end > grassWideFrom)
		{
			out[n++] = {group.cells * grassWideTiles, grassWideInstanceBase + group.firstCell * grassWideTiles};
		}
		return n;
	}

	// The grass blades' bind group layout (group 2 of vs_blade): the cells.
	bool createGrassResources()
	{
		BindGroupLayoutEntry entry = emptyEntry(0);
		entry.visibility = ShaderStage::Vertex;
		entry.buffer.type = BufferBindingType::ReadOnlyStorage;
		entry.buffer.hasDynamicOffset = false;
		entry.buffer.minBindingSize = sizeof(glm::ivec4);
		w.grassBindGroupLayout = makeLayout("world grass bind group layout", &entry, 1);

		// Roadmap G0: the grass count pass's group 3, the scene's depth and
		// two atomics (chunkFaces.wgsl's grassFragments).
		BindGroupLayoutEntry count[2] = { emptyEntry(0), emptyEntry(1) };
		count[0].visibility = ShaderStage::Fragment;
		count[0].texture.sampleType = TextureSampleType::Depth;
		count[0].texture.viewDimension = TextureViewDimension::_2D;
		count[0].texture.multisampled = false;
		count[1].visibility = ShaderStage::Fragment;
		count[1].buffer.type = BufferBindingType::Storage;
		count[1].buffer.hasDynamicOffset = false;
		count[1].buffer.minBindingSize = 8;
		w.countBindGroupLayout = makeLayout("world grass count bind group layout", count, 2);
		BufferDescriptor bufferDesc = Default;
		bufferDesc.label = StringView("world grass fragment count");
		bufferDesc.size = 8;
		bufferDesc.usage = BufferUsage::Storage | BufferUsage::CopySrc | BufferUsage::CopyDst;
		bufferDesc.mappedAtCreation = false;
		w.countBuffer = wgpuDevice().createBuffer(bufferDesc);
		bufferDesc.label = StringView("world grass fragment count read");
		bufferDesc.usage = BufferUsage::MapRead | BufferUsage::CopyDst;
		w.countReadBuffer = wgpuDevice().createBuffer(bufferDesc);
		return w.grassBindGroupLayout && w.countBindGroupLayout && w.countBuffer && w.countReadBuffer;
	}

	bool createPipelines()
	{
		ShaderModule module = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/chunkFaces.wgsl");
		if (!module) { return false; }

		ErrorScope scope("world chunk face pipelines");

		BindGroupLayout groups[2] = { w.bindGroupLayout, w.peelBindGroupLayout };
		w.pipelineLayout = createPipelineLayout("world pipeline layout", groups, 1);
		w.transparentPipelineLayout = createPipelineLayout("world transparent pipeline layout", groups, 2);
		if (!w.pipelineLayout || !w.transparentPipelineLayout) { module.release(); return false; }

		// The opaque faces (milestone 11): the depth prepass (zpass, GL_LESS,
		// color masked), then the solid pass into the G-buffer with GL_EQUAL
		// and nothing left to write to depth. Without the prepass (the
		// renderer's zprepass off), the solid pass is GL_LESS on its own.
		FacePipelineDesc prepass;
		prepass.label = "world depth prepass";
		prepass.layout = w.pipelineLayout;
		prepass.fragmentEntry = "fs_depth";
		prepass.targets = ColorTargets::GBufferMasked;
		w.prepassPipeline = createFacePipeline(module, prepass);

		// Milestone 13: the sun's shadow maps, one pipeline per cascade.
		// Depth only, no color attachment at all; the prepass's alpha test;
		// culled as GL leaves it (GL_CULL_FACE on, back faces).
		const char *const shadowLabels[shadowCascades] =
			{ "world sun shadow, cascade 0", "world sun shadow, cascade 1", "world sun shadow, cascade 2" };
		for (int i = 0; i < shadowCascades; i++)
		{
			FacePipelineDesc shadow;
			shadow.label = shadowLabels[i];
			shadow.layout = w.pipelineLayout;
			shadow.vertexEntry = "vs_shadow";
			shadow.shadowCascade = i;
			shadow.fragmentEntry = "fs_depth";
			shadow.targets = ColorTargets::None;
			w.shadowPipelines[i] = createFacePipeline(module, shadow);
			shadow.fragmentEntry = nullptr;
			w.shadowSolidPipelines[i] = createFacePipeline(module, shadow);
		}

		// Both with the frame group as well: the fog reads the sky in it.
		FacePipelineDesc opaque;
		opaque.label = "world opaque faces";
		opaque.layout = w.transparentPipelineLayout;
		opaque.depthCompare = CompareFunction::Equal;
		opaque.depthWrite = false;
		w.pipeline = createFacePipeline(module, opaque);

		opaque.label = "world opaque faces, no prepass";
		opaque.depthCompare = CompareFunction::Less;
		opaque.depthWrite = true;
		w.solidLessPipeline = createFacePipeline(module, opaque);

		// Grass blades: lit as the opaque faces are, after them, GL_LESS on
		// their own (no prepass), both sides (vs_blade turns each to face the
		// camera, but a bent tip may still show its back).
		BindGroupLayout bladeGroups[3] = { w.bindGroupLayout, w.peelBindGroupLayout, w.grassBindGroupLayout };
		w.bladePipelineLayout = createPipelineLayout("world grass blade pipeline layout", bladeGroups, 3);
		FacePipelineDesc blades;
		blades.label = "world grass blades";
		blades.layout = w.bladePipelineLayout;
		blades.vertexEntry = "vs_blade";
		blades.faceBuffer = false;
		blades.cull = CullMode::None;
		w.bladePipeline = createFacePipeline(module, blades);
		blades.label = "world grass blades, depth Equal";
		blades.depthCompare = CompareFunction::Equal;
		blades.depthWrite = false;
		w.bladeEqualPipeline = createFacePipeline(module, blades);
		blades.label = "world grass blades, depth prepass";
		blades.depthCompare = CompareFunction::Less;
		blades.depthWrite = true;
		blades.fragmentEntry = "fs_bladeDepth";
		blades.targets = ColorTargets::GBufferMasked;
		w.bladePrepassPipeline = createFacePipeline(module, blades);
		// Into the nearest shadow cascade, after its chunks: depth only.
		blades.label = "world grass blades, sun shadow cascade 0";
		blades.vertexEntry = "vs_bladeShadow";
		blades.targets = ColorTargets::None;
		w.bladeShadowPipeline = createFacePipeline(module, blades);

		// Tall grass up close: the card clump instead of the blades. A card is
		// one quad, so both sides are drawn, and the prepass cuts the empty
		// texels (fs_depth) as a face does.
		FacePipelineDesc bush;
		bush.label = "world grass bush";
		bush.layout = w.bladePipelineLayout;
		bush.vertexEntry = "vs_bush";
		bush.faceBuffer = false;
		bush.cull = CullMode::None;
		w.bushPipeline = createFacePipeline(module, bush);
		bush.label = "world grass bush, depth Equal";
		bush.depthCompare = CompareFunction::Equal;
		bush.depthWrite = false;
		w.bushEqualPipeline = createFacePipeline(module, bush);
		bush.label = "world grass bush, depth prepass";
		bush.depthCompare = CompareFunction::Less;
		bush.depthWrite = true;
		bush.fragmentEntry = "fs_depth";
		bush.targets = ColorTargets::GBufferMasked;
		w.bushPrepassPipeline = createFacePipeline(module, bush);
		bush.label = "world grass bush, sun shadow cascade 0";
		bush.vertexEntry = "vs_bushShadow";
		bush.targets = ColorTargets::None;
		w.bushShadowPipeline = createFacePipeline(module, bush);

		// Roadmap M6: the flowers, the same four with their own vertex stage.
		FacePipelineDesc flower;
		flower.label = "world grass flowers";
		flower.layout = w.bladePipelineLayout;
		flower.vertexEntry = "vs_flower";
		flower.faceBuffer = false;
		flower.cull = CullMode::None;
		w.flowerPipeline = createFacePipeline(module, flower);
		flower.label = "world grass flowers, depth Equal";
		flower.depthCompare = CompareFunction::Equal;
		flower.depthWrite = false;
		w.flowerEqualPipeline = createFacePipeline(module, flower);
		flower.label = "world grass flowers, depth prepass";
		flower.depthCompare = CompareFunction::Less;
		flower.depthWrite = true;
		flower.fragmentEntry = "fs_depth";
		flower.targets = ColorTargets::GBufferMasked;
		w.flowerPrepassPipeline = createFacePipeline(module, flower);
		flower.label = "world grass flowers, sun shadow cascade 0";
		flower.vertexEntry = "vs_flowerShadow";
		flower.targets = ColorTargets::None;
		w.flowerShadowPipeline = createFacePipeline(module, flower);

		// Shells: the same three, less the shadow. Both sides, as the demo
		// (a layer is seen from below over a ledge).
		FacePipelineDesc shells;
		shells.label = "world shells";
		shells.layout = w.bladePipelineLayout;
		shells.vertexEntry = "vs_shell";
		shells.fragmentEntry = "fs_shell";
		shells.faceBuffer = false;
		shells.cull = CullMode::None;
		w.shellPipeline = createFacePipeline(module, shells);
		shells.label = "world shells, depth Equal";
		shells.depthCompare = CompareFunction::Equal;
		shells.depthWrite = false;
		w.shellEqualPipeline = createFacePipeline(module, shells);
		shells.label = "world shells, depth prepass";
		shells.depthCompare = CompareFunction::Less;
		shells.depthWrite = true;
		shells.fragmentEntry = "fs_shellDepth";
		shells.targets = ColorTargets::GBufferMasked;
		w.shellPrepassPipeline = createFacePipeline(module, shells);

		// The turf: the chunks' grass tops as layers (vs_turf), the same
		// three. Both sides (a layer is seen from below over a ledge).
		FacePipelineDesc turf;
		turf.label = "world turf";
		turf.layout = w.transparentPipelineLayout;
		turf.vertexEntry = "vs_turf";
		turf.fragmentEntry = "fs_turf";
		turf.cull = CullMode::None;
		w.turfPipeline = createFacePipeline(module, turf);
		turf.label = "world turf, depth Equal";
		turf.depthCompare = CompareFunction::Equal;
		turf.depthWrite = false;
		w.turfEqualPipeline = createFacePipeline(module, turf);
		turf.label = "world turf, depth prepass";
		turf.layout = w.pipelineLayout;
		turf.depthCompare = CompareFunction::Less;
		turf.depthWrite = true;
		turf.fragmentEntry = "fs_turfDepth";
		turf.targets = ColorTargets::GBufferMasked;
		w.turfPrepassPipeline = createFacePipeline(module, turf);
		// The fill under a thinned chunk's layers: lit as it goes, after
		// them, with nothing discarded (fs_turfFill).
		turf.label = "world turf fill";
		turf.layout = w.transparentPipelineLayout;
		turf.fragmentEntry = "fs_turfFill";
		turf.targets = FacePipelineDesc{}.targets;
		w.turfFillPipeline = createFacePipeline(module, turf);

		// Roadmap G0: the grass drawn again to count its fragments, with the
		// prepasses' cuts and no depth (the shader compares with the
		// scene's), into the HDR color with nothing written.
		BindGroupLayout countGroups[4] = { w.bindGroupLayout, w.peelBindGroupLayout, w.grassBindGroupLayout,
			w.countBindGroupLayout };
		w.countPipelineLayout = createPipelineLayout("world grass count pipeline layout", countGroups, 4);
		FacePipelineDesc count;
		count.layout = w.countPipelineLayout;
		count.faceBuffer = false;
		count.cull = CullMode::None;
		count.depth = false;
		count.targets = ColorTargets::HdrMasked;
		count.label = "world grass bush, fragment count";
		count.vertexEntry = "vs_bush";
		count.fragmentEntry = "fs_bushCount";
		w.bushCountPipeline = createFacePipeline(module, count);
		count.label = "world grass blades, fragment count";
		count.vertexEntry = "vs_blade";
		count.fragmentEntry = "fs_bladeCount";
		w.bladeCountPipeline = createFacePipeline(module, count);
		count.label = "world shells, fragment count";
		count.vertexEntry = "vs_shell";
		count.fragmentEntry = "fs_shellCount";
		w.shellCountPipeline = createFacePipeline(module, count);
		count.label = "world grass flowers, fragment count";
		count.vertexEntry = "vs_flower";
		count.fragmentEntry = "fs_bushCount";
		w.flowerCountPipeline = createFacePipeline(module, count);

		// Pass 4: water into the peel depth, no color (glColorMask 0).
		FacePipelineDesc waterDepth;
		waterDepth.label = "world water depth";
		waterDepth.layout = w.pipelineLayout;
		waterDepth.fragmentEntry = "fs_waterDepth";
		waterDepth.targets = ColorTargets::None;
		w.waterDepthPipeline = createFacePipeline(module, waterDepth);

		// Pass 5: the peel, blended, GL_LESS, culled, into the G-buffer.
		// fs_blend reads the half-size reflections (O17), so group 2 too.
		BindGroupLayout blendGroups[3] = { w.bindGroupLayout, w.peelBindGroupLayout, w.reflectionBindGroupLayout };
		w.blendPipelineLayout = createPipelineLayout("world transparent blend pipeline layout", blendGroups, 3);
		FacePipelineDesc peel;
		peel.label = "world transparent peel";
		peel.layout = w.blendPipelineLayout;
		peel.fragmentEntry = "fs_blend";
		peel.targets = ColorTargets::GBufferTransparent;
		peel.blend = true;
		peel.passMode = 0;
		w.peelPipeline = createFacePipeline(module, peel);

		// Pass 7: everything transparent, GL_LEQUAL, no culling.
		FacePipelineDesc final = peel;
		final.label = "world transparent final";
		final.depthCompare = CompareFunction::LessEqual;
		final.cull = CullMode::None;
		final.passMode = 1;
		w.finalPeelPipeline = createFacePipeline(module, final);

		final.label = "world transparent final, no peel";
		final.passMode = 2;
		w.finalPlainPipeline = createFacePipeline(module, final);

		// O17: the transparent faces again, at half size, for their
		// reflections: the nearest that mirrors (fs_reflect drops the rest)
		// by its own half-size depth, no culling as the final pass.
		BindGroupLayout reflectionGroups[3] = { w.bindGroupLayout, w.peelBindGroupLayout,
			w.reflectionSourceBindGroupLayout };
		w.reflectionPipelineLayout = createPipelineLayout("world reflection pipeline layout", reflectionGroups, 3);
		FacePipelineDesc reflection;
		reflection.label = "world transparent reflections";
		reflection.layout = w.reflectionPipelineLayout;
		reflection.fragmentEntry = "fs_reflect";
		reflection.targets = ColorTargets::Reflection;
		reflection.cull = CullMode::None;
		reflection.passMode = 3;
		w.reflectionPipeline = createFacePipeline(module, reflection);
		// And the same marching the depth pyramid (ssrHizMarch).
		reflection.label = "world transparent reflections, hi-z";
		reflection.passMode = 4;
		w.reflectionHizPipeline = createFacePipeline(module, reflection);

		// The crack decal: drawn after the world with GL_LEQUAL, culled, and
		// zpass.vert's bias.
		BindGroupLayout decalGroups[2] = { w.bindGroupLayout, w.decalBindGroupLayout };
		w.decalPipelineLayout = createPipelineLayout("world decal pipeline layout", decalGroups, 2);
		FacePipelineDesc decal;
		decal.label = "world crack decal";
		decal.layout = w.decalPipelineLayout;
		decal.fragmentEntry = "fs_decal";
		decal.targets = ColorTargets::Surface;
		decal.depthCompare = CompareFunction::LessEqual;
		decal.zBias = -0.000001f;
		w.decalPipeline = createFacePipeline(module, decal);

		const bool invalid = scope.failed(); // a rejected pipeline can still be non-null
		module.release();
		return w.pipeline && w.waterDepthPipeline && w.peelPipeline && w.finalPeelPipeline
			&& w.finalPlainPipeline && w.reflectionPipeline && w.reflectionHizPipeline && w.decalPipeline && w.shadowPipelines[0] && w.shadowPipelines[1]
			&& w.shadowPipelines[2] && w.bladePipeline && w.bladeEqualPipeline && w.bladePrepassPipeline && w.bladeShadowPipeline
			&& w.bushPipeline && w.bushEqualPipeline && w.bushPrepassPipeline && w.bushShadowPipeline
			&& w.shellPipeline && w.shellEqualPipeline && w.shellPrepassPipeline
			&& w.turfPipeline && w.turfEqualPipeline && w.turfPrepassPipeline
			&& w.bushCountPipeline && w.bladeCountPipeline && w.shellCountPipeline
			&& w.flowerPipeline && w.flowerEqualPipeline && w.flowerPrepassPipeline && w.flowerShadowPipeline
			&& w.flowerCountPipeline && !invalid;
	}

	// The dropped block cubes and the gizmo lines (entities.wgsl).
	bool createEntityPipelines()
	{
		ShaderModule module = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/entities.wgsl");
		if (!module) { return false; }

		ErrorScope scope("world entity pipelines");

		BindGroupLayout cubeGroups[2] = { w.bindGroupLayout, w.cubeBindGroupLayout };
		w.cubePipelineLayout = createPipelineLayout("world cube pipeline layout", cubeGroups, 2);
		if (!w.cubePipelineLayout) { module.release(); return false; }

		DepthStencilState depth = Default;
		depth.format = depthFormat;
		depth.depthWriteEnabled = OptionalBool::True;
		depth.depthCompare = CompareFunction::Less;
		depth.stencilFront.compare = CompareFunction::Always;
		depth.stencilFront.failOp = StencilOperation::Keep;
		depth.stencilFront.depthFailOp = StencilOperation::Keep;
		depth.stencilFront.passOp = StencilOperation::Keep;
		depth.stencilBack = depth.stencilFront;
		depth.stencilReadMask = 0;
		depth.stencilWriteMask = 0;
		depth.depthBias = 0;
		depth.depthBiasSlopeScale = 0.f;
		depth.depthBiasClamp = 0.f;

		// Cubes, models and items write the G-buffer, as GL's entity shaders
		// write fboMain's five targets; lines draw on the screen.
		ColorTargetState gBufferTargets[GBufferSlots];
		ColorTargetState surfaceTargets[GBufferSlots];
		const uint32_t gBufferTargetCount = colorTargets(ColorTargets::GBuffer, nullptr, gBufferTargets);
		colorTargets(ColorTargets::Surface, nullptr, surfaceTargets);

		FragmentState fragment = Default;
		fragment.module = module;
		fragment.constantCount = 0;
		fragment.constants = nullptr;
		fragment.targetCount = gBufferTargetCount;
		fragment.targets = gBufferTargets;

		// Cubes: no vertex buffers, everything from storage. Back faces culled,
		// as GL draws entities: every triangle of vertexDataOriginal winds
		// counter-clockwise seen from outside, so cut-out textures show the
		// ground through the cube, not its inside.
		RenderPipelineDescriptor desc = Default;
		desc.label = StringView("world block cubes");
		desc.layout = w.cubePipelineLayout;
		desc.vertex.module = module;
		desc.vertex.entryPoint = StringView("vs_cube");
		desc.vertex.constantCount = 0;
		desc.vertex.constants = nullptr;
		desc.vertex.bufferCount = 0;
		desc.vertex.buffers = nullptr;
		desc.primitive.topology = PrimitiveTopology::TriangleList;
		desc.primitive.stripIndexFormat = IndexFormat::Undefined;
		desc.primitive.frontFace = FrontFace::CCW;
		desc.primitive.cullMode = CullMode::Back;
		desc.primitive.unclippedDepth = false;
		desc.depthStencil = &depth;
		fragment.entryPoint = StringView("fs_cube");
		desc.fragment = &fragment;
		desc.multisample.count = 1;
		desc.multisample.mask = 0xFFFFFFFFu;
		desc.multisample.alphaToCoverageEnabled = false;
		w.cubePipeline = wgpuDevice().createRenderPipeline(desc);

		// Lines: camera-relative points, two per segment, GL_LEQUAL. WebGPU
		// lines are one pixel wide (GL asked for 10, which macOS ignores too).
		VertexAttribute pointAttribute = Default;
		pointAttribute.shaderLocation = 0;
		pointAttribute.format = VertexFormat::Float32x3;
		pointAttribute.offset = 0;
		VertexBufferLayout pointLayout = Default;
		pointLayout.arrayStride = sizeof(glm::vec3);
		pointLayout.stepMode = VertexStepMode::Vertex;
		pointLayout.attributeCount = 1;
		pointLayout.attributes = &pointAttribute;

		desc.label = StringView("world gizmo lines");
		desc.layout = w.pipelineLayout; // group 0 only
		desc.vertex.entryPoint = StringView("vs_line");
		desc.vertex.bufferCount = 1;
		desc.vertex.buffers = &pointLayout;
		desc.primitive.topology = PrimitiveTopology::LineList;
		desc.primitive.cullMode = CullMode::None; // lines have no facing
		depth.depthCompare = CompareFunction::LessEqual;
		fragment.entryPoint = StringView("fs_line");
		fragment.targetCount = 1;
		fragment.targets = surfaceTargets;
		w.linePipeline = wgpuDevice().createRenderPipeline(desc);
		fragment.targetCount = gBufferTargetCount;
		fragment.targets = gBufferTargets;

		// Models and items: indexed or not, both culled like nothing (GL's
		// hand is mirrored with scale(-1, 1, 1), which turns its winding
		// inside out; depth sorts closed meshes either way).
		BindGroupLayout entityGroups[3] = { w.bindGroupLayout, w.entityBindGroupLayout, w.textureBindGroupLayout };
		{
			WGPUBindGroupLayout layouts[3] = { entityGroups[0], entityGroups[1], entityGroups[2] };
			PipelineLayoutDescriptor layoutDesc = Default;
			layoutDesc.label = StringView("world entity pipeline layout");
			layoutDesc.bindGroupLayoutCount = 3;
			layoutDesc.bindGroupLayouts = layouts;
			w.entityPipelineLayout = wgpuDevice().createPipelineLayout(layoutDesc);
		}
		if (!w.entityPipelineLayout) { module.release(); return false; }

		VertexAttribute modelAttributes[4];
		for (int i = 0; i < 4; i++) { modelAttributes[i] = Default; modelAttributes[i].shaderLocation = i; }
		modelAttributes[0].format = VertexFormat::Float32x3; modelAttributes[0].offset = 0;  // position
		modelAttributes[1].format = VertexFormat::Float32x3; modelAttributes[1].offset = 12; // normal
		modelAttributes[2].format = VertexFormat::Float32x2; modelAttributes[2].offset = 24; // uv
		modelAttributes[3].format = VertexFormat::Sint16x2;  modelAttributes[3].offset = 32; // bone, texture
		VertexBufferLayout modelLayout = Default;
		modelLayout.arrayStride = 36; // model.cpp's Data
		modelLayout.stepMode = VertexStepMode::Vertex;
		modelLayout.attributeCount = 4;
		modelLayout.attributes = modelAttributes;

		depth.depthCompare = CompareFunction::Less;
		desc.label = StringView("world models");
		desc.layout = w.entityPipelineLayout;
		desc.vertex.entryPoint = StringView("vs_model");
		desc.vertex.bufferCount = 1;
		desc.vertex.buffers = &modelLayout;
		desc.primitive.topology = PrimitiveTopology::TriangleList;
		desc.primitive.cullMode = CullMode::None;
		fragment.entryPoint = StringView("fs_model");
		w.modelPipeline = wgpuDevice().createRenderPipeline(desc);

		VertexBufferLayout itemLayout = modelLayout;
		itemLayout.arrayStride = 8 * sizeof(float);
		itemLayout.attributeCount = 3;
		desc.label = StringView("world items");
		desc.vertex.entryPoint = StringView("vs_item");
		desc.vertex.buffers = &itemLayout;
		fragment.entryPoint = StringView("fs_item");
		w.itemPipeline = wgpuDevice().createRenderPipeline(desc);

		const bool invalid = scope.failed();
		module.release();
		return w.cubePipeline && w.linePipeline && w.modelPipeline && w.itemPipeline && !invalid;
	}

	// The composite and the debug views (gbufferView.wgsl): one pipeline per
	// view, the `view` override picking the attachment. All draw into
	// targets of the surface's format (the surface, or wgpu2d render
	// targets), with no depth and no blending.
	bool createViewPipelines()
	{
		ShaderModule module = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/gbufferView.wgsl");
		if (!module) { return false; }

		ErrorScope scope("world G-buffer view pipelines");

		w.viewPipelineLayout = createPipelineLayout("world G-buffer view pipeline layout", &w.viewBindGroupLayout, 1);
		if (!w.viewPipelineLayout) { module.release(); return false; }

		ColorTargetState target = Default;
		target.format = wgpuSurfaceFormat();
		target.blend = nullptr;
		target.writeMask = ColorWriteMask::All;

		for (int i = 0; i < gBufferViewCount; i++)
		{
			ConstantEntry constant = Default;
			constant.key = StringView("view");
			constant.value = (double)i;

			FragmentState fragment = Default;
			fragment.module = module;
			fragment.entryPoint = StringView("fs_view");
			fragment.constantCount = 1;
			fragment.constants = &constant;
			fragment.targetCount = 1;
			fragment.targets = &target;

			RenderPipelineDescriptor desc = Default;
			desc.label = StringView(gBufferViewLabels[i]);
			desc.layout = w.viewPipelineLayout;
			desc.vertex.module = module;
			desc.vertex.entryPoint = StringView("vs_fullscreen");
			desc.vertex.constantCount = 0;
			desc.vertex.constants = nullptr;
			desc.vertex.bufferCount = 0;
			desc.vertex.buffers = nullptr;
			desc.primitive.topology = PrimitiveTopology::TriangleList;
			desc.primitive.stripIndexFormat = IndexFormat::Undefined;
			desc.primitive.frontFace = FrontFace::CCW;
			desc.primitive.cullMode = CullMode::None;
			desc.primitive.unclippedDepth = false;
			desc.depthStencil = nullptr;
			desc.fragment = &fragment;
			desc.multisample.count = 1;
			desc.multisample.mask = 0xFFFFFFFFu;
			desc.multisample.alphaToCoverageEnabled = false;
			w.viewPipelines[i] = wgpuDevice().createRenderPipeline(desc);
			if (!w.viewPipelines[i]) { break; }
		}

		const bool invalid = scope.failed();
		module.release();
		for (RenderPipeline &pipeline : w.viewPipelines) { if (!pipeline) { return false; } }
		return !invalid;
	}

	// ---- Pass dump: OURCRAFT_PASS_DUMP=N ----------------------------------
	//
	// A way to see how one frame is drawn, step by step, without a GPU
	// debugger. On the world's Nth frame each step's target is copied out as
	// the frame records it (a copy runs in order with the passes, so it
	// holds what the target held at that point), and at the start of the
	// next frame the copies are mapped, made viewable and written as PNGs to
	// passDump-frameN/ in the working directory, with an index.tsv in frame
	// order. The final image, UI included, comes from wgpu2d's frame capture.
	//
	// Every target needs CopySrc for this, which dumpUsage adds only while
	// the variable is set, so a normal run creates the textures as before.

	// How a target's texels become an image a screen can show.
	enum class DumpKind
	{
		Scene,    // linear HDR color: the exposure, an ACES fit, sRGB (as gbufferView's view 0)
		Linear,   // linear light (bloom, god rays): clamped, sRGB
		Display,  // already display values (the tone mapped image)
		Position, // view-space position: |xyz| / 32 blocks, as gbufferView's view 1
		Normal,   // packNormal's rgba16uint back to 0..1
		Depth,    // the camera's depth as distance, square-rooted (gbufferView's view 5)
		Shadow,   // an orthographic shadow map: stretched over the depths it holds
		Gray,     // one channel, as it is (the AO)
	};

	struct DumpShot
	{
		std::string file, step;
		Buffer buffer = nullptr;
		uint32_t width = 0, height = 0, rowBytes = 0, texelBytes = 0;
		TextureFormat format = TextureFormat::Undefined;
		DumpKind kind = DumpKind::Scene;
		bool mapped = false, failed = false;
	};

	struct PassDump
	{
		bool active = false;      // recording this frame's copies
		bool written = false;     // done; one dump per run
		float exposure = 1.f, nearPlane = 0.1f, farPlane = 1000.f;
		std::vector<DumpShot> shots;
	};
	PassDump dump;

	// The world frame to dump (1 is the first), or 0 for none.
	long long dumpFrame()
	{
		static const long long frame = []
		{
			const char *env = std::getenv("OURCRAFT_PASS_DUMP");
			return env && *env ? std::max(0LL, std::atoll(env)) : 0LL;
		}();
		return frame;
	}

	bool dumpWanted() { return dumpFrame() > 0; }

	TextureUsage dumpUsage() { return dumpWanted() ? TextureUsage::CopySrc : TextureUsage::None; }

	uint32_t dumpTexelBytes(TextureFormat format)
	{
		switch (format)
		{
			case TextureFormat::R8Unorm: return 1;
			case TextureFormat::RG11B10Ufloat:
			case TextureFormat::RGBA8Unorm:
			case TextureFormat::Depth32Float: return 4;
			case TextureFormat::RGBA16Float:
			case TextureFormat::RGBA16Uint: return 8;
			default: return 0;
		}
	}

	// Records a copy of `texture`'s mip `mip` as it stands at this point in
	// the frame. Outside a pass only: `encoder` must have none open.
	void dumpTexture(CommandEncoder encoder, Texture texture, DumpKind kind, const char *name, const char *step,
		uint32_t mip = 0)
	{
		if (!dump.active || !encoder || !texture) { return; }
		DumpShot shot;
		shot.format = texture.getFormat();
		shot.texelBytes = dumpTexelBytes(shot.format);
		shot.width = std::max(1u, texture.getWidth() >> mip);
		shot.height = std::max(1u, texture.getHeight() >> mip);
		shot.kind = kind;
		shot.step = step;
		char file[96];
		std::snprintf(file, sizeof(file), "%02d-%s.png", (int)dump.shots.size() + 1, name);
		shot.file = file;
		if (!shot.texelBytes)
		{
			std::cout << "pass dump: " << name << ": format " << (int)shot.format << " is not handled\n";
			return;
		}
		shot.rowBytes = (shot.width * shot.texelBytes + 255) & ~255u; // copies want 256-byte rows

		BufferDescriptor desc = Default;
		desc.label = StringView("world pass dump");
		desc.usage = BufferUsage::CopyDst | BufferUsage::MapRead;
		desc.size = (uint64_t)shot.rowBytes * shot.height;
		desc.mappedAtCreation = false;
		shot.buffer = wgpuDevice().createBuffer(desc);
		if (!shot.buffer) { return; }

		TexelCopyTextureInfo from = Default;
		from.texture = texture;
		from.mipLevel = mip;
		from.origin = { 0, 0, 0 };
		from.aspect = shot.format == TextureFormat::Depth32Float ? TextureAspect::DepthOnly : TextureAspect::All;
		TexelCopyBufferInfo to = Default;
		to.buffer = shot.buffer;
		to.layout.offset = 0;
		to.layout.bytesPerRow = shot.rowBytes;
		to.layout.rowsPerImage = shot.height;
		Extent3D size = { shot.width, shot.height, 1 };
		encoder.copyTextureToBuffer(from, to, size);
		dump.shots.push_back(std::move(shot));
	}

	float dumpToSrgb(float c)
	{
		c = std::clamp(c, 0.f, 1.f);
		return c < 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.f / 2.4f) - 0.055f;
	}

	// gbufferView.wgsl's acesFitted.
	glm::vec3 dumpAces(glm::vec3 c)
	{
		// The WGSL builds its matrices column by column and transposes them
		// to use; glm's constructor is also column by column, so the same.
		const glm::mat3 in(0.59719f, 0.35458f, 0.04823f, 0.07600f, 0.90834f, 0.01566f,
			0.02840f, 0.13383f, 0.83777f);
		const glm::mat3 out(1.60475f, -0.53108f, -0.07367f, -0.10208f, 1.10813f,
			-0.00605f, -0.00327f, -0.07276f, 1.07602f);
		c = glm::transpose(in) * c;
		const glm::vec3 a = c * (c + 0.0245786f) - 0.000090537f;
		const glm::vec3 b = c * (0.983729f * c + 0.4329510f) + 0.238081f;
		c = glm::transpose(out) * (a / b);
		return glm::clamp(c, glm::vec3(0.f), glm::vec3(1.f));
	}

	// One texel as numbers: rgb (or depth in x), whatever the format.
	glm::vec4 dumpTexel(const DumpShot &shot, const uint8_t *p)
	{
		switch (shot.format)
		{
			case TextureFormat::R8Unorm: return glm::vec4(p[0] / 255.f);
			case TextureFormat::RGBA8Unorm: return glm::vec4(p[0], p[1], p[2], p[3]) / 255.f;
			case TextureFormat::RG11B10Ufloat:
			{
				uint32_t packed = 0;
				std::memcpy(&packed, p, 4);
				return glm::vec4(glm::unpackF2x11_1x10(packed), 1.f);
			}
			case TextureFormat::Depth32Float:
			{
				float d = 0;
				std::memcpy(&d, p, 4);
				return glm::vec4(d);
			}
			case TextureFormat::RGBA16Float:
			{
				uint16_t h[4];
				std::memcpy(h, p, 8);
				return glm::vec4(glm::unpackHalf1x16(h[0]), glm::unpackHalf1x16(h[1]),
					glm::unpackHalf1x16(h[2]), glm::unpackHalf1x16(h[3]));
			}
			case TextureFormat::RGBA16Uint:
			{
				uint16_t u[4];
				std::memcpy(u, p, 8);
				return glm::vec4(u[0], u[1], u[2], u[3]);
			}
			default: return glm::vec4(0.f);
		}
	}

	std::vector<uint8_t> dumpImage(const DumpShot &shot, const uint8_t *data)
	{
		const size_t count = (size_t)shot.width * shot.height;
		std::vector<glm::vec4> texels(count);
		for (uint32_t y = 0; y < shot.height; y++)
		{
			const uint8_t *row = data + (size_t)y * shot.rowBytes;
			for (uint32_t x = 0; x < shot.width; x++)
			{
				texels[(size_t)y * shot.width + x] = dumpTexel(shot, row + (size_t)x * shot.texelBytes);
			}
		}

		// A shadow map's depths sit in a narrow band; stretch over what was drawn.
		float low = 1.f, high = 0.f;
		if (shot.kind == DumpKind::Shadow)
		{
			for (const glm::vec4 &t : texels)
			{
				if (t.x < depthClear) { low = std::min(low, t.x); high = std::max(high, t.x); }
			}
		}

		std::vector<uint8_t> rgba(count * 4);
		for (size_t i = 0; i < count; i++)
		{
			const glm::vec4 t = texels[i];
			glm::vec3 c(0.f);
			switch (shot.kind)
			{
				case DumpKind::Scene:
				{
					const glm::vec3 m = dumpAces(glm::vec3(t) * dump.exposure);
					c = glm::vec3(dumpToSrgb(m.r), dumpToSrgb(m.g), dumpToSrgb(m.b));
					break;
				}
				case DumpKind::Linear: c = glm::vec3(dumpToSrgb(t.r), dumpToSrgb(t.g), dumpToSrgb(t.b)); break;
				case DumpKind::Display: c = glm::clamp(glm::vec3(t), glm::vec3(0.f), glm::vec3(1.f)); break;
				case DumpKind::Position: c = glm::clamp(glm::abs(glm::vec3(t)) / 32.f, glm::vec3(0.f), glm::vec3(1.f)); break;
				case DumpKind::Normal: c = glm::vec3(t) / 65536.f; break;
				case DumpKind::Depth:
				{
					const float n = dump.nearPlane, f = dump.farPlane;
					const float distance = n * f / (f - t.x * (f - n));
					c = glm::vec3(std::sqrt(std::clamp(distance / f, 0.f, 1.f)));
					break;
				}
				case DumpKind::Shadow:
					c = glm::vec3(t.x >= depthClear || high <= low ? 1.f : (t.x - low) / (high - low));
					break;
				case DumpKind::Gray: c = glm::vec3(t.r); break;
			}
			for (int k = 0; k < 3; k++) { rgba[i * 4 + k] = (uint8_t)std::lround(std::clamp(c[k], 0.f, 1.f) * 255.f); }
			rgba[i * 4 + 3] = 255;
		}
		return rgba;
	}

	const char *dumpFormatName(TextureFormat format)
	{
		switch (format)
		{
			case TextureFormat::R8Unorm: return "r8unorm";
			case TextureFormat::RGBA8Unorm: return "rgba8unorm";
			case TextureFormat::RG11B10Ufloat: return "rg11b10ufloat";
			case TextureFormat::Depth32Float: return "depth32float";
			case TextureFormat::RGBA16Float: return "rgba16float";
			case TextureFormat::RGBA16Uint: return "rgba16uint";
			default: return "?";
		}
	}

	// At the start of a frame: the dump frame's copies (now submitted) read
	// back and written; then, if this is the dump frame, start recording.
	void dumpFrameStart(const Camera &camera, const Lighting &lighting)
	{
		if (!dumpWanted() || dump.written) { return; }

		if (dump.active)
		{
			dump.active = false;
			dump.written = true;
			const std::string dir = "passDump-frame" + std::to_string(dumpFrame());
			std::error_code ec;
			std::filesystem::create_directories(dir, ec);

			for (DumpShot &shot : dump.shots)
			{
				if (!shot.buffer) { continue; }
				WGPUBufferMapCallbackInfo info = {};
				info.mode = WGPUCallbackMode_AllowProcessEvents;
				info.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *target, void *)
				{
					DumpShot &s = *static_cast<DumpShot *>(target);
					if (status == WGPUMapAsyncStatus_Success) { s.mapped = true; } else { s.failed = true; }
				};
				info.userdata1 = &shot;
				wgpuBufferMapAsync(shot.buffer, WGPUMapMode_Read, 0, (size_t)shot.rowBytes * shot.height, info);
			}
			// A one-off, so it waits: the frame's work done, every mapping called back.
			for (int i = 0; i < 100; i++)
			{
				wgpuDevicePoll(wgpuDevice(), true, nullptr);
				if (std::all_of(dump.shots.begin(), dump.shots.end(),
					[](const DumpShot &s) { return !s.buffer || s.mapped || s.failed; })) { break; }
			}

			std::ofstream index(dir + "/index.tsv");
			index << "file\tstep\twidth\theight\tformat\n";
			for (DumpShot &shot : dump.shots)
			{
				if (!shot.buffer) { continue; }
				if (shot.mapped)
				{
					const size_t bytes = (size_t)shot.rowBytes * shot.height;
					if (const void *data = wgpuBufferGetConstMappedRange(shot.buffer, 0, bytes))
					{
						const std::vector<uint8_t> rgba = dumpImage(shot, static_cast<const uint8_t *>(data));
						stbi_write_png((dir + "/" + shot.file).c_str(), (int)shot.width, (int)shot.height, 4,
							rgba.data(), (int)shot.width * 4);
						index << shot.file << '\t' << shot.step << '\t' << shot.width << '\t' << shot.height << '\t'
							<< dumpFormatName(shot.format) << '\n';
					}
					shot.buffer.unmap();
				}
				else
				{
					std::cout << "pass dump: " << shot.file << " never mapped\n";
				}
				shot.buffer.release();
			}

			// The finished frame, UI and final effects included (requested below).
			std::vector<unsigned char> pixels;
			int width = 0, height = 0;
			if (wgpuTakeFrameCapture(pixels, width, height))
			{
				const std::string file = "99-final.png";
				stbi_write_png((dir + "/" + file).c_str(), width, height, 4, pixels.data(), width * 4);
				index << file << "\tThe finished frame on screen: the world, the decal and gizmo lines, "
					"the HUD and menus, and any final effect\t" << width << '\t' << height << "\tsurface\n";
			}

			// The frame's numbers, from the world's own counters.
			std::ofstream stats(dir + "/stats.txt");
			stats << "draw calls (chunks)\t" << w.lastDrawCalls << "\n"
				<< "visible chunks\t" << w.lastVisibleChunks << "\n"
				<< "opaque faces\t" << w.lastFacesDrawn << "\n"
				<< "transparent faces\t" << w.lastTransparentFacesDrawn << "\n"
				<< "model draws\t" << w.lastModelDraws << "\n"
				<< "item draws\t" << w.lastItemDraws << "\n";
			for (int i = 0; i < shadowCascades; i++)
			{
				stats << "shadow cascade " << i << "\t" << w.lastShadowChunks[i] << " chunks, "
					<< w.lastShadowFaces[i] << " faces\n";
			}
			stats << "exposure\t" << dump.exposure << "\n";
			dump.shots.clear();
			std::cout << "pass dump: wrote " << dir << "\n";
			return;
		}

		if ((long long)w.renderedFrames + 1 == dumpFrame())
		{
			dump.active = true;
			dump.exposure = lighting.exposure;
			dump.nearPlane = camera.closePlane;
			dump.farPlane = camera.farPlane;
			wgpuRequestFrameCapture();
			std::cout << "pass dump: recording world frame " << dumpFrame() << "\n";
		}
	}

	// ---- Roadmap G0: GPU time per pass -----------------------------------

	// The group a pass's time is shown under, by the pass's label; nullptr
	// for a pass outside the frame (the block icons, the block textures:
	// their own command buffers), which is not timed. String literals, so a
	// group is the same pointer wherever it comes from.
	const char *timerGroup(const char *label)
	{
		if (!label) { return nullptr; }
		static const std::pair<const char *, const char *> groups[] = {
			{"world sun shadow pass 0", "shadow 0"}, {"world sun shadow pass 1", "shadow 1"},
			{"world sun shadow pass 2", "shadow 2"},
			{"world sky bake pass", "sky"}, {"world sky pass", "sky"},
			{"world opaque pass", "opaque"},
			{"world grass pass", "grass"},
			{"world grass count pass", "grass count"},
			{"world entity pass", "entities"},
			// O17: the water's depth and peel apart from the last pass (until
			// then all three were "transparent").
			{"world water depth pass", "water depth"}, {"world peel pass", "water peel"},
			{"world reflection pass", "reflections"},
			{"world transparent pass", "transparent"},
			{"world snow pass", "snow"},
			{"world precipitation pass", "weather"}, {"world weather draw pass", "weather"},
			{"world weather simulation pass", "weather"},
			{"world sun and moon pass", "sun"}, {"world god rays sun pass", "sun"},
			{"world god rays mask", "sun"}, {"world god rays blur", "sun"},
			{"world exposure average", "post"},
			{"world bloom filter", "bloom"}, {"world bloom down", "bloom"}, {"world bloom tent", "bloom"},
			{"world bloom blur", "bloom"}, {"world bloom up", "bloom"}, {"world bloom apply", "bloom"},
			{"world hbao", "ao"}, {"world hbao apply", "ao"},
			{"world taa resolve", "taa"}, {"world taa copy", "taa"},
			{"world dof focus", "dof"}, {"world dof prepare", "dof"}, {"world dof gather", "dof"},
			{"world dof fill", "dof"}, {"world dof composite", "dof"},
			{"world last frame color", "post"}, {"world underwater warp", "post"},
			{"world tone map pass", "post"},
			{"world G-buffer view", "debug views"},
		};
		for (const auto &g : groups) { if (std::strcmp(g.first, label) == 0) { return g.second; } }
		// The bloom's passes carry their level in the label.
		if (std::strncmp(label, "world bloom", 11) == 0) { return "bloom"; }
		return nullptr;
	}

	bool ensureTimer()
	{
		if (w.timerSet) { return true; }
		static bool refused = false;
		if (refused) { return false; }
		if (!wgpuDevice().hasFeature(FeatureName::TimestampQuery))
		{
			refused = true;
			std::cout << "WebGPU GPU timing: the device has no TimestampQuery\n";
			return false;
		}
		QuerySetDescriptor desc = Default;
		desc.label = StringView("world pass timestamps");
		desc.type = QueryType::Timestamp;
		desc.count = 2 * World::timerPasses;
		w.timerSet = wgpuDevice().createQuerySet(desc);

		BufferDescriptor bufferDesc = Default;
		bufferDesc.label = StringView("world pass timestamps resolved");
		bufferDesc.size = 2 * World::timerPasses * sizeof(uint64_t);
		bufferDesc.usage = BufferUsage::QueryResolve | BufferUsage::CopySrc;
		bufferDesc.mappedAtCreation = false;
		w.timerResolveBuffer = wgpuDevice().createBuffer(bufferDesc);
		bufferDesc.label = StringView("world pass timestamps read");
		bufferDesc.usage = BufferUsage::MapRead | BufferUsage::CopyDst;
		for (Buffer &b : w.timerReadBuffers) { b = wgpuDevice().createBuffer(bufferDesc); }
		if (!w.timerSet || !w.timerResolveBuffer || !w.timerReadBuffers[World::timerRing - 1])
		{
			refused = true;
			std::cout << "WebGPU GPU timing: could not make the query set\n";
			return false;
		}
		std::cout << "WebGPU GPU timing: on (" << World::timerPasses << " passes a frame, "
			<< World::timerRing << " readbacks in flight)\n";
		return true;
	}

	// At the start of a frame: timed if timing is on and a read buffer is free.
	void startTimedFrame()
	{
		w.timerSlot = -1;
		w.timerNow.count = 0;
		if (!w.timerWanted || !ensureTimer()) { return; }
		for (uint32_t k = 0; k < World::timerRing; k++)
		{
			if (w.timerStates[k] == World::Readback::Idle) { w.timerSlot = (int)k; break; }
		}
		w.timerNow.cpuTime = std::chrono::steady_clock::now();
		w.timerNow.traceFrame = frameTrace::frameIndex();
	}

	// The next pass's timestamp writes, for its descriptor: nullptr when the
	// frame is not timed, the pass is not one of the frame's, or the set is full.
	const WGPURenderPassTimestampWrites *timePass(const char *label)
	{
		const char *group = timerGroup(label);
		if (w.timerSlot < 0 || !group || w.timerNow.count >= World::timerPasses) { return nullptr; }
		const uint32_t i = w.timerNow.count++;
		w.timerNow.names[i] = group;
		WGPURenderPassTimestampWrites &t = w.timerWrites[i];
		t.querySet = w.timerSet;
		t.beginningOfPassWriteIndex = 2 * i;
		t.endOfPassWriteIndex = 2 * i + 1;
		return &t;
	}

	const WGPUComputePassTimestampWrites *timeComputePass(const char *label)
	{
		const char *group = timerGroup(label);
		if (w.timerSlot < 0 || !group || w.timerNow.count >= World::timerPasses) { return nullptr; }
		const uint32_t i = w.timerNow.count++;
		w.timerNow.names[i] = group;
		WGPUComputePassTimestampWrites &t = w.timerComputeWrites[i];
		t.querySet = w.timerSet;
		t.beginningOfPassWriteIndex = 2 * i;
		t.endOfPassWriteIndex = 2 * i + 1;
		return &t;
	}

	// After the frame's last timed pass: the timestamps resolved and copied
	// out, for serviceReadback to read a few frames on.
	void finishTimedFrame(CommandEncoder encoder)
	{
		if (w.timerSlot < 0) { return; }
		const int slot = w.timerSlot;
		w.timerSlot = -1;
		if (!w.timerNow.count || !encoder) { return; }
		const uint32_t queries = 2 * w.timerNow.count;
		encoder.resolveQuerySet(w.timerSet, 0, queries, w.timerResolveBuffer, 0);
		encoder.copyBufferToBuffer(w.timerResolveBuffer, 0, w.timerReadBuffers[slot], 0, queries * sizeof(uint64_t));
		w.timerInFlight[slot] = w.timerNow;
		w.timerStates[slot] = World::Readback::Copied;
	}

	constexpr size_t timerHistory = 120;

	void addTiming(const char *name, double ms)
	{
		World::TimerStat *stat = nullptr;
		for (World::TimerStat &s : w.timerStats) { if (s.name == name || std::strcmp(s.name, name) == 0) { stat = &s; break; } }
		if (!stat) { w.timerStats.push_back({}); stat = &w.timerStats.back(); stat->name = name; }
		if (stat->ms.size() < timerHistory) { stat->ms.push_back(ms); }
		else { stat->ms[stat->next] = ms; }
		stat->next = (stat->next + 1) % timerHistory;
		stat->last = ms;
	}

	// A frame's timestamps: each group's passes summed, and the frame's
	// span. A pass the GPU skipped, or wrote no time for, reads 0 or
	// backwards and is left out.
	void readTimes(const World::TimerFrame &frame, const uint64_t *ticks)
	{
		const char *names[World::timerPasses] = {};
		double sums[World::timerPasses] = {};
		uint32_t groups = 0;
		uint64_t first = UINT64_MAX, last = 0;
		for (uint32_t i = 0; i < frame.count; i++)
		{
			const uint64_t begin = ticks[2 * i], end = ticks[2 * i + 1];
			if (begin == 0 || end < begin) { continue; }
			// A pass's start is stamped when its vertex stage starts, which
			// on a tiled GPU is often long before the pass before it has
			// finished (it waits there for what that pass drew). So a pass
			// is timed from the later of its start and the latest end before
			// it: the time it adds to the frame. The passes then add up to
			// the frame, less the gaps where nothing timed ran.
			const uint64_t from = std::max(begin, last == 0 ? begin : last);
			first = std::min(first, begin);
			last = std::max(last, end);
			const double ms = end > from ? (double)(end - from) * w.timerNsPerTick * 1e-6 : 0.0;
			uint32_t g = 0;
			while (g < groups && names[g] != frame.names[i]) { g++; }
			if (g == groups) { names[groups++] = frame.names[i]; }
			sums[g] += ms;
		}
		if (last <= first) { return; }
		addTiming("frame", (double)(last - first) * w.timerNsPerTick * 1e-6);
		frameTrace::gpuFrame(frame.traceFrame, (double)(last - first) * w.timerNsPerTick * 1e-6);
		frameTrace::gpuSpan(frame.traceFrame, first, last);
		// O15: the frames that redrew the far shadow map, and the rest.
		addTiming(frame.farRedraw ? "frame, far shadow redrawn" : "frame, far shadow kept",
			(double)(last - first) * w.timerNsPerTick * 1e-6);
		for (uint32_t g = 0; g < groups; g++)
		{
			addTiming(names[g], sums[g]);
			frameTrace::gpuPass(frame.traceFrame, names[g], sums[g]);
		}
		w.timerReadings++;

		// The clock check: ticks gone by against the CPU's time, from the
		// first reading. The CPU time is when the frame was recorded, which
		// the GPU follows by a frame or two, so it is only good over seconds.
		if (!w.timerBaseSet)
		{
			w.timerBaseSet = true;
			w.timerBaseTick = first;
			w.timerBaseCpu = frame.cpuTime;
		}
		w.timerLastTick = first;
		w.timerLastCpu = frame.cpuTime;
		static bool checked = false;
		const double cpuNs = std::chrono::duration<double, std::nano>(w.timerLastCpu - w.timerBaseCpu).count();
		if (!checked && cpuNs > 5e9)
		{
			checked = true;
			const double ticksPerNs = (double)(w.timerLastTick - w.timerBaseTick) / cpuNs;
			std::cout << "WebGPU GPU timing: " << ticksPerNs << " timestamp ticks per CPU nanosecond over "
				<< cpuNs * 1e-9 << " s\n";
			// WebGPU's timestamps are nanoseconds; if these are not, use the
			// clock check's tick and start the readings again.
			if (ticksPerNs > 0 && std::abs(ticksPerNs - 1.0) > 0.05)
			{
				w.timerNsPerTick = 1.0 / ticksPerNs;
				w.timerStats.clear();
				std::cout << "WebGPU GPU timing: the ticks are not nanoseconds; taking " << w.timerNsPerTick
					<< " ns a tick\n";
			}
		}
	}

	double measuredTicksPerNs()
	{
		const double cpuNs = std::chrono::duration<double, std::nano>(w.timerLastCpu - w.timerBaseCpu).count();
		if (!w.timerBaseSet || cpuNs < 2e9 || w.timerLastTick <= w.timerBaseTick) { return 0; }
		return (double)(w.timerLastTick - w.timerBaseTick) / cpuNs;
	}

	// A render pass on the G-buffer's five targets and the depth: the opaque
	// pass (clearing them) and the entity pass (keeping what is there).
	// With `keepColor`, a clearing pass still loads the HDR color: the sky
	// pass has drawn it (milestone 14).
	RenderPassEncoder beginGBufferPass(CommandEncoder encoder, bool clear, const char *label, bool keepColor = false)
	{
		RenderPassColorAttachment colors[GBufferSlots];
		for (int i = 0; i < GBufferSlots; i++)
		{
			colors[i] = Default;
			colors[i].view = w.gBufferViews[i];
			colors[i].depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
			colors[i].resolveTarget = nullptr;
			colors[i].loadOp = clear && !(keepColor && i == GColor) ? LoadOp::Clear : LoadOp::Load;
			colors[i].storeOp = StoreOp::Store;
			// Nothing drawn: no position, no bloom; for the normals, 0 is
			// "no normal". The color is the sky's.
			colors[i].clearValue = Color{ 0.0, 0.0, 0.0, 0.0 };
		}

		RenderPassDepthStencilAttachment depthAttachment = Default;
		depthAttachment.view = w.depthView;
		depthAttachment.depthLoadOp = clear ? LoadOp::Clear : LoadOp::Load;
		depthAttachment.depthStoreOp = StoreOp::Store;
		depthAttachment.depthClearValue = depthClear;
		depthAttachment.depthReadOnly = false;
		depthAttachment.stencilLoadOp = LoadOp::Undefined;
		depthAttachment.stencilStoreOp = StoreOp::Undefined;
		depthAttachment.stencilClearValue = 0;
		depthAttachment.stencilReadOnly = false;

		RenderPassDescriptor passDesc = Default;
		passDesc.label = StringView(label);
		passDesc.colorAttachmentCount = GBufferSlots;
		passDesc.colorAttachments = colors;
		passDesc.depthStencilAttachment = &depthAttachment;
		passDesc.occlusionQuerySet = nullptr;
		passDesc.timestampWrites = timePass(label);
		return encoder.beginRenderPass(passDesc);
	}

	// ---- Milestone 16: bloom and the auto exposure, each frame -----------

	// A fullscreen triangle into one view (one mip), reading `group`. Loads
	// what is there when the pipeline adds onto it.
	void fullscreenPass(CommandEncoder encoder, TextureView target, bool load, RenderPipeline pipeline,
		BindGroup group, const char *label)
	{
		RenderPassColorAttachment color = Default;
		color.view = target;
		color.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
		color.resolveTarget = nullptr;
		color.loadOp = load ? LoadOp::Load : LoadOp::Clear;
		color.storeOp = StoreOp::Store;
		color.clearValue = Color{ 0.0, 0.0, 0.0, 1.0 };
		RenderPassDescriptor passDesc = Default;
		passDesc.label = StringView(label);
		passDesc.colorAttachmentCount = 1;
		passDesc.colorAttachments = &color;
		passDesc.depthStencilAttachment = nullptr;
		passDesc.occlusionQuerySet = nullptr;
		passDesc.timestampWrites = timePass(label);
		RenderPassEncoder pass = encoder.beginRenderPass(passDesc);
		pass.setPipeline(pipeline);
		pass.setBindGroup(0, group, 0, nullptr);
		pass.draw(3, 1, 0, 0);
		pass.end();
		pass.release();
	}

	// The exposure's average: the HDR color halved level by level to 1x1,
	// that texel copied out. Only while no reading is in flight: the buffer
	// may not be used by a submit while it is mapped or being mapped.
	void recordExposure(CommandEncoder encoder)
	{
		if (w.exposureState != World::Readback::Idle || w.exposureViews.empty() || !w.exposureReadBuffer) { return; }
		for (size_t level = 0; level < w.exposureViews.size(); level++)
		{
			fullscreenPass(encoder, w.exposureViews[level], false, w.exposurePipeline,
				level == 0 ? w.colorSourceGroup : w.exposureGroups[level - 1], "world exposure average");
		}

		TexelCopyTextureInfo from = Default;
		from.texture = w.exposureTexture;
		from.mipLevel = (uint32_t)w.exposureViews.size() - 1;
		from.origin = { 0, 0, 0 };
		from.aspect = TextureAspect::All;
		TexelCopyBufferInfo to = Default;
		to.buffer = w.exposureReadBuffer;
		to.layout.offset = 0;
		to.layout.bytesPerRow = 256;
		to.layout.rowsPerImage = 1;
		Extent3D size = { 1, 1, 1 };
		encoder.copyTextureToBuffer(from, to, size);
		w.exposureState = World::Readback::Copied;
	}

	// One readback (milestone 16): the copy an earlier frame made, now
	// submitted, asked for; the device polled so a finished mapping calls
	// back; a mapped reading given to `read` and the buffer freed. Called at
	// the start of render, so a few frames pass from the copy to the
	// reading (GL's pixel buffer and queries take one to three).
	template <class Read>
	void serviceReadback(Buffer buffer, World::Readback &state, size_t size, Read read)
	{
		if (!buffer) { return; }
		if (state == World::Readback::Copied)
		{
			WGPUBufferMapCallbackInfo info = {};
			info.nextInChain = nullptr;
			info.mode = WGPUCallbackMode_AllowProcessEvents;
			info.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *target, void *)
			{
				// Only the state changes here: no webgpu call may be made
				// from inside the poll that calls this.
				*static_cast<World::Readback *>(target) = status == WGPUMapAsyncStatus_Success
					? World::Readback::Mapped : World::Readback::Idle;
			};
			info.userdata1 = &state;
			info.userdata2 = nullptr;
			state = World::Readback::Mapping;
			wgpuBufferMapAsync(buffer, WGPUMapMode_Read, 0, size, info);
		}
		if (state == World::Readback::Mapping)
		{
			wgpuDevicePoll(wgpuDevice(), false, nullptr);
		}
		if (state == World::Readback::Mapped)
		{
			if (const void *data = wgpuBufferGetConstMappedRange(buffer, 0, size)) { read(data); }
			buffer.unmap();
			state = World::Readback::Idle;
		}
	}

	void serviceReadbacks()
	{
		// The exposure's texel: three halves (and an alpha).
		serviceReadback(w.exposureReadBuffer, w.exposureState, 256, [](const void *data)
		{
			const uint16_t *half = static_cast<const uint16_t *>(data);
			w.exposureColor = glm::vec3(glm::unpackHalf1x16(half[0]), glm::unpackHalf1x16(half[1]),
				glm::unpackHalf1x16(half[2]));
			w.exposureFresh = true;
			w.exposureReadings++;
		});
		// Milestone 18: the sun's visible pixels.
		serviceReadback(w.sunReadBuffer, w.sunReadState, 4, [](const void *data)
		{
			w.sunSamples = *static_cast<const uint32_t *>(data);
			w.sunReadings++;
		});
		// Roadmap G0: the passes' timestamps, and the grass's fragments.
		for (uint32_t k = 0; k < World::timerRing; k++)
		{
			serviceReadback(w.timerReadBuffers[k], w.timerStates[k], 2 * World::timerPasses * sizeof(uint64_t),
				[k](const void *data) { readTimes(w.timerInFlight[k], static_cast<const uint64_t *>(data)); });
		}
		serviceReadback(w.countReadBuffer, w.countState, 8, [](const void *data)
		{
			const uint32_t *counts = static_cast<const uint32_t *>(data);
			w.countShaded = counts[0];
			w.countOnTop = counts[1];
			w.countReadings++;
		});
	}

	// Milestone G3: the tone mapper's splat textures, the water drops and
	// the hit's blood, black where one is missing.
	BindGroup splatGroup()
	{
		TextureView views[2] = {};
		for (int i = 0; i < 2; i++)
		{
			const uint32_t id = w.dirtTextures[2 - i];
			views[i] = id ? wgpuTextureView(id) : nullptr;
			if (!views[i]) { views[i] = w.blackView; }
			if (!views[i]) { return nullptr; }
		}
		if (w.splatGroup && std::equal(std::begin(views), std::end(views), std::begin(w.boundSplatViews)))
		{
			return w.splatGroup;
		}
		if (w.splatGroup) { w.splatGroup.release(); w.splatGroup = nullptr; }

		BindGroupEntry entries[3];
		for (uint32_t i = 0; i < 3; i++) { entries[i] = Default; entries[i].binding = i; }
		entries[0].textureView = views[0];
		entries[1].textureView = views[1];
		entries[2].sampler = w.postSampler;
		BindGroupDescriptor desc = Default;
		desc.label = StringView("world splat bind group");
		desc.layout = w.splatBindGroupLayout;
		desc.entryCount = 3;
		desc.entries = entries;
		w.splatGroup = wgpuDevice().createBindGroup(desc);
		std::copy(std::begin(views), std::end(views), std::begin(w.boundSplatViews));
		return w.splatGroup;
	}

	// The apply's group: the blurred bloom (whichever buffer the sequence
	// ends in) and the lens dirt, black when it is missing. (The hit and
	// water dirt were here too; milestone G3 moved them to the tone map's
	// splats.)
	// A group in the apply's layout: `source` (binding 1), the lens dirt,
	// the god rays, the depth and the sky's own copy; kept in `group` and
	// remade when its views change.
	BindGroup applyLayoutGroup(TextureView source, BindGroup &group, TextureView (&bound)[5], const char *label)
	{
		TextureView views[5] = { source, nullptr, w.sunRaysBlurView, w.depthSampleView, w.skyView };
		views[1] = w.dirtTextures[0] ? wgpuTextureView(w.dirtTextures[0]) : nullptr;
		if (!views[1]) { views[1] = w.blackView; }
		if (!views[0] || !views[2] || !views[3] || !views[4]) { return nullptr; }
		if (group && std::equal(std::begin(views), std::end(views), std::begin(bound)))
		{
			return group;
		}
		if (group) { group.release(); group = nullptr; }

		BindGroupEntry entries[8];
		for (uint32_t i = 0; i < 8; i++) { entries[i] = Default; entries[i].binding = i; }
		entries[0].buffer = w.bloomUniformBuffer;
		entries[0].size = sizeof(BloomUniforms);
		entries[1].textureView = views[0];
		entries[2].sampler = w.postSampler;
		entries[3].textureView = views[1];
		entries[4].sampler = w.dirtSampler;
		entries[5].textureView = views[2]; // milestone 18: the god rays
		entries[6].textureView = views[3]; // the depth
		entries[7].textureView = views[4]; // and the sky's own copy (2026-11-26)
		BindGroupDescriptor desc = Default;
		desc.label = StringView(label);
		desc.layout = w.bloomApplyBindGroupLayout;
		desc.entryCount = 8;
		desc.entries = entries;
		group = wgpuDevice().createBindGroup(desc);
		std::copy(std::begin(views), std::end(views), std::begin(bound));
		return group;
	}

	// The apply's group: the blurred bloom (whichever buffer the sequence
	// ends in) and the lens dirt, black when it is missing. (The hit and
	// water dirt were here too; milestone G3 moved them to the tone map's
	// splats.)
	BindGroup bloomApplyGroup(TextureView bloomView)
	{
		return applyLayoutGroup(bloomView, w.bloomApplyGroup, w.boundApplyViews, "world bloom apply bind group");
	}

	// GL's bloom, pass for pass: the bright pixels added into the G-buffer's
	// bloom; then, level by level, a downsample, a copy, and a Gaussian each
	// way, ping-ponging between the two buffers; the levels added back up,
	// smallest first; and the result, with its lens dirt, added onto the HDR
	// color. `horizontal`, `firstTime` and `last` (GL's lastBloomChannel)
	// run as in GL, so each pass reads and writes what GL's does.
	void recordBloom(CommandEncoder encoder)
	{
		w.bloomLast = -1;
		if (!w.bloom || w.blurViews[0].empty() || w.blurViews[1].empty()) { return; }

		BindGroup filter = applyLayoutGroup(w.gBufferViews[GColor], w.bloomFilterGroup, w.boundFilterViews,
			"world bloom filter bind group");
		if (!filter) { return; }
		fullscreenPass(encoder, w.gBufferViews[GBloom], true, w.bloomFilterPipeline, filter,
			"world bloom filter");
		dumpTexture(encoder, w.gBufferTextures[GBloom], DumpKind::Linear, "bloom-bright",
			"Bloom filter: the pixels bright enough to glow");

		bool horizontal = false;
		bool firstTime = true;
		int last = 1;
		for (int i = 0; i <= w.bloomMips; i++)
		{
			fullscreenPass(encoder, w.blurViews[horizontal][i], false, w.bloomDownPipeline,
				firstTime ? w.bloomSourceGroup : w.blurGroups[last][i - 1], "world bloom down");
			last = horizontal;

			fullscreenPass(encoder, w.blurViews[!horizontal][i], false, w.bloomTentPipeline,
				w.blurGroups[last][i], "world bloom copy");
			last = !horizontal;

			for (int j = 0; j < 2; j++)
			{
				fullscreenPass(encoder, w.blurViews[horizontal][i], false, w.bloomBlurPipelines[horizontal],
					w.blurGroups[last][i], "world bloom blur");
				last = horizontal;
				horizontal = !horizontal;
				firstTime = false;
			}
			horizontal = !horizontal;
		}

		for (int finalMip = w.bloomMips; finalMip > 0; finalMip--)
		{
			fullscreenPass(encoder, w.blurViews[!last][finalMip - 1], true, w.bloomUpPipeline,
				w.blurGroups[last][finalMip], "world bloom up");
			last = !last;
		}

		w.bloomLast = last;
		dumpTexture(encoder, w.blurTextures[last], DumpKind::Linear, "bloom-blurred",
			"Bloom blur: blurred down a mip chain and added back up (half size)");
	}

	// The bloom's last step, after the AO as in GL's post process: the
	// result, with its lens dirt, added onto the HDR color.
	void recordBloomApply(CommandEncoder encoder)
	{
		if (w.bloomLast < 0) { return; }
		BindGroup apply = bloomApplyGroup(w.blurViews[w.bloomLast][0]);
		w.bloomLast = -1;
		if (!apply) { return; }
		fullscreenPass(encoder, w.gBufferViews[GColor], true, w.bloomApplyPipeline, apply, "world bloom apply");
		dumpTexture(encoder, w.gBufferTextures[GColor], DumpKind::Scene, "bloom-applied",
			"Bloom apply: the glow, lens dirt and god rays added onto the HDR color");
	}

	// Milestone 17: the AO at half size, then laid over the HDR color.
	void recordHbao(CommandEncoder encoder)
	{
		if (!w.ssao || !w.hbaoBindGroup || !w.hbaoApplyBindGroup) { return; }
		fullscreenPass(encoder, w.hbaoView, false, w.hbaoPipeline, w.hbaoBindGroup, "world hbao");
		dumpTexture(encoder, w.hbaoTexture, DumpKind::Gray, "ambient-occlusion",
			"HBAO: how much each pixel's surroundings hide it from ambient light (half size)");
		fullscreenPass(encoder, w.gBufferViews[GColor], true, w.hbaoApplyPipeline, w.hbaoApplyBindGroup,
			"world hbao apply");
		dumpTexture(encoder, w.gBufferTextures[GColor], DumpKind::Scene, "ambient-occlusion-applied",
			"HBAO apply: the occlusion darkening the HDR color");
	}

	// Temporal anti-aliasing (taa.wgsl): the HDR color blended with the
	// history into the other history, which then goes back onto the HDR
	// color. After the AO is applied, before the bloom is added.
	void recordTaa(CommandEncoder encoder)
	{
		if (!w.taaActive || !w.taaResolvePipeline || !w.taaCopyPipeline) { return; }
		const int from = w.taaLatest, to = 1 - w.taaLatest;
		if (!w.taaResolveGroups[from] || !w.taaCopyGroups[to] || !w.taaHistoryViews[to]) { return; }
		if (!w.taaDepthViews[to]) { return; }
		fullscreenPassTargets(encoder, { w.taaHistoryViews[to], w.taaDepthViews[to] }, w.taaResolvePipeline,
			w.taaResolveGroups[from], "world taa resolve");
		fullscreenPass(encoder, w.gBufferViews[GColor], false, w.taaCopyPipeline, w.taaCopyGroups[to], "world taa copy");
		w.taaLatest = to;
		w.taaHistoryValid = true;
		dumpTexture(encoder, w.gBufferTextures[GColor], DumpKind::Scene, "temporal-aa",
			"TAA: the HDR color blended with the frames before it");
	}

	// A fullscreen pass into one or two targets.
	void fullscreenPassTargets(CommandEncoder encoder, std::initializer_list<TextureView> targets,
		RenderPipeline pipeline, BindGroup group, const char *label, bool load)
	{
		RenderPassColorAttachment colors[2];
		uint32_t count = 0;
		for (TextureView target : targets)
		{
			RenderPassColorAttachment &color = colors[count++];
			color = Default;
			color.view = target;
			color.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
			color.resolveTarget = nullptr;
			color.loadOp = load ? LoadOp::Load : LoadOp::Clear;
			color.storeOp = StoreOp::Store;
			color.clearValue = Color{ 0.0, 0.0, 0.0, 0.0 };
		}
		RenderPassDescriptor passDesc = Default;
		passDesc.label = StringView(label);
		passDesc.colorAttachmentCount = count;
		passDesc.colorAttachments = colors;
		passDesc.depthStencilAttachment = nullptr;
		passDesc.occlusionQuerySet = nullptr;
		passDesc.timestampWrites = timePass(label);
		RenderPassEncoder pass = encoder.beginRenderPass(passDesc);
		pass.setPipeline(pipeline);
		pass.setBindGroup(0, group, 0, nullptr);
		pass.draw(3, 1, 0, 0);
		pass.end();
		pass.release();
	}

	// Depth of field (dof.wgsl): the focus, the half-size far field, its
	// blur, and the blend onto the HDR color. After the TAA: it blurs the
	// TAA's steady picture. (Before the TAA, the blur still moved with the
	// jitter, and the TAA, whose history is held to the colours round each
	// pixel, could not average that inside a blur: the colours there are
	// all alike. Far pixels pulsed with the jitter's eight frames, the
	// user's snapshots of 2026-11-25 04:07-04:08.)
	void recordDof(CommandEncoder encoder)
	{
		if (!w.dofActive) { return; }
		for (RenderPipeline p : w.dofPipelines) { if (!p) { return; } }
		const int before = w.dofFocusLatest, now = 1 - w.dofFocusLatest;
		// The TAA's latest smoothed depth (recordTaa runs first).
		const int d = w.taaLatest;
		for (auto &groups : w.dofGroups) { if (!groups[before][d] || !groups[now][d]) { return; } }
		TextureView *v = w.dofViews;
		fullscreenPassTargets(encoder, { w.dofFocusViews[now] }, w.dofPipelines[World::DofFocus],
			w.dofGroups[World::DofFocus][before][d], "world dof focus");
		fullscreenPassTargets(encoder, { v[World::DofFarColor] }, w.dofPipelines[World::DofPrepare],
			w.dofGroups[World::DofPrepare][now][d], "world dof prepare");
		fullscreenPassTargets(encoder, { v[World::DofFarBlur] }, w.dofPipelines[World::DofGather],
			w.dofGroups[World::DofGather][now][d], "world dof gather");
		fullscreenPassTargets(encoder, { v[World::DofFarFill] }, w.dofPipelines[World::DofFill],
			w.dofGroups[World::DofFill][now][d], "world dof fill");
		fullscreenPassTargets(encoder, { w.gBufferViews[GColor] }, w.dofPipelines[World::DofComposite],
			w.dofGroups[World::DofComposite][now][d], "world dof composite", true);
		w.dofFocusLatest = now;
		w.dofFocusValid = true;
		dumpTexture(encoder, w.gBufferTextures[GColor], DumpKind::Scene, "depth-of-field",
			"Depth of field: the far field blurred over the HDR color");
	}

	// The frame's HDR color and positions kept for the next frame's
	// reflections (GL's copyToMainFboOnlyLastFrameStuff, after its tone
	// mapping, which leaves the HDR color as it is).
	void recordLastFrame(CommandEncoder encoder)
	{
		if (!w.lastColorView || !w.lastPositionsTexture || !w.colorSourceGroup) { return; }
		fullscreenPass(encoder, w.lastColorView, false, w.lastColorPipeline, w.colorSourceGroup, "world last frame color");
		TexelCopyTextureInfo from = Default;
		from.texture = w.gBufferTextures[GPosition];
		from.mipLevel = 0;
		from.origin = { 0, 0, 0 };
		from.aspect = TextureAspect::All;
		TexelCopyTextureInfo to = from;
		to.texture = w.lastPositionsTexture;
		Extent3D size = { (uint32_t)w.depthWidth, (uint32_t)w.depthHeight, 1 };
		encoder.copyTextureToTexture(from, to, size);
		// O17: the half-size reflections' rays march its depth at half size.
		// (Not with the Hi-Z march, which walks this frame's depth.)
		if (w.frameHalfReflections && !w.frameHizReflections && w.lastHalfDepthView && w.positionSourceGroup)
		{
			fullscreenPass(encoder, w.lastHalfDepthView, false, w.lastHalfDepthPipeline, w.positionSourceGroup,
				"world last frame depth, half");
		}
	}

	// The asked-for debug views, each into its own small wgpu2d target, and
	// then the composite: the HDR color (or WGPU_GBUFFER_VIEW's attachment)
	// onto the screen, in the frame's 2D pass, under the UI. The views go
	// first: they need the frame encoder, which ends the 2D pass.
	void compositeFrame()
	{
		if (!w.frameRendered || !w.viewBindGroup) { return; }
		w.frameRendered = false;

		// Milestone 16: the exposure's average, of the HDR color as the
		// world left it (GL reads it before the bloom), then the bloom's
		// blur; milestone 17's AO; the bloom added on; and the frame kept
		// for the next one's reflections. GL's order.
		{
			CommandEncoder encoder = wgpuFrameEncoder();
			if (encoder)
			{
				recordExposure(encoder);
				recordBloom(encoder);
				recordHbao(encoder);
				recordTaa(encoder);
				recordDof(encoder);
				recordBloomApply(encoder);
				if (w.underWater && w.warpBindGroup)
				{
					// Milestone 18: GL's warp, after the bloom, into its own texture.
					fullscreenPass(encoder, w.warpView, false, w.warpPipeline, w.warpBindGroup, "world underwater warp");
					dumpTexture(encoder, w.warpTexture, DumpKind::Scene, "underwater-warp",
						"Underwater warp: the image wobbled, into its own texture");
				}
				recordLastFrame(encoder);
			}
		}

		const uint32_t wanted = w.previewsWanted;
		w.previewsWanted = 0;
		if (wanted)
		{
			const int previewHeight = std::max(1, previewWidth * w.depthHeight / std::max(1, w.depthWidth));
			CommandEncoder encoder = wgpuFrameEncoder();
			for (int i = 0; i < gBufferViewCount && encoder; i++)
			{
				if (!(wanted & (1u << i))) { continue; }
				w.previews[i].resize(previewWidth, previewHeight);
				TextureView target = wgpuTextureView(w.previews[i].texture.id);
				if (!target) { continue; }

				RenderPassColorAttachment color = Default;
				color.view = target;
				color.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
				color.resolveTarget = nullptr;
				color.loadOp = LoadOp::Clear;
				color.storeOp = StoreOp::Store;
				color.clearValue = Color{ 0.0, 0.0, 0.0, 1.0 };
				RenderPassDescriptor passDesc = Default;
				passDesc.label = StringView("world G-buffer view");
				passDesc.colorAttachmentCount = 1;
				passDesc.colorAttachments = &color;
				passDesc.depthStencilAttachment = nullptr;
				passDesc.occlusionQuerySet = nullptr;
				passDesc.timestampWrites = timePass("world G-buffer view");
				RenderPassEncoder pass = encoder.beginRenderPass(passDesc);
				pass.setPipeline(w.viewPipelines[i]);
				pass.setBindGroup(0, w.viewBindGroup, 0, nullptr);
				pass.draw(3, 1, 0, 0);
				pass.end();
				pass.release();
				wgpuMarkTargetDrawn(w.previews[i].texture.id);
				w.previewsDrawn |= 1u << i;
			}
		}

		// The post chain (milestone 15): tone map, then FXAA onto the
		// surface; or, with FXAA off, the tone map onto the surface. A
		// WGPU_GBUFFER_VIEW other than 0 shows that attachment instead.
		const bool chain = w.compositeView == 0;
		// Under water the tone mapper reads the warp's output (milestone 18).
		BindGroup toneMapGroup = w.underWater && w.toneMapWarpBindGroup ? w.toneMapWarpBindGroup : w.toneMapBindGroup;
		// Milestone G3: the splats' textures, for the tone mapper.
		BindGroup splats = splatGroup();
		if (chain && !splats) { return; }
		if (chain && w.fxaa)
		{
			CommandEncoder encoder = wgpuFrameEncoder();
			if (!encoder) { return; }
			RenderPassColorAttachment color = Default;
			color.view = w.fxaaInputView;
			color.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
			color.resolveTarget = nullptr;
			color.loadOp = LoadOp::Clear;
			color.storeOp = StoreOp::Store;
			color.clearValue = Color{ 0.0, 0.0, 0.0, 1.0 };
			RenderPassDescriptor passDesc = Default;
			passDesc.label = StringView("world tone map pass");
			passDesc.colorAttachmentCount = 1;
			passDesc.colorAttachments = &color;
			passDesc.depthStencilAttachment = nullptr;
			passDesc.occlusionQuerySet = nullptr;
			passDesc.timestampWrites = timePass("world tone map pass");
			RenderPassEncoder toneMapPass = encoder.beginRenderPass(passDesc);
			toneMapPass.setPipeline(w.toneMapToTexturePipeline);
			toneMapPass.setBindGroup(0, toneMapGroup, 0, nullptr);
			toneMapPass.setBindGroup(1, splats, 0, nullptr);
			toneMapPass.draw(3, 1, 0, 0);
			toneMapPass.end();
			toneMapPass.release();
			dumpTexture(encoder, w.fxaaInputTexture, DumpKind::Display, "tone-mapped",
				"Tone map: HDR to display colors, with grading, screen effects and vignette (FXAA comes next)");
		}

		// Roadmap G0: the frame's timestamps, all its timed passes recorded.
		finishTimedFrame(wgpuFrameEncoder());

		RenderPassEncoder pass = wgpuCurrentGamePass();
		if (!pass) { return; }
		// The 2D pass is shared with the UI's batches, so this draw gets a
		// group of its own in a capture; it ends with this function, while
		// the pass is still open.
		DebugGroup group(pass, !chain ? "world composite: G-buffer view"
			: w.fxaa ? "world composite: FXAA" : "world composite: tone map");
		if (!chain)
		{
			pass.setPipeline(w.viewPipelines[w.compositeView]);
			pass.setBindGroup(0, w.viewBindGroup, 0, nullptr);
		}
		else if (w.fxaa)
		{
			pass.setPipeline(w.fxaaPipeline);
			pass.setBindGroup(0, w.fxaaBindGroup, 0, nullptr);
		}
		else
		{
			pass.setPipeline(w.toneMapToSurfacePipeline);
			pass.setBindGroup(0, toneMapGroup, 0, nullptr);
			pass.setBindGroup(1, splats, 0, nullptr);
		}
		pass.draw(3, 1, 0, 0);
		// The 2D pass is wgpu2d's: it ends it, and its own draws rebind.
	}

	Buffer makeStorageBuffer(const void *data, uint64_t bytes, const char *label)
	{
		BufferDescriptor desc = Default;
		desc.label = StringView(label);
		desc.usage = BufferUsage::Storage | BufferUsage::CopyDst;
		desc.size = std::max<uint64_t>(bytes, 4);
		desc.mappedAtCreation = false;
		Buffer buffer = wgpuDevice().createBuffer(desc);
		if (buffer && bytes) { wgpuQueue().writeBuffer(buffer, 0, data, bytes); }
		return buffer;
	}

	// The block icon pipeline (blockIcons.wgsl): the cube pipeline's layout,
	// depth as GL's GL_LESS, no blending (GL disables it: a texel's alpha is
	// stored as it is, so glass icons stay see-through).
	bool createIconPipeline()
	{
		ShaderModule module = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/blockIcons.wgsl");
		if (!module) { return false; }

		ErrorScope scope("world block icon pipeline");

		DepthStencilState depth = Default;
		depth.format = depthFormat;
		depth.depthWriteEnabled = OptionalBool::True;
		depth.depthCompare = CompareFunction::Less;
		depth.stencilFront.compare = CompareFunction::Always;
		depth.stencilFront.failOp = StencilOperation::Keep;
		depth.stencilFront.depthFailOp = StencilOperation::Keep;
		depth.stencilFront.passOp = StencilOperation::Keep;
		depth.stencilBack = depth.stencilFront;
		depth.stencilReadMask = 0;
		depth.stencilWriteMask = 0;
		depth.depthBias = 0;
		depth.depthBiasSlopeScale = 0.f;
		depth.depthBiasClamp = 0.f;

		ColorTargetState colorTarget = Default;
		colorTarget.format = wgpuSurfaceFormat(); // wgpu2d render targets' format
		colorTarget.blend = nullptr;
		colorTarget.writeMask = ColorWriteMask::All;

		FragmentState fragment = Default;
		fragment.module = module;
		fragment.entryPoint = StringView("fs_icon");
		fragment.constantCount = 0;
		fragment.constants = nullptr;
		fragment.targetCount = 1;
		fragment.targets = &colorTarget;

		RenderPipelineDescriptor desc = Default;
		desc.label = StringView("world block icons");
		desc.layout = w.cubePipelineLayout;
		desc.vertex.module = module;
		desc.vertex.entryPoint = StringView("vs_icon");
		desc.vertex.constantCount = 0;
		desc.vertex.constants = nullptr;
		desc.vertex.bufferCount = 0;
		desc.vertex.buffers = nullptr;
		desc.primitive.topology = PrimitiveTopology::TriangleList;
		desc.primitive.stripIndexFormat = IndexFormat::Undefined;
		desc.primitive.frontFace = FrontFace::CCW;
		desc.primitive.cullMode = CullMode::Back;
		desc.primitive.unclippedDepth = false;
		desc.depthStencil = &depth;
		desc.fragment = &fragment;
		desc.multisample.count = 1;
		desc.multisample.mask = 0xFFFFFFFFu;
		desc.multisample.alphaToCoverageEnabled = false;
		w.iconPipeline = wgpuDevice().createRenderPipeline(desc);
		module.release();
		return w.iconPipeline && !scope.failed();
	}

	// The corner and UV tables, as storage buffers.
	bool uploadBlockGeometry()
	{
		ErrorScope scope("world corner and UV tables");

		if (w.blockGeometryBuffer) { w.blockGeometryBuffer.release(); w.blockGeometryBuffer = nullptr; }
		if (w.blockUVBuffer) { w.blockUVBuffer.release(); w.blockUVBuffer = nullptr; }
		if (w.blockAtlasUVBuffer) { w.blockAtlasUVBuffer.release(); w.blockAtlasUVBuffer = nullptr; }
		if (w.blockAtlasUVs.size() < w.blockUVs.size()) { w.blockAtlasUVs.resize(w.blockUVs.size(), 0.f); }

		w.blockGeometryBuffer = makeStorageBuffer(w.blockGeometry.data(),
			w.blockGeometry.size() * sizeof(float), "world corner table");
		w.blockUVBuffer = makeStorageBuffer(w.blockUVs.data(),
			w.blockUVs.size() * sizeof(float), "world UV table");
		w.blockAtlasUVBuffer = makeStorageBuffer(w.blockAtlasUVs.data(),
			w.blockAtlasUVs.size() * sizeof(float), "world bush atlas UVs");
		if (!w.blockGeometryBuffer || !w.blockUVBuffer || !w.blockAtlasUVBuffer || scope.failed()) { return false; }

		std::cout << "WebGPU world corner table: " << w.blockGeometry.size() / 12
			<< " orientations, UV table " << w.blockUVs.size() / 8 << "\n";
		return true;
	}

	// ---- Block textures --------------------------------------------------

	constexpr uint32_t blockTextureSize = 128;
	// 128 down to 1. The sampler stops at level 4 (8x8: GL's
	// GL_TEXTURE_MAX_LOD 4), so faces draw as before; the 1x1 level is each
	// picture's mean, read with textureLoad (chunkFaces.wgsl's pictureMean).
	constexpr uint32_t blockTextureLevels = 8;
	constexpr float blockTextureMaxLod = 4.f;

	bool ensureBlockTexturePipelines()
	{
		if (w.fillPipeline && w.downsamplePipeline && w.meanPipeline) { return true; }

		ShaderModule module = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/blockTextures.wgsl");
		if (!module) { return false; }

		ErrorScope scope("world block texture pipelines");

		// layout = null: an automatic layout, built from the bindings the
		// entry point uses, read back with getBindGroupLayout(0).
		ComputePipelineDescriptor desc = Default;
		desc.layout = nullptr;
		desc.compute.nextInChain = nullptr;
		desc.compute.module = module;
		desc.compute.constantCount = 0;
		desc.compute.constants = nullptr;

		desc.label = StringView("block texture fill");
		desc.compute.entryPoint = StringView("fill");
		w.fillPipeline = wgpuDevice().createComputePipeline(desc);

		desc.label = StringView("block texture downsample");
		desc.compute.entryPoint = StringView("downsample");
		w.downsamplePipeline = wgpuDevice().createComputePipeline(desc);

		desc.label = StringView("block texture mean");
		desc.compute.entryPoint = StringView("mean");
		w.meanPipeline = wgpuDevice().createComputePipeline(desc);

		module.release();
		return w.fillPipeline && w.downsamplePipeline && w.meanPipeline && !scope.failed();
	}

	TextureView makeArrayView(uint32_t baseLevel, uint32_t levels, uint32_t baseLayer, uint32_t layers,
		TextureViewDimension dimension, TextureUsage usage, const char *label)
	{
		TextureViewDescriptor viewDesc = Default;
		viewDesc.label = StringView(label);
		viewDesc.format = TextureFormat::RGBA8Unorm;
		viewDesc.dimension = dimension;
		viewDesc.baseMipLevel = baseLevel;
		viewDesc.mipLevelCount = levels;
		viewDesc.baseArrayLayer = baseLayer;
		viewDesc.arrayLayerCount = layers;
		viewDesc.aspect = TextureAspect::All;
		viewDesc.usage = usage;
		return w.textureArray.createView(viewDesc);
	}

	// Builds the texture array and the slot -> layer table from the
	// texture slots. One layer per distinct texture: missing maps all point at the
	// loader's four defaults, so ~2000 slots share far fewer textures.
	bool buildBlockTextures()
	{
		if (w.textureSlots.empty()) { return false; }
		if (!ensureBlockTexturePipelines()) { return false; }
		const auto start = std::chrono::steady_clock::now();

		// A slot holds its texture's wgpu2d id. Anything that is not a live
		// wgpu2d texture (a zero, an id since freed) shows the loader's
		// default texture, slot 0.
		auto textureOf = [](uint64_t slot) -> uint32_t
		{
			const uint32_t id = (uint32_t)slot;
			return (slot <= 0xFFFFFFFFu && wgpuTextureView(id)) ? id : 0;
		};
		const uint32_t fallback = textureOf(w.textureSlots[0]);
		if (!fallback)
		{
			std::cerr << "WebGPU world: the default block texture is not a wgpu2d texture\n";
			return false;
		}

		// A slot's entry is its layer, with the block span of a texture that
		// covers several blocks in the top byte (spannedLayer in
		// chunkFaces.wgsl). Such a texture's slices take consecutive layers,
		// bottom row first, in place of the whole picture.
		std::vector<uint32_t> layerOfSlot(w.textureSlots.size());
		std::vector<uint32_t> textureOfLayer;
		std::unordered_map<uint32_t, uint32_t> layerOfTexture;
		for (size_t slot = 0; slot < w.textureSlots.size(); slot++)
		{
			uint32_t id = textureOf(w.textureSlots[slot]);
			if (!id) { id = fallback; }

			uint32_t span = 1;
			const std::vector<unsigned int> *slices = nullptr;
			auto spanned = w.spannedTextures.find(id);
			if (spanned != w.spannedTextures.end())
			{
				span = (uint32_t)std::lround(std::sqrt((double)spanned->second.size()));
				slices = &spanned->second;
				for (unsigned int s : *slices) { if (!textureOf(s)) { slices = nullptr; span = 1; break; } }
			}

			auto found = layerOfTexture.find(id);
			if (found == layerOfTexture.end())
			{
				found = layerOfTexture.emplace(id, (uint32_t)textureOfLayer.size()).first;
				if (slices) { textureOfLayer.insert(textureOfLayer.end(), slices->begin(), slices->end()); }
				else { textureOfLayer.push_back(id); }
			}
			layerOfSlot[slot] = found->second | (span << 24);
		}
		// O2: the spans, for the bake threads (textureSlotSpansBlocks). A
		// new table replaces the old, which is left (a texture pack change
		// is rare, and a bake may still be reading it).
		{
			auto *spans = new std::vector<uint8_t>(layerOfSlot.size());
			for (size_t slot = 0; slot < layerOfSlot.size(); slot++) { (*spans)[slot] = (layerOfSlot[slot] >> 24) > 1; }
			spannedSlots.store(spans);
		}

		Limits limits = Default;
		wgpuDevice().getLimits(&limits);
		const uint32_t layers = (uint32_t)textureOfLayer.size();
		if (layers > limits.maxTextureArrayLayers)
		{
			std::cerr << "WebGPU world: " << layers << " block textures, but maxTextureArrayLayers is "
				<< limits.maxTextureArrayLayers << "\n";
			return false;
		}

		ErrorScope scope("world block texture array");

		if (w.textureArrayView) { w.textureArrayView.release(); w.textureArrayView = nullptr; }
		if (w.textureArray) { w.textureArray.destroy(); w.textureArray.release(); w.textureArray = nullptr; }
		if (w.textureLayerBuffer) { w.textureLayerBuffer.release(); w.textureLayerBuffer = nullptr; }

		TextureDescriptor texDesc = Default;
		texDesc.label = StringView("world block textures");
		texDesc.usage = TextureUsage::TextureBinding | TextureUsage::StorageBinding;
		texDesc.dimension = TextureDimension::_2D; // an array is a 2D texture with layers
		texDesc.size.width = blockTextureSize;
		texDesc.size.height = blockTextureSize;
		texDesc.size.depthOrArrayLayers = layers;
		texDesc.format = TextureFormat::RGBA8Unorm;
		texDesc.mipLevelCount = blockTextureLevels;
		texDesc.sampleCount = 1;
		texDesc.viewFormatCount = 0;
		texDesc.viewFormats = nullptr;
		w.textureArray = wgpuDevice().createTexture(texDesc);
		if (!w.textureArray) { return false; }

		CommandEncoderDescriptor encoderDesc = Default;
		encoderDesc.label = StringView("world block textures");
		CommandEncoder encoder = wgpuDevice().createCommandEncoder(encoderDesc);
		ComputePassDescriptor passDesc = Default;
		passDesc.label = StringView("world block textures");
		passDesc.timestampWrites = nullptr;
		ComputePassEncoder pass = encoder.beginComputePass(passDesc);

		std::vector<TextureView> views;
		std::vector<BindGroup> groups;
		views.reserve(layers + 2 * blockTextureLevels);
		groups.reserve(layers + blockTextureLevels);

		// Level 0: one dispatch per texture, into its own layer. A storage
		// binding is one level of one layer here, so each gets a 2D view.
		BindGroupLayout fillLayout = w.fillPipeline.getBindGroupLayout(0);
		pass.setPipeline(w.fillPipeline);
		for (uint32_t layer = 0; layer < layers; layer++)
		{
			TextureView dst = makeArrayView(0, 1, layer, 1, TextureViewDimension::_2D,
				TextureUsage::StorageBinding, "block texture layer");
			views.push_back(dst);

			BindGroupEntry entries[2];
			entries[0] = Default;
			entries[0].binding = 0;
			entries[0].textureView = wgpuTextureView(textureOfLayer[layer]);
			entries[1] = Default;
			entries[1].binding = 1;
			entries[1].textureView = dst;

			BindGroupDescriptor groupDesc = Default;
			groupDesc.label = StringView("block texture fill");
			groupDesc.layout = fillLayout;
			groupDesc.entryCount = 2;
			groupDesc.entries = entries;
			BindGroup group = wgpuDevice().createBindGroup(groupDesc);
			groups.push_back(group);

			pass.setBindGroup(0, group, 0, nullptr);
			pass.dispatchWorkgroups(blockTextureSize / 8, blockTextureSize / 8, 1);
		}
		fillLayout.release();

		// Levels 1-7: every layer at once, through 2D-array views of one
		// level each. WebGPU orders the dispatches; no barrier to write.
		BindGroupLayout downsampleLayout = w.downsamplePipeline.getBindGroupLayout(0);
		pass.setPipeline(w.downsamplePipeline);
		for (uint32_t level = 1; level < blockTextureLevels; level++)
		{
			TextureView upper = makeArrayView(level - 1, 1, 0, layers, TextureViewDimension::_2DArray,
				TextureUsage::TextureBinding, "block texture upper level");
			TextureView lower = makeArrayView(level, 1, 0, layers, TextureViewDimension::_2DArray,
				TextureUsage::StorageBinding, "block texture lower level");
			views.push_back(upper);
			views.push_back(lower);

			BindGroupEntry entries[2];
			entries[0] = Default;
			entries[0].binding = 2;
			entries[0].textureView = upper;
			entries[1] = Default;
			entries[1].binding = 3;
			entries[1].textureView = lower;

			BindGroupDescriptor groupDesc = Default;
			groupDesc.label = StringView("block texture downsample");
			groupDesc.layout = downsampleLayout;
			groupDesc.entryCount = 2;
			groupDesc.entries = entries;
			BindGroup group = wgpuDevice().createBindGroup(groupDesc);
			groups.push_back(group);

			const uint32_t size = blockTextureSize >> level;
			pass.setBindGroup(0, group, 0, nullptr);
			pass.dispatchWorkgroups((size + 7) / 8, (size + 7) / 8, layers);
		}
		downsampleLayout.release();

		// The last level again, as each picture's alpha-weighted mean from
		// level 0 (pictureMean in the world's shaders), and (O15) whether
		// each layer is fully opaque.
		Buffer solidBuffer = nullptr, solidRead = nullptr;
		{
			BindGroupLayout meanLayout = w.meanPipeline.getBindGroupLayout(0);
			TextureView full = makeArrayView(0, 1, 0, layers, TextureViewDimension::_2DArray,
				TextureUsage::TextureBinding, "block texture level 0");
			TextureView last = makeArrayView(blockTextureLevels - 1, 1, 0, layers, TextureViewDimension::_2DArray,
				TextureUsage::StorageBinding, "block texture mean level");
			views.push_back(full);
			views.push_back(last);
			BufferDescriptor solidDesc = Default;
			solidDesc.label = StringView("block texture solid layers");
			solidDesc.size = std::max<uint64_t>(layers, 1) * sizeof(uint32_t);
			solidDesc.usage = BufferUsage::Storage | BufferUsage::CopySrc;
			solidDesc.mappedAtCreation = false;
			solidBuffer = wgpuDevice().createBuffer(solidDesc);
			solidDesc.label = StringView("block texture solid layers read");
			solidDesc.usage = BufferUsage::MapRead | BufferUsage::CopyDst;
			solidRead = wgpuDevice().createBuffer(solidDesc);
			BindGroupEntry entries[3];
			entries[0] = Default;
			entries[0].binding = 4;
			entries[0].textureView = full;
			entries[1] = Default;
			entries[1].binding = 5;
			entries[1].textureView = last;
			entries[2] = Default;
			entries[2].binding = 6;
			entries[2].buffer = solidBuffer;
			entries[2].offset = 0;
			entries[2].size = solidDesc.size;
			BindGroupDescriptor groupDesc = Default;
			groupDesc.label = StringView("block texture mean");
			groupDesc.layout = meanLayout;
			groupDesc.entryCount = 3;
			groupDesc.entries = entries;
			BindGroup group = wgpuDevice().createBindGroup(groupDesc);
			groups.push_back(group);
			pass.setPipeline(w.meanPipeline);
			pass.setBindGroup(0, group, 0, nullptr);
			pass.dispatchWorkgroups(1, 1, layers);
			meanLayout.release();
		}

		pass.end();
		if (solidBuffer && solidRead)
		{
			encoder.copyBufferToBuffer(solidBuffer, 0, solidRead, 0, std::max<uint64_t>(layers, 1) * sizeof(uint32_t));
		}
		CommandBufferDescriptor commandDesc = Default;
		commandDesc.label = StringView("world block textures");
		CommandBuffer commands = encoder.finish(commandDesc);
		wgpuQueue().submit(1, &commands);
		// O15: wait for the solid layers (once, at load) and turn them into
		// the slots' table: a slot is solid if every layer it uses is (a
		// spanned texture's slices included).
		if (solidRead)
		{
			struct Wait { bool done = false, ok = false; } wait;
			WGPUBufferMapCallbackInfo info = {};
			info.mode = WGPUCallbackMode_AllowProcessEvents;
			info.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *target, void *)
			{
				Wait &w = *static_cast<Wait *>(target);
				w.done = true;
				w.ok = status == WGPUMapAsyncStatus_Success;
			};
			info.userdata1 = &wait;
			const size_t bytes = std::max<size_t>(layers, 1) * sizeof(uint32_t);
			wgpuBufferMapAsync(solidRead, WGPUMapMode_Read, 0, bytes, info);
			for (int i = 0; i < 100 && !wait.done; i++) { wgpuDevicePoll(wgpuDevice(), true, nullptr); }
			if (wait.ok)
			{
				const uint32_t *solid = static_cast<const uint32_t *>(wgpuBufferGetConstMappedRange(solidRead, 0, bytes));
				auto *slots = new std::vector<uint8_t>(layerOfSlot.size());
				size_t solidLayerCount = 0;
				for (uint32_t l = 0; l < layers && solid; l++) { solidLayerCount += solid[l] != 0; }
				for (size_t slot = 0; slot < layerOfSlot.size() && solid; slot++)
				{
					const uint32_t base = layerOfSlot[slot] & 0xFFFFFFu;
					const uint32_t span = std::max<uint32_t>(layerOfSlot[slot] >> 24, 1);
					bool all = true;
					for (uint32_t l = base; l < base + span * span; l++) { all = all && l < layers && solid[l] != 0; }
					(*slots)[slot] = all;
				}
				wgpuBufferUnmap(solidRead);
				solidSlots.store(slots); // the old table is left, as spannedSlots'
				std::cout << "WebGPU world block textures: " << solidLayerCount << " of " << layers
					<< " layers fully opaque (O15: their block faces cast shadows with no fragment stage)\n";
			}
			else
			{
				std::cout << "WebGPU world block textures: couldn't read which layers are opaque; "
					"every shadow face keeps the alpha test\n";
			}
		}
		if (solidBuffer) { solidBuffer.release(); }
		if (solidRead) { solidRead.release(); }
		commands.release();
		pass.release();
		encoder.release();
		for (BindGroup &group : groups) { if (group) { group.release(); } }
		for (TextureView &view : views) { if (view) { view.release(); } }

		w.textureArrayView = makeArrayView(0, blockTextureLevels, 0, layers, TextureViewDimension::_2DArray,
			TextureUsage::TextureBinding, "world block textures");
		w.textureLayerBuffer = makeStorageBuffer(layerOfSlot.data(),
			layerOfSlot.size() * sizeof(uint32_t), "world texture layer table");

		if (!w.sampler)
		{
			SamplerDescriptor samplerDesc = Default;
			samplerDesc.label = StringView("world block sampler");
			samplerDesc.addressModeU = AddressMode::Repeat;
			samplerDesc.addressModeV = AddressMode::Repeat;
			samplerDesc.addressModeW = AddressMode::Repeat;
			samplerDesc.magFilter = FilterMode::Nearest;
			samplerDesc.minFilter = FilterMode::Nearest;
			samplerDesc.mipmapFilter = MipmapFilterMode::Nearest;
			samplerDesc.lodMinClamp = 0.0f;
			samplerDesc.lodMaxClamp = blockTextureMaxLod;
			samplerDesc.compare = CompareFunction::Undefined;
			samplerDesc.maxAnisotropy = 1; // GL asked for 4; WebGPU allows it only with linear filters
			w.sampler = wgpuDevice().createSampler(samplerDesc);
		}

		if (!w.textureArrayView || !w.textureLayerBuffer || !w.sampler || scope.failed()) { return false; }

		const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
		std::cout << "WebGPU world block textures: " << layers << " layers for " << w.textureSlots.size()
			<< " slots, " << blockTextureSize << "x" << blockTextureSize << " x " << blockTextureLevels
			<< " levels, recorded in " << ms << " ms\n";
		return true;
	}

	// Brings the tables, the texture array and the bind group naming them up
	// to date. The bind group holds the buffers and views themselves, so it
	// is remade after any of them is.
	// Defined further down.
	bool ensureBuffer(Buffer &buffer, uint64_t &capacity, uint64_t needed, uint64_t unitBytes,
		BufferUsage usage, const char *label, bool &remade);
	bool ensureWhiteTexture();
	Texture createTarget(const char *label, TextureFormat format, TextureUsage usage, int width, int height);
	bool ensureRooibosTextures();
	TextureView createTargetView(Texture texture, const char *label, TextureFormat format,
		TextureAspect aspect, TextureUsage usage);

	// The shadow sampler and the 1x1 stand-in always; the three maps once
	// `maps` asks for them (they stay after shadows are switched off).
	bool ensureShadowResources(bool maps)
	{
		if (!w.shadowSampler)
		{
			// Compared in hardware: LessEqual returns 1 where the reference
			// is no deeper than the stored depth. Linear: each tap blends the
			// tests of the four texels around it (GL used GL_NEAREST, one
			// texel, in or out). With nearest, a shadow edge moved in whole
			// texels, and in the far map, most of a block a texel at view
			// 50, house and tree shadows stepped as the sun or the map's
			// grid moved a little; blended, the edge moves with them.
			// OURCRAFT_SHADOW_FILTER=0 for nearest, for test runs.
			static const bool linearShadows = []()
			{
				const char *env = std::getenv("OURCRAFT_SHADOW_FILTER");
				return !env || std::atoi(env) != 0;
			}();
			SamplerDescriptor samplerDesc = Default;
			samplerDesc.label = StringView("world shadow sampler");
			samplerDesc.addressModeU = AddressMode::ClampToEdge;
			samplerDesc.addressModeV = AddressMode::ClampToEdge;
			samplerDesc.addressModeW = AddressMode::ClampToEdge;
			samplerDesc.magFilter = linearShadows ? FilterMode::Linear : FilterMode::Nearest;
			samplerDesc.minFilter = linearShadows ? FilterMode::Linear : FilterMode::Nearest;
			samplerDesc.mipmapFilter = MipmapFilterMode::Nearest;
			samplerDesc.lodMinClamp = 0.0f;
			samplerDesc.lodMaxClamp = 32.0f;
			samplerDesc.compare = CompareFunction::LessEqual;
			samplerDesc.maxAnisotropy = 1;
			w.shadowSampler = wgpuDevice().createSampler(samplerDesc);
			if (!w.shadowSampler) { return false; }
		}
		if (!w.blankDepthView)
		{
			w.blankDepthTexture = createTarget("world blank shadow map", depthFormat,
				TextureUsage::TextureBinding, 1, 1);
			if (!w.blankDepthTexture) { return false; }
			w.blankDepthView = createTargetView(w.blankDepthTexture, "world blank shadow map view", depthFormat,
				TextureAspect::DepthOnly, TextureUsage::TextureBinding);
			if (!w.blankDepthView) { return false; }
		}
		if (maps && !w.shadowViews[0])
		{
			const char *const labels[shadowCascades] =
				{ "world sun shadow map 0", "world sun shadow map 1", "world sun shadow map 2" };
			for (int i = 0; i < shadowCascades; i++)
			{
				// The far map is copied too, before each redraw (farBeforeTexture).
				const TextureUsage usage = TextureUsage::RenderAttachment | TextureUsage::TextureBinding
					| (i == shadowCascades - 1 ? TextureUsage::CopySrc : TextureUsage::None);
				w.shadowTextures[i] = createTarget(labels[i], depthFormat, usage,
					(int)shadowMapSizes[i], (int)shadowMapSizes[i]);
				if (!w.shadowTextures[i]) { return false; }
				w.shadowViews[i] = createTargetView(w.shadowTextures[i], labels[i], depthFormat,
					TextureAspect::DepthOnly, usage);
				if (!w.shadowViews[i]) { return false; }
			}
			{
				const int last = shadowCascades - 1;
				const TextureUsage beforeUsage = TextureUsage::TextureBinding | TextureUsage::CopyDst;
				w.farBeforeTexture = createTarget("world far shadow map before", depthFormat, beforeUsage,
					(int)shadowMapSizes[last], (int)shadowMapSizes[last]);
				if (!w.farBeforeTexture) { return false; }
				w.farBeforeView = createTargetView(w.farBeforeTexture, "world far shadow map before", depthFormat,
					TextureAspect::DepthOnly, beforeUsage);
				if (!w.farBeforeView) { return false; }
			}
			w.farShadowValid = false;
			w.farFading = false;
		}
		return true;
	}

	TextureView shadowBindView(int cascade)
	{
		return w.shadowViews[cascade] ? w.shadowViews[cascade] : w.blankDepthView;
	}

	bool updateResources()
	{
		bool changed = false;

		if (w.blockGeometryDirty)
		{
			if (w.blockGeometry.empty() || !uploadBlockGeometry()) { return false; }
			w.blockGeometryDirty = false;
			changed = true;
		}
		if (w.texturesDirty)
		{
			if (!buildBlockTextures()) { w.texturesDirty = false; w.failed = true; return false; }
			w.texturesDirty = false;
			changed = true;
		}
		// The point lights' buffer: room for at least one (a storage binding
		// can't be empty), grown to the frame's count.
		bool grownLights = false;
		if (!ensureBuffer(w.lightBuffer, w.lightCapacity, std::max<size_t>(w.frameLights.size(), 1),
			sizeof(glm::ivec4), BufferUsage::Storage, "world point lights", grownLights)) { return false; }
		if (!w.frameLights.empty())
		{
			wgpuQueue().writeBuffer(w.lightBuffer, 0, w.frameLights.data(), w.frameLights.size() * sizeof(glm::ivec4));
		}
		if (grownLights) { changed = true; }

		// GL's ao.png, mirrored in u (GL_MIRRORED_REPEAT on S), clamped in v
		// (gl2d's default), linear with mips (loaded with mipmaps, not
		// pixelated).
		if (!w.aoSampler)
		{
			SamplerDescriptor samplerDesc = Default;
			samplerDesc.label = StringView("world AO sampler");
			samplerDesc.addressModeU = AddressMode::MirrorRepeat;
			samplerDesc.addressModeV = AddressMode::ClampToEdge;
			samplerDesc.addressModeW = AddressMode::ClampToEdge;
			samplerDesc.magFilter = FilterMode::Linear;
			samplerDesc.minFilter = FilterMode::Linear;
			samplerDesc.mipmapFilter = MipmapFilterMode::Linear;
			samplerDesc.lodMinClamp = 0.0f;
			samplerDesc.lodMaxClamp = 32.0f;
			samplerDesc.compare = CompareFunction::Undefined;
			samplerDesc.maxAnisotropy = 1;
			w.aoSampler = wgpuDevice().createSampler(samplerDesc);
			if (!w.aoSampler) { return false; }
		}
		TextureView aoView = wgpuTextureView(w.aoTextureId);
		if (!aoView)
		{
			// No AO texture: the white texture reads as no darkening.
			if (!ensureWhiteTexture()) { return false; }
			aoView = w.whiteView;
		}
		if (aoView != w.boundAoView) { changed = true; }

		// The water's textures: gl2d's defaults for them (linear, mipmapped,
		// repeat), as loadFromFile(path, false, true) sets.
		if (!w.waterSampler)
		{
			SamplerDescriptor samplerDesc = Default;
			samplerDesc.label = StringView("world water sampler");
			samplerDesc.addressModeU = AddressMode::Repeat;
			samplerDesc.addressModeV = AddressMode::Repeat;
			samplerDesc.addressModeW = AddressMode::Repeat;
			samplerDesc.magFilter = FilterMode::Linear;
			samplerDesc.minFilter = FilterMode::Linear;
			samplerDesc.mipmapFilter = MipmapFilterMode::Linear;
			samplerDesc.lodMinClamp = 0.0f;
			samplerDesc.lodMaxClamp = 32.0f;
			samplerDesc.compare = CompareFunction::Undefined;
			samplerDesc.maxAnisotropy = 1;
			w.waterSampler = wgpuDevice().createSampler(samplerDesc);
			if (!w.waterSampler) { return false; }
		}
		TextureView waterViews[3];
		for (int i = 0; i < 3; i++)
		{
			waterViews[i] = wgpuTextureView(w.waterTextureIds[i]);
			if (!waterViews[i])
			{
				if (!ensureWhiteTexture()) { return false; }
				waterViews[i] = w.whiteView;
			}
			if (waterViews[i] != w.boundWaterViews[i]) { changed = true; }
		}

		if (!ensureShadowResources(w.shadowsWanted)) { return false; }
		for (int i = 0; i < shadowCascades; i++)
		{
			if (shadowBindView(i) != w.boundShadowViews[i]) { changed = true; }
		}
		const TextureView farBeforeBind = w.farBeforeView ? w.farBeforeView : w.blankDepthView;
		if (farBeforeBind != w.boundFarBeforeView) { changed = true; }

		if (!changed && w.bindGroup && w.shadowPassBindGroup) { return true; }
		if (!w.blockGeometryBuffer || !w.textureArrayView) { return false; }

		ErrorScope scope("world bind group");
		if (w.bindGroup) { w.bindGroup.release(); w.bindGroup = nullptr; }
		if (w.shadowPassBindGroup) { w.shadowPassBindGroup.release(); w.shadowPassBindGroup = nullptr; }

		constexpr uint32_t worldBindings = 27;
		BindGroupEntry entries[worldBindings];
		for (uint32_t i = 0; i < worldBindings; i++) { entries[i] = Default; entries[i].binding = i; }
		entries[0].buffer = w.uniformBuffer;
		entries[0].size = sizeof(Uniforms);
		entries[1].buffer = w.blockGeometryBuffer;
		entries[1].size = w.blockGeometryBuffer.getSize();
		entries[2].buffer = w.blockUVBuffer;
		entries[2].size = w.blockUVBuffer.getSize();
		entries[3].buffer = w.textureLayerBuffer;
		entries[3].size = w.textureLayerBuffer.getSize();
		entries[4].textureView = w.textureArrayView;
		entries[5].sampler = w.sampler;
		entries[6].buffer = w.lightBuffer;
		entries[6].size = w.lightBuffer.getSize();
		entries[7].textureView = aoView;
		entries[8].sampler = w.aoSampler;
		w.boundAoView = aoView;
		for (int i = 0; i < shadowCascades; i++)
		{
			entries[9 + i].textureView = shadowBindView(i);
			w.boundShadowViews[i] = shadowBindView(i);
		}
		entries[12].sampler = w.shadowSampler;
		for (int i = 0; i < 3; i++)
		{
			entries[13 + i].textureView = waterViews[i];
			w.boundWaterViews[i] = waterViews[i];
		}
		entries[16].sampler = w.waterSampler;
		if (!ensureRooibosTextures()) { return false; }
		entries[17].buffer = w.blockAtlasUVBuffer;
		entries[17].size = w.blockAtlasUVBuffer.getSize();
		entries[18].textureView = w.rooibosAlbedoView;
		entries[19].textureView = w.rooibosNormalView;
		entries[20].textureView = w.rooibosMaterialView;
		entries[21].sampler = w.rooibosSampler;
		entries[22].textureView = w.cardAlbedoView;
		entries[23].textureView = w.cardNormalView;
		entries[24].textureView = w.cardMaterialView;
		entries[25].textureView = w.flowerAtlasView;
		entries[26].textureView = farBeforeBind;
		w.boundFarBeforeView = farBeforeBind;

		BindGroupDescriptor groupDesc = Default;
		groupDesc.label = StringView("world bind group");
		groupDesc.layout = w.bindGroupLayout;
		groupDesc.entryCount = worldBindings;
		groupDesc.entries = entries;
		w.bindGroup = wgpuDevice().createBindGroup(groupDesc);

		// The same with the stand-in for the maps, for the shadow passes.
		for (int i = 0; i < shadowCascades; i++) { entries[9 + i].textureView = w.blankDepthView; }
		entries[26].textureView = w.blankDepthView;
		groupDesc.label = StringView("world shadow pass bind group");
		w.shadowPassBindGroup = wgpuDevice().createBindGroup(groupDesc);
		return w.bindGroup && w.shadowPassBindGroup && !scope.failed();
	}

	Texture createTarget(const char *label, TextureFormat format, TextureUsage usage, int width, int height)
	{
		TextureDescriptor desc = Default;
		desc.label = StringView(label);
		desc.usage = usage | dumpUsage(); // CopySrc while OURCRAFT_PASS_DUMP is set
		desc.dimension = TextureDimension::_2D;
		desc.size.width = (uint32_t)width;
		desc.size.height = (uint32_t)height;
		desc.size.depthOrArrayLayers = 1;
		desc.format = format;
		desc.mipLevelCount = 1;
		desc.sampleCount = 1;
		desc.viewFormatCount = 0;
		desc.viewFormats = nullptr;
		return wgpuDevice().createTexture(desc);
	}

	TextureView createTargetView(Texture texture, const char *label, TextureFormat format,
		TextureAspect aspect, TextureUsage usage)
	{
		TextureViewDescriptor viewDesc = Default;
		viewDesc.label = StringView(label);
		viewDesc.format = format;
		viewDesc.dimension = TextureViewDimension::_2D;
		viewDesc.baseMipLevel = 0;
		viewDesc.mipLevelCount = 1;
		viewDesc.baseArrayLayer = 0;
		viewDesc.arrayLayerCount = 1;
		viewDesc.aspect = aspect;
		viewDesc.usage = usage;
		return texture.createView(viewDesc);
	}

	// The rooibos atlas: albedo (with the cut-out in alpha), the normal and
	// the material map. The grass sprites stay in the block texture array.
	bool ensureRooibosTextures()
	{
		if (w.rooibosAlbedoView && w.rooibosSampler && w.cardAlbedoView && w.flowerAtlasView) { return true; }
		if (!w.rooibosSampler)
		{
			SamplerDescriptor samplerDesc = Default;
			samplerDesc.label = StringView("world rooibos sampler");
			samplerDesc.addressModeU = AddressMode::ClampToEdge;
			samplerDesc.addressModeV = AddressMode::ClampToEdge;
			samplerDesc.addressModeW = AddressMode::ClampToEdge;
			samplerDesc.magFilter = FilterMode::Linear;
			samplerDesc.minFilter = FilterMode::Linear;
			samplerDesc.mipmapFilter = MipmapFilterMode::Nearest;
			samplerDesc.lodMinClamp = 0.f;
			samplerDesc.lodMaxClamp = 0.f;
			samplerDesc.compare = CompareFunction::Undefined;
			samplerDesc.maxAnisotropy = 1;
			w.rooibosSampler = wgpuDevice().createSampler(samplerDesc);
			if (!w.rooibosSampler) { return false; }
		}

		auto load = [](const char *file, const char *label, Texture &texture, TextureView &view) -> bool
		{
			if (view) { return true; }
			int width = 0, height = 0, channels = 0;
			stbi_set_flip_vertically_on_load(true);
			unsigned char *pixels = stbi_load(file, &width, &height, &channels, 4);
			if (!pixels || width <= 0 || height <= 0)
			{
				std::cout << "Error loading: " << file << "\n";
				if (pixels) { stbi_image_free(pixels); }
				return false;
			}
			texture = createTarget(label, TextureFormat::RGBA8Unorm,
				TextureUsage::TextureBinding | TextureUsage::CopyDst, width, height);
			if (!texture)
			{
				stbi_image_free(pixels);
				return false;
			}
			TexelCopyTextureInfo destination = Default;
			destination.texture = texture;
			destination.mipLevel = 0;
			destination.origin = { 0, 0, 0 };
			destination.aspect = TextureAspect::All;
			TexelCopyBufferLayout layout = Default;
			layout.offset = 0;
			layout.bytesPerRow = (uint32_t)width * 4;
			layout.rowsPerImage = (uint32_t)height;
			Extent3D size = { (uint32_t)width, (uint32_t)height, 1 };
			wgpuQueue().writeTexture(destination, pixels, (size_t)width * height * 4, layout, size);
			stbi_image_free(pixels);
			view = createTargetView(texture, label, TextureFormat::RGBA8Unorm,
				TextureAspect::All, TextureUsage::TextureBinding);
			return (bool)view;
		};

		const std::string dir = RESOURCES_PATH "assets/textures/";
		return load((dir + "rooibosBush_albedo.png").c_str(), "world rooibos albedo",
				w.rooibosAlbedo, w.rooibosAlbedoView)
			&& load((dir + "rooibosBush_normal.png").c_str(), "world rooibos normal",
				w.rooibosNormal, w.rooibosNormalView)
			&& load((dir + "rooibosBush_material.png").c_str(), "world rooibos material",
				w.rooibosMaterial, w.rooibosMaterialView)
			&& load((dir + "grassCardBench_albedo.png").c_str(), "world grass card albedo",
				w.cardAlbedo, w.cardAlbedoView)
			&& load((dir + "grassCardBench_normal.png").c_str(), "world grass card normal",
				w.cardNormal, w.cardNormalView)
			&& load((dir + "grassCardBench_material.png").c_str(), "world grass card material",
				w.cardMaterial, w.cardMaterialView)
			&& load((dir + "grassFlowers_atlas.png").c_str(), "world grass flowers atlas",
				w.flowerAtlas, w.flowerAtlasView);
	}

	void releaseTargets()
	{
		releaseBloomTargets();
		releaseDofTargets();
		for (BindGroup *group : { &w.peelBindGroup, &w.reflectionBindGroup, &w.positionSourceGroup,
			&w.reflectionSourceBindGroup, &w.viewBindGroup, &w.toneMapBindGroup, &w.fxaaBindGroup,
			&w.hbaoBindGroup, &w.hbaoApplyBindGroup, &w.sunCountBindGroup, &w.rayMaskBindGroup, &w.rayBlurBindGroup,
			&w.warpBindGroup, &w.toneMapWarpBindGroup, &w.taaResolveGroups[0], &w.taaResolveGroups[1],
			&w.taaCopyGroups[0], &w.taaCopyGroups[1] })
		{
			if (*group) { group->release(); *group = nullptr; }
		}
		for (TextureView *view : { &w.depthView, &w.peelDepthView, &w.peelColorView, &w.depthSampleView, &w.skyView,
			&w.fxaaInputView, &w.hbaoView, &w.lastColorView, &w.lastPositionsView, &w.sunRaysView, &w.sunRaysBlurView,
			&w.warpView, &w.taaHistoryViews[0], &w.taaHistoryViews[1], &w.taaDepthViews[0], &w.taaDepthViews[1],
			&w.reflectionColorView, &w.reflectionDistanceView, &w.reflectionDepthView, &w.lastHalfDepthView })
		{
			if (*view) { view->release(); *view = nullptr; }
		}
		for (Texture *texture : { &w.depthTexture, &w.peelDepthTexture, &w.peelColorTexture, &w.skyTexture,
			&w.fxaaInputTexture, &w.hbaoTexture, &w.lastColorTexture, &w.lastPositionsTexture, &w.sunRaysTexture,
			&w.sunRaysBlurTexture, &w.warpTexture, &w.taaHistory[0], &w.taaHistory[1], &w.taaDepth[0], &w.taaDepth[1],
			&w.reflectionColorTexture, &w.reflectionDistanceTexture, &w.reflectionDepthTexture, &w.lastHalfDepthTexture })
		{
			if (*texture) { texture->destroy(); texture->release(); *texture = nullptr; }
		}
		for (BindGroup &group : w.hizGroups) { if (group) { group.release(); } }
		for (TextureView &view : w.hizViews) { if (view) { view.release(); } }
		w.hizGroups.clear();
		w.hizViews.clear();
		if (w.hizAllView) { w.hizAllView.release(); w.hizAllView = nullptr; }
		if (w.hizTexture) { w.hizTexture.destroy(); w.hizTexture.release(); w.hizTexture = nullptr; }
		for (int i = 0; i < GBufferSlots; i++)
		{
			if (w.gBufferViews[i]) { w.gBufferViews[i].release(); w.gBufferViews[i] = nullptr; }
			if (w.gBufferTextures[i]) { w.gBufferTextures[i].destroy(); w.gBufferTextures[i].release(); w.gBufferTextures[i] = nullptr; }
		}
	}


	// The depth texture and the peel's copies have to match the surface's
	// size exactly (copies and attachments both demand it), so they follow it.
	bool ensureTargets(int width, int height)
	{
		if (w.depthTexture && w.depthWidth == width && w.depthHeight == height) { return true; }
		releaseTargets();

		ErrorScope scope("world render targets");

		// The depth buffer: also a copy source, for the peel, and sampled by
		// the depth view.
		w.depthTexture = createTarget("world depth", depthFormat,
			TextureUsage::RenderAttachment | TextureUsage::CopySrc | TextureUsage::TextureBinding, width, height);
		// The peel depth: a copy of it, drawn into (water) and then read.
		w.peelDepthTexture = createTarget("world peel depth", depthFormat,
			TextureUsage::RenderAttachment | TextureUsage::CopyDst | TextureUsage::TextureBinding, width, height);
		// The peel color: a copy of the HDR color, in its format (a texture
		// copy keeps the format; it cannot convert).
		w.peelColorTexture = createTarget("world peel color", w.hdrFormat,
			TextureUsage::CopyDst | TextureUsage::TextureBinding, width, height);
		// The sky behind the world (milestone 14, GL's fboSkyBox): drawn by
		// the sky pass beside the HDR color, then read by the fog.
		w.skyTexture = createTarget("world sky", w.hdrFormat,
			TextureUsage::RenderAttachment | TextureUsage::TextureBinding, width, height);
		// The FXAA input (milestone 15): the tone mapped image, in GL's
		// format for it (fboCoppy is R11F_G11F_B10F).
		w.fxaaInputTexture = createTarget("world FXAA input", w.hdrFormat,
			TextureUsage::RenderAttachment | TextureUsage::TextureBinding, width, height);
		if (!w.depthTexture || !w.peelDepthTexture || !w.peelColorTexture || !w.skyTexture
			|| !w.fxaaInputTexture) { return false; }

		// The G-buffer: drawn into, then read by the debug views (and, from
		// milestone 12 on, the lighting). The HDR color is also the peel's
		// copy source.
		for (int i = 0; i < GBufferSlots; i++)
		{
			TextureUsage usage = TextureUsage::RenderAttachment | TextureUsage::TextureBinding;
			if (i == GColor || i == GPosition) { usage = usage | TextureUsage::CopySrc; }
			w.gBufferTextures[i] = createTarget(gBufferSlotNames[i], gBufferFormat(i), usage, width, height);
			if (!w.gBufferTextures[i]) { return false; }
			w.gBufferViews[i] = createTargetView(w.gBufferTextures[i], gBufferSlotNames[i], gBufferFormat(i),
				TextureAspect::All, TextureUsage::RenderAttachment | TextureUsage::TextureBinding);
			if (!w.gBufferViews[i]) { return false; }
		}
		w.depthSampleView = createTargetView(w.depthTexture, "world depth sample view", depthFormat,
			TextureAspect::DepthOnly, TextureUsage::TextureBinding);
		if (!w.depthSampleView) { return false; }

		w.depthView = createTargetView(w.depthTexture, "world depth view", depthFormat,
			TextureAspect::DepthOnly, TextureUsage::RenderAttachment);
		// One view of the peel depth serves both uses (attachment, then
		// sampled) in different passes.
		w.peelDepthView = createTargetView(w.peelDepthTexture, "world peel depth view", depthFormat,
			TextureAspect::DepthOnly, TextureUsage::RenderAttachment | TextureUsage::TextureBinding);
		w.peelColorView = createTargetView(w.peelColorTexture, "world peel color view", w.hdrFormat,
			TextureAspect::All, TextureUsage::TextureBinding);
		w.skyView = createTargetView(w.skyTexture, "world sky view", w.hdrFormat,
			TextureAspect::All, TextureUsage::RenderAttachment | TextureUsage::TextureBinding);
		w.fxaaInputView = createTargetView(w.fxaaInputTexture, "world FXAA input view", w.hdrFormat,
			TextureAspect::All, TextureUsage::RenderAttachment | TextureUsage::TextureBinding);
		if (!w.depthView || !w.peelDepthView || !w.peelColorView || !w.skyView || !w.fxaaInputView) { return false; }

		// Milestone 17: the AO target and last frame's copies, before the
		// frame group that reads the copies.
		if (!ensureHbaoTargets(width, height) || scope.failed()) { return false; }
		// Milestone 18: the god rays' and the warp's.
		if (!ensureRayTargets(width, height) || scope.failed()) { return false; }
		// The TAA's histories, reading the HDR color and the depth.
		if (!ensureTaaTargets(width, height) || scope.failed()) { return false; }
		// The depth of field's half-size fields.
		if (!ensureDofTargets(width, height) || scope.failed()) { return false; }

		// The frame group: the peel's copies, the sky and last frame's
		// color and positions, all the size of the surface, so remade with
		// them.
		BindGroupEntry entries[6];
		entries[0] = Default;
		entries[0].binding = 0;
		entries[0].textureView = w.peelDepthView;
		entries[1] = Default;
		entries[1].binding = 1;
		entries[1].textureView = w.peelColorView;
		entries[2] = Default;
		entries[2].binding = 3;
		entries[2].textureView = w.skyView;
		for (int i = 3; i < 6; i++) { entries[i] = Default; entries[i].binding = (uint32_t)i + 1; }
		entries[3].textureView = w.lastColorView;
		entries[4].textureView = w.lastPositionsView;
		entries[5].sampler = w.postSampler;
		BindGroupDescriptor groupDesc = Default;
		groupDesc.label = StringView("world frame bind group");
		groupDesc.layout = w.peelBindGroupLayout;
		groupDesc.entryCount = 6;
		groupDesc.entries = entries;
		w.peelBindGroup = wgpuDevice().createBindGroup(groupDesc);
		if (!w.peelBindGroup || scope.failed()) { return false; }

		// O17: the half-size reflections (rounded up, so every pixel has a
		// texel over it) and their group.
		w.reflectionWidth = std::max(1, (width + 1) / 2);
		w.reflectionHeight = std::max(1, (height + 1) / 2);
		const TextureUsage reflectionUsage = TextureUsage::RenderAttachment | TextureUsage::TextureBinding;
		w.reflectionColorTexture = createTarget("world reflection color", TextureFormat::RGBA16Float,
			reflectionUsage, w.reflectionWidth, w.reflectionHeight);
		w.reflectionDistanceTexture = createTarget("world reflection distance", TextureFormat::R32Float,
			reflectionUsage, w.reflectionWidth, w.reflectionHeight);
		w.reflectionDepthTexture = createTarget("world reflection depth", depthFormat,
			TextureUsage::RenderAttachment, w.reflectionWidth, w.reflectionHeight);
		if (!w.reflectionColorTexture || !w.reflectionDistanceTexture || !w.reflectionDepthTexture) { return false; }
		w.reflectionColorView = createTargetView(w.reflectionColorTexture, "world reflection color view",
			TextureFormat::RGBA16Float, TextureAspect::All, reflectionUsage);
		w.reflectionDistanceView = createTargetView(w.reflectionDistanceTexture, "world reflection distance view",
			TextureFormat::R32Float, TextureAspect::All, reflectionUsage);
		w.reflectionDepthView = createTargetView(w.reflectionDepthTexture, "world reflection depth view",
			depthFormat, TextureAspect::DepthOnly, TextureUsage::RenderAttachment);
		if (!w.reflectionColorView || !w.reflectionDistanceView || !w.reflectionDepthView) { return false; }
		BindGroupEntry reflectionEntries[2] = { Default, Default };
		reflectionEntries[0].binding = 1;
		reflectionEntries[0].textureView = w.reflectionColorView;
		reflectionEntries[1].binding = 2;
		reflectionEntries[1].textureView = w.reflectionDistanceView;
		BindGroupDescriptor reflectionDesc = Default;
		reflectionDesc.label = StringView("world reflection bind group");
		reflectionDesc.layout = w.reflectionBindGroupLayout;
		reflectionDesc.entryCount = 2;
		reflectionDesc.entries = reflectionEntries;
		w.reflectionBindGroup = wgpuDevice().createBindGroup(reflectionDesc);
		if (!w.reflectionBindGroup || scope.failed()) { return false; }
		w.lastHalfDepthTexture = createTarget("world last frame depth, half", TextureFormat::R16Float,
			reflectionUsage, w.reflectionWidth, w.reflectionHeight);
		if (!w.lastHalfDepthTexture) { return false; }
		w.lastHalfDepthView = createTargetView(w.lastHalfDepthTexture, "world last frame depth, half view",
			TextureFormat::R16Float, TextureAspect::All, reflectionUsage);
		if (!w.lastHalfDepthView) { return false; }
		w.positionSourceGroup = bloomGroup(w.gBufferViews[GPosition], "world last frame depth source: positions");
		// The Hi-Z march's pyramid: a quarter size, padded to a multiple of 64.
		{
			const int levels = hizLevels;
			const int pad = 1 << (levels - 1);
			const int hizWidth = ((width + 3) / 4 + pad - 1) / pad * pad;
			const int hizHeight = ((height + 3) / 4 + pad - 1) / pad * pad;
			TextureDescriptor desc = Default;
			desc.label = StringView("world reflection depth pyramid");
			desc.usage = TextureUsage::RenderAttachment | TextureUsage::TextureBinding;
			desc.dimension = TextureDimension::_2D;
			desc.size = { (uint32_t)hizWidth, (uint32_t)hizHeight, 1 };
			desc.format = TextureFormat::R32Float;
			desc.mipLevelCount = (uint32_t)levels;
			desc.sampleCount = 1;
			desc.viewFormatCount = 0;
			desc.viewFormats = nullptr;
			w.hizTexture = wgpuDevice().createTexture(desc);
			if (!w.hizTexture) { return false; }
			// A view a level, and each level's pass's group: the depth
			// (level 0 reads it) and the level before (the others do).
			for (int m = 0; m < levels; m++)
			{
				TextureViewDescriptor viewDesc = Default;
				viewDesc.label = StringView("world reflection depth pyramid level");
				viewDesc.format = TextureFormat::R32Float;
				viewDesc.dimension = TextureViewDimension::_2D;
				viewDesc.baseMipLevel = (uint32_t)m;
				viewDesc.mipLevelCount = 1;
				viewDesc.baseArrayLayer = 0;
				viewDesc.arrayLayerCount = 1;
				viewDesc.aspect = TextureAspect::All;
				viewDesc.usage = TextureUsage::RenderAttachment | TextureUsage::TextureBinding;
				w.hizViews.push_back(w.hizTexture.createView(viewDesc));
				if (!w.hizViews.back()) { return false; }
			}
			for (int m = 0; m < levels; m++)
			{
				BindGroupEntry hizEntries[2] = { Default, Default };
				hizEntries[0].binding = 0;
				hizEntries[0].textureView = w.peelDepthView;
				hizEntries[1].binding = 1;
				hizEntries[1].textureView = w.hizViews[m == 0 ? levels - 1 : m - 1]; // level 0 reads none
				BindGroupDescriptor hizDesc = Default;
				hizDesc.label = StringView("world reflection depth pyramid level");
				hizDesc.layout = w.hizBindGroupLayout;
				hizDesc.entryCount = 2;
				hizDesc.entries = hizEntries;
				w.hizGroups.push_back(wgpuDevice().createBindGroup(hizDesc));
				if (!w.hizGroups.back()) { return false; }
			}
			TextureViewDescriptor allDesc = Default;
			allDesc.label = StringView("world reflection depth pyramid, every level");
			allDesc.format = TextureFormat::R32Float;
			allDesc.dimension = TextureViewDimension::_2D;
			allDesc.baseMipLevel = 0;
			allDesc.mipLevelCount = (uint32_t)levels;
			allDesc.baseArrayLayer = 0;
			allDesc.arrayLayerCount = 1;
			allDesc.aspect = TextureAspect::All;
			allDesc.usage = TextureUsage::TextureBinding;
			w.hizAllView = w.hizTexture.createView(allDesc);
			if (!w.hizAllView) { return false; }
		}
		BindGroupEntry reflectionSourceEntries[2] = { Default, Default };
		reflectionSourceEntries[0].binding = 3;
		reflectionSourceEntries[0].textureView = w.lastHalfDepthView;
		reflectionSourceEntries[1].binding = 4;
		reflectionSourceEntries[1].textureView = w.hizAllView;
		reflectionDesc.label = StringView("world reflection source bind group");
		reflectionDesc.layout = w.reflectionSourceBindGroupLayout;
		reflectionDesc.entryCount = 2;
		reflectionDesc.entries = reflectionSourceEntries;
		w.reflectionSourceBindGroup = wgpuDevice().createBindGroup(reflectionDesc);
		if (!w.positionSourceGroup || !w.reflectionSourceBindGroup || scope.failed()) { return false; }

		// The post passes' groups (milestone 15): each the uniforms, its
		// source, the sampler.
		// (And the world's depth, for the sharpening by distance.)
		auto postGroup = [&](TextureView sourceView, const char *label)
		{
			BindGroupEntry postEntries[5];
			for (uint32_t i = 0; i < 5; i++) { postEntries[i] = Default; postEntries[i].binding = i; }
			postEntries[0].buffer = w.postUniformBuffer;
			postEntries[0].size = sizeof(PostUniforms);
			postEntries[1].textureView = sourceView;
			postEntries[2].sampler = w.postSampler;
			postEntries[3].textureView = w.depthSampleView;
			// The sky behind the world, for seeing through the haze.
			postEntries[4].textureView = w.skyView;
			BindGroupDescriptor postDesc = Default;
			postDesc.label = StringView(label);
			postDesc.layout = w.postBindGroupLayout;
			postDesc.entryCount = 5;
			postDesc.entries = postEntries;
			return wgpuDevice().createBindGroup(postDesc);
		};
		w.toneMapBindGroup = postGroup(w.gBufferViews[GColor], "world tone map bind group");
		w.fxaaBindGroup = postGroup(w.fxaaInputView, "world FXAA bind group");
		// Milestone 18: under water the tone mapper reads the warp's output.
		w.toneMapWarpBindGroup = postGroup(w.warpView, "world tone map bind group, under water");
		if (!w.toneMapBindGroup || !w.fxaaBindGroup || !w.toneMapWarpBindGroup) { return false; }

		// What the composite and the debug views read: the four targets,
		// the depth, the uniforms.
		BindGroupEntry viewEntries[viewBindings];
		for (int i = 0; i < viewBindings; i++) { viewEntries[i] = Default; viewEntries[i].binding = i; }
		for (int i = 0; i < GBufferSlots; i++) { viewEntries[i].textureView = w.gBufferViews[i]; }
		viewEntries[GBufferSlots].textureView = w.depthSampleView;
		viewEntries[GBufferSlots + 1].buffer = w.uniformBuffer;
		viewEntries[GBufferSlots + 1].size = sizeof(Uniforms);
		BindGroupDescriptor viewGroupDesc = Default;
		viewGroupDesc.label = StringView("world G-buffer view bind group");
		viewGroupDesc.layout = w.viewBindGroupLayout;
		viewGroupDesc.entryCount = viewBindings;
		viewGroupDesc.entries = viewEntries;
		w.viewBindGroup = wgpuDevice().createBindGroup(viewGroupDesc);
		if (!w.viewBindGroup || scope.failed()) { return false; }

		// Milestone 16: bloom's two blur chains and the exposure's average.
		if (!ensureBloomTargets(width, height) || scope.failed()) { return false; }

		w.depthWidth = width;
		w.depthHeight = height;
		std::cout << "WebGPU world targets: " << width << "x" << height
			<< " (G-buffer, HDR " << (w.hdrFormat == TextureFormat::RG11B10Ufloat ? "rg11b10ufloat" : "rgba16float")
			<< "; depth, peel depth, peel color)\n";
		return true;
	}

	// A whole-texture copy between two textures of one size and format. For
	// depth, WebGPU only copies whole subresources, which this always is.
	void copyWholeTexture(CommandEncoder encoder, Texture from, Texture to, int width, int height)
	{
		TexelCopyTextureInfo source = Default;
		source.texture = from;
		source.mipLevel = 0;
		source.origin = { 0, 0, 0 };
		source.aspect = TextureAspect::All;
		TexelCopyTextureInfo destination = source;
		destination.texture = to;
		Extent3D size = { (uint32_t)width, (uint32_t)height, 1 };
		encoder.copyTextureToTexture(source, destination, size);
	}

	// Draws `count` argument records starting at `first`, by the frame's
	// draw path. The records are already in w.drawArgs and, for the indirect
	// paths, in the indirect buffer at the same index.
	void drawRecords(RenderPassEncoder pass, DrawMode mode, uint32_t first, uint32_t count)
	{
		if (!count) { return; }
		if (mode == DrawMode::Direct)
		{
			for (uint32_t i = first; i < first + count; i++)
			{
				const DrawArgs &a = w.drawArgs[i];
				pass.draw(a.vertexCount, a.instanceCount, a.firstVertex, a.firstInstance);
			}
		}
		else if (mode == DrawMode::Multi)
		{
			pass.multiDrawIndirect(w.indirectBuffer, (uint64_t)first * sizeof(DrawArgs), count);
		}
		else
		{
			for (uint32_t i = first; i < first + count; i++)
			{
				pass.drawIndirect(w.indirectBuffer, (uint64_t)i * sizeof(DrawArgs));
			}
		}
	}

	// Binds what every chunk face pass binds.
	void bindFaces(RenderPassEncoder pass, RenderPipeline pipeline, bool peelGroup)
	{
		pass.setPipeline(pipeline);
		pass.setBindGroup(0, w.bindGroup, 0, nullptr);
		if (peelGroup) { pass.setBindGroup(1, w.peelBindGroup, 0, nullptr); }
		pass.setVertexBuffer(0, w.arena, 0, w.arenaFaces * faceBytes);
	}

	// Gives a chunk's faces a range of the arena, replacing the range it had
	// in `ranges`. An empty vector only frees.
	void placeFaces(std::unordered_map<const Chunk *, ChunkRange> &ranges, const Chunk *chunk,
		const std::vector<int> &faces)
	{
		auto it = ranges.find(chunk);
		if (it != ranges.end())
		{
			freeRange(it->second.firstFace, it->second.faceCount);
			w.facesInUse -= it->second.faceCount;
			ranges.erase(it);
		}

		const uint32_t count = (uint32_t)(faces.size() * sizeof(int) / faceBytes);
		if (count == 0) { return; }

		uint32_t first = 0;
		while (!allocateRange(count, first))
		{
			if (!growArena(w.arenaFaces + count)) { return; }
		}

		wgpuQueue().writeBuffer(w.arena, (uint64_t)first * faceBytes, faces.data(), (uint64_t)count * faceBytes);
		ranges[chunk] = ChunkRange{ first, count };
		w.facesInUse += count;
	}

	// Makes `buffer` hold at least `bytes`, doubling from `capacity`; false if
	// creation failed. The old buffer is released (draws already recorded
	// keep it alive until they ran). Returns true when it made a new one in
	// `remade`, so bind groups naming it can be remade.
	bool ensureBuffer(Buffer &buffer, uint64_t &capacity, uint64_t needed, uint64_t unitBytes,
		BufferUsage usage, const char *label, bool &remade)
	{
		remade = false;
		if (buffer && needed <= capacity) { return true; }
		uint64_t newCapacity = capacity ? capacity : 64;
		while (newCapacity < needed) { newCapacity *= 2; }

		BufferDescriptor desc = Default;
		desc.label = StringView(label);
		desc.usage = usage | BufferUsage::CopyDst;
		desc.size = newCapacity * unitBytes;
		desc.mappedAtCreation = false;
		Buffer bigger = wgpuDevice().createBuffer(desc);
		if (!bigger) { return false; }
		if (buffer) { buffer.release(); }
		buffer = bigger;
		capacity = newCapacity;
		remade = true;
		return true;
	}

	// The cube vertices and this frame's cubes, and the bind group naming
	// both. False when there is nothing to draw.
	// The entity geometry's storage buffer, (re)made when it changed;
	// `remade` says the bind groups naming it are stale.
	bool ensureCubeVertices(bool &remade)
	{
		if (w.cubeGeometry.empty()) { return false; }
		if (w.cubeGeometryDirty || !w.cubeVertexBuffer)
		{
			if (w.cubeVertexBuffer) { w.cubeVertexBuffer.release(); w.cubeVertexBuffer = nullptr; }
			w.cubeVertexBuffer = makeStorageBuffer(w.cubeGeometry.data(),
				w.cubeGeometry.size() * sizeof(float), "world entity geometry");
			if (!w.cubeVertexBuffer) { return false; }
			w.cubeGeometryDirty = false;
			remade = true;
		}
		return true;
	}

	bool prepareCubes(const std::vector<BlockCube> &cubes)
	{
		if (cubes.empty()) { return false; }

		bool remade = false;
		if (!ensureCubeVertices(remade)) { return false; }

		bool grown = false;
		if (!ensureBuffer(w.cubeInstanceBuffer, w.cubeInstanceCapacity, cubes.size(), sizeof(BlockCube),
			BufferUsage::Storage, "world block cubes", grown)) { return false; }
		wgpuQueue().writeBuffer(w.cubeInstanceBuffer, 0, cubes.data(), cubes.size() * sizeof(BlockCube));

		if (remade || grown || !w.cubeBindGroup)
		{
			if (w.cubeBindGroup) { w.cubeBindGroup.release(); w.cubeBindGroup = nullptr; }
			BindGroupEntry entries[2];
			entries[0] = Default;
			entries[0].binding = 0;
			entries[0].buffer = w.cubeVertexBuffer;
			entries[0].size = w.cubeVertexBuffer.getSize();
			entries[1] = Default;
			entries[1].binding = 1;
			entries[1].buffer = w.cubeInstanceBuffer;
			entries[1].size = w.cubeInstanceBuffer.getSize();
			BindGroupDescriptor groupDesc = Default;
			groupDesc.label = StringView("world cube bind group");
			groupDesc.layout = w.cubeBindGroupLayout;
			groupDesc.entryCount = 2;
			groupDesc.entries = entries;
			w.cubeBindGroup = wgpuDevice().createBindGroup(groupDesc);
		}
		return (bool)w.cubeBindGroup;
	}

	// A 1x1 white texture, where GL used its tempWhite for items with none.
	bool ensureWhiteTexture()
	{
		if (w.whiteView) { return true; }
		w.whiteTexture = createTarget("world white texture", TextureFormat::RGBA8Unorm,
			TextureUsage::TextureBinding | TextureUsage::CopyDst, 1, 1);
		if (!w.whiteTexture) { return false; }
		const uint8_t white[4] = { 255, 255, 255, 255 };
		TexelCopyTextureInfo destination = Default;
		destination.texture = w.whiteTexture;
		destination.mipLevel = 0;
		destination.origin = { 0, 0, 0 };
		destination.aspect = TextureAspect::All;
		TexelCopyBufferLayout layout = Default;
		layout.offset = 0;
		layout.bytesPerRow = 4;
		layout.rowsPerImage = 1;
		Extent3D size = { 1, 1, 1 };
		wgpuQueue().writeTexture(destination, white, sizeof(white), layout, size);
		w.whiteView = createTargetView(w.whiteTexture, "world white texture view", TextureFormat::RGBA8Unorm,
			TextureAspect::All, TextureUsage::TextureBinding);
		return (bool)w.whiteView;
	}

	// The bind group of four entity textures, made once per combination.
	BindGroup textureGroup(const uint32_t (&ids)[4])
	{
		const std::array<uint32_t, 4> key = { ids[0], ids[1], ids[2], ids[3] };
		auto found = w.textureGroups.find(key);
		if (found != w.textureGroups.end()) { return found->second; }

		BindGroupEntry entries[4];
		for (uint32_t i = 0; i < 4; i++)
		{
			TextureView view = ids[i] ? wgpuTextureView(ids[i]) : TextureView(nullptr);
			entries[i] = Default;
			entries[i].binding = i;
			entries[i].textureView = view ? view : w.whiteView;
		}
		BindGroupDescriptor groupDesc = Default;
		groupDesc.label = StringView("world entity textures");
		groupDesc.layout = w.textureBindGroupLayout;
		groupDesc.entryCount = 4;
		groupDesc.entries = entries;
		BindGroup group = wgpuDevice().createBindGroup(groupDesc);
		if (group) { w.textureGroups.emplace(key, group); }
		return group;
	}

	void releaseMesh(Mesh &mesh)
	{
		if (mesh.vertices) { mesh.vertices.release(); }
		if (mesh.indices) { mesh.indices.release(); }
		mesh = {};
	}

	// The fastest path the device allows, unless OURCRAFT_WORLD_DRAWS asks for
	// another. Indirect needs IndirectFirstInstance: each chunk's record
	// points at its range of the arena through firstInstance.
	DrawMode chooseDrawMode()
	{
		const bool firstInstance = wgpuDevice().hasFeature(FeatureName::IndirectFirstInstance);
		const bool multi = wgpuDevice().hasFeature((WGPUFeatureName)WGPUNativeFeature_MultiDrawIndirect);

		DrawMode mode = multi && firstInstance ? DrawMode::Multi
			: firstInstance ? DrawMode::Indirect : DrawMode::Direct;
		if (const char *env = std::getenv("OURCRAFT_WORLD_DRAWS"))
		{
			const std::string wanted = env;
			if (wanted == "direct") { mode = DrawMode::Direct; }
			else if (wanted == "indirect" && firstInstance) { mode = DrawMode::Indirect; }
			else if (wanted == "multi" && firstInstance && multi) { mode = DrawMode::Multi; }
			else { std::cerr << "WebGPU world: OURCRAFT_WORLD_DRAWS=" << wanted << " not available here\n"; }
		}
		std::cout << "WebGPU world draws: " << drawModeName(mode) << " (IndirectFirstInstance "
			<< (firstInstance ? "yes" : "no") << ", MultiDrawIndirect " << (multi ? "yes" : "no") << ")\n";
		return mode;
	}

	bool ensureIndirectBuffer(uint64_t records)
	{
		if (records <= w.indirectCapacity) { return true; }

		uint64_t capacity = w.indirectCapacity ? w.indirectCapacity : 1024;
		while (capacity < records) { capacity *= 2; }

		ErrorScope scope("world indirect buffer");
		BufferDescriptor desc = Default;
		desc.label = StringView("world indirect draws");
		desc.usage = BufferUsage::Indirect | BufferUsage::CopyDst;
		desc.size = capacity * sizeof(DrawArgs);
		desc.mappedAtCreation = false;
		Buffer buffer = wgpuDevice().createBuffer(desc);
		if (!buffer || scope.failed()) { return false; }

		// Draws already recorded keep the old buffer alive until they ran.
		if (w.indirectBuffer) { w.indirectBuffer.release(); }
		w.indirectBuffer = buffer;
		w.indirectCapacity = capacity;
		return true;
	}

	// ---- Milestone 15: the post chain (post.wgsl) -------------------------

	// The post chain's uniforms, sampler and bind group layout: made once.
	// createPost makes its pipelines (again on a shader reload).
	bool createPostResources()
	{
		ErrorScope scope("world post chain resources");

		BufferDescriptor bufferDesc = Default;
		bufferDesc.label = StringView("world post uniforms");
		bufferDesc.usage = BufferUsage::Uniform | BufferUsage::CopyDst;
		bufferDesc.size = sizeof(PostUniforms);
		bufferDesc.mappedAtCreation = false;
		w.postUniformBuffer = wgpuDevice().createBuffer(bufferDesc);

		// GL's FBO textures: linear, clamped. FXAA reads between texels.
		SamplerDescriptor samplerDesc = Default;
		samplerDesc.label = StringView("world post sampler");
		samplerDesc.addressModeU = AddressMode::ClampToEdge;
		samplerDesc.addressModeV = AddressMode::ClampToEdge;
		samplerDesc.addressModeW = AddressMode::ClampToEdge;
		samplerDesc.magFilter = FilterMode::Linear;
		samplerDesc.minFilter = FilterMode::Linear;
		samplerDesc.mipmapFilter = MipmapFilterMode::Nearest;
		samplerDesc.lodMinClamp = 0.0f;
		samplerDesc.lodMaxClamp = 32.0f;
		samplerDesc.compare = CompareFunction::Undefined;
		samplerDesc.maxAnisotropy = 1;
		w.postSampler = wgpuDevice().createSampler(samplerDesc);
		if (!w.postUniformBuffer || !w.postSampler) { return false; }

		BindGroupLayoutEntry entries[5];
		for (uint32_t i = 0; i < 5; i++)
		{
			entries[i] = Default;
			entries[i].binding = i;
			entries[i].visibility = ShaderStage::Fragment;
			entries[i].buffer.type = BufferBindingType::BindingNotUsed;
			entries[i].sampler.type = SamplerBindingType::BindingNotUsed;
			entries[i].texture.sampleType = TextureSampleType::BindingNotUsed;
			entries[i].storageTexture.access = StorageTextureAccess::BindingNotUsed;
		}
		entries[0].buffer.type = BufferBindingType::Uniform;
		entries[0].buffer.hasDynamicOffset = false;
		entries[0].buffer.minBindingSize = sizeof(PostUniforms);
		entries[1].texture.sampleType = TextureSampleType::Float;
		entries[1].texture.viewDimension = TextureViewDimension::_2D;
		entries[1].texture.multisampled = false;
		entries[2].sampler.type = SamplerBindingType::Filtering;
		// The world's depth (the sharpening by distance; read by textureLoad).
		entries[3].texture.sampleType = TextureSampleType::Depth;
		entries[3].texture.viewDimension = TextureViewDimension::_2D;
		entries[3].texture.multisampled = false;
		// The sky behind the world (the look sees through the haze; read by
		// textureLoad).
		entries[4].texture.sampleType = TextureSampleType::UnfilterableFloat;
		entries[4].texture.viewDimension = TextureViewDimension::_2D;
		entries[4].texture.multisampled = false;
		BindGroupLayoutDescriptor layoutDesc = Default;
		layoutDesc.label = StringView("world post bind group layout");
		layoutDesc.entryCount = 5;
		layoutDesc.entries = entries;
		w.postBindGroupLayout = wgpuDevice().createBindGroupLayout(layoutDesc);
		if (!w.postBindGroupLayout) { return false; }

		// Milestone G3: the splats' group, the same shape (two textures and
		// a sampler where the post group has the uniforms first).
		BindGroupLayoutEntry splatEntries[3];
		for (uint32_t i = 0; i < 3; i++)
		{
			splatEntries[i] = entries[1];
			splatEntries[i].binding = i;
		}
		splatEntries[2] = entries[2];
		splatEntries[2].binding = 2;
		layoutDesc.label = StringView("world splat bind group layout");
		layoutDesc.entryCount = 3;
		layoutDesc.entries = splatEntries;
		w.splatBindGroupLayout = wgpuDevice().createBindGroupLayout(layoutDesc);
		if (!w.splatBindGroupLayout) { return false; }
		return !scope.failed();
	}

	bool createPost()
	{
		ShaderModule module = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/post.wgsl");
		if (!module) { return false; }
		ErrorScope scope("world post chain");

		w.postPipelineLayout = createPipelineLayout("world post pipeline layout", &w.postBindGroupLayout, 1);
		BindGroupLayout toneMapGroups[2] = { w.postBindGroupLayout, w.splatBindGroupLayout };
		w.toneMapPipelineLayout = createPipelineLayout("world tone map pipeline layout", toneMapGroups, 2);

		// Each pass a fullscreen triangle into one target, no blending.
		auto pass = [&](const char *label, const char *fragmentEntry, TextureFormat format, PipelineLayout layout)
		{
			ColorTargetState target = Default;
			target.format = format;
			target.blend = nullptr;
			target.writeMask = ColorWriteMask::All;
			FragmentState fragment = Default;
			fragment.module = module;
			fragment.entryPoint = StringView(fragmentEntry);
			fragment.targetCount = 1;
			fragment.targets = &target;
			RenderPipelineDescriptor desc = Default;
			desc.label = StringView(label);
			desc.layout = layout;
			desc.vertex.module = module;
			desc.vertex.entryPoint = StringView("vs_fullscreen");
			desc.vertex.bufferCount = 0;
			desc.vertex.buffers = nullptr;
			desc.primitive.topology = PrimitiveTopology::TriangleList;
			desc.primitive.stripIndexFormat = IndexFormat::Undefined;
			desc.primitive.frontFace = FrontFace::CCW;
			desc.primitive.cullMode = CullMode::None;
			desc.depthStencil = nullptr;
			desc.fragment = &fragment;
			desc.multisample.count = 1;
			desc.multisample.mask = 0xFFFFFFFFu;
			desc.multisample.alphaToCoverageEnabled = false;
			return wgpuDevice().createRenderPipeline(desc);
		};
		w.toneMapToTexturePipeline = pass("world tone map, to the FXAA input", "fs_toneMap", w.hdrFormat,
			w.toneMapPipelineLayout);
		w.toneMapToSurfacePipeline = pass("world tone map, to the surface", "fs_toneMap", wgpuSurfaceFormat(),
			w.toneMapPipelineLayout);
		w.fxaaPipeline = pass("world FXAA", "fs_fxaa", wgpuSurfaceFormat(), w.postPipelineLayout);

		const bool invalid = scope.failed();
		module.release();
		return w.toneMapToTexturePipeline && w.toneMapToSurfacePipeline && w.fxaaPipeline && !invalid;
	}

	// ---- Milestone 16: bloom and the auto exposure (bloom.wgsl) ----------

	// Bloom's buffers, sampler, black texture and layouts: made once.
	bool createBloomResources()
	{
		ErrorScope scope("world bloom resources");

		BufferDescriptor bufferDesc = Default;
		bufferDesc.label = StringView("world bloom uniforms");
		bufferDesc.usage = BufferUsage::Uniform | BufferUsage::CopyDst;
		bufferDesc.size = sizeof(BloomUniforms);
		bufferDesc.mappedAtCreation = false;
		w.bloomUniformBuffer = wgpuDevice().createBuffer(bufferDesc);

		// The exposure's reading: one texel, in a row padded to the 256
		// bytes a texture-to-buffer copy asks of each row.
		bufferDesc.label = StringView("world exposure readback");
		bufferDesc.usage = BufferUsage::MapRead | BufferUsage::CopyDst;
		bufferDesc.size = 256;
		w.exposureReadBuffer = wgpuDevice().createBuffer(bufferDesc);

		SamplerDescriptor samplerDesc = Default;
		samplerDesc.label = StringView("world lens dirt sampler");
		samplerDesc.addressModeU = AddressMode::ClampToEdge;
		samplerDesc.addressModeV = AddressMode::ClampToEdge;
		samplerDesc.addressModeW = AddressMode::ClampToEdge;
		samplerDesc.magFilter = FilterMode::Nearest;
		samplerDesc.minFilter = FilterMode::Nearest;
		samplerDesc.mipmapFilter = MipmapFilterMode::Nearest;
		samplerDesc.lodMinClamp = 0.0f;
		samplerDesc.lodMaxClamp = 32.0f;
		samplerDesc.compare = CompareFunction::Undefined;
		samplerDesc.maxAnisotropy = 1;
		w.dirtSampler = wgpuDevice().createSampler(samplerDesc);

		// Black, as WebGPU zeroes a new texture.
		w.blackTexture = createTarget("world black", TextureFormat::RGBA8Unorm, TextureUsage::TextureBinding, 1, 1);
		if (w.blackTexture)
		{
			w.blackView = createTargetView(w.blackTexture, "world black view", TextureFormat::RGBA8Unorm,
				TextureAspect::All, TextureUsage::TextureBinding);
		}
		if (!w.bloomUniformBuffer || !w.exposureReadBuffer || !w.dirtSampler || !w.blackView) { return false; }

		// Uniforms, one source, its sampler; the apply adds three dirt
		// textures and their sampler.
		BindGroupLayoutEntry entries[8];
		for (uint32_t i = 0; i < 8; i++)
		{
			entries[i] = Default;
			entries[i].binding = i;
			entries[i].visibility = ShaderStage::Fragment;
			entries[i].buffer.type = BufferBindingType::BindingNotUsed;
			entries[i].sampler.type = SamplerBindingType::BindingNotUsed;
			entries[i].texture.sampleType = TextureSampleType::BindingNotUsed;
			entries[i].storageTexture.access = StorageTextureAccess::BindingNotUsed;
			if (i == 0)
			{
				entries[i].buffer.type = BufferBindingType::Uniform;
				entries[i].buffer.hasDynamicOffset = false;
				entries[i].buffer.minBindingSize = sizeof(BloomUniforms);
			}
			else if (i == 2 || i == 4)
			{
				entries[i].sampler.type = SamplerBindingType::Filtering;
			}
			else
			{
				// 6: milestone 18's depth, the rest color textures (7: the
				// sky's own copy, 2026-11-26).
				entries[i].texture.sampleType = i == 6 ? TextureSampleType(TextureSampleType::Depth)
					: TextureSampleType(TextureSampleType::Float);
				entries[i].texture.viewDimension = TextureViewDimension::_2D;
				entries[i].texture.multisampled = false;
			}
		}
		BindGroupLayoutDescriptor layoutDesc = Default;
		layoutDesc.label = StringView("world bloom bind group layout");
		layoutDesc.entryCount = 3;
		layoutDesc.entries = entries;
		w.bloomBindGroupLayout = wgpuDevice().createBindGroupLayout(layoutDesc);
		layoutDesc.label = StringView("world bloom apply bind group layout");
		layoutDesc.entryCount = 8;
		w.bloomApplyBindGroupLayout = wgpuDevice().createBindGroupLayout(layoutDesc);
		if (!w.bloomBindGroupLayout || !w.bloomApplyBindGroupLayout) { return false; }
		return !scope.failed();
	}

	// O17's Hi-Z march: the depth pyramid's passes (hiz.wgsl). Its group's
	// layout is made once, with the first.
	bool createHiz()
	{
		if (!w.hizBindGroupLayout)
		{
			BindGroupLayoutEntry entries[2] = { textureEntry(0, TextureSampleType::Depth),
				textureEntry(1, TextureSampleType::UnfilterableFloat) };
			w.hizBindGroupLayout = makeLayout("world reflection depth pyramid layout", entries, 2);
			if (!w.hizBindGroupLayout) { return false; }
		}
		ShaderModule module = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/hiz.wgsl");
		if (!module) { return false; }
		ErrorScope scope("world reflection depth pyramid");
		w.hizPipelineLayout = createPipelineLayout("world reflection depth pyramid pipeline layout",
			&w.hizBindGroupLayout, 1);
		auto pass = [&](const char *label, const char *fragmentEntry)
		{
			ColorTargetState target = Default;
			target.format = TextureFormat::R32Float;
			target.blend = nullptr;
			target.writeMask = ColorWriteMask::All;
			FragmentState fragment = Default;
			fragment.module = module;
			fragment.entryPoint = StringView(fragmentEntry);
			fragment.targetCount = 1;
			fragment.targets = &target;
			RenderPipelineDescriptor desc = Default;
			desc.label = StringView(label);
			desc.layout = w.hizPipelineLayout;
			desc.vertex.module = module;
			desc.vertex.entryPoint = StringView("vs_fullscreen");
			desc.vertex.bufferCount = 0;
			desc.vertex.buffers = nullptr;
			desc.primitive.topology = PrimitiveTopology::TriangleList;
			desc.primitive.stripIndexFormat = IndexFormat::Undefined;
			desc.primitive.frontFace = FrontFace::CCW;
			desc.primitive.cullMode = CullMode::None;
			desc.depthStencil = nullptr;
			desc.fragment = &fragment;
			desc.multisample.count = 1;
			desc.multisample.mask = 0xFFFFFFFFu;
			desc.multisample.alphaToCoverageEnabled = false;
			return wgpuDevice().createRenderPipeline(desc);
		};
		w.hizFirstPipeline = pass("world reflection depth pyramid, first", "fs_hizFirst");
		w.hizDownPipeline = pass("world reflection depth pyramid, down", "fs_hizDown");
		const bool invalid = scope.failed();
		module.release();
		return w.hizPipelineLayout && w.hizFirstPipeline && w.hizDownPipeline && !invalid;
	}

	bool createBloom()
	{
		ShaderModule module = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/bloom.wgsl");
		if (!module) { return false; }
		ErrorScope scope("world bloom");

		w.bloomPipelineLayout = createPipelineLayout("world bloom pipeline layout", &w.bloomBindGroupLayout, 1);
		w.bloomApplyPipelineLayout = createPipelineLayout("world bloom apply pipeline layout",
			&w.bloomApplyBindGroupLayout, 1);

		// Each pass a fullscreen triangle into one target; GL's
		// glBlendFunc(GL_ONE, GL_ONE) where it adds.
		BlendState add = Default;
		add.color.operation = BlendOperation::Add;
		add.color.srcFactor = BlendFactor::One;
		add.color.dstFactor = BlendFactor::One;
		add.alpha = add.color;
		auto pass = [&](const char *label, const char *fragmentEntry, TextureFormat format, bool blend,
			PipelineLayout layout, const ConstantEntry *constant)
		{
			ColorTargetState target = Default;
			target.format = format;
			target.blend = blend ? &add : nullptr;
			target.writeMask = ColorWriteMask::All;
			FragmentState fragment = Default;
			fragment.module = module;
			fragment.entryPoint = StringView(fragmentEntry);
			fragment.constantCount = constant ? 1 : 0;
			fragment.constants = constant;
			fragment.targetCount = 1;
			fragment.targets = &target;
			RenderPipelineDescriptor desc = Default;
			desc.label = StringView(label);
			desc.layout = layout;
			desc.vertex.module = module;
			desc.vertex.entryPoint = StringView("vs_fullscreen");
			desc.vertex.bufferCount = 0;
			desc.vertex.buffers = nullptr;
			desc.primitive.topology = PrimitiveTopology::TriangleList;
			desc.primitive.stripIndexFormat = IndexFormat::Undefined;
			desc.primitive.frontFace = FrontFace::CCW;
			desc.primitive.cullMode = CullMode::None;
			desc.depthStencil = nullptr;
			desc.fragment = &fragment;
			desc.multisample.count = 1;
			desc.multisample.mask = 0xFFFFFFFFu;
			desc.multisample.alphaToCoverageEnabled = false;
			return wgpuDevice().createRenderPipeline(desc);
		};
		const PipelineLayout layout = w.bloomPipelineLayout;
		// The filter reads the depth and the sky too: the apply's layout.
		w.bloomFilterPipeline = pass("world bloom filter", "fs_filter", w.hdrFormat, true,
			w.bloomApplyPipelineLayout, nullptr);
		w.bloomDownPipeline = pass("world bloom down", "fs_down", w.hdrFormat, false, layout, nullptr);
		w.bloomTentPipeline = pass("world bloom copy", "fs_tent", w.hdrFormat, false, layout, nullptr);
		w.bloomUpPipeline = pass("world bloom up", "fs_tent", w.hdrFormat, true, layout, nullptr);
		for (int h = 0; h < 2; h++)
		{
			ConstantEntry constant = Default;
			constant.key = StringView("horizontal");
			constant.value = h;
			w.bloomBlurPipelines[h] = pass(h ? "world bloom blur, horizontal" : "world bloom blur, vertical",
				"fs_blur", w.hdrFormat, false, layout, &constant);
		}
		w.bloomApplyPipeline = pass("world bloom apply", "fs_apply", w.hdrFormat, true,
			w.bloomApplyPipelineLayout, nullptr);
		w.exposurePipeline = pass("world exposure average", "fs_average", TextureFormat::RGBA16Float, false,
			layout, nullptr);
		// Milestone 17: the HDR color into last frame's RGBA8 copy, texel
		// for texel (the same size, so the read lands on texel centers).
		w.lastColorPipeline = pass("world last frame color", "fs_average", TextureFormat::RGBA8Unorm, false,
			layout, nullptr);
		// O17: and its view depth at half size, for the half-size reflections.
		w.lastHalfDepthPipeline = pass("world last frame depth, half", "fs_averageDepth", TextureFormat::R16Float,
			false, layout, nullptr);

		const bool invalid = scope.failed();
		module.release();
		return w.bloomFilterPipeline && w.bloomDownPipeline && w.bloomTentPipeline && w.bloomUpPipeline
			&& w.bloomBlurPipelines[0] && w.bloomBlurPipelines[1] && w.bloomApplyPipeline && w.exposurePipeline
			&& w.lastColorPipeline && w.lastHalfDepthPipeline && !invalid;
	}

	// A bloom group: the uniforms, one view, the linear sampler.
	BindGroup bloomGroup(TextureView view, const char *label)
	{
		BindGroupEntry entries[3];
		for (uint32_t i = 0; i < 3; i++) { entries[i] = Default; entries[i].binding = i; }
		entries[0].buffer = w.bloomUniformBuffer;
		entries[0].size = sizeof(BloomUniforms);
		entries[1].textureView = view;
		entries[2].sampler = w.postSampler;
		BindGroupDescriptor desc = Default;
		desc.label = StringView(label);
		desc.layout = w.bloomBindGroupLayout;
		desc.entryCount = 3;
		desc.entries = entries;
		return wgpuDevice().createBindGroup(desc);
	}

	// One texture with `levels` mips, a view and a reading group per mip.
	Texture mipChain(const char *label, TextureFormat format, int width, int height, int levels,
		std::vector<TextureView> &views, std::vector<BindGroup> &groups)
	{
		TextureDescriptor desc = Default;
		desc.label = StringView(label);
		desc.usage = TextureUsage::RenderAttachment | TextureUsage::TextureBinding | TextureUsage::CopySrc;
		desc.dimension = TextureDimension::_2D;
		desc.size = { (uint32_t)width, (uint32_t)height, 1 };
		desc.format = format;
		desc.mipLevelCount = (uint32_t)levels;
		desc.sampleCount = 1;
		desc.viewFormatCount = 0;
		desc.viewFormats = nullptr;
		Texture texture = wgpuDevice().createTexture(desc);
		if (!texture) { return nullptr; }
		for (int m = 0; m < levels; m++)
		{
			TextureViewDescriptor viewDesc = Default;
			viewDesc.label = StringView(label);
			viewDesc.format = format;
			viewDesc.dimension = TextureViewDimension::_2D;
			viewDesc.baseMipLevel = (uint32_t)m;
			viewDesc.mipLevelCount = 1;
			viewDesc.baseArrayLayer = 0;
			viewDesc.arrayLayerCount = 1;
			viewDesc.aspect = TextureAspect::All;
			viewDesc.usage = TextureUsage::RenderAttachment | TextureUsage::TextureBinding;
			views.push_back(texture.createView(viewDesc));
			groups.push_back(views.back() ? bloomGroup(views.back(), label) : nullptr);
		}
		return texture;
	}

	// GL's bloom levels for a surface size: from half the surface, halving
	// while both sides stay above 4 and one at least 12 (the last level
	// kept is the one before that test fails).
	int bloomMipsFor(int width, int height)
	{
		int mips = 0;
		int mipW = width / 2;
		int mipH = height / 2;
		for (int i = 0; i < 16; i++)
		{
			if (mipW <= 4 || mipH <= 4 || (mipW < 12 && mipH < 12)) { break; }
			mipW /= 2;
			mipH /= 2;
			mips = i;
		}
		return mips;
	}

	bool ensureBloomTargets(int width, int height)
	{
		releaseBloomTargets();
		if (!w.bloomBindGroupLayout) { return false; }
		// Too small to halve: no bloom, no exposure readings (both skip
		// empty chains), the frame itself still drawn.
		if (width < 2 || height < 2) { return true; }

		w.colorSourceGroup = bloomGroup(w.gBufferViews[GColor], "world bloom source: HDR color");
		w.bloomSourceGroup = bloomGroup(w.gBufferViews[GBloom], "world bloom source: G-buffer bloom");

		w.bloomMips = bloomMipsFor(width, height);
		for (int k = 0; k < 2; k++)
		{
			w.blurTextures[k] = mipChain(k ? "world bloom blur 1" : "world bloom blur 0", w.hdrFormat,
				width / 2, height / 2, w.bloomMips + 1, w.blurViews[k], w.blurGroups[k]);
		}

		// floor(log2) of the larger side: from half the surface down to 1x1.
		int levels = 0;
		while ((std::max(width, height) >> (levels + 1)) > 0) { levels++; }
		w.exposureTexture = mipChain("world exposure average", TextureFormat::RGBA16Float, width / 2, height / 2,
			levels, w.exposureViews, w.exposureGroups);

		auto all = [](const auto &list) { return std::all_of(list.begin(), list.end(), [](const auto &x) { return bool(x); }); };
		return w.colorSourceGroup && w.bloomSourceGroup && w.blurTextures[0] && w.blurTextures[1]
			&& w.exposureTexture && all(w.blurViews[0]) && all(w.blurViews[1]) && all(w.blurGroups[0])
			&& all(w.blurGroups[1]) && all(w.exposureViews) && all(w.exposureGroups);
	}

	void releaseBloomTargets()
	{
		if (w.bloomApplyGroup) { w.bloomApplyGroup.release(); w.bloomApplyGroup = nullptr; }
		std::fill(std::begin(w.boundApplyViews), std::end(w.boundApplyViews), nullptr);
		if (w.bloomFilterGroup) { w.bloomFilterGroup.release(); w.bloomFilterGroup = nullptr; }
		std::fill(std::begin(w.boundFilterViews), std::end(w.boundFilterViews), nullptr);
		for (BindGroup *group : { &w.colorSourceGroup, &w.bloomSourceGroup })
		{
			if (*group) { group->release(); *group = nullptr; }
		}
		auto releaseChain = [](Texture &texture, std::vector<TextureView> &views, std::vector<BindGroup> &groups)
		{
			for (BindGroup &group : groups) { if (group) { group.release(); } }
			for (TextureView &view : views) { if (view) { view.release(); } }
			groups.clear();
			views.clear();
			if (texture) { texture.destroy(); texture.release(); texture = nullptr; }
		};
		releaseChain(w.blurTextures[0], w.blurViews[0], w.blurGroups[0]);
		releaseChain(w.blurTextures[1], w.blurViews[1], w.blurGroups[1]);
		// A copy recorded into the old chain but not yet submitted is still
		// fine: the texture is destroyed only once the queue is done with it.
		releaseChain(w.exposureTexture, w.exposureViews, w.exposureGroups);
	}

	// ---- Milestone 17: ambient occlusion (hbao.wgsl) ----------------------

	// The AO's uniforms and its two passes' layouts: made once.
	bool createHbaoResources()
	{
		ErrorScope scope("world hbao resources");

		BufferDescriptor bufferDesc = Default;
		bufferDesc.label = StringView("world hbao uniforms");
		bufferDesc.usage = BufferUsage::Uniform | BufferUsage::CopyDst;
		bufferDesc.size = sizeof(HbaoUniforms);
		bufferDesc.mappedAtCreation = false;
		w.hbaoUniformBuffer = wgpuDevice().createBuffer(bufferDesc);
		if (!w.hbaoUniformBuffer) { return false; }

		// Bindings 0 uniforms, 1 positions, 2 normals or 3 the AO, 4 the
		// sampler: two layouts, one for each pass.
		auto layout = [&](uint32_t textureBinding, TextureSampleType textureType, const char *label)
		{
			BindGroupLayoutEntry entries[4];
			const uint32_t bindings[4] = { 0, 1, textureBinding, 4 };
			for (uint32_t i = 0; i < 4; i++)
			{
				entries[i] = Default;
				entries[i].binding = bindings[i];
				entries[i].visibility = ShaderStage::Fragment;
				entries[i].buffer.type = BufferBindingType::BindingNotUsed;
				entries[i].sampler.type = SamplerBindingType::BindingNotUsed;
				entries[i].texture.sampleType = TextureSampleType::BindingNotUsed;
				entries[i].storageTexture.access = StorageTextureAccess::BindingNotUsed;
			}
			entries[0].buffer.type = BufferBindingType::Uniform;
			entries[0].buffer.hasDynamicOffset = false;
			entries[0].buffer.minBindingSize = sizeof(HbaoUniforms);
			for (uint32_t i : { 1u, 2u })
			{
				entries[i].texture.viewDimension = TextureViewDimension::_2D;
				entries[i].texture.multisampled = false;
			}
			entries[1].texture.sampleType = TextureSampleType::Float;
			entries[2].texture.sampleType = textureType;
			entries[3].sampler.type = SamplerBindingType::Filtering;
			BindGroupLayoutDescriptor desc = Default;
			desc.label = StringView(label);
			desc.entryCount = 4;
			desc.entries = entries;
			return wgpuDevice().createBindGroupLayout(desc);
		};
		w.hbaoBindGroupLayout = layout(2, TextureSampleType::Uint, "world hbao bind group layout");
		w.hbaoApplyBindGroupLayout = layout(3, TextureSampleType::Float, "world hbao apply bind group layout");
		if (!w.hbaoBindGroupLayout || !w.hbaoApplyBindGroupLayout) { return false; }
		return !scope.failed();
	}

	bool createHbao()
	{
		ShaderModule module = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/hbao.wgsl");
		if (!module) { return false; }
		ErrorScope scope("world hbao");

		w.hbaoPipelineLayout = createPipelineLayout("world hbao pipeline layout", &w.hbaoBindGroupLayout, 1);
		w.hbaoApplyPipelineLayout = createPipelineLayout("world hbao apply pipeline layout",
			&w.hbaoApplyBindGroupLayout, 1);

		// The apply: GL's glBlendFunci(0, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA).
		BlendState over = Default;
		over.color.operation = BlendOperation::Add;
		over.color.srcFactor = BlendFactor::SrcAlpha;
		over.color.dstFactor = BlendFactor::OneMinusSrcAlpha;
		over.alpha = over.color;
		auto pass = [&](const char *label, const char *fragmentEntry, TextureFormat format, const BlendState *blend,
			PipelineLayout pipelineLayout)
		{
			ColorTargetState target = Default;
			target.format = format;
			target.blend = blend;
			target.writeMask = ColorWriteMask::All;
			FragmentState fragment = Default;
			fragment.module = module;
			fragment.entryPoint = StringView(fragmentEntry);
			fragment.targetCount = 1;
			fragment.targets = &target;
			RenderPipelineDescriptor desc = Default;
			desc.label = StringView(label);
			desc.layout = pipelineLayout;
			desc.vertex.module = module;
			desc.vertex.entryPoint = StringView("vs_fullscreen");
			desc.vertex.bufferCount = 0;
			desc.vertex.buffers = nullptr;
			desc.primitive.topology = PrimitiveTopology::TriangleList;
			desc.primitive.stripIndexFormat = IndexFormat::Undefined;
			desc.primitive.frontFace = FrontFace::CCW;
			desc.primitive.cullMode = CullMode::None;
			desc.depthStencil = nullptr;
			desc.fragment = &fragment;
			desc.multisample.count = 1;
			desc.multisample.mask = 0xFFFFFFFFu;
			desc.multisample.alphaToCoverageEnabled = false;
			return wgpuDevice().createRenderPipeline(desc);
		};
		w.hbaoPipeline = pass("world hbao", "fs_hbao", TextureFormat::R8Unorm, nullptr, w.hbaoPipelineLayout);
		w.hbaoApplyPipeline = pass("world hbao apply", "fs_apply", w.hdrFormat, &over, w.hbaoApplyPipelineLayout);

		const bool invalid = scope.failed();
		module.release();
		return w.hbaoPipeline && w.hbaoApplyPipeline && !invalid;
	}

	// The AO target, half the surface, and the two passes' groups; and
	// last frame's color and positions.
	bool ensureHbaoTargets(int width, int height)
	{
		w.lastColorTexture = createTarget("world last frame color", TextureFormat::RGBA8Unorm,
			TextureUsage::RenderAttachment | TextureUsage::TextureBinding, width, height);
		w.lastPositionsTexture = createTarget("world last frame positions", gBufferFormat(GPosition),
			TextureUsage::CopyDst | TextureUsage::TextureBinding, width, height);
		w.hbaoTexture = createTarget("world hbao", TextureFormat::R8Unorm,
			TextureUsage::RenderAttachment | TextureUsage::TextureBinding, std::max(1, width / 2), std::max(1, height / 2));
		if (!w.lastColorTexture || !w.lastPositionsTexture || !w.hbaoTexture) { return false; }
		w.lastColorView = createTargetView(w.lastColorTexture, "world last frame color view", TextureFormat::RGBA8Unorm,
			TextureAspect::All, TextureUsage::RenderAttachment | TextureUsage::TextureBinding);
		w.lastPositionsView = createTargetView(w.lastPositionsTexture, "world last frame positions view",
			gBufferFormat(GPosition), TextureAspect::All, TextureUsage::TextureBinding);
		w.hbaoView = createTargetView(w.hbaoTexture, "world hbao view", TextureFormat::R8Unorm,
			TextureAspect::All, TextureUsage::RenderAttachment | TextureUsage::TextureBinding);
		if (!w.lastColorView || !w.lastPositionsView || !w.hbaoView) { return false; }

		auto group = [&](BindGroupLayout layout, uint32_t textureBinding, TextureView view, const char *label)
		{
			BindGroupEntry entries[4];
			const uint32_t bindings[4] = { 0, 1, textureBinding, 4 };
			for (uint32_t i = 0; i < 4; i++) { entries[i] = Default; entries[i].binding = bindings[i]; }
			entries[0].buffer = w.hbaoUniformBuffer;
			entries[0].size = sizeof(HbaoUniforms);
			entries[1].textureView = w.gBufferViews[GPosition];
			entries[2].textureView = view;
			entries[3].sampler = w.postSampler;
			BindGroupDescriptor desc = Default;
			desc.label = StringView(label);
			desc.layout = layout;
			desc.entryCount = 4;
			desc.entries = entries;
			return wgpuDevice().createBindGroup(desc);
		};
		w.hbaoBindGroup = group(w.hbaoBindGroupLayout, 2, w.gBufferViews[GNormal], "world hbao bind group");
		w.hbaoApplyBindGroup = group(w.hbaoApplyBindGroupLayout, 3, w.hbaoView, "world hbao apply bind group");
		return w.hbaoBindGroup && w.hbaoApplyBindGroup;
	}

	// ---- Milestone 18: the god rays and the underwater warp ---------------

	// A fullscreen pipeline of `module` into one target.
	RenderPipeline fullscreenPipeline(ShaderModule module, const char *label, const char *fragmentEntry,
		TextureFormat format, PipelineLayout layout)
	{
		ColorTargetState target = Default;
		target.format = format;
		target.blend = nullptr;
		target.writeMask = ColorWriteMask::All;
		FragmentState fragment = Default;
		fragment.module = module;
		fragment.entryPoint = StringView(fragmentEntry);
		fragment.targetCount = 1;
		fragment.targets = &target;
		RenderPipelineDescriptor desc = Default;
		desc.label = StringView(label);
		desc.layout = layout;
		desc.vertex.module = module;
		desc.vertex.entryPoint = StringView("vs_fullscreen");
		desc.vertex.bufferCount = 0;
		desc.vertex.buffers = nullptr;
		desc.primitive.topology = PrimitiveTopology::TriangleList;
		desc.primitive.stripIndexFormat = IndexFormat::Undefined;
		desc.primitive.frontFace = FrontFace::CCW;
		desc.primitive.cullMode = CullMode::None;
		desc.depthStencil = nullptr;
		desc.fragment = &fragment;
		desc.multisample.count = 1;
		desc.multisample.mask = 0xFFFFFFFFu;
		desc.multisample.alphaToCoverageEnabled = false;
		return wgpuDevice().createRenderPipeline(desc);
	}

	// A fragment-stage layout entry with nothing set.
	BindGroupLayoutEntry emptyEntry(uint32_t binding)
	{
		BindGroupLayoutEntry e = Default;
		e.binding = binding;
		e.visibility = ShaderStage::Fragment;
		e.buffer.type = BufferBindingType::BindingNotUsed;
		e.sampler.type = SamplerBindingType::BindingNotUsed;
		e.texture.sampleType = TextureSampleType::BindingNotUsed;
		e.storageTexture.access = StorageTextureAccess::BindingNotUsed;
		return e;
	}

	BindGroupLayoutEntry textureEntry(uint32_t binding, TextureSampleType type)
	{
		BindGroupLayoutEntry e = emptyEntry(binding);
		e.texture.sampleType = type;
		e.texture.viewDimension = TextureViewDimension::_2D;
		e.texture.multisampled = false;
		return e;
	}

	BindGroupLayoutEntry uniformEntry(uint32_t binding, uint64_t size)
	{
		BindGroupLayoutEntry e = emptyEntry(binding);
		e.buffer.type = BufferBindingType::Uniform;
		e.buffer.hasDynamicOffset = false;
		e.buffer.minBindingSize = size;
		return e;
	}

	BindGroupLayoutEntry samplerEntry(uint32_t binding)
	{
		BindGroupLayoutEntry e = emptyEntry(binding);
		e.sampler.type = SamplerBindingType::Filtering;
		return e;
	}

	BindGroupLayout makeLayout(const char *label, const BindGroupLayoutEntry *entries, uint32_t count)
	{
		BindGroupLayoutDescriptor desc = Default;
		desc.label = StringView(label);
		desc.entryCount = count;
		desc.entries = entries;
		return wgpuDevice().createBindGroupLayout(desc);
	}

	Buffer makeUniformBuffer(const char *label, uint64_t size)
	{
		BufferDescriptor desc = Default;
		desc.label = StringView(label);
		desc.usage = BufferUsage::Uniform | BufferUsage::CopyDst;
		desc.size = size;
		desc.mappedAtCreation = false;
		return wgpuDevice().createBuffer(desc);
	}

	// The TAA's uniforms and layouts: made once.
	bool createTaaResources()
	{
		ErrorScope scope("world taa resources");
		w.taaUniformBuffer = makeUniformBuffer("world taa uniforms", sizeof(TaaUniforms));
		const BindGroupLayoutEntry entries[7] = { uniformEntry(0, sizeof(TaaUniforms)),
			textureEntry(1, TextureSampleType::UnfilterableFloat), textureEntry(2, TextureSampleType::Depth),
			textureEntry(3, TextureSampleType::Float), samplerEntry(4), textureEntry(5, TextureSampleType::Uint),
			textureEntry(6, TextureSampleType::UnfilterableFloat) };
		w.taaBindGroupLayout = makeLayout("world taa bind group layout", entries, 7);
		const BindGroupLayoutEntry copyEntries[2] = { uniformEntry(0, sizeof(TaaUniforms)),
			textureEntry(1, TextureSampleType::UnfilterableFloat) };
		w.taaCopyBindGroupLayout = makeLayout("world taa copy bind group layout", copyEntries, 2);
		if (!w.taaUniformBuffer || !w.taaBindGroupLayout || !w.taaCopyBindGroupLayout) { return false; }
		return !scope.failed();
	}

	bool createTaa()
	{
		ShaderModule module = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/taa.wgsl");
		if (!module) { return false; }
		ErrorScope scope("world taa");
		w.taaPipelineLayout = createPipelineLayout("world taa pipeline layout", &w.taaBindGroupLayout, 1);
		w.taaCopyPipelineLayout = createPipelineLayout("world taa copy pipeline layout", &w.taaCopyBindGroupLayout, 1);
		{
			// Two targets: the history and the smoothed depth.
			ColorTargetState targets[2] = { Default, Default };
			targets[0].format = TextureFormat::RGBA16Float;
			targets[1].format = TextureFormat::R16Float;
			for (ColorTargetState &t : targets) { t.blend = nullptr; t.writeMask = ColorWriteMask::All; }
			FragmentState fragment = Default;
			fragment.module = module;
			fragment.entryPoint = StringView("fs_resolve");
			fragment.targetCount = 2;
			fragment.targets = targets;
			RenderPipelineDescriptor desc = Default;
			desc.label = StringView("world taa resolve");
			desc.layout = w.taaPipelineLayout;
			desc.vertex.module = module;
			desc.vertex.entryPoint = StringView("vs_fullscreen");
			desc.primitive.topology = PrimitiveTopology::TriangleList;
			desc.primitive.stripIndexFormat = IndexFormat::Undefined;
			desc.primitive.frontFace = FrontFace::CCW;
			desc.primitive.cullMode = CullMode::None;
			desc.depthStencil = nullptr;
			desc.fragment = &fragment;
			desc.multisample.count = 1;
			desc.multisample.mask = 0xFFFFFFFFu;
			desc.multisample.alphaToCoverageEnabled = false;
			w.taaResolvePipeline = wgpuDevice().createRenderPipeline(desc);
		}
		w.taaCopyPipeline = fullscreenPipeline(module, "world taa copy", "fs_copy", w.hdrFormat, w.taaCopyPipelineLayout);
		const bool invalid = scope.failed();
		module.release();
		return w.taaResolvePipeline && w.taaCopyPipeline && !invalid;
	}

	// The two histories and their groups, with the targets.
	bool ensureTaaTargets(int width, int height)
	{
		const TextureUsage usage = TextureUsage::RenderAttachment | TextureUsage::TextureBinding;
		for (int i = 0; i < 2; i++)
		{
			w.taaHistory[i] = createTarget("world taa history", TextureFormat::RGBA16Float, usage, width, height);
			if (!w.taaHistory[i]) { return false; }
			w.taaHistoryViews[i] = createTargetView(w.taaHistory[i], "world taa history view", TextureFormat::RGBA16Float,
				TextureAspect::All, usage);
			if (!w.taaHistoryViews[i]) { return false; }
			w.taaDepth[i] = createTarget("world taa smoothed depth", TextureFormat::R16Float, usage, width, height);
			if (!w.taaDepth[i]) { return false; }
			w.taaDepthViews[i] = createTargetView(w.taaDepth[i], "world taa smoothed depth view", TextureFormat::R16Float,
				TextureAspect::All, usage);
			if (!w.taaDepthViews[i]) { return false; }
		}
		for (int i = 0; i < 2; i++)
		{
			BindGroupEntry entries[7];
			for (uint32_t k = 0; k < 7; k++) { entries[k] = Default; entries[k].binding = k; }
			entries[0].buffer = w.taaUniformBuffer;
			entries[0].size = sizeof(TaaUniforms);
			entries[1].textureView = w.gBufferViews[GColor];
			entries[2].textureView = w.depthSampleView;
			entries[3].textureView = w.taaHistoryViews[i];
			entries[4].sampler = w.postSampler;
			entries[5].textureView = w.gBufferViews[GNormal]; // w: what moves by itself
			entries[6].textureView = w.taaDepthViews[i];
			BindGroupDescriptor desc = Default;
			desc.label = StringView("world taa resolve bind group");
			desc.layout = w.taaBindGroupLayout;
			desc.entryCount = 7;
			desc.entries = entries;
			w.taaResolveGroups[i] = wgpuDevice().createBindGroup(desc);

			BindGroupEntry copy[2] = { entries[0], entries[1] };
			copy[1].textureView = w.taaHistoryViews[i];
			desc.label = StringView("world taa copy bind group");
			desc.layout = w.taaCopyBindGroupLayout;
			desc.entryCount = 2;
			desc.entries = copy;
			w.taaCopyGroups[i] = wgpuDevice().createBindGroup(desc);
			if (!w.taaResolveGroups[i] || !w.taaCopyGroups[i]) { return false; }
		}
		w.taaHistoryValid = false;
		return true;
	}

	// The depth of field's uniforms and layout: made once.
	bool createDofResources()
	{
		ErrorScope scope("world dof resources");
		w.dofUniformBuffer = makeUniformBuffer("world dof uniforms", sizeof(DofUniforms));
		const BindGroupLayoutEntry entries[6] = { uniformEntry(0, sizeof(DofUniforms)),
			textureEntry(1, TextureSampleType::Float), textureEntry(2, TextureSampleType::Depth),
			textureEntry(3, TextureSampleType::UnfilterableFloat), samplerEntry(4),
			textureEntry(5, TextureSampleType::UnfilterableFloat) };
		w.dofBindGroupLayout = makeLayout("world dof bind group layout", entries, 6);
		if (!w.dofUniformBuffer || !w.dofBindGroupLayout) { return false; }
		return !scope.failed();
	}

	bool createDof()
	{
		ShaderModule module = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/dof.wgsl");
		if (!module) { return false; }
		ErrorScope scope("world dof");
		w.dofPipelineLayout = createPipelineLayout("world dof pipeline layout", &w.dofBindGroupLayout, 1);
		// The composite: premultiplied, over the HDR color.
		BlendState over = Default;
		over.color.operation = BlendOperation::Add;
		over.color.srcFactor = BlendFactor::One;
		over.color.dstFactor = BlendFactor::OneMinusSrcAlpha;
		over.alpha = over.color;
		auto pipeline = [&](const char *label, const char *entry, std::initializer_list<TextureFormat> formats,
			const BlendState *blend)
		{
			ColorTargetState targets[2];
			uint32_t count = 0;
			for (TextureFormat format : formats)
			{
				ColorTargetState &target = targets[count++];
				target = Default;
				target.format = format;
				target.blend = blend;
				target.writeMask = ColorWriteMask::All;
			}
			FragmentState fragment = Default;
			fragment.module = module;
			fragment.entryPoint = StringView(entry);
			fragment.targetCount = count;
			fragment.targets = targets;
			RenderPipelineDescriptor desc = Default;
			desc.label = StringView(label);
			desc.layout = w.dofPipelineLayout;
			desc.vertex.module = module;
			desc.vertex.entryPoint = StringView("vs_fullscreen");
			desc.vertex.bufferCount = 0;
			desc.vertex.buffers = nullptr;
			desc.primitive.topology = PrimitiveTopology::TriangleList;
			desc.primitive.stripIndexFormat = IndexFormat::Undefined;
			desc.primitive.frontFace = FrontFace::CCW;
			desc.primitive.cullMode = CullMode::None;
			desc.depthStencil = nullptr;
			desc.fragment = &fragment;
			desc.multisample.count = 1;
			desc.multisample.mask = 0xFFFFFFFFu;
			desc.multisample.alphaToCoverageEnabled = false;
			return wgpuDevice().createRenderPipeline(desc);
		};
		const TextureFormat field = TextureFormat::RGBA16Float;
		w.dofPipelines[World::DofFocus] = pipeline("world dof focus", "fs_focus", { TextureFormat::R32Float }, nullptr);
		w.dofPipelines[World::DofPrepare] = pipeline("world dof prepare", "fs_prepare", { field }, nullptr);
		w.dofPipelines[World::DofGather] = pipeline("world dof gather", "fs_gather", { field }, nullptr);
		w.dofPipelines[World::DofFill] = pipeline("world dof fill", "fs_fill", { field }, nullptr);
		w.dofPipelines[World::DofComposite] = pipeline("world dof composite", "fs_composite", { w.hdrFormat }, &over);
		const bool invalid = scope.failed();
		module.release();
		for (RenderPipeline p : w.dofPipelines) { if (!p) { return false; } }
		return !invalid;
	}

	// The half-size fields, the two focus texels, and the passes' groups.
	bool ensureDofTargets(int width, int height)
	{
		const int halfWidth = std::max(1, (width + 1) / 2), halfHeight = std::max(1, (height + 1) / 2);
		const TextureUsage usage = TextureUsage::RenderAttachment | TextureUsage::TextureBinding;
		static const char *const names[World::DofTextures] = { "world dof far colour", "world dof far blur",
			"world dof far fill" };
		for (int i = 0; i < World::DofTextures; i++)
		{
			const TextureFormat format = TextureFormat::RGBA16Float;
			w.dofTextures[i] = createTarget(names[i], format, usage, halfWidth, halfHeight);
			if (!w.dofTextures[i]) { return false; }
			w.dofViews[i] = createTargetView(w.dofTextures[i], names[i], format, TextureAspect::All, usage);
			if (!w.dofViews[i]) { return false; }
		}
		for (int i = 0; i < 2; i++)
		{
			w.dofFocus[i] = createTarget("world dof focus", TextureFormat::R32Float, usage, 1, 1);
			if (!w.dofFocus[i]) { return false; }
			w.dofFocusViews[i] = createTargetView(w.dofFocus[i], "world dof focus", TextureFormat::R32Float,
				TextureAspect::All, usage);
			if (!w.dofFocusViews[i]) { return false; }
		}
		// Each pass's texture: never the one it draws into.
		TextureView *v = w.dofViews;
		const TextureView reads[World::DofPasses] = {
			v[World::DofFarFill],   // focus
			w.gBufferViews[GColor], // prepare
			v[World::DofFarColor],  // gather
			v[World::DofFarBlur],   // fill
			v[World::DofFarFill],   // composite
		};
		for (int pass = 0; pass < World::DofPasses; pass++)
		{
			for (int f = 0; f < 2; f++)
			{
				for (int d = 0; d < 2; d++)
				{
					BindGroupEntry entries[6];
					for (uint32_t k = 0; k < 6; k++) { entries[k] = Default; entries[k].binding = k; }
					entries[0].buffer = w.dofUniformBuffer;
					entries[0].size = sizeof(DofUniforms);
					entries[1].textureView = reads[pass];
					entries[2].textureView = w.depthSampleView;
					entries[3].textureView = w.dofFocusViews[f];
					entries[4].sampler = w.postSampler;
					entries[5].textureView = w.taaDepthViews[d];
					BindGroupDescriptor desc = Default;
					desc.label = StringView("world dof bind group");
					desc.layout = w.dofBindGroupLayout;
					desc.entryCount = 6;
					desc.entries = entries;
					w.dofGroups[pass][f][d] = wgpuDevice().createBindGroup(desc);
					if (!w.dofGroups[pass][f][d]) { return false; }
				}
			}
		}
		w.dofFocusValid = false;
		return true;
	}

	void releaseDofTargets()
	{
		for (auto &byFocus : w.dofGroups)
		{
			for (auto &groups : byFocus)
			{
				for (BindGroup &g : groups) { if (g) { g.release(); g = nullptr; } }
			}
		}
		for (int i = 0; i < World::DofTextures; i++)
		{
			if (w.dofViews[i]) { w.dofViews[i].release(); w.dofViews[i] = nullptr; }
			if (w.dofTextures[i]) { w.dofTextures[i].destroy(); w.dofTextures[i].release(); w.dofTextures[i] = nullptr; }
		}
		for (int i = 0; i < 2; i++)
		{
			if (w.dofFocusViews[i]) { w.dofFocusViews[i].release(); w.dofFocusViews[i] = nullptr; }
			if (w.dofFocus[i]) { w.dofFocus[i].destroy(); w.dofFocus[i].release(); w.dofFocus[i] = nullptr; }
		}
	}

	// The god rays' and the warp's uniforms and layouts: made once.
	bool createRaysAndWarpResources()
	{
		ErrorScope scope("world god rays and warp resources");

		w.rayUniformBuffer = makeUniformBuffer("world god ray uniforms", sizeof(RayUniforms));
		w.warpUniformBuffer = makeUniformBuffer("world warp uniforms", sizeof(WarpUniforms));

		const BindGroupLayoutEntry maskEntries[1] = { textureEntry(3, TextureSampleType::Depth) };
		w.rayMaskBindGroupLayout = makeLayout("world god ray mask bind group layout", maskEntries, 1);
		const BindGroupLayoutEntry blurEntries[3] = { uniformEntry(0, sizeof(RayUniforms)),
			textureEntry(1, TextureSampleType::Float), samplerEntry(2) };
		w.rayBlurBindGroupLayout = makeLayout("world god ray blur bind group layout", blurEntries, 3);
		const BindGroupLayoutEntry warpEntries[4] = { uniformEntry(0, sizeof(WarpUniforms)),
			textureEntry(1, TextureSampleType::Float), textureEntry(2, TextureSampleType::Float), samplerEntry(3) };
		w.warpBindGroupLayout = makeLayout("world warp bind group layout", warpEntries, 4);
		if (!w.rayUniformBuffer || !w.warpUniformBuffer || !w.rayMaskBindGroupLayout || !w.rayBlurBindGroupLayout
			|| !w.warpBindGroupLayout)
		{
			return false;
		}
		return !scope.failed();
	}

	bool createRaysAndWarp()
	{
		ShaderModule rays = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/godRays.wgsl");
		ShaderModule warp = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/underwater.wgsl");
		if (!rays || !warp)
		{
			if (rays) { rays.release(); }
			if (warp) { warp.release(); }
			return false;
		}
		ErrorScope scope("world god rays and warp");

		w.rayMaskPipelineLayout = createPipelineLayout("world god ray mask pipeline layout", &w.rayMaskBindGroupLayout, 1);
		w.rayBlurPipelineLayout = createPipelineLayout("world god ray blur pipeline layout", &w.rayBlurBindGroupLayout, 1);
		w.warpPipelineLayout = createPipelineLayout("world warp pipeline layout", &w.warpBindGroupLayout, 1);

		w.rayMaskPipeline = fullscreenPipeline(rays, "world god ray mask", "fs_mask", w.hdrFormat, w.rayMaskPipelineLayout);
		w.rayBlurPipeline = fullscreenPipeline(rays, "world god ray blur", "fs_radialBlur", w.hdrFormat,
			w.rayBlurPipelineLayout);
		w.warpPipeline = fullscreenPipeline(warp, "world underwater warp", "fs_warp", w.hdrFormat, w.warpPipelineLayout);

		const bool invalid = scope.failed();
		rays.release();
		warp.release();
		return w.rayMaskPipeline && w.rayBlurPipeline && w.warpPipeline && !invalid;
	}

	// The half-size god ray targets, the warp's output, and their groups.
	bool ensureRayTargets(int width, int height)
	{
		const int halfWidth = std::max(1, width / 2), halfHeight = std::max(1, height / 2);
		const TextureUsage usage = TextureUsage::RenderAttachment | TextureUsage::TextureBinding;
		w.sunRaysTexture = createTarget("world god rays sun", w.hdrFormat, usage, halfWidth, halfHeight);
		w.sunRaysBlurTexture = createTarget("world god rays", w.hdrFormat, usage, halfWidth, halfHeight);
		w.warpTexture = createTarget("world underwater warp", w.hdrFormat, usage, width, height);
		if (!w.sunRaysTexture || !w.sunRaysBlurTexture || !w.warpTexture) { return false; }
		w.sunRaysView = createTargetView(w.sunRaysTexture, "world god rays sun view", w.hdrFormat, TextureAspect::All, usage);
		w.sunRaysBlurView = createTargetView(w.sunRaysBlurTexture, "world god rays view", w.hdrFormat, TextureAspect::All, usage);
		w.warpView = createTargetView(w.warpTexture, "world underwater warp view", w.hdrFormat, TextureAspect::All, usage);
		if (!w.sunRaysView || !w.sunRaysBlurView || !w.warpView) { return false; }

		auto group = [](BindGroupLayout layout, BindGroupEntry *entries, uint32_t count, const char *label)
		{
			BindGroupDescriptor desc = Default;
			desc.label = StringView(label);
			desc.layout = layout;
			desc.entryCount = count;
			desc.entries = entries;
			return wgpuDevice().createBindGroup(desc);
		};

		BindGroupEntry count[2];
		for (uint32_t i = 0; i < 2; i++) { count[i] = Default; count[i].binding = i; }
		count[0].textureView = w.depthSampleView;
		count[1].buffer = w.sunCountBuffer;
		count[1].size = 4;
		w.sunCountBindGroup = group(w.sunCountBindGroupLayout, count, 2, "world sun count bind group");

		BindGroupEntry mask = Default;
		mask.binding = 3;
		mask.textureView = w.depthSampleView;
		w.rayMaskBindGroup = group(w.rayMaskBindGroupLayout, &mask, 1, "world god ray mask bind group");

		BindGroupEntry blur[3];
		for (uint32_t i = 0; i < 3; i++) { blur[i] = Default; blur[i].binding = i; }
		blur[0].buffer = w.rayUniformBuffer;
		blur[0].size = sizeof(RayUniforms);
		blur[1].textureView = w.sunRaysView;
		blur[2].sampler = w.postSampler;
		w.rayBlurBindGroup = group(w.rayBlurBindGroupLayout, blur, 3, "world god ray blur bind group");

		BindGroupEntry warpEntries[4];
		for (uint32_t i = 0; i < 4; i++) { warpEntries[i] = Default; warpEntries[i].binding = i; }
		warpEntries[0].buffer = w.warpUniformBuffer;
		warpEntries[0].size = sizeof(WarpUniforms);
		warpEntries[1].textureView = w.gBufferViews[GColor];
		warpEntries[2].textureView = w.gBufferViews[GPosition];
		warpEntries[3].sampler = w.postSampler;
		w.warpBindGroup = group(w.warpBindGroupLayout, warpEntries, 4, "world warp bind group");

		return w.sunCountBindGroup && w.rayMaskBindGroup && w.rayBlurBindGroup && w.warpBindGroup;
	}

	// ---- Milestone 14: the sky (sky.wgsl) -------------------------------

	BindGroupLayoutEntry skyLayoutEntry(uint32_t binding, ShaderStage visibility)
	{
		BindGroupLayoutEntry e = Default;
		e.binding = binding;
		e.visibility = visibility;
		e.buffer.type = BufferBindingType::BindingNotUsed;
		e.sampler.type = SamplerBindingType::BindingNotUsed;
		e.texture.sampleType = TextureSampleType::BindingNotUsed;
		e.storageTexture.access = StorageTextureAccess::BindingNotUsed;
		return e;
	}

	// The skies' cubemaps and views, buffers, sampler, layouts and the bake's
	// group: made once. createSky makes the pipelines (again on a reload).
	bool createSkyResources()
	{
		ErrorScope scope("world sky resources");

		// A cubemap is a 2D texture with six layers, +X -X +Y -Y +Z -Z.
		// It is sampled through one view of dimension Cube, and each face
		// is drawn into through a 2D view of that one layer.
		const char *const skyNames[SkyKinds] = { "world day sky", "world twilight sky", "world night sky" };
		for (int k = 0; k < SkyKinds; k++)
		{
			TextureDescriptor desc = Default;
			desc.label = StringView(skyNames[k]);
			desc.usage = TextureUsage::RenderAttachment | TextureUsage::TextureBinding;
			desc.dimension = TextureDimension::_2D;
			desc.size = { skyCubeSize, skyCubeSize, 6 };
			desc.format = w.hdrFormat; // GL's GL_R11F_G11F_B10F
			desc.mipLevelCount = 1;
			desc.sampleCount = 1;
			desc.viewFormatCount = 0;
			desc.viewFormats = nullptr;
			w.skyCubes[k] = wgpuDevice().createTexture(desc);
			if (!w.skyCubes[k]) { return false; }

			TextureViewDescriptor viewDesc = Default;
			viewDesc.label = StringView(skyNames[k]);
			viewDesc.format = w.hdrFormat;
			viewDesc.dimension = TextureViewDimension::Cube;
			viewDesc.baseMipLevel = 0;
			viewDesc.mipLevelCount = 1;
			viewDesc.baseArrayLayer = 0;
			viewDesc.arrayLayerCount = 6;
			viewDesc.aspect = TextureAspect::All;
			viewDesc.usage = TextureUsage::TextureBinding;
			w.skyCubeViews[k] = w.skyCubes[k].createView(viewDesc);

			for (uint32_t face = 0; face < 6; face++)
			{
				viewDesc.dimension = TextureViewDimension::_2D;
				viewDesc.baseArrayLayer = face;
				viewDesc.arrayLayerCount = 1;
				viewDesc.usage = TextureUsage::RenderAttachment;
				w.skyFaceViews[k][face] = w.skyCubes[k].createView(viewDesc);
			}
		}

		BufferDescriptor bufferDesc = Default;
		bufferDesc.label = StringView("world sky bake settings");
		bufferDesc.usage = BufferUsage::Storage | BufferUsage::CopyDst;
		bufferDesc.size = sizeof(SkyBakeParams) * SkyKinds;
		bufferDesc.mappedAtCreation = false;
		w.skyBakeBuffer = wgpuDevice().createBuffer(bufferDesc);
		bufferDesc.label = StringView("world sky uniforms");
		bufferDesc.usage = BufferUsage::Uniform | BufferUsage::CopyDst;
		bufferDesc.size = sizeof(SkyUniforms);
		w.skyUniformBuffer = wgpuDevice().createBuffer(bufferDesc);
		if (!w.skyBakeBuffer || !w.skyUniformBuffer) { return false; }

		// Linear and clamped: GL's cubemap parameters, and gl2d's for the
		// sun and moon (loaded without pixelation or mipmaps).
		SamplerDescriptor samplerDesc = Default;
		samplerDesc.label = StringView("world sky sampler");
		samplerDesc.addressModeU = AddressMode::ClampToEdge;
		samplerDesc.addressModeV = AddressMode::ClampToEdge;
		samplerDesc.addressModeW = AddressMode::ClampToEdge;
		samplerDesc.magFilter = FilterMode::Linear;
		samplerDesc.minFilter = FilterMode::Linear;
		samplerDesc.mipmapFilter = MipmapFilterMode::Nearest;
		samplerDesc.lodMinClamp = 0.0f;
		samplerDesc.lodMaxClamp = 32.0f;
		samplerDesc.compare = CompareFunction::Undefined;
		samplerDesc.maxAnisotropy = 1;
		w.skySampler = wgpuDevice().createSampler(samplerDesc);
		if (!w.skySampler) { return false; }

		// The bake's group: the three skies' settings.
		BindGroupLayoutEntry bakeEntry = skyLayoutEntry(0, ShaderStage::Fragment);
		bakeEntry.buffer.type = BufferBindingType::ReadOnlyStorage;
		bakeEntry.buffer.hasDynamicOffset = false;
		bakeEntry.buffer.minBindingSize = 0;
		BindGroupLayoutDescriptor bakeLayoutDesc = Default;
		bakeLayoutDesc.label = StringView("world sky bake bind group layout");
		bakeLayoutDesc.entryCount = 1;
		bakeLayoutDesc.entries = &bakeEntry;
		w.skyBakeBindGroupLayout = wgpuDevice().createBindGroupLayout(bakeLayoutDesc);

		// The sky's and the sun's group: the uniforms, the three cubes, the
		// sampler, the sun and moon textures.
		BindGroupLayoutEntry skyEntries[7];
		skyEntries[0] = skyLayoutEntry(0, ShaderStage::Vertex | ShaderStage::Fragment);
		skyEntries[0].buffer.type = BufferBindingType::Uniform;
		skyEntries[0].buffer.hasDynamicOffset = false;
		skyEntries[0].buffer.minBindingSize = sizeof(SkyUniforms);
		for (uint32_t i = 1; i <= 3; i++)
		{
			skyEntries[i] = skyLayoutEntry(i, ShaderStage::Fragment);
			skyEntries[i].texture.sampleType = TextureSampleType::Float;
			skyEntries[i].texture.viewDimension = TextureViewDimension::Cube;
			skyEntries[i].texture.multisampled = false;
		}
		skyEntries[4] = skyLayoutEntry(4, ShaderStage::Fragment);
		skyEntries[4].sampler.type = SamplerBindingType::Filtering;
		for (uint32_t i = 5; i <= 6; i++)
		{
			skyEntries[i] = skyLayoutEntry(i, ShaderStage::Fragment);
			skyEntries[i].texture.sampleType = TextureSampleType::Float;
			skyEntries[i].texture.viewDimension = TextureViewDimension::_2D;
			skyEntries[i].texture.multisampled = false;
		}
		BindGroupLayoutDescriptor skyLayoutDesc = Default;
		skyLayoutDesc.label = StringView("world sky bind group layout");
		skyLayoutDesc.entryCount = 7;
		skyLayoutDesc.entries = skyEntries;
		w.skyBindGroupLayout = wgpuDevice().createBindGroupLayout(skyLayoutDesc);
		if (!w.skyBakeBindGroupLayout || !w.skyBindGroupLayout) { return false; }

		BindGroupEntry bakeGroupEntry = Default;
		bakeGroupEntry.binding = 0;
		bakeGroupEntry.buffer = w.skyBakeBuffer;
		bakeGroupEntry.size = sizeof(SkyBakeParams) * SkyKinds;
		BindGroupDescriptor bakeGroupDesc = Default;
		bakeGroupDesc.label = StringView("world sky bake bind group");
		bakeGroupDesc.layout = w.skyBakeBindGroupLayout;
		bakeGroupDesc.entryCount = 1;
		bakeGroupDesc.entries = &bakeGroupEntry;
		w.skyBakeBindGroup = wgpuDevice().createBindGroup(bakeGroupDesc);

		// Milestone 18: the god rays' second group, the scene's depth and the
		// flare's counter, and the counter's buffers.
		BindGroupLayoutEntry countEntries[2] = { textureEntry(0, TextureSampleType::Depth), emptyEntry(1) };
		countEntries[1].buffer.type = BufferBindingType::Storage;
		countEntries[1].buffer.hasDynamicOffset = false;
		countEntries[1].buffer.minBindingSize = 4;
		w.sunCountBindGroupLayout = makeLayout("world sun count bind group layout", countEntries, 2);
		bufferDesc.label = StringView("world sun count");
		bufferDesc.usage = BufferUsage::Storage | BufferUsage::CopySrc | BufferUsage::CopyDst;
		bufferDesc.size = 4;
		w.sunCountBuffer = wgpuDevice().createBuffer(bufferDesc);
		bufferDesc.label = StringView("world sun count readback");
		bufferDesc.usage = BufferUsage::MapRead | BufferUsage::CopyDst;
		w.sunReadBuffer = wgpuDevice().createBuffer(bufferDesc);
		if (!w.sunCountBindGroupLayout || !w.sunCountBuffer || !w.sunReadBuffer || !w.skyBakeBindGroup) { return false; }
		return !scope.failed();
	}

	// ---- Milestone G1b: rain and snow (precipitation.wgsl) ---------------

	bool createPrecipitationResources()
	{
		ErrorScope scope("world precipitation resources");
		w.precipitationUniformBuffer = makeUniformBuffer("world precipitation uniforms", sizeof(PrecipitationUniforms));
		BindGroupLayoutEntry entries[2] = { uniformEntry(0, sizeof(PrecipitationUniforms)), emptyEntry(1) };
		entries[0].visibility = ShaderStage::Vertex | ShaderStage::Fragment;
		entries[1].visibility = ShaderStage::Vertex;
		entries[1].buffer.type = BufferBindingType::ReadOnlyStorage;
		entries[1].buffer.hasDynamicOffset = false;
		entries[1].buffer.minBindingSize = sizeof(glm::vec2);
		w.precipitationBindGroupLayout = makeLayout("world precipitation bind group layout", entries, 2);
		if (!w.precipitationUniformBuffer || !w.precipitationBindGroupLayout) { return false; }
		return !scope.failed();
	}

	// Onto the G-buffer's color, blended by alpha; positions, normals and
	// bloom untouched; depth tested (Less) and not written; both faces.
	bool createPrecipitation()
	{
		ShaderModule module = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/precipitation.wgsl");
		if (!module) { return false; }
		ErrorScope scope("world precipitation");

		w.precipitationPipelineLayout = createPipelineLayout("world precipitation pipeline layout",
			&w.precipitationBindGroupLayout, 1);

		BlendState blend = Default;
		blend.color.operation = BlendOperation::Add;
		blend.color.srcFactor = BlendFactor::SrcAlpha;
		blend.color.dstFactor = BlendFactor::OneMinusSrcAlpha;
		blend.alpha.operation = BlendOperation::Add;
		blend.alpha.srcFactor = BlendFactor::Zero;
		blend.alpha.dstFactor = BlendFactor::One;
		ColorTargetState targets[GBufferSlots];
		colorTargets(ColorTargets::GBuffer, nullptr, targets);
		targets[GColor].blend = &blend;
		targets[GPosition].writeMask = ColorWriteMask::None;
		targets[GNormal].writeMask = ColorWriteMask::None;
		targets[GBloom].writeMask = ColorWriteMask::None;

		DepthStencilState depth = Default;
		depth.format = depthFormat;
		depth.depthWriteEnabled = OptionalBool::False;
		depth.depthCompare = CompareFunction::Less;
		depth.stencilFront.compare = CompareFunction::Always;
		depth.stencilFront.failOp = StencilOperation::Keep;
		depth.stencilFront.depthFailOp = StencilOperation::Keep;
		depth.stencilFront.passOp = StencilOperation::Keep;
		depth.stencilBack = depth.stencilFront;
		depth.stencilReadMask = 0;
		depth.stencilWriteMask = 0;

		RenderPipelineDescriptor desc = Default;
		desc.label = StringView("world precipitation");
		desc.layout = w.precipitationPipelineLayout;
		desc.vertex.module = module;
		desc.vertex.entryPoint = StringView("vs_precipitation");
		desc.vertex.bufferCount = 0;
		desc.vertex.buffers = nullptr;
		desc.primitive.topology = PrimitiveTopology::TriangleStrip;
		desc.primitive.stripIndexFormat = IndexFormat::Undefined;
		desc.primitive.frontFace = FrontFace::CCW;
		desc.primitive.cullMode = CullMode::None;
		desc.depthStencil = &depth;
		desc.multisample.count = 1;
		desc.multisample.mask = 0xFFFFFFFFu;
		desc.multisample.alphaToCoverageEnabled = false;
		FragmentState fragment = Default;
		fragment.module = module;
		fragment.entryPoint = StringView("fs_precipitation");
		fragment.targetCount = GBufferSlots;
		fragment.targets = targets;
		desc.fragment = &fragment;
		w.precipitationPipeline = wgpuDevice().createRenderPipeline(desc);

		const bool invalid = scope.failed();
		module.release();
		return w.precipitationPipeline && !invalid;
	}

	// Into this frame's encoder, after the transparent faces: the columns
	// setPrecipitation left, seen from render's camera.
	void recordWeather(CommandEncoder encoder);

	void recordPrecipitation(CommandEncoder encoder)
	{
		recordWeather(encoder);
		if (!w.precipitationPending) { return; }
		w.precipitationPending = false;
		if (!w.precipitationPipeline || !w.precipitationBindGroup || !w.precipitationColumns || !encoder) { return; }

		RenderPassEncoder pass = beginGBufferPass(encoder, false, "world precipitation pass");
		pass.setPipeline(w.precipitationPipeline);
		pass.setBindGroup(0, w.precipitationBindGroup, 0, nullptr);
		pass.draw(4, w.precipitationColumns, 0, 0);
		pass.end();
		pass.release();
		dumpTexture(encoder, w.gBufferTextures[GColor], DumpKind::Scene, "precipitation", "Precipitation pass: rain or snow");
	}

	// ---- The snow on the ground (snow.wgsl) -------------------------------

	bool createSnowResources()
	{
		ErrorScope scope("world snow resources");
		w.snowUniformBuffer = makeUniformBuffer("world snow uniforms", sizeof(SnowUniforms));
		BindGroupLayoutEntry entries[4] = { uniformEntry(0, sizeof(SnowUniforms)), emptyEntry(1),
			textureEntry(2, TextureSampleType::Float), samplerEntry(3) };
		entries[0].visibility = ShaderStage::Vertex | ShaderStage::Fragment;
		entries[1].visibility = ShaderStage::Vertex;
		entries[1].buffer.type = BufferBindingType::ReadOnlyStorage;
		entries[1].buffer.hasDynamicOffset = false;
		entries[1].buffer.minBindingSize = sizeof(glm::vec4);
		entries[2].visibility = ShaderStage::Vertex | ShaderStage::Fragment;
		entries[3].visibility = ShaderStage::Vertex | ShaderStage::Fragment;
		w.snowBindGroupLayout = makeLayout("world snow bind group layout", entries, 4);

		SamplerDescriptor samplerDesc = Default;
		samplerDesc.label = StringView("world snow tracks sampler");
		samplerDesc.addressModeU = AddressMode::Repeat;
		samplerDesc.addressModeV = AddressMode::Repeat;
		samplerDesc.addressModeW = AddressMode::Repeat;
		samplerDesc.magFilter = FilterMode::Linear;
		samplerDesc.minFilter = FilterMode::Linear;
		samplerDesc.mipmapFilter = MipmapFilterMode::Nearest;
		samplerDesc.lodMinClamp = 0.0f;
		samplerDesc.lodMaxClamp = 0.0f;
		samplerDesc.compare = CompareFunction::Undefined;
		samplerDesc.maxAnisotropy = 1;
		w.snowSampler = wgpuDevice().createSampler(samplerDesc);
		if (!w.snowUniformBuffer || !w.snowBindGroupLayout || !w.snowSampler) { return false; }
		return !scope.failed();
	}

	// Into the G-buffer whole, as the entities: color, position, normal,
	// depth tested and written. Both faces (it is only ever seen from above).
	bool createSnow()
	{
		ShaderModule module = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/snow.wgsl");
		if (!module) { return false; }
		ErrorScope scope("world snow");

		BindGroupLayout groups[2] = { w.bindGroupLayout, w.snowBindGroupLayout };
		w.snowPipelineLayout = createPipelineLayout("world snow pipeline layout", groups, 2);

		ColorTargetState targets[GBufferSlots];
		const uint32_t targetCount = colorTargets(ColorTargets::GBuffer, nullptr, targets);

		DepthStencilState depth = Default;
		depth.format = depthFormat;
		depth.depthWriteEnabled = OptionalBool::True;
		depth.depthCompare = CompareFunction::Less;
		depth.stencilFront.compare = CompareFunction::Always;
		depth.stencilFront.failOp = StencilOperation::Keep;
		depth.stencilFront.depthFailOp = StencilOperation::Keep;
		depth.stencilFront.passOp = StencilOperation::Keep;
		depth.stencilBack = depth.stencilFront;
		depth.stencilReadMask = 0;
		depth.stencilWriteMask = 0;

		RenderPipelineDescriptor desc = Default;
		desc.label = StringView("world snow");
		desc.layout = w.snowPipelineLayout;
		desc.vertex.module = module;
		desc.vertex.entryPoint = StringView("vs_snow");
		desc.vertex.bufferCount = 0;
		desc.vertex.buffers = nullptr;
		desc.primitive.topology = PrimitiveTopology::TriangleStrip;
		desc.primitive.stripIndexFormat = IndexFormat::Undefined;
		desc.primitive.frontFace = FrontFace::CCW;
		desc.primitive.cullMode = CullMode::None;
		desc.depthStencil = &depth;
		desc.multisample.count = 1;
		desc.multisample.mask = 0xFFFFFFFFu;
		desc.multisample.alphaToCoverageEnabled = false;
		FragmentState fragment = Default;
		fragment.module = module;
		fragment.entryPoint = StringView("fs_snow");
		fragment.targetCount = targetCount;
		fragment.targets = targets;
		desc.fragment = &fragment;
		w.snowPipeline = wgpuDevice().createRenderPipeline(desc);

		const bool invalid = scope.failed();
		module.release();
		return w.snowPipeline && w.snowPipelineLayout && !invalid;
	}

	// Into this frame's encoder, after the entities and before anything
	// transparent: the snow setSnow left, seen from render's camera.
	void recordSnow(CommandEncoder encoder)
	{
		if (!w.snowPending) { return; }
		w.snowPending = false;
		if (!w.snowPipeline || !w.snowBindGroup || !w.bindGroup || !w.depthView || !w.frameRendered || !encoder) { return; }

		RenderPassEncoder pass = beginGBufferPass(encoder, false, "world snow pass");
		pass.setPipeline(w.snowPipeline);
		pass.setBindGroup(0, w.bindGroup, 0, nullptr);
		pass.setBindGroup(1, w.snowBindGroup, 0, nullptr);
		pass.draw(w.snowStripVertices, w.snowRows, 0, 0);
		pass.end();
		pass.release();
		dumpTexture(encoder, w.gBufferTextures[GColor], DumpKind::Scene, "snow", "Snow pass: the snow on the ground");
	}

	// ---- Weather particles (weather.wgsl) ---------------------------------

	// The uniforms, the pool and the two bind group layouts: the simulation's
	// (uniforms, columns, the pool to write) and the draw's (uniforms, the
	// pool to read).
	bool createWeatherResources()
	{
		ErrorScope scope("world weather resources");
		w.weatherUniformBuffer = makeUniformBuffer("world weather uniforms", sizeof(WeatherUniforms));

		BufferDescriptor bufferDesc = Default;
		bufferDesc.label = StringView("world weather particles");
		bufferDesc.usage = BufferUsage::Storage | BufferUsage::CopyDst;
		bufferDesc.size = weatherPoolSize * weatherParticleBytes;
		bufferDesc.mappedAtCreation = false;
		w.weatherParticleBuffer = wgpuDevice().createBuffer(bufferDesc);

		BindGroupLayoutEntry compute[3] = { uniformEntry(0, sizeof(WeatherUniforms)), emptyEntry(1), emptyEntry(2) };
		compute[0].visibility = ShaderStage::Compute;
		compute[1].visibility = ShaderStage::Compute;
		compute[1].buffer.type = BufferBindingType::ReadOnlyStorage;
		compute[1].buffer.hasDynamicOffset = false;
		compute[1].buffer.minBindingSize = sizeof(glm::vec2);
		compute[2].visibility = ShaderStage::Compute;
		compute[2].buffer.type = BufferBindingType::Storage;
		compute[2].buffer.hasDynamicOffset = false;
		compute[2].buffer.minBindingSize = weatherParticleBytes;
		w.weatherComputeBindGroupLayout = makeLayout("world weather simulation bind group layout", compute, 3);

		BindGroupLayoutEntry draw[2] = { uniformEntry(0, sizeof(WeatherUniforms)), emptyEntry(3) };
		draw[0].visibility = ShaderStage::Vertex | ShaderStage::Fragment;
		draw[1].visibility = ShaderStage::Vertex;
		draw[1].buffer.type = BufferBindingType::ReadOnlyStorage;
		draw[1].buffer.hasDynamicOffset = false;
		draw[1].buffer.minBindingSize = weatherParticleBytes;
		w.weatherDrawBindGroupLayout = makeLayout("world weather draw bind group layout", draw, 2);
		if (!w.weatherUniformBuffer || !w.weatherParticleBuffer || !w.weatherComputeBindGroupLayout
			|| !w.weatherDrawBindGroupLayout) { return false; }

		BindGroupEntry entries[2] = { Default, Default };
		entries[0].binding = 0;
		entries[0].buffer = w.weatherUniformBuffer;
		entries[0].offset = 0;
		entries[0].size = sizeof(WeatherUniforms);
		entries[1].binding = 3;
		entries[1].buffer = w.weatherParticleBuffer;
		entries[1].offset = 0;
		entries[1].size = weatherPoolSize * weatherParticleBytes;
		BindGroupDescriptor groupDesc = Default;
		groupDesc.label = StringView("world weather draw bind group");
		groupDesc.layout = w.weatherDrawBindGroupLayout;
		groupDesc.entryCount = 2;
		groupDesc.entries = entries;
		w.weatherDrawBindGroup = wgpuDevice().createBindGroup(groupDesc);
		if (!w.weatherDrawBindGroup) { return false; }
		return !scope.failed();
	}

	// The simulation (a compute pipeline) and the draw, blended onto the
	// G-buffer's color as the sheets are. The compute pipeline is not in
	// forEachReloadable's list (render pipelines only): a new one replaces
	// the old here, and only when it was made.
	bool createWeather()
	{
		ShaderModule module = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/weather.wgsl");
		if (!module) { return false; }
		ErrorScope scope("world weather");

		w.weatherComputePipelineLayout = createPipelineLayout("world weather simulation pipeline layout",
			&w.weatherComputeBindGroupLayout, 1);
		w.weatherDrawPipelineLayout = createPipelineLayout("world weather draw pipeline layout",
			&w.weatherDrawBindGroupLayout, 1);

		ComputePipelineDescriptor computeDesc = Default;
		computeDesc.label = StringView("world weather simulation");
		computeDesc.layout = w.weatherComputePipelineLayout;
		computeDesc.compute.nextInChain = nullptr;
		computeDesc.compute.module = module;
		computeDesc.compute.entryPoint = StringView("simulate");
		computeDesc.compute.constantCount = 0;
		computeDesc.compute.constants = nullptr;
		ComputePipeline compute = wgpuDevice().createComputePipeline(computeDesc);

		BlendState blend = Default;
		blend.color.operation = BlendOperation::Add;
		blend.color.srcFactor = BlendFactor::SrcAlpha;
		blend.color.dstFactor = BlendFactor::OneMinusSrcAlpha;
		blend.alpha.operation = BlendOperation::Add;
		blend.alpha.srcFactor = BlendFactor::Zero;
		blend.alpha.dstFactor = BlendFactor::One;
		ColorTargetState targets[GBufferSlots];
		colorTargets(ColorTargets::GBuffer, nullptr, targets);
		targets[GColor].blend = &blend;
		targets[GPosition].writeMask = ColorWriteMask::None;
		targets[GNormal].writeMask = ColorWriteMask::None;
		targets[GBloom].writeMask = ColorWriteMask::None;

		DepthStencilState depth = Default;
		depth.format = depthFormat;
		depth.depthWriteEnabled = OptionalBool::False;
		depth.depthCompare = CompareFunction::Less;
		depth.stencilFront.compare = CompareFunction::Always;
		depth.stencilFront.failOp = StencilOperation::Keep;
		depth.stencilFront.depthFailOp = StencilOperation::Keep;
		depth.stencilFront.passOp = StencilOperation::Keep;
		depth.stencilBack = depth.stencilFront;
		depth.stencilReadMask = 0;
		depth.stencilWriteMask = 0;

		RenderPipelineDescriptor desc = Default;
		desc.label = StringView("world weather draw");
		desc.layout = w.weatherDrawPipelineLayout;
		desc.vertex.module = module;
		desc.vertex.entryPoint = StringView("vs_weather");
		desc.vertex.bufferCount = 0;
		desc.vertex.buffers = nullptr;
		desc.primitive.topology = PrimitiveTopology::TriangleStrip;
		desc.primitive.stripIndexFormat = IndexFormat::Undefined;
		desc.primitive.frontFace = FrontFace::CCW;
		desc.primitive.cullMode = CullMode::None;
		desc.depthStencil = &depth;
		desc.multisample.count = 1;
		desc.multisample.mask = 0xFFFFFFFFu;
		desc.multisample.alphaToCoverageEnabled = false;
		FragmentState fragment = Default;
		fragment.module = module;
		fragment.entryPoint = StringView("fs_weather");
		fragment.targetCount = GBufferSlots;
		fragment.targets = targets;
		desc.fragment = &fragment;
		w.weatherDrawPipeline = wgpuDevice().createRenderPipeline(desc);

		const bool invalid = scope.failed();
		module.release();
		if (compute && !invalid)
		{
			if (w.weatherComputePipeline) { w.weatherComputePipeline.release(); }
			w.weatherComputePipeline = compute;
		}
		else if (compute)
		{
			compute.release();
		}
		return w.weatherDrawPipeline && w.weatherComputePipeline && !invalid;
	}

	// Into this frame's encoder, after the transparent faces: one step of the
	// pool, then its draw, seen from render's camera.
	void recordWeather(CommandEncoder encoder)
	{
		if (!w.weatherPending) { return; }
		w.weatherPending = false;
		if (!w.weatherComputePipeline || !w.weatherDrawPipeline || !w.weatherComputeBindGroup
			|| !w.weatherDrawBindGroup || !encoder) { return; }

		ComputePassDescriptor computeDesc = Default;
		computeDesc.label = StringView("world weather simulation pass");
		computeDesc.timestampWrites = timeComputePass("world weather simulation pass");
		ComputePassEncoder compute = encoder.beginComputePass(computeDesc);
		compute.setPipeline(w.weatherComputePipeline);
		compute.setBindGroup(0, w.weatherComputeBindGroup, 0, nullptr);
		compute.dispatchWorkgroups((weatherPoolSize + 63) / 64, 1, 1);
		compute.end();
		compute.release();

		if (!w.weatherDrawn) { return; }
		RenderPassEncoder pass = beginGBufferPass(encoder, false, "world weather draw pass");
		pass.setPipeline(w.weatherDrawPipeline);
		pass.setBindGroup(0, w.weatherDrawBindGroup, 0, nullptr);
		pass.draw(4, w.weatherDrawn * weatherQuadsPerParticle, 0, 0);
		pass.end();
		pass.release();
		dumpTexture(encoder, w.gBufferTextures[GColor], DumpKind::Scene, "weather", "Weather pass: rain and snow particles");
	}

	bool createSky()
	{
		ShaderModule module = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/sky.wgsl");
		if (!module) { return false; }
		ErrorScope scope("world sky");

		w.skyBakePipelineLayout = createPipelineLayout("world sky bake pipeline layout", &w.skyBakeBindGroupLayout, 1);
		w.skyPipelineLayout = createPipelineLayout("world sky pipeline layout", &w.skyBindGroupLayout, 1);

		// Three pipelines, each a fullscreen triangle or a quad, no vertex
		// buffers.
		auto pipeline = [&](const char *label, PipelineLayout layout, const char *vertexEntry,
			const char *fragmentEntry, ColorTargetState *targets, uint32_t targetCount,
			const DepthStencilState *depth, PrimitiveTopology topology)
		{
			RenderPipelineDescriptor desc = Default;
			desc.label = StringView(label);
			desc.layout = layout;
			desc.vertex.module = module;
			desc.vertex.entryPoint = StringView(vertexEntry);
			desc.vertex.bufferCount = 0;
			desc.vertex.buffers = nullptr;
			desc.primitive.topology = topology;
			desc.primitive.stripIndexFormat = IndexFormat::Undefined;
			desc.primitive.frontFace = FrontFace::CCW;
			desc.primitive.cullMode = CullMode::None;
			desc.depthStencil = depth;
			desc.multisample.count = 1;
			desc.multisample.mask = 0xFFFFFFFFu;
			desc.multisample.alphaToCoverageEnabled = false;
			FragmentState fragment = Default;
			fragment.module = module;
			fragment.entryPoint = StringView(fragmentEntry);
			fragment.targetCount = targetCount;
			fragment.targets = targets;
			desc.fragment = &fragment;
			return wgpuDevice().createRenderPipeline(desc);
		};

		ColorTargetState one[GBufferSlots];
		colorTargets(ColorTargets::Hdr, nullptr, one);
		w.skyBakePipeline = pipeline("world sky bake", w.skyBakePipelineLayout, "vs_fullscreen", "fs_bake",
			one, 1, nullptr, PrimitiveTopology::TriangleList);

		// The sky copy and the HDR color: the same format, the same color.
		ColorTargetState two[2] = { one[0], one[0] };
		w.skyPipeline = pipeline("world sky", w.skyPipelineLayout, "vs_fullscreen", "fs_sky",
			two, 2, nullptr, PrimitiveTopology::TriangleList);

		// The sun and moon (renderSun): onto the G-buffer, the color added
		// by alpha (GL_SRC_ALPHA, GL_ONE), positions and normals untouched,
		// the bloom written over; at the far plane, LessEqual, so only
		// where nothing was drawn; no depth writes.
		BlendState add = Default;
		add.color.operation = BlendOperation::Add;
		add.color.srcFactor = BlendFactor::SrcAlpha;
		add.color.dstFactor = BlendFactor::One;
		add.alpha = add.color;
		ColorTargetState sunTargets[GBufferSlots];
		colorTargets(ColorTargets::GBuffer, nullptr, sunTargets);
		sunTargets[GColor].blend = &add;
		sunTargets[GPosition].writeMask = ColorWriteMask::None;
		sunTargets[GNormal].writeMask = ColorWriteMask::None;
		DepthStencilState depth = Default;
		depth.format = depthFormat;
		depth.depthWriteEnabled = OptionalBool::False;
		depth.depthCompare = CompareFunction::LessEqual;
		depth.stencilFront.compare = CompareFunction::Always;
		depth.stencilFront.failOp = StencilOperation::Keep;
		depth.stencilFront.depthFailOp = StencilOperation::Keep;
		depth.stencilFront.passOp = StencilOperation::Keep;
		depth.stencilBack = depth.stencilFront;
		depth.stencilReadMask = 0;
		depth.stencilWriteMask = 0;
		w.sunPipeline = pipeline("world sun and moon", w.skyPipelineLayout, "vs_sun", "fs_sun",
			sunTargets, GBufferSlots, &depth, PrimitiveTopology::TriangleStrip);

		// Milestone 18: the god rays' sun and moon, into one half-size
		// target, no blending or depth (GL's state for them), with a second
		// group: the scene's depth and the flare's counter.
		BindGroupLayout rayGroups[2] = { w.skyBindGroupLayout, w.sunCountBindGroupLayout };
		w.sunRaysPipelineLayout = createPipelineLayout("world sun rays pipeline layout", rayGroups, 2);
		w.sunRaysPipeline = pipeline("world sun and moon for the god rays", w.sunRaysPipelineLayout, "vs_sun",
			"fs_sunRays", one, 1, nullptr, PrimitiveTopology::TriangleStrip);

		const bool invalid = scope.failed();
		module.release();
		return w.skyBakePipeline && w.skyPipeline && w.sunPipeline && w.sunRaysPipeline && !invalid;
	}

	// The three skies' settings: the day sky's from the "Sky" colors, twilight
	// and night fixed.
	void skyBakeParams(const Lighting &lighting, SkyBakeParams params[SkyKinds])
	{
		params[DaySky].lightPos = glm::vec4(0, -1, 0, 0);
		params[DaySky].color1 = glm::vec4(lighting.daySkyColor, 0);
		params[DaySky].color2 = glm::vec4(lighting.daySkyHorizon, 0);
		params[DaySky].groundColor = glm::vec4(1, 1, 1, lighting.daySkyG);
		params[DaySky].flags = glm::uvec4(0);
		params[TwilightSky].lightPos = glm::vec4(glm::normalize(glm::vec3(0, -0.1f, 1)), 0);
		params[TwilightSky].color1 = glm::vec4(glm::vec3(22, 49, 111) * 0.9f / 255.f, 0);
		params[TwilightSky].color2 = glm::vec4(glm::vec3(35, 22, 36) * 0.9f / 255.f, 0);
		params[TwilightSky].groundColor = glm::vec4(1, 1, 1, 0.995f);
		params[TwilightSky].flags = glm::uvec4(0);
		params[NightSky].lightPos = glm::vec4(0, -1, 0, 0);
		params[NightSky].color1 = glm::vec4(glm::vec3(9, 15, 23) / 255.f * 0.2f, 0);
		params[NightSky].color2 = glm::vec4(glm::vec3(4, 8, 10) / 255.f * 0.2f, 0);
		params[NightSky].groundColor = glm::vec4(1, 1, 1, 0.850f);
		params[NightSky].flags = glm::uvec4(0);
	}

	// The sky as sky.wgsl draws it this frame, as two colours: straight up,
	// and what it gains toward the horizon (sky.wgsl's scatter depends only
	// on how high a direction points: zenith + horizon * (1 - height)^16).
	// The three skies by the time of day's weights, then the weather's grey
	// (overcastSky, which is linear in the colour). For the water, which
	// mirrors the sky in directions the screen does not show.
	void skyColours(const Lighting &lighting, glm::vec3 &zenith, glm::vec3 &horizon)
	{
		SkyBakeParams params[SkyKinds];
		skyBakeParams(lighting, params);
		zenith = glm::vec3(0.f);
		horizon = glm::vec3(0.f);
		for (int k = 0; k < SkyKinds; k++)
		{
			const float g = params[k].groundColor.w;
			const float g2 = g * g;
			const float miePhase = 1.5f * ((1.f - g2) / (2.f + g2)) / std::pow(1.f + g2, 1.5f);
			const float cosSunEarth = 1.f - std::abs(glm::normalize(glm::vec3(params[k].lightPos)).y);
			const float weight = lighting.skyWeights[k] * 1.2f;
			zenith += weight * (glm::vec3(params[k].color1) + miePhase * glm::vec3(params[k].color2));
			horizon += weight * (cosSunEarth + 1.f) * glm::vec3(params[k].color2);
		}
		const float overcast = glm::clamp(lighting.overcast, 0.f, 1.f);
		const glm::vec3 grey = glm::vec3(0.94f, 0.97f, 1.f) * (1.f - glm::clamp(lighting.skyDarken, -3.f, 1.f));
		auto clouded = [&](glm::vec3 c)
		{
			return glm::mix(c, grey * ((c.r + c.g + c.b) / 3.f), overcast);
		};
		zenith = clouded(zenith);
		horizon = clouded(horizon);
	}

	// GL's three skies (SkyBoxLoaderAndDrawer::createSkyTextures), baked
	// into their cubemaps when first needed and again when the day sky's
	// settings change (the ImGui "Sky" colors). Only the day sky takes
	// them; twilight and night are fixed. GL's bake also convolves and
	// prefilters each sky for image-based lighting; nothing reads those
	// (only the physicallyAccurateReflections path would, and a constant
	// turns it off), so they are not made.
	void bakeSkies(CommandEncoder encoder, const Lighting &lighting)
	{
		if (w.skyBaked && w.bakedDayColor == lighting.daySkyColor && w.bakedDayHorizon == lighting.daySkyHorizon
			&& w.bakedDayG == lighting.daySkyG) { return; }

		SkyBakeParams params[SkyKinds];
		skyBakeParams(lighting, params);
		wgpuQueue().writeBuffer(w.skyBakeBuffer, 0, params, sizeof(params));

		// Eighteen small passes, a face each: the face's view is the
		// target, and the draw's instance tells the shader which sky and
		// which face (a direct draw may start at any instance).
		for (uint32_t k = 0; k < SkyKinds; k++)
		{
			for (uint32_t face = 0; face < 6; face++)
			{
				RenderPassColorAttachment color = Default;
				color.view = w.skyFaceViews[k][face];
				color.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
				color.resolveTarget = nullptr;
				color.loadOp = LoadOp::Clear;
				color.storeOp = StoreOp::Store;
				color.clearValue = Color{ 0.0, 0.0, 0.0, 1.0 };
				RenderPassDescriptor passDesc = Default;
				passDesc.label = StringView("world sky bake pass");
				passDesc.colorAttachmentCount = 1;
				passDesc.colorAttachments = &color;
				passDesc.depthStencilAttachment = nullptr;
				passDesc.occlusionQuerySet = nullptr;
				passDesc.timestampWrites = timePass("world sky bake pass");
				RenderPassEncoder pass = encoder.beginRenderPass(passDesc);
				pass.setPipeline(w.skyBakePipeline);
				pass.setBindGroup(0, w.skyBakeBindGroup, 0, nullptr);
				pass.draw(3, 1, 0, k * 6 + face);
				pass.end();
				pass.release();
			}
		}

		if (!w.skyBaked) { std::cout << "WebGPU world: baked the three skies, 6 x 128x128 faces each\n"; }
		w.skyBaked = true;
		w.bakedDayColor = lighting.daySkyColor;
		w.bakedDayHorizon = lighting.daySkyHorizon;
		w.bakedDayG = lighting.daySkyG;
	}

	// The sky's group, remade when the sun or moon texture changes.
	bool ensureSkyBindGroup(uint32_t sunTexture, uint32_t moonTexture)
	{
		TextureView sunView = wgpuTextureView(sunTexture);
		TextureView moonView = wgpuTextureView(moonTexture);
		w.sunDrawable = sunView && moonView;
		if (!sunView || !moonView)
		{
			if (!ensureWhiteTexture()) { return false; }
			if (!sunView) { sunView = w.whiteView; }
			if (!moonView) { moonView = w.whiteView; }
		}
		if (w.skyBindGroup && sunView == w.boundSunView && moonView == w.boundMoonView) { return true; }
		if (w.skyBindGroup) { w.skyBindGroup.release(); w.skyBindGroup = nullptr; }

		BindGroupEntry entries[7];
		for (uint32_t i = 0; i < 7; i++) { entries[i] = Default; entries[i].binding = i; }
		entries[0].buffer = w.skyUniformBuffer;
		entries[0].size = sizeof(SkyUniforms);
		for (int k = 0; k < SkyKinds; k++) { entries[1 + k].textureView = w.skyCubeViews[k]; }
		entries[4].sampler = w.skySampler;
		entries[5].textureView = sunView;
		entries[6].textureView = moonView;
		BindGroupDescriptor desc = Default;
		desc.label = StringView("world sky bind group");
		desc.layout = w.skyBindGroupLayout;
		desc.entryCount = 7;
		desc.entries = entries;
		w.skyBindGroup = wgpuDevice().createBindGroup(desc);
		w.boundSunView = sunView;
		w.boundMoonView = moonView;
		return (bool)w.skyBindGroup;
	}

	// SunRenderer's createTBNMatrix: turns what faces (0, 0, -1) toward
	// `direction`.
	glm::mat4 sunFrame(const glm::vec3 &direction)
	{
		const glm::vec3 up(0.0f, 1.0f, 0.0f);
		const glm::vec3 forward = -glm::normalize(direction);
		const glm::vec3 right = glm::normalize(glm::cross(up, forward));
		const glm::vec3 newUp = glm::cross(forward, right);
		return glm::mat4(glm::mat3(right, newUp, forward));
	}

	// SunRenderer::render's matrix, scale included (GL scales two entries
	// of the final matrix rather than the quad).
	glm::mat4 sunMatrix(Camera &camera, const glm::vec3 &direction, float scale)
	{
		glm::mat4 m = camera.getProjectionMatrix() * camera.getViewMatrix() * sunFrame(direction);
		m[0][0] *= scale;
		m[1][1] *= scale;
		return m;
	}

	// The sun and the moon (renderSun), onto the G-buffer after the
	// entities and before the transparent passes, as GL draws them.
	// Milestone 18: renderSun's god ray passes, against the depth as the
	// opaque faces and entities left it (the transparent ones come after,
	// so water does not block the rays). At half size: the sun and moon
	// again (the sun also counting its visible pixels for the flare), the
	// geometry masked out, then the radial blur. Always run, so the rays
	// clear when the sun cannot be drawn.
	void recordSunRays(CommandEncoder encoder, bool drawable)
	{
		if (!w.sunRaysView || !w.sunRaysBlurView || !w.rayMaskBindGroup || !w.rayBlurBindGroup) { return; }
		encoder.clearBuffer(w.sunCountBuffer, 0, 4);

		RenderPassColorAttachment color = Default;
		color.view = w.sunRaysView;
		color.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
		color.resolveTarget = nullptr;
		color.loadOp = LoadOp::Clear;
		color.storeOp = StoreOp::Store;
		color.clearValue = Color{ 0.0, 0.0, 0.0, 0.0 };
		RenderPassDescriptor passDesc = Default;
		passDesc.label = StringView("world god rays sun pass");
		passDesc.colorAttachmentCount = 1;
		passDesc.colorAttachments = &color;
		passDesc.depthStencilAttachment = nullptr;
		passDesc.occlusionQuerySet = nullptr;
		passDesc.timestampWrites = timePass("world god rays sun pass");
		RenderPassEncoder pass = encoder.beginRenderPass(passDesc);
		if (drawable && w.sunCountBindGroup)
		{
			pass.setPipeline(w.sunRaysPipeline);
			pass.setBindGroup(0, w.skyBindGroup, 0, nullptr);
			pass.setBindGroup(1, w.sunCountBindGroup, 0, nullptr);
			pass.draw(4, 2, 0, 2); // instance 2 the sun, 3 the moon
		}
		pass.end();
		pass.release();

		fullscreenPass(encoder, w.sunRaysView, true, w.rayMaskPipeline, w.rayMaskBindGroup, "world god rays mask");
		fullscreenPass(encoder, w.sunRaysBlurView, false, w.rayBlurPipeline, w.rayBlurBindGroup, "world god rays blur");
		dumpTexture(encoder, w.sunRaysTexture, DumpKind::Linear, "god-rays-mask",
			"God rays: the sun, with the world's geometry masked out (half size)");
		dumpTexture(encoder, w.sunRaysBlurTexture, DumpKind::Linear, "god-rays-blur",
			"God rays: the mask blurred outward from the sun (half size)");

		// The count out, when no earlier one is still in flight.
		if (w.sunReadState == World::Readback::Idle)
		{
			encoder.copyBufferToBuffer(w.sunCountBuffer, 0, w.sunReadBuffer, 0, 4);
			w.sunReadState = World::Readback::Copied;
		}
	}

	void drawSunAndMoon()
	{
		if (!w.sunPending) { return; }
		w.sunPending = false;
		CommandEncoder encoder = wgpuFrameEncoder();
		if (!encoder) { return; }
		const bool drawable = w.sunDrawable && w.skyBindGroup;
		if (drawable)
		{
			RenderPassEncoder pass = beginGBufferPass(encoder, false, "world sun and moon pass");
			pass.setPipeline(w.sunPipeline);
			pass.setBindGroup(0, w.skyBindGroup, 0, nullptr);
			pass.draw(4, 2, 0, 0); // instance 0 the sun, 1 the moon
			pass.end();
			pass.release();
			dumpTexture(encoder, w.gBufferTextures[GColor], DumpKind::Scene, "sun-and-moon",
				"Sun and moon pass: the discs, behind the world's depth");
		}
		recordSunRays(encoder, drawable);
	}

	// Everything made from the WGSL files: the pipelines and their layouts
	// (milestone 20). Bind group layouts, buffers, samplers and bind groups
	// come from the *Resources functions and createLayoutAndUniforms, once.
	bool createPipelineSet()
	{
		return createPipelines() && createEntityPipelines() && createViewPipelines() && createSky()
			&& createPost() && createBloom() && createHiz() && createHbao() && createRaysAndWarp() && createTaa() && createDof() && createPrecipitation()
			&& createWeather() && createSnow();
	}

	// Every handle createPipelineSet assigns, for a reload to move aside,
	// put back or release. The block icons' and block textures' pipelines
	// are not here: they run once, at load.
	template <typename OnPipeline, typename OnLayout>
	void forEachReloadable(OnPipeline &&onPipeline, OnLayout &&onLayout)
	{
		RenderPipeline *const pipelines[] = {
			&w.pipeline, &w.prepassPipeline, &w.solidLessPipeline, &w.waterDepthPipeline, &w.peelPipeline,
			&w.finalPeelPipeline, &w.finalPlainPipeline, &w.reflectionPipeline, &w.reflectionHizPipeline, &w.decalPipeline,
			&w.cubePipeline, &w.linePipeline, &w.modelPipeline, &w.itemPipeline,
			&w.skyBakePipeline, &w.skyPipeline, &w.sunPipeline, &w.sunRaysPipeline,
			&w.toneMapToTexturePipeline, &w.toneMapToSurfacePipeline, &w.fxaaPipeline,
			&w.bloomFilterPipeline, &w.bloomDownPipeline, &w.bloomTentPipeline, &w.bloomUpPipeline,
			&w.bloomBlurPipelines[0], &w.bloomBlurPipelines[1], &w.bloomApplyPipeline, &w.exposurePipeline,
			&w.lastColorPipeline, &w.lastHalfDepthPipeline, &w.hizFirstPipeline, &w.hizDownPipeline,
			&w.hbaoPipeline, &w.hbaoApplyPipeline,
			&w.rayMaskPipeline, &w.rayBlurPipeline, &w.warpPipeline, &w.taaResolvePipeline, &w.taaCopyPipeline,
			&w.dofPipelines[0], &w.dofPipelines[1], &w.dofPipelines[2], &w.dofPipelines[3], &w.dofPipelines[4],
			&w.precipitationPipeline,
			&w.weatherDrawPipeline, &w.snowPipeline,
			&w.bladePipeline, &w.bladeEqualPipeline, &w.bladePrepassPipeline, &w.bladeShadowPipeline,
			&w.bushPipeline, &w.bushEqualPipeline, &w.bushPrepassPipeline, &w.bushShadowPipeline,
			&w.shellPipeline, &w.shellEqualPipeline, &w.shellPrepassPipeline,
			&w.turfPipeline, &w.turfEqualPipeline, &w.turfPrepassPipeline, &w.turfFillPipeline,
			&w.bushCountPipeline, &w.bladeCountPipeline, &w.shellCountPipeline,
			&w.flowerPipeline, &w.flowerEqualPipeline, &w.flowerPrepassPipeline, &w.flowerShadowPipeline,
			&w.flowerCountPipeline };
		for (RenderPipeline *pipeline : pipelines) { onPipeline(*pipeline); }
		for (RenderPipeline &pipeline : w.shadowPipelines) { onPipeline(pipeline); }
		for (RenderPipeline &pipeline : w.shadowSolidPipelines) { onPipeline(pipeline); }
		for (RenderPipeline &pipeline : w.viewPipelines) { onPipeline(pipeline); }

		PipelineLayout *const layouts[] = {
			&w.pipelineLayout, &w.transparentPipelineLayout, &w.blendPipelineLayout, &w.reflectionPipelineLayout, &w.decalPipelineLayout, &w.cubePipelineLayout,
			&w.entityPipelineLayout, &w.viewPipelineLayout, &w.skyBakePipelineLayout, &w.skyPipelineLayout,
			&w.sunRaysPipelineLayout, &w.postPipelineLayout, &w.toneMapPipelineLayout, &w.bloomPipelineLayout, &w.bloomApplyPipelineLayout,
			&w.hbaoPipelineLayout, &w.hbaoApplyPipelineLayout, &w.rayMaskPipelineLayout, &w.rayBlurPipelineLayout,
			&w.warpPipelineLayout, &w.taaPipelineLayout, &w.taaCopyPipelineLayout, &w.dofPipelineLayout, &w.precipitationPipelineLayout,
			&w.weatherComputePipelineLayout, &w.weatherDrawPipelineLayout, &w.snowPipelineLayout,
			&w.bladePipelineLayout, &w.countPipelineLayout, &w.hizPipelineLayout };
		for (PipelineLayout *layout : layouts) { onLayout(*layout); }
	}

	bool initialize()
	{
		if (w.initialized) { return true; }
		if (w.failed || !wgpuDevice()) { return false; }

		// The G-buffer's HDR format first: the pipelines name it.
		w.hdrFormat = wgpuDevice().hasFeature(FeatureName::RG11B10UfloatRenderable)
			? TextureFormat::RG11B10Ufloat : TextureFormat::RGBA16Float;
		if (const char *view = std::getenv("WGPU_GBUFFER_VIEW"))
		{
			w.compositeView = std::clamp(std::atoi(view), 0, gBufferViewCount - 1);
			std::cout << "WebGPU world: the composite shows " << gBufferViewLabels[w.compositeView] << "\n";
		}

		if (!createLayoutAndUniforms() || !createSkyResources() || !createPostResources() || !createBloomResources()
			|| !createHbaoResources() || !createRaysAndWarpResources() || !createTaaResources() || !createDofResources() || !createPrecipitationResources()
			|| !createWeatherResources() || !createGrassResources() || !createSnowResources()
			|| !createPipelineSet())
		{
			std::cerr << "WebGPU world: could not create the chunk face pipeline\n";
			w.failed = true;
			return false;
		}

		w.drawMode = chooseDrawMode();
		w.initialized = true;
		std::cout << "WebGPU world pipeline created\n";
		return true;
	}
}

void setBlockGeometry(const std::vector<float> &vertexData, const std::vector<float> &uvData,
	const std::vector<float> &atlasUVs)
{
	w.blockGeometry = vertexData;
	w.blockUVs = uvData;
	w.blockAtlasUVs = atlasUVs;
	w.bushAtlas = false;
	for (float value : w.blockAtlasUVs)
	{
		if (value != 0.f) { w.bushAtlas = true; break; }
	}
	w.blockGeometryDirty = true;
}

void setBlockTextures(const std::vector<uint64_t> &slots,
	const std::unordered_map<unsigned int, std::vector<unsigned int>> &spanned)
{
	w.textureSlots = slots;
	w.spannedTextures = spanned;
	w.texturesDirty = true;
}

void setBlockCubeGeometry(const std::vector<float> &vertices)
{
	w.cubeGeometry = vertices;
	w.cubeGeometryDirty = true;
}

void renderBlockIcons(const std::vector<BlockIcon> &icons, int size)
{
	if (icons.empty() || size <= 0) { return; }
	if (!initialize() || !updateResources())
	{
		std::cerr << "WebGPU world: block icons need the block geometry and textures first\n";
		return;
	}
	if (!w.iconPipeline && !createIconPipeline()) { return; }
	bool remade = false;
	if (!ensureCubeVertices(remade)) { return; }
	if (remade && w.cubeBindGroup) { w.cubeBindGroup.release(); w.cubeBindGroup = nullptr; }

	ErrorScope scope("world block icons");

	// blockIcons.wgsl's Icon.
	struct IconRecord
	{
		glm::mat4 viewProjection;
		glm::uvec4 slotsA, slotsB, flags;
	};
	static_assert(sizeof(IconRecord) == 112, "must match blockIcons.wgsl's Icon");

	// glm::ortho gives GL's -1..1 depth; WebGPU clips to 0..1.
	glm::mat4 toZeroOne(1.f);
	toZeroOne[2][2] = 0.5f;
	toZeroOne[3][2] = 0.5f;

	std::vector<IconRecord> records(icons.size());
	for (size_t i = 0; i < icons.size(); i++)
	{
		records[i].viewProjection = toZeroOne * icons[i].viewProjection;
		records[i].slotsA = icons[i].slotsA;
		records[i].slotsB = icons[i].slotsB;
		records[i].flags = glm::uvec4(icons[i].oneTexture ? 1u : 0u, 0, 0, 0);
	}
	Buffer recordBuffer = makeStorageBuffer(records.data(), records.size() * sizeof(IconRecord), "world block icon records");

	BindGroupEntry entries[2];
	entries[0] = Default;
	entries[0].binding = 0;
	entries[0].buffer = w.cubeVertexBuffer;
	entries[0].size = w.cubeVertexBuffer.getSize();
	entries[1] = Default;
	entries[1].binding = 1;
	entries[1].buffer = recordBuffer;
	entries[1].size = recordBuffer ? recordBuffer.getSize() : 0;
	BindGroupDescriptor groupDesc = Default;
	groupDesc.label = StringView("world block icon bind group");
	groupDesc.layout = w.cubeBindGroupLayout;
	groupDesc.entryCount = 2;
	groupDesc.entries = entries;
	BindGroup group = recordBuffer ? wgpuDevice().createBindGroup(groupDesc) : BindGroup(nullptr);

	// One depth buffer serves every icon: each pass clears it.
	Texture depthTexture = createTarget("world block icon depth", depthFormat, TextureUsage::RenderAttachment, size, size);
	TextureView depthView = depthTexture ? createTargetView(depthTexture, "world block icon depth view", depthFormat,
		TextureAspect::DepthOnly, TextureUsage::RenderAttachment) : TextureView(nullptr);

	uint32_t drawn = 0;
	if (group && depthView)
	{
		CommandEncoderDescriptor encoderDesc = Default;
		encoderDesc.label = StringView("world block icons");
		CommandEncoder encoder = wgpuDevice().createCommandEncoder(encoderDesc);

		const uint32_t vertexTotal = (uint32_t)(w.cubeGeometry.size() / 8);
		for (uint32_t i = 0; i < icons.size(); i++)
		{
			const BlockIcon &icon = icons[i];
			TextureView target = wgpuTextureView(icon.target);
			if (!target || icon.vertexCount == 0 || icon.firstVertex + icon.vertexCount > vertexTotal) { continue; }

			RenderPassColorAttachment color = Default;
			color.view = target;
			color.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
			color.resolveTarget = nullptr;
			color.loadOp = LoadOp::Clear;
			color.storeOp = StoreOp::Store;
			color.clearValue = Color{ 0.0, 0.0, 0.0, 0.0 };

			RenderPassDepthStencilAttachment depthAttachment = Default;
			depthAttachment.view = depthView;
			depthAttachment.depthLoadOp = LoadOp::Clear;
			depthAttachment.depthStoreOp = StoreOp::Discard;
			depthAttachment.depthClearValue = 1.f;
			depthAttachment.depthReadOnly = false;
			depthAttachment.stencilLoadOp = LoadOp::Undefined;
			depthAttachment.stencilStoreOp = StoreOp::Undefined;
			depthAttachment.stencilClearValue = 0;
			depthAttachment.stencilReadOnly = false;

			RenderPassDescriptor passDesc = Default;
			passDesc.label = StringView("world block icon pass");
			passDesc.colorAttachmentCount = 1;
			passDesc.colorAttachments = &color;
			passDesc.depthStencilAttachment = &depthAttachment;
			passDesc.occlusionQuerySet = nullptr;
			passDesc.timestampWrites = nullptr;
			RenderPassEncoder pass = encoder.beginRenderPass(passDesc);
			pass.setPipeline(w.iconPipeline);
			pass.setBindGroup(0, w.bindGroup, 0, nullptr);
			pass.setBindGroup(1, group, 0, nullptr);
			pass.draw(icon.vertexCount, 1, icon.firstVertex, i);
			pass.end();
			pass.release();
			wgpuMarkTargetDrawn(icon.target); // this pass cleared it
			drawn++;
		}

		CommandBufferDescriptor commandDesc = Default;
		commandDesc.label = StringView("world block icons");
		CommandBuffer commands = encoder.finish(commandDesc);
		wgpuQueue().submit(1, &commands);
		commands.release();
		encoder.release();
	}

	if (depthView) { depthView.release(); }
	if (depthTexture) { depthTexture.release(); } // freed once the submitted passes are done
	if (group) { group.release(); }
	if (recordBuffer) { recordBuffer.release(); }
	std::cout << "WebGPU world: drew " << drawn << " of " << icons.size() << " block icons\n";
}

bool textureSlotSpansBlocks(int slot)
{
	const std::vector<uint8_t> *spans = spannedSlots.load();
	return spans && slot >= 0 && slot < (int)spans->size() && (*spans)[slot];
}

void setChunkFaces(const Chunk *chunk, const std::vector<int> &bakedFaces)
{
	if (!wgpuDevice()) { return; }
	frameTrace::Scope traced(frameTrace::upload);
	frameTrace::count(frameTrace::chunksUploaded);
	frameTrace::count(frameTrace::facesUploaded, bakedFaces.size() / 4);

	// O15: the faces the shadow maps can draw with no fragment stage go
	// first, the rest after in their order (so the tufts stay last). Such a
	// face is a block face (a cube's, merged or not, or a half-detail one's),
	// not a grass sprite (which dissolves), with a texture slot that is
	// opaque in every texel (solidSlots).
	const std::vector<uint8_t> *solid = solidSlots.load();
	std::vector<int> sorted;
	uint32_t solidCount = 0;
	if (solid)
	{
		sorted.reserve(bakedFaces.size());
		auto isSolid = [&](size_t i)
		{
			const int orientation = bakedFaces[i] & 0x1FFF;
			if (!(orientation < 6 || (orientation >= 82 && orientation <= 87))) { return false; }
			if (bakedFaces[i + 2] & ((1 << 24) | (1 << 26))) { return false; } // water, tall grass
			const int slot = (bakedFaces[i] >> 16) & 0x7FF;
			return slot < (int)solid->size() && (*solid)[slot] != 0;
		};
		for (size_t i = 0; i + 3 < bakedFaces.size(); i += 4)
		{
			if (isSolid(i)) { sorted.insert(sorted.end(), bakedFaces.begin() + i, bakedFaces.begin() + i + 4); }
		}
		solidCount = (uint32_t)(sorted.size() / 4);
		for (size_t i = 0; i + 3 < bakedFaces.size(); i += 4)
		{
			if (!isSolid(i)) { sorted.insert(sorted.end(), bakedFaces.begin() + i, bakedFaces.begin() + i + 4); }
		}
	}
	const std::vector<int> &faces = solid ? sorted : bakedFaces;
	placeFaces(w.chunks, chunk, faces);
	if (auto placed = w.chunks.find(chunk); placed != w.chunks.end()) { placed->second.solidFaces = solidCount; }

	// The turf's faces: the grass tops (flag bit 3 of the y's flag byte, bit
	// 27 of the int: chunkFaces.wgsl's bladeGroundFlag), a cube's top
	// (orientation 2) or a half-detail one's (84, halfDetailTop), copied.
	{
		std::vector<int> tops;
		for (size_t i = 0; i + 3 < faces.size(); i += 4)
		{
			const int orientation = faces[i] & 0x1FFF;
			if ((faces[i + 2] & (1 << 27)) == 0 || (orientation != 2 && orientation != 84)) { continue; }
			// O2: a merged top (Chunk::bake's mergeFaces) goes back to one
			// face per block here, so the turf over it is as before: x by z
			// blocks (half detail: of 2), its size bits cleared.
			const int size = ((faces[i + 2] >> 8) & 0x3F) | (((faces[i] >> 13) & 7) << 6);
			if (size == 0) { tops.insert(tops.end(), faces.begin() + i, faces.begin() + i + 4); continue; }
			const int unit = orientation == 84 ? 2 : 1;
			for (int a = 0; a <= (size & 0xF); a++)
				for (int b = 0; b <= (size >> 4); b++)
				{
					tops.push_back(faces[i] & ~(7 << 13));
					tops.push_back(faces[i + 1] + a * unit);
					tops.push_back(faces[i + 2] & ~(0x3F << 8));
					tops.push_back(faces[i + 3] + b * unit);
				}
		}
		placeFaces(w.turfChunks, chunk, tops);
	}

	// Roadmap P2: count the tufts at the end of the range. A face is four
	// ints, the third the position's y with the flags byte on top; bit 2
	// of it (bit 26 of the int) marks a tuft (chunkFaces.wgsl's
	// tallGrassFlag; only the far grass bush sets it). Chunk::bake sorts the
	// faces by shape id (arangeData), and the far bush's rows are the
	// highest of anything baked into a chunk, so its faces come last. A
	// model added after grassBushFar.glb would break that: then a tuft is
	// found before the run, and the chunk is drawn whole, as before.
	auto it = w.chunks.find(chunk);
	if (it == w.chunks.end()) { return; }
	const size_t count = faces.size() / 4;

	// O15: how high and low the faces reach. A face's y is its block's
	// (blocks are centred on whole numbers). A merged side face (O2) reaches
	// its height in blocks up; half detail (82-87) works in pairs of blocks
	// from its y; any other shape (plants, models, swaying leaves) gets a
	// few blocks above its block.
	{
		int low = CHUNK_HEIGHT, high = 0;
		for (size_t i = 0; i < count; i++)
		{
			const int orientation = faces[i * 4] & 0x1FFF;
			const int y = faces[i * 4 + 2] & 0xFF;
			const int size = ((faces[i * 4 + 2] >> 8) & 0x3F) | (((faces[i * 4] >> 13) & 7) << 6);
			const int tall = (size >> 4) + 1;
			int bottom = y, top = y + 3;
			if (orientation < 6)
			{
				const bool side = orientation != 2 && orientation != 3;
				top = side ? y + tall - 1 : y;
			}
			else if (orientation >= 82 && orientation <= 87)
			{
				const int k = orientation - 82;
				const bool side = k != 2 && k != 3;
				bottom = y - 2;
				top = y + (side ? 2 * tall : 2);
			}
			low = std::min(low, bottom);
			high = std::max(high, top);
		}
		if (count > 0)
		{
			it->second.minY = (float)low - 1.f;
			it->second.maxY = (float)high + 1.f;
		}
	}

	auto isTuft = [&](size_t i) { return (faces[i * 4 + 2] & (1 << 26)) != 0; };
	size_t run = 0;
	while (run < count && isTuft(count - 1 - run)) { run++; }
	for (size_t i = 0; i + run < count; i++)
	{
		if (isTuft(i))
		{
			if (w.chunksWithTuftsOutOfOrder++ == 0)
			{
				std::cout << "WebGPU world: a chunk's tufts aren't the last of its faces; "
					"it is drawn with them however far (roadmap P2)\n";
			}
			run = 0;
			break;
		}
	}
	it->second.tuftFaces = (uint32_t)run;
}

void setChunkTransparentFaces(const Chunk *chunk, const std::vector<int> &faces)
{
	if (!wgpuDevice()) { return; }
	frameTrace::Scope traced(frameTrace::upload);
	frameTrace::count(frameTrace::facesUploaded, faces.size() / 4);
	placeFaces(w.transparentChunks, chunk, faces);
}

void removeChunk(const Chunk *chunk)
{
	static const std::vector<int> none;
	placeFaces(w.chunks, chunk, none);
	placeFaces(w.transparentChunks, chunk, none);
	placeFaces(w.turfChunks, chunk, none);
	w.chunkLights.erase(chunk);
}

void setChunkLights(const Chunk *chunk, const std::vector<glm::ivec4> &lights)
{
	if (lights.empty()) { w.chunkLights.erase(chunk); }
	else { w.chunkLights[chunk] = lights; }
}

void render(Camera &camera, const std::vector<Chunk *> &visibleChunks, const std::vector<BlockCube> &blockCubes,
	const glm::vec3 &waterColor, bool waterPeel, bool depthPrepass, const Lighting &lighting)
{
	if (!initialize()) { return; }
	w.surfaceDepthFilled = false;

	// Milestones 16 and 18: readings copied out in earlier frames.
	serviceReadbacks();
	dumpFrameStart(camera, lighting);
	startTimedFrame();

	// The point lights, as GL gathers them: the visible chunks' lists,
	// nearest chunk first (the list's end), until maxLights is reached
	// (the chunk that crosses it still counts whole; the shader reads at
	// most maxLights).
	w.frameLights.clear();
	if (lighting.useLights && lighting.maxLights > 0)
	{
		for (auto c = visibleChunks.rbegin(); c != visibleChunks.rend(); ++c)
		{
			auto it = w.chunkLights.find(*c);
			if (it == w.chunkLights.end()) { continue; }
			w.frameLights.insert(w.frameLights.end(), it->second.begin(), it->second.end());
			if ((int)w.frameLights.size() > lighting.maxLights) { break; }
		}
	}
	w.aoTextureId = lighting.aoTexture;
	w.waterTextureIds[0] = lighting.dudvTexture;
	w.waterTextureIds[1] = lighting.dudvNormalTexture;
	w.waterTextureIds[2] = lighting.causticsTexture;
	const int shadows = std::clamp(lighting.shadows, 0, 2);
	w.shadowsWanted = shadows != 0;

	if (!updateResources()) { return; }
	const bool drawShadows = shadows != 0 && w.shadowViews[0];

	int surfaceWidth = 0, surfaceHeight = 0;
	wgpuSurfaceSize(surfaceWidth, surfaceHeight);
	if (surfaceWidth <= 0 || surfaceHeight <= 0) { return; }
	// Roadmap F2: the world's targets at the render scale's share of the
	// surface. Everything below (the passes, the peel's copies, the
	// precipitation's pixels) works in the targets' size; the composite
	// samples them by uv onto the whole surface.
	const float renderScale = std::clamp(lighting.renderScale, 0.25f, 1.f);
	const int width = std::max(1, (int)std::lround(surfaceWidth * renderScale));
	const int height = std::max(1, (int)std::lround(surfaceHeight * renderScale));
	if (!ensureTargets(width, height)) { return; }

	// The camera's own fov and planes, the surface's aspect (the ratio the
	// game puts in camera.aspectRatio), but the 0..1 depth range.
	// Camera::getProjectionMatrix stays -1..1: the OpenGL path and the CPU
	// frustum culling both use it.
	const float aspect = (float)surfaceWidth / (float)surfaceHeight;
	const glm::mat4 steadyProjection = glm::perspectiveRH_ZO(camera.fovRadians, aspect,
		camera.closePlane, camera.farPlane);
	// Temporal anti-aliasing (taa.wgsl): the projection moved by a fraction
	// of a target pixel, a different one each frame (Halton 2, 3, eight
	// frames), for every pass that draws the world. Not with the PSX look,
	// whose cells average the pixels under them instead and whose vertices
	// snap to its grid.
	w.taaActive = w.techniques.taa && !lighting.psx && w.taaResolvePipeline && w.taaHistory[0];
	glm::mat4 projection = steadyProjection;
	if (w.taaActive)
	{
		auto halton = [](uint32_t i, uint32_t base)
		{
			float f = 1.f, r = 0.f;
			while (i > 0) { f /= (float)base; r += f * (float)(i % base); i /= base; }
			return r;
		};
		const uint32_t index = 1 + (w.taaFrame++ % 8);
		const glm::vec2 jitter = glm::vec2(halton(index, 2), halton(index, 3)) - 0.5f; // in pixels
		projection[2][0] += jitter.x * 2.f / (float)width;
		projection[2][1] += jitter.y * 2.f / (float)height;

		// This frame's NDC to last frame's clip space: back through this
		// frame's matrices to camera-relative space, the camera's step
		// added, then last frame's. Both without the jitter: the history is
		// the picture without it, so a still camera reads its history at the
		// pixel's own centre (with this frame's jitter it read a different
		// fraction of a pixel away each frame, and every read softened it).
		// In doubles: the far plane is far out. A step of more than 16
		// blocks in a frame (a teleport) starts the history again.
		const glm::dmat4 now = glm::dmat4(steadyProjection) * glm::dmat4(camera.getViewMatrix());
		const glm::dvec3 step = camera.position - w.taaPreviousCamera;
		if (glm::length(step) > 16.0) { w.taaHistoryValid = false; }
		const glm::dmat4 reproject = w.taaPreviousViewProjection * glm::translate(glm::dmat4(1.0), step)
			* glm::inverse(now);
		// OURCRAFT_TAA_BLEND: this frame's share of each pixel (0.1: about
		// ten frames' worth), for tuning.
		static const float blendFromEnvironment = []()
		{
			const char *env = std::getenv("OURCRAFT_TAA_BLEND");
			return env ? (float)std::atof(env) : -1.f;
		}();
		// OURCRAFT_TAA_SHARPEN: how much the copy sharpens (0.5; 0 none).
		// 0.5 gives back most of the block textures' detail, with no halo
		// (it stays inside the five pixels' own range).
		static const float sharpenFromEnvironment = []()
		{
			const char *env = std::getenv("OURCRAFT_TAA_SHARPEN");
			return env ? (float)std::atof(env) : -1.f;
		}();
		// OURCRAFT_TAA_STILL: a still pixel's share of each frame (0.04:
		// about 25 frames' worth, so the jitter's eight average; 0 treats
		// still pixels as the rest, as before 2026-11-25).
		static const float stillFromEnvironment = []()
		{
			const char *env = std::getenv("OURCRAFT_TAA_STILL");
			return env ? (float)std::atof(env) : -1.f;
		}();
		TaaUniforms taa;
		// Rain and snow are drawn into the HDR color over surfaces tagged
		// as still: their streaks must not gather. (Last frame's weather:
		// setPrecipitation comes after render.)
		taa.still = glm::vec4(stillFromEnvironment >= 0.f ? std::min(stillFromEnvironment, 1.f) : 0.04f,
			camera.closePlane, camera.farPlane, w.precipitationFalling ? 0.f : 1.f);
		taa.sharpen = glm::vec4(sharpenFromEnvironment >= 0.f ? std::min(sharpenFromEnvironment, 1.f) : 0.5f, 0.f, 0.f, 0.f);
		taa.reproject = glm::mat4(reproject);
		taa.params = glm::vec4(blendFromEnvironment > 0.f ? glm::clamp(blendFromEnvironment, 0.01f, 1.f) : 0.1f,
			std::max(lighting.exposure, 0.01f), w.taaHistoryValid ? 1.f : 0.f, 1.25f);
		wgpuQueue().writeBuffer(w.taaUniformBuffer, 0, &taa, sizeof(taa));
	}
	else
	{
		w.taaHistoryValid = false;
	}
	w.taaPreviousViewProjection = glm::dmat4(steadyProjection) * glm::dmat4(camera.getViewMatrix());
	w.taaPreviousCamera = camera.position;

	// Depth of field (dof.wgsl, far field only): the camera focuses on what
	// the crosshair points at, never past 32 blocks, easing over a quarter
	// of a second; past 3 times the focus (and 48 blocks past it: 96 blocks
	// at the farthest focus) it softens, fully at 3 times that (288).
	// OURCRAFT_DOF_RADIUS: the widest blur, in pixels at 1080 lines (8).
	// OURCRAFT_DOF_FOCUS=<blocks> holds the farthest focus (32).
	// OURCRAFT_DOF_RAMP=<share>,<blocks>,<multiple>: where the softening
	// starts (a multiple of the focus, at least so many blocks past it) and
	// ends (a multiple of the start); 3,48,3.
	w.dofActive = w.techniques.dof && w.dofPipelines[World::DofComposite] && w.dofTextures[0];
	if (w.dofActive)
	{
		static const float radiusFromEnvironment = []()
		{
			const char *env = std::getenv("OURCRAFT_DOF_RADIUS");
			return env ? (float)std::atof(env) : -1.f;
		}();
		static const float focusFromEnvironment = []()
		{
			const char *env = std::getenv("OURCRAFT_DOF_FOCUS");
			return env ? (float)std::atof(env) : -1.f;
		}();
		static const glm::vec3 rampFromEnvironment = []()
		{
			glm::vec3 ramp(3.f, 48.f, 3.f);
			if (const char *env = std::getenv("OURCRAFT_DOF_RAMP"))
			{
				std::sscanf(env, "%f,%f,%f", &ramp.x, &ramp.y, &ramp.z);
			}
			return ramp;
		}();
		const auto nowTime = std::chrono::steady_clock::now();
		const float seconds = w.dofFocusValid
			? glm::clamp(std::chrono::duration<float>(nowTime - w.dofLastFrame).count(), 0.f, 0.25f) : 0.f;
		w.dofLastFrame = nowTime;
		const float radius = (radiusFromEnvironment >= 0.f ? radiusFromEnvironment : 8.f) * (float)height / 1080.f;
		DofUniforms dof;
		dof.planes = glm::vec4(camera.closePlane, camera.farPlane, seconds,
			focusFromEnvironment > 0.f ? focusFromEnvironment : 32.f);
		dof.shape = glm::vec4(0.5f * radius, 2.f, 1.5f, w.dofFocusValid ? 0.f : 1.f);
		dof.size = glm::vec4((float)((width + 1) / 2), (float)((height + 1) / 2), (float)width, (float)height);
		dof.ramp = glm::vec4(rampFromEnvironment, 0.25f);
		// Judged by the TAA's smoothed depth while the TAA runs (it is
		// written before the depth of field reads it).
		dof.judge = glm::vec4(w.taaActive ? 1.f : 0.f, 0.f, 0.f, 0.f);
		wgpuQueue().writeBuffer(w.dofUniformBuffer, 0, &dof, sizeof(dof));
	}
	else
	{
		w.dofFocusValid = false;
	}

	// Camera-relative, as the GL renderer does: the shader subtracts the
	// integer part from each face's integer block position first, then the
	// fraction, so the floats stay small however far out the player is.
	glm::vec3 positionFloat = {};
	glm::ivec3 positionInt = {};
	camera.decomposePosition(positionFloat, positionInt);

	Uniforms uniforms;
	uniforms.viewProjection = projection * camera.getViewMatrix();
	w.frameViewProjection = uniforms.viewProjection;
	w.frameCameraPosition = camera.position;
	uniforms.positionInt = glm::ivec4(positionInt, 0);
	uniforms.positionFloat = glm::vec4(positionFloat, 0.f);
	uniforms.waterColor = glm::vec4(waterColor, 1.f); // linear, as GL's
	uniforms.planes = glm::vec4(camera.closePlane, camera.farPlane, 0.f, lighting.exposure);
	uniforms.view = camera.getViewMatrix();
	uniforms.sunDirection = glm::vec4(lighting.sunDirection, lighting.baseAmbientExtra);
	// w: how much leaf blocks' sides catch the sun (chunkFaces.wgsl's sunFacing).
	uniforms.sunLightColor = glm::vec4(lighting.sunLightColor, lighting.sunlitLeaves);
	uniforms.ambientColor = glm::vec4(lighting.ambientColor, 0.f);
	uniforms.lightParams = glm::ivec4(lighting.skyLightIntensity,
		(int)std::min<size_t>(w.frameLights.size(), (size_t)std::max(lighting.maxLights, 0)),
		drawShadows ? shadows : 0, lighting.ssr ? (lighting.ssrHalf ? 2 : 1) : 0);
	// O17: 2, the transparent surfaces' reflections from the half-size pass.
	w.frameHalfReflections = lighting.ssr && lighting.ssrHalf;
	// O17's Hi-Z march for those (the setting "Rays").
	w.frameHizReflections = lighting.ssrHiz;
	uniforms.projection = projection;
	// The reflections march through last frame's positions and take last
	// frame's colour (recordLastFrame). They look a point of the ray up
	// where it was on last frame's screen, by last frame's camera (as TAA
	// reads its history), and compare its depth there in last frame's view
	// (2026-11-30). Read at this frame's screen position instead, a turning
	// camera put every hit off by that frame's turn, which far off at a low
	// angle threw the water's reflection about. OURCRAFT_SSR_REPROJECT=0
	// reads them at this frame's position (as before). A step of more than
	// 16 blocks (a teleport) reads them as before for that frame.
	{
		static const bool reprojectReflections = []()
		{
			const char *env = std::getenv("OURCRAFT_SSR_REPROJECT");
			return !env || std::atoi(env) != 0;
		}();
		const glm::dmat4 viewNow = glm::dmat4(camera.getViewMatrix());
		const glm::dvec3 step = camera.position - w.ssrPreviousCamera;
		if (reprojectReflections && w.ssrPreviousValid && glm::length(step) <= 16.0)
		{
			uniforms.lastFrameView = glm::mat4(w.ssrPreviousView * glm::translate(glm::dmat4(1.0), step)
				* glm::inverse(viewNow));
			uniforms.lastFrameProjection = w.ssrPreviousProjection;
		}
		else
		{
			uniforms.lastFrameView = glm::mat4(1.f);
			uniforms.lastFrameProjection = projection;
		}
		w.ssrPreviousView = viewNow;
		w.ssrPreviousProjection = projection;
		w.ssrPreviousCamera = camera.position;
		w.ssrPreviousValid = true;
	}
	uniforms.underWaterColor = glm::vec4(lighting.underWaterColor, lighting.underwaterDarkenStrength);
	uniforms.underWaterParams = glm::vec4(lighting.underwaterDarkenDistance, lighting.fogGradientUnderWater, 0.f, 0.f);
	const int rippleCount = glm::clamp(lighting.rippleCount, 0, 32);
	uniforms.animation = glm::vec4(lighting.animationTime, lighting.waterMove, lighting.waveTime, (float)rippleCount);
	for (int i = 0; i < 64; i++) { uniforms.ripples[i] = i < rippleCount * 2 ? lighting.ripples[i] : glm::vec4(0.f); }
	// OURCRAFT_GRASS_FAR=start,end overrides the far cards' fade, for test
	// runs (0,0 keeps them all; 0,0.001 draws none).
	static const glm::vec2 farFromEnvironment = []()
	{
		glm::vec2 v(-1.f);
		if (const char *env = std::getenv("OURCRAFT_GRASS_FAR")) { std::sscanf(env, "%f,%f", &v.x, &v.y); }
		return v;
	}();
	if (farFromEnvironment.x >= 0.f) { w.grassFar = farFromEnvironment; }
	// zw (roadmap M7): the far tuft's first row and the blade cards' (0: the
	// old far cards), their faces in grassSwitches.w.
	uniforms.grassFar = glm::vec4(w.grassFar, (float)w.farTuftFirst,
		w.bladeCardsFaces > 0 ? (float)w.bladeCardsFirst : 0.f);
	{
		const GrassTechniques &t = w.techniques;
		const uint32_t bits = (t.groundTint ? 1u : 0u) | (t.rootFade ? 2u : 0u) | (t.groundShade ? 4u : 0u)
			| (t.tuftJitter ? 8u : 0u) | (t.farCards ? 16u : 0u) | (t.farRecolour ? 32u : 0u)
			| (t.wideCopies ? 64u : 0u) | (t.sway ? 128u : 0u) | (t.curvedBlades ? 256u : 0u)
			| (t.bladeColour ? 512u : 0u) | (t.bladeShapes ? 1024u : 0u)
			| (t.bladeLight ? 2048u : 0u) | (t.clumpShade ? 4096u : 0u) | (t.flowers ? 8192u : 0u)
			| (t.bladeCards ? 16384u : 0u) | (t.steadyBlades ? 32768u : 0u) | (t.farPaint ? 65536u : 0u)
			| (t.turf && t.curvedBlades ? 131072u : 0u) | (t.groundFade ? 262144u : 0u);
		// yz: the bush model's middle in its own xz, which each copy is
		// shifted back by (grass.wgsl's clumpModelCentre): the card clump's
		// cards lean to one side; the low-poly clump is centred on export.
		const glm::vec2 centre = w.clumpInUse ? glm::vec2(0.f) : glm::vec2(0.075f, 0.002f);
		// w: the blade cards' faces (roadmap M7, setGrassFarCardModels).
		uniforms.grassSwitches = glm::vec4((float)bits, centre.x, centre.y, (float)w.bladeCardsFaces);
		// z: the far turf walk's most steps (grass.wgsl's turfStepsHere); w
		// the far cards' options as bits (grass.wgsl's bladeCardOption).
		const unsigned farCardBits = (t.farCardThick ? 1u : 0u) | (t.farCardMatched ? 2u : 0u);
		uniforms.flowerSetup = glm::vec4((float)w.flowerKinds, (float)w.flowerMaxQuads, (float)t.farTurfSteps,
			(float)farCardBits);
		// Roadmap M8: where a tuft's curved blades give way to the far cards.
		uniforms.grassBands = bandsOn() ? glm::vec4(bandShares(), 0.f, 0.f) : glm::vec4(0.f);
		for (int k = 0; k < grassFlowerKindsMax; k++) { uniforms.flowerKinds[k] = w.flowerKindData[k]; }
		// The far cards' live tuning (grass.wgsl's farCardTune*): -1 a
		// hand-over or fade left as it is.
		const FarCardTune &f = farCardTune();
		const int loaded = std::max(w.bladeCardsFaces / 2, 1);
		uniforms.farCardTune[0] = glm::vec4(f.brightness[0], f.saturation[0], f.brightness[1], f.saturation[1]);
		uniforms.farCardTune[1] = glm::vec4(f.brightness[2], f.saturation[2], glm::clamp(f.light, 0.f, 2.f),
			std::max(f.spread, 0.f));
		uniforms.farCardTune[2] = f.handOver
			? glm::vec4(f.cardsFrom, std::max(f.cardsTo, f.cardsFrom + 0.1f), f.bladesFrom,
				std::max(f.bladesTo, f.bladesFrom + 0.1f))
			: glm::vec4(-1.f);
		uniforms.farCardTune[3] = glm::vec4(f.bladeDensity[0], f.bladeDensity[1], f.bladeDensity[2],
			(float)glm::clamp(f.cards, 1, loaded));
		uniforms.farCardTune[4] = glm::vec4(f.width, f.height, 0.f, 0.f);
		if (f.fadeOut) { uniforms.grassFar.x = f.fadeFrom; uniforms.grassFar.y = std::max(f.fadeTo, f.fadeFrom + 0.1f); }
	}
	// The weather's fog, and the PSX look on a grid of psxLines
	// lines, as wide as the screen's aspect makes it. Indoors the grid goes
	// to three times as fine, the textures stop warping halfway in, and the
	// colour keeps a bit more (post.wgsl's psxColour).
	const float indoors = glm::clamp(lighting.indoors, 0.f, 1.f);
	const glm::vec4 weatherFog(lighting.weatherFogColour, glm::clamp(lighting.weatherFog, 0.f, 1.f));
	const float lines = std::round(psxLines * (1.f + 2.f * indoors));
	const glm::vec4 psx = lighting.psx
		? glm::vec4(1.f, std::round(lines * aspect), lines, indoors < 0.5f ? 1.f : 0.f) : glm::vec4(0.f);
	uniforms.weatherFog = weatherFog;
	uniforms.psx = psx;
	uniforms.indoors = glm::vec4(indoors, 0.f, 0.f, 0.f);
	// The held light: 12 blocks' reach in 5 bands, nearly half of each
	// dithered into the next.
	uniforms.heldLight = glm::vec4((float)glm::clamp(lighting.heldLight, 0, 15), 12.f, 5.f, 0.45f);
	w.frameHeldLight = uniforms.heldLight;
	w.grassRadius = w.grassCells ? std::max(lighting.grassRadius, 0.f) : 0.f;
	w.grassDensityNow = glm::clamp(lighting.grassDensity, 0.f, 1.f);
	w.grassClumpsNow = glm::clamp(lighting.grassClumps, 0.f, 1.f);
	// Roadmap G0/G1: the card bush, when loaded and drawn in some band.
	w.bushQuads = w.techniques.bushBands ? w.bushLoadedQuads : 0;
	// OURCRAFT_GRASS_BUSH_KEEP overrides the Grass detail setting's share,
	// for test runs.
	static const float keepFromEnvironment = []()
	{
		const char *env = std::getenv("OURCRAFT_GRASS_BUSH_KEEP");
		return env ? (float)std::atof(env) : -1.f;
	}();
	if (keepFromEnvironment >= 0.f) { setGrassBushKeepFar(keepFromEnvironment); }
	// Far grass is the sprite. The near card clump ignores this and samples
	// its own atlas (mixRooibos, blade.w 2).
	uniforms.bush = glm::vec4((float)w.bushFirst, (float)w.bushQuads, w.bushKeepFar, w.bushAtlas ? 1.f : 0.f);
	uniforms.grass = glm::vec4(w.grassRadius, glm::clamp(lighting.wind, 0.f, 1.f),
		glm::clamp(lighting.grassDensity, 0.f, 1.f), grassClumpBlades * glm::clamp(lighting.grassClumps, 0.f, 1.f));
	// Shells: over the blades' cells, so off without them. The layers past
	// the block's own top are what is drawn (up to 1024: the panel stops at
	// 64, and the roadmap's S0 timed them by the hundred). Pushed downwind,
	// as the blades bend (vs_blade's windDirection).
	{
		const ShellSettings &shells = lighting.shells;
		const int layers = w.grassRadius > 0.f ? glm::clamp(shells.count, 0, 1024) : 0;
		w.shellLayers = layers >= 2 ? (uint32_t)layers : 0;
		const float reach = glm::clamp(shells.reach, 0.f, w.grassRadius);
		const glm::vec3 colour = glm::pow(glm::clamp(shells.color, 0.f, 1.f), glm::vec3(2.2f));
		const glm::vec2 downwind = glm::normalize(glm::vec2(1.f, 0.35f));
		uniforms.shellShape = glm::vec4((float)w.shellLayers, std::max(shells.length, 0.f),
			std::max(shells.distanceAttenuation, 0.01f), reach);
		uniforms.shellStrands = glm::vec4(std::max(std::round(shells.density), 1.f), std::max(shells.thickness, 0.f),
			shells.noiseMin, shells.noiseMax);
		uniforms.shellPush = glm::vec4(downwind.x, 0.f, downwind.y, std::max(shells.curvature, 0.01f));
		uniforms.shellColour = glm::vec4(colour, shells.view ? 1.f : 0.f);
		uniforms.shellShade = glm::vec4(std::max(shells.occlusionAttenuation, 0.f), shells.occlusionBias,
			shells.displacementStrength, 0.f);
	}
	uniforms.wet = glm::vec4(glm::clamp(lighting.wetness, 0.f, 1.f), glm::clamp(lighting.rainOnGround, 0.f, 1.f),
		glm::clamp(lighting.snow, 0.f, 1.f), glm::clamp(lighting.overcast, 0.f, 1.f));
	uniforms.lightDebug = glm::vec4((float)glm::clamp(lighting.lightView, 0, 3), (float)glm::clamp(lighting.diffuseModel, 0, 1),
		lighting.roughnessOverride, lighting.metallicOverride);
	w.framePsx = psx;
	w.frameSurface = glm::vec2((float)width, (float)height);
	w.frameProjectionScale = glm::vec2(projection[0][0], projection[1][1]);

	// Milestone 13: the sun's cascades, camera-relative. GL's matrices
	// take world positions to -1..1 depth; here the camera position is
	// folded in, in double, so the floats stay small however far out the
	// player is, and the depth goes to 0..1 by z / 2 + 1/2: the very
	// numbers GL's shader compares, so its biases still fit.
	glm::dmat4 depthToZeroOne(1.0);
	depthToZeroOne[2][2] = 0.5;
	depthToZeroOne[3][2] = 0.5;
	const glm::dmat4 fromCamera = glm::translate(glm::dmat4(1.0), camera.position);
	for (int i = 0; i < shadowCascades; i++)
	{
		uniforms.shadowMatrices[i] = glm::mat4(depthToZeroOne * lighting.shadowCascades[i] * fromCamera);
	}
	// The far map's fade (w.farBeforeTexture): when it is drawn again, the
	// map it held is copied first, and the far shadows go from that to the
	// new one over farShadowFadeSeconds. OURCRAFT_FAR_SHADOW_FADE=<seconds>
	// for test runs (0: they snap, as before).
	{
		static const float farShadowFadeSeconds = []()
		{
			const char *env = std::getenv("OURCRAFT_FAR_SHADOW_FADE");
			return env ? std::max((float)std::atof(env), 0.f) : 0.5f;
		}();
		// On the animation's clock (wall seconds, or the frames' own time in
		// a fixed-step test run).
		const float now = lighting.animationTime;
		const bool redrawFar = drawShadows && (lighting.farShadowRedraw || !w.farShadowValid);
		w.farBeforeCopy = false;
		if (redrawFar)
		{
			w.farBeforeCopy = farShadowFadeSeconds > 0.f && w.farShadowValid && w.farBeforeTexture;
			w.farFading = w.farBeforeCopy;
			if (w.farBeforeCopy)
			{
				w.farBeforeMatrix = w.farDrawnMatrix;
				w.farFadeStart = now;
			}
			w.farDrawnMatrix = lighting.shadowCascades[shadowCascades - 1];
		}
		if (!drawShadows) { w.farFading = false; }
		float fade = 1.f;
		if (w.farFading)
		{
			fade = (now - w.farFadeStart) / farShadowFadeSeconds;
			if (fade >= 1.f) { fade = 1.f; w.farFading = false; }
		}
		uniforms.farShadowBefore = glm::mat4(depthToZeroOne * w.farBeforeMatrix * fromCamera);
		uniforms.farShadow = glm::vec4(fade, lighting.shadowMiddleEnd, lighting.shadowMiddleBlend, 0.f);
	}
	uniforms.fogParams = glm::vec4(lighting.fogDistance, lighting.fogGradient, lighting.underWater ? 1.f : 0.f,
		glm::clamp(lighting.rain, 0.f, 1.f));
	{
		const float end = std::max(std::min(lighting.fogReach, lighting.fogDistance), 1.f);
		uniforms.horizonFog = glm::vec4(end, end * std::clamp(lighting.horizonFogStart, 0.f, 1.f),
			std::max(lighting.weatherFogEnd, 4.f), 0.f);
	}
	{
		glm::vec3 zenith, horizon;
		skyColours(lighting, zenith, horizon);
		uniforms.skyZenith = glm::vec4(zenith, 0.f);
		uniforms.skyHorizon = glm::vec4(horizon, 0.f);
	}
	wgpuQueue().writeBuffer(w.uniformBuffer, 0, &uniforms, sizeof(uniforms));

	// Milestone 14: the sky's uniforms. The sun at sunPos and the moon
	// opposite, at GL's sizes (renderSun's 0.9 and 0.6); the moon untinted.
	if (!ensureSkyBindGroup(lighting.sunTexture, lighting.moonTexture)) { return; }
	SkyUniforms sky;
	sky.inverseViewProjection = glm::inverse(projection * camera.getViewMatrix());
	sky.weights = glm::vec4(lighting.skyWeights, 0.f);
	sky.weights.z *= lighting.nightSkyBrightness;
	sky.sunMatrix = sunMatrix(camera, lighting.sunPosition, 0.9f);
	sky.moonMatrix = sunMatrix(camera, -lighting.sunPosition, 0.6f);
	// Milestone G1: clouds hide the sun and the moon, and so their god rays.
	const float overcast = glm::clamp(lighting.overcast, 0.f, 1.f);
	const float clearSky = 1.f - overcast;
	sky.sunParams = glm::vec4(lighting.sunTwilight, clearSky, 0.f, 0.f);
	sky.moonParams = glm::vec4(0.f, clearSky, 0.f, 0.f);
	// renderSun's second drawing, for the god rays.
	sky.raySunParams = glm::vec4(std::max(lighting.sunTwilight, 0.5f), clearSky, 0.f, 0.f);
	sky.rayMoonParams = glm::vec4(0.f, 0.35f * clearSky, 0.f, 0.f);
	// skyDarken below 0 brightens the grey: lightning (G1b).
	sky.weather = glm::vec4(overcast, glm::clamp(lighting.skyDarken, -3.f, 1.f), 0.f, 0.f);
	sky.weatherFog = weatherFog;
	wgpuQueue().writeBuffer(w.skyUniformBuffer, 0, &sky, sizeof(sky));

	// Milestone 15: the post chain's settings, for the composite.
	PostUniforms post;
	const postModifiers::PostLook &effects = lighting.screenEffects;
	post.grade = glm::vec4(lighting.exposure * effects.brightness, lighting.saturation, lighting.vibrance,
		lighting.gamma);
	post.boost = glm::vec4(lighting.shadowBoost, lighting.highlightBoost, lighting.vignette, 0.f);
	post.lift = glm::vec4(lighting.lift, 0.f);
	post.gain = glm::vec4(lighting.gain, 0.f);
	post.mode = glm::ivec4(std::clamp(lighting.tonemapper, 0, 4), 0, 0, 0);
	post.tint = effects.tint;
	post.fade = effects.fade;
	post.edges = effects.edges;
	post.scene = glm::vec4(effects.blur, effects.radialBlur, effects.doubleVision.x, effects.doubleVision.y);
	// y: the PSX look's cells averaged (GrassTechniques::psxAverage).
	post.look = glm::vec4(effects.contrast, w.techniques.psxAverage ? 1.f : 0.f, 0.f, 0.f);
	post.splat = glm::vec4(effects.blood, effects.waterDrops, effects.rainDrops, lighting.animationTime);
	post.psx = lighting.psx ? glm::vec4(glm::vec3(psx), indoors) : glm::vec4(0.f);
	post.ccExposure = glm::vec4(lighting.ccExposure, 0.f);
	post.ccBrightness = glm::vec4(lighting.ccBrightness, 0.f);
	post.ccContrast = glm::vec4(lighting.ccContrast, 0.f);
	post.ccMidpoint = glm::vec4(lighting.ccMidpoint, 0.f);
	post.balance = glm::vec4(lighting.ccBalance, lighting.ccBalance == glm::vec3(1.f) ? 0.f : 1.f);
	post.colorFilter = glm::vec4(lighting.ccFilter, 0.f);
	// FXAA would smear the PSX look's square pixels and dither; so would
	// the sharpening and the grain.
	const bool fxaaOn = lighting.fxaa && !lighting.psx;
	const float sharpenNear = lighting.psx ? 0.f : glm::clamp(lighting.sharpenNear, 0.f, 2.f);
	const float sharpenFar = lighting.psx ? 0.f : glm::clamp(lighting.sharpenFar, 0.f, 2.f);
	const bool sharpen = sharpenNear > 0.f || sharpenFar > 0.f;
	post.finish = glm::vec4(sharpen ? 1.f : 0.f, glm::clamp(lighting.chromaticAberration, 0.f, 1.f),
		lighting.psx ? 0.f : glm::clamp(lighting.filmGrain, 0.f, 1.f), fxaaOn ? 1.f : 0.f);
	const float sharpenFrom = std::max(lighting.sharpenNearDistance, 0.f);
	post.sharpen = glm::vec4(sharpenNear, sharpenFar, sharpenFrom, std::max(lighting.sharpenFarDistance, sharpenFrom));
	post.planes = glm::vec4(camera.closePlane, camera.farPlane, 0.f, 0.f);
	post.gradeCurve = lighting.gradeCurve;
	post.gradeToe = glm::vec4(lighting.gradeToe, 0.f);
	post.gradeShoulder = glm::vec4(lighting.gradeShoulder, 0.f);
	post.gradeLift = glm::vec4(lighting.gradeLift, 0.f);
	post.gradeGamma = glm::vec4(lighting.gradeGamma, 0.f);
	post.gradeGain = glm::vec4(lighting.gradeGain, 0.f);
	post.shadowTint = glm::vec4(lighting.gradeShadowTint, 0.f);
	post.midtoneTint = glm::vec4(lighting.gradeMidtoneTint, 0.f);
	post.highlightTint = glm::vec4(lighting.gradeHighlightTint, 0.f);
	for (int i = 0; i < 3; i++) { post.gradePop[i] = lighting.gradePop[i]; }
	post.grainTone = lighting.grainTone;
	for (int i = 0; i < 6; i++) { post.hueCurves[i] = lighting.hueCurves[i]; }
	post.hueCurvesOn = lighting.hueCurvesOn;
	post.film = glm::vec4(lighting.gradeFilm.x, lighting.psx ? 0.f : lighting.gradeFilm.y, lighting.gradeFilm.z,
		std::max(lighting.gradeFilm.w, 0.1f));
	// The pop colors and hue curves read each pixel's color as it is
	// without the distance haze (the world's applyFog), so only where
	// that fog is: not under water, nor with one part of the light shown
	// alone (both drawn without it), nor when nothing would use it.
	post.inverseViewProjection = glm::inverse(uniforms.viewProjection);
	post.fogParams = uniforms.fogParams;
	post.horizonFog = uniforms.horizonFog;
	{
		const bool selective = lighting.gradePop[0].w > 0.f || lighting.gradePop[1].w > 0.f
			|| lighting.gradePop[2].w > 0.f || lighting.hueCurvesOn != glm::vec4(0.f);
		const bool hazeOn = lighting.gradeThroughHaze && selective && lighting.gradeCurve.w > 0.5f
			&& !lighting.underWater && uniforms.lightDebug.x == 0.f;
		post.haze = glm::vec4(hazeOn ? 1.f : 0.f, (float)camera.position.y, 0.f, 0.f);
	}
	wgpuQueue().writeBuffer(w.postUniformBuffer, 0, &post, sizeof(post));
	// The last pass (fs_fxaa): FXAA, the sharpening, or both.
	w.fxaa = fxaaOn || sharpen;

	// Milestone 16: bloom's settings and lens dirt, for the composite.
	BloomUniforms bloom;
	bloom.params = glm::vec4(lighting.bloomExposure, std::max(lighting.bloomThreshold, 1e-6f),
		lighting.bloomMultiplier, glm::clamp(lighting.lensDirtGlare, 0.f, 1.f));
	{
		// OURCRAFT_SKY_GLOW_GAIN: the sky's own glow put back (50: the
		// blur's gain over a wide even area, measured 2026-11-26 so the sky
		// matches the old one's through the middle of the screen at
		// 1920x1080; 1.33 a level summed over 8 levels would say 36).
		static const float gainFromEnvironment = []()
		{
			const char *env = std::getenv("OURCRAFT_SKY_GLOW_GAIN");
			return env ? (float)std::atof(env) : -1.f;
		}();
		bloom.sky = glm::vec4(lighting.skyGlowOnWorld ? 0.f : 1.f,
			gainFromEnvironment >= 0.f ? gainFromEnvironment : 50.f, 0.f, 0.f);
	}
	wgpuQueue().writeBuffer(w.bloomUniformBuffer, 0, &bloom, sizeof(bloom));
	w.bloom = lighting.bloom;
	w.dirtTextures[0] = lighting.lensDirtTexture;
	w.dirtTextures[1] = lighting.hitDirtTexture;
	w.dirtTextures[2] = lighting.waterDirtTexture;

	// Milestone 17: the AO's matrices and fade distance.
	HbaoUniforms hbao;
	hbao.view = camera.getViewMatrix();
	hbao.projection = projection;
	// y, z: the horizon fog's end and start (Uniforms::horizonFog), so a
	// fogged building's creases don't show through the fog.
	hbao.params = glm::vec4(lighting.aoViewDistance, uniforms.horizonFog.x, uniforms.horizonFog.y, 0.f);
	// And the weather's, out of doors (indoors it is only out of the
	// windows; the room's own creases keep theirs).
	hbao.fog = glm::vec4(lighting.underWater ? 0.f : uniforms.weatherFog.w * (1.f - indoors), uniforms.horizonFog.z, 0.f, 0.f);
	wgpuQueue().writeBuffer(w.hbaoUniformBuffer, 0, &hbao, sizeof(hbao));
	w.ssao = lighting.ssao;

	// Milestone 18: where the sun is on screen (GL's sunPositionScreenSpaceUV,
	// from the sun's direction as a point; the projection's x, y and w rows
	// are GL's), and the warp's color and time.
	RayUniforms rayUniforms;
	const glm::vec4 sunClip = projection * camera.getViewMatrix() * glm::vec4(lighting.sunPosition, 1.f);
	rayUniforms.center = glm::vec4(glm::vec2(sunClip) / sunClip.w * 0.5f + 0.5f, 0.f, 0.f);
	wgpuQueue().writeBuffer(w.rayUniformBuffer, 0, &rayUniforms, sizeof(rayUniforms));
	WarpUniforms warpUniforms;
	warpUniforms.color = glm::vec4(lighting.underWaterColor, 0.f);
	warpUniforms.params = glm::vec4(lighting.animationTime, 0.f, 0.f, 0.f);
	wgpuQueue().writeBuffer(w.warpUniformBuffer, 0, &warpUniforms, sizeof(warpUniforms));
	w.underWater = lighting.underWater;

	const auto recordStart = std::chrono::steady_clock::now();

	// Every draw of the frame as argument records, in three runs:
	//   opaque: near to far (the renderer's list backwards, as GL's loop),
	//     so near chunks fill the depth buffer first;
	//   transparent, LOD 0 only: the water depth and peel passes (GL draws
	//     those with firstLod only);
	//   transparent, every LOD: the final pass.
	// The transparent runs go far to near, the list's own order, and each
	// chunk's faces were sorted far to near when baked, so blending sees
	// them back to front.
	//
	// Roadmap P2: a chunk's opaque draw leaves out its tufts (the last faces
	// of its range, setChunkFaces) when every one of them would collapse to
	// a point in faceVertex anyway: past u.grassFar.y from the camera, in
	// every pass, or everywhere with the far cards switched off. faceVertex
	// measures from a block's corner, so the chunk's nearest block corner
	// must be past that end, by a block for the shader's float sums.
	const bool trimTufts = w.techniques.trimFarTufts;
	const double tuftEnd = uniforms.grassFar.y;
	auto opaqueFaces = [&](const Chunk *chunk, const ChunkRange &range) -> uint32_t
	{
		if (!trimTufts || range.tuftFaces == 0) { return range.faceCount; }
		if (!w.techniques.farCards) { return range.faceCount - range.tuftFaces; }
		if (tuftEnd <= 0.0) { return range.faceCount; }
		const double minX = chunk->data.x * CHUNK_SIZE, minZ = chunk->data.z * CHUNK_SIZE;
		const double dx = std::max({minX - camera.position.x, camera.position.x - (minX + CHUNK_SIZE - 1), 0.0});
		const double dz = std::max({minZ - camera.position.z, camera.position.z - (minZ + CHUNK_SIZE - 1), 0.0});
		const double reach = tuftEnd + 1.0;
		if (dx * dx + dz * dz <= reach * reach) { return range.faceCount; }
		return range.faceCount - range.tuftFaces;
	};

	w.drawArgs.clear();
	uint64_t facesDrawn = 0, halfDetailFaces = 0, tuftFacesTrimmed = 0;
	for (auto c = visibleChunks.rbegin(); c != visibleChunks.rend(); ++c)
	{
		auto it = w.chunks.find(*c);
		if (it == w.chunks.end()) { continue; }
		const uint32_t faces = opaqueFaces(*c, it->second);
		if (faces == 0) { continue; }
		w.drawArgs.push_back(DrawArgs{ 4, faces, 0, it->second.firstFace });
		facesDrawn += faces;
		tuftFacesTrimmed += it->second.faceCount - faces;
		if ((*c)->currentLod != 0) { halfDetailFaces += faces; }
	}
	const uint32_t opaqueCount = (uint32_t)w.drawArgs.size();

	for (Chunk *c : visibleChunks)
	{
		auto it = w.transparentChunks.find(c);
		if (it == w.transparentChunks.end() || c->currentLod != 0) { continue; }
		w.drawArgs.push_back(DrawArgs{ 4, it->second.faceCount, 0, it->second.firstFace });
	}
	const uint32_t peelFirst = opaqueCount;
	const uint32_t peelCount = (uint32_t)w.drawArgs.size() - peelFirst;

	uint64_t transparentFacesDrawn = 0;
	for (Chunk *c : visibleChunks)
	{
		auto it = w.transparentChunks.find(c);
		if (it == w.transparentChunks.end()) { continue; }
		w.drawArgs.push_back(DrawArgs{ 4, it->second.faceCount, 0, it->second.firstFace });
		transparentFacesDrawn += it->second.faceCount;
	}
	const uint32_t finalFirst = peelFirst + peelCount;
	const uint32_t finalCount = (uint32_t)w.drawArgs.size() - finalFirst;

	// Then each shadow cascade's run: every loaded chunk's opaque faces
	// (not just the camera's visible ones: what is behind the camera can
	// shade what is in front), culled against that cascade's box, as GL's
	// renderShadow loops over loadedChunks.
	// The far cascade only takes the casters within the far shadows' reach
	// (lighting.wgsl's farShadowFade: out by halfway into the horizon fog)
	// and a margin for a low sun's long shadows into it: past that its
	// shadows aren't shown, and most of its faces were there.
	uint32_t shadowFirst[shadowCascades] = {};
	uint32_t shadowCount[shadowCascades] = {};
	// O15: each cascade's records for the faces drawn with no fragment stage
	// (each range's solidFaces), before its other records.
	// OURCRAFT_SHADOW_SOLID=0 draws every face with the alpha test, as before.
	uint32_t shadowSolidFirst[shadowCascades] = {};
	uint32_t shadowSolidCount[shadowCascades] = {};
	static const bool solidShadows = []()
	{
		const char *env = std::getenv("OURCRAFT_SHADOW_SOLID");
		return !env || std::atoi(env) != 0;
	}();
	std::vector<DrawArgs> alphaTested;
	const double farShadowReach = 0.5 * (uniforms.horizonFog.x + uniforms.horizonFog.y) + 48.0;
	// The far cascade's map is kept from an earlier frame unless Renderer
	// asks for it again (or it holds nothing yet).
	const bool drawFarShadow = drawShadows && (lighting.farShadowRedraw || !w.farShadowValid);
	if (drawShadows) { w.farShadowFrames++; }
	w.timerNow.farRedraw = drawFarShadow;
	frameTrace::farRedraw(drawFarShadow);
	w.farRedrawThisFrame = drawFarShadow;
	// O15: casters culled by the box that ends just past the receivers on the
	// side away from the sun (Lighting::shadowCasterBoxes) and by each
	// column's own height range (ChunkRange::minY, maxY), not the whole
	// column. OURCRAFT_SHADOW_CASTERS=0 for the map's full box and whole
	// columns, as before.
	static const bool tightCasters = []()
	{
		const char *env = std::getenv("OURCRAFT_SHADOW_CASTERS");
		return !env || std::atoi(env) != 0;
	}();
	for (int i = 0; i < shadowCascades && drawShadows; i++)
	{
		if (i == shadowCascades - 1 && !drawFarShadow) { continue; }
		const FrustumVolume box(tightCasters ? lighting.shadowCasterBoxes[i] : lighting.shadowCascades[i]);
		const bool solidHere = solidShadows && w.shadowSolidPipelines[i];
		shadowSolidFirst[i] = (uint32_t)w.drawArgs.size();
		alphaTested.clear();
		uint64_t faces = 0, solidFaces = 0;
		uint32_t chunksDrawn = 0;
		for (const auto &[chunk, range] : w.chunks)
		{
			if (const_cast<Chunk *>(chunk)->isDontDrawYet()) { continue; }
			if (i == shadowCascades - 1)
			{
				const double minX = chunk->data.x * CHUNK_SIZE - 0.5, minZ = chunk->data.z * CHUNK_SIZE - 0.5;
				const double dx = std::max({minX - camera.position.x, camera.position.x - (minX + CHUNK_SIZE), 0.0});
				const double dz = std::max({minZ - camera.position.z, camera.position.z - (minZ + CHUNK_SIZE), 0.0});
				if (dx * dx + dz * dz > farShadowReach * farShadowReach) { continue; }
			}
			AABBVolume bounds;
			bounds.minVertex = { chunk->data.x * CHUNK_SIZE, tightCasters ? range.minY : 0.f, chunk->data.z * CHUNK_SIZE };
			bounds.maxVertex = { (chunk->data.x + 1) * CHUNK_SIZE, tightCasters ? range.maxY : (float)(CHUNK_HEIGHT + 1),
				(chunk->data.z + 1) * CHUNK_SIZE };
			if (!CheckFrustumVsAABB(box, bounds)) { continue; }
			const uint32_t drawn = w.techniques.grassShadows ? opaqueFaces(chunk, range)
				: range.faceCount - range.tuftFaces;
			if (drawn == 0) { continue; }
			const uint32_t solid = solidHere ? std::min(range.solidFaces, drawn) : 0;
			if (solid) { w.drawArgs.push_back(DrawArgs{ 4, solid, 0, range.firstFace }); }
			if (drawn > solid) { alphaTested.push_back(DrawArgs{ 4, drawn - solid, 0, range.firstFace + solid }); }
			faces += drawn;
			solidFaces += solid;
			chunksDrawn++;
		}
		shadowSolidCount[i] = (uint32_t)w.drawArgs.size() - shadowSolidFirst[i];
		shadowFirst[i] = (uint32_t)w.drawArgs.size();
		w.drawArgs.insert(w.drawArgs.end(), alphaTested.begin(), alphaTested.end());
		shadowCount[i] = (uint32_t)w.drawArgs.size() - shadowFirst[i];
		w.lastShadowFaces[i] = faces;
		w.lastShadowChunks[i] = chunksDrawn;
		w.lastShadowSolidFaces[i] = solidFaces;
	}
	if (!drawShadows) { w.farShadowValid = false; }
	if (!drawShadows)
	{
		for (int i = 0; i < shadowCascades; i++) { w.lastShadowFaces[i] = 0; w.lastShadowChunks[i] = 0; w.lastShadowSolidFaces[i] = 0; }
	}

	// The turf's run: each visible chunk's grass tops, all seven layers
	// near and every other one (firstVertex turfFarFirstVertex, each walking
	// two layers down in turfStrand) once the whole chunk is past turfFarFrom.
	// None for a chunk wholly inside where the blades still stand.
	const uint32_t turfFirst = (uint32_t)w.drawArgs.size();
	uint64_t turfFaces = 0;
	std::vector<DrawArgs> &turfFills = w.turfFillArgs;
	turfFills.clear();
	if (turfOn())
	{
		const double start = turfStart() - 2.0;
		for (Chunk *c : visibleChunks)
		{
			auto it = w.turfChunks.find(c);
			if (it == w.turfChunks.end() || it->second.faceCount == 0) { continue; }
			const double minX = c->data.x * CHUNK_SIZE, minZ = c->data.z * CHUNK_SIZE;
			const double nx = std::max({minX - camera.position.x, camera.position.x - (minX + CHUNK_SIZE), 0.0});
			const double nz = std::max({minZ - camera.position.z, camera.position.z - (minZ + CHUNK_SIZE), 0.0});
			const double fx = std::max(std::abs(minX - camera.position.x), std::abs(minX + CHUNK_SIZE - camera.position.x));
			const double fz = std::max(std::abs(minZ - camera.position.z), std::abs(minZ + CHUNK_SIZE - camera.position.z));
			if (fx * fx + fz * fz < start * start) { continue; }
			const double near2 = nx * nx + nz * nz;
			const bool far = near2 > turfFarFrom * turfFarFrom;
			uint32_t tier = far ? 1u : 0u;
			if (w.techniques.turfThin && near2 > turfOneFrom * turfOneFrom) { tier = 3u; }
			else if (w.techniques.turfThin && near2 > turfTwoFrom * turfTwoFrom) { tier = 2u; }
			const uint32_t layers[4] = { 7u, 4u, 2u, 1u };
			w.drawArgs.push_back(DrawArgs{ 6u * layers[tier], it->second.faceCount, tier * turfFarFirstVertex,
				it->second.firstFace });
			// Two layers or one: a bottom layer that only fills, drawn
			// after all the turf (fs_turfFill).
			if (tier >= 2u && w.turfFillPipeline)
			{
				turfFills.push_back(DrawArgs{ 6u, it->second.faceCount, 4u * turfFarFirstVertex, it->second.firstFace });
			}
			turfFaces += it->second.faceCount;
		}
	}
	const uint32_t turfCount = (uint32_t)w.drawArgs.size() - turfFirst;
	const uint32_t turfFillFirst = (uint32_t)w.drawArgs.size();
	w.drawArgs.insert(w.drawArgs.end(), turfFills.begin(), turfFills.end());
	const uint32_t turfFillCount = (uint32_t)turfFills.size();
	w.lastTurfFaces = turfFaces;

	const uint32_t drawCalls = opaqueCount * (depthPrepass ? 2 : 1) + (waterPeel ? 2 * peelCount : 0) + finalCount
		+ shadowCount[0] + shadowCount[1] + shadowCount[2];

	DrawMode mode = w.drawMode;
	if (mode != DrawMode::Direct && !w.drawArgs.empty())
	{
		if (ensureIndirectBuffer(w.drawArgs.size()))
		{
			// A queue write lands before the commands of any later submit,
			// this frame's included, and after every earlier one, so one
			// buffer serves every frame.
			wgpuQueue().writeBuffer(w.indirectBuffer, 0, w.drawArgs.data(), w.drawArgs.size() * sizeof(DrawArgs));
		}
		else { mode = DrawMode::Direct; }
	}

	// The opaque pass, into the G-buffer (milestone 11), clearing it and the
	// depth: GL's depth prepass and solid pass in one render pass, so the
	// depth stays on chip between them. The prepass writes depth only (every
	// color target masked, glColorMask 0); the solid pass then shades each
	// pixel once, where its depth is Equal to the nearest.
	{
		CommandEncoder encoder = wgpuFrameEncoder();
		if (!encoder) { return; }

		// The sun's shadow maps first (milestone 13): a pass per cascade
		// with no color attachment, only the map as depth, cleared to the
		// far plane. The stand-in bind group: the lit group binds the maps.
		const char *const shadowPassLabels[shadowCascades] =
			{ "world sun shadow pass 0", "world sun shadow pass 1", "world sun shadow pass 2" };
		for (int i = 0; i < shadowCascades && drawShadows; i++)
		{
			if (i == shadowCascades - 1)
			{
				if (!drawFarShadow) { continue; }
				if (w.farBeforeCopy)
				{
					TexelCopyTextureInfo from = Default;
					from.texture = w.shadowTextures[i];
					from.mipLevel = 0;
					from.origin = { 0, 0, 0 };
					from.aspect = TextureAspect::All;
					TexelCopyTextureInfo to = from;
					to.texture = w.farBeforeTexture;
					const Extent3D size = { shadowMapSizes[i], shadowMapSizes[i], 1 };
					encoder.copyTextureToTexture(from, to, size);
				}
				w.farShadowValid = true;
				w.farShadowDraws++;
			}
			RenderPassDepthStencilAttachment shadowDepth = Default;
			shadowDepth.view = w.shadowViews[i];
			shadowDepth.depthLoadOp = LoadOp::Clear;
			shadowDepth.depthStoreOp = StoreOp::Store;
			shadowDepth.depthClearValue = depthClear;
			shadowDepth.depthReadOnly = false;
			shadowDepth.stencilLoadOp = LoadOp::Undefined;
			shadowDepth.stencilStoreOp = StoreOp::Undefined;
			shadowDepth.stencilClearValue = 0;
			shadowDepth.stencilReadOnly = false;

			RenderPassDescriptor shadowPassDesc = Default;
			shadowPassDesc.label = StringView(shadowPassLabels[i]);
			shadowPassDesc.colorAttachmentCount = 0;
			shadowPassDesc.colorAttachments = nullptr;
			shadowPassDesc.depthStencilAttachment = &shadowDepth;
			shadowPassDesc.occlusionQuerySet = nullptr;
			shadowPassDesc.timestampWrites = timePass(shadowPassLabels[i]);
			RenderPassEncoder shadowPass = encoder.beginRenderPass(shadowPassDesc);
			if (w.arena && shadowSolidCount[i])
			{
				shadowPass.setPipeline(w.shadowSolidPipelines[i]);
				shadowPass.setBindGroup(0, w.shadowPassBindGroup, 0, nullptr);
				shadowPass.setVertexBuffer(0, w.arena, 0, w.arenaFaces * faceBytes);
				drawRecords(shadowPass, mode, shadowSolidFirst[i], shadowSolidCount[i]);
			}
			if (w.arena && shadowCount[i])
			{
				shadowPass.setPipeline(w.shadowPipelines[i]);
				shadowPass.setBindGroup(0, w.shadowPassBindGroup, 0, nullptr);
				shadowPass.setVertexBuffer(0, w.arena, 0, w.arenaFaces * faceBytes);
				drawRecords(shadowPass, mode, shadowFirst[i], shadowCount[i]);
			}
			// The grass blades into the nearest cascade: the cells in view,
			// as the opaque pass draws them.
			if (i == 0 && w.techniques.grassShadows && w.bladeShadowPipeline && w.grassBindGroup && w.grassCells
				&& w.grassRadius > 0.f)
			{
				bool bladesBound = false, bushBound = false;
				for (int g = 0; g < grassGroups; g++)
				{
					const GrassGroup &group = w.grassGroupsNow[g];
					if (!group.cells) { continue; }
					if (groupDrawsBush(g) && w.bushShadowPipeline)
					{
						if (!bushBound)
						{
							shadowPass.setPipeline(w.bushShadowPipeline);
							shadowPass.setBindGroup(0, w.shadowPassBindGroup, 0, nullptr);
							shadowPass.setBindGroup(1, w.peelBindGroup, 0, nullptr);
							shadowPass.setBindGroup(2, w.grassBindGroup, 0, nullptr);
							bushBound = true;
							bladesBound = false;
						}
						BushInstances ranges[2];
						const int rangeCount = bushInstances(g, ranges);
						const uint32_t cards = bushCardsForBand(g / 2);
						for (uint32_t q = 0; q < cards; q++)
						{
							for (int r = 0; r < rangeCount; r++)
							{
								shadowPass.draw(4, ranges[r].count, q * 4, ranges[r].first);
							}
						}
					}
					if (groupDrawsBlades(g))
					{
						if (!bladesBound)
						{
							shadowPass.setPipeline(w.bladeShadowPipeline);
							shadowPass.setBindGroup(0, w.shadowPassBindGroup, 0, nullptr);
							shadowPass.setBindGroup(1, w.peelBindGroup, 0, nullptr);
							shadowPass.setBindGroup(2, w.grassBindGroup, 0, nullptr);
							bladesBound = true;
							bushBound = false;
						}
						shadowPass.draw(bladeShape(g).vertices(), group.cells, 0, group.firstCell);
					}
					// Roadmap M6: the flowers' shadows, near.
					if (groupDrawsFlowers(g) && w.flowerShadowPipeline)
					{
						shadowPass.setPipeline(w.flowerShadowPipeline);
						shadowPass.setBindGroup(0, w.shadowPassBindGroup, 0, nullptr);
						shadowPass.setBindGroup(1, w.peelBindGroup, 0, nullptr);
						shadowPass.setBindGroup(2, w.grassBindGroup, 0, nullptr);
						bladesBound = false;
						bushBound = false;
						shadowPass.draw(flowerVertices(g), group.cells, 0, group.firstCell);
					}
				}
			}
			shadowPass.end();
			shadowPass.release();
			static const char *const shadowDumpNames[shadowCascades] =
				{ "shadow-cascade-0", "shadow-cascade-1", "shadow-cascade-2" };
			dumpTexture(encoder, w.shadowTextures[i], DumpKind::Shadow, shadowDumpNames[i],
				"Sun shadow map: one cascade's depth, seen from the sun");
		}

		// The sky (milestone 14): baked when first needed, then drawn into
		// the sky copy and the HDR color at once, before the world. The
		// opaque pass then clears every target but the color.
		bakeSkies(encoder, lighting);
		{
			RenderPassColorAttachment colors[2];
			TextureView targets[2] = { w.skyView, w.gBufferViews[GColor] };
			for (int i = 0; i < 2; i++)
			{
				colors[i] = Default;
				colors[i].view = targets[i];
				colors[i].depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
				colors[i].resolveTarget = nullptr;
				colors[i].loadOp = LoadOp::Clear;
				colors[i].storeOp = StoreOp::Store;
				colors[i].clearValue = Color{ 0.0, 0.0, 0.0, 1.0 };
			}
			RenderPassDescriptor skyPassDesc = Default;
			skyPassDesc.label = StringView("world sky pass");
			skyPassDesc.colorAttachmentCount = 2;
			skyPassDesc.colorAttachments = colors;
			skyPassDesc.depthStencilAttachment = nullptr;
			skyPassDesc.occlusionQuerySet = nullptr;
			skyPassDesc.timestampWrites = timePass("world sky pass");
			RenderPassEncoder skyPass = encoder.beginRenderPass(skyPassDesc);
			skyPass.setPipeline(w.skyPipeline);
			skyPass.setBindGroup(0, w.skyBindGroup, 0, nullptr);
			skyPass.draw(3, 1, 0, 0);
			skyPass.end();
			skyPass.release();
			dumpTexture(encoder, w.skyTexture, DumpKind::Scene, "sky", "Sky pass: the sky into its own copy and the HDR color");
		}
		w.sunPending = true;

		// Debug groups split the pass's draws in a GPU capture: each group's
		// guard pops before pass.end() (an open group there is a validation
		// error), hence the braces.
		RenderPassEncoder pass = beginGBufferPass(encoder, true, "world opaque pass", true);
		// Grass blades, on the ground the chunks draw. An instance is a
		// cell; its blades are one strip, each blade's first and last vertex
		// doubled to join it to the next (vs_blade).
		const bool blades = w.bladePipeline && w.grassBindGroup && w.grassCells && w.grassRadius > 0.f;
		// Roadmap G0: the grass in a pass of its own, after this one.
		const bool grassApart = w.grassOwnPass;
		// Up close the grass is the low-poly bush (one strip per card), tufts
		// and the short clumps both. No bush loaded: the generated blades stay.
		// `extra` is the count pass's group 3.
		auto drawBlades = [&](RenderPassEncoder target, RenderPipeline bladePipe, RenderPipeline bushPipe,
			RenderPipeline flowerPipe, BindGroup extra = nullptr)
		{
			bool bladesBound = false, bushBound = false, flowersBound = false;
			for (int g = 0; g < grassGroups; g++)
			{
				const GrassGroup &group = w.grassGroupsNow[g];
				if (!group.cells) { continue; }
				if (groupDrawsBush(g) && bushPipe)
				{
					if (!bushBound)
					{
						target.setPipeline(bushPipe);
						target.setBindGroup(0, w.bindGroup, 0, nullptr);
						target.setBindGroup(1, w.peelBindGroup, 0, nullptr);
						target.setBindGroup(2, w.grassBindGroup, 0, nullptr);
						if (extra) { target.setBindGroup(3, extra, 0, nullptr); }
						bushBound = true;
						bladesBound = false;
						flowersBound = false;
					}
					BushInstances ranges[2];
					const int rangeCount = bushInstances(g, ranges);
					const uint32_t cards = bushCardsForBand(g / 2);
					for (uint32_t q = 0; q < cards; q++)
					{
						for (int r = 0; r < rangeCount; r++)
						{
							target.draw(4, ranges[r].count, q * 4, ranges[r].first);
						}
					}
				}
				if (groupDrawsBlades(g) && bladePipe)
				{
					if (!bladesBound)
					{
						target.setPipeline(bladePipe);
						target.setBindGroup(0, w.bindGroup, 0, nullptr);
						target.setBindGroup(1, w.peelBindGroup, 0, nullptr);
						target.setBindGroup(2, w.grassBindGroup, 0, nullptr);
						if (extra) { target.setBindGroup(3, extra, 0, nullptr); }
						bladesBound = true;
						bushBound = false;
						flowersBound = false;
					}
					target.draw(bladeShape(g).vertices(), group.cells, 0, group.firstCell);
				}
				// Roadmap M6: the flowers among them.
				if (groupDrawsFlowers(g) && flowerPipe)
				{
					if (!flowersBound)
					{
						target.setPipeline(flowerPipe);
						target.setBindGroup(0, w.bindGroup, 0, nullptr);
						target.setBindGroup(1, w.peelBindGroup, 0, nullptr);
						target.setBindGroup(2, w.grassBindGroup, 0, nullptr);
						if (extra) { target.setBindGroup(3, extra, 0, nullptr); }
						flowersBound = true;
						bladesBound = false;
						bushBound = false;
					}
					target.draw(flowerVertices(g), group.cells, 0, group.firstCell);
				}
			}
		};
		// Shells: an instance is a cell again, and its layers one strip, a
		// layer's first and last vertex doubled (vs_shell). Every cell in
		// view; the vertex stage drops those past the shells' reach.
		const bool shells = blades && w.shellLayers && w.shellPipeline;
		auto drawShells = [&](RenderPassEncoder target, RenderPipeline pipeline, BindGroup extra = nullptr)
		{
			target.setPipeline(pipeline);
			target.setBindGroup(0, w.bindGroup, 0, nullptr);
			target.setBindGroup(1, w.peelBindGroup, 0, nullptr);
			target.setBindGroup(2, w.grassBindGroup, 0, nullptr);
			if (extra) { target.setBindGroup(3, extra, 0, nullptr); }
			target.draw(6 * (w.shellLayers - 1), w.grassCells, 0, 0);
		};
		// The grass's draws, the depth first with the prepass (lit where it
		// is Equal after), or lit as they go without it.
		auto drawGrass = [&](RenderPassEncoder target, bool prepassFirst)
		{
			if (prepassFirst)
			{
				DebugGroup group(target, "grass blades: depth prepass");
				drawBlades(target, w.bladePrepassPipeline, w.bushPrepassPipeline, w.flowerPrepassPipeline);
				if (shells)
				{
					DebugGroup group(target, "shells: depth prepass");
					drawShells(target, w.shellPrepassPipeline);
				}
			}
		};
		auto shadeGrass = [&](RenderPassEncoder target, bool afterPrepass)
		{
			if (blades)
			{
				DebugGroup group(target, afterPrepass ? "grass blades (depth Equal)" : "grass blades (depth Less)");
				drawBlades(target, afterPrepass ? w.bladeEqualPipeline : w.bladePipeline,
					afterPrepass ? w.bushEqualPipeline : w.bushPipeline,
					afterPrepass ? w.flowerEqualPipeline : w.flowerPipeline);
			}
			if (shells)
			{
				DebugGroup group(target, afterPrepass ? "shells (depth Equal)" : "shells (depth Less)");
				drawShells(target, afterPrepass ? w.shellEqualPipeline : w.shellPipeline);
			}
		};
		// With the prepass the blades' depth goes down with the chunks',
		// before anything is lit.
		const bool bladesInPrepass = blades && depthPrepass && w.arena && opaqueCount && !grassApart;
		if (w.arena && opaqueCount)
		{
			if (depthPrepass)
			{
				DebugGroup group(pass, "chunks: depth prepass");
				bindFaces(pass, w.prepassPipeline, false);
				drawRecords(pass, mode, 0, opaqueCount);
			}
			drawGrass(pass, bladesInPrepass);
			DebugGroup group(pass, depthPrepass ? "chunks: solid (depth Equal)" : "chunks: solid (depth Less)");
			bindFaces(pass, depthPrepass ? w.pipeline : w.solidLessPipeline, true);
			drawRecords(pass, mode, 0, opaqueCount);
		}
		if (!grassApart) { shadeGrass(pass, bladesInPrepass); }
		// The turf, after everything it can stand in front of: its depth,
		// then lit where that is Equal; or lit as it goes without the
		// prepass.
		if (w.arena && turfCount)
		{
			if (depthPrepass)
			{
				DebugGroup group(pass, "turf: depth prepass");
				bindFaces(pass, w.turfPrepassPipeline, false);
				drawRecords(pass, mode, turfFirst, turfCount);
			}
			DebugGroup group(pass, depthPrepass ? "turf (depth Equal)" : "turf (depth Less)");
			bindFaces(pass, depthPrepass ? w.turfEqualPipeline : w.turfPipeline, true);
			drawRecords(pass, mode, turfFirst, turfCount);
			if (turfFillCount)
			{
				DebugGroup fillGroup(pass, "turf: fill under the Far turf light");
				bindFaces(pass, w.turfFillPipeline, true);
				drawRecords(pass, mode, turfFillFirst, turfFillCount);
			}
		}

		// Dropped block items: opaque, so before the transparent passes (GL
		// draws entities between its solid pass and the depth copy).
		if (prepareCubes(blockCubes))
		{
			DebugGroup group(pass, "dropped block items");
			pass.setPipeline(w.cubePipeline);
			pass.setBindGroup(0, w.bindGroup, 0, nullptr);
			pass.setBindGroup(1, w.cubeBindGroup, 0, nullptr);
			pass.draw(36, (uint32_t)blockCubes.size(), 0, 0);
		}
		pass.end();
		pass.release();

		// Roadmap G0: the grass alone, loading every target the opaque pass
		// stored: its depth first, then lit where it is Equal, as above. The
		// ground under it was lit in the opaque pass whether the grass hides
		// it or not, so this pass is the grass's own draws, and the frame
		// is a little dearer than with the grass in the opaque pass.
		if (grassApart)
		{
			RenderPassEncoder grassPass = beginGBufferPass(encoder, false, "world grass pass");
			const bool prepassHere = blades && depthPrepass;
			drawGrass(grassPass, prepassHere);
			shadeGrass(grassPass, prepassHere);
			grassPass.end();
			grassPass.release();
		}

		// Roadmap G0: what the grass draws, counted. The CPU's share from
		// the draws themselves (as bushVertex, bladeVertex and vs_shell make
		// them: a tuft keeps one copy of clumpTiles, a bare top's copies go
		// with the short grass's clumps; a blade's strip has its first and
		// last vertex doubled, as has a shell layer's).
		{
			GrassCounts counts;
			for (int g = 0; g < grassGroups && blades; g++)
			{
				const GrassGroup &group = w.grassGroupsNow[g];
				if (!group.cells) { continue; }
				const bool tuft = (g % 2) == 1;
				(tuft ? counts.tuftCells : counts.bareCells) += group.cells;
				if (groupDrawsBush(g))
				{
					BushInstances ranges[2];
					const int rangeCount = bushInstances(g, ranges);
					uint64_t copies = 0;
					for (int r = 0; r < rangeCount; r++) { copies += ranges[r].count; }
					if (!tuft && lighting.grassClumps <= 0.f) { copies = 0; }
					const uint32_t cards = bushCardsForBand(g / 2);
					counts.instances += copies;
					counts.triangles += copies * cards * 2;
					counts.draws += cards * rangeCount;
				}
				if (groupDrawsBlades(g))
				{
					counts.instances += group.cells;
					const BladeShape shape = bladeShape(g);
					counts.triangles += (uint64_t)group.cells * shape.blades * (2 * shape.segments - 1);
					counts.draws += 1;
				}
				// Roadmap M6: the flowers' strips as drawn (every slot's
				// padded quads; most slots are empty and collapse).
				if (groupDrawsFlowers(g))
				{
					counts.instances += group.cells;
					counts.triangles += (uint64_t)group.cells * flowerVertices(g) / 3;
					counts.draws += 1;
				}
			}
			if (shells)
			{
				counts.instances += w.grassCells;
				counts.triangles += (uint64_t)w.grassCells * (w.shellLayers - 1) * 2;
				counts.draws += 1;
			}
			w.grassCountsNow = counts;
		}

		// The fragments, by drawing the grass again (fs_*Count) with no depth
		// test: each fragment the cut leaves adds one, and one more if it is
		// on top of the scene's depth. Only while no count is being read.
		if (w.fragmentCountWanted && blades && w.countState == World::Readback::Idle && w.countBindGroupLayout
			&& w.bushCountPipeline && w.bladeCountPipeline && w.shellCountPipeline)
		{
			if (!w.countBindGroup || w.countBoundDepth != w.depthSampleView)
			{
				if (w.countBindGroup) { w.countBindGroup.release(); w.countBindGroup = nullptr; }
				BindGroupEntry entries[2] = {};
				for (uint32_t i = 0; i < 2; i++) { entries[i] = Default; entries[i].binding = i; }
				entries[0].textureView = w.depthSampleView;
				entries[1].buffer = w.countBuffer;
				entries[1].offset = 0;
				entries[1].size = 8;
				BindGroupDescriptor desc = Default;
				desc.label = StringView("world grass count bind group");
				desc.layout = w.countBindGroupLayout;
				desc.entryCount = 2;
				desc.entries = entries;
				w.countBindGroup = wgpuDevice().createBindGroup(desc);
				w.countBoundDepth = w.depthSampleView;
			}
			if (w.countBindGroup)
			{
				encoder.clearBuffer(w.countBuffer, 0, 8);
				RenderPassColorAttachment color = Default;
				color.view = w.gBufferViews[GColor];
				color.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
				color.resolveTarget = nullptr;
				color.loadOp = LoadOp::Load;
				color.storeOp = StoreOp::Store;
				RenderPassDescriptor passDesc = Default;
				passDesc.label = StringView("world grass count pass");
				passDesc.colorAttachmentCount = 1;
				passDesc.colorAttachments = &color;
				passDesc.depthStencilAttachment = nullptr;
				passDesc.occlusionQuerySet = nullptr;
				passDesc.timestampWrites = timePass("world grass count pass");
				RenderPassEncoder countPass = encoder.beginRenderPass(passDesc);
				drawBlades(countPass, w.bladeCountPipeline, w.bushCountPipeline, w.flowerCountPipeline, w.countBindGroup);
				if (shells) { drawShells(countPass, w.shellCountPipeline, w.countBindGroup); }
				countPass.end();
				countPass.release();
				encoder.copyBufferToBuffer(w.countBuffer, 0, w.countReadBuffer, 0, 8);
				w.countState = World::Readback::Copied;
			}
		}
		if (!blades) { w.countShaded = 0; w.countOnTop = 0; }

		dumpTexture(encoder, w.gBufferTextures[GColor], DumpKind::Scene, "opaque-color",
			"Opaque pass: chunks and dropped items, lit, into the G-buffer's HDR color");
		dumpTexture(encoder, w.gBufferTextures[GPosition], DumpKind::Position, "opaque-position",
			"Opaque pass: the G-buffer's view-space positions");
		dumpTexture(encoder, w.gBufferTextures[GNormal], DumpKind::Normal, "opaque-normal",
			"Opaque pass: the G-buffer's world normals");
		dumpTexture(encoder, w.depthTexture, DumpKind::Depth, "opaque-depth", "Opaque pass: the depth buffer");
	}

	// The transparent passes wait for renderTransparent, after the entities
	// (GL's order: solid pass, entities, depth copy, transparency), and
	// the composite after them.
	w.frameRendered = true;
	w.pendingTransparent = w.arena && finalCount;
	w.pending.mode = mode;
	w.pending.waterPeel = waterPeel;
	w.pending.peelFirst = peelFirst;
	w.pending.peelCount = peelCount;
	w.pending.finalFirst = finalFirst;
	w.pending.finalCount = finalCount;
	w.pending.width = width;
	w.pending.height = height;

	const auto recordEnd = std::chrono::steady_clock::now();
	w.renderedFrames++;
	if (w.renderedFrames > timingWarmupFrames)
	{
		w.timedFrames++;
		w.recordMsTotal += std::chrono::duration<double, std::milli>(recordEnd - recordStart).count();
		const double frameMs = std::chrono::duration<double, std::milli>(recordStart - w.lastFrameStart).count();
		w.frameMsTotal += frameMs;
		w.frameMs.push_back((float)frameMs);
		w.frameFarRedraw.push_back(w.farRedrawThisFrame ? 1 : 0);
	}
	w.lastFrameStart = recordStart;

	w.lastDrawCalls = drawCalls;
	w.lastFacesDrawn = facesDrawn;
	w.lastHalfDetailFaces = halfDetailFaces;
	w.lastTuftFacesTrimmed = tuftFacesTrimmed;
	w.lastTransparentFacesDrawn = transparentFacesDrawn;
	w.lastVisibleChunks = visibleChunks.size();
	frameTrace::count(frameTrace::chunksVisible, visibleChunks.size());
	frameTrace::count(frameTrace::facesDrawn, facesDrawn);
	frameTrace::count(frameTrace::halfDetailFaces, halfDetailFaces);
	frameTrace::count(frameTrace::transparentDrawn, transparentFacesDrawn);
	frameTrace::count(frameTrace::turfDrawn, w.lastTurfFaces);
	frameTrace::count(frameTrace::drawCalls, drawCalls);

	if (!w.firstRenderReported && drawCalls > 0)
	{
		w.firstRenderReported = true;
		std::cout << "WebGPU world first render: " << drawCalls << " chunks of " << visibleChunks.size()
			<< " visible, " << facesDrawn << " faces (" << w.chunks.size() << " chunks, "
			<< w.facesInUse << " faces in the arena)\n";
	}
}

unsigned int newMeshId()
{
	static unsigned int next = 0;
	return ++next;
}

void setMesh(unsigned int id, const void *vertices, size_t vertexBytes,
	const void *indices, size_t indexCount, unsigned int indexBytes)
{
	if (!wgpuDevice() || !id || !vertices || !vertexBytes) { return; }
	removeMesh(id);

	auto upload = [](const void *data, uint64_t bytes, BufferUsage usage, const char *label)
	{
		BufferDescriptor desc = Default;
		desc.label = StringView(label);
		desc.usage = usage | BufferUsage::CopyDst;
		desc.size = (bytes + 3) & ~uint64_t(3); // writeBuffer sizes are multiples of 4
		desc.mappedAtCreation = false;
		Buffer buffer = wgpuDevice().createBuffer(desc);
		if (buffer)
		{
			std::vector<uint8_t> padded((size_t)desc.size, 0);
			std::memcpy(padded.data(), data, (size_t)bytes);
			wgpuQueue().writeBuffer(buffer, 0, padded.data(), padded.size());
		}
		return buffer;
	};

	Mesh mesh;
	mesh.vertices = upload(vertices, vertexBytes, BufferUsage::Vertex, "world mesh vertices");
	if (indices && indexCount && (indexBytes == 2 || indexBytes == 4))
	{
		mesh.indices = upload(indices, indexCount * indexBytes, BufferUsage::Index, "world mesh indices");
		mesh.indexFormat = indexBytes == 2 ? IndexFormat::Uint16 : IndexFormat::Uint32;
		mesh.count = (uint32_t)indexCount;
	}
	else
	{
		// Unindexed: every vertex drawn in order. The vertex size is the
		// pipeline's to know; items are the only unindexed meshes.
		mesh.count = (uint32_t)(vertexBytes / (8 * sizeof(float)));
	}
	if (!mesh.vertices || (indices && indexCount && !mesh.indices)) { releaseMesh(mesh); return; }
	w.meshes[id] = mesh;
}

void removeMesh(unsigned int id)
{
	auto found = w.meshes.find(id);
	if (found == w.meshes.end()) { return; }
	releaseMesh(found->second);
	w.meshes.erase(found);
}

void renderEntities(const std::vector<glm::mat4> &bones, const std::vector<ModelInstance> &models,
	const std::vector<ItemInstance> &items)
{
	if (!w.initialized || !w.bindGroup || !w.depthView || !w.frameRendered) { return; }
	if (models.empty() && items.empty()) { w.lastModelDraws = w.lastItemDraws = 0; return; }
	if (!ensureWhiteTexture()) { return; }

	// This frame's instances, in the form the shaders read.
	static std::vector<ModelGpu> modelData;
	static std::vector<ItemGpu> itemData;
	modelData.clear();
	itemData.clear();
	for (const ModelInstance &m : models)
	{
		modelData.push_back(ModelGpu{ glm::ivec4(m.positionInt, (int)m.boneBase),
			glm::vec4(m.positionFloat, m.firstPerson ? 1.f : 0.f), glm::vec4(m.color, (float)m.light) });
	}
	for (const ItemInstance &item : items)
	{
		itemData.push_back(ItemGpu{ item.model, glm::ivec4(item.positionInt, item.firstPerson ? 1 : 0),
			glm::vec4(item.positionFloat, (float)item.light) });
	}

	// Storage buffers can't be empty: at least one element each.
	bool grownBones = false, grownModels = false, grownItems = false;
	if (!ensureBuffer(w.boneBuffer, w.boneCapacity, std::max<size_t>(bones.size(), 1), sizeof(glm::mat4),
		BufferUsage::Storage, "world entity bones", grownBones)) { return; }
	if (!ensureBuffer(w.modelBuffer, w.modelCapacity, std::max<size_t>(modelData.size(), 1), sizeof(ModelGpu),
		BufferUsage::Storage, "world entity models", grownModels)) { return; }
	if (!ensureBuffer(w.itemBuffer, w.itemCapacity, std::max<size_t>(itemData.size(), 1), sizeof(ItemGpu),
		BufferUsage::Storage, "world entity items", grownItems)) { return; }
	if (!bones.empty()) { wgpuQueue().writeBuffer(w.boneBuffer, 0, bones.data(), bones.size() * sizeof(glm::mat4)); }
	if (!modelData.empty()) { wgpuQueue().writeBuffer(w.modelBuffer, 0, modelData.data(), modelData.size() * sizeof(ModelGpu)); }
	if (!itemData.empty()) { wgpuQueue().writeBuffer(w.itemBuffer, 0, itemData.data(), itemData.size() * sizeof(ItemGpu)); }

	if (grownBones || grownModels || grownItems || !w.entityBindGroup)
	{
		if (w.entityBindGroup) { w.entityBindGroup.release(); w.entityBindGroup = nullptr; }
		BindGroupEntry entries[3];
		Buffer buffers[3] = { w.boneBuffer, w.modelBuffer, w.itemBuffer };
		for (uint32_t i = 0; i < 3; i++)
		{
			entries[i] = Default;
			entries[i].binding = i;
			entries[i].buffer = buffers[i];
			entries[i].size = buffers[i].getSize();
		}
		BindGroupDescriptor groupDesc = Default;
		groupDesc.label = StringView("world entity bind group");
		groupDesc.layout = w.entityBindGroupLayout;
		groupDesc.entryCount = 3;
		groupDesc.entries = entries;
		w.entityBindGroup = wgpuDevice().createBindGroup(groupDesc);
		if (!w.entityBindGroup) { return; }
	}

	// One draw per instance: each has its own textures (one bind group per
	// combination), and firstInstance picks its record.
	// Into the G-buffer, as GL's entity shaders write fboMain.
	CommandEncoder encoder = wgpuFrameEncoder();
	if (!encoder) { return; }
	RenderPassEncoder pass = beginGBufferPass(encoder, false, "world entity pass");
	pass.setBindGroup(0, w.bindGroup, 0, nullptr);
	pass.setBindGroup(1, w.entityBindGroup, 0, nullptr);

	uint32_t draws = 0;
	auto drawMesh = [&](const Mesh &mesh, uint32_t instance)
	{
		pass.setVertexBuffer(0, mesh.vertices, 0, mesh.vertices.getSize());
		if (mesh.indices)
		{
			pass.setIndexBuffer(mesh.indices, mesh.indexFormat, 0, mesh.indices.getSize());
			pass.drawIndexed(mesh.count, 1, 0, 0, instance);
		}
		else
		{
			pass.draw(mesh.count, 1, 0, instance);
		}
		draws++;
	};

	// A capture group each for the models and the items, closed before
	// pass.end().
	if (!models.empty())
	{
		DebugGroup group(pass, "models");
		pass.setPipeline(w.modelPipeline);
		for (uint32_t i = 0; i < models.size(); i++)
		{
			auto mesh = w.meshes.find(models[i].mesh);
			if (mesh == w.meshes.end() || !mesh->second.indices) { continue; }
			BindGroup textures = textureGroup(models[i].textures);
			if (!textures) { continue; }
			pass.setBindGroup(2, textures, 0, nullptr);
			drawMesh(mesh->second, i);
		}
	}

	w.lastModelDraws = draws;
	if (!items.empty())
	{
		DebugGroup group(pass, "items");
		pass.setPipeline(w.itemPipeline);
		for (uint32_t i = 0; i < items.size(); i++)
		{
			auto mesh = w.meshes.find(items[i].mesh);
			if (mesh == w.meshes.end()) { continue; }
			const uint32_t ids[4] = { items[i].texture, items[i].texture, items[i].texture, items[i].texture };
			BindGroup textures = textureGroup(ids);
			if (!textures) { continue; }
			pass.setBindGroup(2, textures, 0, nullptr);
			drawMesh(mesh->second, i);
		}
	}

	pass.end();
	pass.release();
	w.lastItemDraws = draws - w.lastModelDraws;
	dumpTexture(encoder, w.gBufferTextures[GColor], DumpKind::Scene, "entities",
		"Entity pass: creatures, players, the hand and held items");
}

void renderTransparent()
{
	// The sun and moon first: GL draws them after the entities and before
	// the transparent geometry, so glass and water show them.
	recordSnow(wgpuFrameEncoder());
	drawSunAndMoon();
	if (!w.pendingTransparent) { recordPrecipitation(wgpuFrameEncoder()); compositeFrame(); return; }
	w.pendingTransparent = false;

	const DrawMode mode = w.pending.mode;
	const bool waterPeel = w.pending.waterPeel;
	const uint32_t peelFirst = w.pending.peelFirst, peelCount = w.pending.peelCount;
	const uint32_t finalFirst = w.pending.finalFirst, finalCount = w.pending.finalCount;
	const int width = w.pending.width, height = w.pending.height;

	{
		CommandEncoder encoder = wgpuFrameEncoder();

		// Copy depth (GL's step 3): the water passes start from the opaque
		// depth, and the no-peel water reads it for its depth.
		copyWholeTexture(encoder, w.depthTexture, w.peelDepthTexture, width, height);

		if (waterPeel)
		{
			// Water into the peel depth (4): the nearest water surface.
			if (peelCount)
			{
				RenderPassDepthStencilAttachment depthAttachment = Default;
				depthAttachment.view = w.peelDepthView;
				depthAttachment.depthLoadOp = LoadOp::Load;
				depthAttachment.depthStoreOp = StoreOp::Store;
				depthAttachment.depthClearValue = depthClear;
				depthAttachment.depthReadOnly = false;
				depthAttachment.stencilLoadOp = LoadOp::Undefined;
				depthAttachment.stencilStoreOp = StoreOp::Undefined;
				depthAttachment.stencilClearValue = 0;
				depthAttachment.stencilReadOnly = false;

				RenderPassDescriptor passDesc = Default;
				passDesc.label = StringView("world water depth pass");
				passDesc.colorAttachmentCount = 0;
				passDesc.colorAttachments = nullptr;
				passDesc.depthStencilAttachment = &depthAttachment;
				passDesc.occlusionQuerySet = nullptr;
				passDesc.timestampWrites = timePass("world water depth pass");
				RenderPassEncoder pass = encoder.beginRenderPass(passDesc);
				bindFaces(pass, w.waterDepthPipeline, false);
				drawRecords(pass, mode, peelFirst, peelCount);
				pass.end();
				pass.release();
				dumpTexture(encoder, w.peelDepthTexture, DumpKind::Depth, "water-depth",
					"Water depth pass: the nearest water surface added to a copy of the depth");
			}

			// The peel (5): what lies beyond that surface, into the G-buffer.
			if (peelCount)
			{
				RenderPassEncoder pass = beginGBufferPass(encoder, false, "world peel pass");
				bindFaces(pass, w.peelPipeline, true);
				pass.setBindGroup(2, w.reflectionBindGroup, 0, nullptr);
				drawRecords(pass, mode, peelFirst, peelCount);
				pass.end();
				pass.release();
				dumpTexture(encoder, w.gBufferTextures[GColor], DumpKind::Scene, "peel",
					"Peel pass: transparent faces beyond the water surface (seen through it)");
			}

			// Copy color and depth (6): what the water will show under it.
			// Always, so far-LOD water never reads an old frame.
			copyWholeTexture(encoder, w.gBufferTextures[GColor], w.peelColorTexture, width, height);
			copyWholeTexture(encoder, w.depthTexture, w.peelDepthTexture, width, height);
		}

		// O17: the transparent faces' reflections, at half size, for the
		// final pass to read: the nearest face that mirrors at each texel,
		// what its reflected ray lands on and the face's view depth.
		if (w.frameHalfReflections && finalCount)
		{
			// The Hi-Z march's pyramid, from the depth as it is now.
			if (w.frameHizReflections && w.hizViews.size() == (size_t)hizLevels)
			{
				fullscreenPass(encoder, w.hizViews[0], false, w.hizFirstPipeline, w.hizGroups[0],
					"world reflection depth pyramid");
				for (int m = 1; m < hizLevels; m++)
				{
					fullscreenPass(encoder, w.hizViews[m], false, w.hizDownPipeline, w.hizGroups[m],
						"world reflection depth pyramid");
				}
			}
			RenderPassColorAttachment colors[2] = { Default, Default };
			const TextureView views[2] = { w.reflectionColorView, w.reflectionDistanceView };
			for (int i = 0; i < 2; i++)
			{
				colors[i].view = views[i];
				colors[i].depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
				colors[i].resolveTarget = nullptr;
				colors[i].loadOp = LoadOp::Clear;
				colors[i].storeOp = StoreOp::Store;
				colors[i].clearValue = Color{ 0.0, 0.0, 0.0, 0.0 }; // distance 0: nothing there
			}
			RenderPassDepthStencilAttachment depthAttachment = Default;
			depthAttachment.view = w.reflectionDepthView;
			depthAttachment.depthLoadOp = LoadOp::Clear;
			depthAttachment.depthStoreOp = StoreOp::Discard;
			depthAttachment.depthClearValue = depthClear;
			depthAttachment.depthReadOnly = false;
			depthAttachment.stencilLoadOp = LoadOp::Undefined;
			depthAttachment.stencilStoreOp = StoreOp::Undefined;
			depthAttachment.stencilClearValue = 0;
			depthAttachment.stencilReadOnly = false;
			RenderPassDescriptor passDesc = Default;
			passDesc.label = StringView("world reflection pass");
			passDesc.colorAttachmentCount = 2;
			passDesc.colorAttachments = colors;
			passDesc.depthStencilAttachment = &depthAttachment;
			passDesc.occlusionQuerySet = nullptr;
			passDesc.timestampWrites = timePass("world reflection pass");
			RenderPassEncoder pass = encoder.beginRenderPass(passDesc);
			bindFaces(pass, w.frameHizReflections ? w.reflectionHizPipeline : w.reflectionPipeline, true);
			pass.setBindGroup(2, w.reflectionSourceBindGroup, 0, nullptr);
			drawRecords(pass, mode, finalFirst, finalCount);
			pass.end();
			pass.release();
		}

		// The final transparency (7).
		{
			RenderPassEncoder pass = beginGBufferPass(encoder, false, "world transparent pass");
			bindFaces(pass, waterPeel ? w.finalPeelPipeline : w.finalPlainPipeline, true);
			pass.setBindGroup(2, w.reflectionBindGroup, 0, nullptr);
			drawRecords(pass, mode, finalFirst, finalCount);
			pass.end();
			pass.release();
			dumpTexture(encoder, w.gBufferTextures[GColor], DumpKind::Scene, "transparent",
				"Transparent pass: water, glass and leaves' see-through faces, blended");
		}

		// Milestone G1b: the rain and snow, in front of glass and water.
		recordPrecipitation(encoder);
	}

	compositeFrame();
}

namespace
{
	// setPrecipitation's particles: the simulation's bind group (it names the
	// column buffer), the anchor's step, and this frame's uniforms.
	void setWeatherParticles(const Precipitation &precipitation)
	{
		if (!w.weatherComputeBindGroup)
		{
			BindGroupEntry entries[3] = { Default, Default, Default };
			entries[0].binding = 0;
			entries[0].buffer = w.weatherUniformBuffer;
			entries[0].offset = 0;
			entries[0].size = sizeof(WeatherUniforms);
			entries[1].binding = 1;
			entries[1].buffer = w.precipitationColumnBuffer;
			entries[1].offset = 0;
			entries[1].size = w.precipitationColumnCapacity * sizeof(glm::vec2);
			entries[2].binding = 2;
			entries[2].buffer = w.weatherParticleBuffer;
			entries[2].offset = 0;
			entries[2].size = weatherPoolSize * weatherParticleBytes;
			BindGroupDescriptor groupDesc = Default;
			groupDesc.label = StringView("world weather simulation bind group");
			groupDesc.layout = w.weatherComputeBindGroupLayout;
			groupDesc.entryCount = 3;
			groupDesc.entries = entries;
			w.weatherComputeBindGroup = wgpuDevice().createBindGroup(groupDesc);
			if (!w.weatherComputeBindGroup) { return; }
		}

		// The frame's step, short enough that a hitch does not throw the
		// pool through the floor. After a pause (no rain for a while, or
		// the particles switched off), the pool is scattered afresh.
		const auto now = std::chrono::steady_clock::now();
		const double gap = std::chrono::duration<double>(now - w.weatherLastStep).count();
		w.weatherLastStep = now;
		bool scatter = !w.weatherScattered || gap > 0.5;
		const float dt = (float)std::clamp(gap, 0.0, 1.0 / 20.0);

		// The anchor: the camera's whole block. The pool moves by the step
		// between the old anchor and the new, in whole blocks; a long jump
		// (a teleport) scatters it instead.
		const glm::dvec3 camera = w.frameCameraPosition;
		const glm::dvec3 anchor = glm::floor(camera);
		const glm::dvec3 step = w.weatherAnchor - anchor;
		if (std::abs(step.x) > 48 || std::abs(step.y) > 48 || std::abs(step.z) > 48) { scatter = true; }
		w.weatherAnchor = anchor;
		w.weatherScattered = true;

		static const auto start = std::chrono::steady_clock::now();
		const double seconds = std::chrono::duration<double>(now - start).count();

		const float intensity = glm::clamp(precipitation.intensity, 0.f, 1.f);
		const float density = glm::clamp(precipitation.density, 0.f, 1.f);
		w.weatherDrawn = (uint32_t)std::round(weatherPoolSize * intensity * density);

		WeatherUniforms uniforms;
		uniforms.viewProjection = w.frameViewProjection;
		uniforms.camera = glm::vec4(glm::vec3(camera - anchor), dt);
		uniforms.shift = glm::vec4(scatter ? glm::vec3(0.f) : glm::vec3(step), scatter ? 1.f : 0.f);
		// Half a block inside the column map, so every particle has a column.
		const float half = std::max(precipitation.size * 0.5f - 1.f, 1.f);
		uniforms.box = glm::vec4(half, 14.f, (float)w.weatherDrawn, (float)weatherPoolSize);
		uniforms.corner = glm::ivec4((int)(precipitation.corner.x - anchor.x), (int)(precipitation.corner.y - anchor.z),
			precipitation.size, w.weatherFrame++);
		uniforms.params = glm::vec4(intensity, (float)std::fmod(seconds, 3600.0), precipitation.brightness, (float)anchor.y);
		uniforms.wind = glm::vec4(precipitation.wind, 0.f, 0.f, 0.f);
		uniforms.held = w.frameHeldLight;
		uniforms.psx = glm::vec4(w.framePsx.x, (float)weatherQuadsPerParticle, 0.f, 0.f);
		const glm::vec2 pixels = w.framePsx.x > 0.f ? glm::vec2(w.framePsx.y, w.framePsx.z) : w.frameSurface;
		uniforms.pixels = glm::vec4(pixels, w.frameProjectionScale);
		wgpuQueue().writeBuffer(w.weatherUniformBuffer, 0, &uniforms, sizeof(uniforms));

		w.weatherPending = true;
	}
}

void setPrecipitation(const Precipitation &precipitation)
{
	w.precipitationFalling = precipitation.intensity > 0 && precipitation.size > 0;
	w.precipitationPending = false;
	w.precipitationColumns = 0;
	w.weatherPending = false;
	if (!w.initialized || precipitation.intensity <= 0 || precipitation.size <= 0) { return; }
	const uint32_t count = (uint32_t)(precipitation.size * precipitation.size);
	if (precipitation.columns.size() < count) { return; }

	bool grown = false;
	if (!ensureBuffer(w.precipitationColumnBuffer, w.precipitationColumnCapacity, count, sizeof(glm::vec2),
		BufferUsage::Storage, "world precipitation columns", grown)) { return; }
	wgpuQueue().writeBuffer(w.precipitationColumnBuffer, 0, precipitation.columns.data(), count * sizeof(glm::vec2));
	if (grown && w.weatherComputeBindGroup) { w.weatherComputeBindGroup.release(); w.weatherComputeBindGroup = nullptr; }

	if (precipitation.particles) { setWeatherParticles(precipitation); return; }

	if (grown || !w.precipitationBindGroup)
	{
		if (w.precipitationBindGroup) { w.precipitationBindGroup.release(); w.precipitationBindGroup = nullptr; }
		BindGroupEntry entries[2] = { Default, Default };
		entries[0].binding = 0;
		entries[0].buffer = w.precipitationUniformBuffer;
		entries[0].offset = 0;
		entries[0].size = sizeof(PrecipitationUniforms);
		entries[1].binding = 1;
		entries[1].buffer = w.precipitationColumnBuffer;
		entries[1].offset = 0;
		entries[1].size = w.precipitationColumnCapacity * sizeof(glm::vec2);
		BindGroupDescriptor groupDesc = Default;
		groupDesc.label = StringView("world precipitation bind group");
		groupDesc.layout = w.precipitationBindGroupLayout;
		groupDesc.entryCount = 2;
		groupDesc.entries = entries;
		w.precipitationBindGroup = wgpuDevice().createBindGroup(groupDesc);
		if (!w.precipitationBindGroup) { return; }
	}

	// Seconds of animation; wrapped so the floats keep their precision.
	static const auto start = std::chrono::steady_clock::now();
	const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

	PrecipitationUniforms uniforms;
	uniforms.viewProjection = w.frameViewProjection;
	const glm::dvec3 camera = w.frameCameraPosition;
	uniforms.origin = glm::vec4((float)(precipitation.corner.x - camera.x), (float)camera.y,
		(float)(precipitation.corner.y - camera.z), 14.f);
	uniforms.corner = glm::ivec4(precipitation.corner, precipitation.size, 0);
	uniforms.params = glm::vec4(glm::clamp(precipitation.intensity, 0.f, 1.f), (float)std::fmod(seconds, 3600.0),
		precipitation.brightness, precipitation.wind);
	uniforms.held = w.frameHeldLight;
	wgpuQueue().writeBuffer(w.precipitationUniformBuffer, 0, &uniforms, sizeof(uniforms));

	w.precipitationColumns = count;
	w.precipitationPending = true;
}

void setSnow(const SnowLayer &snow)
{
	w.snowPending = false;
	if (!w.initialized || !snow.trail || snow.trailSize <= 0) { return; }

	// The tracks' picture, and the rows of it that changed (all of them the
	// first time), whether or not there is snow to draw this frame.
	bool remade = false;
	if (!w.snowTrailTexture || w.snowTrailSize != snow.trailSize)
	{
		if (w.snowTrailView) { w.snowTrailView.release(); w.snowTrailView = nullptr; }
		if (w.snowTrailTexture) { w.snowTrailTexture.release(); w.snowTrailTexture = nullptr; }
		w.snowTrailTexture = createTarget("world snow tracks", TextureFormat::R8Unorm,
			TextureUsage::TextureBinding | TextureUsage::CopyDst, snow.trailSize, snow.trailSize);
		if (!w.snowTrailTexture) { return; }
		w.snowTrailView = createTargetView(w.snowTrailTexture, "world snow tracks view", TextureFormat::R8Unorm,
			TextureAspect::All, TextureUsage::TextureBinding);
		if (!w.snowTrailView) { return; }
		w.snowTrailSize = snow.trailSize;
		remade = true;
	}
	auto writeRows = [&](int first, int count)
	{
		TexelCopyTextureInfo destination = Default;
		destination.texture = w.snowTrailTexture;
		destination.mipLevel = 0;
		destination.origin = { 0, (uint32_t)first, 0 };
		destination.aspect = TextureAspect::All;
		TexelCopyBufferLayout layout = Default;
		layout.offset = 0;
		layout.bytesPerRow = (uint32_t)snow.trailSize;
		layout.rowsPerImage = (uint32_t)count;
		Extent3D size = { (uint32_t)snow.trailSize, (uint32_t)count, 1 };
		wgpuQueue().writeTexture(destination, snow.trail + (size_t)first * snow.trailSize,
			(size_t)count * snow.trailSize, layout, size);
	};
	if (remade) { writeRows(0, snow.trailSize); }
	else
	{
		for (const glm::ivec2 &rows : snow.changedRows)
		{
			if (rows.x < 0 || rows.y <= 0 || rows.x + rows.y > snow.trailSize) { continue; }
			writeRows(rows.x, rows.y);
		}
	}

	if (!snow.draw || !snow.columns || snow.columnsAcross < 3 || snow.cellsPerBlock <= 0) { return; }
	const uint32_t count = (uint32_t)(snow.columnsAcross * snow.columnsAcross);
	if (snow.columns->size() < count) { return; }

	bool grown = false;
	if (!ensureBuffer(w.snowColumnBuffer, w.snowColumnCapacity, count, sizeof(glm::vec4),
		BufferUsage::Storage, "world snow columns", grown)) { return; }
	wgpuQueue().writeBuffer(w.snowColumnBuffer, 0, snow.columns->data(), count * sizeof(glm::vec4));

	if (grown || remade || !w.snowBindGroup)
	{
		if (w.snowBindGroup) { w.snowBindGroup.release(); w.snowBindGroup = nullptr; }
		BindGroupEntry entries[4] = { Default, Default, Default, Default };
		entries[0].binding = 0;
		entries[0].buffer = w.snowUniformBuffer;
		entries[0].offset = 0;
		entries[0].size = sizeof(SnowUniforms);
		entries[1].binding = 1;
		entries[1].buffer = w.snowColumnBuffer;
		entries[1].offset = 0;
		entries[1].size = w.snowColumnCapacity * sizeof(glm::vec4);
		entries[2].binding = 2;
		entries[2].textureView = w.snowTrailView;
		entries[3].binding = 3;
		entries[3].sampler = w.snowSampler;
		BindGroupDescriptor groupDesc = Default;
		groupDesc.label = StringView("world snow bind group");
		groupDesc.layout = w.snowBindGroupLayout;
		groupDesc.entryCount = 4;
		groupDesc.entries = entries;
		w.snowBindGroup = wgpuDevice().createBindGroup(groupDesc);
		if (!w.snowBindGroup) { return; }
	}

	SnowUniforms uniforms;
	uniforms.corner = glm::ivec4(snow.corner, snow.columnsAcross, snow.cellsPerBlock);
	uniforms.params = glm::vec4(snow.reach, (float)snow.trailBlocks, (float)snow.trailSize, 0.f);
	wgpuQueue().writeBuffer(w.snowUniformBuffer, 0, &uniforms, sizeof(uniforms));

	// A strip a row of cells, over the columns inside the map's rim.
	const uint32_t across = (uint32_t)((snow.columnsAcross - 2) * snow.cellsPerBlock);
	w.snowStripVertices = across * 2;
	w.snowRows = across - 1;
	w.snowPending = true;
}

// Roadmap M0: the low-poly clump when asked for and loaded, else the cards.
static void pickBushModel()
{
	w.clumpInUse = w.techniques.lowPolyClump && w.clumpQuads > 0;
	w.bushFirst = w.clumpInUse ? w.clumpFirst : w.cardFirst;
	w.bushLoadedQuads = w.clumpInUse ? w.clumpQuads : w.cardQuads;
	w.bushQuads = w.techniques.bushBands ? w.bushLoadedQuads : 0;
}

void setGrassBush(int firstRow, int quads)
{
	w.cardFirst = firstRow;
	w.cardQuads = quads > 0 ? (uint32_t)quads : 0;
	pickBushModel();
}

void setGrassLowPolyClump(int firstRow, int quads)
{
	w.clumpFirst = firstRow;
	w.clumpQuads = quads > 0 ? (uint32_t)quads : 0;
	pickBushModel();
}

void setGrassFarCardModels(int farFirstRow, int farFaces, int cardsFirstRow, int cardsFaces)
{
	w.farTuftFirst = farFirstRow;
	w.bladeCardsFirst = cardsFirstRow;
	// Two faces a card (its front and back); no more than the far tuft's.
	const bool fits = cardsFaces > 0 && cardsFaces % 2 == 0 && cardsFaces <= farFaces;
	w.bladeCardsFaces = fits ? cardsFaces : 0;
	if (!fits)
	{
		std::cout << "WebGPU world: far grass cards (M7) with " << cardsFaces << " faces don't fit the far tuft's "
			<< farFaces << "; the old far cards stay\n";
	}
}

void setGrassFlowers(const int firstRows[], const int quads[], const float heights[], int kinds)
{
	w.flowerKinds = 0;
	w.flowerMaxQuads = 0;
	for (int k = 0; k < std::min(kinds, grassFlowerKindsMax); k++)
	{
		if (quads[k] <= 0) { break; }
		w.flowerKindData[k] = glm::vec4((float)firstRows[k], (float)quads[k], heights[k], 0.f);
		w.flowerMaxQuads = std::max(w.flowerMaxQuads, (uint32_t)quads[k]);
		w.flowerKinds = k + 1;
	}
}

void setGrassCells(const std::vector<glm::ivec4> &cells, const GrassGroup groups[grassGroups])
{
	if (!w.initialized) { return; }
	for (int i = 0; i < grassGroups; i++) { w.grassGroupsNow[i] = groups[i]; }
	// The same cells as last frame (the camera stood still): the buffer
	// already holds them.
	if (cells == w.grassCellsUploaded && (cells.empty() || w.grassBindGroup))
	{
		w.grassCells = (uint32_t)cells.size();
		return;
	}
	w.grassCellsUploaded = cells;
	w.grassCells = 0;
	if (cells.empty()) { return; }

	bool grown = false;
	if (!ensureBuffer(w.grassCellBuffer, w.grassCellCapacity, cells.size(), sizeof(glm::ivec4),
		BufferUsage::Storage, "world grass cells", grown)) { w.grassCellsUploaded.clear(); return; }
	wgpuQueue().writeBuffer(w.grassCellBuffer, 0, cells.data(), cells.size() * sizeof(glm::ivec4));

	if (grown || !w.grassBindGroup)
	{
		if (w.grassBindGroup) { w.grassBindGroup.release(); w.grassBindGroup = nullptr; }
		BindGroupEntry entry = Default;
		entry.binding = 0;
		entry.buffer = w.grassCellBuffer;
		entry.offset = 0;
		entry.size = w.grassCellCapacity * sizeof(glm::ivec4);
		BindGroupDescriptor groupDesc = Default;
		groupDesc.label = StringView("world grass bind group");
		groupDesc.layout = w.grassBindGroupLayout;
		groupDesc.entryCount = 1;
		groupDesc.entries = &entry;
		w.grassBindGroup = wgpuDevice().createBindGroup(groupDesc);
		if (!w.grassBindGroup) { return; }
	}
	w.grassCells = (uint32_t)cells.size();
}

void setGpuTiming(bool on)
{
	// O15: OURCRAFT_GPU_TIMING=1 times the passes outside the grass bench
	// too (without its presets).
	static const bool environment = []()
	{
		const char *env = std::getenv("OURCRAFT_GPU_TIMING");
		return env && std::atoi(env) != 0;
	}();
	w.timerWanted = on || environment;
}

bool gpuTimingAvailable() { return w.timerSet != nullptr; }

std::vector<GpuPassTime> gpuPassTimes(int window)
{
	std::vector<GpuPassTime> out;
	const size_t n = (size_t)std::clamp(window, 1, (int)timerHistory);
	for (const World::TimerStat &stat : w.timerStats)
	{
		GpuPassTime t;
		t.name = stat.name;
		t.last = stat.last;
		// The newest n of the ring: back from the one before `next`.
		const size_t have = std::min(n, stat.ms.size());
		double sum = 0, squares = 0;
		for (size_t i = 0; i < have; i++)
		{
			const size_t at = (stat.next + stat.ms.size() - 1 - i) % stat.ms.size();
			sum += stat.ms[at];
			squares += stat.ms[at] * stat.ms[at];
		}
		t.samples = (int)have;
		if (have)
		{
			t.mean = sum / have;
			t.spread = std::sqrt(std::max(squares / have - t.mean * t.mean, 0.0));
		}
		out.push_back(t);
	}
	return out;
}

void addCpuTime(const char *name, double ms)
{
	if (w.timerWanted && w.timerSet) { addTiming(name, ms); }
}

SceneCounts sceneCounts()
{
	SceneCounts c;
	c.visibleChunks = w.lastVisibleChunks;
	c.opaqueFaces = w.lastFacesDrawn;
	c.halfDetailFaces = w.lastHalfDetailFaces;
	c.tuftFacesTrimmed = w.lastTuftFacesTrimmed;
	static_assert(shadowCascades == 3, "SceneCounts::shadowFaces");
	for (int i = 0; i < shadowCascades; i++) { c.shadowFaces[i] = w.lastShadowFaces[i]; }
	c.worldWidth = w.depthWidth;
	c.worldHeight = w.depthHeight;
	return c;
}

void resetGpuTimes()
{
	for (World::TimerStat &stat : w.timerStats) { stat.ms.clear(); stat.next = 0; stat.last = 0; }
}

uint64_t gpuTimingReadings() { return w.timerReadings; }

double gpuTimestampNsPerTick()
{
	const double t = measuredTicksPerNs();
	return t > 0 ? 1.0 / t : w.timerNsPerTick;
}

void setGrassOwnPass(bool on) { w.grassOwnPass = on; }

void setGrassTechniques(const GrassTechniques &techniques)
{
	w.techniques = techniques;
	pickBushModel();
}
void setGrassBushKeepFar(float share) { w.bushKeepFar = glm::clamp(share, 0.f, 1.f); }
void setGrassFarCards(float fadeStart, float gone) { w.grassFar = glm::vec2(std::max(fadeStart, 0.f), std::max(gone, 0.f)); }
glm::vec2 grassFarCardsFade() { return w.grassFar; }

// OURCRAFT_FAR_CARD_TUNE holds FarCardTune for test runs, "name=value"
// pairs split by commas: bright0..2, sat0..2, blades0..2 (0 green, 1 dry,
// 2 snowy), light, spread, cards, width, height, handover=cardsFrom:cardsTo:
// bladesFrom:bladesTo, fade=from:to.
static FarCardTune farCardTuneFromEnvironment()
{
	FarCardTune f;
	const char *env = std::getenv("OURCRAFT_FAR_CARD_TUNE");
	if (!env) { return f; }
	std::string all(env);
	size_t at = 0;
	while (at <= all.size())
	{
		const size_t end = std::min(all.find(',', at), all.size());
		const std::string pair = all.substr(at, end - at);
		at = end + 1;
		const size_t eq = pair.find('=');
		if (eq == std::string::npos) { continue; }
		const std::string name = pair.substr(0, eq);
		const char *value = pair.c_str() + eq + 1;
		const float v = (float)std::atof(value);
		if (name.size() == 7 && name.compare(0, 6, "bright") == 0) { f.brightness[glm::clamp(name[6] - '0', 0, 2)] = v; }
		else if (name.size() == 4 && name.compare(0, 3, "sat") == 0) { f.saturation[glm::clamp(name[3] - '0', 0, 2)] = v; }
		else if (name.size() == 7 && name.compare(0, 6, "blades") == 0) { f.bladeDensity[glm::clamp(name[6] - '0', 0, 2)] = v; }
		else if (name == "light") { f.light = v; }
		else if (name == "spread") { f.spread = v; }
		else if (name == "cards") { f.cards = (int)v; }
		else if (name == "width") { f.width = v; }
		else if (name == "height") { f.height = v; }
		else if (name == "handover")
		{
			f.handOver = std::sscanf(value, "%f:%f:%f:%f", &f.cardsFrom, &f.cardsTo, &f.bladesFrom, &f.bladesTo) == 4;
		}
		else if (name == "fade") { f.fadeOut = std::sscanf(value, "%f:%f", &f.fadeFrom, &f.fadeTo) == 2; }
	}
	std::cout << "OURCRAFT_FAR_CARD_TUNE: " << all << "\n";
	return f;
}

FarCardTune &farCardTune()
{
	static FarCardTune tune = farCardTuneFromEnvironment();
	return tune;
}
int farCardsLoaded() { return w.bladeCardsFaces / 2; }

GrassCounts grassCounts()
{
	GrassCounts c = w.grassCountsNow;
	c.fragmentsCounted = w.fragmentCountWanted && w.countReadings > 0;
	c.fragmentsShaded = w.countShaded;
	c.fragmentsOnTop = w.countOnTop;
	return c;
}

void setGrassFragmentCounting(bool on) { w.fragmentCountWanted = on; }

int sunVisibleSamples()
{
	return (int)w.sunSamples;
}

bool takeExposureColor(glm::vec3 &color)
{
	if (!w.exposureFresh) { return false; }
	w.exposureFresh = false;
	color = w.exposureColor;
	return true;
}

uint32_t gBufferPreview(int view)
{
	if (view < 0 || view >= gBufferViewCount) { return 0; }
	w.previewsWanted |= 1u << view;
	// Nothing until a frame has been drawn into it (the next one).
	return (w.previewsDrawn & (1u << view)) ? w.previews[view].texture.id : 0;
}

const char *gBufferViewName(int view)
{
	return (view >= 0 && view < gBufferViewCount) ? gBufferViewLabels[view] : "";
}

int gBufferViewCountTotal()
{
	return gBufferViewCount;
}

namespace
{
	void releaseSurfaceDepth()
	{
		if (w.depthUpscaleBindGroup) { w.depthUpscaleBindGroup.release(); w.depthUpscaleBindGroup = nullptr; }
		w.depthUpscaleSource = nullptr;
		if (w.surfaceDepthView) { w.surfaceDepthView.release(); w.surfaceDepthView = nullptr; }
		if (w.surfaceDepthTexture)
		{
			w.surfaceDepthTexture.destroy(); w.surfaceDepthTexture.release(); w.surfaceDepthTexture = nullptr;
		}
		w.surfaceDepthWidth = w.surfaceDepthHeight = 0;
	}

	void releaseDepthUpscale()
	{
		releaseSurfaceDepth();
		if (w.depthUpscalePipeline) { w.depthUpscalePipeline.release(); w.depthUpscalePipeline = nullptr; }
		if (w.depthUpscalePipelineLayout) { w.depthUpscalePipelineLayout.release(); w.depthUpscalePipelineLayout = nullptr; }
		if (w.depthUpscaleBindGroupLayout) { w.depthUpscaleBindGroupLayout.release(); w.depthUpscaleBindGroupLayout = nullptr; }
	}

	bool createDepthUpscalePipeline()
	{
		if (w.depthUpscalePipeline) { return true; }
		ShaderModule module = wgpuCreateShaderModuleFromFile(RESOURCES_PATH "shaders/webgpu/depthUpscale.wgsl");
		if (!module) { return false; }
		ErrorScope scope("world depth upscale");

		const BindGroupLayoutEntry entries[1] = { textureEntry(0, TextureSampleType::Depth) };
		w.depthUpscaleBindGroupLayout = makeLayout("world depth upscale bind group layout", entries, 1);
		w.depthUpscalePipelineLayout = createPipelineLayout("world depth upscale pipeline layout",
			&w.depthUpscaleBindGroupLayout, 1);

		DepthStencilState depth = Default;
		depth.format = depthFormat;
		depth.depthWriteEnabled = OptionalBool::True;
		depth.depthCompare = CompareFunction::Always;
		depth.stencilReadMask = 0;
		depth.stencilWriteMask = 0;
		FragmentState fragment = Default;
		fragment.module = module;
		fragment.entryPoint = StringView("fs_upscale");
		fragment.targetCount = 0;
		fragment.targets = nullptr;
		RenderPipelineDescriptor desc = Default;
		desc.label = StringView("world depth upscale");
		desc.layout = w.depthUpscalePipelineLayout;
		desc.vertex.module = module;
		desc.vertex.entryPoint = StringView("vs_fullscreen");
		desc.primitive.topology = PrimitiveTopology::TriangleList;
		desc.primitive.cullMode = CullMode::None;
		desc.depthStencil = &depth;
		desc.fragment = &fragment;
		desc.multisample.count = 1;
		desc.multisample.mask = 0xFFFFFFFFu;
		w.depthUpscalePipeline = wgpuDevice().createRenderPipeline(desc);

		const bool invalid = scope.failed();
		module.release();
		return w.depthUpscalePipeline && !invalid;
	}

	// The depth the crack and outline passes test against: the world's own
	// when it is the surface's size, else a surface-size copy of it.
	TextureView surfaceDepthForOverlays()
	{
		int surfaceWidth = 0, surfaceHeight = 0;
		wgpuSurfaceSize(surfaceWidth, surfaceHeight);
		if (surfaceWidth == w.depthWidth && surfaceHeight == w.depthHeight) { return w.depthView; }
		if (surfaceWidth <= 0 || surfaceHeight <= 0 || w.surfaceDepthFailed) { return nullptr; }

		if (!createDepthUpscalePipeline())
		{
			std::cerr << "WebGPU world: could not make the depth upscale; no crack or outline below 100% scale\n";
			w.surfaceDepthFailed = true;
			return nullptr;
		}
		if (!w.surfaceDepthTexture || w.surfaceDepthWidth != surfaceWidth || w.surfaceDepthHeight != surfaceHeight)
		{
			releaseSurfaceDepth();
			w.surfaceDepthTexture = createTarget("world surface depth", depthFormat, TextureUsage::RenderAttachment,
				surfaceWidth, surfaceHeight);
			if (!w.surfaceDepthTexture) { return nullptr; }
			w.surfaceDepthView = createTargetView(w.surfaceDepthTexture, "world surface depth view", depthFormat,
				TextureAspect::DepthOnly, TextureUsage::RenderAttachment);
			if (!w.surfaceDepthView) { return nullptr; }
			w.surfaceDepthWidth = surfaceWidth;
			w.surfaceDepthHeight = surfaceHeight;
			w.surfaceDepthFilled = false;
		}
		if (!w.depthUpscaleBindGroup || w.depthUpscaleSource != w.depthSampleView)
		{
			if (w.depthUpscaleBindGroup) { w.depthUpscaleBindGroup.release(); w.depthUpscaleBindGroup = nullptr; }
			BindGroupEntry entry = Default;
			entry.binding = 0;
			entry.textureView = w.depthSampleView;
			BindGroupDescriptor groupDesc = Default;
			groupDesc.label = StringView("world depth upscale bind group");
			groupDesc.layout = w.depthUpscaleBindGroupLayout;
			groupDesc.entryCount = 1;
			groupDesc.entries = &entry;
			w.depthUpscaleBindGroup = wgpuDevice().createBindGroup(groupDesc);
			if (!w.depthUpscaleBindGroup) { return nullptr; }
			w.depthUpscaleSource = w.depthSampleView;
			w.surfaceDepthFilled = false;
		}
		if (!w.surfaceDepthFilled)
		{
			CommandEncoder encoder = wgpuFrameEncoder();
			if (!encoder) { return nullptr; }
			RenderPassDepthStencilAttachment depthAttachment = Default;
			depthAttachment.view = w.surfaceDepthView;
			depthAttachment.depthLoadOp = LoadOp::Clear;
			depthAttachment.depthStoreOp = StoreOp::Store;
			depthAttachment.depthClearValue = depthClear;
			depthAttachment.depthReadOnly = false;
			depthAttachment.stencilLoadOp = LoadOp::Undefined;
			depthAttachment.stencilStoreOp = StoreOp::Undefined;
			RenderPassDescriptor passDesc = Default;
			passDesc.label = StringView("world depth upscale pass");
			passDesc.colorAttachmentCount = 0;
			passDesc.colorAttachments = nullptr;
			passDesc.depthStencilAttachment = &depthAttachment;
			RenderPassEncoder pass = encoder.beginRenderPass(passDesc);
			if (!pass) { return nullptr; }
			pass.setPipeline(w.depthUpscalePipeline);
			pass.setBindGroup(0, w.depthUpscaleBindGroup, 0, nullptr);
			pass.draw(3, 1, 0, 0);
			pass.end();
			pass.release();
			w.surfaceDepthFilled = true;
		}
		return w.surfaceDepthView;
	}
}

void renderDecal(const std::vector<int> &faces, int crackFrame, unsigned int crackTexture)
{
	if (!w.initialized || !w.bindGroup || !w.depthView) { return; }
	const uint32_t count = (uint32_t)(faces.size() * sizeof(int) / faceBytes);
	if (!count) { return; }

	TextureView crackView = wgpuTextureView(crackTexture);
	if (!crackView) { return; }

	bool grown = false;
	uint64_t capacity = w.decalFaceBuffer ? w.decalFaceBuffer.getSize() / faceBytes : 0;
	if (!ensureBuffer(w.decalFaceBuffer, capacity, count, faceBytes, BufferUsage::Vertex,
		"world decal faces", grown)) { return; }
	wgpuQueue().writeBuffer(w.decalFaceBuffer, 0, faces.data(), (uint64_t)count * faceBytes);

	if (!w.decalBindGroup || w.decalTextureId != crackTexture)
	{
		if (w.decalBindGroup) { w.decalBindGroup.release(); w.decalBindGroup = nullptr; }
		BindGroupEntry entry = Default;
		entry.binding = 2;
		entry.textureView = crackView;
		BindGroupDescriptor groupDesc = Default;
		groupDesc.label = StringView("world decal bind group");
		groupDesc.layout = w.decalBindGroupLayout;
		groupDesc.entryCount = 1;
		groupDesc.entries = &entry;
		w.decalBindGroup = wgpuDevice().createBindGroup(groupDesc);
		w.decalTextureId = crackTexture;
		if (!w.decalBindGroup) { return; }
	}

	// The frame rides in the uniforms' planes.z, which only fs_decal reads,
	// so writing it now changes nothing the world's passes see.
	const float frame = (float)crackFrame;
	wgpuQueue().writeBuffer(w.uniformBuffer, offsetof(Uniforms, planes) + 2 * sizeof(float), &frame, sizeof(frame));

	const TextureView overlayDepth = surfaceDepthForOverlays();
	if (!overlayDepth) { return; }
	RenderPassEncoder pass = wgpuBeginSurfacePassWithDepth(overlayDepth, false, depthClear, "world decal pass");
	if (!pass) { return; }
	pass.setPipeline(w.decalPipeline);
	pass.setBindGroup(0, w.bindGroup, 0, nullptr);
	pass.setBindGroup(1, w.decalBindGroup, 0, nullptr);
	pass.setVertexBuffer(0, w.decalFaceBuffer, 0, (uint64_t)count * faceBytes);
	pass.draw(4, count, 0, 0);
	pass.end();
	pass.release();
}

void renderLines(const std::vector<glm::vec3> &points)
{
	if (!w.initialized || !w.bindGroup || !w.depthView || points.size() < 2) { return; }
	const uint32_t count = (uint32_t)(points.size() & ~size_t(1)); // whole segments

	bool grown = false;
	if (!ensureBuffer(w.lineBuffer, w.lineCapacity, count, sizeof(glm::vec3), BufferUsage::Vertex,
		"world gizmo lines", grown)) { return; }
	wgpuQueue().writeBuffer(w.lineBuffer, 0, points.data(), (uint64_t)count * sizeof(glm::vec3));

	const TextureView overlayDepth = surfaceDepthForOverlays();
	if (!overlayDepth) { return; }
	RenderPassEncoder pass = wgpuBeginSurfacePassWithDepth(overlayDepth, false, depthClear, "world gizmo pass");
	if (!pass) { return; }
	pass.setPipeline(w.linePipeline);
	pass.setBindGroup(0, w.bindGroup, 0, nullptr);
	pass.setVertexBuffer(0, w.lineBuffer, 0, (uint64_t)count * sizeof(glm::vec3));
	pass.draw(count, 1, 0, 0);
	pass.end();
	pass.release();
}

bool reloadShaders()
{
	if (!w.initialized) { return false; }
	const auto start = std::chrono::steady_clock::now();

	// The current set aside, then a whole new one. Frames already recorded
	// hold their own references, so releasing either set is safe.
	std::vector<RenderPipeline> oldPipelines;
	std::vector<PipelineLayout> oldLayouts;
	forEachReloadable(
		[&](RenderPipeline &pipeline) { oldPipelines.push_back(pipeline); pipeline = nullptr; },
		[&](PipelineLayout &layout) { oldLayouts.push_back(layout); layout = nullptr; });

	const bool ok = createPipelineSet();

	// Keep the new set if all of it was made, else the old one (a WGSL error
	// has already been printed with its line and column).
	size_t nextPipeline = 0, nextLayout = 0;
	forEachReloadable(
		[&](RenderPipeline &pipeline)
		{
			RenderPipeline old = oldPipelines[nextPipeline++];
			RenderPipeline &loser = ok ? old : pipeline;
			if (loser) { loser.release(); }
			if (!ok) { pipeline = old; }
		},
		[&](PipelineLayout &layout)
		{
			PipelineLayout old = oldLayouts[nextLayout++];
			PipelineLayout &loser = ok ? old : layout;
			if (loser) { loser.release(); }
			if (!ok) { layout = old; }
		});

	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	if (ok)
	{
		w.skyBaked = false; // the bake reruns with the new sky.wgsl
		std::cout << "WebGPU world: reloaded the shaders (" << oldPipelines.size() << " pipelines) in " << ms << " ms\n";
	}
	else
	{
		std::cerr << "WebGPU world: shader reload failed, keeping the previous shaders\n";
	}
	return ok;
}

// Roadmap F0: the frames' times as the player feels them. With vsync a
// mean of 20 ms can be every frame at 20 or one refresh and two in turn;
// the percentiles and the count of frames that took two refreshes or three
// tell them apart. With vsync a frame takes a whole number of refreshes,
// but the CPU's clock around them wobbles (13.3 ms frames read 12 to 16),
// so a frame counts as two refreshes from 1.5 of one and three from 2.5.
// O15: the frames around each far shadow redraw, against the rest. A
// frame's time here is from the frame before it started to its own start,
// and the GPU runs a frame or two behind, so a redraw's cost can show in
// the frames after it: each of the next four is given on its own.
static void printFarRedrawPacing(const std::vector<float> &times, const std::vector<uint8_t> &redraw)
{
	if (times.size() != redraw.size() || times.empty()) { return; }
	constexpr int after = 5;
	std::vector<float> near[after], rest;
	for (size_t i = 0; i < times.size(); i++)
	{
		int since = -1;
		for (int k = 0; k < after && k <= (int)i; k++) { if (redraw[i - k]) { since = k; break; } }
		if (since >= 0) { near[since].push_back(times[i]); }
		else { rest.push_back(times[i]); }
	}
	auto describe = [](std::vector<float> v)
	{
		std::ostringstream o;
		if (v.empty()) { o << "none"; return o.str(); }
		std::sort(v.begin(), v.end());
		const auto pick = [&](double p) { return v[std::min(v.size() - 1, (size_t)std::ceil(p / 100.0 * v.size()) - (p > 0 ? 1 : 0))]; };
		double sum = 0; for (float x : v) { sum += x; }
		o << v.size() << " frames, mean " << sum / v.size() << " ms, 50% " << pick(50) << ", 90% " << pick(90) << ", slowest " << v.back();
		return o.str();
	};
	std::cout << "WebGPU far shadow redraws (O15):";
	for (int k = 0; k < after; k++) { std::cout << " frame " << (k == 0 ? "of the redraw" : "+" + std::to_string(k)) << ": " << describe(near[k]) << ";"; }
	std::cout << " other frames: " << describe(rest) << "\n";
}

static void printFramePacing(std::vector<float> times)
{
	if (times.empty()) { return; }
	std::sort(times.begin(), times.end());
	const auto percentile = [&](double p)
	{
		const size_t rank = (size_t)std::ceil(p / 100.0 * (double)times.size());
		return times[std::min(times.size() - 1, rank > 0 ? rank - 1 : 0)];
	};
	const int hz = platform::getRefreshRate();
	std::cout << "WebGPU frame pacing (" << times.size() << " frames): 50% " << percentile(50) << " ms, 90% "
		<< percentile(90) << ", 99% " << percentile(99) << ", slowest " << times.back();
	if (hz > 0)
	{
		const double refresh = 1000.0 / hz;
		const auto over = [&](double ms)
		{
			return (size_t)(times.end() - std::upper_bound(times.begin(), times.end(), (float)ms));
		};
		const size_t two = over(1.5 * refresh), three = over(2.5 * refresh);
		std::cout << "; at " << hz << " Hz (" << refresh << " ms) " << two - three << " frames took two refreshes ("
			<< 100.0 * (double)(two - three) / times.size() << "%), " << three << " three or more ("
			<< 100.0 * (double)three / times.size() << "%)";
	}
	std::cout << "\n";
}

void shutdown()
{
	if (w.initialized)
	{
		std::cout << "WebGPU world last frame: " << w.lastDrawCalls << " draws of "
			<< w.lastVisibleChunks << " visible chunks, " << w.lastFacesDrawn << " opaque and "
			<< w.lastTransparentFacesDrawn << " transparent faces, " << w.lastTurfFaces << " turf tops; arena "
			<< w.chunks.size() << " + " << w.transparentChunks.size() << " chunks, " << w.facesInUse << " of " << w.arenaFaces << " faces used, "
			<< w.freeRanges.size() << " free ranges; entities " << w.lastModelDraws << " model and "
			<< w.lastItemDraws << " item draws, "
			<< w.meshes.size() << " meshes; " << w.frameLights.size() << " point lights from "
			<< w.chunkLights.size() << " chunks with lights; sun shadow cascades "
			<< w.lastShadowChunks[0] << "/" << w.lastShadowChunks[1] << "/" << w.lastShadowChunks[2] << " chunks, "
			<< w.lastShadowFaces[0] << "/" << w.lastShadowFaces[1] << "/" << w.lastShadowFaces[2] << " faces ("
			<< w.lastShadowSolidFaces[0] << "/" << w.lastShadowSolidFaces[1] << "/" << w.lastShadowSolidFaces[2]
			<< " with no fragment stage), the far one drawn "
			<< w.farShadowDraws << " times in " << w.farShadowFrames << " frames; bloom "
			<< (w.bloom ? std::to_string(w.bloomMips + 1) + " levels" : std::string("off")) << "; "
			<< w.exposureReadings << " exposure readings, the last (" << w.exposureColor.x << ", "
			<< w.exposureColor.y << ", " << w.exposureColor.z << "); " << w.sunReadings
			<< " sun counts, the last " << w.sunSamples << " pixels\n";
		if (w.timedFrames)
		{
			std::cout << "WebGPU world timing (" << drawModeName(w.drawMode) << ", " << w.timedFrames
				<< " frames after " << timingWarmupFrames << "): recording the chunk draws "
				<< 1000.0 * w.recordMsTotal / w.timedFrames << " us, frame "
				<< w.frameMsTotal / w.timedFrames << " ms; the world drawn at " << w.depthWidth << "x" << w.depthHeight
				<< "\n";
			printFramePacing(w.frameMs);
			printFarRedrawPacing(w.frameMs, w.frameFarRedraw);
		}
		// Roadmap G0: the GPU's time per pass, over the last readings.
		if (w.timerReadings)
		{
			std::cout << "WebGPU GPU time (ms, mean of the last readings; " << w.timerReadings << " readings):";
			for (const GpuPassTime &t : gpuPassTimes())
			{
				std::cout << " " << t.name << " " << t.mean << " +- " << t.spread << ";";
			}
			std::cout << " " << gpuTimestampNsPerTick() << " ns a tick\n";
		}
	}

	releaseTargets();
	releaseDepthUpscale();
	for (RenderPipeline *pipeline : { &w.pipeline, &w.waterDepthPipeline, &w.peelPipeline,
		&w.finalPeelPipeline, &w.finalPlainPipeline, &w.reflectionPipeline, &w.reflectionHizPipeline })
	{
		if (*pipeline) { pipeline->release(); *pipeline = nullptr; }
	}
	if (w.transparentPipelineLayout) { w.transparentPipelineLayout.release(); w.transparentPipelineLayout = nullptr; }
	if (w.blendPipelineLayout) { w.blendPipelineLayout.release(); w.blendPipelineLayout = nullptr; }
	if (w.reflectionPipelineLayout) { w.reflectionPipelineLayout.release(); w.reflectionPipelineLayout = nullptr; }
	for (RenderPipeline *pipeline : { &w.prepassPipeline, &w.solidLessPipeline })
	{
		if (*pipeline) { pipeline->release(); *pipeline = nullptr; }
	}
	for (RenderPipeline &pipeline : w.viewPipelines)
	{
		if (pipeline) { pipeline.release(); pipeline = nullptr; }
	}
	if (w.viewPipelineLayout) { w.viewPipelineLayout.release(); w.viewPipelineLayout = nullptr; }
	if (w.viewBindGroupLayout) { w.viewBindGroupLayout.release(); w.viewBindGroupLayout = nullptr; }
	for (wgpu2d::FrameBuffer &preview : w.previews) { preview.cleanup(); }
	if (w.lightBuffer) { w.lightBuffer.release(); w.lightBuffer = nullptr; w.lightCapacity = 0; }
	if (w.aoSampler) { w.aoSampler.release(); w.aoSampler = nullptr; }
	if (w.waterSampler) { w.waterSampler.release(); w.waterSampler = nullptr; }
	w.boundAoView = nullptr;
	for (TextureView &view : w.boundWaterViews) { view = nullptr; }
	for (int i = 0; i < shadowCascades; i++)
	{
		if (w.shadowPipelines[i]) { w.shadowPipelines[i].release(); w.shadowPipelines[i] = nullptr; }
		if (w.shadowSolidPipelines[i]) { w.shadowSolidPipelines[i].release(); w.shadowSolidPipelines[i] = nullptr; }
		if (w.shadowViews[i]) { w.shadowViews[i].release(); w.shadowViews[i] = nullptr; }
		if (w.shadowTextures[i]) { w.shadowTextures[i].destroy(); w.shadowTextures[i].release(); w.shadowTextures[i] = nullptr; }
		w.boundShadowViews[i] = nullptr;
	}
	if (w.farBeforeView) { w.farBeforeView.release(); w.farBeforeView = nullptr; }
	if (w.farBeforeTexture) { w.farBeforeTexture.destroy(); w.farBeforeTexture.release(); w.farBeforeTexture = nullptr; }
	w.boundFarBeforeView = nullptr;
	w.farFading = false;
	if (w.blankDepthView) { w.blankDepthView.release(); w.blankDepthView = nullptr; }
	if (w.blankDepthTexture) { w.blankDepthTexture.destroy(); w.blankDepthTexture.release(); w.blankDepthTexture = nullptr; }
	if (w.shadowSampler) { w.shadowSampler.release(); w.shadowSampler = nullptr; }
	if (w.shadowPassBindGroup) { w.shadowPassBindGroup.release(); w.shadowPassBindGroup = nullptr; }
	for (int k = 0; k < SkyKinds; k++)
	{
		for (TextureView &face : w.skyFaceViews[k]) { if (face) { face.release(); face = nullptr; } }
		if (w.skyCubeViews[k]) { w.skyCubeViews[k].release(); w.skyCubeViews[k] = nullptr; }
		if (w.skyCubes[k]) { w.skyCubes[k].destroy(); w.skyCubes[k].release(); w.skyCubes[k] = nullptr; }
	}
	for (RenderPipeline *pipeline : { &w.skyBakePipeline, &w.skyPipeline, &w.sunPipeline })
	{
		if (*pipeline) { pipeline->release(); *pipeline = nullptr; }
	}
	for (BindGroup *group : { &w.skyBakeBindGroup, &w.skyBindGroup })
	{
		if (*group) { group->release(); *group = nullptr; }
	}
	for (PipelineLayout *layout : { &w.skyBakePipelineLayout, &w.skyPipelineLayout })
	{
		if (*layout) { layout->release(); *layout = nullptr; }
	}
	for (BindGroupLayout *layout : { &w.skyBakeBindGroupLayout, &w.skyBindGroupLayout })
	{
		if (*layout) { layout->release(); *layout = nullptr; }
	}
	for (Buffer *buffer : { &w.skyBakeBuffer, &w.skyUniformBuffer })
	{
		if (*buffer) { buffer->release(); *buffer = nullptr; }
	}
	if (w.skySampler) { w.skySampler.release(); w.skySampler = nullptr; }
	// Milestone 16. A reading still mapped is unmapped first; one being
	// mapped is aborted by the release (its callback only sets the state).
	if (w.exposureReadBuffer && w.exposureState == World::Readback::Mapped) { w.exposureReadBuffer.unmap(); }
	w.exposureState = World::Readback::Idle;
	for (RenderPipeline *pipeline : { &w.bloomFilterPipeline, &w.bloomDownPipeline, &w.bloomTentPipeline,
		&w.bloomUpPipeline, &w.bloomBlurPipelines[0], &w.bloomBlurPipelines[1], &w.bloomApplyPipeline,
		&w.exposurePipeline })
	{
		if (*pipeline) { pipeline->release(); *pipeline = nullptr; }
	}
	for (PipelineLayout *layout : { &w.bloomPipelineLayout, &w.bloomApplyPipelineLayout, &w.hizPipelineLayout })
	{
		if (*layout) { layout->release(); *layout = nullptr; }
	}
	for (BindGroupLayout *layout : { &w.bloomBindGroupLayout, &w.bloomApplyBindGroupLayout, &w.hizBindGroupLayout })
	{
		if (*layout) { layout->release(); *layout = nullptr; }
	}
	for (Buffer *buffer : { &w.bloomUniformBuffer, &w.exposureReadBuffer })
	{
		if (*buffer) { buffer->release(); *buffer = nullptr; }
	}
	if (w.dirtSampler) { w.dirtSampler.release(); w.dirtSampler = nullptr; }
	// Milestone 17.
	for (RenderPipeline *pipeline : { &w.hbaoPipeline, &w.hbaoApplyPipeline, &w.lastColorPipeline, &w.lastHalfDepthPipeline,
		&w.hizFirstPipeline, &w.hizDownPipeline })
	{
		if (*pipeline) { pipeline->release(); *pipeline = nullptr; }
	}
	for (PipelineLayout *layout : { &w.hbaoPipelineLayout, &w.hbaoApplyPipelineLayout })
	{
		if (*layout) { layout->release(); *layout = nullptr; }
	}
	for (BindGroupLayout *layout : { &w.hbaoBindGroupLayout, &w.hbaoApplyBindGroupLayout })
	{
		if (*layout) { layout->release(); *layout = nullptr; }
	}
	if (w.hbaoUniformBuffer) { w.hbaoUniformBuffer.release(); w.hbaoUniformBuffer = nullptr; }
	// Milestone 18.
	if (w.sunReadBuffer && w.sunReadState == World::Readback::Mapped) { w.sunReadBuffer.unmap(); }
	w.sunReadState = World::Readback::Idle;
	for (RenderPipeline *pipeline : { &w.sunRaysPipeline, &w.rayMaskPipeline, &w.rayBlurPipeline, &w.warpPipeline })
	{
		if (*pipeline) { pipeline->release(); *pipeline = nullptr; }
	}
	for (PipelineLayout *layout : { &w.sunRaysPipelineLayout, &w.rayMaskPipelineLayout, &w.rayBlurPipelineLayout,
		&w.warpPipelineLayout })
	{
		if (*layout) { layout->release(); *layout = nullptr; }
	}
	for (BindGroupLayout *layout : { &w.sunCountBindGroupLayout, &w.rayMaskBindGroupLayout, &w.rayBlurBindGroupLayout,
		&w.warpBindGroupLayout })
	{
		if (*layout) { layout->release(); *layout = nullptr; }
	}
	for (Buffer *buffer : { &w.rayUniformBuffer, &w.warpUniformBuffer, &w.sunCountBuffer, &w.sunReadBuffer })
	{
		if (*buffer) { buffer->release(); *buffer = nullptr; }
	}
	// The snow on the ground.
	if (w.snowBindGroup) { w.snowBindGroup.release(); w.snowBindGroup = nullptr; }
	if (w.snowPipeline) { w.snowPipeline.release(); w.snowPipeline = nullptr; }
	if (w.snowPipelineLayout) { w.snowPipelineLayout.release(); w.snowPipelineLayout = nullptr; }
	if (w.snowBindGroupLayout) { w.snowBindGroupLayout.release(); w.snowBindGroupLayout = nullptr; }
	if (w.snowTrailView) { w.snowTrailView.release(); w.snowTrailView = nullptr; }
	if (w.snowTrailTexture) { w.snowTrailTexture.release(); w.snowTrailTexture = nullptr; }
	if (w.snowSampler) { w.snowSampler.release(); w.snowSampler = nullptr; }
	for (Buffer *buffer : { &w.snowUniformBuffer, &w.snowColumnBuffer })
	{
		if (*buffer) { buffer->release(); *buffer = nullptr; }
	}
	// Milestone G1b.
	if (w.precipitationBindGroup) { w.precipitationBindGroup.release(); w.precipitationBindGroup = nullptr; }
	if (w.precipitationPipeline) { w.precipitationPipeline.release(); w.precipitationPipeline = nullptr; }
	if (w.precipitationPipelineLayout) { w.precipitationPipelineLayout.release(); w.precipitationPipelineLayout = nullptr; }
	if (w.precipitationBindGroupLayout) { w.precipitationBindGroupLayout.release(); w.precipitationBindGroupLayout = nullptr; }
	for (Buffer *buffer : { &w.precipitationUniformBuffer, &w.precipitationColumnBuffer })
	{
		if (*buffer) { buffer->release(); *buffer = nullptr; }
	}
	w.precipitationColumnCapacity = 0;
	w.precipitationPending = false;
	// Grass blades.
	if (w.grassBindGroup) { w.grassBindGroup.release(); w.grassBindGroup = nullptr; }
	if (w.bladePipeline) { w.bladePipeline.release(); w.bladePipeline = nullptr; }
	if (w.bladeEqualPipeline) { w.bladeEqualPipeline.release(); w.bladeEqualPipeline = nullptr; }
	if (w.bladePrepassPipeline) { w.bladePrepassPipeline.release(); w.bladePrepassPipeline = nullptr; }
	if (w.bladeShadowPipeline) { w.bladeShadowPipeline.release(); w.bladeShadowPipeline = nullptr; }
	if (w.bushPipeline) { w.bushPipeline.release(); w.bushPipeline = nullptr; }
	if (w.bushEqualPipeline) { w.bushEqualPipeline.release(); w.bushEqualPipeline = nullptr; }
	if (w.bushPrepassPipeline) { w.bushPrepassPipeline.release(); w.bushPrepassPipeline = nullptr; }
	if (w.bushShadowPipeline) { w.bushShadowPipeline.release(); w.bushShadowPipeline = nullptr; }
	for (RenderPipeline *pipeline : { &w.flowerPipeline, &w.flowerEqualPipeline, &w.flowerPrepassPipeline,
		&w.flowerShadowPipeline, &w.flowerCountPipeline })
	{
		if (*pipeline) { pipeline->release(); *pipeline = nullptr; }
	}
	if (w.shellPipeline) { w.shellPipeline.release(); w.shellPipeline = nullptr; }
	if (w.shellEqualPipeline) { w.shellEqualPipeline.release(); w.shellEqualPipeline = nullptr; }
	if (w.shellPrepassPipeline) { w.shellPrepassPipeline.release(); w.shellPrepassPipeline = nullptr; }
	if (w.turfPipeline) { w.turfPipeline.release(); w.turfPipeline = nullptr; }
	if (w.turfEqualPipeline) { w.turfEqualPipeline.release(); w.turfEqualPipeline = nullptr; }
	if (w.turfPrepassPipeline) { w.turfPrepassPipeline.release(); w.turfPrepassPipeline = nullptr; }
	if (w.turfFillPipeline) { w.turfFillPipeline.release(); w.turfFillPipeline = nullptr; }
	if (w.bladePipelineLayout) { w.bladePipelineLayout.release(); w.bladePipelineLayout = nullptr; }
	if (w.grassBindGroupLayout) { w.grassBindGroupLayout.release(); w.grassBindGroupLayout = nullptr; }
	if (w.grassCellBuffer) { w.grassCellBuffer.release(); w.grassCellBuffer = nullptr; }
	w.grassCellCapacity = 0;
	w.grassCells = 0;
	w.grassCellsUploaded.clear();
	// Roadmap G0: the grass count and the pass timestamps.
	for (RenderPipeline *pipeline : { &w.bushCountPipeline, &w.bladeCountPipeline, &w.shellCountPipeline })
	{
		if (*pipeline) { pipeline->release(); *pipeline = nullptr; }
	}
	if (w.countBindGroup) { w.countBindGroup.release(); w.countBindGroup = nullptr; }
	w.countBoundDepth = nullptr;
	if (w.countPipelineLayout) { w.countPipelineLayout.release(); w.countPipelineLayout = nullptr; }
	if (w.countBindGroupLayout) { w.countBindGroupLayout.release(); w.countBindGroupLayout = nullptr; }
	if (w.countReadBuffer && w.countState == World::Readback::Mapped) { w.countReadBuffer.unmap(); }
	w.countState = World::Readback::Idle;
	for (Buffer *buffer : { &w.countBuffer, &w.countReadBuffer }) { if (*buffer) { buffer->release(); *buffer = nullptr; } }
	for (uint32_t k = 0; k < World::timerRing; k++)
	{
		if (w.timerReadBuffers[k] && w.timerStates[k] == World::Readback::Mapped) { w.timerReadBuffers[k].unmap(); }
		w.timerStates[k] = World::Readback::Idle;
		if (w.timerReadBuffers[k]) { w.timerReadBuffers[k].release(); w.timerReadBuffers[k] = nullptr; }
	}
	if (w.timerResolveBuffer) { w.timerResolveBuffer.release(); w.timerResolveBuffer = nullptr; }
	if (w.timerSet) { w.timerSet.release(); w.timerSet = nullptr; }
	w.timerSlot = -1;
	// Weather particles.
	for (BindGroup *group : { &w.weatherComputeBindGroup, &w.weatherDrawBindGroup })
	{
		if (*group) { group->release(); *group = nullptr; }
	}
	if (w.weatherComputePipeline) { w.weatherComputePipeline.release(); w.weatherComputePipeline = nullptr; }
	if (w.weatherDrawPipeline) { w.weatherDrawPipeline.release(); w.weatherDrawPipeline = nullptr; }
	for (PipelineLayout *layout : { &w.weatherComputePipelineLayout, &w.weatherDrawPipelineLayout })
	{
		if (*layout) { layout->release(); *layout = nullptr; }
	}
	for (BindGroupLayout *layout : { &w.weatherComputeBindGroupLayout, &w.weatherDrawBindGroupLayout })
	{
		if (*layout) { layout->release(); *layout = nullptr; }
	}
	for (Buffer *buffer : { &w.weatherUniformBuffer, &w.weatherParticleBuffer })
	{
		if (*buffer) { buffer->release(); *buffer = nullptr; }
	}
	w.weatherPending = false;
	w.weatherScattered = false;
	if (w.blackView) { w.blackView.release(); w.blackView = nullptr; }
	if (w.blackTexture) { w.blackTexture.destroy(); w.blackTexture.release(); w.blackTexture = nullptr; }
	for (RenderPipeline *pipeline : { &w.toneMapToTexturePipeline, &w.toneMapToSurfacePipeline, &w.fxaaPipeline })
	{
		if (*pipeline) { pipeline->release(); *pipeline = nullptr; }
	}
	if (w.postPipelineLayout) { w.postPipelineLayout.release(); w.postPipelineLayout = nullptr; }
	if (w.toneMapPipelineLayout) { w.toneMapPipelineLayout.release(); w.toneMapPipelineLayout = nullptr; }
	if (w.postBindGroupLayout) { w.postBindGroupLayout.release(); w.postBindGroupLayout = nullptr; }
	if (w.splatGroup) { w.splatGroup.release(); w.splatGroup = nullptr; }
	std::fill(std::begin(w.boundSplatViews), std::end(w.boundSplatViews), nullptr);
	if (w.splatBindGroupLayout) { w.splatBindGroupLayout.release(); w.splatBindGroupLayout = nullptr; }
	if (w.postUniformBuffer) { w.postUniformBuffer.release(); w.postUniformBuffer = nullptr; }
	if (w.postSampler) { w.postSampler.release(); w.postSampler = nullptr; }
	w.boundSunView = nullptr;
	w.boundMoonView = nullptr;
	w.skyBaked = false;
	w.sunPending = false;
	w.chunkLights.clear();
	w.previewsDrawn = 0;
	for (RenderPipeline *pipeline : { &w.cubePipeline, &w.decalPipeline, &w.linePipeline, &w.iconPipeline })
	{
		if (*pipeline) { pipeline->release(); *pipeline = nullptr; }
	}
	for (PipelineLayout *layout : { &w.cubePipelineLayout, &w.decalPipelineLayout })
	{
		if (*layout) { layout->release(); *layout = nullptr; }
	}
	for (BindGroup *group : { &w.cubeBindGroup, &w.decalBindGroup })
	{
		if (*group) { group->release(); *group = nullptr; }
	}
	for (Buffer *buffer : { &w.cubeVertexBuffer, &w.cubeInstanceBuffer, &w.decalFaceBuffer, &w.lineBuffer })
	{
		if (*buffer) { buffer->release(); *buffer = nullptr; }
	}
	for (BindGroupLayout *layout : { &w.cubeBindGroupLayout, &w.decalBindGroupLayout,
		&w.entityBindGroupLayout, &w.textureBindGroupLayout })
	{
		if (*layout) { layout->release(); *layout = nullptr; }
	}
	for (auto &mesh : w.meshes) { releaseMesh(mesh.second); }
	for (auto &group : w.textureGroups) { if (group.second) { group.second.release(); } }
	for (RenderPipeline *pipeline : { &w.modelPipeline, &w.itemPipeline })
	{
		if (*pipeline) { pipeline->release(); *pipeline = nullptr; }
	}
	if (w.entityPipelineLayout) { w.entityPipelineLayout.release(); w.entityPipelineLayout = nullptr; }
	if (w.entityBindGroup) { w.entityBindGroup.release(); w.entityBindGroup = nullptr; }
	for (Buffer *buffer : { &w.boneBuffer, &w.modelBuffer, &w.itemBuffer })
	{
		if (*buffer) { buffer->release(); *buffer = nullptr; }
	}
	if (w.whiteView) { w.whiteView.release(); w.whiteView = nullptr; }
	if (w.whiteTexture) { w.whiteTexture.destroy(); w.whiteTexture.release(); w.whiteTexture = nullptr; }
	if (w.peelBindGroupLayout) { w.peelBindGroupLayout.release(); w.peelBindGroupLayout = nullptr; }
	if (w.reflectionBindGroupLayout) { w.reflectionBindGroupLayout.release(); w.reflectionBindGroupLayout = nullptr; }
	if (w.reflectionSourceBindGroupLayout)
	{
		w.reflectionSourceBindGroupLayout.release();
		w.reflectionSourceBindGroupLayout = nullptr;
	}
	if (w.pipelineLayout) { w.pipelineLayout.release(); w.pipelineLayout = nullptr; }
	if (w.bindGroup) { w.bindGroup.release(); w.bindGroup = nullptr; }
	if (w.uniformBuffer) { w.uniformBuffer.release(); w.uniformBuffer = nullptr; }
	if (w.blockGeometryBuffer) { w.blockGeometryBuffer.release(); w.blockGeometryBuffer = nullptr; }
	if (w.blockUVBuffer) { w.blockUVBuffer.release(); w.blockUVBuffer = nullptr; }
	if (w.blockAtlasUVBuffer) { w.blockAtlasUVBuffer.release(); w.blockAtlasUVBuffer = nullptr; }
	if (w.rooibosAlbedoView) { w.rooibosAlbedoView.release(); w.rooibosAlbedoView = nullptr; }
	if (w.rooibosAlbedo) { w.rooibosAlbedo.destroy(); w.rooibosAlbedo.release(); w.rooibosAlbedo = nullptr; }
	if (w.rooibosNormalView) { w.rooibosNormalView.release(); w.rooibosNormalView = nullptr; }
	if (w.rooibosNormal) { w.rooibosNormal.destroy(); w.rooibosNormal.release(); w.rooibosNormal = nullptr; }
	if (w.rooibosMaterialView) { w.rooibosMaterialView.release(); w.rooibosMaterialView = nullptr; }
	if (w.rooibosMaterial) { w.rooibosMaterial.destroy(); w.rooibosMaterial.release(); w.rooibosMaterial = nullptr; }
	if (w.rooibosSampler) { w.rooibosSampler.release(); w.rooibosSampler = nullptr; }
	if (w.cardAlbedoView) { w.cardAlbedoView.release(); w.cardAlbedoView = nullptr; }
	if (w.cardAlbedo) { w.cardAlbedo.destroy(); w.cardAlbedo.release(); w.cardAlbedo = nullptr; }
	if (w.cardNormalView) { w.cardNormalView.release(); w.cardNormalView = nullptr; }
	if (w.cardNormal) { w.cardNormal.destroy(); w.cardNormal.release(); w.cardNormal = nullptr; }
	if (w.cardMaterialView) { w.cardMaterialView.release(); w.cardMaterialView = nullptr; }
	if (w.cardMaterial) { w.cardMaterial.destroy(); w.cardMaterial.release(); w.cardMaterial = nullptr; }
	if (w.flowerAtlasView) { w.flowerAtlasView.release(); w.flowerAtlasView = nullptr; }
	if (w.flowerAtlas) { w.flowerAtlas.destroy(); w.flowerAtlas.release(); w.flowerAtlas = nullptr; }
	if (w.textureLayerBuffer) { w.textureLayerBuffer.release(); w.textureLayerBuffer = nullptr; }
	if (w.textureArrayView) { w.textureArrayView.release(); w.textureArrayView = nullptr; }
	if (w.textureArray) { w.textureArray.destroy(); w.textureArray.release(); w.textureArray = nullptr; }
	if (w.sampler) { w.sampler.release(); w.sampler = nullptr; }
	if (w.fillPipeline) { w.fillPipeline.release(); w.fillPipeline = nullptr; }
	if (w.downsamplePipeline) { w.downsamplePipeline.release(); w.downsamplePipeline = nullptr; }
	if (w.meanPipeline) { w.meanPipeline.release(); w.meanPipeline = nullptr; }
	if (w.bindGroupLayout) { w.bindGroupLayout.release(); w.bindGroupLayout = nullptr; }
	if (w.arena) { w.arena.release(); w.arena = nullptr; }
	if (w.indirectBuffer) { w.indirectBuffer.release(); w.indirectBuffer = nullptr; }
	w = World{};
}

} // namespace wgpuWorld

